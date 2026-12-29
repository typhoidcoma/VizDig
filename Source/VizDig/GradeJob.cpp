#include "GradeJob.h"

#include "Components/DecalComponent.h"
#include "DumpTruck.h"
#include "Engine/Texture2D.h"
#include "EngineUtils.h"
#include "Excavator.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "JobSite.h"
#include "LoadingScreen.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "RenderingThread.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SoilPit.h"
#include "TextureResource.h"

static TAutoConsoleVariable<int32> CVarPit(TEXT("VizDig.Job.Pit"), -1, TEXT("What to dig after the next restart. -1: a random pit of the current level, or its first one for the script. 0: the standard pit, a wide and shallow box. Otherwise the number of a random pit, which is always the same."));

namespace
{
	/** Few enough that a pit comes round again, so there is a best run to beat. */
	constexpr int32 PitsPerLevel = 20;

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
	Overlay->SortOrder = 10;
}

FGradeTarget AGradeJob::GetTarget() const
{
	FGradeTarget Target;
	Target.Area = FBox2D((Center - Size / 2) / 100.0, (Center + Size / 2) / 100.0);
	Target.Depth = Depth / 100.0;
	Target.Slope = Slope / 100.0;
	return Target;
}

void AGradeJob::ChoosePit()
{
	const int32 Asked = CVarPit.GetValueOnGameThread();
	PitLevel = AExcavator::GetLevel();
	// The script always digs a level's first pit, so its runs can be compared. The short demos were made for the standard one.
	PitNumber = Asked >= 0 ? Asked : AExcavator::IsScriptOnJob() ? 1 : AExcavator::IsScripted() ? 0 : FMath::RandRange(1, PitsPerLevel);
	const FDigPlan Plan = PitNumber > 0 ? PlanDig(PitNumber, PitLevel) : Standard;
	Center = Plan.Center;
	Size = Plan.Size;
	Depth = Plan.Depth;
	Slope = Plan.Slope;
	Tolerance = Plan.Tolerance;
	ParTime = Plan.ParTime;
	bTrench = Plan.IsTrench();
	if (Pit.IsValid())
	{
		Pit->SetPitSize(Plan.Pit);
	}
	// The next scan may be another size.
	Ground = FSoilHeightfield();
	UE_LOG(LogTemp, Display, TEXT("PIT number=%d level=%d size=%.0fx%.0f at=%.0f,%.0f depth=%.0f slope=%.0f tolerance=%.1f par=%.0f"), PitNumber, GetPitLevel(), Size.X, Size.Y, Center.X, Center.Y, Depth, Slope, Tolerance, ParTime);
}

void AGradeJob::BeginPlay()
{
	Super::BeginPlay();
	Pit = FindFirst<ASoilPit>(GetWorld());
	Standard = { Center, Size, Depth, Slope, Tolerance, ParTime };
	if (Pit.IsValid())
	{
		Standard.Pit = Pit->Soil->PitSize;
	}
	ChoosePit();
	Machine = FindFirst<AExcavator>(GetWorld());
	Truck = FindFirst<ADumpTruck>(GetWorld());
	if (Machine.IsValid())
	{
		// So it times the bucket where it is this frame.
		AddTickPrerequisiteActor(Machine.Get());
		if (bTrench && Machine->HasActorBegunPlay())
		{
			// It took its place before this was chosen.
			Machine->GoToStart(AExcavator::StartsInPlace());
		}
	}
	ReadBestRuns();
}

FTransform AGradeJob::GetWorkSpot(const FTransform& Home) const
{
	FTransform Out = Home;
	// Beside a truck, it stays where the arm reaches the bed.
	if (bTrench && Pit.IsValid() && !Truck.IsValid())
	{
		// The script digs from this far back too. The bucket hangs to the right of the machine's middle.
		const FVector2D Ahead(Home.GetUnitAxis(EAxis::X)), Right(Home.GetUnitAxis(EAxis::Y));
		const FVector Middle = Pit->Soil->GetComponentTransform().TransformPosition(FVector(Center, 0.0));
		const FVector2D At = FVector2D(Middle) - Ahead * (0.5 * Size.X + AExcavator::DigFrom + AExcavator::BackForTrench) - Right * AExcavator::BucketRight;
		Out.SetLocation(FVector(At, Home.GetLocation().Z));
	}
	return Out;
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
	StartResult = FGradeResult();
	LidarCheck = FLidarCheck();
	if (Machine.IsValid() && Machine->GetLidar())
	{
		Machine->GetLidar()->Forget();
	}
	bScripted = bAssisted = false;
	SetupSeconds = PiledKg = CarriedOutKg = 0.0;
	FailedBy.Reset();
	FailedWhy.Reset();
	SinceDone = 0.0;
	ReportPath.Reset();
	ChoosePit();
	// The run that just ended may be the new best.
	ReadBestRuns();
}

