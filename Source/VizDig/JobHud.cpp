#include "JobHud.h"

#include "Algo/AnyOf.h"
#include "Brushes/SlateColorBrush.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "CycleTimer.h"
#include "DumpTruck.h"
#include "DynamicRHI.h"
#include "Engine/FontFace.h"
#include "Engine/Texture2D.h"
#include "EngineUtils.h"
#include "Excavator.h"
#include "Fonts/CompositeFont.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "GradeJob.h"
#include "Misc/Paths.h"
#include "SoilPit.h"
#include "Styling/CoreStyle.h"
#include "TextureResource.h"
#include "UObject/ConstructorHelpers.h"
#include "UnrealClient.h"

namespace
{
	FLinearColor Hex(const TCHAR* Code, float Alpha = 1.f)
	{
		FLinearColor Out(FColor::FromHex(Code));
		Out.A = Alpha;
		return Out;
	}

	// The Nascori palette.
	const FLinearColor Carbon = Hex(TEXT("161819"));
	const FLinearColor Graphite = Hex(TEXT("272A2D"));
	const FLinearColor Bone = Hex(TEXT("E8E5DC"));
	const FLinearColor NasaOrange = Hex(TEXT("FC6328"));
	const FLinearColor UtilityRed = Hex(TEXT("D74949"));
	const FLinearColor SignalYellow = Hex(TEXT("EBC34C"));
	const FLinearColor Steel = Hex(TEXT("858E96"));

	/** Grade reads as a traffic light: yellow is still to cut, green is on grade, red is too deep. Green is only used for that, and isn't in the palette. */
	const FLinearColor GoodGreen = Hex(TEXT("3DB66B"));
	const FLinearColor MuchToCut = Hex(TEXT("B98A1F"));
	const FLinearColor DeepRed = Hex(TEXT("A32A2A"));

	const FLinearColor Line = Hex(TEXT("858E96"), 0.3f);
	/** The phases come in order, so they are steps from Bone down through Steel. The accent marks the live one. */
	const FLinearColor PhaseColors[] = { Bone, Hex(TEXT("B4B6B4")), Steel, Hex(TEXT("5C646B")), Hex(TEXT("3A3F43")) };
	const TCHAR* PhaseNames[] = { TEXT("DIG"), TEXT("SWING"), TEXT("DUMP"), TEXT("RETURN"), TEXT("WAIT") };
	static_assert(UE_ARRAY_COUNT(PhaseColors) == int32(ECyclePhase::Count) && UE_ARRAY_COUNT(PhaseNames) == int32(ECyclePhase::Count));

	constexpr float Margin = 28.f;
	constexpr float Pad = 20.f;

	/** Capitals, except for units. */
	FString Capitals(const FString& Text)
	{
		static const TCHAR* Units[] = { TEXT("cm"), TEXT("m\u00B3"), TEXT("s"), TEXT("t"), TEXT("t/h") };
		TArray<FString> Words;
		Text.ParseIntoArray(Words, TEXT(" "), false);
		for (FString& Word : Words)
		{
			const bool bUnit = Algo::AnyOf(Units, [&](const TCHAR* Unit) { return Word.Equals(Unit, ESearchCase::CaseSensitive); });
			Word = bUnit ? Word : Word.ToUpper();
		}
		return FString::Join(Words, TEXT(" "));
	}

	FString Number(double V, int32 Digits) { return FString::Printf(TEXT("%.*f"), Digits, V); }
	/** Small areas and volumes shouldn't read "-0.0". */
	FString Tonnes(double Kg) { return Number(FMath::Max(0.0, Kg) / 1000.0, 1); }
}

enum class EAlign : uint8 { Left, Center, Right };

/** Draws in a space 1080 units tall, whatever the window's size. */
struct FHudPainter
{
	const FGeometry& Geometry;
	FSlateWindowElementList& Out;
	int32 Layer;
	float Scale;
	float Width;
	float Height;
	TSharedPtr<const FCompositeFont> NumberFont;
	FLinearColor Accent;
	float PanelOpacity;

