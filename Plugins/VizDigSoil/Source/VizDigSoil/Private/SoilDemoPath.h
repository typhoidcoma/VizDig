#pragma once

#include "SoilMpmSolver.h"

/** Scripted dig shared by the tests and the live demo. */
namespace VizDigSoilDemo
{
	/** A block of soil on the floor in the middle of the domain, 8 particles per cell. */
	inline TArray<FSoilParticle> MakeBlock(const FSoilMpmSettings& Settings, const FVector3f& SizeM)
	{
		const float Spacing = Settings.CellSizeM * 0.5f;
		const FIntVector Count(FMath::RoundToInt(SizeM.X / Spacing), FMath::RoundToInt(SizeM.Y / Spacing), FMath::RoundToInt(SizeM.Z / Spacing));
		const FVector3f Origin(
			0.5f * (Settings.GridSize.X * Settings.CellSizeM - Count.X * Spacing),
			0.5f * (Settings.GridSize.Y * Settings.CellSizeM - Count.Y * Spacing),
			FSoilMpmSolver::Border * Settings.CellSizeM);
		FRandomStream Random(1);
		TArray<FSoilParticle> Out;
		Out.Reserve(Count.X * Count.Y * Count.Z);
		for (int32 Z = 0; Z < Count.Z; ++Z)
		for (int32 Y = 0; Y < Count.Y; ++Y)
		for (int32 X = 0; X < Count.X; ++X)
		{
			const FVector3f Jitter(Random.FRandRange(-0.2f, 0.2f), Random.FRandRange(-0.2f, 0.2f), Random.FRandRange(-0.2f, 0.2f));
			FSoilParticle& P = Out.AddDefaulted_GetRef();
			P.Position = Origin + (FVector3f(X + 0.5f, Y + 0.5f, Z + 0.5f) + Jitter) * Spacing;
		}
		return Out;
	}

	struct FKey { double Time, X, Z, MouthUpDeg; };
	/** Enter, drag, curl, lift, hold, dump. Mouth angle is above horizontal. */
	inline const FKey DigPath[] = {
		{ 0.0, 1.10, 2.30, -50 }, { 0.6, 1.10, 2.30, -50 }, { 1.6, 1.20, 1.35, -45 }, { 2.2, 1.50, 0.98, -20 }, { 3.8, 2.90, 0.98, 0 },
		{ 5.0, 3.30, 1.45, 80 }, { 6.0, 3.30, 2.35, 90 }, { 8.0, 3.30, 2.35, 90 }, { 9.0, 3.30, 2.35, -80 }, { 10.0, 3.30, 2.35, -80 }, { 11.5, 1.10, 2.30, -50 } };
	constexpr double HoldStart = 7.0, HoldEnd = 8.0, DigEnd = 10.0, LoopEnd = 11.5;

	inline FTransform BucketPose(double Time, double Y)
	{
		int32 I = 0;
		while (I + 2 < UE_ARRAY_COUNT(DigPath) && Time >= DigPath[I + 1].Time)
		{
			++I;
		}
		const FKey& A = DigPath[I];
		const FKey& B = DigPath[I + 1];
		const double T = FMath::SmoothStep(0.0, 1.0, FMath::Clamp((Time - A.Time) / (B.Time - A.Time), 0.0, 1.0));
		return FTransform(FRotator(FMath::Lerp(A.MouthUpDeg, B.MouthUpDeg, T), 0.0, 0.0), FVector(FMath::Lerp(A.X, B.X, T), Y, FMath::Lerp(A.Z, B.Z, T)));
	}
}
