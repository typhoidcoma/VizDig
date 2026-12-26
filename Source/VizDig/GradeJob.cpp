#include "GradeJob.h"

#include "Components/DecalComponent.h"
#include "DumpTruck.h"
#include "Engine/Texture2D.h"
#include "EngineUtils.h"
#include "Excavator.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "JobSite.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "RenderingThread.h"
#include "Serialization/JsonWriter.h"
#include "SoilPit.h"
#include "TextureResource.h"

namespace
{
	template <typename T>
	T* FindFirst(UWorld* World)
	{
		for (T* Found : TActorRange<T>(World))
		{
			return Found;
		}
		return nullptr;
	}
}

AGradeJob::AGradeJob()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Overlay = CreateDefaultSubobject<UDecalComponent>(TEXT("Overlay"));
	Overlay->SetupAttachment(RootComponent);
	Overlay->SetVisibility(false);
}

FGradeTarget AGradeJob::GetTarget() const
{
	FGradeTarget Target;
	Target.Area = FBox2D((Center - Size / 2) / 100.0, (Center + Size / 2) / 100.0);
	Target.Depth = Depth / 100.0;
	Target.Slope = Slope / 100.0;
	return Target;
}

void AGradeJob::BeginPlay()
{
	Super::BeginPlay();
	Pit = FindFirst<ASoilPit>(GetWorld());
	Machine = FindFirst<AExcavator>(GetWorld());
	Truck = FindFirst<ADumpTruck>(GetWorld());
	if (Machine.IsValid())
	{
		// So it times the bucket where it is this frame.
		AddTickPrerequisiteActor(Machine.Get());
	}
}

void AGradeJob::EndPlay(const EEndPlayReason::Type Reason)
{
	if (Stage == EJobStage::Working)
	{
		Finish();
	}
	Super::EndPlay(Reason);
}

void AGradeJob::Restart()
{
	Stage = EJobStage::Ready;
	Timer.Reset();
	Result = FGradeResult();
	StartRmsCm = -1.0;
	ReportPath.Reset();
}

void AGradeJob::Finish()
{
	if (Stage == EJobStage::Working)
	{
		MovedAtEnd = GetMovedKg();
		Stage = EJobStage::Done;
		Timer.Finish();
		WriteReport();
	}
}

double AGradeJob::GetMovedKg() const
{
	return Stage == EJobStage::Done ? MovedAtEnd : Truck.IsValid() ? Truck->GetMovedKg() : 0.0;
}

double AGradeJob::GetTonnesPerHour() const
{
	// The first seconds would give silly rates.
	return Timer.GetElapsed() > 5.0 ? GetMovedKg() / 1000.0 / (Timer.GetElapsed() / 3600.0) : 0.0;
}

double AGradeJob::FillFactor(double PayloadKg) const
{
	static const double LevelFullM3 = FSoilBucketShape::Excavator().VolumeM3;
	return Pit.IsValid() ? PayloadKg / (LevelFullM3 * Pit->Soil->GetDensity()) : 0.0;
}

int32 AGradeJob::GetSiteSeed() const
{
	const AJobSite* Site = FindFirst<AJobSite>(GetWorld());
	return Site ? Site->Seed : 0;
}

void AGradeJob::SetOverlayShown(bool bShow)
{
	bShowOverlay = bShow;
	Overlay->SetVisibility(bShowOverlay && OverlayInstance);
}

void AGradeJob::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!Pit.IsValid() || !Machine.IsValid())
	{
		return;
	}
	if (const APlayerController* Player = Cast<APlayerController>(Machine->GetController()))
	{
		if (Player->WasInputKeyJustPressed(EKeys::R)) { Restart(); }
		if (Player->WasInputKeyJustPressed(EKeys::J)) { Finish(); }
		if (Player->WasInputKeyJustPressed(EKeys::G)) { SetOverlayShown(!bShowOverlay); }
	}
	if (Stage != EJobStage::Done)
	{
		FCycleSample Now;
		Now.PayloadKg = Machine->GetPayloadKg();
		Now.bBucketInGround = Machine->IsBucketInGround();
		Now.bDumping = Machine->GetLevers().BucketCurl < -0.3;
		Now.bTruckAway = Truck.IsValid() && !Truck->IsParked();
		// The same clamp as the machine and soil, so a slow frame doesn't add time that wasn't simulated.
		Timer.Update(FMath::Min(double(DeltaSeconds), 1.0 / 30.0), Now);
		Stage = Timer.HasStarted() ? EJobStage::Working : EJobStage::Ready;
	}
	if (Pit->Soil->GetSurface(Ground))
	{
		const FGradeResult Latest = EvaluateGrade(Ground, GetTarget(), Tolerance);
		if (Stage != EJobStage::Done)
		{
			Result = Latest;
			StartRmsCm = StartRmsCm < 0.0 ? Result.RmsCm : StartRmsCm;
			// Only between loads, once the last dirt has landed in the truck.
			if (Stage == EJobStage::Working && Timer.GetCurrent().Seconds[int32(ECyclePhase::Return)] > 1.5 && Result.InTolerance * 100.0 >= Goal)
			{
				Finish();
			}
		}
		UpdateOverlay();
	}
}

