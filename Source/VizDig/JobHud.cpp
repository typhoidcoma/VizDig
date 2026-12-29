#include "JobHud.h"

#include "CabLidar.h"
#include "CycleTimer.h"
#include "DumpTruck.h"
#include "DynamicRHI.h"
#include "Engine/FontFace.h"
#include "Engine/Texture2D.h"
#include "EngineUtils.h"
#include "Excavator.h"
#include "GameFramework/PlayerController.h"
#include "GradeJob.h"
#include "HudPainter.h"
#include "LoadingScreen.h"
#include "Misc/Paths.h"
#include "PauseMenu.h"
#include "SoilPit.h"
#include "TextureResource.h"
#include "UObject/ConstructorHelpers.h"
#include "UnrealClient.h"

using namespace Nascori;

namespace
{
	/** Grade reads as a traffic light: yellow is still to cut, green is on grade, red is too deep. Green is only used for that, and isn't in the palette. */
	const FLinearColor GoodGreen = Hex(TEXT("3DB66B"));
	const FLinearColor MuchToCut = Hex(TEXT("B98A1F"));
	const FLinearColor DeepRed = Hex(TEXT("A32A2A"));
	// Not used for grade, so which lidar saw a spot can't be read as cut or fill.
	const FLinearColor FirstLidar = Hex(TEXT("D9D2C0")), SecondLidar = Hex(TEXT("4F9BE0"));

	/** The phases come in order, so they are steps from Bone down through Steel. The accent marks the live one. */
	const FLinearColor PhaseColors[] = { Bone, Hex(TEXT("B4B6B4")), Steel, Hex(TEXT("5C646B")), Hex(TEXT("3A3F43")) };
	const TCHAR* PhaseNames[] = { TEXT("DIG"), TEXT("SWING"), TEXT("DUMP"), TEXT("RETURN"), TEXT("WAIT") };
	static_assert(UE_ARRAY_COUNT(PhaseColors) == int32(ECyclePhase::Count) && UE_ARRAY_COUNT(PhaseNames) == int32(ECyclePhase::Count));

	constexpr float Margin = 28.f;
	constexpr float Pad = 20.f;

	FString Number(double V, int32 Digits) { return FString::Printf(TEXT("%.*f"), Digits, V); }
	/** Small areas and volumes shouldn't read "-0.0". */
	FString Tonnes(double Kg) { return Number(FMath::Max(0.0, Kg) / 1000.0, 1); }
	/** Rounded down, so it never shows the pass mark before it is reached. */
	FString Green(double Share) { return Number(FMath::FloorToDouble(100.0 * Share + 1e-6), 0); }
	FString Clock(double Seconds) { const int32 Whole = FMath::RoundToInt32(Seconds); return FString::Printf(TEXT("%d:%02d"), Whole / 60, Whole % 60); }
}

UJobHud::UJobHud(const FObjectInitializer& Init)
	: Super(Init)
	, Accent(NasaOrange)
{
	static ConstructorHelpers::FObjectFinder<UObject> Bold(TEXT("/Game/VizDig/UI/Fonts/FF_JetBrainsMono_Bold.FF_JetBrainsMono_Bold"));
	NumberFace = Bold.Object;
}

/** Seconds between lines on a time axis, so its labels never crowd. */
static double TickEvery(double Span)
{
	return Span <= 60.0 ? 10.0 : Span <= 180.0 ? 30.0 : 60.0;
}

FLinearColor UJobHud::GradeColor(double ErrorCm, double ToleranceCm)
{
	const double Off = FMath::Abs(ErrorCm) - ToleranceCm;
	// Darker is further off. M_GradeOverlay uses the same rule on the ground.
	const float Far = float(FMath::Clamp(Off / 25.0, 0.0, 1.0));
	return Off <= 0.0 ? GoodGreen : ErrorCm > 0.0 ? FMath::Lerp(SignalYellow, MuchToCut, Far) : FMath::Lerp(UtilityRed, DeepRed, Far);
}

static TAutoConsoleVariable<int32> CVarShowLidar(TEXT("VizDig.Hud.Lidar"), 0, TEXT("1 always shows the cab lidar in place of the cut and fill map."));
static TAutoConsoleVariable<float> CVarShots(TEXT("VizDig.Hud.Shots"), 0.f, TEXT("Save a screenshot with the display on it every so many seconds, to Saved/Shots."));

void UJobHud::NativeConstruct()
{
	Super::NativeConstruct();
	SetVisibility(ESlateVisibility::HitTestInvisible);
	Machine = Cast<AExcavator>(GetOwningPlayerPawn());
	for (AGradeJob* Found : TActorRange<AGradeJob>(GetWorld()))
	{
		Job = Found;
		break;
	}
	if (NumberFace)
	{
		const TSharedRef<FStandaloneCompositeFont> Font = MakeShared<FStandaloneCompositeFont>();
		FTypefaceEntry& Entry = Font->DefaultTypeface.Fonts.Add_GetRef(FTypefaceEntry(TEXT("Bold")));
		Entry.Font = FFontData(NumberFace);
		NumberFont = Font;
	}
}

void UJobHud::NativeTick(const FGeometry& Geometry, float DeltaSeconds)
{
	Super::NativeTick(Geometry, DeltaSeconds);
	Frames += 1.0;
	FrameSeconds += DeltaSeconds;
	GpuTotal += FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
	SinceUpdate += DeltaSeconds;
	SinceShot += DeltaSeconds;
	if (CVarShots.GetValueOnGameThread() > 0.f && SinceShot >= CVarShots.GetValueOnGameThread())
	{
		SinceShot = 0.0;
		FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / FString::Printf(TEXT("Shots/Shot_%04d.png"), NumShots++), true, false);
	}
	// Slow frames behind the loading screen say nothing about the game.
	if (ULoadingScreen::IsUp(GetWorld()))
	{
		Frames = FrameSeconds = GpuTotal = 0.0;
	}
	if (!Job.IsValid() || !Machine.IsValid())
	{
		return;
	}
	if (SinceUpdate >= 1.0 / UpdatesPerSecond)
	{
		SinceUpdate = 0.0;
		const FGradeResult& Grade = Job->GetResult();
		Now.RmsCm = Grade.RmsCm;
		Now.InTolerance = Grade.InTolerance;
		Now.CutM3 = Grade.CutM3;
		Now.FillM3 = Grade.FillM3;
		Now.OutsideM3 = Grade.OutsideM3;
		Now.BucketKg = Machine->GetPayloadKg();
		Now.BucketFill = Job->FillFactor(Now.BucketKg);
		Now.TruckKg = Machine->GetTruck() ? Machine->GetTruck()->GetLoadKg() : 0.0;
		Now.MovedKg = Job->GetMovedKg();
		Now.TonnesPerHour = Job->GetTonnesPerHour();
		Now.Score = Job->GetScore().Total();
	}
	// Every frame, because the operator steers by it.
	Now.bBucketOver = Job->GetBucketAboveTarget(Now.BucketCm);
	if (FrameSeconds >= 1.0)
	{
		Now.Fps = Frames / FrameSeconds;
		Now.GpuMs = GpuTotal / Frames;
		Frames = FrameSeconds = GpuTotal = 0.0;
	}
	UpdateMap();
	if (const APlayerController* Player = GetOwningPlayer(); Player && AExcavator::IsAsked(*Player, EOperatorCommand::Lidar))
	{
		bShowLidar = !bShowLidar;
	}
	// A dig by lidar opens with what the lidars see. The operator can still switch back.
	if (const bool bByLidar = AExcavator::IsScriptedBySensors(); bByLidar != bWasByLidar)
	{
		bShowLidar = bWasByLidar = bByLidar;
	}
	if (CVarShowLidar.GetValueOnGameThread() != 0 || bShowLidar)
	{
		UpdateCloud();
	}
}