	FSlateFontInfo Words(float Size, bool bBold = false) const { return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", FMath::RoundToInt(Size)); }
	FSlateFontInfo Digits(float Size) const
	{
		return NumberFont ? FSlateFontInfo(NumberFont, Size, TEXT("Bold")) : FCoreStyle::GetDefaultFontStyle("Mono", FMath::RoundToInt(Size));
	}

	FPaintGeometry At(const FVector2f& Position, const FVector2f& Size) const { return Geometry.ToPaintGeometry(Size, FSlateLayoutTransform(Scale, Position * Scale)); }

	void Box(const FVector2f& Position, const FVector2f& Size, const FLinearColor& Color, float Radius = 0.f)
	{
		static const FSlateColorBrush Square(FLinearColor::White);
		static const FSlateRoundedBoxBrush Small(FLinearColor::White, 2.f), Medium(FLinearColor::White, 4.f), Large(FLinearColor::White, 12.f);
		const FSlateBrush* Brush = &Square;
		if (Radius > 0.f)
		{
			Brush = Radius <= 2.f ? &Small : Radius <= 4.f ? &Medium : &Large;
		}
		if (Size.X > 0.f && Size.Y > 0.f)
		{
			FSlateDrawElement::MakeBox(Out, Layer + 1, At(Position, Size), Brush, ESlateDrawEffect::None, Color);
		}
	}

	void Panel(const FVector2f& Position, const FVector2f& Size, float Opacity = -1.f)
	{
		static const FSlateRoundedBoxBrush Rim(FLinearColor::White, 3.f, Line, 1.f);
		FSlateDrawElement::MakeBox(Out, Layer, At(Position, Size), &Rim, ESlateDrawEffect::None, Carbon.CopyWithNewOpacity(Opacity < 0.f ? PanelOpacity : Opacity));
		// Registration marks at the corners.
		constexpr float Reach = 9.f;
		for (const float X : { 0.f, 1.f })
		{
			for (const float Y : { 0.f, 1.f })
			{
				Box(Position + FVector2f(X * (Size.X - Reach), Y * (Size.Y - 2.f)), FVector2f(Reach, 2.f), Bone);
				Box(Position + FVector2f(X * (Size.X - 2.f), Y * (Size.Y - Reach)), FVector2f(2.f, Reach), Bone);
			}
		}
	}

	FVector2f Measure(const FString& Text, const FSlateFontInfo& Font) const
	{
		// Letters are spaced for the size they are drawn at, so measure at that size.
		const float Drawn = Scale * Geometry.Scale;
		return FVector2f(FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Text, Font, Drawn)) / Drawn;
	}

	/** Position is the text's top left, top middle or top right. Returns the width. */
	float Text(const FString& Words, const FVector2f& Position, const FSlateFontInfo& Font, const FLinearColor& Color, EAlign Align = EAlign::Left)
	{
		const FVector2f Size = Measure(Words, Font);
		const float X = Position.X - (Align == EAlign::Left ? 0.f : Align == EAlign::Center ? 0.5f * Size.X : Size.X);
		FSlateDrawElement::MakeText(Out, Layer + 3, At(FVector2f(X, Position.Y), Size), Words, Font, ESlateDrawEffect::None, Color);
		return Size.X;
	}

