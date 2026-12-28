#include "GradeScript.h"

#include "DumpTruck.h"
#include "GradeJob.h"
#include "MachineSpec.h"
#include "SiteLayout.h"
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
	constexpr double DigFrom = AExcavator::DigFrom;
	constexpr double DigLength = 280.0;
	/** Neighboring lanes overlap, and each pass shaves off a little more than it should. The last passes stay this much higher. */
	constexpr double SpareCm = 1.4;
	/** The first pass with the teeth down rakes below the bucket's floor, so it leaves this much to shave off. */
	constexpr double LeaveCm = 4.5;
	constexpr int32 MaxFinalPasses = 3;
	constexpr int32 MoreForTallBanks = 2;
	/** A wide pit has room to spare at the sides, so another pass doesn't bring them down as it can in a trench. */
	constexpr int32 MoreForWidePits = 1;
	/** A lane with this much still in it after its last pass gets one more, in case something spilled there. */
	constexpr double SpilledM3 = 0.07;
	constexpr int32 MaxBuckets = 60;
	/** A bucket at least this full gets emptied, because a fuller one spills back into the cut when it is set down for another pass.
	 * A pass is only added if the total should stay under the second figure. */
	constexpr double FullEnough = 0.12;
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
	constexpr double BucketRight = AExcavator::BucketRight;
	/** Half the width of the bucket itself. */
	constexpr double BucketHalfWidth = 72.0;
	/** The teeth go this far past the line, to clear the ground right up to it. The allowance is 15 cm. */
	constexpr double PastWall = 12.0;
	constexpr double PastFarWall = 14.0;
	/** Hanging straight down, the bucket cuts right along the line. Any further out it only drags the wall down. */
	constexpr double PastSquareWall = 2.0;
	/** While the bulk comes out, the bucket's back stays this far off that wall. */
	constexpr double ShortOfWall = 8.0;
	/** This far out the arm can hang the bucket straight down along a wall. Any closer it has to tilt, and its back keeps the teeth off the wall. */
	constexpr double FarWallAt = 915.0;
	constexpr int32 MaxLoadedPasses = 2;
	/** Upright, a loaded bucket would pour out. With dirt in it, it stays flat and goes in this far from the far wall, where its back clears it. */
	constexpr double LoadedOff = 95.0;
	constexpr double LoadedPitch = 15.0;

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

	using FDumpSpot = FGradeScript::FDumpSpot;
	const FDumpSpot IntoTruck = { FVector(347, 385, 326), FVector(347, 360, 266), -18.5, 288.0, 35.0 };
	/** Lower, because a pile is lower than a truck. */
	const FDumpSpot OntoPile = { FVector(325, 384, 311), FVector(325, 360, 250), -28.0, 150.0, 25.0 };
	constexpr double TruckSwing = -66.5;
	const FVector Rest(344, 350, 262);

	/** The middle of the pile is this far past the pit's edge, which leaves the dirt about 60 cm back from it, the usual rule for trenches. */
	constexpr double PileBack = 200.0;
	/** Where the dirt lands with the arm in OntoPile.Emptied, from the swing center. */
	constexpr double PourReach = 600.0;
	/** Loads go to each of three spots in turn, for a row along the cut instead of one tall heap. They are this far apart. */
	constexpr double PileStep = 105.0;

	/** How to reach the pile from this far across from it. The first of its spots is at OutSwing. */
	FDumpSpot PileFrom(double Across, double& OutSwing, double& OutStep)
	{
		// From the far side the arm reaches further out, so it doesn't have to swing past its own tracks.
		constexpr double MostReach = 720.0, Steepest = 62.0;
		const double Reach = FMath::Clamp(Across / FMath::Sin(FMath::DegreesToRadians(Steepest)), PourReach, MostReach);
		OutSwing = -FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(Across / Reach, 0.3, 1.0)));
		OutStep = -FMath::RadiansToDegrees(PileStep / Reach);
		FDumpSpot Out = OntoPile;
		if (Reach > PourReach)
		{
			// The same pose, further out.
			AExcavator::SolveTeeth(645.0 + Reach - PourReach, 200.0, 46.0, Out.Emptied);
		}
		Out.ClearSwing = OutSwing + 22.0;
		return Out;
	}
}

