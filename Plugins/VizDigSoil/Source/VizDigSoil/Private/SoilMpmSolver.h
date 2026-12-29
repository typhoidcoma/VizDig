#pragma once

#include "CoreMinimal.h"
#include "RenderGraphFwd.h"
#include "RenderGraphResources.h"
#include "SoilBucket.h"
#include "SoilSimulation.h"

class FRDGBuilder;

/** Matches FSoilParticle in SoilMpm.usf. */
struct FSoilParticle
{
	FVector3f Position = FVector3f::ZeroVector;
	float VolumeCorrection = 0.f;
	FVector3f Velocity = FVector3f::ZeroVector;
	float Pad = 0.f;
	FVector4f Affine0 = FVector4f(0, 0, 0, 1);
	FVector4f Affine1 = FVector4f(0, 0, 0, 1);
	FVector4f Affine2 = FVector4f(0, 0, 0, 1);
	FVector4f Shear = FVector4f(0, 0, 0, 0);
};
static_assert(sizeof(FSoilParticle) == 96);

/** SI units. */
struct FSoilMpmSettings
{
	FIntVector GridSize = FIntVector(64, 64, 32);
	float CellSizeM = 0.08f;
	float DensityKgM3 = 1600.f;
	/** Softer than real soil so time steps can be longer. */
	float YoungsModulusPa = 1.0e6f;
	float PoissonRatio = 0.25f;
	/** How fast shaking dies out in soil that is nearly at rest, per second. Real ground carries it off. Here it would bounce between the sides of the pit. */
	float GroundDamping = 30.f;
	float FrictionAngleDeg = 35.f;
	/** Friction once digging has broken the soil into clods. 0 means the same as before. */
	float LooseFrictionAngleDeg = 0.f;
	/** How well undisturbed soil sticks together. Digging breaks the bond. */
	float CohesionPa = 0.f;
	/** Volume of dug soil over its volume in the ground. */
	float SwellFactor = 1.f;
	/** Pressure at which the loosest soil starts to pack down again. 0 means it never does. */
	float CompactPa = 0.f;
	/** How much it packs, in log volume, each time the pressure grows by a factor of e. */
	float CompactIndex = 0.06f;
	float FloorFriction = 0.7f;
	float GravityMS2 = 9.81f;
	/** Solid ground below GroundM, except inside the pit from PitMinM to PitMaxM (X, Y). */
	bool bHasPit = false;
	float GroundM = 0.f;
	FVector2f PitMinM = FVector2f::ZeroVector;
	FVector2f PitMaxM = FVector2f::ZeroVector;

	/** Skip soil that is at rest, away from steel and moving soil. */
	bool bSleep = true;
	/** The soil starts at rest and stays so until something disturbs it. Otherwise everything starts awake. */
	bool bStartAsleep = false;

	/** Longest stable step, from the speed of sound plus the fastest expected motion. */
	float MaxTimeStep(float MaxSpeedMS = 8.f) const;
	/** The cells a surface scan covers: the whole pit, and heaps up to a meter above it. */
	FIntVector SurfaceMin() const;
	FIntVector SurfaceSize() const;
	/** Numbers in a surface scan: every cell, then one more for each column. */
	int32 SurfaceCount() const { const FIntVector Size = SurfaceSize(); return Size.X * Size.Y * (Size.Z + 1); }
	/** At 8 particles per cell. */
	double ParticleMassKg() const { return DensityKgM3 * FMath::Cube(double(CellSizeM)) / 8.0; }
};

/** A bucket moving from Start to End over one AddSteps call. Meters. */
struct FSoilBucketMotion
{
	FTransform Start = FTransform::Identity;
	FTransform End = FTransform::Identity;
	FSoilBucketShape Shape;
	/** Thicker than one cell, so soil on one side can't feel the other side through the grid. */
	float WallM = 0.1f;
	float Friction = 0.4f;
};

/** A track moving from Start to End over one AddSteps call: a belt around two wheels. X is along it and Z up, from its middle. Meters. */
struct FSoilSolidMotion
{
	FTransform Start = FTransform::Identity;
	FTransform End = FTransform::Identity;
	/** Half the distance between the wheels, wheel radius and half width. */
	FVector3f Size = FVector3f::ZeroVector;
	/** How fast the belt runs over the wheels, in m/s. Positive drives forward. */
	float BeltSpeed = 0.f;
	float Friction = 0.6f;
};