void AGradeJob::Finish()
{
	if (Stage == EJobStage::Working)
	{
		MovedAtEnd = GetMovedKg();
		Stage = EJobStage::Done;
		Timer.Finish();
		WriteReport();
		// Passing earns a harder job.
		if (!bScripted && PitNumber > 0 && PitLevel == AExcavator::GetLevel() && HasPassed())
		{
			AExcavator::SetLevel(PitLevel + 1);
		}
	}
}

TOptional<double> AGradeJob::GetTimeLeft() const
{
	// The short demo never finishes.
	if (TimeLimit <= 0.0 || AExcavator::IsShortDemo())
	{
		return {};
	}
	return FMath::Max(0.0, TimeLimit * ParTime - Timer.GetElapsed());
}

void AGradeJob::Fail(const FString& What, const FString& Why)
{
	if (Stage != EJobStage::Done)
	{
		MovedAtEnd = GetMovedKg();
		FailedBy = What;
		FailedWhy = Why;
		Stage = EJobStage::Done;
		Timer.Finish();
		UE_LOG(LogTemp, Display, TEXT("JOB failed: %s. %s"), *What, *Why);
		WriteReport();
	}
}

double AGradeJob::GetMovedKg() const
{
	return Stage == EJobStage::Done ? MovedAtEnd : Truck.IsValid() ? Truck->GetMovedKg() : PiledKg;
}

double AGradeJob::GetCutDone() const
{
	return StartResult.CutM3 > 0.0 ? FMath::Clamp(1.0 - Result.CutM3 / StartResult.CutM3, 0.0, 1.0) : 0.0;
}

void AGradeJob::WatchPile()
{
	const FVector At = Pit->Soil->GetComponentTransform().InverseTransformPosition(Machine->GetBucketLocation());
	const double Kg = FMath::Max(0.0, Machine->GetPayloadKg());
	if (FMath::Abs(At.X) < Pit->Soil->PitSize.X / 2 && FMath::Abs(At.Y) < Pit->Soil->PitSize.Y / 2)
	{
		CarriedOutKg = 0.0;
		return;
	}
	// The reading jitters, so only a new low counts.
	if (CarriedOutKg == 0.0)
	{
		CarriedOutKg = Kg;
	}
	// Crumbs lost on the way aren't on the pile.
	const ECyclePhase Phase = Timer.GetPhase();
	PiledKg += Phase == ECyclePhase::Dump || Phase == ECyclePhase::Return ? FMath::Max(0.0, CarriedOutKg - Kg) : 0.0;
	CarriedOutKg = FMath::Min(CarriedOutKg, Kg);
}

double AGradeJob::GetTonnesPerHour() const
{
	// The first seconds would give silly rates.
	return Timer.GetElapsed() > 5.0 ? GetMovedKg() / 1000.0 / (Timer.GetElapsed() / 3600.0) : 0.0;
}

double AGradeJob::FillFactor(double PayloadKg) const
{
	static const double LevelFullM3 = FSoilBucketShape::Excavator().VolumeM3;
	return Pit.IsValid() ? PayloadKg / (LevelFullM3 * Pit->Soil->GetLooseDensity()) : 0.0;
}

FJobRun AGradeJob::GetRun() const
{
	return { GetScore().Total(), Result.RmsCm, Result.InTolerance, Timer.GetElapsed() };
}

