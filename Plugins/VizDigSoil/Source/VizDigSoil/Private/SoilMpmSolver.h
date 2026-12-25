#pragma once

#include "CoreMinimal.h"
#include "RenderGraphResources.h"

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
	float FrictionAngleDeg = 35.f;
	float FloorFriction = 0.7f;
	float GravityMS2 = 9.81f;

	/** Longest stable step, from the speed of sound plus the fastest expected motion. */
	float MaxTimeStep(float MaxSpeedMS = 8.f) const;
};

/** Soil particles on the GPU. Render thread only. */
class FSoilMpmSolver
{
public:
	/** Grid cells next to each wall that soil can't enter. Matches Border in SoilMpm.usf. */
	static constexpr int32 Border = 3;

	void Initialize(FRDGBuilder& GraphBuilder, const FSoilMpmSettings& InSettings, TConstArrayView<FSoilParticle> InitialParticles);
	void AddSteps(FRDGBuilder& GraphBuilder, int32 NumSteps, float StepSeconds);

	const TRefCountPtr<FRDGPooledBuffer>& GetParticles() const { return Particles; }
	int32 GetNumParticles() const { return NumParticles; }

private:
	FSoilMpmSettings Settings;
	int32 NumParticles = 0;
	TRefCountPtr<FRDGPooledBuffer> Particles;
	TRefCountPtr<FRDGPooledBuffer> GridFixed;
};