void UJobHud::UpdateCloud()
{
	const UCabLidar* Lidar = Machine->GetLidar();
	const UCabLidar* Second = UCabLidar::Count() > 1 ? Machine->GetLidar(1) : nullptr;
	const uint32 Scans = Lidar ? Lidar->GetScanNumber() + (Second ? Second->GetScanNumber() : 0) : 0;
	if (!Lidar || Scans == CloudScan)
	{
		return;
	}
	CloudScan = Scans;
	constexpr int32 Wide = 540, Tall = 675, Dot = 3;
	if (!Cloud)
	{
		Cloud = UTexture2D::CreateTransient(Wide, Tall, PF_B8G8R8A8);
		Cloud->SRGB = true;
		Cloud->Filter = TF_Bilinear;
		Cloud->UpdateResource();
		CloudBrush.SetResourceObject(Cloud);
		CloudBrush.ImageSize = FVector2f(Wide, Tall);
	}
	const FTransform ToPit = Job->GetPit()->Soil->GetComponentTransform();
	const FVector Eye = Lidar->GetComponentLocation(), Middle = Job->GetPit()->Soil->GetComponentLocation();
	const FVector Ahead = (Middle - Eye).GetSafeNormal2D();
	// Behind and above the machine, looking at the dig.
	const FVector From = Middle - Ahead * 1000.0 + FVector(0, 0, 1100);
	const FTransform View = FTransform(FRotationMatrix::MakeFromX(Middle - From + Ahead * 180.0).ToQuat(), From).GetRelativeTransform(ToPit);
	const FGradeTarget Target = Job->GetTarget();
	FColor* Colors = new FColor[Wide * Tall];
	const FColor Empty = Carbon.ToFColorSRGB();
	for (int32 I = 0; I < Wide * Tall; ++I)
	{
		Colors[I] = Empty;
	}
	TArray<float> Nearest;
	Nearest.Init(MAX_flt, Wide * Tall);
	for (const UCabLidar* Each : { Lidar, Second })
	for (const FLidarPoint& Point : Each ? Each->GetPoints() : TConstArrayView<FLidarPoint>())
	{
		const FVector At = View.InverseTransformPosition(100.0 * FVector(Point.At));
		if (At.X < 50.0)
		{
			continue;
		}
		constexpr double Zoom = 2.0;
		const int32 X = int32(Wide * (0.5 + 0.5 * Zoom * At.Y / At.X)), Y = int32(0.5 * Tall - 0.5 * Wide * Zoom * At.Z / At.X);
		const FVector2D Flat(Point.At.X, Point.At.Y);
		const float Relief = FMath::GetMappedRangeValueClamped(FVector2f(-0.6f, 1.2f), FVector2f(0.3f, 1.f), Point.At.Z);
		const FColor Color = (Point.Hit == ELidarHit::Machine ? Accent : Target.Area.IsInside(Flat) ? GradeColor(100.0 * (Point.At.Z - Target.HeightAt(Flat)), Job->Tolerance)
			: (Each == Second ? SecondLidar : FirstLidar) * Relief).ToFColorSRGB();
		for (int32 V = FMath::Max(0, Y); V < FMath::Min(Tall, Y + Dot); ++V)
		{
			for (int32 U = FMath::Max(0, X); U < FMath::Min(Wide, X + Dot); ++U)
			{
				if (At.X < Nearest[U + Wide * V])
				{
					Nearest[U + Wide * V] = float(At.X);
					Colors[U + Wide * V] = Color;
				}
			}
		}
	}
	Cloud->UpdateTextureRegions(0, 1, new FUpdateTextureRegion2D(0, 0, 0, 0, Wide, Tall), Wide * sizeof(FColor), sizeof(FColor), reinterpret_cast<uint8*>(Colors),
		[](uint8* Data, const FUpdateTextureRegion2D* Regions)
		{
			delete[] reinterpret_cast<FColor*>(Data);
			delete Regions;
		});
}

void UJobHud::UpdateMap()
{
	const FSoilHeightfield& Ground = Job->GetGround();
	if (Ground.Version == MapVersion || Ground.Size.X == 0)
	{
		return;
	}
	MapVersion = Ground.Version;
	if (!Map || Map->GetSizeX() != Ground.Size.Y || Map->GetSizeY() != Ground.Size.X)
	{
		Map = UTexture2D::CreateTransient(Ground.Size.Y, Ground.Size.X, PF_B8G8R8A8);
		Map->SRGB = true;
		// One square per measured cell, with nothing blended in between.
		Map->Filter = TF_Nearest;
		Map->UpdateResource();
		MapBrush.SetResourceObject(Map);
		MapBrush.ImageSize = FVector2f(Ground.Size.Y, Ground.Size.X);
	}
	const FGradeResult Grade = EvaluateGrade(Ground, Job->GetTarget(), Job->Tolerance);
	const int32 Num = Ground.HeightsM.Num();
	FColor* Pixels = new FColor[Num];
	for (int32 I = 0; I < Num; ++I)
	{
		// Ground outside the area is only shown as relief, unless it was dug.
		const float Relief = FMath::GetMappedRangeValueClamped(FVector2f(-60.f, 30.f), FVector2f(0.012f, 0.10f), 100.f * Ground.HeightsM[I]);
		// Away from the machine is up, as the operator sees it.
		const int32 X = I % Ground.Size.X, Y = I / Ground.Size.X;
		Pixels[Y + Ground.Size.Y * (Ground.Size.X - 1 - X)] = (Grade.ErrorCm[I] == FGradeResult::Outside ? FLinearColor(Relief, Relief * 1.08f, Relief * 1.2f) : GradeColor(Grade.ErrorCm[I], Job->Tolerance)).ToFColorSRGB();
	}
	Map->UpdateTextureRegions(0, 1, new FUpdateTextureRegion2D(0, 0, 0, 0, Ground.Size.Y, Ground.Size.X), Ground.Size.Y * sizeof(FColor), sizeof(FColor), reinterpret_cast<uint8*>(Pixels),
		[](uint8* Data, const FUpdateTextureRegion2D* Regions)
		{
			delete[] reinterpret_cast<FColor*>(Data);
			delete Regions;
		});
}

int32 UJobHud::NativePaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const
{
	Layer = Super::NativePaint(Args, Geometry, CullingRect, Out, Layer, Style, bParentEnabled);
	// The pause menu has the screen to itself.
	if (!Machine.IsValid() || GetWorld()->IsPaused())
	{
		return Layer;
	}
	const FVector2f Local(Geometry.GetLocalSize());
	const float Scale = Local.Y / 1080.f * Size;
	FHudPainter P{ Geometry, Out, Layer + 1, Scale, Local.X / Scale, Local.Y / Scale, NumberFont, Accent, PanelOpacity };
	const bool bDone = Job.IsValid() && Job->IsReportUp();
	if (Job.IsValid() && !bDone)
	{
		PaintDepths(P);
		P.Layer += 8;
		PaintGrade(P);
		PaintLoad(P);
		PaintMapPanel(P);
		PaintDepthGauge(P);
		PaintMachine(P);
		PaintCycle(P);
	}
	if (bDone)
	{
		PaintReport(P);
	}
	else
	{
		PaintStatus(P);
		PaintBrief(P);
	}
	return P.Layer + 12;
}

