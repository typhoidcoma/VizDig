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
			if (!Target.Area.IsInside(P))
			{
				continue;
			}
			const int32 Index = X + Ground.Size.X * Y;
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
