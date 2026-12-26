#include "CycleTimer.h"
#include "Grade.h"
#include "SoilSimulation.h"

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGradeKnownDigTest, "VizDig.Grade.KnownDigScoresRight", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FGradeKnownDigTest::RunTest(const FString&)
{
	FSoilHeightfield Ground;
	Ground.Size = FIntPoint(50, 36);
	Ground.CellSizeM = 0.1;
	Ground.OriginM = FVector2D(-2.5, -1.8);
	Ground.HeightsM.Init(0.f, 50 * 36);
	// 3 x 2 m, 40 cm deep: 2.4 m3 to cut.
	FGradeTarget Target;
	Target.Area = FBox2D(FVector2D(-1.5, -1.0), FVector2D(1.5, 1.0));
	Target.Depth = 0.4;
	const auto Dig = [&](double MinX, double MaxX, double Height)
	{
		for (int32 I = 0; I < Ground.HeightsM.Num(); ++I)
		{
			const double X = Ground.OriginM.X + (I % 50 + 0.5) * 0.1;
			if (X > MinX && X < MaxX)
			{
				Ground.HeightsM[I] = float(Height);
			}
		}
	};
	FGradeResult R = EvaluateGrade(Ground, Target, 3.0);
	TestEqual(TEXT("Cells in the area"), R.NumCells, 600);
	TestNearlyEqual(TEXT("Untouched: cut"), R.CutM3, 2.4, 1e-4);
	TestNearlyEqual(TEXT("Untouched: fill"), R.FillM3, 0.0, 1e-6);
	TestNearlyEqual(TEXT("Untouched: error"), R.RmsCm, 40.0, 1e-3);
	TestEqual(TEXT("Untouched: in tolerance"), R.InTolerance, 0.0);

	// Half the area dug to 2 cm above the target.
	Dig(-1.5, 0.0, -0.38);
	R = EvaluateGrade(Ground, Target, 3.0);
	TestNearlyEqual(TEXT("Half dug: cut"), R.CutM3, 1.2 + 0.06, 1e-4);
	TestNearlyEqual(TEXT("Half dug: in tolerance"), R.InTolerance, 0.5, 1e-6);
	TestNearlyEqual(TEXT("Half dug: error"), R.RmsCm, FMath::Sqrt((1600.0 + 4.0) / 2.0), 1e-3);

	// The other half dug 10 cm too deep. That is fill, and it must not hide the cut that is left.
	Dig(0.0, 1.5, -0.5);
	R = EvaluateGrade(Ground, Target, 3.0);
	TestNearlyEqual(TEXT("Over-dug: fill"), R.FillM3, 0.3, 1e-4);
	TestNearlyEqual(TEXT("Over-dug: cut"), R.CutM3, 0.06, 1e-4);

	// Digging outside the area changes nothing.
	Dig(1.6, 2.5, -1.0);
	TestNearlyEqual(TEXT("Outside: fill"), EvaluateGrade(Ground, Target, 3.0).FillM3, 0.3, 1e-4);

	// A 5% slope is 15 cm over 3 m.
	Target.Slope = 0.05;
	TestNearlyEqual(TEXT("Slope: rise across the area"), Target.HeightAt(FVector2D(1.5, 0)) - Target.HeightAt(FVector2D(-1.5, 0)), 0.15, 1e-9);
	TestNearlyEqual(TEXT("Slope: depth in the middle"), Target.HeightAt(FVector2D(0, 0)), -0.4, 1e-9);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJobScoreTest, "VizDig.Grade.ScoreIsFair", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FJobScoreTest::RunTest(const FString&)
{
	const auto Make = [](double Rms, double InTolerance, double Cut, double Fill)
	{
		FGradeResult R;
		R.RmsCm = Rms;
		R.InTolerance = InTolerance;
		R.CutM3 = Cut;
		R.FillM3 = Fill;
		return R;
	};
	const FGradeResult Start = Make(30, 0, 1, 0);
	TestNearlyEqual(TEXT("Perfect"), ScoreJob(Start, Make(0, 1, 0, 0), 100, 120).Total(), 100.0, 1e-6);
	TestNearlyEqual(TEXT("Nothing done, instantly"), ScoreJob(Start, Start, 1, 120).Total(), 0.0, 1e-6);
	TestNearlyEqual(TEXT("Twice par time costs 10"), ScoreJob(Start, Make(0, 1, 0, 0), 240, 120).Total(), 90.0, 1e-6);
	const FJobScore Hole = ScoreJob(Start, Make(60, 0, 0, 2), 60, 120);
	TestNearlyEqual(TEXT("A deep hole earns speed only"), Hole.Total(), 20.0, 1e-6);
	TestTrue(TEXT("Over-digging costs points"), ScoreJob(Start, Make(5, 0.5, 0, 0.1), 60, 120).Total() < ScoreJob(Start, Make(5, 0.5, 0, 0), 60, 120).Total());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCycleTimerTest, "VizDig.Grade.CyclesTimedByPhase", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCycleTimerTest::RunTest(const FString&)
{
	FCycleTimer Timer;
	constexpr double Dt = 0.01;
	const auto Run = [&](double Seconds, double Kg, bool bLow, bool bDumping, bool bAway)
	{
		for (int32 I = 0; I < FMath::RoundToInt(Seconds / Dt); ++I)
		{
			Timer.Update(Dt, { Kg, bLow, bDumping, bAway });
		}
	};
	Run(5.0, 0, false, false, false);
	TestFalse(TEXT("Moving about above ground is not work yet"), Timer.HasStarted());
	for (int32 I = 0; I < 2; ++I)
	{
		Run(4.0, 800, true, false, false);
		Run(3.0, 1600, false, false, false);
		Run(1.0, 1500, false, true, false);
		Run(2.0, 20, false, false, false);
		Run(I == 1 ? 6.0 : 0.0, 20, false, false, true);
	}
	TestEqual(TEXT("Finished before the last cycle closes"), Timer.GetFinished().Num(), 1);
	// A third cycle whose return is cut off by the end of the job.
	Run(4.0, 800, true, false, false);
	Run(3.0, 1600, false, false, false);
	Run(1.0, 1500, false, true, false);
	Run(0.5, 20, false, false, false);
	Timer.Finish();
	TestEqual(TEXT("Finished"), Timer.GetFinished().Num(), 3);
	TestFalse(TEXT("The cut-off cycle is marked"), Timer.GetFinished().Last().bComplete);
	const double Expected[] = { 4.0, 3.0, 1.0, 2.0, 3.0 };
	const FCycleRecord Average = Timer.Average();
	for (int32 I = 0; I < int32(ECyclePhase::Count); ++I)
	{
		TestNearlyEqual(FString::Printf(TEXT("Average seconds in phase %d"), I), Average.Seconds[I], Expected[I], 0.03);
	}
	TestNearlyEqual(TEXT("Working time leaves out the wait"), Average.Working(), 10.0, 0.05);
	TestNearlyEqual(TEXT("Elapsed"), Timer.GetElapsed(), 34.5, 0.05);
	TestNearlyEqual(TEXT("Load"), Average.LoadKg, 1500.0, 0.1);

	// Dug, came up empty, dug again: one cycle, not two. Stopping before the dump doesn't count.
	Timer.Reset();
	Run(2.0, 60, true, false, false);
	Run(1.0, 60, false, false, false);
	Run(2.0, 900, true, false, false);
	Run(1.0, 900, false, false, false);
	Timer.Finish();
	TestEqual(TEXT("Load never dumped"), Timer.GetFinished().Num(), 0);

	// Came up too light to count, then the truck was away.
	Timer.Reset();
	Run(2.0, 100, true, false, false);
	Run(5.0, 100, false, false, true);
	TestNearlyEqual(TEXT("Waiting with a light bucket is not digging"), Timer.GetCurrent().Seconds[int32(ECyclePhase::Dig)], 2.0, 0.03);
	TestNearlyEqual(TEXT("It is waiting"), Timer.GetCurrent().Seconds[int32(ECyclePhase::Wait)], 5.0, 0.03);
	return true;
}

#endif
