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

	/** The same, on the floor in the middle of the domain. */
	inline TArray<FSoilParticle> MakeBlock(const FSoilMpmSettings& Settings, const FVector3f& SizeM)
	{
		const FVector3f Domain = FVector3f(FVector(Settings.GridSize)) * Settings.CellSizeM;
		return MakeBlock(Settings, FVector3f(0.5f * (Domain.X - SizeM.X), 0.5f * (Domain.Y - SizeM.Y), FSoilMpmSolver::Border * Settings.CellSizeM), SizeM);
	}
}
