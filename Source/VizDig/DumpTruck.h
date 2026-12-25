#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "DumpTruck.generated.h"

/**
 * A parked dump truck. Its bed is a real container in the soil solver, so it holds and weighs what lands in it.
 * The model faces +Y with its origin on the ground. Boxes are in that space, in centimeters.
 */
UCLASS()
class VIZDIG_API ADumpTruck : public AActor
{
	GENERATED_BODY()

public:
	ADumpTruck();

	/** The space inside the bed, floor to rim. */
	UPROPERTY(EditAnywhere, Category = "Truck")
	FBox Bed = FBox(FVector(-130, -473, 184), FVector(130, 128, 290));

	/** Solid parts the arm must stay out of. */
	UPROPERTY(EditAnywhere, Category = "Truck")
	TArray<FBox> Solids = {
		FBox(FVector(-139, -490, 0), FVector(139, 130, 290)), // bed
		FBox(FVector(-139, 128, 0), FVector(139, 144, 380)), // headboard
		FBox(FVector(-168, 144, 0), FVector(168, 542, 423)) }; // cab and hood

	/** Soil in the bed, up to its rim. */
	double GetLoadKg() const;

	/** How far a point is inside the truck, in centimeters. */
	double Overrun(const FVector& WorldPoint) const;

	virtual void BeginPlay() override;

private:
	TWeakObjectPtr<class ASoilPit> Pit;
};