void AGradeJob::UpdateOverlay()
{
	if (!OverlayMaterial || Ground.Size.X == 0)
	{
		return;
	}
	const FBox2D Area(Center - Size / 2, Center + Size / 2);
	if (!OverlayTexture)
	{
		// One texel per cell: height above the target in centimeters, and steepness (1 is 45 degrees).
		OverlayTexture = UTexture2D::CreateTransient(Ground.Size.X, Ground.Size.Y, PF_FloatRGBA);
		OverlayTexture->SRGB = false;
		OverlayTexture->Filter = TF_Bilinear;
		OverlayTexture->AddressX = OverlayTexture->AddressY = TA_Clamp;
		OverlayTexture->UpdateResource();
		OverlayInstance = UMaterialInstanceDynamic::Create(OverlayMaterial, this);
		OverlayInstance->SetTextureParameterValue(TEXT("Grade"), OverlayTexture);
		Overlay->SetDecalMaterial(OverlayInstance);
		// The decal looks down: its X is the depth it reaches, and its Z and Y cover the pit.
		const double Deep = Pit->Soil->PitSize.Z + 20.0;
		constexpr double Above = 60.0;
		Overlay->DecalSize = FVector((Deep + Above) / 2, Pit->Soil->PitSize.Y / 2, Pit->Soil->PitSize.X / 2);
		Overlay->SetWorldLocationAndRotation(Pit->Soil->GetComponentTransform().TransformPosition(FVector(0, 0, (Above - Deep) / 2)), Pit->Soil->GetComponentQuat() * FQuat(FRotator(-90, 0, 0)));
		SetOverlayShown(bShowOverlay);
	}
	OverlayInstance->SetScalarParameterValue(TEXT("Tolerance"), float(Tolerance));
	const FVector2D PitSize(Pit->Soil->PitSize);
	const FVector2D Low = Area.Min / PitSize + 0.5, High = Area.Max / PitSize + 0.5;
	OverlayInstance->SetVectorParameterValue(TEXT("Area"), FLinearColor(float(Low.X), float(Low.Y), float(High.X), float(High.Y)));
	OverlayInstance->SetVectorParameterValue(TEXT("PitSize"), FLinearColor(float(PitSize.X), float(PitSize.Y), 0.f, 0.f));

	const FGradeTarget Target = GetTarget();
	const int32 Num = Ground.HeightsM.Num();
	FFloat16Color* Texels = new FFloat16Color[Num];
	for (int32 I = 0; I < Num; ++I)
	{
		// The error goes on past the edge of the area, so that filtering at the edge doesn't mix in zeros.
		const FVector2D P = Ground.OriginM + FVector2D(I % Ground.Size.X + 0.5, I / Ground.Size.X + 0.5) * Ground.CellSizeM;
		const int32 X = I % Ground.Size.X, Y = I / Ground.Size.X;
		const auto Height = [&](int32 AtX, int32 AtY) { return double(Ground.HeightsM[FMath::Clamp(AtX, 0, Ground.Size.X - 1) + Ground.Size.X * FMath::Clamp(AtY, 0, Ground.Size.Y - 1)]); };
		const double Steep = FVector2D(Height(X + 1, Y) - Height(X - 1, Y), Height(X, Y + 1) - Height(X, Y - 1)).Size() / (2.0 * Ground.CellSizeM);
		Texels[I] = FFloat16Color(FLinearColor(100.f * float(Ground.HeightsM[I] - Target.HeightAt(P)), float(Steep), 0.f, 1.f));
	}
	auto* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, Ground.Size.X, Ground.Size.Y);
	OverlayTexture->UpdateTextureRegions(0, 1, Region, Ground.Size.X * sizeof(FFloat16Color), sizeof(FFloat16Color), reinterpret_cast<uint8*>(Texels),
		[](uint8* Data, const FUpdateTextureRegion2D* Regions)
		{
			delete[] reinterpret_cast<FFloat16Color*>(Data);
			delete Regions;
		});
}