	/** A number with its unit, sharing a baseline. Returns the width. */
	float Value(const FString& Digits_, const TCHAR* Unit, const FVector2f& Position, float Size, const FLinearColor& Color, EAlign Align = EAlign::Left)
	{
		const FSlateFontInfo Big = Digits(Size), Little = Words(FMath::Max(11.f, Size * 0.42f));
		const TSharedRef<FSlateFontMeasure> Service = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
		const float BigWidth = Measure(Digits_, Big).X, Total = BigWidth + Size * 0.16f + Measure(Unit, Little).X;
		const float X = Position.X - (Align == EAlign::Left ? 0.f : Align == EAlign::Center ? 0.5f * Total : Total);
		Text(Digits_, FVector2f(X, Position.Y), Big, Color);
		// Baseline is negative: the distance up from the bottom of the line.
		const float Down = (Service->GetMaxCharacterHeight(Big) + Service->GetBaseline(Big)) - (Service->GetMaxCharacterHeight(Little) + Service->GetBaseline(Little));
		Text(Unit, FVector2f(X + BigWidth + Size * 0.16f, Position.Y + Down), Little, Steel);
		return Total;
	}

	/** Spaced capitals, for names of things. */
	FSlateFontInfo Caps(float Size, bool bBold = false) const
	{
		FSlateFontInfo Font = Words(Size, bBold);
		Font.LetterSpacing = 90;
		return Font;
	}

	float Label(const FString& Words_, const FVector2f& Position, EAlign Align = EAlign::Left, const FLinearColor& Color = Steel) { return Text(Capitals(Words_), Position, Caps(11.f), Color, Align); }

	/** A section's name, with a rule under it when Length is given. */
	void Title(const TCHAR* Words_, const FVector2f& Position, float Length = 0.f)
	{
		Box(Position + FVector2f(0, 2), FVector2f(4, 13), Accent);
		Text(Words_, Position + FVector2f(12, 0), Caps(12.f, true), Bone);
		Box(Position + FVector2f(0, 23), FVector2f(Length, 1), Line);
	}

	void Bar(const FVector2f& Position, float Length, float Share, const FLinearColor& Color, float Thick = 8.f)
	{
		Box(Position, FVector2f(Length, Thick), Graphite, 2.f);
		Layer += 1;
		if (Share > 0.004f)
		{
			Box(Position, FVector2f(FMath::Max(2.f, Length * FMath::Min(Share, 1.f)), Thick), Color, 2.f);
		}
		Layer -= 1;
	}

	void Outline(const FVector2f& Low, const FVector2f& High, const FLinearColor& Color, float Thick)
	{
		TArray<FVector2f> Points = { Low, FVector2f(High.X, Low.Y), High, FVector2f(Low.X, High.Y), Low };
		FSlateDrawElement::MakeLines(Out, Layer + 2, At(FVector2f::ZeroVector, FVector2f(Width, Height)), MoveTemp(Points), ESlateDrawEffect::None, Color, true, Thick);
	}
};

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
}

void UJobHud::UpdateMap()
{
	const FSoilHeightfield& Ground = Job->GetGround();
	if (Ground.Version == MapVersion || Ground.Size.X == 0)
	{
		return;
	}
	MapVersion = Ground.Version;
	if (!Map)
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
		// Ground outside the area is only shown as relief.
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
	if (!Machine.IsValid())
	{
		return Layer;
	}
	const FVector2f Local(Geometry.GetLocalSize());
	const float Scale = Local.Y / 1080.f * Size;
	FHudPainter P{ Geometry, Out, Layer + 1, Scale, Local.X / Scale, Local.Y / Scale, NumberFont, Accent, PanelOpacity };
	const bool bDone = Job.IsValid() && Job->GetStage() == EJobStage::Done;
	if (Job.IsValid() && !bDone)
	{
		PaintDepths(P);
		P.Layer += 8;
		PaintGrade(P);
		PaintLoad(P);
		PaintMapPanel(P);
		PaintDepthGauge(P);
		PaintCycle(P);
	}
	PaintStatus(P);
	if (bDone)
	{
		PaintReport(P);
	}
	return P.Layer + 12;
}