/** Raw GPU totals for one shell over one AddSteps call. */
struct FSoilBucketTotals
{
	int32 Values[8];

	/** Newtons, averaged over the call. */
	FVector Force(const struct FSoilMpmSettings& Settings, double Seconds) const;
	/** Newton-meters about the bucket's origin, averaged over the call. */
	FVector Torque(const struct FSoilMpmSettings& Settings, double Seconds) const;
	/** Particles simulated in this call. Only the first shell's totals have it. */
	int32 NumAwake() const { return Values[7]; }
	double CavityParticles(int32 NumSteps) const { return double(Values[6]) / NumSteps; }
};

/** Soil particles on the GPU. Render thread only. */
class FSoilMpmSolver
{
public:
	/** Grid cells next to each wall that soil can't enter. Matches Border in SoilMpm.usf. */
	static constexpr int32 Border = 3;
	/** The digging bucket and one more container. Matches MAX_SHELLS in SoilMpm.usf. */
	static constexpr int32 MaxShells = 2;
	/** Matches MAX_SOLIDS in SoilMpm.usf. */
	static constexpr int32 MaxSolids = 2;

	void Initialize(FRDGBuilder& GraphBuilder, const FSoilMpmSettings& InSettings, TConstArrayView<FSoilParticle> InitialParticles);
	void AddSteps(FRDGBuilder& GraphBuilder, int32 NumSteps, float StepSeconds, TConstArrayView<FSoilBucketMotion> Shells = {}, bool bScanSurface = false, TConstArrayView<FSoilSolidMotion> Solids = {});

	/** Lists the particles next to open space, which are the only ones that can be seen. OutArgs holds a dispatch size and their count. */
	/** The most particles worth drawing at once in a pit this size. */
	static int32 GetMaxShown(const FSoilMpmSettings& Settings, int32 NumParticles);
	FRDGBufferRef ListShown(FRDGBuilder& GraphBuilder, int32 MaxShown, FRDGBufferRef& OutArgs) const;

	const TRefCountPtr<FRDGPooledBuffer>& GetParticles() const { return Particles; }
	/** How far each particle has turned since it was undisturbed, as a quaternion less the identity. Only for drawing. */
	const TRefCountPtr<FRDGPooledBuffer>& GetTurns() const { return Turns; }
	/** Holds MaxShells FSoilBucketTotals for the latest AddSteps call, in the order the shells were given. */
	const TRefCountPtr<FRDGPooledBuffer>& GetBucketTotals() const { return BucketTotals; }
	/** Result of the latest AddSteps call that asked for a surface scan. Turn it into heights with ReadSurface. */
	const TRefCountPtr<FRDGPooledBuffer>& GetSurface() const { return Surface; }
	/** For each block of 4 x 4 x 4 cells, how long it stays awake. */
	const TRefCountPtr<FRDGPooledBuffer>& GetBlockWake() const { return BlockWake; }
	/**
	 * The ground's height in each column of the pit, from how much soil is stacked up from the floor without a gap.
	 * Counting soil keeps volumes exact, where the highest grain in a column reads rough ground too high.
	 * Falling soil is above a gap, so it doesn't count. Heights are from ground level and positions from the middle of the pit.
	 */
	static void ReadSurface(const FSoilMpmSettings& Settings, TConstArrayView<uint32> Cells, FSoilHeightfield& Out);
	int32 GetNumParticles() const { return NumParticles; }

private:
	FSoilMpmSettings Settings;
	int32 NumParticles = 0;
	TRefCountPtr<FRDGPooledBuffer> Particles;
	TRefCountPtr<FRDGPooledBuffer> Turns;
	TRefCountPtr<FRDGPooledBuffer> GridFixed;
	/** Marks blocks of 4 x 4 x 4 nodes that hold soil. All zero between steps. */
	TRefCountPtr<FRDGPooledBuffer> BlockUsed;
	/** Milliseconds each block has left before it may sleep. */
	TRefCountPtr<FRDGPooledBuffer> BlockWake;
	TRefCountPtr<FRDGPooledBuffer> BucketTotals;
	TRefCountPtr<FRDGPooledBuffer> Surface;
};