void FGradeScript::PlanStations(const AExcavator& Machine, const AGradeJob& Job, const ADumpTruck* Truck)
{
	const FBox2D Area = Job.GetTarget().Area;
	const FTransform ToWorld = Job.GetPit()->Soil->GetComponentTransform();
	Ahead = FVector2D(ToWorld.GetUnitAxis(EAxis::X)).GetSafeNormal();
	Ahead *= (Ahead | FVector2D(Pose.Machine.GetUnitAxis(EAxis::X))) < 0.0 ? -1.0 : 1.0;
	FBox2D Box(ForceInit);
	Box += ToPlan(ToWorld.TransformPosition(FVector(Area.Min * 100.0, 0.0)));
	Box += ToPlan(ToWorld.TransformPosition(FVector(Area.Max * 100.0, 0.0)));
	Whole = Box;
	const double Near = Box.Min.X, Far = Box.Max.X;
	const FVector2D HalfPit = FVector2D(Job.GetPit()->Soil->PitSize) / 2.0;
	PileAcross = FMath::Min(ToPlan(ToWorld.TransformPosition(FVector(-HalfPit, 0.0))).Y, ToPlan(ToWorld.TransformPosition(FVector(HalfPit, 0.0))).Y) - PileBack;
	// Beside a truck it stays in line with it. Otherwise it stands once for each side, so that the lane along that line needs no swing.
	struct FColumn { double Stand, Low, High; };
	TArray<FColumn> Columns;
	constexpr double ToLine = LaneHalfWidth + 5.0;
	if (Truck)
	{
		Columns.Add({ ToPlan(Pose.Machine.GetLocation()).Y, Box.Min.Y, Box.Max.Y });
	}
	else if (Job.IsTrench())
	{
		Columns.Add({ Box.GetCenter().Y - BucketRight, Box.Min.Y, Box.Max.Y });
	}
	else
	{
		const double Middle = Box.GetCenter().Y;
		Columns.Add({ Box.Min.Y + ToLine - BucketRight, Box.Min.Y, Middle });
		Columns.Add({ Box.Max.Y - ToLine - BucketRight, Middle, Box.Max.Y });
	}
	if (Job.IsTrench())
	{
		// The bulk comes out from close by, where the arm is strong. To square the far end it backs up until the bucket can hang straight down
		// along that wall. Then it comes forward again for the near end.
		constexpr double FarPart = 200.0, Overlap = 20.0;
		const double Close = Near - DigFrom - AExcavator::BackForTrench, Across = Columns[0].Stand;
		const auto Part = [&](double From, double To) { return FBox2D(FVector2D(From, Box.Min.Y), FVector2D(To, Box.Max.Y)); };
		Stations.Add({ FVector2D(Close, Across), Part(Near, Far), true, true, true });
		Stations.Add({ FVector2D(Far - FarWallAt, Across), Part(Far - FarPart, Far), false, true });
		Stations.Add({ FVector2D(Close, Across), Part(Near, Far - FarPart + Overlap), true, false });
		return;
	}
	// Reaching a little further is quicker than moving once more.
	const int32 Count = FMath::Max(1, FMath::CeilToInt32((Far - Near) / DigLength - 0.1));
	for (int32 I = 0; I < Count; ++I)
	{
		const double From = FMath::Lerp(Far, Near, double(I + 1) / Count);
		const double To = FMath::Lerp(Far, Near, double(I) / Count);
		for (int32 J = 0; J < Columns.Num(); ++J)
		{
			// Back along the side it is on, then over to the other.
			const FColumn& C = Columns[I % 2 ? Columns.Num() - 1 - J : J];
			const double Stand = I == 0 && Count > 1 ? Far - FarWallAt : From - DigFrom;
			Stations.Add({ FVector2D(Stand, C.Stand), FBox2D(FVector2D(From, C.Low), FVector2D(To, C.High)), I == Count - 1, I == 0 });
			UE_LOG(LogTemp, Display, TEXT("Grade script station %d: stand at %.0f,%.0f, dig %.0f to %.0f by %.0f to %.0f"), Stations.Num(), Stand, C.Stand, From, To, C.Low, C.High);
		}
	}
}

