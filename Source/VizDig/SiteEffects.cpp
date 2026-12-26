#include "SiteEffects.h"

#include "Camera/PlayerCameraManager.h"
#include "CanvasItem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/Canvas.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "JobSite.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Materials/MaterialInterface.h"
#include "SiteLayout.h"
#include "UObject/ConstructorHelpers.h"

static TAutoConsoleVariable<int32> CVarSiteEffects(TEXT("VizDig.Site.Effects"), 1, TEXT("Track marks and dust. 0 is off, to measure what they cost."));

const FName USiteEffects::Tag(TEXT("SiteEffects"));

USiteEffects::USiteEffects()
{
	PrimaryComponentTick.bCanEverTick = true;
	// After the machines have moved.
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
	static ConstructorHelpers::FObjectFinder<UTextureRenderTarget2D> MarksFinder(TEXT("/Game/VizDig/Site/Materials/RT_SiteMarks"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> DustFinder(TEXT("/Game/VizDig/Site/Materials/M_SiteDust"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> PlaneFinder(TEXT("/Engine/BasicShapes/Plane"));
	Marks = MarksFinder.Object;
	DustMaterial = DustFinder.Object;
	DustMesh = PlaneFinder.Object;
}

USiteEffects* USiteEffects::Get(const UWorld* World)
{
	if (CVarSiteEffects.GetValueOnGameThread() == 0)
	{
		return nullptr;
	}
	for (TActorIterator<AJobSite> It(World); It; ++It)
	{
		return It->Effects;
	}
	return nullptr;
}

void USiteEffects::BeginPlay()
{
	Super::BeginPlay();
	if (Marks)
	{
		// The asset is small. Playing needs 1.4 cm a pixel over the whole pad, or the shoes' ribs blur together. M_SiteGround and M_SoilClod assume this size.
		Marks->ResizeTarget(5600, 4000);
	}
	ClearMarks();
	Puffs.SetNum(MaxPuffs);
	Dust = NewObject<UInstancedStaticMeshComponent>(GetOwner(), NAME_None, RF_Transient);
	Dust->ComponentTags.Add(Tag);
	Dust->SetupAttachment(GetOwner()->GetRootComponent());
	Dust->SetStaticMesh(DustMesh);
	Dust->SetMaterial(0, DustMaterial);
	Dust->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Dust->SetCastShadow(false);
	Dust->bAffectDynamicIndirectLighting = false;
	Dust->bAffectDistanceFieldLighting = false;
	Dust->bVisibleInRayTracing = false;
	Dust->SetNumCustomDataFloats(2);
	Dust->SetVisibility(false);
	Dust->RegisterComponent();
	TArray<FTransform> Hidden;
	Hidden.Init(FTransform(FQuat::Identity, FVector::ZeroVector, FVector::ZeroVector), MaxPuffs);
	Dust->AddInstances(Hidden, false, true);
}

void USiteEffects::EndPlay(const EEndPlayReason::Type Reason)
{
	// The texture is an asset, so it would keep this run's marks.
	ClearMarks();
	Super::EndPlay(Reason);
}

void USiteEffects::ClearMarks()
{
	Flats.Reset();
	Ribs.Reset();
	if (Marks)
	{
		UKismetRenderingLibrary::ClearRenderTarget2D(this, Marks, FLinearColor::Black);
	}
}

void USiteEffects::Press(const FVector2D& Center, double YawDegrees, double Length, double Width, double RibSpacing, double RibWidth, double Phase)
{
	constexpr float FlatValue = 0.35f, RibValue = 1.f;
	Flats.Add({ Center, FVector2D(Length, Width), YawDegrees, FlatValue });
	const FVector2D Along(FMath::Cos(FMath::DegreesToRadians(YawDegrees)), FMath::Sin(FMath::DegreesToRadians(YawDegrees)));
	double First = FMath::Fmod(Phase, RibSpacing);
	First += First < 0.0 ? RibSpacing : 0.0;
	for (double At = First - 0.5 * Length; At < 0.5 * Length; At += RibSpacing)
	{
		Ribs.Add({ Center + At * Along, FVector2D(RibWidth, Width), YawDegrees, RibValue });
	}
}

void USiteEffects::Puff(const FVector& Location, const FVector& Velocity, double Size, double Thickness)
{
	if (Puffs.Num() == 0)
	{
		return;
	}
	FPuff& New = Puffs[NextPuff];
	NextPuff = (NextPuff + 1) % MaxPuffs;
	New.Location = Location;
	New.Velocity = Velocity;
	New.Size = Size * FMath::FRandRange(0.8, 1.25);
	New.Thickness = Thickness * FMath::FRandRange(0.7, 1.0);
	New.Seed = FMath::FRand();
	New.Age = 0.0;
	New.Life = FMath::FRandRange(2.0, 3.6);
}

void USiteEffects::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (Flats.Num() > 0)
	{
		DrawStamps();
	}
	DrawPuffs(FMath::Min(double(DeltaTime), 1.0 / 30.0));
}

void USiteEffects::DrawStamps()
{
	if (Marks)
	{
		UCanvas* Canvas = nullptr;
		FVector2D Size;
		FDrawToRenderTargetContext Context;
		UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(this, Marks, Canvas, Size, Context);
		if (Canvas)
		{
			const FBox2D& Area = FSiteLayout::MarksArea;
			const FVector2D PerCm = Size / Area.GetSize();
			for (const TArray<FStamp>* Stamps : { &Flats, &Ribs })
			{
				for (const FStamp& Stamp : *Stamps)
				{
					const FVector2D Pixels = Stamp.Size * PerCm;
					FCanvasTileItem Item((Stamp.Center - Area.Min) * PerCm - 0.5 * Pixels, Pixels, FLinearColor(Stamp.Value, Stamp.Value, Stamp.Value));
					Item.Rotation = FRotator(0.0, Stamp.Yaw, 0.0);
					Item.PivotPoint = FVector2D(0.5, 0.5);
					Item.BlendMode = SE_BLEND_Opaque;
					Canvas->DrawItem(Item);
				}
			}
		}
		UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(this, Context);
	}
	Flats.Reset();
	Ribs.Reset();
}

void USiteEffects::DrawPuffs(double Dt)
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	if (!Dust || !Player || !Player->PlayerCameraManager)
	{
		return;
	}
	const FVector Eye = Player->PlayerCameraManager->GetCameraLocation();
	const FVector Wind(25.0, -35.0, 8.0);
	bool bAny = false;
	TArray<FTransform, TInlineAllocator<MaxPuffs>> Poses;
	for (int32 I = 0; I < Puffs.Num(); ++I)
	{
		FPuff& P = Puffs[I];
		P.Age += Dt;
		FTransform& Pose = Poses.Emplace_GetRef(FQuat::Identity, FVector::ZeroVector, FVector::ZeroVector);
		if (P.Age >= P.Life)
		{
			continue;
		}
		bAny = true;
		// Air stops the puff quickly, then the wind takes it.
		P.Velocity = FMath::Lerp(Wind, P.Velocity, FMath::Exp(-Dt / 0.5));
		P.Location += P.Velocity * Dt;
		const double T = P.Age / P.Life;
		const double Size = P.Size * (1.0 + 1.8 * FMath::Sqrt(T));
		const FQuat Facing = FRotationMatrix::MakeFromZX(Eye - P.Location, FVector::UpVector).ToQuat();
		Pose = FTransform(Facing * FQuat(FVector::ZAxisVector, P.Seed * UE_TWO_PI), P.Location, FVector(Size / 100.0, Size / 100.0, 1.0));
		const float Data[2] = { float(P.Thickness * FMath::Min(1.0, P.Age / 0.15) * FMath::Pow(1.0 - T, 1.4)), float(P.Seed) };
		Dust->SetCustomData(I, MakeArrayView(Data, 2), false);
	}
	if (bAny || bDustShown)
	{
		Dust->BatchUpdateInstancesTransforms(0, TArray<FTransform>(Poses), true, true, true);
	}
	if (bAny != bDustShown)
	{
		Dust->SetVisibility(bAny);
		bDustShown = bAny;
	}
}