void AGradeJob::WriteReport()
{
	const FGradeTarget Target = GetTarget();
	const auto Round = [](double V, double Step) { return FMath::RoundToDouble(V / Step) * Step; };
	FString Text;
	const TSharedRef<TJsonWriter<>> Json = TJsonWriterFactory<>::Create(&Text);
	const auto Cycle = [&](const FCycleRecord& C)
	{
		Json->WriteValue(TEXT("dig_s"), Round(C.Seconds[int32(ECyclePhase::Dig)], 0.01));
		Json->WriteValue(TEXT("swing_s"), Round(C.Seconds[int32(ECyclePhase::Swing)], 0.01));
		Json->WriteValue(TEXT("dump_s"), Round(C.Seconds[int32(ECyclePhase::Dump)], 0.01));
		Json->WriteValue(TEXT("return_s"), Round(C.Seconds[int32(ECyclePhase::Return)], 0.01));
		Json->WriteValue(TEXT("wait_s"), Round(C.Seconds[int32(ECyclePhase::Wait)], 0.01));
		Json->WriteValue(TEXT("load_kg"), Round(C.LoadKg, 1.0));
		Json->WriteValue(TEXT("fill_factor"), Round(FillFactor(C.LoadKg), 0.001));
	};
	const FDateTime Time = FDateTime::Now();
	Json->WriteObjectStart();
	Json->WriteValue(TEXT("format"), 1);
	Json->WriteValue(TEXT("finished"), Time.ToIso8601());
	Json->WriteValue(TEXT("site_seed"), GetSiteSeed());
	Json->WriteObjectStart(TEXT("soil"));
	Json->WriteValue(TEXT("friction_deg"), double(Pit->Soil->FrictionAngle));
	Json->WriteValue(TEXT("density_kg_m3"), Pit->Soil->GetDensity());
	Json->WriteValue(TEXT("cell_cm"), double(Pit->Soil->CellSize));
	Json->WriteObjectEnd();
	Json->WriteObjectStart(TEXT("target"));
	Json->WriteValue(TEXT("length_m"), Size.X / 100.0);
	Json->WriteValue(TEXT("width_m"), Size.Y / 100.0);
	Json->WriteValue(TEXT("depth_m"), Target.Depth);
	Json->WriteValue(TEXT("slope_percent"), Slope);
	Json->WriteValue(TEXT("tolerance_cm"), Tolerance);
	Json->WriteValue(TEXT("goal_percent"), Goal);
	Json->WriteObjectEnd();
	Json->WriteObjectStart(TEXT("grade"));
	Json->WriteValue(TEXT("met_goal"), Result.InTolerance * 100.0 >= Goal);
	Json->WriteValue(TEXT("rms_start_cm"), Round(StartRmsCm, 0.01));
	Json->WriteValue(TEXT("rms_cm"), Round(Result.RmsCm, 0.01));
	Json->WriteValue(TEXT("in_tolerance_percent"), Round(Result.InTolerance * 100.0, 0.1));
	Json->WriteValue(TEXT("cut_left_m3"), Round(Result.CutM3, 0.001));
	Json->WriteValue(TEXT("over_dug_m3"), Round(Result.FillM3, 0.001));
	Json->WriteObjectEnd();
	Json->WriteObjectStart(TEXT("production"));
	Json->WriteValue(TEXT("elapsed_s"), Round(Timer.GetElapsed(), 0.01));
	Json->WriteValue(TEXT("moved_kg"), Round(GetMovedKg(), 1.0));
	Json->WriteValue(TEXT("tonnes_per_hour"), Round(GetTonnesPerHour(), 0.1));
	Json->WriteObjectEnd();
	Json->WriteObjectStart(TEXT("average_cycle"));
	Cycle(Timer.Average());
	Json->WriteObjectEnd();
	Json->WriteArrayStart(TEXT("cycles"));
	for (const FCycleRecord& C : Timer.GetFinished())
	{
		Json->WriteObjectStart();
		Json->WriteValue(TEXT("complete"), C.bComplete);
		Cycle(C);
		Json->WriteObjectEnd();
	}
	Json->WriteArrayEnd();
	// The scanned ground, so a run can be scored again against another target.
	Json->WriteObjectStart(TEXT("ground"));
	Json->WriteValue(TEXT("cells_x"), Ground.Size.X);
	Json->WriteValue(TEXT("cells_y"), Ground.Size.Y);
	Json->WriteArrayStart(TEXT("height_cm"));
	for (const float H : Ground.HeightsM)
	{
		Json->WriteValue(Round(100.0 * H, 0.1));
	}
	Json->WriteArrayEnd();
	Json->WriteObjectEnd();
	Json->WriteObjectEnd();
	Json->Close();
	ReportPath = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Reports") / FString::Printf(TEXT("Job_Site%d_%s.json"), GetSiteSeed(), *Time.ToString(TEXT("%Y%m%d_%H%M%S"))));
	const bool bSaved = FFileHelper::SaveStringToFile(Text, *ReportPath);
	UE_LOG(LogTemp, Display, TEXT("JOB rms_cm=%.2f in_tolerance=%.1f%% cut_m3=%.3f fill_m3=%.3f moved_kg=%.0f cycles=%d elapsed_s=%.1f report=%s"),
		Result.RmsCm, 100.0 * Result.InTolerance, Result.CutM3, Result.FillM3, GetMovedKg(), Timer.GetFinished().Num(), Timer.GetElapsed(), bSaved ? *ReportPath : TEXT("could not be saved"));
	if (!bSaved)
	{
		ReportPath.Reset();
	}
}
