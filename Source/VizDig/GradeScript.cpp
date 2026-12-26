#include "GradeScript.h"

#include "DumpTruck.h"
#include "GradeJob.h"
#include "MachineSpec.h"
#include "Algo/MaxElement.h"
#include "Algo/MinElement.h"
#include "SoilPit.h"

namespace
{
	/** Each pass goes this much deeper, in centimeters. */
	constexpr double LayerCm = 24.0;
	/** What the arm can dig level without moving: from this far in front of the machine, for this length. */
	constexpr double DigFrom = 430.0;
	constexpr double DigLength = 280.0;
	/** Neighboring lanes overlap, and each pass shaves off a little more than it should. The last pass stays this much higher. */
	constexpr double SpareCm = 2.5;
	constexpr int32 MaxFinalPasses = 2;
	constexpr int32 MaxBuckets = 60;
	constexpr int32 BucketsPerTruck = 8;
	/** Half the width a pass can be trusted to clear, in centimeters. The bucket's sides reach a little further. */
	constexpr double LaneHalfWidth = 66.0;
	/** The bucket hangs this far to the right of the machine's swing center. */
	constexpr double BucketRight = 37.0;

	/** Puts the bucket's lowest point at a height. As it curls, that is its back, not its teeth. */
	bool SolveLowest(const FVector& Line, FVector& Out)
	{
		if (!AExcavator::SolveTeeth(Line.X, Line.Y, Line.Z, Out))
		{
			return false;
		}
		return AExcavator::SolveTeeth(Line.X, 2.0 * Line.Y - AExcavator::LowestPoint(Out.X, Out.Y, Out.Z), Line.Z, Out);
	}

	const FVector Carry(347, 385, 326);
	const FVector Emptied(347, 360, 266);
	constexpr double TruckSwing = 60.0;
}

void FGradeScript::PlanStations(const AExcavator& Machine, const AGradeJob& Job)
{
	const FBox2D Area = Job.GetTarget().Area;
	const FTransform ToWorld = Job.GetPit()->Soil->GetComponentTransform();
	const FVector Forward = Machine.GetActorForwardVector();
	const double A = ToWorld.TransformPosition(FVector(Area.Min * 100.0, 0.0)) | Forward, B = ToWorld.TransformPosition(FVector(Area.Max * 100.0, 0.0)) | Forward;
	const double Near = FMath::Min(A, B), Far = FMath::Max(A, B);
	const int32 Count = FMath::Max(1, FMath::CeilToInt32((Far - Near) / DigLength - 0.01));
	for (int32 I = 0; I < Count; ++I)
	{
		const double From = FMath::Lerp(Far, Near, double(I + 1) / Count);
		Stations.Add({ From - DigFrom, From, FMath::Lerp(Far, Near, double(I) / Count) });
		UE_LOG(LogTemp, Display, TEXT("Grade script station %d: stand at %.0f, dig %.0f to %.0f"), I + 1, Stations[I].Stand, Stations[I].From, Stations[I].To);
	}
}

