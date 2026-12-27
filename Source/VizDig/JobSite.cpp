#include "JobSite.h"

#include "Async/ParallelFor.h"
#include "Components/BoxComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "PCGComponent.h"
#include "ProceduralMeshComponent.h"
#include "SiteEffects.h"
#include "SiteLayout.h"
#include "SoilPit.h"

DEFINE_LOG_CATEGORY_STATIC(LogJobSite, Log, All);

static FAutoConsoleCommandWithWorldAndArgs CmdSite(TEXT("VizDig.Site"), TEXT("Builds the site with this seed, or a new one if no seed is given."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		for (TActorIterator<AJobSite> It(World); It; ++It)
		{
			if (Args.IsEmpty())
			{
				It->NewSite();
			}
			else
			{
				It->SetSeed(FCString::Atoi(*Args[0]));
			}
		}
	}));

AJobSite::AJobSite()
{
	PrimaryActorTick.bCanEverTick = false;
	// PCG works out where it may build from the actor's bounds.
	UBoxComponent* Bounds = CreateDefaultSubobject<UBoxComponent>(TEXT("Bounds"));
	Bounds->SetBoxExtent(FVector(FSiteLayout::Extent, FSiteLayout::Extent, 5000.0));
	Bounds->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Bounds->bDrawOnlyIfSelected = true;
	RootComponent = Bounds;
	Dressing = CreateDefaultSubobject<UPCGComponent>(TEXT("Dressing"));
	Dressing->GenerationTrigger = EPCGComponentGenerationTrigger::GenerateOnDemand;
	Effects = CreateDefaultSubobject<USiteEffects>(TEXT("Effects"));
}

void AJobSite::NewSite()
{
	// Four digits are easy to read off the screen and type back in.
	int32 Next = Seed;
	while (Next == Seed)
	{
		Next = FMath::RandRange(1000, 9999);
	}
	SetSeed(Next);
}

void AJobSite::SetSeed(int32 InSeed)
{
#if WITH_EDITOR
	Modify();
#endif
	Seed = InSeed;
	Rebuild();
}

void AJobSite::Rebuild()
{
	if (IsTemplate() || !GetWorld())
	{
		return;
	}
	const double Start = FPlatformTime::Seconds();
	Layout = MakeShared<const FSiteLayout>(Seed);
	BuildGround();
	ApplyLook();
	if (Effects && HasActorBegunPlay())
	{
		Effects->ClearMarks();
	}
	GroundMs = (FPlatformTime::Seconds() - Start) * 1000.0;
	Dress();
}

void AJobSite::PressOldPrints()
{
	if (!Layout || !Effects)
	{
		return;
	}
	for (const FSiteTrail& Trail : Layout->GetTrails())
	{
		const double Pitch = Trail.bTracked ? 22.06 : 19.0;
		for (int32 I = 0; I + 1 < Trail.Path.Num(); ++I)
		{
			const FVector2D Ahead = (Trail.Path[I + 1] - Trail.Path[I]) / FSiteTrail::StepCm, Across(-Ahead.Y, Ahead.X);
			for (const double Side : { -1.0, 1.0 })
			{
				const FVector2D At = 0.5 * (Trail.Path[I] + Trail.Path[I + 1]) + Side * Trail.HalfGauge * Across;
				// Weather has taken the shallow ones.
				const double Crisp = FMath::SmoothStep(0.6, 3.6, -Layout->RutHeight(At));
				if (Crisp > 0.02)
				{
					Effects->Press(Trail.bTracked ? EImprint::Track : EImprint::Tire, At, FMath::RadiansToDegrees(FMath::Atan2(Ahead.Y, Ahead.X)), FSiteTrail::StepCm + 6.0, Trail.Width - 6.0, Pitch, -I * FSiteTrail::StepCm, Side < 0.0, 0.85 * Crisp);
				}
			}
		}
	}
}

FString AJobSite::Describe() const
{
	return Layout ? FString::Printf(TEXT("Site %d, %s"), Seed, Layout->Soil.Name) : FString();
}

void AJobSite::PostRegisterAllComponents()
{
	Super::PostRegisterAllComponents();
	if (!Layout && !IsTemplate() && GetWorld() && GetWorld()->WorldType == EWorldType::Editor && !IsRunningCommandlet())
	{
		Rebuild();
	}
}

