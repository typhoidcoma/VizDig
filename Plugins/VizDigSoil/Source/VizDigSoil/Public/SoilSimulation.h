#pragma once

#include "CoreMinimal.h"

/** Bucket motion for one step. Positions in meters, simulation space, Z up. */
struct FSoilBucketState
{
	FTransform Pose = FTransform::Identity;
	FVector LinearVelocity = FVector::ZeroVector;
	/** Radians per second. */
	FVector AngularVelocity = FVector::ZeroVector;
};

/** Load the soil puts on the bucket. May lag the pose, so StepIndex says which step it belongs to. */
struct FSoilBucketLoad
{
	/** Newtons, simulation space. */
	FVector Force = FVector::ZeroVector;
	/** Newton-meters about the bucket pose origin. */
	FVector Torque = FVector::ZeroVector;
	double PayloadKg = 0.0;
	double PayloadVolumeM3 = 0.0;
	uint64 StepIndex = 0;
};

/** Height of resting soil, in meters, row-major with X fastest. */
struct FSoilHeightfield
{
	FIntPoint Size = FIntPoint::ZeroValue;
	double CellSizeM = 0.0;
	FVector2D OriginM = FVector2D::ZeroVector;
	TArray<float> HeightsM;
	/** How much lower each column would be if its loose soil were packed as tight as undisturbed ground. */
	TArray<float> LooseM;
	/** Goes up with every new scan. 0 means there hasn't been one. */
	uint32 Version = 0;
};

/**
 * An early plan for swapping solvers. Nothing implements it: the game uses USoilComponent directly, and shares only FSoilHeightfield.
 * Call from the game thread.
 */
class VIZDIGSOIL_API ISoilSimulation
{
public:
	virtual ~ISoilSimulation() = default;

	virtual void Reset() = 0;
	virtual void Step(double DeltaSeconds, const FSoilBucketState& Bucket) = 0;

	virtual FSoilBucketLoad GetBucketLoad() const = 0;
	virtual void GetHeightfield(FSoilHeightfield& Out) const = 0;
	/** Positions of soil that is not resting, in meters. */
	virtual void GetMovingGrains(TArray<FVector3f>& OutPositionsM) const = 0;
	/** All soil: resting, moving and carried. Used to check that volume is conserved. */
	virtual double GetTotalVolumeM3() const = 0;
};