void FGradeScript::PlanLanes(const AExcavator& Machine, const AGradeJob& Job)
{
	const FSoilHeightfield& Ground = Job.GetGround();
	const FGradeTarget Target = Job.GetTarget();
	const FTransform ToMachine = Job.GetPit()->Soil->GetComponentTransform() * Machine.GetActorTransform().Inverse();
	/** Swing angles at which the bucket passes over a cell, in degrees. */
	struct FCell { int32 Index; FVector2D P; double Low, High; };
	TArray<FCell> Open;
	const FStation& Here = Stations[Station];
	const double Stand = Machine.GetActorLocation() | Machine.GetActorForwardVector();
	for (int32 I = 0; I < Ground.HeightsM.Num(); ++I)
	{
		const FVector2D At = Ground.OriginM + FVector2D(I % Ground.Size.X + 0.5, I / Ground.Size.X + 0.5) * Ground.CellSizeM;
		if (Target.Area.IsInside(At))
		{
			const FVector2D P(ToMachine.TransformPosition(FVector(At * 100.0, 0.0)));
			if (P.X + Stand < Here.From || P.X + Stand >= Here.To)
			{
				continue;
			}
			const double R = P.Size(), Angle = FMath::Atan2(P.Y, P.X);
			Open.Add({ I, P, FMath::RadiansToDegrees(Angle - FMath::Asin((BucketRight + LaneHalfWidth) / R)), FMath::RadiansToDegrees(Angle - FMath::Asin((BucketRight - LaneHalfWidth) / R)) });
		}
	}
	// Fewest lanes that cover every cell: each goes as far right as it can and still cover the leftmost open cell.
	while (Open.Num() > 0)
	{
		FLane& Lane = Lanes.AddDefaulted_GetRef();
		// The last lane only goes as far as it needs to, which keeps the bucket off the pit's side.
		Lane.Swing = FMath::Min(Algo::MinElementBy(Open, &FCell::High)->High, Algo::MaxElementBy(Open, &FCell::Low)->Low);
		Lane.Near = UE_BIG_NUMBER;
		const FVector2D Forward(FMath::Cos(FMath::DegreesToRadians(Lane.Swing)), FMath::Sin(FMath::DegreesToRadians(Lane.Swing)));
		for (int32 I = Open.Num() - 1; I >= 0; --I)
		{
			if (Open[I].Low <= Lane.Swing + 1.0e-6)
			{
				const double Out = FVector2D::DotProduct(Open[I].P, Forward);
				Lane.Near = FMath::Min(Lane.Near, Out);
				Lane.Far = FMath::Max(Lane.Far, Out);
				Lane.Cells.Add(Open[I].Index);
				Open.RemoveAtSwap(I);
			}
		}
		UE_LOG(LogTemp, Display, TEXT("Grade script lane %d: swing %.1f, %.0f to %.0f cm out, %d cells"), Lanes.Num(), Lane.Swing, Lane.Near, Lane.Far, Lane.Cells.Num());
	}
}