void UJobHud::PaintGrade(FHudPainter& P) const
{
	const FVector2f A(Margin, Margin);
	constexpr float W = 380.f;
	P.Panel(A, FVector2f(W, 262.f));
	P.Title(TEXT("GRADE"), A + FVector2f(Pad, 14), W - 2.f * Pad);
	const FString Slope = Job->Slope != 0.0 ? FString::Printf(TEXT(", %.0f%% slope"), FMath::Abs(Job->Slope)) : FString();
	P.Label(FString::Printf(TEXT("%s%.0f cm deep%s, \u00B1%g cm"), Job->GetPitNumber() > 0 ? *FString::Printf(TEXT("Level %d: "), Job->GetPitLevel()) : TEXT(""), Job->Depth, *Slope, Job->Tolerance), A + FVector2f(W - Pad, 16), EAlign::Right);
	const bool bEnough = 100.0 * Now.InTolerance >= Job->PassMark;
	P.Value(Green(Now.InTolerance), TEXT("%"), A + FVector2f(Pad, 42), 40.f, bEnough ? GoodGreen : Bone);
	P.Label(TEXT("Green"), A + FVector2f(Pad, 104));
	P.Value(Number(Job->PassMark, 0), TEXT("%"), A + FVector2f(W - Pad, 42), 40.f, Steel, EAlign::Right);
	P.Label(TEXT("To pass"), A + FVector2f(W - Pad, 104), EAlign::Right);

	const FVector2f BarAt = A + FVector2f(Pad, 138);
	const float Length = W - 2.f * Pad, PassX = Length * float(Job->PassMark / 100.0);
	P.Bar(BarAt, Length, float(Now.InTolerance), bEnough ? GoodGreen : P.Accent);
	P.Layer += 2;
	P.Box(BarAt + FVector2f(PassX - 1.f, -4), FVector2f(2, 16), Bone);
	P.Layer -= 2;
	P.Label(FString::Printf(TEXT("RMS grade error %.1f cm"), Now.RmsCm), BarAt + FVector2f(0, 16));

	const auto Volume = [&](float X, const FLinearColor& Color, const TCHAR* Name, double M3, bool bBad = false)
	{
		P.Box(A + FVector2f(X, 199), FVector2f(10, 10), Color, 2.f);
		P.Label(Name, A + FVector2f(X + 17, 194));
		P.Value(Number(M3, 2), TEXT("m\u00B3"), A + FVector2f(X, 214), 19.f, bBad ? UtilityRed : Bone);
	};
	Volume(Pad, SignalYellow, TEXT("Cut left"), Now.CutM3);
	const float Column = (W - 2.f * Pad) / 3.f;
	Volume(Pad + Column, UtilityRed, TEXT("Too deep"), Now.FillM3);
	Volume(Pad + 2.f * Column, UtilityRed, TEXT("Outside"), Now.OutsideM3, Job->IsTooWide());
}

void UJobHud::PaintLoad(FHudPainter& P) const
{
	const FVector2f A(Margin, Margin + 262 + 14);
	constexpr float W = 380.f;
	P.Panel(A, FVector2f(W, 262.f));
	P.Title(TEXT("LOAD"), A + FVector2f(Pad, 14), W - 2.f * Pad);
	const float Length = W - 2.f * Pad;
	const auto Row = [&](float Y, const TCHAR* Name, const FString& Value, const FString& Unit, const FString& Note, double Share)
	{
		P.Label(Name, A + FVector2f(Pad, Y + 11));
		P.Value(Value, *Unit, A + FVector2f(Pad + 72, Y), 24.f, Bone);
		P.Label(Note, A + FVector2f(W - Pad, Y + 11), EAlign::Right);
		P.Bar(A + FVector2f(Pad, Y + 40), Length, float(Share), P.Accent);
	};
	Row(42, TEXT("Bucket"), Tonnes(Now.BucketKg), TEXT("t"), FString::Printf(TEXT("%.0f%% full"), 100.0 * Now.BucketFill), Now.BucketFill);
	if (const ADumpTruck* Truck = Machine->GetTruck())
	{
		const int32 Passes = Truck->GetPasses();
		Row(112, TEXT("Truck"), Tonnes(Now.TruckKg), FString::Printf(TEXT("/ %.0f t"), Truck->RatedTonnes),
			Truck->IsSpotting() ? FString(TEXT("Moving up")) : !Truck->IsParked() ? FString(TEXT("Hauling")) : Passes == 1 ? FString(TEXT("1 pass")) : FString::Printf(TEXT("%d passes"), Passes), Now.TruckKg / (1000.0 * Truck->RatedTonnes));
	}
	else
	{
		const double Done = Job->GetCutDone();
		Row(112, TEXT("Pile"), Tonnes(Now.MovedKg), TEXT("t"), FString::Printf(TEXT("%.0f%% of the cut done"), 100.0 * Done), Done);
	}
	P.Box(A + FVector2f(Pad, 182), FVector2f(Length, 1), Line);
	const bool bTruck = Machine->GetTruck() != nullptr;
	P.Label(bTruck ? TEXT("Moved") : TEXT("Buckets"), A + FVector2f(Pad, 194));
	P.Value(bTruck ? Tonnes(Now.MovedKg) : FString::FromInt(Job->GetTimer().GetFinished().Num()), bTruck ? TEXT("t") : TEXT(""), A + FVector2f(Pad, 211), 21.f, Bone);
	P.Label(TEXT("Rate"), A + FVector2f(W * 0.5f + 10, 194));
	P.Value(Now.TonnesPerHour > 0.0 ? Number(Now.TonnesPerHour, 0) : FString(TEXT("\u2013")), TEXT("t/h"), A + FVector2f(W * 0.5f + 10, 211), 21.f, Bone);
}

void UJobHud::PaintMap(FHudPainter& P, const FVector2f& At, float Width) const
{
	const FVector2f Pit(FVector2D(Job->GetPit()->Soil->PitSize));
	const float PerCm = Width / Pit.Y;
	const FVector2f Extent(Width, Pit.X * PerCm);
	// From the middle of the pit, in centimeters. Away from the machine is up.
	const auto Spot = [&](const FVector2f& P) { return At + 0.5f * Extent + FVector2f(P.Y, -P.X) * PerCm; };
	if (Map)
	{
		FSlateDrawElement::MakeBox(P.Out, P.Layer + 1, P.At(At, Extent), &MapBrush, ESlateDrawEffect::None, FLinearColor::White);
	}
	const FVector2f Middle = Spot(FVector2f(Job->Center));
	const FVector2f Half = 0.5f * FVector2f(float(Job->Size.Y), float(Job->Size.X)) * PerCm;
	P.Outline(Middle - Half, Middle + Half, P.Accent, 2.f);
	if (Job->GetStage() != EJobStage::Done)
	{
		// Where the bucket is over the pit.
		const FVector Bucket = Job->GetPit()->Soil->GetComponentTransform().InverseTransformPosition(Machine->GetBucketLocation());
		if (FMath::Abs(Bucket.X) < 0.5 * Pit.X && FMath::Abs(Bucket.Y) < 0.5 * Pit.Y)
		{
			const FVector2f Here = Spot(FVector2f(FVector2D(Bucket)));
			TArray<FVector2f> Ring;
			for (int32 I = 0; I <= 24; ++I)
			{
				Ring.Add(Here + 9.f * FVector2f(FMath::Cos(I * UE_TWO_PI / 24), FMath::Sin(I * UE_TWO_PI / 24)));
			}
			TArray<FVector2f> Shadow = Ring;
			const FPaintGeometry Whole = P.At(FVector2f::ZeroVector, FVector2f(P.Width, P.Height));
			FSlateDrawElement::MakeLines(P.Out, P.Layer + 3, Whole, MoveTemp(Shadow), ESlateDrawEffect::None, Carbon, true, 6.f);
			FSlateDrawElement::MakeLines(P.Out, P.Layer + 4, Whole, MoveTemp(Ring), ESlateDrawEffect::None, Bone, true, 2.5f);
		}
	}
}

float UJobHud::MapHeight(float Width) const
{
	const FVector& Pit = Job->GetPit()->Soil->PitSize;
	return Width * float(Pit.X / Pit.Y);
}

