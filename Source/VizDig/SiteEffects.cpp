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
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> MistFinder(TEXT("/Game/VizDig/Site/Materials/M_OilMist"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> OilFinder(TEXT("/Game/VizDig/Site/Materials/M_HydraulicOil"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(TEXT("/Engine/BasicShapes/Sphere"));
	MistMaterial = MistFinder.Object;
	OilMaterial = OilFinder.Object;
	DropMesh = SphereFinder.Object;
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> GrainFinder(TEXT("/Game/VizDig/Site/Materials/M_FallingDirt"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube"));
	GrainMaterial = GrainFinder.Object;
	GrainMesh = CubeFinder.Object;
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
	Dusty.Puffs.SetNum(MaxPuffs);
	Misty.Puffs.SetNum(MaxMist);
	Drops.SetNum(MaxDrops);
	Dusty.Mesh = Dust = AddPool(DustMesh, DustMaterial, MaxPuffs, 2);
	Misty.Mesh = Mist = AddPool(DustMesh, MistMaterial, MaxMist, 2);
	Oil = AddPool(DropMesh, OilMaterial, MaxDrops, 0);
	Grains.SetNum(MaxGrains);
	FallingDirt = AddPool(GrainMesh, GrainMaterial, MaxGrains, 0);
}

UInstancedStaticMeshComponent* USiteEffects::AddPool(UStaticMesh* Mesh, UMaterialInterface* Material, int32 Count, int32 NumData)
{
	UInstancedStaticMeshComponent* Pool = NewObject<UInstancedStaticMeshComponent>(GetOwner(), NAME_None, RF_Transient);
	Pool->ComponentTags.Add(Tag);
	Pool->SetupAttachment(GetOwner()->GetRootComponent());
	Pool->SetStaticMesh(Mesh);
	Pool->SetMaterial(0, Material);
	Pool->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Pool->SetCastShadow(false);
	Pool->bAffectDynamicIndirectLighting = false;
	Pool->bAffectDistanceFieldLighting = false;
	Pool->bVisibleInRayTracing = false;
	Pool->SetNumCustomDataFloats(NumData);
	Pool->SetVisibility(false);
	Pool->RegisterComponent();
	TArray<FTransform> Hidden;
	Hidden.Init(FTransform(FQuat::Identity, FVector::ZeroVector, FVector::ZeroVector), Count);
	Pool->AddInstances(Hidden, false, true);
	return Pool;
}

void USiteEffects::EndPlay(const EEndPlayReason::Type Reason)
{
	// The texture is an asset, so it would keep this run's marks.
	WipeMarks();
	Super::EndPlay(Reason);
}

void USiteEffects::ClearMarks()
{
	WipeMarks();
	if (AJobSite* Site = Cast<AJobSite>(GetOwner()))
	{
		Site->PressOldPrints();
	}
}

void USiteEffects::WipeMarks()
{
	Stamps.Reset();
	if (Marks)
	{
		UKismetRenderingLibrary::ClearRenderTarget2D(this, Marks, FLinearColor::Black);
	}
}

void USiteEffects::Press(EImprint Imprint, const FVector2D& Center, double YawDegrees, double Length, double Width, double Pitch, double Phase, bool bMirror, double Strength)
{
	const double FromU = -FMath::Frac(Phase / Pitch);
	Stamps.Add({ Center, FVector2D(Length, Width), YawDegrees, FromU, FromU + Length / Pitch, Imprint, bMirror, Strength });
}

void USiteEffects::Puff(const FVector& Location, const FVector& Velocity, double Size, double Thickness)
{
	AddPuff(Dusty, Location, Velocity, Size, Thickness);
}

USiteEffects::FPuff* USiteEffects::AddPuff(FCloud& Cloud, const FVector& Location, const FVector& Velocity, double Size, double Thickness)
{
	if (Cloud.Puffs.Num() == 0)
	{
		return nullptr;
	}
	FPuff& New = Cloud.Puffs[Cloud.Next];
	Cloud.Next = (Cloud.Next + 1) % Cloud.Puffs.Num();
	New.Location = Location;
	New.Velocity = Velocity;
	New.Size = Size * FMath::FRandRange(0.8, 1.25);
	New.Thickness = Thickness * FMath::FRandRange(0.7, 1.0);
	New.Seed = FMath::FRand();
	New.Age = 0.0;
	New.Life = FMath::FRandRange(6.0, 11.0);
	return &New;
}

void USiteEffects::SprayOil(const FVector& From, const FVector& Along, double Strength, bool bBurst, double Dt)
{
	if (Drops.Num() == 0 || Strength <= 0.0)
	{
		return;
	}
	const auto AddDrop = [&](const FVector& Velocity)
	{
		FDrop& New = Drops[NextDrop];
		NextDrop = (NextDrop + 1) % Drops.Num();
		New.Location = From;
		New.Velocity = Velocity;
		New.Size = FMath::Lerp(1.4, 6.0, FMath::Cube(FMath::FRand()));
		New.bLanded = false;
		bDropsFlying = true;
	};
	const auto AddMist = [&](const FVector& Velocity, double Size, double Thickness)
	{
		if (FPuff* New = AddPuff(Misty, From, Velocity, Size, Thickness))
		{
			New->Life = FMath::FRandRange(1.8, 4.2);
		}
	};
	if (bBurst)
	{
		// The seal lets go all at once, every way.
		for (int32 I = 0; I < 220; ++I) { AddDrop((FMath::VRand() + 0.6 * Along) * FMath::FRandRange(250.0, 1100.0)); }
		for (int32 I = 0; I < 60; ++I) { AddMist((FMath::VRand() + 0.5 * Along) * FMath::FRandRange(80.0, 620.0), 95.0, 1.0); }
	}
	// Real oil leaves at over 200 m/s and turns to mist at once. These are the bigger drops, slowed by the air.
	OwedDrops += 300.0 * Strength * Dt;
	OwedMist += 85.0 * Strength * Dt;
	const double Pace = FMath::Lerp(0.25, 1.0, Strength);
	for (; OwedDrops >= 1.0; OwedDrops -= 1.0) { AddDrop(FMath::VRandCone(Along, 0.3f) * FMath::FRandRange(500.0, 1700.0) * Pace); }
	for (; OwedMist >= 1.0; OwedMist -= 1.0) { AddMist(FMath::VRandCone(Along, 0.25f) * FMath::FRandRange(300.0, 1500.0) * Pace, 60.0, FMath::Lerp(0.5, 1.0, Strength)); }
}

void USiteEffects::ClearOil()
{
	for (FDrop& Drop : Drops) { Drop = FDrop(); }
	for (FPuff& Puff : Misty.Puffs) { Puff.Age = Puff.Life; }
	bDropsFlying = false;
	if (Oil)
	{
		TArray<FTransform> Hidden;
		Hidden.Init(FTransform(FQuat::Identity, FVector::ZeroVector, FVector::ZeroVector), Drops.Num());
		Oil->BatchUpdateInstancesTransforms(0, Hidden, true, true, true);
		Oil->SetVisibility(false);
	}
}

void USiteEffects::DrawDrops(double Dt)
{
	if (!Oil || !bDropsFlying)
	{
		return;
	}
	const double Ground = GetOwner()->GetActorLocation().Z;
	bDropsFlying = false;
	TArray<FTransform> Poses;
	Poses.Reserve(Drops.Num());
	for (FDrop& Drop : Drops)
	{
		if (Drop.Size > 0.0 && !Drop.bLanded)
		{
			Drop.Velocity *= FMath::Exp(-0.6 * Dt);
			Drop.Velocity.Z -= 981.0 * Dt;
			Drop.Location += Drop.Velocity * Dt;
			if (Drop.Location.Z <= Ground)
			{
				Drop.Location.Z = Ground + 0.3;
				Drop.bLanded = true;
				// Drops spread to a stain several times their size.
				Drop.Size = Dug.bIsValid && Dug.IsInside(FVector2D(Drop.Location)) ? 0.0 : Drop.Size * FMath::FRandRange(3.0, 7.0);
			}
			else
			{
				bDropsFlying = true;
			}
		}
		const double Scale = Drop.Size / 100.0;
		// In the air they are drawn out along the way they go, as a camera would catch them.
		Poses.Add(Drop.bLanded ? FTransform(FQuat(FVector::UpVector, Drop.Size), Drop.Location, FVector(Scale, Scale * 0.7, 0.004))
			: FTransform(FRotationMatrix::MakeFromX(Drop.Velocity).ToQuat(), Drop.Location, FVector(Scale * (1.0 + Drop.Velocity.Size() / 160.0), Scale, Scale)));
	}
	Oil->SetVisibility(true);
	Oil->BatchUpdateInstancesTransforms(0, Poses, true, true, true);
}

void USiteEffects::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (Stamps.Num() > 0)
	{
		DrawStamps();
	}
	const double Dt = FMath::Min(double(DeltaTime), 1.0 / 30.0);
	DrawPuffs(Dusty, Dt);
	DrawPuffs(Misty, Dt);
	DrawDrops(Dt);
	DrawGrains(Dt);
}

void USiteEffects::DropGrain(const FVector& From, const FVector& Velocity)
{
	if (Grains.Num() > 0)
	{
		// Mostly fines, and a few crumbs.
		Grains[NextGrain] = { From, Velocity, FMath::Lerp(0.35, 1.1, FMath::Pow(FMath::FRand(), 4.0)), false };
		NextGrain = (NextGrain + 1) % Grains.Num();
		bGrainsFalling = true;
	}
}

void USiteEffects::DrawGrains(double Dt)
{
	if (!FallingDirt || (!bGrainsFalling && !bGrainsShown))
	{
		return;
	}
	// Down past the bottom of a pit. The ground hides them before that.
	const double Bottom = GetOwner()->GetActorLocation().Z - 60.0;
	bGrainsFalling = false;
	TArray<FTransform> Poses;
	Poses.Reserve(Grains.Num());
	for (FDrop& Grain : Grains)
	{
		if (Grain.Size > 0.0)
		{
			Grain.Velocity *= FMath::Exp(-0.5 * Dt);
			Grain.Velocity.Z -= 981.0 * Dt;
			Grain.Location += Grain.Velocity * Dt;
			Grain.Size = Grain.Location.Z < Bottom ? 0.0 : Grain.Size;
			bGrainsFalling |= Grain.Size > 0.0;
		}
		// Drawn out along its way, as a camera would catch it, but not so far that close up it looks like a stick.
		const double Width = Grain.Size / 100.0;
		Poses.Add(Grain.Size > 0.0 ? FTransform(FRotationMatrix::MakeFromX(Grain.Velocity).ToQuat(), Grain.Location, FVector(Width * (1.0 + FMath::Min(2.5, Grain.Velocity.Size() / 120.0)), Width, Width * 0.8))
			: FTransform(FQuat::Identity, FVector::ZeroVector, FVector::ZeroVector));
	}
	FallingDirt->BatchUpdateInstancesTransforms(0, Poses, true, true, true);
	if (bGrainsFalling != bGrainsShown)
	{
		FallingDirt->SetVisibility(bGrainsFalling);
		bGrainsShown = bGrainsFalling;
	}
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
				FCanvasTileItem Item((Stamp.Center - Area.Min) * PerCm - 0.5 * Pixels, Image->GetResource(), Pixels, FVector2D(Stamp.FromU, Near), FVector2D(Stamp.ToU, 1.0 - Near), FLinearColor(FVector(Stamp.Strength)));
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

void USiteEffects::DrawPuffs(FCloud& Cloud, double Dt)
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	if (!Cloud.Mesh || !Player || !Player->PlayerCameraManager)
	{
		return;
	}
	const FVector Eye = Player->PlayerCameraManager->GetCameraLocation();
	// A light breeze. Much more, and the trail leaves with the machine.
	const FVector Wind(9.0, -14.0, 5.0);
	bool bAny = false;
	TArray<FTransform, TInlineAllocator<MaxPuffs>> Poses;
	for (int32 I = 0; I < Cloud.Puffs.Num(); ++I)
	{
		FPuff& P = Cloud.Puffs[I];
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
		Cloud.Mesh->SetCustomData(I, MakeArrayView(Data, 2), false);
	}
	if (bAny || Cloud.bShown)
	{
		Cloud.Mesh->BatchUpdateInstancesTransforms(0, TArray<FTransform>(Poses), true, true, true);
	}
	if (bAny != Cloud.bShown)
	{
		Cloud.Mesh->SetVisibility(bAny);
		Cloud.bShown = bAny;
	}
}