bool FGradeScript::PlanBucket(const AExcavator& Machine, const AGradeJob& Job, const FVector& Lengths, double Swing)
{
	if (Lanes.Num() == 0)
	{
		PlanLanes(Machine, Job);
	}
	const FSoilHeightfield& Ground = Job.GetGround();
	const FGradeTarget Target = Job.GetTarget();
	FLane* Lane = nullptr;
	double MostCut = 0.0, Height = 0.0;
	for (FLane& Try : Lanes)
	{
		if (Try.bBlocked || Try.FinalPasses >= MaxFinalPasses)
		{
			continue;
		}
		double Cut = 0.0, Sum = 0.0;
		for (const int32 I : Try.Cells)
		{
			const FVector2D At = Ground.OriginM + FVector2D(I % Ground.Size.X + 0.5, I / Ground.Size.X + 0.5) * Ground.CellSizeM;
			const double Above = Ground.HeightsM[I] - Target.HeightAt(At);
			Cut += Above > 0.01 * Job.Tolerance ? Above * FMath::Square(Ground.CellSizeM) : 0.0;
			Sum += 100.0 * Ground.HeightsM[I] / Try.Cells.Num();
		}
		if (Cut > MostCut)
		{
			MostCut = Cut;
			Height = Sum;
			Lane = &Try;
		}
	}
	constexpr double WorthABucketM3 = 0.01;
	if (MostCut < WorthABucketM3)
	{
		return false;
	}
	Current = UE_PTRDIFF_TO_INT32(Lane - Lanes.GetData());
	Keys.Reset();
	Next = 0;
	Time = 0.0;
	LastTarget = Lengths;
	LastSwing = Swing;
	const double Near = Lane->Near, Far = Lane->Far, At = Lane->Swing;
	// Take the last few centimeters in one go rather than leave a sliver for another pass.
	const double Left = Height + Job.Depth;
	const bool bFinal = Left < 1.4 * LayerCm;
	Lane->FinalPasses += bFinal;
	const double Deep = (bFinal ? Job.Depth - SpareCm : -Height + LayerCm) - AExcavator::CutsBelowCm;

	const FCylinderSpeeds Speeds = Machine.GetSpeeds();
	// No faster than the cylinders and pumps can go. Eased moves peak at 1.5 times their average speed.
	const auto Fastest = [&](const FVector& To, double Peak)
	{
		const FVector Travel = To - (Keys.Num() > 0 ? Keys.Last().Lengths : Lengths);
		double Seconds = 0.0, Oil = 0.0;
		for (int32 I = 0; I < 3; ++I)
		{
			Seconds = FMath::Max(Seconds, FMath::Abs(Travel[I]) / Speeds.At(I, Travel[I]));
			Oil += FMath::Abs(Travel[I]) * 1.0e4 * MachineSpec::Cylinders[I].Force(1.0, Travel[I] > 0.0);
		}
		constexpr double Spare = 1.1;
		return Spare * Peak * FMath::Max(Seconds, Oil / MachineSpec::PumpFlow);
	};
	const auto Bucket = [&](double Seconds, double Reach, double Height, double Pitch, bool bStraight = true)
	{
		// The ends of some lanes are just past what the arm can do at this pitch. Go as far as it can.
		bool bSolved = false;
		for (double Short = 0.0; Short <= 60.0 && !bSolved; Short += 2.0)
		{
			for (const double Try : { Reach + Short, Reach - Short })
			{
				FVector Solved;
				if (SolveLowest(FVector(Try, Height, Pitch), Solved))
				{
					Keys.Add({ FMath::Max(Seconds, Fastest(Solved, bStraight ? 1.0 : 1.5)), Solved, At, bStraight, FVector(Try, Height, Pitch) });
					bSolved = true;
					break;
				}
			}
		}
		if (!bSolved)
		{
			UE_LOG(LogTemp, Warning, TEXT("Grade script can't put the bucket %.0f cm out and %.0f cm up at %.0f degrees."), Reach, Height, Pitch);
		}
	};
	const auto Pose = [&](double Seconds, const FVector& To, double ToSwing) { Keys.Add({ FMath::Max(Seconds, Fastest(To, 1.5)), To, ToSwing, false, FVector::ZeroVector }); };

	// Longer swings take longer.
	const auto SwingTime = [](double Degrees)
	{
		// What a full bucket at arm's length allows, in deg/s2, with a little to spare. Eased moves peak at 6 times distance over time squared.
		constexpr double Accel = 15.0;
		return FMath::Max(0.3, FMath::Sqrt(6.0 * FMath::Abs(Degrees) / Accel));
	};
	const double SwingSeconds = SwingTime(TruckSwing - At);
	Bucket(FMath::Max(2.0, SwingTime(Swing - At)), Far + 12, 30, 25, false);
	Bucket(1.2, Far + 12, -Deep, 25);
	Bucket(1.0, Far - 5, -Deep, 14);
	Bucket(0.7, Far - 45, -Deep, 7);
	Bucket(3.3, Near - 46, -Deep, 6);
	Bucket(1.8, Near - 72, -Deep + 2, -30);
	Bucket(1.0, Near - 75, 30, -40);
	Lifted = Keys.Num();
	// Clear the ground, then swing while the boom keeps rising, as operators do.
	Pose(1.0, FVector(338, 384, 323), At);
	Pose(SwingSeconds, Carry, TruckSwing);
	Pose(2.2, Emptied, TruckSwing);
	Pose(0.9, Emptied, TruckSwing);
	Pose(SwingSeconds, FVector(330, 350, 262), At);
	return true;
}