void UJobHud::PaintMapKey(FHudPainter& P, const FVector2f& At, float Width) const
{
	constexpr int32 Steps = 31;
	constexpr double Range = 30.0;
	const float Each = Width / Steps;
	for (int32 I = 0; I < Steps; ++I)
	{
		P.Box(At + FVector2f(I * Each, 0), FVector2f(Each + 0.5f, 8), GradeColor(FMath::Lerp(-Range, Range, double(I) / (Steps - 1)), Job->Tolerance));
	}
	const bool bNarrow = Width < 350.f;
	P.Label(bNarrow ? TEXT("Too deep") : TEXT("30 cm too deep"), At + FVector2f(0, 12));
	P.Label(TEXT("On grade"), At + FVector2f(0.5f * Width, 12), EAlign::Center);
	P.Label(bNarrow ? TEXT("To cut") : TEXT("30 cm to cut"), At + FVector2f(Width, 12), EAlign::Right);
}

float UJobHud::MapPanelHeight() const
{
	return 104.f + MapHeight(400.f - 2.f * Pad);
}

void UJobHud::PaintMapPanel(FHudPainter& P) const
{
	constexpr float W = 400.f;
	const FVector2f A(P.Width - Margin - W, Margin);
	P.Panel(A, FVector2f(W, MapPanelHeight()));
	if ((CVarShowLidar.GetValueOnGameThread() != 0 || bShowLidar) && Cloud)
	{
		P.Title(UCabLidar::Count() > 1 ? TEXT("LIDARS") : TEXT("CAB LIDAR"), A + FVector2f(Pad, 14), W - 2.f * Pad);
		const bool bByLidar = AExcavator::IsScriptedBySensors();
		P.Label(bByLidar ? TEXT("The script digs by these") : TEXT("Live, 128 channels"), A + FVector2f(W - Pad, 16), EAlign::Right, bByLidar ? P.Accent : Steel);
		PaintLidar(P, A + FVector2f(Pad, 46), W - 2.f * Pad);
		return;
	}
	P.Title(TEXT("CUT AND FILL"), A + FVector2f(Pad, 14), W - 2.f * Pad);
	P.Label(TEXT("Scanned live, from above"), A + FVector2f(W - Pad, 16), EAlign::Right);
	PaintMap(P, A + FVector2f(Pad, 46), W - 2.f * Pad);
	PaintMapKey(P, A + FVector2f(Pad, 46 + MapHeight(W - 2.f * Pad) + 14), W - 2.f * Pad);
}

void UJobHud::PaintLidar(FHudPainter& P, const FVector2f& At, float Width) const
{
	const float Tall = MapHeight(Width);
	FSlateDrawElement::MakeBox(P.Out, P.Layer + 1, P.At(At, FVector2f(Width, Tall)), &CloudBrush, ESlateDrawEffect::None, FLinearColor::White);
	if (UCabLidar::Count() > 1)
	{
		// The ground around the dig takes the color of the lidar that saw it.
		P.Layer += 2;
		P.Box(At, FVector2f(Width, 32), Carbon.CopyWithNewOpacity(0.85f));
		P.Layer += 1;
		P.Box(At + FVector2f(10, 12), FVector2f(9, 9), FirstLidar, 2.f);
		P.Label(AExcavator::IsLidarOnBoom() ? TEXT("Cab lidar") : TEXT("Left lidar"), At + FVector2f(25, 9));
		P.Box(At + FVector2f(Width - 19, 12), FVector2f(9, 9), SecondLidar, 2.f);
		P.Label(AExcavator::IsLidarOnBoom() ? TEXT("Boom lidar") : TEXT("Right lidar"), At + FVector2f(Width - 25, 9), EAlign::Right);
		P.Layer -= 3;
	}
	const FLidarCheck& Check = Job->GetLidarCheck();
	const auto Figure = [&](float X, const TCHAR* Name, const FString& Value, const TCHAR* Unit)
	{
		P.Label(Name, At + FVector2f(X, Tall + 6));
		P.Value(Value, Unit, At + FVector2f(X, Tall + 20), 17.f, Bone);
	};
	Figure(0.f, TEXT("Off from true"), Number(Check.MedianCm, 1), TEXT("cm"));
	Figure(0.37f * Width, TEXT("Dig seen"), Number(100.0 * Check.Seen, 0), TEXT("%"));
	Figure(0.68f * Width, TEXT("Seen just now"), Number(100.0 * Check.Fresh, 0), TEXT("%"));
}

void UJobHud::PaintDepthGauge(FHudPainter& P) const
{
	constexpr float W = 400.f, H = 196.f, Range = 40.f, Tall = 124.f;
	const FVector2f A(P.Width - Margin - W, Margin + MapPanelHeight() + 14);
	P.Panel(A, FVector2f(W, H));
	P.Title(TEXT("BUCKET"), A + FVector2f(Pad, 14), W - 2.f * Pad);
	const bool bAssistOn = Machine->IsAssistOn();
	P.Label(!bAssistOn ? TEXT("Grade assist off") : Machine->IsAssistOverridden() ? TEXT("Grade assist paused") : TEXT("Grade assist on"), A + FVector2f(W - Pad, 16), EAlign::Right, bAssistOn ? P.Accent : Steel);
	const bool bOver = Now.bBucketOver;
	const bool bOnGrade = FMath::Abs(Now.BucketCm) <= Job->Tolerance;
	const TCHAR* Word = !bOver ? TEXT("Not over the target") : bOnGrade ? TEXT("On grade") : Now.BucketCm > 0.0 ? TEXT("Above grade") : TEXT("Too deep");
	P.Value(bOver ? Number(FMath::Abs(Now.BucketCm), 0) : FString(TEXT("\u2013")), TEXT("cm"), A + FVector2f(Pad, 46), 34.f, bOver ? Bone : Steel);
	P.Label(Word, A + FVector2f(Pad, 100), EAlign::Left, !bOver ? Steel : bOnGrade ? GoodGreen : Now.BucketCm < 0.0 ? UtilityRed : Steel);
	P.Label(TEXT("Score"), A + FVector2f(Pad, 138));
	P.Value(Number(Now.Score, 0), TEXT("/ 100"), A + FVector2f(Pad, 153), 19.f, Bone);

	// A ruler with grade in the middle and the bucket as a pointer.
	const FVector2f G = A + FVector2f(W - Pad - 150.f, 52);
	const float Middle = G.Y + 0.5f * Tall, PerCm = 0.5f * Tall / Range;
	P.Box(FVector2f(G.X, Middle - float(Job->Tolerance) * PerCm), FVector2f(110, 2.f * float(Job->Tolerance) * PerCm), GoodGreen.CopyWithNewOpacity(0.45f));
	for (int32 Cm = -int32(Range); Cm <= int32(Range); Cm += 10)
	{
		P.Box(FVector2f(G.X, Middle - Cm * PerCm), FVector2f(Cm % 20 == 0 ? 16 : 9, 1), Steel);
		if (Cm % 20 == 0)
		{
			P.Text(Cm > 0 ? FString::Printf(TEXT("+%d"), Cm) : FString::FromInt(Cm), FVector2f(G.X - 8, Middle - Cm * PerCm - 8), P.Words(10.f), Steel, EAlign::Right);
		}
	}
	if (bOver)
	{
		const float Y = Middle - FMath::Clamp(float(Now.BucketCm), -Range, Range) * PerCm;
		P.Layer += 2;
		P.Box(FVector2f(G.X + 20, Y - 2), FVector2f(90, 4), bOnGrade ? GoodGreen : Now.BucketCm > 0.0 ? SignalYellow : UtilityRed);
		P.Layer -= 2;
	}
}

