#pragma once

#include "CoreMinimal.h"

struct FSoilHeightfield;

/** The finished surface the job asks for: a rectangle at a depth, level or sloped. Meters, from ground level in the middle of the pit. */
struct FGradeTarget
{
	FBox2D Area = FBox2D(FVector2D(-1, -1), FVector2D(1, 1));
	/** Depth below the ground at the middle of the area. */
	double Depth = 0.4;
	/** Rise per meter along X. */
	double Slope = 0.0;

	double HeightAt(const FVector2D& P) const { return -Depth + Slope * (P.X - Area.GetCenter().X); }
};

/** How the ground compares with the target. */
struct FGradeResult
{
	/** Height above the target for each cell of the heightfield, in centimeters. Outside the target area it is Outside. */
	TArray<float> ErrorCm;
	static constexpr float Outside = MAX_flt;

	int32 NumCells = 0;
	/** Root mean square height error. */
	double RmsCm = 0.0;
	/** Share of the area within tolerance, 0 to 1. */
	double InTolerance = 0.0;
	/** Soil above the target. */
	double CutM3 = 0.0;
	/** Soil missing below the target, from digging too deep. Never cancels out CutM3. */
	double FillM3 = 0.0;
};

/** Counts the cells whose centers are inside the target area. */
VIZDIG_API FGradeResult EvaluateGrade(const FSoilHeightfield& Ground, const FGradeTarget& Target, double ToleranceCm);