bool FGradeScript::Drive(const AExcavator& Machine, const ADumpTruck* Truck, const FVector& Lengths, double Swing, FExcavatorLevers& Out)
{
	const FVector2D Here = ToPlan(Pose.Machine.GetLocation()), To = Stations[Station].Stand;
	const double Yaw = FMath::RadiansToDegrees(FMath::Atan2(ToPlan(Pose.Machine.GetUnitAxis(EAxis::X)).Y, ToPlan(Pose.Machine.GetUnitAxis(EAxis::X)).X));
	if (!bSetOff)
	{
		bSetOff = true;
		LegYaw = 0.0;
		Legs.Reset();
		const FVector2D Way = To - Here;
		constexpr double InLine = 5.0, Gentle = 1.5;
		if (FMath::Abs(Way.Y) > InLine && FMath::Abs(Way.X) < Gentle * FMath::Abs(Way.Y))
		{
			// Tracks can't go sideways. Back out at an angle until it is in line, then go straight in.
			// At 45 degrees where there is room behind it, and steeper where the work area ends.
			constexpr double TracksBehind = 400.0;
			const FBox2D& Site = FSiteLayout::WorkArea;
			const double Edge = FMath::Min(ToPlan(FVector(Site.Min, 0.0)).X, ToPlan(FVector(Site.Max, 0.0)).X) + TracksBehind;
			const double From = FMath::Min(Here.X, To.X), Across = FMath::Abs(Way.Y);
			Legs.Add({ FVector2D(From - FMath::Clamp(From - Edge, 0.15 * Across, Across), To.Y), true });
		}
		Legs.Add({ To, Legs.Num() == 0 && Way.X < 0.0 });
	}
	// The arm stays tucked in and pointing ahead, clear of the pile, while the tracks turn under it.
	double Seconds = 0.0;
	Out = FullSpeed(Machine, Lengths, (Truck ? IntoTruck : OntoPile).Carry, Seconds);
	Out.SwingRight = FMath::Clamp((-Yaw - Swing) / 15.0, -1.0, 1.0);
	const auto Steer = [&](double Degrees, double Forward)
	{
		const double Turn = FMath::Clamp(Degrees / 20.0, -1.0, 1.0);
		Out.LeftTrack = FMath::Clamp(Forward + Turn, -1.0, 1.0);
		Out.RightTrack = FMath::Clamp(Forward - Turn, -1.0, 1.0);
	};
	if (Legs.Num() > 0)
	{
		const FLeg& Leg = Legs[0];
		const FVector2D Way = Leg.To - Here;
		// Close by, a small miss to the side would turn it right around, so it holds its heading.
		constexpr double HoldWithin = 60.0;
		const double Far = Way.Size();
		if (Far > HoldWithin)
		{
			LegYaw = FMath::RadiansToDegrees(FMath::Atan2(Leg.bBack ? -Way.Y : Way.Y, Leg.bBack ? -Way.X : Way.X));
		}
		const double Facing = FMath::DegreesToRadians(LegYaw), Left = Way | FVector2D(FMath::Cos(Facing), FMath::Sin(Facing));
		if ((Leg.bBack ? -Left : Left) < 2.0)
		{
			Legs.RemoveAt(0);
			return false;
		}
		const double Off = FMath::FindDeltaAngleDegrees(Yaw, LegYaw);
		constexpr double TurnFirst = 8.0;
		Steer(FMath::Abs(Off) > TurnFirst ? 2.0 * Off : Off, FMath::Abs(Off) > TurnFirst ? 0.0 : FMath::Clamp(Left / 80.0, -1.0, 1.0));
		return false;
	}
	constexpr double Straight = 0.3;
	if (FMath::Abs(Yaw) > Straight)
	{
		Steer(-4.0 * Yaw, 0.0);
		return false;
	}
	return true;
}

