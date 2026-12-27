#include "Grade.h"

#include "SoilSimulation.h"

FGradeResult EvaluateGrade(const FSoilHeightfield& Ground, const FGradeTarget& Target, double ToleranceCm)
{
	FGradeResult Out;
	Out.ErrorCm.Init(FGradeResult::Outside, Ground.HeightsM.Num());
	const double CellArea = FMath::Square(Ground.CellSizeM);
	double Squares = 0.0;
	int32 NumGood = 0;
	for (int32 Y = 0; Y < Ground.Size.Y; ++Y)
	{
		for (int32 X = 0; X < Ground.Size.X; ++X)
		{
			const FVector2D P = Ground.OriginM + FVector2D(X + 0.5, Y + 0.5) * Ground.CellSizeM;
			const int32 Index = X + Ground.Size.X * Y;
			if (!FMath::IsFinite(Ground.HeightsM[Index]))
			{
				// Never seen.
				continue;
			}
			if (!Target.Area.IsInside(P))
			{
				const double Height = Ground.HeightsM[Index];
				if (100.0 * Height < -FGradeResult::ScuffCm && Target.Area.ComputeSquaredDistanceToPoint(P) > FMath::Square(0.01 * FGradeResult::PastLinesCm + UE_KINDA_SMALL_NUMBER))
				{
					Out.ErrorCm[Index] = float(100.0 * Height);
					Out.OutsideM3 -= Height * CellArea;
				}
				continue;
			}
			const double Error = Ground.HeightsM[Index] - Target.HeightAt(P);
			Out.ErrorCm[Index] = float(100.0 * Error);
			++Out.NumCells;
			Squares += FMath::Square(100.0 * Error);
			NumGood += FMath::Abs(100.0 * Error) <= ToleranceCm ? 1 : 0;
			(Error > 0.0 ? Out.CutM3 : Out.FillM3) += FMath::Abs(Error) * CellArea;
		}
	}
	if (Out.NumCells > 0)
	{
		Out.RmsCm = FMath::Sqrt(Squares / Out.NumCells);
		Out.InTolerance = double(NumGood) / Out.NumCells;
	}
	return Out;
}

FJobScore ScoreJob(const FGradeResult& Start, const FGradeResult& End, double Seconds, double ParSeconds)
{
	FJobScore Out;
	if (Start.CutM3 <= 0.0 || Start.RmsCm <= 0.0 || Seconds <= 0.0)
	{
		return Out;
	}
	const double Dug = FMath::Clamp(1.0 - End.CutM3 / Start.CutM3, 0.0, 1.0);
	const double Improvement = FMath::Clamp(1.0 - End.RmsCm / Start.RmsCm, 0.0, 1.0);
	Out.Accuracy = 50.0 * End.InTolerance + 20.0 * Improvement;
	Out.Care = 10.0 * Dug * FMath::Clamp(1.0 - (End.FillM3 + End.OutsideM3) / FPassRule::OutsideLimitM3(Start), 0.0, 1.0);
	Out.Speed = 20.0 * Dug * FMath::Min(1.0, ParSeconds / Seconds);
	return Out;
}

FDigPlan PlanDig(int32 Number, int32 Level)
{
	struct FRange { double Low, High; };
	struct FLevel { FRange Length, Width, Depth, Slope; double Tolerance; };
	static const FLevel Levels[] =
	{
		// A bucket's width, and just under 4 feet deep at most. From there on a real trench needs a ladder, and at 5 feet its sides need support.
		{ { 260, 300 }, { 150, 150 }, { 90, 120 }, { 0, 0 }, 5.0 },
		{ { 400, 480 }, { 280, 340 }, { 25, 35 }, { 0, 0 }, 4.0 },
		{ { 480, 560 }, { 320, 400 }, { 30, 40 }, { 0, 2 }, 3.0 },
		{ { 520, 600 }, { 340, 400 }, { 40, 50 }, { 2, 4 }, 3.0 },
		{ { 560, 640 }, { 360, 420 }, { 45, 60 }, { 4, 6 }, 2.5 },
	};
	// Where the target may lie. The rest of the pit is room for its sides to slump.
	// Any nearer the truck, and the far end of the first pass runs into the pit's side. Any further along +Y, and reaching it from beside the truck swings the tail into the truck.
	const FBox2D Room(FVector2D(-380, -230), FVector2D(380, 190));
	Level = FMath::Clamp(Level, 1, 5);
	const FLevel& L = Levels[Level - 1];
	FRandomStream Random(int32(HashCombine(GetTypeHash(Number), GetTypeHash(Level * 7919))));
	const auto Pick = [&](const FRange& Range, double Step) { return FMath::Clamp(FMath::GridSnap(FMath::Lerp(Range.Low, Range.High, double(Random.GetFraction())), Step), Range.Low, Range.High); };
	FDigPlan Plan;
	Plan.Size = FVector2D(Pick(L.Length, 20.0), Pick(L.Width, 20.0));
	Plan.Depth = Pick(L.Depth, 5.0);
	const double Rise = Pick(L.Slope, 1.0);
	Plan.Slope = Random.GetFraction() < 0.5f && Rise > 0.0 ? -Rise : Rise;
	Plan.Tolerance = L.Tolerance;
	const FBox2D Middle(Room.Min + Plan.Size / 2, Room.Max - Plan.Size / 2);
	if (Plan.IsTrench())
	{
		// Less ground around it leaves room to go deeper, with fewer than half the particles.
		Plan.Pit = FVector(560, 440, 200);
	}
	else
	{
		Plan.Center = FVector2D(Pick({ Middle.Min.X, Middle.Max.X }, 10.0), Pick({ Middle.Min.Y, Middle.Max.Y }, 10.0));
	}
	// The standard job is 6.72 m3 to within 3 cm in 550 s. More dirt and a closer finish take longer, but even a small job takes a while.
	const double VolumeM3 = Plan.Size.X * Plan.Size.Y * Plan.Depth / 1.0e6;
	Plan.ParTime = FMath::GridSnap((150.0 + 400.0 * VolumeM3 / 6.72) * FMath::Sqrt(3.0 / Plan.Tolerance), 10.0);
	return Plan;
}