void UJobHud::PaintMachine(FHudPainter& P) const
{
	constexpr float W = 400.f, H = 92.f;
	const FVector2f A(P.Width - Margin - W, Margin + MapPanelHeight() + 14 + 196 + 14);
	P.Panel(A, FVector2f(W, H));
	P.Title(TEXT("MACHINE"), A + FVector2f(Pad, 14), W - 2.f * Pad);
	if (const TOptional<double> Left = Job->GetTimeLeft())
	{
		const int32 Seconds = FMath::CeilToInt32(*Left);
		P.Label(FString::Printf(TEXT("Time left %d:%02d"), Seconds / 60, Seconds % 60), A + FVector2f(W - Pad, 16), EAlign::Right, Seconds < 60 ? UtilityRed : Seconds < 180 ? SignalYellow : Steel);
	}
	const FMachineDamage& Damage = Machine->GetDamage();
	const EMachinePart Worst = Damage.GetWorst();
	const double Wear = Damage.GetWear(Worst);
	P.Label(Wear < 0.005 ? FString(TEXT("No damage")) : FString::Printf(TEXT("%s damage"), FMachineDamage::GetName(Worst)), A + FVector2f(Pad, 46));
	P.Label(FString::Printf(TEXT("%.0f%%"), 100.0 * Wear), A + FVector2f(W - Pad, 46), EAlign::Right, Bone);
	P.Bar(A + FVector2f(Pad, 70), W - 2.f * Pad, float(Wear), Wear > 0.75 ? UtilityRed : Wear > 0.4 ? SignalYellow : P.Accent);
}

void UJobHud::PaintCompare(FHudPainter& P, const FVector2f& At, float Width) const
{
	const FJobRun Run = Job->GetRun();
	struct FRow { const TCHAR* Name; TOptional<FJobRun> Run; bool bThis; };
	const FRow Rows[] = {
		{ AExcavator::IsScriptedBySensors() ? TEXT("This run (lidar)") : Job->WasScripted() ? TEXT("This run (script)") : Job->WasAssisted() ? TEXT("You, with assist") : TEXT("You, this run"), Run, true },
		{ TEXT("Your best before"), Job->GetPersonBest(), false },
		{ TEXT("Best with assist"), Job->GetAssistBest(), false },
		{ TEXT("Script's best"), Job->GetScriptBest(), false } };
	constexpr float BarAt = 170.f, BarW = 260.f, RowH = 27.f;
	const float ScoreAt = 484.f, ErrorAt = Width - 190.f, InAt = Width - 90.f;
	P.Title(TEXT("COMPARED"), At);
	P.Label(TEXT("Score"), At + FVector2f(ScoreAt, 1), EAlign::Right);
	P.Label(TEXT("Error"), At + FVector2f(ErrorAt, 1), EAlign::Right);
	P.Label(TEXT("Green"), At + FVector2f(InAt, 1), EAlign::Right);
	P.Label(TEXT("Time"), At + FVector2f(Width, 1), EAlign::Right);
	float Y = 42.f;
	for (const FRow& Row : Rows)
	{
		// Everything in a row is centered on the same line.
		const FVector2f A = At + FVector2f(0, Y);
		P.Middle(Capitals(Row.Name), A, P.Caps(11.f), Row.bThis ? Bone : Steel);
		if (Row.Run.IsSet())
		{
			const FJobRun& R = *Row.Run;
			const FSlateFontInfo Font = P.Digits(13.f);
			P.Bar(A + FVector2f(BarAt, -4), BarW, float(R.Score / 100.0), Row.bThis ? P.Accent : Steel);
			P.Middle(Row.bThis && Job->HasFailed() ? FString(TEXT("\u2013")) : Number(R.Score, 0), A + FVector2f(ScoreAt, 0), Font, Bone, EAlign::Right);
			P.Middle(Number(R.RmsCm, 1) + TEXT(" cm"), A + FVector2f(ErrorAt, 0), Font, Bone, EAlign::Right);
			P.Middle(Number(100.0 * R.InTolerance, 0) + TEXT("%"), A + FVector2f(InAt, 0), Font, Bone, EAlign::Right);
			P.Middle(Clock(R.Seconds), A + FVector2f(Width, 0), Font, Bone, EAlign::Right);
		}
		else
		{
			P.Middle(Capitals(TEXT("No run yet")), A + FVector2f(BarAt, 0), P.Caps(11.f), Steel.CopyWithNewOpacity(0.6f));
		}
		Y += RowH;
	}
}

float UJobHud::PaintCycleBar(FHudPainter& P, const FCycleRecord& Cycle, const FVector2f& At, float Height, float PerSecond, int32 Live, bool bNames) const
{
	float X = At.X;
	for (int32 I = 0; I < int32(ECyclePhase::Count); ++I)
	{
		const float Length = float(Cycle.Seconds[I]) * PerSecond;
		if (Length < 0.5f)
		{
			continue;
		}
		// A small gap keeps neighboring phases apart.
		P.Box(FVector2f(X, At.Y), FVector2f(FMath::Max(1.f, Length - 2.f), Height), I != Live ? PhaseColors[I] : I == int32(ECyclePhase::Wait) ? SignalYellow : P.Accent, 2.f);
		if (bNames)
		{
			const FLinearColor TextColor = I == Live || I < int32(ECyclePhase::Return) ? Carbon : Bone;
			const FSlateFontInfo Font = P.Words(12.f, true);
			const FString Full = FString::Printf(TEXT("%s %.1f"), PhaseNames[I], Cycle.Seconds[I]);
			for (const FString& Label : { Full, FString::Printf(TEXT("%.1f"), Cycle.Seconds[I]) })
			{
				if (P.Measure(Label, Font).X + 14.f < Length)
				{
					P.Text(Label, FVector2f(X + 7.f, At.Y + 0.5f * Height - 8.f), Font, TextColor);
					break;
				}
			}
		}
		X += Length;
	}
	return X;
}

void UJobHud::PaintCycle(FHudPainter& P) const
{
	// Under the load, so the dig in the middle and bottom of the view stays clear.
	constexpr float W = 380.f, H = 218.f, BarLeft = 58.f;
	const FVector2f A(Margin, Margin + 2.f * (262.f + 14.f));
	const FCycleTimer& Timer = Job->GetTimer();
	const FCycleRecord& Current = Timer.GetCurrent();
	const TArray<FCycleRecord>& Finished = Timer.GetFinished();
	const bool bSetup = !Timer.HasStarted() && Machine->GetStartNumber() > 0;
	P.Panel(A, FVector2f(W, H));
	P.Title(*FString::Printf(TEXT("CYCLE %d"), Finished.Num() + 1), A + FVector2f(Pad, 14), W - 2.f * Pad);
	P.Label(Finished.Num() > 0 ? FString::Printf(TEXT("Average work %.1f s"), Timer.Average().Working()) : FString(TEXT("No average yet")), A + FVector2f(W - Pad, 16), EAlign::Right);
	P.Value(Number(bSetup ? Job->GetSetupSeconds() : Current.Total(), 1), TEXT("s"), A + FVector2f(Pad, 42), 34.f, Bone);
	P.Text(Timer.HasStarted() ? PhaseNames[int32(Timer.GetPhase())] : bSetup ? TEXT("SETTING UP") : TEXT("NOT STARTED"), A + FVector2f(W - Pad, 60), P.Caps(14.f, true), !Timer.HasStarted() ? Steel : Timer.GetPhase() == ECyclePhase::Wait ? SignalYellow : P.Accent, EAlign::Right);

	// Both bars share one time scale, so lengths compare.
	const float Left = A.X + BarLeft, Length = W - BarLeft - Pad - 10.f;
	double Longest = FMath::Max(30.0, Current.Total());
	if (Finished.Num() > 0)
	{
		Longest = FMath::Max(Longest, Finished.Last().Total());
	}
	const double Span = 10.0 * FMath::CeilToDouble(Longest / 10.0);
	const float PerSecond = Length / float(Span);
	for (double T = 0.0; T <= Span + 0.1; T += TickEvery(Span))
	{
		const float X = Left + float(T) * PerSecond;
		P.Box(FVector2f(X, A.Y + 104), FVector2f(1, 80), Line);
		P.Label(FString::Printf(TEXT("%.0f s"), T), FVector2f(X, A.Y + 188), EAlign::Center);
	}
	P.Layer += 2;
	P.Label(TEXT("Now"), FVector2f(Left - 8, A.Y + 112), EAlign::Right);
	PaintCycleBar(P, Current, FVector2f(Left, A.Y + 108), 26.f, PerSecond, Timer.HasStarted() ? int32(Timer.GetPhase()) : -1, true);
	P.Label(TEXT("Last"), FVector2f(Left - 8, A.Y + 156), EAlign::Right);
	if (Finished.Num() > 0)
	{
		PaintCycleBar(P, Finished.Last(), FVector2f(Left, A.Y + 152), 24.f, PerSecond, -1, true);
	}
	P.Layer -= 2;
}