void FGradeScript::PlanLanes(const AExcavator& Machine, const AGradeJob& Job)
{
	const FSoilHeightfield& Ground = Known;
	const FGradeTarget Target = Job.GetTarget();
	const FTransform ToMachine = Job.GetPit()->Soil->GetComponentTransform() * Pose.Machine.Inverse();
	/** Swing angles at which the bucket passes over a cell, in degrees. */
	struct FCell { int32 Index; FVector2D P; double Low, High; };
	TArray<FCell> Open;
	const FStation& Here = Stations[Station];
	const FTransform ToWorld = Job.GetPit()->Soil->GetComponentTransform();
	for (int32 I = 0; I < Ground.HeightsM.Num(); ++I)
	{
		const FVector2D At = Ground.OriginM + FVector2D(I % Ground.Size.X + 0.5, I / Ground.Size.X + 0.5) * Ground.CellSizeM;
		if (Target.Area.IsInside(At))
		{
			const FVector2D P(ToMachine.TransformPosition(FVector(At * 100.0, 0.0)));
			const FVector2D Where = ToPlan(ToWorld.TransformPosition(FVector(At * 100.0, 0.0)));
			if (Where.X < Here.Part.Min.X || Where.X >= Here.Part.Max.X || Where.Y < Here.Part.Min.Y || Where.Y >= Here.Part.Max.Y)
			{
				continue;
			}
			const double R = P.Size(), Angle = FMath::Atan2(P.Y, P.X);
			Open.Add({ I, P, FMath::RadiansToDegrees(Angle - FMath::Asin((BucketRight + LaneHalfWidth) / R)), FMath::RadiansToDegrees(Angle - FMath::Asin((BucketRight - LaneHalfWidth) / R)) });
		}
	}
	// A trench is a bucket wide. The bulk comes out down its middle, clear of the sides. To finish, two lanes a little to each side of that
	// clear both edges.
	const double ToSide = Here.bRough ? 0.0 : 2.0;
	const double Lean = Job.IsTrench() ? FMath::RadiansToDegrees(ToSide / (ToPlan(Pose.Machine.GetLocation()) - FVector2D(Here.Part.GetCenter().X, ToPlan(Pose.Machine.GetLocation()).Y)).Size()) : 0.0;
	// Fewest lanes that cover every cell: each goes as far right as it can and still cover the leftmost open cell.
	while (Open.Num() > 0)
	{
		FLane& Lane = Lanes.AddDefaulted_GetRef();
		// The last lane goes no further than it has to. That keeps the bucket off the pit's side.
		Lane.Swing = FMath::Min(Algo::MinElementBy(Open, &FCell::High)->High, Algo::MaxElementBy(Open, &FCell::Low)->Low);
		if (Job.IsTrench())
		{
			Lane.Swing = Lanes.Num() == 1 ? -Lean : Lean;
			for (FCell& Cell : Open) { Cell.Low = Lanes.Num() == 1 && Cell.P.Y > BucketRight ? 90.0 : -90.0; }
		}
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
				Lane.Outs.Add(Out);
				Open.RemoveAtSwap(I);
			}
		}
		// Swung to the side, one corner of the teeth gets to the line first.
		const FVector2D At = ToPlan(Pose.Machine.GetLocation());
		Lane.bNearWall = Here.bNearWall;
		Lane.bFarWall = Here.bFarWall;
		const double Left = (BucketRight - BucketHalfWidth) * Forward.Y, Right = (BucketRight + BucketHalfWidth) * Forward.Y;
		if (Lane.bFarWall)
		{
			Lane.Far = (Here.Part.Max.X - At.X + (!Job.IsTrench() ? PastFarWall : Here.bRough ? -ShortOfWall : PastSquareWall) + FMath::Min(Left, Right)) / Forward.X;
		}
		if (Lane.bNearWall)
		{
			Lane.Near = (Here.Part.Min.X - At.X - PastWall + FMath::Max(Left, Right)) / Forward.X;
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
	DumpSwing = TruckSwing;
	if (!Truck)
	{
		double Step = 0.0;
		Spot = PileFrom(ToPlan(Pose.Machine.GetLocation()).Y - PileAcross, DumpSwing, Step);
		DumpSwing += (Buckets % 3) * Step;
	}
	else
	{
		Spot = IntoTruck;
	}
}

