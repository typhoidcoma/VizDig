#include "DumpTruck.h"

#include "EngineUtils.h"
#include "SoilPit.h"

ADumpTruck::ADumpTruck()
{
	PrimaryActorTick.bCanEverTick = false;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void ADumpTruck::BeginPlay()
{
	Super::BeginPlay();
	for (ASoilPit* Found : TActorRange<ASoilPit>(GetWorld()))
	{
		Pit = Found;
		// The soil's containers face +X where the model faces +Y.
		const FVector Half = Bed.GetExtent() / 100.0;
		Pit->Soil->SetContainer(FSoilBucketShape::Bed(FVector3f(Half.Y, Half.X, Half.Z)),
			FTransform(FRotator(0, 90, 0), Bed.GetCenter()) * GetActorTransform());
		break;
	}
}

double ADumpTruck::GetLoadKg() const
{
	return Pit.IsValid() ? Pit->Soil->GetLoad().ContainerKg : 0.0;
}

double ADumpTruck::Overrun(const FVector& WorldPoint) const
{
	const FVector P = GetActorTransform().InverseTransformPosition(WorldPoint);
	double Worst = 0.0;
	for (const FBox& Solid : Solids)
	{
		const FVector Depth = Solid.GetExtent() - (P - Solid.GetCenter()).GetAbs();
		// Nothing gets out through the ground, so measure height from the top only.
		Worst = FMath::Max(Worst, FMath::Min3(Depth.X, Depth.Y, Solid.Max.Z - P.Z));
	}
	return Worst;
}
