#include "SiteEffects.h"

#include "Camera/PlayerCameraManager.h"
#include "CanvasItem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/Canvas.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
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
	static ConstructorHelpers::FObjectFinder<UTexture2D> TireFinder(TEXT("/Game/VizDig/Site/Textures/T_Imprint_Tire"));
	static ConstructorHelpers::FObjectFinder<UTexture2D> TrackFinder(TEXT("/Game/VizDig/Site/Textures/T_Imprint_Track"));
	Marks = MarksFinder.Object;
	TireImprint = TireFinder.Object;
	TrackImprint = TrackFinder.Object;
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
		// The asset is small. Playing needs about 1 cm a pixel over the whole pad, or the shoes' bars blur together.
		Marks->ResizeTarget(8192, 5852);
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
	Stamps.Reset();
	if (Marks)
	{
		UKismetRenderingLibrary::ClearRenderTarget2D(this, Marks, FLinearColor::Black);
	}
}

void USiteEffects::Press(EImprint Imprint, const FVector2D& Center, double YawDegrees, double Length, double Width, double Pitch, double Phase, bool bMirror)
{
	const double FromU = -FMath::Frac(Phase / Pitch);
	Stamps.Add({ Center, FVector2D(Length, Width), YawDegrees, FromU, FromU + Length / Pitch, Imprint, bMirror });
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
	New.Life = FMath::FRandRange(6.0, 11.0);
}

void USiteEffects::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (Stamps.Num() > 0)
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
			for (const FStamp& Stamp : Stamps)
			{
				const UTexture2D* Image = Stamp.Imprint == EImprint::Tire ? TireImprint : TrackImprint;
				if (!Image || !Image->GetResource())
				{
					continue;
				}
				const FVector2D Pixels = Stamp.Size * PerCm;
				const double Near = Stamp.bMirror ? 1.0 : 0.0;
				FCanvasTileItem Item((Stamp.Center - Area.Min) * PerCm - 0.5 * Pixels, Image->GetResource(), Pixels, FVector2D(Stamp.FromU, Near), FVector2D(Stamp.ToU, 1.0 - Near), FLinearColor::White);
				Item.Rotation = FRotator(0.0, Stamp.Yaw, 0.0);
				Item.PivotPoint = FVector2D(0.5, 0.5);
				Item.BlendMode = SE_BLEND_Opaque;
				Canvas->DrawItem(Item);
			}
		}
		UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(this, Context);
	}
	Stamps.Reset();
}

void USiteEffects::DrawPuffs(double Dt)
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	if (!Dust || !Player || !Player->PlayerCameraManager)
	{
		return;
	}
	const FVector Eye = Player->PlayerCameraManager->GetCameraLocation();
	// A light breeze. Much more, and the trail leaves with the machine.
	const FVector Wind(9.0, -14.0, 5.0);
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
		const double Size = P.Size * (1.0 + 2.2 * FMath::Sqrt(T));
		const FQuat Facing = FRotationMatrix::MakeFromZX(Eye - P.Location, FVector::UpVector).ToQuat();
		Pose = FTransform(Facing * FQuat(FVector::ZAxisVector, P.Seed * UE_TWO_PI), P.Location, FVector(Size / 100.0, Size / 100.0, 1.0));
		const float Data[2] = { float(P.Thickness * FMath::Min(1.0, P.Age / 0.25) * FMath::Pow(1.0 - T, 1.6)), float(P.Seed) };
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