FExcavatorLevers FGradeScript::Update(double Dt, const AExcavator& Machine, AGradeJob& Job, ADumpTruck* Truck, const FVector& Lengths, double Swing)
{
	const bool bTruckAway = Truck && !Truck->IsParked();
	if (Next >= Keys.Num() && !bDone && !bTruckAway && Job.GetStage() != EJobStage::Done)
	{
		if (Job.GetGround().HeightsM.Num() == 0)
		{
			// The first scan hasn't come in yet.
		}
		else if (!bArrived)
		{
			if (Stations.Num() == 0)
			{
				PlanStations(Machine, Job);
			}
			const double Left = Stations[Station].Stand - (Machine.GetActorLocation() | Machine.GetActorForwardVector());
			FExcavatorLevers Drive;
			Drive.Drive = FMath::Clamp(Left / 80.0, -1.0, 1.0);
			DriveTime += Dt;
			constexpr double GiveUpDriving = 20.0;
			if (FMath::Abs(Left) > 2.0 && DriveTime < GiveUpDriving)
			{
				return Drive;
			}
			bArrived = true;
			DriveTime = 0.0;
			Lanes.Reset();
		}
		else if (Buckets < MaxBuckets && PlanBucket(Machine, Job, Lengths, Swing))
		{
			++Buckets;
		}
		else if (Buckets < MaxBuckets && Station + 1 < Stations.Num())
		{
			++Station;
			bArrived = false;
		}
		else
		{
			bDone = true;
			Job.Finish();
		}
	}
	FExcavatorLevers Out;
	if (Next >= Keys.Num())
	{
		return Out;
	}
	const FKey Start = Next > 0 ? Keys[Next - 1] : FKey{ 0.0, LastTarget, LastSwing, false, FVector::ZeroVector };
	const FKey& Key = Keys[Next];
	const auto At = [&](double Alpha, FVector& OutLengths, double& OutSwing)
	{
		// Straight moves run at a steady speed. The others ease in and out.
		const double A = Key.bStraight ? Alpha : FMath::SmoothStep(0.0, 1.0, Alpha);
		OutSwing = FMath::Lerp(Start.Swing, Key.Swing, A);
		OutLengths = FMath::Lerp(Start.Lengths, Key.Lengths, A);
		if (Key.bStraight)
		{
			SolveLowest(FMath::Lerp(Start.Line, Key.Line, A), OutLengths);
		}
	};
	FVector Target, Ahead;
	double TargetSwing = 0.0, AheadSwing = 0.0;
	At(FMath::Min(Time / Key.Seconds, 1.0), Target, TargetSwing);
	At(FMath::Min((Time + Dt) / Key.Seconds, 1.0), Ahead, AheadSwing);
	// Let the plan wait when heavy soil holds the arm back.
	const double Behind = FMath::Max((Target - Lengths).GetAbsMax() / 6.0, FMath::Abs(TargetSwing - Swing) / 14.0);
	const double Rate = FMath::Clamp(1.6 - Behind, 0.0, 1.0);

	const FCylinderSpeeds Speeds = Machine.GetSpeeds();
	const auto Follow = [&](double To, double Soon, double Now, double Up, double Down)
	{
		const double Speed = Rate * (Soon - To) / Dt + 6.0 * (To - Now);
		return FMath::Clamp(Speed / (Speed > 0.0 ? Up : Down), -1.0, 1.0);
	};
	Out.BoomUp = Follow(Target.X, Ahead.X, Lengths.X, Speeds.Longer.X, Speeds.Shorter.X);
	Out.StickOut = -Follow(Target.Y, Ahead.Y, Lengths.Y, Speeds.Longer.Y, Speeds.Shorter.Y);
	Out.BucketCurl = Follow(Target.Z, Ahead.Z, Lengths.Z, Speeds.Longer.Z, Speeds.Shorter.Z);
	Out.SwingRight = Follow(TargetSwing, AheadSwing, Swing, Machine.SwingSpeed, Machine.SwingSpeed);

	Time += Dt * Rate;
	Stalled = Behind >= 1.0 ? Stalled + Dt : 0.0;
	// Something solid is in the way of this move, so leave it and go on to the next.
	constexpr double GiveUpAfter = 4.0;
	if (Stalled > GiveUpAfter && Next < Lifted)
	{
		// Skipping only this move would swing the bucket down through the ground. Lift straight out instead, and don't come back.
		UE_LOG(LogTemp, Warning, TEXT("Grade script got stuck in lane %d at swing %.1f and lifted out."), Current + 1, Swing);
		Lanes[Current].bBlocked = true;
		LastTarget = Lengths;
		LastSwing = Swing;
		Keys.RemoveAt(0, Lifted);
		Keys.Insert({ 2.0, FVector(Carry.X, Lengths.Y, Lengths.Z), Swing, false, FVector::ZeroVector }, 0);
		Next = Lifted = 0;
		Time = Stalled = 0.0;
	}
	else if ((Time >= Key.Seconds && Behind < 1.0) || Stalled > GiveUpAfter)
	{
		Time = Stalled = 0.0;
		// Every few buckets, the truck takes them away.
		if (++Next == Keys.Num() && Buckets % BucketsPerTruck == 0 && Truck)
		{
			Truck->StartTrip();
		}
	}
	return Out;
}