void UJobHud::PaintStatus(FHudPainter& P) const
{
	FString Status;
	FLinearColor Dot = Steel;
	if (Job.IsValid() && Job->HasFailed())
	{
		Status = Job->GetFailure();
		Dot = UtilityRed;
	}
	else if (Machine->GetDamage().IsHurting())
	{
		Status = FString::Printf(TEXT("Damage: %s"), Machine->GetDamage().GetCause());
		Dot = UtilityRed;
	}
	else if (Machine->IsLifting())
	{
		Status = TEXT("Pushing too hard: the tracks are off the ground");
		Dot = SignalYellow;
	}
	else if (Machine->IsGivingWay())
	{
		Status = TEXT("Relief valve open: the arm is giving way");
		Dot = SignalYellow;
	}
	else if (Machine->IsSliding())
	{
		Status = Machine->IsDriving() ? TEXT("The tracks are slipping") : TEXT("Pushing too hard: the machine is sliding");
		Dot = SignalYellow;
	}
	else if (Machine->IsAtLimit())
	{
		Status = Machine->IsTrackLimit() ? TEXT("Can't drive there: too steep, a dirt pile or the edge of the site") : TEXT("Arm limit: ground, pit wall or a dirt pile");
		Dot = SignalYellow;
	}
	else if (Machine->GetTruck() && Machine->GetTruck()->IsHeldUp())
	{
		Status = TEXT("The truck is waiting for you to get out of its way");
		Dot = SignalYellow;
	}
	else if (Job.IsValid() && Job->HasQuickFinish())
	{
		Status = FString::Printf(TEXT("Passed. Press %s to finish, or keep improving"), !Machine->IsOnGamepad() ? TEXT("Enter") : Machine->GetTruck() ? TEXT("Menu") : TEXT("A"));
		Dot = GoodGreen;
	}
	else if (Job.IsValid() && Job->GetStage() == EJobStage::Working && Job->IsTooWide())
	{
		Status = TEXT("Too much dug outside the lines to pass. Fill it back in, or restart");
		Dot = UtilityRed;
	}
	else if (Machine->IsDriving())
	{
		Status = Machine->IsBucketInGround() ? TEXT("Driving with the bucket in the ground") : Job->GetStage() == EJobStage::Ready && Machine->GetStartNumber() > 0 ? TEXT("Get into position to dig the marked area") : Machine->GetTruck() ? TEXT("Driving. The truck pulls up beside you when you stop") : TEXT("Driving");
		Dot = P.Accent;
	}
	else if (Job.IsValid() && Job->GetStage() == EJobStage::Ready)
	{
		Status = Machine->GetStartNumber() > 0 ? TEXT("Get into position to dig the marked area") : TEXT("The clock starts when the bucket enters the ground");
	}
	else if (Job.IsValid() && Job->GetStage() == EJobStage::Working)
	{
		Dot = P.Accent;
		switch (Job->GetTimer().GetPhase())
		{
		case ECyclePhase::Dig: Status = TEXT("Digging to grade"); break;
		case ECyclePhase::Swing: Status = Machine->GetTruck() ? TEXT("Loaded, swinging to the truck") : TEXT("Loaded, swinging to the pile"); break;
		case ECyclePhase::Dump: Status = Machine->GetTruck() ? TEXT("Dumping into the truck") : TEXT("Dumping on the pile"); break;
		case ECyclePhase::Return: Status = TEXT("Returning to the pit"); break;
		default:
			Status = AExcavator::IsShortDemo() ? TEXT("Short demo: the truck leaves after 2 buckets") : TEXT("Waiting for the truck to come back");
			Dot = SignalYellow;
			break;
		}
	}
	if (!Status.IsEmpty())
	{
		Status = Status.ToUpper();
		const FSlateFontInfo Font = P.Caps(13.f, true);
		const float W = P.Measure(Status, Font).X + 58.f;
		const FVector2f A(0.5f * (P.Width - W), Margin);
		P.Panel(A, FVector2f(W, 40));
		P.Layer += 1;
		P.Box(A + FVector2f(18, 16), FVector2f(9, 9), Dot);
		P.Layer -= 1;
		P.Text(Status, A + FVector2f(38, 10), Font, Bone);
	}
	const float Y = P.Height - Margin - 20.f;
	const FSlateFontInfo Font = P.Words(12.f);
	// Only before the job starts. The controls themselves are in the pause menu.
	if (Job.IsValid() && Job->GetStage() == EJobStage::Ready)
	{
		const FString Hint = Machine->IsOnGamepad() ? TEXT("Menu button: pause and controls") : TEXT("Esc: pause and controls");
		P.Panel(FVector2f(Margin, Y - 7.f), FVector2f(P.Measure(Hint, Font).X + 36.f, 30));
		P.Text(Hint, FVector2f(Margin + 18.f, Y - 1.f), Font, Bone);
	}
	if (Now.Fps > 0.0 && Job.IsValid())
	{
		const FString Speed = FString::Printf(TEXT("VizDig by %s     %.0f fps   %.1f ms GPU   %s grains awake"), Author, Now.Fps, Now.GpuMs, *FText::AsNumber(Job->GetPit()->Soil->GetLoad().NumAwake).ToString());
		const float SpeedWidth = P.Measure(Speed, Font).X + 28.f;
		P.Panel(FVector2f(P.Width - Margin - SpeedWidth, Y - 7.f), FVector2f(SpeedWidth, 30));
		P.Text(Speed, FVector2f(P.Width - Margin - 14.f, Y - 1.f), Font, Steel, EAlign::Right);
	}
}

