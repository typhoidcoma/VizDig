#include "CabLidar.h"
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
			const double Y = Ground.OriginM.Y + (I / 50 + 0.5) * 0.1;
			if (X > MinX && X < MaxX && FMath::Abs(Y) < 1.0)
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

	// Up to 15 cm past the lines is allowed, and that includes a cell right on the limit. So are track ruts.
	Dig(1.5, 1.7, -0.4);
	Dig(1.7, 2.5, -0.04);
	TestNearlyEqual(TEXT("On the lines: outside"), EvaluateGrade(Ground, Target, 3.0).OutsideM3, 0.0, 1e-6);
	// Further out counts, and doesn't touch the grade inside. 0.8 x 2 m, 50 cm deep.
	Dig(1.7, 2.5, -0.5);
	R = EvaluateGrade(Ground, Target, 3.0);
	TestNearlyEqual(TEXT("Past the lines: outside"), R.OutsideM3, 0.8 * 2.0 * 0.5, 1e-4);
	TestNearlyEqual(TEXT("Past the lines: fill"), R.FillM3, 0.3, 1e-4);
	TestEqual(TEXT("Past the lines: cells in the area"), R.NumCells, 600);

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
	FGradeResult Wide = Make(5, 0.5, 0, 0);
	Wide.OutsideM3 = 0.1;
	TestNearlyEqual(TEXT("Past the lines costs as much as too deep"), ScoreJob(Start, Wide, 60, 120).Total(), ScoreJob(Start, Make(5, 0.5, 0, 0.1), 60, 120).Total(), 1e-9);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPassTest, "VizDig.Grade.PassingIsClear", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FPassTest::RunTest(const FString&)
{
	FGradeResult Start, End;
	Start.CutM3 = 2.0;
	const FPassRule Rule;
	const auto Passes = [&](double Green, double OutsideM3)
	{
		End.InTolerance = Green;
		End.OutsideM3 = OutsideM3;
		return Rule.Passes(Start, End);
	};
	TestTrue(TEXT("60% green passes"), Passes(0.6, 0.0));
	TestFalse(TEXT("59% green doesn't"), Passes(0.59, 0.0));
	TestTrue(TEXT("A quarter of the box dug outside it still passes"), Passes(0.7, 0.5));
	TestFalse(TEXT("More than that doesn't, however green the box is"), Passes(1.0, 0.51));
	TestFalse(TEXT("Nothing scanned yet is no pass"), Rule.Passes(FGradeResult(), FGradeResult()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDigPlanTest, "VizDig.Grade.PitsGetHarderAndFit", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FDigPlanTest::RunTest(const FString&)
{
	double LastVolume = 0.0;
	double LastTolerance = 100.0;
	for (int32 Level = 1; Level <= 5; ++Level)
	{
		double Volume = 0.0;
		TSet<FString> Looks;
		constexpr int32 Count = 500;
		for (int32 Number = 1; Number <= Count; ++Number)
		{
			const FDigPlan Plan = PlanDig(Number, Level), Again = PlanDig(Number, Level);
			const FBox2D Area(Plan.Center - Plan.Size / 2, Plan.Center + Plan.Size / 2);
			const FBox2D Pit(-FVector2D(Plan.Pit) / 2, FVector2D(Plan.Pit) / 2);
			const double Deepest = Plan.Depth + 0.01 * FMath::Abs(Plan.Slope) * Plan.Size.X / 2, Shallowest = 2.0 * Plan.Depth - Deepest;
			const FString Name = FString::Printf(TEXT("level %d pit %d"), Level, Number);
			// Its sides may slump to about 45 degrees.
			TestTrue(Name + TEXT(" has room for its sides"), Pit.IsInsideOrOn(Area.Min - FVector2D(70, 70)) && Pit.IsInsideOrOn(Area.Max + FVector2D(70, 70)));
			TestTrue(Name + TEXT(" is in reach without swinging the tail into the truck"), Area.Max.Y <= 190.0);
			TestTrue(Name + TEXT(" stays well above the pit's floor"), Deepest <= Plan.Pit.Z / 2 + 20.0);
			TestTrue(Name + TEXT(" is no more dirt to simulate than the standard pit"), Plan.Pit.X * Plan.Pit.Y * Plan.Pit.Z <= 900.0 * 720.0 * 180.0);
			TestEqual(Name + TEXT(" is a trench only on level 1"), Plan.IsTrench(), Level == 1);
			TestTrue(Name + TEXT(" is all digging"), Shallowest >= 15.0);
			TestTrue(Name + TEXT(" has a sane par time"), Plan.ParTime >= 80.0 && Plan.ParTime <= 1600.0);
			TestTrue(Name + TEXT(" is the same every time"), Plan.Center == Again.Center && Plan.Size == Again.Size && Plan.Depth == Again.Depth && Plan.Slope == Again.Slope);
			Volume += Plan.Size.X * Plan.Size.Y * Plan.Depth / 1.0e6 / Count;
			Looks.Add(FString::Printf(TEXT("%.0f %.0f %.0f %.0f %.0f %.0f"), Plan.Center.X, Plan.Center.Y, Plan.Size.X, Plan.Size.Y, Plan.Depth, Plan.Slope));
			LastTolerance = Number == Count ? Plan.Tolerance : LastTolerance;
		}
		AddInfo(FString::Printf(TEXT("Level %d: %.1f m3 on average, %d different pits"), Level, Volume, Looks.Num()));
		// The trench has more dirt than level 2, but it takes no driving and allows more error.
		TestTrue(TEXT("Each wide level is more dirt than the last"), Level <= 2 || Volume > 1.2 * LastVolume);
		TestTrue(TEXT("Pits differ"), Looks.Num() > (Level == 1 ? 15 : Count / 2));
		LastVolume = Volume;
	}
	TestTrue(TEXT("The top level is the most exact"), LastTolerance < 3.0);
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLidarMapTest, "VizDig.Lidar.MapFindsTheGround", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FLidarMapTest::RunTest(const FString&)
{
	FSoilHeightfield Truth;
	Truth.Size = FIntPoint(20, 20);
	Truth.CellSizeM = 0.1;
	Truth.OriginM = FVector2D(-1, -1);
	Truth.HeightsM.Init(-0.3f, 400);
	FGradeTarget Target;
	Target.Area = FBox2D(FVector2D(-1, -1), FVector2D(1, 1));
	Target.Depth = 0.3;
	FLidarMap Map;
	Map.Reset(Truth.Size, Truth.CellSizeM, Truth.OriginM);
	FRandomStream Random(7);
	// Three points a cell with 2 cm of error each, over the half with X below zero. The machine's own arm is above it.
	const auto Scan = [&](double Height, double Now)
	{
		TArray<FLidarPoint> Points;
		for (int32 I = 0; I < 600; ++I)
		{
			const double Off = 0.02 * FMath::Sqrt(-2.0 * FMath::Loge(1.0 - 0.999 * Random.GetFraction())) * FMath::Cos(UE_DOUBLE_TWO_PI * Random.GetFraction());
			const FVector3f At(-0.95f + 0.1f * (I % 10), -0.95f + 0.1f * (I / 10 % 20), float(Height + Off));
			Points.Add({ At, ELidarHit::Ground });
			Points.Add({ At + FVector3f(0, 0, 1), ELidarHit::Machine });
		}
		Map.Add(Points, Now);
	};
	TestEqual(TEXT("Nothing seen yet"), Map.Check(Truth, Target, 3.0, 0.0).Seen, 0.0);
	for (int32 I = 0; I < 20; ++I)
	{
		Scan(-0.3, 0.1 * I);
	}
	FLidarCheck Check = Map.Check(Truth, Target, 3.0, 2.0);
	TestNearlyEqual(TEXT("Half the area is seen"), Check.Seen, 0.5, 1e-6);
	TestNearlyEqual(TEXT("All of that just now"), Check.Fresh, 0.5, 1e-6);
	TestTrue(FString::Printf(TEXT("Averaging beats the noise of one range: %.2f cm"), Check.RmsCm), Check.RmsCm > 0.1 && Check.RmsCm < 1.0);
	TestTrue(TEXT("No lean either way"), FMath::Abs(Check.BiasCm) < 0.2);
	TestTrue(TEXT("What it hasn't seen doesn't count against it"), Check.InTolerance > 0.99);

	// 20 cm is dug away. One scan is enough to notice.
	Truth.HeightsM.Init(-0.5f, 400);
	TestNearlyEqual(TEXT("Out of date"), Map.Check(Truth, Target, 3.0, 9.0).BiasCm, 20.0, 0.5);
	TestEqual(TEXT("And it knows that"), Map.Check(Truth, Target, 3.0, 9.0).Fresh, 0.0);
	Scan(-0.5, 9.0);
	Check = Map.Check(Truth, Target, 3.0, 9.0);
	TestTrue(FString::Printf(TEXT("Up to date again: %.2f cm"), Check.RmsCm), Check.RmsCm < 2.0);
	return true;
}

#endif
