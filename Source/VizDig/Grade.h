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
	/** Height above the target for each cell of the heightfield, in centimeters. Ground dug past the lines has its height above ground level, which is negative. The rest of the ground outside the area is Outside. */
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
	/** Soil dug from outside the area, further out than PastLinesCm. */
	double OutsideM3 = 0.0;
	/** How far past the lines digging may go. Public works specs allow 6 inches each side. */
	static constexpr double PastLinesCm = 15.0;
	/** Shallower than this outside the lines is a track rut or a scuff. */
	static constexpr double ScuffCm = 5.0;
};

/** What it takes to pass a job. Time only matters for the score, and for the time limit. */
struct FPassRule
{
	/** This much of the area has to be within tolerance. */
	double GreenPercent = 60.0;
	/** Digging outside the area can add up to this share of the job's volume. Past it, the score has no points left for care either. */
	static constexpr double OutsideShare = 0.25;

	bool IsGreenEnough(const FGradeResult& End) const { return 100.0 * End.InTolerance >= GreenPercent; }
	static double OutsideLimitM3(const FGradeResult& Start) { return OutsideShare * Start.CutM3; }
	static bool IsTooWide(const FGradeResult& Start, const FGradeResult& End) { return Start.CutM3 > 0.0 && End.OutsideM3 > OutsideLimitM3(Start); }
	bool Passes(const FGradeResult& Start, const FGradeResult& End) const { return IsGreenEnough(End) && !IsTooWide(Start, End); }
};

/** Points for a job, out of 100. */
struct FJobScore
{
	/** Out of 70: half a point for each percent in tolerance, and up to 20 for how much of the starting error is gone. */
	double Accuracy = 0.0;
	/** Out of 10. Digging too deep or past the lines loses them all once it adds up to a quarter of the job's volume. */
	double Care = 0.0;
	/** Out of 20. All of them at par time or faster. */
	double Speed = 0.0;

	double Total() const { return Accuracy + Care + Speed; }
};

/** Care and speed only count for the share of the dirt that was dug, so doing nothing quickly scores nothing. */
VIZDIG_API FJobScore ScoreJob(const FGradeResult& Start, const FGradeResult& End, double Seconds, double ParSeconds);

/** Grades the cells whose centers are inside the target area, and adds up what was dug past its lines. Skips cells whose height is not a number, which a sensor has not seen. */
VIZDIG_API FGradeResult EvaluateGrade(const FSoilHeightfield& Ground, const FGradeTarget& Target, double ToleranceCm);

/** What to dig. Centimeters, from the middle of the pit. */
struct FDigPlan
{
	FVector2D Center = FVector2D::ZeroVector;
	FVector2D Size = FVector2D::ZeroVector;
	/** At the middle of the area. */
	double Depth = 0.0;
	/** Rise along X, in percent. */
	double Slope = 0.0;
	double Tolerance = 0.0;
	double ParTime = 0.0;
	/** The ground that can be dug, with the target somewhere inside. */
	FVector Pit = FVector(900, 720, 180);

	/** One bucket wide, so it is dug from one spot, straight ahead. */
	bool IsTrench() const { return Size.Y <= 155.0; }
};

/**
 * A dig of some difficulty, from 1 to 5. The same number and level always give the same dig.
 * Level 1 is a short trench. Higher levels are wide, so the machine has to move, and get bigger, deeper and sloped, and allow less error.
 * Every one fits in the pit with room for its sides to slump.
 */
VIZDIG_API FDigPlan PlanDig(int32 Number, int32 Level);