void UJobHud::PaintBrief(FHudPainter& P) const
{
	if (!Job.IsValid() || Job->GetStage() != EJobStage::Ready || AExcavator::IsScripted())
	{
		return;
	}
	const FString Depth = Job->Slope != 0.0 ? FString::Printf(TEXT("%.0f cm deep in the middle, with a %.0f%% slope"), Job->Depth, FMath::Abs(Job->Slope)) : FString::Printf(TEXT("%.0f cm deep"), Job->Depth);
	const FString Task = FString::Printf(TEXT("Dig the %s %s. Turn %.0f%% of it green."), Job->IsTrench() ? TEXT("trench") : TEXT("box"), *Depth, Job->PassMark);
	TArray<FString> Rules = {
		FString::Printf(TEXT("Green is within %g cm of the right depth. Yellow is still too high, and red is too deep."), Job->Tolerance),
		FString(TEXT("Stay inside the lines, and don't hit anything.")) };
	if (const TOptional<double> Left = Job->GetTimeLeft())
	{
		Rules[1] += FString::Printf(TEXT(" The time limit is %s. Under %s earns full points for speed."), *Clock(*Left), *Clock(Job->ParTime));
	}
	const FSlateFontInfo Big = P.Words(20.f, true), Small = P.Words(13.f);
	float W = P.Measure(Task, Big).X;
	for (const FString& Rule : Rules)
	{
		W = FMath::Max(W, P.Measure(Rule, Small).X);
	}
	W += 56.f;
	const FVector2f A(0.5f * (P.Width - W), Margin + 52.f);
	P.Panel(A, FVector2f(W, 112));
	P.Text(Task, A + FVector2f(0.5f * W, 14), Big, Bone, EAlign::Center);
	for (int32 I = 0; I < Rules.Num(); ++I)
	{
		P.Text(Rules[I], A + FVector2f(0.5f * W, 54.f + 24.f * I), Small, Steel, EAlign::Center);
	}
}

void UJobHud::PaintDepths(FHudPainter& P) const
{
	const APlayerController* Player = GetOwningPlayer();
	const FSoilHeightfield& Ground = Job->GetGround();
	if (!Player || !Job->IsOverlayShown() || Ground.Size.X == 0)
	{
		return;
	}
	const FTransform Pit = Job->GetPit()->Soil->GetComponentTransform();
	const FGradeTarget Target = Job->GetTarget();
	const FVector Bucket = Pit.InverseTransformPosition(Machine->GetBucketLocation());
	TArray<FBox2f, TInlineAllocator<5>> Taken;
	for (const FVector2D& Share : { FVector2D(0.5, 0.5), FVector2D(0.15, 0.12), FVector2D(0.85, 0.12), FVector2D(0.15, 0.88), FVector2D(0.85, 0.88) })
	{
		const FVector2D At = FMath::Lerp(Target.Area.Min, Target.Area.Max, Share);
		const FIntPoint Cell(((At - Ground.OriginM) / Ground.CellSizeM).IntPoint());
		if (Cell.X < 0 || Cell.Y < 0 || Cell.X >= Ground.Size.X || Cell.Y >= Ground.Size.Y || FVector2D::Distance(At * 100.0, FVector2D(Bucket)) < 110.0)
		{
			continue;
		}
		const double Height = Ground.HeightsM[Cell.X + Ground.Size.X * Cell.Y];
		const double Error = 100.0 * (Height - Target.HeightAt(At));
		FVector2D Screen;
		if (!Player->ProjectWorldLocationToScreen(Pit.TransformPosition(FVector(At, Height) * 100.0), Screen, true))
		{
			continue;
		}
		int32 ViewX = 1, ViewY = 1;
		Player->GetViewportSize(ViewX, ViewY);
		const FVector2f Spot(float(Screen.X / ViewX) * P.Width, float(Screen.Y / ViewY) * P.Height);
		const FString Text = FMath::Abs(Error) <= Job->Tolerance ? FString(TEXT("On grade")) : FString::Printf(TEXT("%s %.0f cm"), Error > 0.0 ? TEXT("Cut") : TEXT("Too deep"), FMath::Abs(Error));
		const FSlateFontInfo Font = P.Words(12.f, true);
		const float W = P.Measure(Text, Font).X + 32.f;
		const FVector2f Tag = Spot + FVector2f(-0.5f * W, -46.f);
		// From far away there is only room for some of them.
		const FBox2f Room(Tag - FVector2f(6, 2), Tag + FVector2f(W + 6, 26));
		if (Taken.ContainsByPredicate([&](const FBox2f& Other) { return Other.Intersect(Room); }))
		{
			continue;
		}
		Taken.Add(Room);
		P.Box(FVector2f(Spot.X - 0.75f, Tag.Y + 24), FVector2f(1.5f, 22), Bone);
		P.Box(Tag, FVector2f(W, 24), Carbon.CopyWithNewOpacity(0.85f), 4.f);
		P.Layer += 1;
		P.Box(Tag + FVector2f(8, 8), FVector2f(9, 9), GradeColor(Error, Job->Tolerance), 2.f);
		P.Layer -= 1;
		P.Text(Text, Tag + FVector2f(23, 4), Font, Bone);
	}
}