void UJobHud::PaintGrade(FHudPainter& P) const
{
	const FVector2f A(Margin, Margin);
	constexpr float W = 380.f;
	P.Panel(A, FVector2f(W, 262.f));
	P.Title(TEXT("GRADE"), A + FVector2f(Pad, 14), W - 2.f * Pad);
	P.Label(FString::Printf(TEXT("Target %.0f cm deep, \u00B1%.0f cm"), Job->Depth, Job->Tolerance), A + FVector2f(W - Pad, 16), EAlign::Right);
	P.Value(Number(Now.RmsCm, 1), TEXT("cm"), A + FVector2f(Pad, 42), 40.f, Bone);
	P.Label(TEXT("RMS grade error"), A + FVector2f(Pad, 104));
	P.Value(Number(100.0 * Now.InTolerance, 0), TEXT("%"), A + FVector2f(W - Pad, 42), 40.f, Bone, EAlign::Right);
	P.Label(TEXT("In tolerance"), A + FVector2f(W - Pad, 104), EAlign::Right);

	const FVector2f BarAt = A + FVector2f(Pad, 138);
	const float Length = W - 2.f * Pad, GoalX = Length * float(Job->Goal / 100.0);
	P.Bar(BarAt, Length, float(Now.InTolerance), P.Accent);
	P.Layer += 2;
	P.Box(BarAt + FVector2f(GoalX - 1.f, -4), FVector2f(2, 16), Bone);
	P.Layer -= 2;
	P.Label(FString::Printf(TEXT("Goal %.0f%%"), Job->Goal), BarAt + FVector2f(GoalX, 14), EAlign::Center);

	const auto Volume = [&](float X, const FLinearColor& Color, const TCHAR* Name, double M3)
	{
		P.Box(A + FVector2f(X, 199), FVector2f(10, 10), Color, 2.f);
		P.Label(Name, A + FVector2f(X + 17, 194));
		P.Value(Number(M3, 2), TEXT("m\u00B3"), A + FVector2f(X, 214), 19.f, Bone);
	};
	Volume(Pad, SignalYellow, TEXT("Cut left"), Now.CutM3);
	Volume(W * 0.5f + 10, UtilityRed, TEXT("Too deep"), Now.FillM3);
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
	P.Box(A + FVector2f(Pad, 182), FVector2f(Length, 1), Line);
	P.Label(TEXT("Moved"), A + FVector2f(Pad, 194));
	P.Value(Tonnes(Now.MovedKg), TEXT("t"), A + FVector2f(Pad, 211), 21.f, Bone);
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
	P.Label(TEXT("30 cm too deep"), At + FVector2f(0, 12));
	P.Label(TEXT("On grade"), At + FVector2f(0.5f * Width, 12), EAlign::Center);
	P.Label(TEXT("30 cm to cut"), At + FVector2f(Width, 12), EAlign::Right);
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
	P.Title(TEXT("CUT AND FILL"), A + FVector2f(Pad, 14), W - 2.f * Pad);
	P.Label(TEXT("Scanned live, from above"), A + FVector2f(W - Pad, 16), EAlign::Right);
	PaintMap(P, A + FVector2f(Pad, 46), W - 2.f * Pad);
	PaintMapKey(P, A + FVector2f(Pad, 46 + MapHeight(W - 2.f * Pad) + 14), W - 2.f * Pad);
}