void AJobSite::BeginPlay()
{
	// Playing in the editor copies the preview's meshes but not PCG's record of them, so it would dress the site twice.
	TInlineComponentArray<UInstancedStaticMeshComponent*> Copied(this);
	for (UInstancedStaticMeshComponent* Mesh : Copied)
	{
		Mesh->DestroyComponent();
	}
	// After that, because the effects make an instanced mesh of their own.
	Super::BeginPlay();
	Rebuild();
}

void AJobSite::EndPlay(const EEndPlayReason::Type Reason)
{
	FTSTicker::RemoveTicker(PendingDress);
	Super::EndPlay(Reason);
}

void AJobSite::BeginDestroy()
{
	FTSTicker::RemoveTicker(PendingDress);
	Super::BeginDestroy();
}

#if WITH_EDITOR
void AJobSite::PostEditChangeProperty(FPropertyChangedEvent& Event)
{
	Super::PostEditChangeProperty(Event);
	Rebuild();
}
#endif

void AJobSite::BuildGround()
{
	// The live soil fills a hole in the ground. The pit's own rim closes the gap around it.
	FBox2D Hole(ForceInit);
	for (TActorIterator<ASoilPit> It(GetWorld()); It; ++It)
	{
		const FVector2D Center(It->GetActorLocation());
		const FVector2D Half(It->GroundReach);
		Hole = FBox2D(Center - Half, Center + Half);
	}

	// Fine near the machines and coarser outward. Lines run exactly along the hole.
	const auto Lines = [](double HoleMin, double HoleMax)
	{
		TArray<double> At;
		constexpr double Fine = 16.0, FineReach = 3300.0;
		const int32 Inside = FMath::Max(1, FMath::RoundToInt((HoleMax - HoleMin) / Fine));
		for (int32 I = 0; I <= Inside; ++I)
		{
			At.Add(FMath::Lerp(HoleMin, HoleMax, double(I) / Inside));
		}
		TArray<double> Below;
		for (const double Way : { -1.0, 1.0 })
		{
			double X = Way < 0 ? HoleMin : HoleMax, Step = Fine;
			while (Way * X < FSiteLayout::Horizon)
			{
				Step = Way * X > FineReach ? FMath::Min(Step * 1.05, Way * X < FSiteLayout::Extent ? 420.0 : 12000.0) : Fine;
				X += Way * Step;
				(Way < 0 ? Below : At).Add(X);
			}
		}
		Algo::Reverse(Below);
		Below.Append(At);
		return Below;
	};
	const TArray<double> Xs = Lines(Hole.bIsValid ? Hole.Min.X : -100.0, Hole.bIsValid ? Hole.Max.X : 100.0);
	const TArray<double> Ys = Lines(Hole.bIsValid ? Hole.Min.Y : -100.0, Hole.bIsValid ? Hole.Max.Y : 100.0);
	const int32 NX = Xs.Num(), NY = Ys.Num();

	TArray<FVector> Points, Normals;
	TArray<FLinearColor> Masks;
	Points.SetNumUninitialized(NX * NY);
	Normals.SetNumUninitialized(NX * NY);
	Masks.SetNumUninitialized(NX * NY);
	ParallelFor(NY, [&](int32 Y)
	{
		for (int32 X = 0; X < NX; ++X)
		{
			const FVector2D P(Xs[X], Ys[Y]);
			const FSiteGround G = Layout->Sample(P);
			Points[Y * NX + X] = FVector(P, G.Height);
			Masks[Y * NX + X] = FLinearColor(G.Road, G.Cut, G.Field, G.Loose);
		}
	});
	ParallelFor(NY, [&](int32 Y)
	{
		for (int32 X = 0; X < NX; ++X)
		{
			const FVector DX = Points[Y * NX + FMath::Min(X + 1, NX - 1)] - Points[Y * NX + FMath::Max(X - 1, 0)];
			const FVector DY = Points[FMath::Min(Y + 1, NY - 1) * NX + X] - Points[FMath::Max(Y - 1, 0) * NX + X];
			Normals[Y * NX + X] = FVector::CrossProduct(DX, DY).GetSafeNormal();
		}
	});
	TArray<int32> Triangles;
	Triangles.Reserve(NX * NY * 6);
	for (int32 Y = 0; Y + 1 < NY; ++Y)
	{
		for (int32 X = 0; X + 1 < NX; ++X)
		{
			const FVector2D Middle(0.5 * (Xs[X] + Xs[X + 1]), 0.5 * (Ys[Y] + Ys[Y + 1]));
			if (Hole.bIsValid && Hole.IsInside(Middle))
			{
				continue;
			}
			const int32 A = Y * NX + X, B = A + 1, C = A + NX, D = C + 1;
			Triangles.Append({ A, C, B, B, C, D });
		}
	}

	if (!Ground)
	{
		Ground = NewObject<UProceduralMeshComponent>(this, NAME_None, RF_Transient);
		Ground->CreationMethod = EComponentCreationMethod::Instance;
		Ground->SetupAttachment(RootComponent);
		Ground->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Ground->bUseAsyncCooking = true;
		Ground->RegisterComponent();
	}
	Ground->CreateMeshSection_LinearColor(0, Points, Triangles, Normals, TArray<FVector2D>(), Masks, TArray<FProcMeshTangent>(), false);
	Ground->SetMaterial(0, GroundMaterial);
}

