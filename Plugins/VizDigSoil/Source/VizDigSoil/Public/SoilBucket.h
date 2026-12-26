#pragma once

#include "CoreMinimal.h"

/**
 * A row of identical teeth pointing along -X from the lip. Each is a block from Base to Shoulder that tapers to its tip.
 * Meters, in the container's frame. X and Z are of the middle of a tooth.
 */
struct FSoilTeeth
{
	/** Matches the ToothY array in SoilMpm.usf. */
	static constexpr int32 MaxTeeth = 8;
	/** Middle of each tooth. */
	TArray<float, TInlineAllocator<MaxTeeth>> Y;
	float BaseX = 0.f;
	FVector2f Shoulder = FVector2f::ZeroVector;
	FVector2f Tip = FVector2f::ZeroVector;
	/** Half of the width (X) and thickness (Y). */
	FVector2f ShoulderHalf = FVector2f::ZeroVector;
	FVector2f TipHalf = FVector2f::ZeroVector;
};

/** The inside of a steel container such as a bucket: a convex space bounded by planes. Meters, in the container's own frame. */
struct VIZDIGSOIL_API FSoilBucketShape
{
	/** Walls and openings together. Matches MAX_SHELL_PLANES in SoilMpm.usf. */
	static constexpr int32 MaxPlanes = 16;
	using FPlanes = TArray<FVector4f, TInlineAllocator<MaxPlanes>>;

	/** Outward normal (XYZ) and distance from the origin (W) of each steel side. */
	FPlanes Walls;
	/** The same for each open side. */
	FPlanes Openings;
	/** Longest distance from the origin to a corner of the space. */
	float Radius = 0.f;
	double VolumeM3 = 0.0;
	FSoilTeeth Teeth;
	/** Real thickness of the walls. Zero leaves it to the solver, which likes walls thicker than a cell. */
	float SteelM = 0.f;
	/** The steel thins to EdgeM at the mouth, over EdgeTaperM. No taper leaves the edge as thick as the walls. */
	float EdgeM = 0.f;
	float EdgeTaperM = 0.f;

	/** Includes soil touching the steel, within Tolerance. */
	bool Contains(const FVector& P, double Tolerance = 0.005) const;

	/** From any set of planes that closes off a space. */
	static FSoilBucketShape FromPlanes(TConstArrayView<FVector4f> InWalls, TConstArrayView<FVector4f> InOpenings);

	/**
	 * A side profile (X forward, Z up) extruded sideways along Y.
	 * Corners run in order from the lip, around the back, to the other end of the mouth, and must be convex.
	 */
	static FSoilBucketShape FromProfile(TConstArrayView<FVector2f> Corners, float HalfWidth);

	/** A plain box with its mouth facing forward. */
	static FSoilBucketShape Box(const FVector3f& Half);

	/** An open-topped box. */
	static FSoilBucketShape Bed(const FVector3f& Half);

	/** The excavator model's bucket as it hangs at rest, measured from its mesh. The origin is ExcavatorOrigin in the model's side view. */
	static FVector2f ExcavatorOriginCm() { return FVector2f(510.f, -165.f); }
	static FSoilBucketShape Excavator();
};
