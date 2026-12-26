#pragma once

#include "SoilMpmSolver.h"

namespace VizDigSoil
{
	/** A block of soil with its low corner at OriginM, 8 particles per cell. */
	inline TArray<FSoilParticle> MakeBlock(const FSoilMpmSettings& Settings, const FVector3f& OriginM, const FVector3f& SizeM)
	{
		const float Spacing = Settings.CellSizeM * 0.5f;
		const FIntVector Count(FMath::RoundToInt(SizeM.X / Spacing), FMath::RoundToInt(SizeM.Y / Spacing), FMath::RoundToInt(SizeM.Z / Spacing));
		FRandomStream Random(1);
		TArray<FSoilParticle> Out;
		Out.Reserve(Count.X * Count.Y * Count.Z);
		for (int32 Z = 0; Z < Count.Z; ++Z)
		for (int32 Y = 0; Y < Count.Y; ++Y)
		for (int32 X = 0; X < Count.X; ++X)
		{
			const FVector3f Jitter(Random.FRandRange(-0.2f, 0.2f), Random.FRandRange(-0.2f, 0.2f), Random.FRandRange(-0.2f, 0.2f));
			FSoilParticle& P = Out.AddDefaulted_GetRef();
			P.Position = OriginM + (FVector3f(X + 0.5f, Y + 0.5f, Z + 0.5f) + Jitter) * Spacing;
		}
		return Out;
	}

	/** Gives level, undisturbed soil the stress it has from its own weight, so it doesn't sink when it wakes. */
	inline void SettleUnderWeight(const FSoilMpmSettings& Settings, float SurfaceM, TArrayView<FSoilParticle> Particles)
	{
		const float Lambda = Settings.YoungsModulusPa * Settings.PoissonRatio / ((1.f + Settings.PoissonRatio) * (1.f - 2.f * Settings.PoissonRatio));
		const float Mu = Settings.YoungsModulusPa / (2.f * (1.f + Settings.PoissonRatio));
		constexpr float FrameSeconds = 1.f / 60.f;
		const float StepSeconds = FrameSeconds / FMath::CeilToFloat(FrameSeconds / Settings.MaxTimeStep());
		// Matches how GridToParticlesCS stores stress.
		const float Scale = StepSeconds * 4.f / (FMath::Square(Settings.CellSizeM) * Settings.DensityKgM3);
		for (FSoilParticle& P : Particles)
		{
			const float Weight = Settings.DensityKgM3 * Settings.GravityMS2 * FMath::Max(0.f, SurfaceM - P.Position.Z);
			const float Strain = -Weight / (Lambda + 2.f * Mu);
			const float Sideways = Lambda * Strain;
			P.Affine0.X = P.Affine1.Y = -Scale * Sideways;
			P.Affine2.Z = Scale * Weight;
			P.Affine2.W = FMath::Exp(2.f * Strain);
		}
	}

	/** The same, on the floor in the middle of the domain. */
	inline TArray<FSoilParticle> MakeBlock(const FSoilMpmSettings& Settings, const FVector3f& SizeM)
	{
		const FVector3f Domain = FVector3f(FVector(Settings.GridSize)) * Settings.CellSizeM;
		return MakeBlock(Settings, FVector3f(0.5f * (Domain.X - SizeM.X), 0.5f * (Domain.Y - SizeM.Y), FSoilMpmSolver::Border * Settings.CellSizeM), SizeM);
	}
}
