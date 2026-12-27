#include "GradeScript.h"

#include "DumpTruck.h"
#include "GradeJob.h"
#include "MachineSpec.h"
#include "Algo/MaxElement.h"
#include "Algo/MinElement.h"
#include "SoilPit.h"

namespace
{
	/** Each rough pass goes this much deeper, in centimeters. Enough to fill most of the bucket in one pull. */
	constexpr double LayerCm = 36.0;
	/** Up to this much is taken in one go, rather than leave a sliver for another pass. */
	constexpr double LastLayerCm = 34.0;
	/** What the arm can dig level without moving: from this far in front of the machine, for this length. */
	constexpr double DigFrom = 430.0;
	constexpr double DigLength = 280.0;
	/** Neighboring lanes overlap, and each pass shaves off a little more than it should. The last passes stay this much higher. */
	constexpr double SpareCm = 2.5;
	/** The first pass with the teeth down rakes below the bucket's floor, so it leaves this much to shave off. */
	constexpr double LeaveCm = 4.5;
	constexpr int32 MaxFinalPasses = 3;
	constexpr int32 MoreForTallBanks = 2;
	constexpr int32 MaxBuckets = 60;
	/** A bucket at least this full goes to the truck, because a fuller one pours out when it is set down for another pass.
	 * A pass is only added if the total should stay under the second figure. */
	constexpr double FullEnough = 0.7;
	constexpr double MostFull = 1.0;
	constexpr int32 MaxPasses = 4;
	/** Length of the bucket's flat floor behind its teeth, in centimeters. */
	constexpr double FloorLength = 133.0;
	/** Banks taller than this hold the machine up on the bucket's heel, and keep crumbling onto the finished floor. Centimeters. */
	constexpr double TallBank = 35.0;
	/** Less than this isn't worth a trip to the truck. */
	constexpr double LeastLoadKg = 150.0;
	/** Half the width a pass can be trusted to clear, in centimeters. The bucket's sides reach a little further. */
	constexpr double LaneHalfWidth = 60.0;
	/** The bucket hangs this far to the right of the machine's swing center. */
	constexpr double BucketRight = 37.0;

	/** Puts the bucket's lowest point at a height. As it curls, that is its back, not its teeth. */
	bool SolveLowest(const FVector& Line, FVector& Out)
	{
		double Teeth = Line.Y;
		for (int32 Try = 0; Try < 6; ++Try)
		{
			if (!AExcavator::SolveTeeth(Line.X, Teeth, Line.Z, Out))
			{
				return false;
			}
			const double Miss = Line.Y - AExcavator::LowestPoint(Out.X, Out.Y, Out.Z);
			if (FMath::Abs(Miss) < 0.05)
			{
				break;
			}
			Teeth += Miss;
		}
		return true;
	}

	// Longer swings take longer.
	double SwingTime(double Degrees, double Accel = 15.0)
	{
		// The default is what a full bucket at arm's length allows, in deg/s2, with a little to spare. Eased moves peak at 6 times distance
		// over time squared, and at 1.5 times their average speed.
		constexpr double TopSpeed = 48.0;
		return FMath::Max3(0.3, FMath::Sqrt(6.0 * FMath::Abs(Degrees) / Accel), 1.5 * FMath::Abs(Degrees) / TopSpeed);
	}
	/** How high the bucket's lowest point is when it is out of the cut and free to swing. Centimeters. */
	constexpr double OutOfCut = 25.0;
	/** The swing back starts once this little is left in the bucket, or after this long. */
	constexpr double EmptyKg = 250.0;
	constexpr double EmptySeconds = 1.2;

	/** Where a load goes, and the arm's poses on the way there. */
	struct FDumpSpot
	{
		FVector Carry;
		FVector Emptied;
		/** The bucket has to be up before it swings past ClearSwing, with its lowest point at ClearHeight, so it doesn't hit what stands there. */
		double ClearSwing;
		double ClearHeight;
		/** It starts to open this many degrees before the swing stops. The dirt takes a moment to let go. */
		double OpenEarly;
	};
	const FDumpSpot IntoTruck = { FVector(347, 385, 326), FVector(347, 360, 266), -18.5, 288.0, 35.0 };
	/** Lower, because a pile is lower than a truck. */
	const FDumpSpot OntoPile = { FVector(325, 384, 311), FVector(325, 360, 250), -28.0, 150.0, 25.0 };
	constexpr double TruckSwing = -66.5;
	/** Loads go to each of these in turn, for a row along the cut instead of one tall heap. The dirt stays about 60 cm back from the edge, the usual rule for trenches. */
	constexpr double PileSwings[] = { -50.0, -60.0, -70.0 };
	const FVector Rest(344, 350, 262);