void UJobHud::PaintReport(FHudPainter& P) const
{
	P.Layer += 4;
	const FCycleTimer& Timer = Job->GetTimer();
	const FCycleRecord Average = Timer.Average();
	const FGradeResult& Grade = Job->GetResult();
	constexpr float W = 1180.f, H = 780.f, Edge = 36.f, Inner = W - 2.f * Edge;
	// Two columns: numbers on the left, and the ground on the right.
	constexpr float MapW = 280.f, LeftW = Inner - MapW - 48.f;
	const FVector2f A = FVector2f(0.5f * (P.Width - W), 0.5f * (P.Height - H)) + FVector2f(Edge, 0);
	P.Panel(A - FVector2f(Edge, 0), FVector2f(W, H), 0.95f);

	// What happened, and the score.
	const bool bPassed = Job->HasPassed(), bFailed = Job->HasFailed();
	P.Title(TEXT("JOB REPORT"), A + FVector2f(0, 28));
	P.Text(FString::Printf(TEXT("VizDig by %s"), Author), A + FVector2f(130, 28), P.Words(13.f), Steel);
	const FString Headline = bFailed ? TEXT("FAILED: ") + Job->GetFailure().ToUpper() : bPassed ? FString(TEXT("PASSED"))
		: 100.0 * Grade.InTolerance < Job->PassMark ? FString::Printf(TEXT("NOT PASSED: %s%% GREEN, YOU NEED %.0f%%"), *Green(Grade.InTolerance), Job->PassMark) : FString(TEXT("NOT PASSED: TOO MUCH DUG OUTSIDE THE LINES"));
	float HeadlineSize = 28.f;
	while (HeadlineSize > 16.f && P.Measure(Headline, P.Words(HeadlineSize, true)).X > Inner - 200.f)
	{
		HeadlineSize -= 2.f;
	}
	const float HeadlineWidth = P.Middle(Headline, A + FVector2f(0, 74), P.Words(HeadlineSize, true), bFailed ? UtilityRed : bPassed ? GoodGreen : Bone);
	if (bPassed)
	{
		const FVector2f Tick = A + FVector2f(HeadlineWidth + 20, 61);
		P.Box(Tick, FVector2f(26, 26), GoodGreen, 2.f);
		FSlateDrawElement::MakeLines(P.Out, P.Layer + 4, P.At(Tick, FVector2f(26, 26)), TArray<FVector2f>{ { 7.f, 13.5f }, { 11.5f, 18.f }, { 19.f, 9.f } }, ESlateDrawEffect::None, Carbon, true, 3.f);
	}
	const EMachinePart Worst = Machine->GetDamage().GetWorst();
	const double Wear = 100.0 * Machine->GetDamage().GetWear(Worst);
	const FString Damage = Wear < 0.5 ? FString(TEXT("No damage to the machine")) : FString::Printf(TEXT("Worst damage: %s, %.0f%%"), *FString(FMachineDamage::GetName(Worst)).ToLower(), Wear);
	const FString Which = Job->GetPitNumber() > 0 ? FString::Printf(TEXT("Level %d, pit %d"), Job->GetPitLevel(), Job->GetPitNumber()) : FString(TEXT("Standard pit"));
	P.Label(FString::Printf(TEXT("%s     %s, full speed points under %s     %s"), *Which, *Clock(Timer.GetElapsed()), *Clock(Job->ParTime), Job->GetFailureCause().IsEmpty() ? *Damage : *Job->GetFailureCause()), A + FVector2f(0, 102));
	const FJobScore Score = Job->GetScore();
	P.Label(TEXT("Score"), A + FVector2f(Inner, 28), EAlign::Right);
	P.Value(bFailed ? FString(TEXT("\u2013")) : Number(Score.Total(), 0), TEXT("/ 100"), A + FVector2f(Inner, 44), 38.f, Bone, EAlign::Right);
	if (!bFailed)
	{
		P.Label(FString::Printf(TEXT("Accuracy %.0f/70   Care %.0f/10   Speed %.0f/20"), Score.Accuracy, Score.Care, Score.Speed), A + FVector2f(Inner, 102), EAlign::Right);
	}
	P.Box(A + FVector2f(0, 134), FVector2f(Inner, 1), Line);

	// Headline numbers. The last one lines up with the ground below it.
	const auto Tile = [&](int32 I, const FString& Name, const FString& Value, const TCHAR* Unit, const FString& Note)
	{
		const FVector2f At = A + FVector2f(I * (LeftW + 48.f) / 4.f, 152);
		P.Label(Name, At);
		P.Value(Value, Unit, At + FVector2f(0, 18), 30.f, Bone);
		P.Label(Note, At + FVector2f(0, 66));
	};
	Tile(0, TEXT("RMS grade error"), Number(Grade.RmsCm, 1), TEXT("cm"), FString::Printf(TEXT("from %.1f cm"), Job->GetStartRmsCm()));
	Tile(1, FString::Printf(TEXT("Green, within %g cm"), Job->Tolerance), Green(Grade.InTolerance), TEXT("%"), FString::Printf(TEXT("%.0f%% to pass"), Job->PassMark));
	Tile(2, TEXT("Dug outside the lines"), Number(Grade.OutsideM3, 2), TEXT("m\u00B3"), FString::Printf(TEXT("%.2f m\u00B3 or less to pass"), Job->GetOutsideLimitM3()));
	Tile(3, TEXT("Moved"), Tonnes(Job->GetMovedKg()), TEXT("t"), FString::Printf(TEXT("%.0f t/h"), Job->GetTonnesPerHour()));
	Tile(4, TEXT("Average work cycle"), Number(Average.Working(), 1), TEXT("s"), FString::Printf(TEXT("%.0f%% bucket fill"), 100.0 * Job->FillFactor(Average.LoadKg)));
	P.Box(A + FVector2f(0, 254), FVector2f(Inner, 1), Line);

	PaintCompare(P, A + FVector2f(0, 274), LeftW);

	// The latest cycles, on one time scale.
	const TArray<FCycleRecord>& Cycles = Timer.GetFinished();
	const FVector2f C = A + FVector2f(0, 444);
	constexpr float BarLeft = 34.f, BarW = LeftW - BarLeft - 96.f, RowH = 28.f, RowsAt = 32.f;
	constexpr int32 MaxRows = 7;
	const int32 First = FMath::Max(0, Cycles.Num() - MaxRows);
	P.Title(First > 0 ? *FString::Printf(TEXT("LAST %d OF %d CYCLES"), MaxRows, Cycles.Num()) : TEXT("CYCLES"), C);
	P.Label(TEXT("Load"), C + FVector2f(LeftW, 1), EAlign::Right);
	double Longest = 10.0;
	bool bWaited = false;
	for (int32 I = First; I < Cycles.Num(); ++I)
	{
		Longest = FMath::Max(Longest, Cycles[I].Total());
		bWaited |= Cycles[I].Seconds[int32(ECyclePhase::Wait)] > 0.05;
	}
	float KeyX = 230.f;
	for (int32 I = 0; I < int32(ECyclePhase::Count); ++I)
	{
		if (I != int32(ECyclePhase::Wait) || bWaited)
		{
			P.Box(C + FVector2f(KeyX, 4), FVector2f(10, 10), PhaseColors[I], 2.f);
			KeyX += 16.f + P.Label(PhaseNames[I], C + FVector2f(KeyX + 16, 1)) + 18.f;
		}
	}
	if (Cycles.Num() == 0)
	{
		P.Label(TEXT("No full cycle was finished"), C + FVector2f(0, RowsAt + 4));
	}
	else
	{
		const double Span = 10.0 * FMath::CeilToDouble(Longest / 10.0);
		const float PerSecond = BarW / float(Span), RowsH = RowH * (Cycles.Num() - First);
		for (double T = 0.0; T <= Span + 0.1; T += TickEvery(Span))
		{
			const float X = C.X + BarLeft + float(T) * PerSecond;
			P.Box(FVector2f(X, C.Y + RowsAt - 2), FVector2f(1, RowsH + 4), Line);
			P.Label(FString::Printf(TEXT("%.0f s"), T), FVector2f(X, C.Y + RowsAt + RowsH + 5), EAlign::Center);
		}
		P.Layer += 2;
		for (int32 I = First; I < Cycles.Num(); ++I)
		{
			const float Y = C.Y + RowsAt + RowH * (I - First + 0.5f);
			P.Middle(FString::FromInt(I + 1), FVector2f(C.X + BarLeft - 12, Y), P.Digits(13.f), Bone, EAlign::Right);
			PaintCycleBar(P, Cycles[I], FVector2f(C.X + BarLeft, Y - 11), 22.f, PerSecond, -1, true);
			P.Middle(FString::Printf(TEXT("%.2f t"), Cycles[I].LoadKg / 1000.0), FVector2f(C.X + LeftW, Y), P.Digits(13.f), Bone, EAlign::Right);
		}
		P.Layer -= 2;
	}

	// The finished ground.
	const FVector2f M = A + FVector2f(Inner - MapW, 274);
	P.Title(TEXT("FINISHED GROUND"), M);
	PaintMap(P, M + FVector2f(0, 32), MapW);
	PaintMapKey(P, M + FVector2f(0, 32 + MapHeight(MapW) + 12), MapW);

	P.Box(A + FVector2f(0, H - 54), FVector2f(Inner, 1), Line);
	const FString Saved = Job->GetReportPath().IsEmpty() ? FString(TEXT("The report could not be saved.")) : FString::Printf(TEXT("Saved as %s"), *FPaths::GetCleanFilename(Job->GetReportPath()));
	P.Text(Saved, A + FVector2f(0, H - 37), P.Words(12.f), Steel);
	const bool bPad = Machine->IsOnGamepad();
	const FString Next = bPassed && Job->GetPitNumber() > 0 && AExcavator::GetLevel() > Job->GetPitLevel() ? FString::Printf(TEXT("%s for level %d"), bPad ? TEXT("A") : TEXT("Enter"), AExcavator::GetLevel()) : FString::Printf(TEXT("%s to dig again"), bPad ? TEXT("A") : TEXT("Enter"));
	P.Text(FString::Printf(TEXT("%s     %s: level %d     %s for more"), *Next, bPad ? TEXT("D-pad left/right") : TEXT("Left/Right"), AExcavator::GetLevel(), bPad ? TEXT("Menu") : TEXT("Esc")), A + FVector2f(Inner, H - 38), P.Words(13.f, true), Bone, EAlign::Right);
	P.Layer -= 4;
}

void AExcavatorHUD::BeginPlay()
{
	Super::BeginPlay();
	APlayerController* Player = GetOwningPlayerController();
	UClass* Styled = LoadClass<UJobHud>(nullptr, TEXT("/Game/VizDig/UI/WBP_JobHud.WBP_JobHud_C"));
	if (Player && Player->IsLocalController())
	{
		Display = CreateWidget<UJobHud>(Player, Styled ? Styled : UJobHud::StaticClass());
		Display->AddToViewport();
	}
}

void AExcavatorHUD::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (APlayerController* Player = GetOwningPlayerController(); Player && AExcavator::IsAsked(*Player, EOperatorCommand::Pause))
	{
		UPauseMenu::Open(*Player);
	}
}