bool AGradeJob::GetBucketAboveTarget(double& OutCm) const
{
	if (!Pit.IsValid() || !Machine.IsValid())
	{
		return false;
	}
	const FGradeTarget Target = GetTarget();
	const FVector2D At(Pit->Soil->GetComponentTransform().InverseTransformPosition(Machine->GetBucketLocation()) / 100.0);
	OutCm = Machine->GetBucketHeight() - AExcavator::CutsBelowCm - 100.0 * Target.HeightAt(At);
	// The middle of the bucket is behind its teeth, so allow for its length.
	return Target.Area.ExpandBy(0.8).IsInside(At);
}

void AGradeJob::ReadBestRuns()
{
	PersonBest.Reset();
	AssistBest.Reset();
	ScriptBest.Reset();
	// A script run that ships with the project, so there is always something to beat.
	ReadRun(FPaths::ProjectContentDir() / TEXT("VizDig/Data/ScriptRun.json"));
	const FString Folder = FPaths::ProjectSavedDir() / TEXT("Reports");
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(Folder / TEXT("Job_*.json")), true, false);
	for (const FString& File : Files)
	{
		ReadRun(Folder / File);
	}
}

void AGradeJob::ReadRun(const FString& File)
{
	FString Text;
	TSharedPtr<FJsonObject> Root;
	if (!FFileHelper::LoadFileToString(Text, *File) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
	{
		return;
	}
	const TSharedPtr<FJsonObject>* Target = nullptr;
	const TSharedPtr<FJsonObject>* Grade = nullptr;
	const TSharedPtr<FJsonObject>* Production = nullptr;
	const TSharedPtr<FJsonObject>* Score = nullptr;
	FString Driver;
	if (!Root->TryGetObjectField(TEXT("target"), Target) || !Root->TryGetObjectField(TEXT("grade"), Grade) || !Root->TryGetObjectField(TEXT("production"), Production)
		|| !Root->TryGetObjectField(TEXT("score"), Score) || !Root->TryGetStringField(TEXT("driver"), Driver))
	{
		return;
	}
	// Only the same job on the same site is a fair comparison.
	const auto Same = [](const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, double Value)
	{
		double Found = 0.0;
		return Object->TryGetNumberField(Field, Found) && FMath::IsNearlyEqual(Found, Value, 1.0e-3);
	};
	if (!Same(Root, TEXT("site_seed"), GetSiteSeed()) || !Same(*Target, TEXT("length_m"), Size.X / 100.0) || !Same(*Target, TEXT("width_m"), Size.Y / 100.0)
		|| !Same(*Target, TEXT("center_x_m"), Center.X / 100.0) || !Same(*Target, TEXT("center_y_m"), Center.Y / 100.0) || !Same(*Target, TEXT("depth_m"), Depth / 100.0)
		|| !Same(*Target, TEXT("slope_percent"), Slope) || !Same(*Target, TEXT("tolerance_cm"), Tolerance) || !Same(*Target, TEXT("par_s"), ParTime))
	{
		return;
	}
	// Runs from before there was a choice all had a truck.
	bool bTruck = true;
	Root->TryGetBoolField(TEXT("truck"), bTruck);
	if (bTruck != ADumpTruck::IsUsed())
	{
		return;
	}
	bool bFailed = false;
	if (Root->TryGetBoolField(TEXT("failed"), bFailed) && bFailed)
	{
		return;
	}
	FJobRun Run;
	double Percent = 0.0;
	if (!(*Score)->TryGetNumberField(TEXT("total"), Run.Score) || !(*Grade)->TryGetNumberField(TEXT("rms_cm"), Run.RmsCm)
		|| !(*Grade)->TryGetNumberField(TEXT("in_tolerance_percent"), Percent) || !(*Production)->TryGetNumberField(TEXT("elapsed_s"), Run.Seconds))
	{
		return;
	}
	Run.InTolerance = Percent / 100.0;
	bool bWithAssist = false;
	Root->TryGetBoolField(TEXT("grade_assist"), bWithAssist);
	TOptional<FJobRun>& Best = Driver == TEXT("script") ? ScriptBest : bWithAssist ? AssistBest : PersonBest;
	if (!Best.IsSet() || Run.Score > Best->Score)
	{
		Best = Run;
	}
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
		if (Stage == EJobStage::Done && !ULoadingScreen::IsUp(GetWorld()))
		{
			const int32 Harder = Player->WasInputKeyJustPressed(EKeys::Right) || Player->WasInputKeyJustPressed(EKeys::Gamepad_DPad_Right);
			const int32 Easier = Player->WasInputKeyJustPressed(EKeys::Left) || Player->WasInputKeyJustPressed(EKeys::Gamepad_DPad_Left);
			if (Harder != Easier)
			{
				AExcavator::SetLevel(AExcavator::GetLevel() + Harder - Easier);
			}
		}
		if (AExcavator::IsAsked(*Player, EOperatorCommand::Overlay)) { SetOverlayShown(!bShowOverlay); }
		if (HasQuickFinish() && AExcavator::IsAsked(*Player, EOperatorCommand::Restart) && (!Truck.IsValid() || Player->WasInputKeyJustPressed(EKeys::Enter)))
		{
			Finish();
		}
	}
	SinceDone += Stage == EJobStage::Done ? DeltaSeconds : 0.0;
	if (Stage != EJobStage::Done && !ULoadingScreen::IsUp(GetWorld()))
	{
		WatchPile();
		FCycleSample Now;
		Now.PayloadKg = Machine->GetPayloadKg();
		// Leaning on the bucket on the way over doesn't start the job.
		double Above = 0.0;
		Now.bBucketInGround = Machine->IsBucketInGround() && (Timer.HasStarted() || GetBucketAboveTarget(Above));
		const FExcavatorLevers& Levers = Machine->GetLevers();
		const bool bTouched = SetupSeconds > 0.0 || Machine->IsDriving() || Levers.BoomUp != 0.0 || Levers.StickOut != 0.0 || Levers.BucketCurl != 0.0 || Levers.SwingRight != 0.0;
		if (Stage == EJobStage::Ready && Machine->GetStartNumber() > 0 && bTouched)
		{
			SetupSeconds += FMath::Min(double(DeltaSeconds), 1.0 / 30.0);
		}
		Now.bDumping = Machine->GetLevers().BucketCurl < -0.3;
		Now.bTruckAway = Truck.IsValid() && !Truck->IsParked();
		// The same clamp as the machine and soil, so a slow frame doesn't add time that wasn't simulated.
		Timer.Update(FMath::Min(double(DeltaSeconds), 1.0 / 30.0), Now);
		Stage = Timer.HasStarted() ? EJobStage::Working : EJobStage::Ready;
		bScripted |= AExcavator::IsScripted();
		bAssisted |= Stage == EJobStage::Working && Machine->IsAssisting();
		if (const TOptional<double> Left = GetTimeLeft(); Left.IsSet() && *Left <= 0.0)
		{
			Fail(TEXT("You ran out of time"), FString::Printf(TEXT("The limit was %d:%02d"), int32(TimeLimit * ParTime) / 60, int32(TimeLimit * ParTime) % 60));
		}
	}
	if (Pit->Soil->GetSurface(Ground))
	{
		const FGradeResult Latest = EvaluateGrade(Ground, GetTarget(), Tolerance);
		if (Stage != EJobStage::Done)
		{
			Result = Latest;
			if (StartResult.NumCells == 0)
			{
				StartResult = Result;
			}
		}
		UpdateOverlay();
	}
	const UCabLidar* Lidar = Machine->GetLidar();
	if (Lidar && Stage != EJobStage::Done && Lidar->GetScanNumber() != LastScan)
	{
		LastScan = Lidar->GetScanNumber();
		LidarCheck = Lidar->GetMap().Check(Ground, GetTarget(), Tolerance, Lidar->GetTime());
		if (LastScan % 100 == 0)
		{
			UE_LOG(LogTemp, Display, TEXT("LIDAR scan=%u points=%d seen=%.0f%% fresh=%.0f%% rms_cm=%.2f bias_cm=%.2f median_cm=%.2f in_tolerance=%.1f%% true=%.1f%%"), LastScan, Lidar->GetPoints().Num(), 100.0 * LidarCheck.Seen,
				100.0 * LidarCheck.Fresh, LidarCheck.RmsCm, LidarCheck.BiasCm, LidarCheck.MedianCm, 100.0 * LidarCheck.InTolerance, 100.0 * Result.InTolerance);
		}
	}
}