FExcavatorLevers FGradeScript::Load(double Dt, const AExcavator& Machine, AGradeJob& Job, ADumpTruck* Truck, const FVector& Lengths, double Swing, double SwingRate)
{
	const auto& [Carry, Emptied, ClearSwing, ClearHeight, OpenEarly] = Spot;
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
		if (!bFromTruck && Machine.GetPayloadKg() > LeastLoadKg)
		{
			// Going back for more, it stays curled as long as it can, to spill less.
			const FCylinderSpeeds Speeds = Machine.GetSpeeds();
			const FVector Left = Start.Lengths - Lengths;
			if (FMath::Max(FMath::Abs(Left.X) / Speeds.At(0, Left.X), FMath::Abs(Left.Y) / Speeds.At(1, Left.Y)) > FMath::Abs(Left.Z) / Speeds.At(2, Left.Z))
			{
				Out.BucketCurl = 0.0;
			}
		}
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
	const FSoilHeightfield& Ground = Known;
	const FGradeTarget Target = Job.GetTarget();
	FLane* Lane = nullptr;
	const int32 MostPasses = MaxFinalPasses + (100.0 * Target.Depth > TallBank ? MoreForTallBanks + (Job.IsTrench() ? 0 : MoreForWidePits) : 0);
	double MostCut = 0.0, Left = 0.0;
	const bool bLoaded = LoadKg > LeastLoadKg;
	const double RoomM3 = bLoaded ? (MostFull / Job.FillFactor(1.0) - LoadKg) / Job.GetPit()->Soil->GetDensity() : UE_BIG_NUMBER;
	for (FLane& Try : Lanes)
	{
		// The bucket goes in flatter with a load in it, and its floor can come down on ground that isn't dug yet. After a jam, come back empty.
		if (Stations[Station].bRough && Try.FinalPasses > 0)
		{
			continue;
		}
		// Set down flat beside a tall bank, the back of the bucket would go into it. Empty it first.
		if (bLoaded && Try.bFarWall && 100.0 * Target.Depth > TallBank)
		{
			continue;
		}
		if (Try.TimesStuck > (bLoaded ? 0 : 2) || Try.FinalPasses > MostPasses || (bLoaded && Try.LoadedPasses >= MaxLoadedPasses))
		{
			continue;
		}
		double Cut = 0.0, Sum = 0.0;
		int32 Count = 0;
		for (int32 J = 0; J < Try.Cells.Num(); ++J)
		{
			const int32 I = Try.Cells[J];
			if (bLoaded && Try.bFarWall && Try.Outs[J] > Try.Far - LoadedOff)
			{
				continue;
			}
			const FVector2D At = Ground.OriginM + FVector2D(I % Ground.Size.X + 0.5, I / Ground.Size.X + 0.5) * Ground.CellSizeM;
			const double Above = Ground.HeightsM[I] - Target.HeightAt(At);
			Cut += Above > 0.01 * Job.Tolerance ? Above * FMath::Square(Ground.CellSizeM) : 0.0;
			Sum += 100.0 * Above;
			++Count;
		}
		if (Cut > MostCut && Cut < RoomM3 && (Try.FinalPasses < MostPasses || Cut > SpilledM3))
		{
			MostCut = Cut;
			Left = Sum / Count;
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
	// One that leaves the strip along the wall doesn't count.
	const bool bOffWall = bLoaded && Lane->bFarWall;
	Lane->FinalPasses += bFinal && !bOffWall;
	Lane->LoadedPasses += bOffWall;
	// Teeth down to cut. To finish, lay the bucket flat so its floor planes the ground instead of the teeth raking it.
	const bool bShave = Lane->FinalPasses > 1 && Lane->TimesStuck == 0;
	UE_LOG(LogTemp, Display, TEXT("Grade script pass: station %d lane %d, %s, %.1f cm and %.2f m3 left, %.0f kg aboard, %.1f%% on grade, %.2f m3 past the lines"), Station + 1, Current + 1, bShave ? TEXT("shave") : bFinal ? TEXT("to grade") : TEXT("layer"), Left, MostCut, LoadKg, 100.0 * Job.GetResult().InTolerance, Job.GetResult().OutsideM3);
	const double Above = (bFinal ? (bShave ? SpareCm : LeaveCm) : Left - LayerCm) + AExcavator::CutsBelowCm;
	// The cut runs parallel to the finished surface, which may slope.
	const FTransform ToPit = Pose.Machine * Job.GetPit()->Soil->GetComponentTransform().Inverse();
	const auto Floor = [&](double Reach)
	{
		const FVector2D P(FMath::Cos(FMath::DegreesToRadians(At)) * Reach, FMath::Sin(FMath::DegreesToRadians(At)) * Reach);
		return 100.0 * Target.HeightAt(FVector2D(ToPit.TransformPosition(FVector(P, 0.0))) / 100.0) + Above;
	};

	// Top speed over average speed.
	const auto Peak = [](EPace Pace) { return Pace == EPace::Steady ? 1.0 : Pace == EPace::SlowToStop ? 2.0 : Pace == EPace::Brisk ? 1.25 : 1.5; };
	// Below ground no part of the bucket goes past the lines, whatever the move. Its back reaches much further than its teeth.
	const FVector2D Stands = ToPlan(Pose.Machine.GetLocation());
	const double Along = FMath::Cos(FMath::DegreesToRadians(At)), Skew = FMath::Sin(FMath::DegreesToRadians(At));
	const double Corners[2] = { (BucketRight - BucketHalfWidth) * Skew, (BucketRight + BucketHalfWidth) * Skew };
	const double MostOut = Lane->bFarWall ? Far : (Whole.Max.X - Stands.X + PastSquareWall + FMath::Min(Corners[0], Corners[1])) / Along;
	const double MostIn = Lane->bNearWall ? Near : (Whole.Min.X - Stands.X - PastWall + FMath::Max(Corners[0], Corners[1])) / Along;
	const auto Inside = [&](double Reach, double Height, double Pitch)
	{
		return Height >= 0.0 ? Reach : FMath::Max(MostIn, FMath::Min(Reach, MostOut - AExcavator::BucketBehindTeeth(Pitch, -Height)));
	};
	const auto Bucket = [&](double Seconds, double Reach, double Height, double Pitch, bool bStraight = true, EPace Pace = EPace::Steady, double MostShort = 60.0)
	{
		// The ends of some lanes are just past what the arm can do at this pitch. Go as far as it can.
		bool bSolved = false;
		// Further out the bucket can't curl as far. Curl as far as it goes, rather than leave out the lift.
		for (double Curl = Pitch; !bSolved && (Curl == Pitch || Curl < 0.0); Curl += 2.0)
		{
			for (double Short = 0.0; Short <= MostShort && !bSolved; Short += 2.0)
			{
				for (const double Try : { Inside(Reach, Height, Curl) + Short, Inside(Reach, Height, Curl) - Short })
				{
					FVector Solved;
					if (FMath::Abs(Inside(Try, Height, Curl) - Try) < 1.0 && SolveLowest(FVector(Try, Height, Curl), Solved))
					{
						Keys.Add({ FMath::Max(Seconds, Fastest(Machine, Solved, Peak(Pace))), Solved, At, bStraight, FVector(Try, Height, Curl), Pace });
						bSolved = true;
						break;
					}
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
	// Where it has already dug past the far end there is no bank.
	double Behind = 0.0;
	for (double Past = 15.0; Past < FloorLength; Past += 15.0)
	{
		const FVector2D P(FMath::Cos(FMath::DegreesToRadians(At)) * (Far + Past) - FMath::Sin(FMath::DegreesToRadians(At)) * BucketRight, FMath::Sin(FMath::DegreesToRadians(At)) * (Far + Past) + FMath::Cos(FMath::DegreesToRadians(At)) * BucketRight);
		const FVector2D Cell = (FVector2D(ToPit.TransformPosition(FVector(P, 0.0))) / 100.0 - Ground.OriginM) / Ground.CellSizeM;
		const FIntPoint C(FMath::FloorToInt32(Cell.X), FMath::FloorToInt32(Cell.Y));
		const bool bSeen = C.X >= 0 && C.Y >= 0 && C.X < Ground.Size.X && C.Y < Ground.Size.Y && FMath::IsFinite(Ground.HeightsM[C.X + Ground.Size.X * C.Y]);
		Behind = FMath::Max(Behind, bSeen ? 100.0 * Ground.HeightsM[C.X + Ground.Size.X * C.Y] - Floor(Far + Past) : Bank);
	}
	const double HeelClears = Behind > TallBank ? FMath::RadiansToDegrees(FMath::Asin(FMath::Min(0.6, (Behind + 3.0) / FloorLength))) : 0.0;
	// With dirt already on its floor, the bucket goes in flatter so it doesn't pour out.
	// In deep dirt, go in on the teeth and curl through the pull, as operators do. In a thin layer that leaves half of it behind.
	const bool bBite = !bFinal && !bLoaded;
	const double Entry = FMath::Max(bLoaded ? 14.0 : bBite ? 45.0 : 25.0, HeelClears);
	const double Cutting = bShave ? 1.0 : bBite ? 12.0 : 6.0;
	// Only the finish needs a slow, even pull.
	const double Pull = bShave ? 1.0 : 0.65;
	// Tilted, the teeth rake and leave loose dirt behind, so they finish lower than a flat bucket does.
	const double Rake = bShave && HeelClears > 0.0 ? 4.0 : 0.0;
	if (bOffWall)
	{
		Bucket(FMath::Max(1.5, SwingTime(Swing - At)), Inside(Far - LoadedOff, Floor(Far - LoadedOff), LoadedPitch), 30, LoadedPitch, false, EPace::EaseBothEnds);
		Bucket(0.7, Far - LoadedOff, Floor(Far - LoadedOff), LoadedPitch);
		if (Far - LoadedOff - 40 > Near + 45)
		{
			Bucket(0.7, Far - LoadedOff - 40, Floor(Far - LoadedOff - 40), FMath::Max(8.0, Cutting));
		}
	}
	else if (Lane->bFarWall)
	{
		// Straight down along the line with the bucket upright, as upright as the arm can hold it. Coming away, it flattens only as fast as its back clears the wall.
		// Tilted, the teeth rake and leave loose dirt behind, the more so the steeper they are. So they finish lower than a flat bucket does.
		const auto Lower = [&](double Pitch) { return bShave || (bFinal && !Job.IsTrench()) ? FMath::Min(0.2 * Pitch, 6.0) : 0.0; };
		const auto Teeth = [&](double Pitch) { return Far - AExcavator::BucketBehindTeeth(Pitch, Bank); };
		double Upright = 92.0;
		for (FVector Unused; Upright > 40.0 && !(SolveLowest(FVector(Teeth(Upright), 30.0, Upright), Unused) && SolveLowest(FVector(Teeth(Upright), Floor(Teeth(Upright)) - Lower(Upright), Upright), Unused)); Upright -= 2.0) {}
		double Reach = Teeth(Upright);
		Bucket(FMath::Max(1.5, SwingTime(Swing - At)), Reach, 30, Upright, false, EPace::EaseBothEnds);
		Bucket(0.7, Reach, Floor(Reach) - Lower(Upright), Upright);
		for (const double Pitch : { 80.0, 65.0, 50.0, 35.0, 25.0, 15.0, 8.0 })
		{
			const double Soon = Teeth(Pitch), Tilt = bBite ? FMath::Max(Pitch, FMath::Lerp(38.0, Cutting, FMath::Clamp((Far - Soon) / (Far - Near), 0.0, 1.0))) : Pitch;
			constexpr double EndRoom = 60.0;
			if (Pitch >= Upright || Soon > Reach - 4.0 || Soon < Near + EndRoom || Pitch < Cutting)
			{
				continue;
			}
			Bucket((Reach - Soon) / (bShave ? 45.0 : 65.0), Soon, Floor(Soon) - Lower(Pitch), Tilt);
			Reach = Soon;
		}
		const double Flat = Far - 210.0;
		if (bShave && Flat > Near + 40.0)
		{
			Bucket((Reach - Flat) / 60.0, Flat, Floor(Flat), Cutting);
		}
	}
	else
	{
		Bucket(FMath::Max(1.5, SwingTime(Swing - At)), Inside(Far + 34, Floor(Far + 34), Entry), 30, Entry, false, EPace::EaseBothEnds);
		Bucket(0.7, Far + 34, Floor(Far + 34), Entry);
		Bucket(1.0 * Pull, Far - 5, Floor(Far - 5) - Rake, FMath::Max(bBite ? 40.0 : 14.0, HeelClears));
		Bucket(0.7 * Pull, Far - 45, Floor(Far - 45) - Rake, FMath::Max(bBite ? 34.0 : 7.0, HeelClears));
		if (HeelClears > 0.0 && Far - FloorLength > Near)
		{
			Bucket(1.3 * Pull, Far - FloorLength, Floor(Far - FloorLength) - Rake, HeelClears);
		}
		if (bShave && Far - 210.0 > Near + 40.0)
		{
			// Not until the heel, which is well behind the teeth, is off the bank at the far end.
			Bucket(1.7, Far - 210, Floor(Far - 210), Cutting);
		}
	}
	if (Lane->bNearWall)
	{
		// Up to the line and no further. Then it curls and lifts straight up, backing off a little so the teeth don't scrape the wall down behind them.
		Bucket(bShave ? 1.2 : 2.6 * Pull, Near + 40, Floor(Near + 40), Cutting);
		Bucket(1.0, Near, Floor(Near) + (bShave ? -4.0 : 2.0), bShave ? Cutting : -4.0, true, EPace::SlowToStop);
		// Staying off the wall matters more than how far it curls.
		constexpr double OffWall = 6.0;
		Bucket(1.7, Near + 8, Floor(Near + 8) + 8, -30, true, EPace::Brisk, OffWall);
		Bucket(1.0, Near + 12, 30, -40, true, EPace::Steady, OffWall);
		Lifted = Keys.Num();
		return true;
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

FExcavatorLevers FGradeScript::Update(double Dt, const AExcavator& Machine, AGradeJob& Job, ADumpTruck* Truck, const FMachinePose& InPose, const FSoilHeightfield& InGround)
{
	Pose = InPose;
	const FVector Lengths = Pose.Lengths;
	const double Swing = Pose.Swing;
	if (Known.Version != InGround.Version || Known.HeightsM.Num() != InGround.HeightsM.Num())
	{
		Known = InGround;
		for (float& Height : Known.HeightsM)
		{
			Height = FMath::IsFinite(Height) ? Height : 0.f;
		}
	}
	const bool bTruckAway = Truck && !Truck->IsParked();
	const double SwingRate = Dt > 0.0 ? (Swing - SeenSwing) / Dt : 0.0;
	SeenSwing = Swing;
	if (Loading != ELoading::None)
	{
		return Load(Dt, Machine, Job, Truck, Lengths, Swing, SwingRate);
	}
	if (Next >= Keys.Num() && !bDone && Job.GetStage() != EJobStage::Done)
	{
		if (Known.HeightsM.Num() == 0)
		{
			// The first scan hasn't come in yet.
		}
		else if (!bArrived)
		{
			if (Stations.Num() == 0)
			{
				PlanStations(Machine, Job, Truck);
			}
			if (bTruckAway)
			{
				// Don't drive while the truck is moving.
				return FExcavatorLevers();
			}
			FExcavatorLevers Levers;
			DriveTime += Dt;
			constexpr double GiveUpDriving = 40.0;
			if (!Drive(Machine, Truck, Lengths, Swing, Levers) && DriveTime < GiveUpDriving)
			{
				return Levers;
			}
			const double Left = FVector2D::Distance(ToPlan(Pose.Machine.GetLocation()), Stations[Station].Stand);
			UE_LOG(LogTemp, Display, TEXT("Grade script reached station %d in %.1f s, off by %.0f cm"), Station + 1, DriveTime, Left);
			constexpr double CloseEnough = 40.0;
			if (Left > CloseEnough)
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
			bArrived = bSetOff = false;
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
		StandsUp += Blend * (Pose.Machine.GetLocation().Z - Job.GetPit()->GetActorLocation().Z - StandsUp);
		Rises += Blend * (Pose.Machine.TransformVectorNoScale(FVector(FMath::Cos(Facing), FMath::Sin(Facing), 0.0)).Z - Rises);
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
	FVector Target, Shortly;
	double TargetSwing = 0.0, AheadSwing = 0.0;
	At(FMath::Min(Time / Key.Seconds, 1.0), Target, TargetSwing);
	At(FMath::Min((Time + Dt) / Key.Seconds, 1.0), Shortly, AheadSwing);
	// Let the plan wait when heavy soil holds the arm back.
	const double Behind = FMath::Max((Target - Lengths).GetAbsMax() / 6.0, FMath::Abs(TargetSwing - Swing) / 14.0);
	const double Rate = FMath::Clamp(1.6 - Behind, 0.0, 1.0);

	const FCylinderSpeeds Speeds = Machine.GetSpeeds();
	const auto Follow = [&](double To, double Soon, double Now, double Up, double Down)
	{
		const double Speed = Rate * (Soon - To) / Dt + 6.0 * (To - Now);
		return FMath::Clamp(Speed / (Speed > 0.0 ? Up : Down), -1.0, 1.0);
	};
	Out.BoomUp = Follow(Target.X, Shortly.X, Lengths.X, Speeds.Longer.X, Speeds.Shorter.X);
	Out.StickOut = -Follow(Target.Y, Shortly.Y, Lengths.Y, Speeds.Longer.Y, Speeds.Shorter.Y);
	Out.BucketCurl = Follow(Target.Z, Shortly.Z, Lengths.Z, Speeds.Longer.Z, Speeds.Shorter.Z);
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
		// Not at a wall or in a deep cut, though. It has to go straight up there first.
		if (++Next == Lifted - 1 && !Lanes[Current].bNearWall && 100.0 * Job.GetTarget().Depth <= TallBank && !bTruckAway && Machine.GetPayloadKg() * Job.FillFactor(1.0) >= FullEnough)
		{
			StartLoading(Machine, Truck);
		}
	}
	return Out;
}
