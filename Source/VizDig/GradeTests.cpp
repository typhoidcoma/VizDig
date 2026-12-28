#include "CabLidar.h"
#include "CycleTimer.h"
#include "Excavator.h"
#include "Grade.h"
#include "SensorRecorder.h"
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
	// Dirt in the air is not ground. Dirt that stays is.
	Scan(-0.2, 10.0);
	Scan(-0.5, 10.1);
	TestTrue(TEXT("One high look is not believed"), Map.Check(Truth, Target, 3.0, 10.1).RmsCm < 2.0);
	Scan(-0.2, 11.0);
	Scan(-0.2, 11.3);
	TestTrue(TEXT("Nor two in a row"), Map.Check(Truth, Target, 3.0, 11.3).RmsCm < 2.0);
	Scan(-0.2, 11.6);
	// It starts from the lowest of those looks, so a little low, and the next ones average that out.
	TestNearlyEqual(TEXT("It is after half a second"), Map.Check(Truth, Target, 3.0, 11.6).BiasCm, 30.0, 2.0);
	for (int32 I = 1; I <= 10; ++I) { Scan(-0.2, 11.6 + 0.02 * I); }
	TestNearlyEqual(TEXT("And then it settles"), Map.Check(Truth, Target, 3.0, 11.8).BiasCm, 30.0, 1.0);
	for (double Now = 12.0; Now < 14.0; Now += 0.1) { Scan(3.0, Now); }
	TestNearlyEqual(TEXT("Something 3 m up never is"), Map.Check(Truth, Target, 3.0, 14.0).BiasCm, 30.0, 1.0);

	// On a steep wall each look lands higher or lower in the square. The map settles in the middle, not on the lowest look.
	for (int32 I = 0; I < 50; ++I)
	{
		TArray<FLidarPoint> Points;
		for (int32 Cell = 0; Cell < 200; ++Cell)
		{
			Points.Add({ FVector3f(-0.95f + 0.1f * (Cell % 10), -0.95f + 0.1f * (Cell / 10), -0.5f + Random.FRandRange(-0.2f, 0.2f)), ELidarHit::Ground });
		}
		Map.Add(Points, 20.0 + 0.1 * I);
	}
	Truth.HeightsM.Init(-0.5f, 400);
	Check = Map.Check(Truth, Target, 3.0, 25.0);
	TestTrue(FString::Printf(TEXT("A wall doesn't read low: %.2f cm"), Check.BiasCm), FMath::Abs(Check.BiasCm) < 3.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBucketMapTest, "VizDig.Lidar.BucketLowersTheMap", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FBucketMapTest::RunTest(const FString&)
{
	FLidarMap Map;
	Map.Reset(FIntPoint(20, 20), 0.1, FVector2D(-1, -1));
	// A floor from X = 0 to 0.5 that drops from 20 to 40 cm down, 1 m wide, and an upright back.
	const FVector Left[] = { FVector(0, -0.5, -0.2), FVector(0.5, -0.5, -0.4), FVector(0.5, -0.5, 0.3) }, Right[] = { FVector(0, 0.5, -0.2), FVector(0.5, 0.5, -0.4), FVector(0.5, 0.5, 0.3) };
	const auto At = [&](double X, double Y) { return Map.Ground.HeightsM[FMath::FloorToInt32((X + 1.0) / 0.1) + 20 * FMath::FloorToInt32((Y + 1.0) / 0.1)]; };
	Map.AddBucket(Left, Right, 0.5);
	TestFalse(TEXT("It doesn't guess before the first scan"), FMath::IsFinite(At(0.25, 0.05)));
	TArray<FLidarPoint> Flat;
	for (int32 I = 0; I < 400; ++I) { Flat.Add({ FVector3f(-0.95f + 0.1f * (I % 20), -0.95f + 0.1f * (I / 20), 0.f) }); }
	Map.Add(Flat, 1.0);
	Map.AddBucket(Left, Right, 2.0);
	int32 Lowered = 0;
	for (int32 I = 0; I < 400; ++I)
	{
		Lowered += Map.Ground.HeightsM[I] < -0.01f;
		TestEqual(TEXT("Lowered squares are the bucket's"), Map.Source[I] == EGroundSource::Bucket, Map.Ground.HeightsM[I] < -0.01f);
	}
	TestEqual(TEXT("Only what it passed over"), Lowered, 50);
	TestNearlyEqual(TEXT("At the floor's height"), At(0.25, 0.05), -0.3f, 1.0e-4f);
	// A higher pass changes nothing, and what the lidar sees later replaces it.
	const FVector HighLeft[] = { FVector(0, -0.5, 0.2), FVector(0.5, -0.5, 0.2) }, HighRight[] = { FVector(0, 0.5, 0.2), FVector(0.5, 0.5, 0.2) };
	Map.AddBucket(HighLeft, HighRight, 3.0);
	TestNearlyEqual(TEXT("A bucket in the air says nothing"), At(0.25, 0.05), -0.3f, 1.0e-4f);
	for (FLidarPoint& Point : Flat) { Point.At.Z = -0.1f; }
	Map.Add(Flat, 4.0);
	Map.Add(Flat, 4.6);
	TestNearlyEqual(TEXT("Spilled dirt shows up again"), At(0.25, 0.05), -0.1f, 1.0e-4f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRecordingFileTest, "VizDig.Lidar.RecordingReadsBack", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FRecordingFileTest::RunTest(const FString&)
{
	// NumPy's own rules: a magic word, a header that ends at a multiple of 64 bytes, then the numbers as they are in memory.
	TArray<float> Data;
	for (int32 I = 0; I < 12; ++I) { Data.Add(0.25f * I - 1.f); }
	for (const TArray<int32>& Shape : { TArray<int32>{ 12 }, TArray<int32>{ 3, 4 }, TArray<int32>{ 2, 3, 2 } })
	{
		const TArray64<uint8> Bytes = FSensorRecorder::MakeNpy("<f4", Shape, Data.GetData(), Data.Num() * sizeof(float));
		const int32 Head = 10 + Bytes[8] + 256 * Bytes[9];
		TestTrue(TEXT("Magic word and version"), FMemory::Memcmp(Bytes.GetData(), "\x93NUMPY\x01\x00", 8) == 0);
		TestEqual(TEXT("The header is padded"), Head % 64, 0);
		TestEqual(TEXT("And ends its line"), int32(Bytes[Head - 1]), int32('\n'));
		TestEqual(TEXT("Size"), Bytes.Num(), int64(Head + 48));
		TestTrue(TEXT("The numbers are unchanged"), FMemory::Memcmp(Bytes.GetData() + Head, Data.GetData(), 48) == 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMachineSenseTest, "VizDig.Machine.SensorsErrAsStated", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMachineSenseTest::RunTest(const FString&)
{
	const FMachinePose True = { FTransform(FRotator(2, 30, -3), FVector(1000, -500, 40)), FVector(290, 330, 280), 25.0 };
	const auto Same = [](const FMachinePose& A, const FMachinePose& B, double Room) { return A.Machine.Equals(B.Machine, Room) && A.Lengths.Equals(B.Lengths, Room) && FMath::Abs(A.Swing - B.Swing) <= Room; };
	FMachineSense Sense, Again;
	Sense.Reset(3, FSenseErrors::None());
	Sense.Update(0.1, 1.0);
	TestTrue(TEXT("Perfect sensors give the true pose"), Same(Sense.Measure(True), True, 1.0e-6));
	Sense.Reset(3);
	Again.Reset(3);
	for (int32 I = 0; I < 50; ++I) { Sense.Update(0.02, 0.5); Again.Update(0.02, 0.5); }
	TestTrue(TEXT("The same seed errs the same"), Same(Sense.Measure(True), Again.Measure(True), 0.0));
	TestFalse(TEXT("And it does err"), Same(Sense.Measure(True), True, 0.01));

	// Over many machines each error comes out the size it should. Two tilt sensors make a joint, so it is off by more than either.
	const FSenseErrors Stated;
	constexpr int32 Num = 4000;
	double Level = 0.0, Up = 0.0, Turned = 0.0, Joint = 0.0, Moving = 0.0;
	for (int32 Seed = 0; Seed < Num; ++Seed)
	{
		Sense.Reset(Seed);
		const FMachinePose Still = Sense.Measure(True);
		const FVector Off = Still.Machine.GetLocation() - True.Machine.GetLocation();
		Level += Off.X * Off.X / Num;
		Up += Off.Z * Off.Z / Num;
		Turned += FMath::Square(Still.Swing - True.Swing) / Num;
		const auto Stick = [&](const FMachinePose& P) { return FMath::Square(FMath::RadiansToDegrees(AExcavator::StickLinkage.AngleAt(P.Lengths.Y) - AExcavator::StickLinkage.AngleAt(True.Lengths.Y))); };
		Joint += Stick(Still) / Num;
		for (int32 I = 0; I < 20; ++I) { Sense.Update(0.1, 1.0); }
		Moving += Stick(Sense.Measure(True)) / Num;
	}
	const auto Check = [&](const TCHAR* What, double Squares, double Size) { TestTrue(FString::Printf(TEXT("%s: %.3f, should be %.3f"), What, FMath::Sqrt(Squares), Size), FMath::Abs(FMath::Sqrt(Squares) / Size - 1.0) < 0.05); };
	// What that comes to at the teeth, 7 m out on a trench floor, and for the ground the cab's lidar sees there.
	double Teeth[2] = {}, Seen = 0.0;
	const FVector Reach(700, 37, 0);
	FMachinePose Digging = { FTransform::Identity, FVector::ZeroVector, 0.0 };
	AExcavator::SolveTeeth(700, -115, 10, Digging.Lengths);
	const double Lowest = AExcavator::LowestPoint(Digging.Lengths.X, Digging.Lengths.Y, Digging.Lengths.Z);
	for (int32 Seed = 0; Seed < Num; ++Seed)
	{
		Sense.Reset(Seed);
		for (int32 Part = 0; Part < 2; ++Part)
		{
			const FMachinePose P = Sense.Measure(Digging);
			const double High = P.Machine.TransformPosition(FVector(Reach.X, Reach.Y, AExcavator::LowestPoint(P.Lengths.X, P.Lengths.Y, P.Lengths.Z))).Z - Lowest;
			const double Ground = P.Machine.TransformPosition(Reach).Z;
			Teeth[Part] += High * High / Num;
			Seen += Part == 0 ? Ground * Ground / Num : 0.0;
			if (Seed >= 1 && Seed <= 9)
			{
				AddInfo(FString::Printf(TEXT("MACHINE stop sense seed=%d %s teeth_cm=%.1f ground_cm=%.1f"), Seed, Part ? TEXT("moving") : TEXT("still"), High, Ground));
			}
			for (int32 I = 0; I < 20; ++I) { Sense.Update(0.1, 1.0); }
		}
	}
	AddInfo(FString::Printf(TEXT("MACHINE stop sense all teeth_still_cm=%.2f teeth_moving_cm=%.2f ground_cm=%.2f"), FMath::Sqrt(Teeth[0]), FMath::Sqrt(Teeth[1]), FMath::Sqrt(Seen)));
	TestTrue(TEXT("A guided bucket is good to a few centimeters"), FMath::Sqrt(Teeth[0]) > 1.0 && FMath::Sqrt(Teeth[0]) < 3.0);
	Check(TEXT("Level position in cm"), Level, Stated.LevelCm);
	Check(TEXT("Height in cm"), Up, Stated.UpCm);
	Check(TEXT("Swing in degrees"), Turned, Stated.Swing);
	Check(TEXT("A joint at rest, in degrees"), Joint, UE_DOUBLE_SQRT_2 * Stated.TiltFixed);
	Check(TEXT("A joint in motion, in degrees"), Moving, UE_DOUBLE_SQRT_2 * FMath::Sqrt(FMath::Square(Stated.TiltFixed) + FMath::Square(Stated.TiltMoving)));
	return true;
}

#endif