void AJobSite::ApplyLook()
{
	if (SoilColors)
	{
		if (UMaterialParameterCollectionInstance* Colors = GetWorld()->GetParameterCollectionInstance(SoilColors))
		{
			Colors->SetVectorParameterValue(TEXT("Loose"), Layout->Soil.Loose);
			Colors->SetVectorParameterValue(TEXT("Deep"), Layout->Soil.Deep);
		}
	}
	for (TActorIterator<ADirectionalLight> It(GetWorld()); It; ++It)
	{
		It->SetActorRotation(Layout->Sun);
	}
}

void AJobSite::Dress()
{
	bDressed = false;
	// Wait a frame, because PCG isn't ready yet while a level loads.
	FTSTicker::RemoveTicker(PendingDress);
	PendingDress = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(this, [this](float)
	{
		if (!Dressing || !Dressing->GetGraph())
		{
			bDressed = true;
			return false;
		}
		if (Dressing->IsGenerating())
		{
			Dressing->CancelGeneration();
			return true;
		}
		Dressing->OnPCGGraphGeneratedDelegate.RemoveAll(this);
		Dressing->OnPCGGraphGeneratedDelegate.AddUObject(this, &AJobSite::OnDressed);
#if WITH_EDITOR
		// Shown in the editor but not saved with the level.
		Dressing->SetEditingMode(EPCGEditorDirtyMode::Preview, EPCGEditorDirtyMode::Preview);
#endif
		Dressing->Seed = Seed;
		DressStart = FPlatformTime::Seconds();
		Dressing->GenerateLocal(true);
		return false;
	}));
}

void AJobSite::OnDressed(UPCGComponent* Component)
{
	bDressed = true;
	// Order doesn't matter, so the same site always gives the same number.
	uint32 Sum = 0;
	int32 Count = 0;
	TInlineComponentArray<UInstancedStaticMeshComponent*> Instanced(this);
	for (const UInstancedStaticMeshComponent* Mesh : Instanced)
	{
		if (Mesh->ComponentHasTag(USiteEffects::Tag))
		{
			continue;
		}
		const uint32 Name = Mesh->GetStaticMesh() ? GetTypeHash(Mesh->GetStaticMesh()->GetName()) : 0;
		for (int32 I = 0; I < Mesh->GetInstanceCount(); ++I)
		{
			FTransform T;
			Mesh->GetInstanceTransform(I, T, true);
			const FIntVector3 P(FMath::RoundToInt(T.GetLocation().X * 10), FMath::RoundToInt(T.GetLocation().Y * 10), FMath::RoundToInt(T.GetLocation().Z * 10));
			Sum += FCrc::MemCrc32(&P, sizeof(P), Name + FMath::RoundToInt(T.GetScale3D().X * 1000));
			++Count;
		}
	}
	UE_LOG(LogJobSite, Display, TEXT("SITE seed=%d soil=\"%s\" layout=%08x instances=%d dressing=%08x ground_ms=%.0f dressing_ms=%.0f"),
		Seed, Layout->Soil.Name, Layout->Hash(), Count, Sum, GroundMs, (FPlatformTime::Seconds() - DressStart) * 1000.0);
}