void AGradeJob::UpdateOverlay()
{
	if (!OverlayMaterial || Ground.Size.X == 0)
	{
		return;
	}
	const FBox2D Area(Center - Size / 2, Center + Size / 2);
	if (!OverlayTexture || OverlayTexture->GetSizeX() != Ground.Size.X || OverlayTexture->GetSizeY() != Ground.Size.Y)
	{
		// One texel per cell: height above the target in centimeters, steepness (1 is 45 degrees) and height in the world.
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
	const double Level = Pit->Soil->GetComponentLocation().Z;
	FFloat16Color* Texels = new FFloat16Color[Num];
	for (int32 I = 0; I < Num; ++I)
	{
		// The error goes on past the edge of the area, so that filtering at the edge doesn't mix in zeros.
		const FVector2D P = Ground.OriginM + FVector2D(I % Ground.Size.X + 0.5, I / Ground.Size.X + 0.5) * Ground.CellSizeM;
		const int32 X = I % Ground.Size.X, Y = I / Ground.Size.X;
		const auto Height = [&](int32 AtX, int32 AtY) { return double(Ground.HeightsM[FMath::Clamp(AtX, 0, Ground.Size.X - 1) + Ground.Size.X * FMath::Clamp(AtY, 0, Ground.Size.Y - 1)]); };
		const double Steep = FVector2D(Height(X + 1, Y) - Height(X - 1, Y), Height(X, Y + 1) - Height(X, Y - 1)).Size() / (2.0 * Ground.CellSizeM);
		Texels[I] = FFloat16Color(FLinearColor(100.f * float(Ground.HeightsM[I] - Target.HeightAt(P)), float(Steep), float(Level + 100.0 * Ground.HeightsM[I]), 1.f));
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
	Json->WriteValue(TEXT("driver"), bScripted ? TEXT("script") : TEXT("person"));
	Json->WriteValue(TEXT("grade_assist"), bAssisted);
	Json->WriteValue(TEXT("truck"), Truck.IsValid());
	Json->WriteValue(TEXT("failed"), HasFailed());
	if (HasFailed())
	{
		Json->WriteValue(TEXT("failure"), FailedBy);
		Json->WriteValue(TEXT("cause"), FailedWhy);
	}
	Json->WriteObjectStart(TEXT("wear_percent"));
	for (int32 I = 0; I < int32(EMachinePart::Count); ++I)
	{
		Json->WriteValue(FString(FMachineDamage::GetName(EMachinePart(I))).ToLower().Replace(TEXT(" "), TEXT("_")), Round(100.0 * Machine->GetDamage().GetWear(EMachinePart(I)), 0.1));
	}
	Json->WriteObjectEnd();
	Json->WriteObjectStart(TEXT("start"));
	Json->WriteValue(TEXT("number"), Machine->GetStartNumber());
	Json->WriteValue(TEXT("level"), Machine->GetStartLevel());
	Json->WriteValue(TEXT("setup_s"), Round(SetupSeconds, 0.01));
	Json->WriteObjectEnd();
	const FJobScore Score = GetScore();
	Json->WriteObjectStart(TEXT("score"));
	Json->WriteValue(TEXT("total"), Round(Score.Total(), 0.1));
	Json->WriteValue(TEXT("accuracy"), Round(Score.Accuracy, 0.1));
	Json->WriteValue(TEXT("care"), Round(Score.Care, 0.1));
	Json->WriteValue(TEXT("speed"), Round(Score.Speed, 0.1));
	Json->WriteObjectEnd();
	Json->WriteObjectStart(TEXT("soil"));
	Json->WriteValue(TEXT("friction_deg"), double(Pit->Soil->FrictionAngle));
	Json->WriteValue(TEXT("loose_friction_deg"), double(Pit->Soil->LooseFrictionAngle));
	Json->WriteValue(TEXT("cohesion_kpa"), double(Pit->Soil->Cohesion));
	Json->WriteValue(TEXT("density_kg_m3"), Pit->Soil->GetDensity());
	Json->WriteValue(TEXT("loose_density_kg_m3"), Pit->Soil->GetLooseDensity());
	Json->WriteValue(TEXT("cell_cm"), double(Pit->Soil->CellSize));
	Json->WriteObjectEnd();
	Json->WriteObjectStart(TEXT("target"));
	Json->WriteValue(TEXT("pit"), PitNumber);
	Json->WriteValue(TEXT("level"), GetPitLevel());
	Json->WriteValue(TEXT("length_m"), Size.X / 100.0);
	Json->WriteValue(TEXT("width_m"), Size.Y / 100.0);
	Json->WriteValue(TEXT("center_x_m"), Center.X / 100.0);
	Json->WriteValue(TEXT("center_y_m"), Center.Y / 100.0);
	Json->WriteValue(TEXT("depth_m"), Target.Depth);
	Json->WriteValue(TEXT("par_s"), ParTime);
	Json->WriteValue(TEXT("slope_percent"), Slope);
	Json->WriteValue(TEXT("tolerance_cm"), Tolerance);
	Json->WriteValue(TEXT("pass_percent"), PassMark);
	Json->WriteValue(TEXT("outside_limit_m3"), Round(GetOutsideLimitM3(), 0.001));
	Json->WriteObjectEnd();
	Json->WriteObjectStart(TEXT("grade"));
	Json->WriteValue(TEXT("passed"), HasPassed());
	Json->WriteValue(TEXT("rms_start_cm"), Round(StartResult.RmsCm, 0.01));
	Json->WriteValue(TEXT("rms_cm"), Round(Result.RmsCm, 0.01));
	Json->WriteValue(TEXT("in_tolerance_percent"), Round(Result.InTolerance * 100.0, 0.1));
	Json->WriteValue(TEXT("cut_left_m3"), Round(Result.CutM3, 0.001));
	Json->WriteValue(TEXT("over_dug_m3"), Round(Result.FillM3, 0.001));
	Json->WriteValue(TEXT("outside_m3"), Round(Result.OutsideM3, 0.001));
	Json->WriteObjectEnd();
	// What the script went by, and how well it knew the ground. The score above always uses the true ground.
	const TCHAR* SenseNames[] = { TEXT("perfect"), TEXT("lidar"), TEXT("lidar_and_bucket") };
	Json->WriteObjectStart(TEXT("sensing"));
	Json->WriteValue(TEXT("script_goes_by"), SenseNames[int32(AExcavator::GetSenseBy())]);
	Json->WriteValue(TEXT("lidars"), UCabLidar::Count());
	Json->WriteValue(TEXT("seed"), AExcavator::GetSenseSeed());
	Json->WriteValue(TEXT("known_by_bucket_percent"), Round(100.0 * LidarCheck.ByBucket, 0.1));
	Json->WriteObjectEnd();
	// How well the machine's map matches that same ground.
	Json->WriteObjectStart(TEXT("cab_lidar"));
	Json->WriteValue(TEXT("seen_percent"), Round(100.0 * LidarCheck.Seen, 0.1));
	Json->WriteValue(TEXT("rms_from_true_cm"), Round(LidarCheck.RmsCm, 0.01));
	Json->WriteValue(TEXT("bias_from_true_cm"), Round(LidarCheck.BiasCm, 0.01));
	Json->WriteValue(TEXT("median_from_true_cm"), Round(LidarCheck.MedianCm, 0.01));
	Json->WriteValue(TEXT("in_tolerance_percent"), Round(100.0 * LidarCheck.InTolerance, 0.1));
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
	UE_LOG(LogTemp, Display, TEXT("JOB driver=%s assist=%d score=%.1f rms_cm=%.2f in_tolerance=%.1f%% cut_m3=%.3f fill_m3=%.3f moved_kg=%.0f cycles=%d elapsed_s=%.1f report=%s"),
		bScripted ? TEXT("script") : TEXT("person"), bAssisted ? 1 : 0, GetScore().Total(), Result.RmsCm, 100.0 * Result.InTolerance, Result.CutM3, Result.FillM3, GetMovedKg(), Timer.GetFinished().Num(), Timer.GetElapsed(), bSaved ? *ReportPath : TEXT("could not be saved"));
	if (!bSaved)
	{
		ReportPath.Reset();
	}
}