void UJobHud::PaintDepthGauge(FHudPainter& P) const
{
	constexpr float W = 400.f, H = 196.f, Range = 40.f, Tall = 124.f;
	const FVector2f A(P.Width - Margin - W, Margin + MapPanelHeight() + 14);
	P.Panel(A, FVector2f(W, H));
	P.Title(TEXT("BUCKET"), A + FVector2f(Pad, 14), W - 2.f * Pad);
	const bool bAssistOn = Machine->IsAssistOn();
	P.Label(bAssistOn ? TEXT("Grade assist on") : TEXT("Grade assist off"), A + FVector2f(W - Pad, 16), EAlign::Right, bAssistOn ? P.Accent : Steel);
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

void UJobHud::PaintCompare(FHudPainter& P, const FVector2f& At, float Width) const
{
	const FJobRun Run = Job->GetRun();
	struct FRow { const TCHAR* Name; TOptional<FJobRun> Run; bool bThis; };
	const FRow Rows[] = {
		{ Job->WasScripted() ? TEXT("This run (script)") : Job->WasAssisted() ? TEXT("You, with assist") : TEXT("You, this run"), Run, true },
		{ TEXT("Your best before"), Job->GetPersonBest(), false },
		{ TEXT("Best with assist"), Job->GetAssistBest(), false },
		{ TEXT("Script's best"), Job->GetScriptBest(), false } };
	P.Title(TEXT("SCORE"), At);
	P.Label(TEXT("Error"), At + FVector2f(Width - 190, 0), EAlign::Right);
	P.Label(TEXT("In tol."), At + FVector2f(Width - 95, 0), EAlign::Right);
	P.Label(TEXT("Time"), At + FVector2f(Width, 0), EAlign::Right);
	float Y = 28.f;
	for (const FRow& Row : Rows)
	{
		const FVector2f A = At + FVector2f(0, Y);
		P.Label(Row.Name, A + FVector2f(0, 2), EAlign::Left, Row.bThis ? Bone : Steel);
		if (Row.Run.IsSet())
		{
			const FJobRun& R = *Row.Run;
			P.Bar(A + FVector2f(150, 6), 150, float(R.Score / 100.0), Row.bThis ? P.Accent : Steel);
			P.Text(Number(R.Score, 0), A + FVector2f(334, 0), P.Digits(13.f), Bone, EAlign::Right);
			P.Text(Number(R.RmsCm, 1) + TEXT(" cm"), A + FVector2f(Width - 190, 0), P.Digits(12.f), Bone, EAlign::Right);
			P.Text(Number(100.0 * R.InTolerance, 0) + TEXT("%"), A + FVector2f(Width - 95, 0), P.Digits(12.f), Bone, EAlign::Right);
			P.Text(Number(R.Seconds, 0) + TEXT(" s"), A + FVector2f(Width, 0), P.Digits(12.f), Bone, EAlign::Right);
		}
		else
		{
			P.Label(TEXT("No run yet"), A + FVector2f(150, 2));
		}
		Y += 26.f;
	}
	const FJobScore S = Job->GetScore();
	P.Label(FString::Printf(TEXT("Accuracy %.0f / 70     Care %.0f / 10     Speed %.0f / 20"), S.Accuracy, S.Care, S.Speed), At + FVector2f(0, Y + 4));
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
	constexpr float W = 1080.f, H = 138.f;
	const FVector2f A(0.5f * (P.Width - W), P.Height - Margin - 40.f - H);
	const FCycleTimer& Timer = Job->GetTimer();
	const FCycleRecord& Current = Timer.GetCurrent();
	const TArray<FCycleRecord>& Finished = Timer.GetFinished();
	P.Panel(A, FVector2f(W, H));
	P.Title(TEXT("CYCLE"), A + FVector2f(Pad, 14), 150.f);
	P.Text(FString::FromInt(Finished.Num() + 1), A + FVector2f(Pad + 88, 12), P.Digits(13.f), Bone);
	P.Value(Number(Current.Total(), 1), TEXT("s"), A + FVector2f(Pad, 38), 34.f, Bone);
	P.Text(Timer.HasStarted() ? PhaseNames[int32(Timer.GetPhase())] : TEXT("NOT STARTED"), A + FVector2f(Pad, 96), P.Caps(14.f, true), !Timer.HasStarted() ? Steel : Timer.GetPhase() == ECyclePhase::Wait ? SignalYellow : P.Accent);

	// Both bars share one time scale, so lengths compare.
	const float Left = A.X + 240.f, Length = W - 240.f - 170.f;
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
		P.Box(FVector2f(X, A.Y + 34), FVector2f(1, 84), Line);
		P.Label(FString::Printf(TEXT("%.0f s"), T), FVector2f(X, A.Y + 14), EAlign::Center);
	}
	P.Layer += 2;
	P.Label(TEXT("Now"), FVector2f(Left - 12, A.Y + 48), EAlign::Right);
	PaintCycleBar(P, Current, FVector2f(Left, A.Y + 42), 30.f, PerSecond, Timer.HasStarted() ? int32(Timer.GetPhase()) : -1, true);
	P.Label(TEXT("Last"), FVector2f(Left - 12, A.Y + 88), EAlign::Right);
	if (Finished.Num() > 0)
	{
		PaintCycleBar(P, Finished.Last(), FVector2f(Left, A.Y + 82), 28.f, PerSecond, -1, true);
	}
	P.Layer -= 2;
	const float Right = A.X + W - Pad;
	P.Label(TEXT("Average work"), FVector2f(Right, A.Y + 40), EAlign::Right);
	if (Finished.Num() > 0)
	{
		P.Value(Number(Timer.Average().Working(), 1), TEXT("s"), FVector2f(Right, A.Y + 58), 24.f, Bone, EAlign::Right);
		P.Label(TEXT("without waiting"), FVector2f(Right, A.Y + 98), EAlign::Right);
	}
	else
	{
		P.Text(TEXT("\u2013"), FVector2f(Right, A.Y + 58), P.Digits(24.f), Steel, EAlign::Right);
	}
}