	const FDumpSpot& SpotFor(const ADumpTruck* Truck) { return Truck ? IntoTruck : OntoPile; }
}

void FGradeScript::PlanStations(const AExcavator& Machine, const AGradeJob& Job)
{
	const FBox2D Area = Job.GetTarget().Area;
	const FTransform ToWorld = Job.GetPit()->Soil->GetComponentTransform();
	const FVector Forward = Machine.GetActorForwardVector();
	const double A = ToWorld.TransformPosition(FVector(Area.Min * 100.0, 0.0)) | Forward, B = ToWorld.TransformPosition(FVector(Area.Max * 100.0, 0.0)) | Forward;
	const double Near = FMath::Min(A, B), Far = FMath::Max(A, B);
	// Reaching a little further is quicker than moving once more.
	const int32 Count = FMath::Max(1, FMath::CeilToInt32((Far - Near) / DigLength - 0.1));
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
		// The last lane goes a little past the edge, because loose dirt slumps back in, but no further. That keeps the bucket off the pit's side.
		constexpr double PastEdge = 0.8;
		Lane.Swing = FMath::Min(Algo::MinElementBy(Open, &FCell::High)->High, Algo::MaxElementBy(Open, &FCell::Low)->Low + PastEdge);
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

double FGradeScript::Fastest(const AExcavator& Machine, const FVector& To, double Peak) const
{
	// No faster than the cylinders and pumps can go.
	const FCylinderSpeeds Speeds = Machine.GetSpeeds();
	const FVector Travel = To - (Keys.Num() > 0 ? Keys.Last().Lengths : LastTarget);
	double Seconds = 0.0, Oil = 0.0;
	for (int32 I = 0; I < 3; ++I)
	{
		Seconds = FMath::Max(Seconds, FMath::Abs(Travel[I]) / Speeds.At(I, Travel[I]));
		Oil += FMath::Abs(Travel[I]) * 1.0e4 * MachineSpec::Cylinders[I].Force(1.0, Travel[I] > 0.0);
	}
	constexpr double Spare = 1.1;
	return Spare * Peak * FMath::Max(Seconds, Oil / MachineSpec::PumpFlow);
}

FExcavatorLevers FGradeScript::FullSpeed(const AExcavator& Machine, const FVector& Lengths, const FVector& To, double& OutSeconds) const
{
	// All three cylinders get there together, so the bucket takes the path it was planned to.
	const FCylinderSpeeds Speeds = Machine.GetSpeeds();
	const FVector Travel = To - Lengths;
	double Oil = 0.0;
	OutSeconds = 0.0;
	for (int32 I = 0; I < 3; ++I)
	{
		OutSeconds = FMath::Max(OutSeconds, FMath::Abs(Travel[I]) / Speeds.At(I, Travel[I]));
		Oil += FMath::Abs(Travel[I]) * 1.0e4 * MachineSpec::Cylinders[I].Force(1.0, Travel[I] > 0.0);
	}
	OutSeconds = FMath::Max(OutSeconds, Oil / MachineSpec::PumpFlow);
	// Eases off over the last bit.
	constexpr double Ease = 0.15;
	const auto Lever = [&](int32 I) { return Travel[I] / (OutSeconds + Ease) / Speeds.At(I, Travel[I]); };
	FExcavatorLevers Out;
	Out.BoomUp = Lever(0);
	Out.StickOut = -Lever(1);
	Out.BucketCurl = Lever(2);
	return Out;
}

void FGradeScript::StartLoading(const AExcavator& Machine, const ADumpTruck* Truck)
{
	++Buckets;
	BucketKg = Machine.GetPayloadKg();
	TruckKg = Truck ? Truck->GetLoadKg() : 0.0;
	Keys.Reset();
	Next = Lifted = Passes = 0;
	Time = Stalled = 0.0;
	Loading = ELoading::Swing;
	LoadingTime = 0.0;
	DumpSwing = Truck ? TruckSwing : PileSwings[Buckets % UE_ARRAY_COUNT(PileSwings)];
}

FExcavatorLevers FGradeScript::Load(double Dt, const AExcavator& Machine, AGradeJob& Job, ADumpTruck* Truck, const FVector& Lengths, double Swing, double SwingRate)
{
	const auto& [Carry, Emptied, ClearSwing, ClearHeight, OpenEarly] = SpotFor(Truck);
	// What the swing motor can do with this load at this reach. A little is kept back so it can always stop in time.
	const double Accel = 0.8 * FMath::RadiansToDegrees(MachineSpec::SwingTorqueKNm * 1000.0 / AExcavator::SwingInertia(Lengths.X, Lengths.Y, Lengths.Z, Machine.GetPayloadKg()));
	// Full lever until it is time to slow down.
	const auto SwingTo = [&](double To)
	{
		const double Left = To - Swing, Far = FMath::Abs(Left);
		return FMath::Sign(Left) * FMath::Min3(1.0, FMath::Sqrt(2.0 * Accel * Far) / Machine.SwingSpeed, 4.0 * Far / Machine.SwingSpeed);
	};
	LoadingTime += Dt;
	constexpr double GiveUpAfter = 12.0;
	const bool bGiveUp = LoadingTime > GiveUpAfter;
	double Seconds = 0.0;
	FExcavatorLevers Out;
	if (Loading == ELoading::Swing)
	{
		const bool bOver = Swing < DumpSwing + OpenEarly;
		Out = FullSpeed(Machine, Lengths, bOver ? Emptied : Carry, Seconds);
		const double Height = AExcavator::LowestPoint(Lengths.X, Lengths.Y, Lengths.Z);
		if (Height > ClearHeight || bOver)
		{
			Out.SwingRight = SwingTo(DumpSwing);
		}
		else if (Height > OutOfCut && Swing > ClearSwing)
		{
			// Swing while it lifts, timed so the bucket is up just as it gets there. The swing takes some of the boom's oil.
			constexpr double SharedOil = 1.25, ToSpare = 0.3;
			const double Toward = FMath::Max(0.0, -SwingRate);
			const double Arrives = (FMath::Sqrt(Toward * Toward + 2.0 * Accel * (Swing - ClearSwing)) - Toward) / Accel;
			const bool bInTime = Arrives > SharedOil * Seconds + ToSpare;
			// Too early, it holds off, or stops short if it is already moving.
			Out.SwingRight = SwingTo(bInTime ? DumpSwing : Toward > 3.0 ? FMath::Min(Swing, ClearSwing + 1.0) : Swing);
		}
		if ((bOver && Seconds < 0.05 && FMath::Abs(Swing - DumpSwing) < 2.0) || bGiveUp)
		{
			Loading = ELoading::Empty;
			LoadingTime = 0.0;
		}
	}
	else if (Loading == ELoading::Empty)
	{
		Out = FullSpeed(Machine, Lengths, Emptied, Seconds);
		Out.SwingRight = SwingTo(DumpSwing);
		if (Machine.GetPayloadKg() < EmptyKg || LoadingTime > EmptySeconds)
		{
			// Pick the next cut now, and swing straight to it.
			const double Back = Lanes[Current].Swing;
			if (Buckets >= MaxBuckets || !PlanPass(Machine, Job, Lengths, Swing, 0.0))
			{
				Keys.Reset();
				Keys.Add({ 0.1, Rest, Back, false, FVector::ZeroVector });
				Lifted = 0;
			}
			Loading = ELoading::Return;
			LoadingTime = 0.0;
			bFromTruck = true;
		}
	}
	else
	{
		const FKey& Start = Keys[0];
		// Down only once it is clear of the truck or pile. The arm takes a moment to get going.
		const bool bClear = !bFromTruck || Swing + 0.15 * SwingRate > ClearSwing;
		Out = FullSpeed(Machine, Lengths, bClear ? Start.Lengths : Emptied, Seconds);
		Out.SwingRight = SwingTo(Start.Swing);
		if ((bClear && Seconds < 0.05 && FMath::Abs(Swing - Start.Swing) < 1.0) || bGiveUp)
		{
			Loading = ELoading::None;
			Next = 1;
			Time = Stalled = 0.0;
			// The truck leaves when it has no room for another bucket, as on a real job. Or when most of this one ran off the heap.
			constexpr double Kept = 0.4;
			if (bFromTruck && Truck && (Truck->IsFull(1.0 / Job.FillFactor(1.0)) || Truck->GetLoadKg() - TruckKg < Kept * BucketKg))
			{
				Truck->StartTrip();
			}
		}
	}
	return Out;
}

bool FGradeScript::PlanPass(const AExcavator& Machine, const AGradeJob& Job, const FVector& Lengths, double Swing, double LoadKg)
{
	if (Lanes.Num() == 0)
	{
		PlanLanes(Machine, Job);
	}
	const FSoilHeightfield& Ground = Job.GetGround();
	const FGradeTarget Target = Job.GetTarget();
	FLane* Lane = nullptr;
	const int32 MostPasses = MaxFinalPasses + (100.0 * Target.Depth > TallBank ? MoreForTallBanks : 0);
	double MostCut = 0.0, Left = 0.0;
	const bool bLoaded = LoadKg > LeastLoadKg;
	const double RoomM3 = bLoaded ? (MostFull / Job.FillFactor(1.0) - LoadKg) / Job.GetPit()->Soil->GetDensity() : UE_BIG_NUMBER;
	for (FLane& Try : Lanes)
	{
		// The bucket goes in flatter with a load in it, and its floor can come down on ground that isn't dug yet. After a jam, come back empty.
		if (Try.TimesStuck > (bLoaded ? 0 : 2) || Try.FinalPasses >= MostPasses)
		{
			continue;
		}
		double Cut = 0.0, Sum = 0.0;
		for (const int32 I : Try.Cells)
		{
			const FVector2D At = Ground.OriginM + FVector2D(I % Ground.Size.X + 0.5, I / Ground.Size.X + 0.5) * Ground.CellSizeM;
			const double Above = Ground.HeightsM[I] - Target.HeightAt(At);
			Cut += Above > 0.01 * Job.Tolerance ? Above * FMath::Square(Ground.CellSizeM) : 0.0;
			Sum += 100.0 * Above / Try.Cells.Num();
		}
		if (Cut > MostCut && Cut < RoomM3)
		{
			MostCut = Cut;
			Left = Sum;
			Lane = &Try;
		}
	}
	constexpr double WorthABucketM3 = 0.03;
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
	++Passes;
	const double Near = Lane->Near, Far = Lane->Far, At = Lane->Swing;
	const bool bFinal = Left < LastLayerCm;
	Lane->FinalPasses += bFinal;
	// Teeth down to cut. To finish, lay the bucket flat so its floor planes the ground instead of the teeth raking it.
	const bool bShave = Lane->FinalPasses > 1 && Lane->TimesStuck == 0;
	const double Above = (bFinal ? (bShave ? SpareCm : LeaveCm) : Left - LayerCm) + AExcavator::CutsBelowCm;
	// The cut runs parallel to the finished surface, which may slope.
	const FTransform ToPit = Machine.GetActorTransform() * Job.GetPit()->Soil->GetComponentTransform().Inverse();
	const auto Floor = [&](double Reach)
	{
		const FVector2D P(FMath::Cos(FMath::DegreesToRadians(At)) * Reach, FMath::Sin(FMath::DegreesToRadians(At)) * Reach);
		return 100.0 * Target.HeightAt(FVector2D(ToPit.TransformPosition(FVector(P, 0.0))) / 100.0) + Above;
	};

	// Top speed over average speed.
	const auto Peak = [](EPace Pace) { return Pace == EPace::Steady ? 1.0 : Pace == EPace::SlowToStop ? 2.0 : Pace == EPace::Brisk ? 1.25 : 1.5; };
	const auto Bucket = [&](double Seconds, double Reach, double Height, double Pitch, bool bStraight = true, EPace Pace = EPace::Steady)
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
					Keys.Add({ FMath::Max(Seconds, Fastest(Machine, Solved, Peak(Pace))), Solved, At, bStraight, FVector(Try, Height, Pitch), Pace });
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
	// The heel is behind the teeth, still over the bank at the far end. Too flat, it lands on the bank and lifts the machine off its tracks.
	const double Bank = FMath::Max(0.0, -Floor(Far));
	const double HeelClears = Bank > TallBank ? FMath::RadiansToDegrees(FMath::Asin(FMath::Min(0.6, (Bank + 3.0) / FloorLength))) : 0.0;
	// With dirt already on its floor, the bucket goes in flatter so it doesn't pour out.
	// In deep dirt, go in on the teeth and curl through the pull, as operators do. In a thin layer that leaves half of it behind.
	const bool bBite = !bFinal && !bLoaded;
	const double Entry = FMath::Max(bLoaded ? 14.0 : bBite ? 45.0 : 25.0, HeelClears);
	Bucket(FMath::Max(1.5, SwingTime(Swing - At)), Far + 34, 30, Entry, false, EPace::EaseBothEnds);
	Bucket(0.7, Far + 34, Floor(Far + 34), Entry);
	const double Cutting = bShave ? 1.0 : bBite ? 12.0 : 6.0;
	// Only the finish needs a slow, even pull.
	const double Pull = bShave ? 1.0 : 0.65;
	// Tilted, the teeth rake and leave loose dirt behind, so they finish lower than a flat bucket does.
	const double Rake = bShave && HeelClears > 0.0 ? 4.0 : 0.0;
	Bucket(1.0 * Pull, Far - 5, Floor(Far - 5) - Rake, FMath::Max(bBite ? 40.0 : 14.0, HeelClears));
	Bucket(0.7 * Pull, Far - 45, Floor(Far - 45) - Rake, FMath::Max(bBite ? 34.0 : 7.0, HeelClears));
	if (HeelClears > 0.0 && Far - FloorLength > Near)
	{
		Bucket(1.3 * Pull, Far - FloorLength, Floor(Far - FloorLength) - Rake, HeelClears);
	}
	if (bShave)
	{
		// Not until the heel, which is well behind the teeth, is off the bank at the far end.
		Bucket(1.7, Far - 210, Floor(Far - 210), Cutting);
	}
	Bucket(bShave ? 1.2 : 2.9 * Pull, Near - 6, Floor(Near - 6), Cutting);
	// The boom is dropping fast by now. Feather it to a stop before the curl, or the bucket plunges.
	// A rough pass starts to curl here already. The finish keeps its floor flat to the end.
	Bucket(1.0, Near - 46, Floor(Near - 46) + (bShave ? 0.0 : 2.0), bShave ? Cutting : -4.0, true, EPace::SlowToStop);
	// Lift while it curls, because the heel rolls under the load and presses in.
	Bucket(1.7, Near - 72, Floor(Near - 72) + 8, -30, true, EPace::Brisk);
	Bucket(1.0, Near - 75, 30, -40);
	Lifted = Keys.Num();
	return true;
}

FExcavatorLevers FGradeScript::Update(double Dt, const AExcavator& Machine, AGradeJob& Job, ADumpTruck* Truck, const FVector& Lengths, double Swing)
{
	const bool bTruckAway = Truck && !Truck->IsParked();
	const double SwingRate = Dt > 0.0 ? (Swing - SeenSwing) / Dt : 0.0;
	SeenSwing = Swing;
	if (Loading != ELoading::None)
	{
		return Load(Dt, Machine, Job, Truck, Lengths, Swing, SwingRate);
	}
	if (Next >= Keys.Num() && !bDone && Job.GetStage() != EJobStage::Done)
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
			if (bTruckAway)
			{
				// Don't drive while the truck is moving.
				return FExcavatorLevers();
			}
			const double Left = Stations[Station].Stand - (Machine.GetActorLocation() | Machine.GetActorForwardVector());
			FExcavatorLevers Drive;
			Drive.LeftTrack = Drive.RightTrack = FMath::Clamp(Left / 80.0, -1.0, 1.0);
			DriveTime += Dt;
			constexpr double GiveUpDriving = 20.0;
			if (FMath::Abs(Left) > 2.0 && DriveTime < GiveUpDriving)
			{
				return Drive;
			}
			constexpr double CloseEnough = 40.0;
			if (FMath::Abs(Left) > CloseEnough)
			{
				UE_LOG(LogTemp, Warning, TEXT("Grade script is stuck %.0f cm from station %d, so it stops here."), Left, Station + 1);
				bDone = true;
				Job.Finish();
				return FExcavatorLevers();
			}
			bArrived = true;
			DriveTime = 0.0;
			Lanes.Reset();
		}
		else if (Buckets < MaxBuckets && Passes < MaxPasses && Machine.GetPayloadKg() * Job.FillFactor(1.0) < FullEnough && PlanPass(Machine, Job, Lengths, Swing, Machine.GetPayloadKg()))
		{
			Loading = ELoading::Return;
			LoadingTime = 0.0;
			bFromTruck = false;
			return FExcavatorLevers();
		}
		else if (Passes > 0 && Machine.GetPayloadKg() > LeastLoadKg)
		{
			if (bTruckAway)
			{
				// Loaded and ready. It digs while the truck is away, but can only wait to dump.
				return FExcavatorLevers();
			}
			StartLoading(Machine, Truck);
			return FExcavatorLevers();
		}
		else if (Passes >= MaxPasses)
		{
			// Came up empty every time, so start counting again.
			++Buckets;
			Passes = 0;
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
		if (Job.GetStage() == EJobStage::Done && !bSentOff && Truck && Truck->IsParked())
		{
			// The clock has stopped, so the last load goes out without holding anyone up.
			bSentOff = true;
			Truck->StartTrip();
		}
		return Out;
	}
	{
		const double Blend = 1.0 - FMath::Exp(-Dt / 0.25), Facing = FMath::DegreesToRadians(Swing);
		StandsUp += Blend * (Machine.GetActorLocation().Z - Job.GetPit()->GetActorLocation().Z - StandsUp);
		Rises += Blend * (Machine.GetActorTransform().TransformVectorNoScale(FVector(FMath::Cos(Facing), FMath::Sin(Facing), 0.0)).Z - Rises);
	}
	const FKey Start = Next > 0 ? Keys[Next - 1] : FKey{ 0.0, LastTarget, LastSwing, false, FVector::ZeroVector };
	const FKey& Key = Keys[Next];
	const auto At = [&](double Alpha, FVector& OutLengths, double& OutSwing)
	{
		// Up to speed in the first fifth, and down again in the last.
		const auto Brisk = [](double X) { return X < 0.2 ? X * X / 0.32 : X < 0.8 ? (X - 0.1) / 0.8 : 1.0 - FMath::Square(1.0 - X) / 0.32; };
		const double A = Key.Pace == EPace::Steady ? Alpha : Key.Pace == EPace::Brisk ? Brisk(Alpha) : Key.Pace == EPace::SpeedUp ? Alpha * Alpha : Key.Pace == EPace::SlowToStop ? Alpha * (2.0 - Alpha) : FMath::SmoothStep(0.0, 1.0, Alpha);
		OutSwing = FMath::Lerp(Start.Swing, Key.Swing, A);
		OutLengths = FMath::Lerp(Start.Lengths, Key.Lengths, A);
		if (Key.bStraight)
		{
			// Lines are measured from level ground, and the machine may lean on it.
			FVector Line = FMath::Lerp(Start.Line, Key.Line, A);
			// Not when the bucket is what holds it up, or reaching lower would jack it up further.
			constexpr double MostUneven = 5.0;
			Line.Y -= FMath::Min(StandsUp + Rises * Line.X, MostUneven);
			SolveLowest(Line, OutLengths);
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
		// Skipping only this move would swing the bucket down through the ground. Lift straight out instead.
		UE_LOG(LogTemp, Warning, TEXT("Grade script got stuck in lane %d at swing %.1f and lifted out."), Current + 1, Swing);
		// The pass didn't happen, so it doesn't count.
		++Lanes[Current].TimesStuck;
		Lanes[Current].FinalPasses = FMath::Max(0, Lanes[Current].FinalPasses - 1);
		LastTarget = Lengths;
		LastSwing = Swing;
		Keys.RemoveAt(0, Lifted);
		Keys.Insert({ 2.0, FVector(IntoTruck.Carry.X, Lengths.Y, Lengths.Z), Swing, false, FVector::ZeroVector }, 0);
		Next = Lifted = 0;
		Time = Stalled = 0.0;
	}
	else if ((Time >= Key.Seconds && Behind < 1.0) || Stalled > GiveUpAfter)
	{
		Time = Stalled = 0.0;
		// With a full bucket there is no need to finish the last move. Lift and swing in one go.
		if (++Next == Lifted - 1 && !bTruckAway && Machine.GetPayloadKg() * Job.FillFactor(1.0) >= FullEnough)
		{
			StartLoading(Machine, Truck);
		}
	}
	return Out;
}