void UJobHud::PaintStatus(FHudPainter& P) const
{
	FString Status;
	FLinearColor Dot = Steel;
	if (Machine->IsLifting())
	{
		Status = TEXT("Pushing too hard: the tracks are off the ground");
		Dot = SignalYellow;
	}
	else if (Machine->IsSliding())
	{
		Status = Machine->IsDriving() ? TEXT("The tracks are slipping") : TEXT("Pushing too hard: the machine is sliding");
		Dot = SignalYellow;
	}
	else if (Machine->IsAtLimit())
	{
		Status = Machine->IsTrackLimit() ? TEXT("Can't drive there: dug edge, pile, truck lane or edge of the work area") : TEXT("Arm limit: ground, pit wall, truck or edge of the work area");
		Dot = SignalYellow;
	}
	else if (Machine->IsDriving())
	{
		Status = Machine->IsBucketInGround() ? TEXT("Driving with the bucket in the ground") : TEXT("Driving. The truck pulls up beside you when you stop");
		Dot = P.Accent;
	}
	else if (Job.IsValid() && Job->GetStage() == EJobStage::Ready)
	{
		Status = TEXT("Dig the marked area to grade. The clock starts when the bucket enters the ground");
	}
	else if (Job.IsValid() && Job->GetStage() == EJobStage::Working)
	{
		Dot = P.Accent;
		const bool bScript = Job->WasScripted();
		switch (Job->GetTimer().GetPhase())
		{
		case ECyclePhase::Dig: Status = !bScript && Job->HasReachedGoal() ? Machine->IsOnGamepad() ? TEXT("Grade reached. Hold View to finish, or keep improving") : TEXT("Grade reached. J to finish, or keep improving") : TEXT("Digging to grade"); break;
		case ECyclePhase::Swing: Status = TEXT("Loaded, swinging to the truck"); break;
		case ECyclePhase::Dump: Status = TEXT("Dumping into the truck"); break;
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
	const FString Keys = Machine->IsOnGamepad()
		? TEXT("L stick: stick, swing    R stick: boom, bucket    LB + sticks: tracks    A truck    B grade assist    X overlay    Y view    D-pad look    LT/RT zoom    Hold: View finish, Menu restart, RB script")
		: TEXT("W/S stick    A/D swing    Up/Down boom    Left/Right bucket    Space + WASD drive    Shift slow    F grade assist    T truck    G overlay    J finish    R restart    P watch script    1 2 3 views");
	const FSlateFontInfo Font = P.Words(12.f);
	const float W = P.Measure(Keys, Font).X + 36.f;
	P.Panel(FVector2f(Margin, Y - 7.f), FVector2f(W, 30));
	P.Text(Keys, FVector2f(Margin + 18.f, Y - 1.f), Font, Bone);
	if (Now.Fps > 0.0 && Job.IsValid())
	{
		const FString Speed = FString::Printf(TEXT("%.0f fps   %.1f ms GPU   %s of %s grains awake"), Now.Fps, Now.GpuMs,
			*FText::AsNumber(Job->GetPit()->Soil->GetLoad().NumAwake).ToString(), *FText::AsNumber(Job->GetPit()->Soil->GetNumParticles()).ToString());
		const float SpeedWidth = P.Measure(Speed, Font).X + 28.f;
		P.Panel(FVector2f(P.Width - Margin - SpeedWidth, Y - 7.f), FVector2f(SpeedWidth, 30));
		P.Text(Speed, FVector2f(P.Width - Margin - 14.f, Y - 1.f), Font, Steel, EAlign::Right);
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
	constexpr float W = 1180.f, H = 760.f, Edge = 36.f;
	const FVector2f A(0.5f * (P.Width - W), 0.5f * (P.Height - H) - 10.f);
	P.Panel(A, FVector2f(W, H), 0.93f);
	const bool bMet = Job->HasReachedGoal();
	P.Title(TEXT("JOB REPORT"), A + FVector2f(Edge, 30));
	const float TitleWidth = P.Text(bMet ? TEXT("GRADE REACHED") : TEXT("STOPPED SHORT OF GOAL"), A + FVector2f(Edge, 50), P.Words(30.f, true), Bone);
	if (bMet)
	{
		const FVector2f Tick = A + FVector2f(Edge + TitleWidth + 22, 62);
		P.Box(Tick, FVector2f(26, 26), Bone, 2.f);
		FSlateDrawElement::MakeLines(P.Out, P.Layer + 4, P.At(Tick, FVector2f(26, 26)), TArray<FVector2f>{ { 7.f, 13.5f }, { 11.5f, 18.f }, { 19.f, 9.f } }, ESlateDrawEffect::None, Carbon, true, 3.f);
	}
	const int32 Seconds = FMath::RoundToInt(Timer.GetElapsed());
	P.Label(FString::Printf(TEXT("Site %d     %d:%02d on the clock"), Job->GetSiteSeed(), Seconds / 60, Seconds % 60), A + FVector2f(W - Edge, 62), EAlign::Right);

	// Headline numbers.
	const float TileW = (W - 2.f * Edge) / 5.f;
	const auto Tile = [&](int32 I, const TCHAR* Name, const FString& Value, const TCHAR* Unit, const FString& Note)
	{
		const FVector2f At = A + FVector2f(Edge + I * TileW, 128);
		P.Label(Name, At);
		P.Value(Value, Unit, At + FVector2f(0, 20), 32.f, Bone);
		P.Label(Note, At + FVector2f(0, 72));
	};
	Tile(0, TEXT("RMS grade error"), Number(Grade.RmsCm, 1), TEXT("cm"), FString::Printf(TEXT("from %.1f cm"), Job->GetStartRmsCm()));
	Tile(1, TEXT("In tolerance"), Number(100.0 * Grade.InTolerance, 0), TEXT("%"), FString::Printf(TEXT("goal %.0f%% within \u00B1%.0f cm"), Job->Goal, Job->Tolerance));
	Tile(2, TEXT("Dug too deep"), Number(Grade.FillM3, 2), TEXT("m\u00B3"), FString::Printf(TEXT("%.2f m\u00B3 left to cut"), Grade.CutM3));
	Tile(3, TEXT("Moved"), Tonnes(Job->GetMovedKg()), TEXT("t"), FString::Printf(TEXT("%.0f t/h"), Job->GetTonnesPerHour()));
	Tile(4, TEXT("Average work cycle"), Number(Average.Working(), 1), TEXT("s"), FString::Printf(TEXT("%.0f%% bucket fill"), 100.0 * Job->FillFactor(Average.LoadKg)));
	P.Box(A + FVector2f(Edge, 244), FVector2f(W - 2.f * Edge, 1), Line);

	// Every cycle on one time scale.
	const TArray<FCycleRecord>& Cycles = Timer.GetFinished();
	const FVector2f C = A + FVector2f(Edge, 266);
	constexpr float ChartW = 660.f, BarLeft = 34.f, BarW = 520.f;
	P.Title(TEXT("CYCLES"), C);
	float KeyX = 84.f;
	for (int32 I = 0; I < int32(ECyclePhase::Count); ++I)
	{
		P.Box(C + FVector2f(KeyX, 4), FVector2f(10, 10), PhaseColors[I], 2.f);
		KeyX += 16.f + P.Label(PhaseNames[I], C + FVector2f(KeyX + 16, 0)) + 18.f;
	}
	P.Label(TEXT("Load"), C + FVector2f(ChartW, 0), EAlign::Right);
	constexpr int32 MaxRows = 4;
	const int32 First = FMath::Max(0, Cycles.Num() - MaxRows);
	double Longest = 10.0;
	for (int32 I = First; I < Cycles.Num(); ++I)
	{
		Longest = FMath::Max(Longest, Cycles[I].Total());
	}
	const double Span = 10.0 * FMath::CeilToDouble(Longest / 10.0);
	const float PerSecond = BarW / float(Span);
	const float RowsH = 42.f * FMath::Max(1, Cycles.Num() - First);
	for (double T = 0.0; T <= Span + 0.1; T += TickEvery(Span))
	{
		const float X = C.X + BarLeft + float(T) * PerSecond;
		P.Box(FVector2f(X, C.Y + 32), FVector2f(1, RowsH), Line);
		P.Label(FString::Printf(TEXT("%.0f s"), T), FVector2f(X, C.Y + 36 + RowsH), EAlign::Center);
	}
	P.Layer += 2;
	for (int32 I = First; I < Cycles.Num(); ++I)
	{
		const float Y = C.Y + 38 + 42.f * (I - First);
		P.Text(FString::FromInt(I + 1), FVector2f(C.X + 8, Y + 6), P.Digits(13.f), Bone);
		PaintCycleBar(P, Cycles[I], FVector2f(C.X + BarLeft, Y), 28.f, PerSecond, -1, true);
		P.Text(FString::Printf(TEXT("%.2f t"), Cycles[I].LoadKg / 1000.0), FVector2f(C.X + ChartW, Y + 6), P.Digits(13.f), Bone, EAlign::Right);
	}
	if (Cycles.Num() == 0)
	{
		P.Label(TEXT("No full cycle was finished."), C + FVector2f(BarLeft, 40));
	}
	P.Layer -= 2;

	PaintCompare(P, A + FVector2f(Edge, 530), ChartW);

	// The finished ground.
	const float MapW = W - 2.f * Edge - ChartW - 44.f;
	const FVector2f M(A.X + W - Edge - MapW, C.Y);
	P.Title(TEXT("FINISHED GROUND"), M);
	PaintMap(P, M + FVector2f(0, 32), MapW);
	PaintMapKey(P, M + FVector2f(0, 32 + MapHeight(MapW) + 14), MapW);

	P.Box(A + FVector2f(Edge, H - 58), FVector2f(W - 2.f * Edge, 1), Line);
	const FString Saved = Job->GetReportPath().IsEmpty() ? FString(TEXT("The report could not be saved.")) : FString::Printf(TEXT("Saved as %s"), *FPaths::GetCleanFilename(Job->GetReportPath()));
	P.Text(Saved, A + FVector2f(Edge, H - 41), P.Words(12.f), Steel);
	P.Text(Machine->IsOnGamepad() ? TEXT("Hold Menu to dig again     Hold RB to watch the script") : TEXT("R to dig again     P to watch the script"), A + FVector2f(W - Edge, H - 41), P.Words(13.f, true), Bone, EAlign::Right);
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
