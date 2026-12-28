#pragma once

#include "CoreMinimal.h"
#include "Excavator.h"

class ADumpTruck;
class AGradeJob;

/**
 * Digs a job's target grade by fixed rules, and stays inside its lines. The area is dug from several places, far end first.
 * A swung arm digs on an arc, so for each side it stands where the bucket runs along that line with the arm straight ahead.
 * What it can reach from one place is split into lanes, one bucket wide, fanning out from the machine.
 * At the far line the bucket goes in upright and flattens as it comes away. At the near line it stops, curls and lifts straight up.
 * Each pass goes to the lane with the most left to cut that still fits in the bucket. Like an operator, it keeps a light
 * bucket in the cut and takes another pass instead of swinging a few shavings away.
 * It only moves the levers, so the machine's speed, strength and limits apply as they do to a person.
 * It is a script, not autonomy: it uses a map of the ground to choose a lane and to stop, and nothing else.
 * That map and the machine's pose are either the simulation's own or what the machine's sensors make of them. What is in the bucket is always exact.
 */
class FGradeScript
{
public:
	/** InPose and InGround are what the script is allowed to know of the machine and the pit. Ground that isn't a number hasn't been seen, and counts as not dug. */
	FExcavatorLevers Update(double Dt, const AExcavator& Machine, AGradeJob& Job, ADumpTruck* Truck, const FMachinePose& InPose, const FSoilHeightfield& InGround);
	void Reset() { *this = FGradeScript(); }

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

private:
	FMachinePose Pose;
	FSoilHeightfield Known;
	/** How a move spreads its speed. Heavy arms need the ends eased, or they run past the turn. */
	enum class EPace : uint8 { Steady, SpeedUp, SlowToStop, EaseBothEnds, Brisk };
	struct FKey
	{
		double Seconds;
		/** Cylinder lengths at the end of the move. */
		FVector Lengths;
		double Swing;
		/** For a move that keeps the bucket on a straight line: the teeth's distance from the machine, the height of the bucket's lowest point, and pitch in degrees. */
		bool bStraight;
		FVector Line;
		EPace Pace = EPace::EaseBothEnds;
	};

	/** A strip of the area the bucket can dig without swinging. */
	struct FLane
	{
		double Swing = 0.0;
		/** Distance in front of the machine. At a wall it is as far as the teeth may go. */
		double Near = 0.0;
		double Far = 0.0;
		/** The lane ends at the area's line, not where the next place to stand takes over. */
		bool bNearWall = false;
		bool bFarWall = false;
		/** Cells of the scanned ground, by index. */
		TArray<int32> Cells;
		/** How far out each of them is. */
		TArray<double> Outs;
		/** Passes made at full depth. Each one shaves off a little more, so a lane only gets a few. */
		int32 FinalPasses = 0;
		/** Passes made with dirt already in the bucket that left the strip along the far wall. */
		int32 LoadedPasses = 0;
		/** Times the bucket got stuck here. After the first it only goes in teeth down, and after the second it stays away. */
		int32 TimesStuck = 0;
	};

	/** Sorts out where to stand. Far end first, so the machine only drives over ground it hasn't dug. */
	void PlanStations(const AExcavator& Machine, const AGradeJob& Job, const ADumpTruck* Truck);
	/** Where something is, along the area and across it. */
	FVector2D ToPlan(const FVector& World) const { return FVector2D(FVector2D(World) | Ahead, FVector2D(World) | FVector2D(-Ahead.Y, Ahead.X)); }
	/** Drives to where it stands next with the arm kept pointing ahead. Returns true once it is there. */
	bool Drive(const AExcavator& Machine, const ADumpTruck* Truck, const FVector& Lengths, double Swing, FExcavatorLevers& Out);
	void PlanLanes(const AExcavator& Machine, const AGradeJob& Job);
	/** One pass with LoadKg already in the bucket. Returns false if no lane is worth one, or if what is left there would not fit. */
	bool PlanPass(const AExcavator& Machine, const AGradeJob& Job, const FVector& Lengths, double Swing, double LoadKg);
	/**
	 * Swing to the truck or the pile, dump and come back. Digging follows a timed plan, but here the levers go all the way over and it watches where
	 * the bucket is, as an operator does. So the pumps, the swing motor and the weight in the bucket set the pace.
	 */
	enum class ELoading : uint8 { None, Swing, Empty, Return };
	void StartLoading(const AExcavator& Machine, const ADumpTruck* Truck);
	FExcavatorLevers Load(double Dt, const AExcavator& Machine, AGradeJob& Job, ADumpTruck* Truck, const FVector& Lengths, double Swing, double SwingRate);
	/** Levers that take the arm to a pose as fast as its cylinders go. */
	FExcavatorLevers FullSpeed(const AExcavator& Machine, const FVector& Lengths, const FVector& To, double& OutSeconds) const;
	/** The shortest a move can take. Peak is its top speed over its average. */
	double Fastest(const AExcavator& Machine, const FVector& To, double Peak) const;

	/** A place to stand, and the part of the target to dig from there. X is along the area and Y across it, see ToPlan. */
	struct FStation
	{
		FVector2D Stand;
		FBox2D Part;
		bool bNearWall = false;
		bool bFarWall = false;
		/** Only take the bulk out from here. The finish comes from the next places. */
		bool bRough = false;
	};
	/** The whole area, as in ToPlan. */
	FBox2D Whole = FBox2D(ForceInit);
	/** The area's long direction, facing away from the machine. */
	FVector2D Ahead = FVector2D(1.0, 0.0);
	/** What is left of the way to the next place, and whether each part is driven backward. */
	struct FLeg
	{
		FVector2D To;
		bool bBack = false;
	};
	TArray<FLeg> Legs;
	bool bSetOff = false;
	/** The way the tracks should point, in degrees from Ahead. */
	double LegYaw = 0.0;
	TArray<FStation> Stations;
	int32 Station = 0;
	bool bArrived = false;
	TArray<FLane> Lanes;
	TArray<FKey> Keys;
	int32 Next = 0;
	/** The lane being dug. */
	int32 Current = INDEX_NONE;
	/** The first move with the bucket clear of the ground. */
	int32 Lifted = 0;
	double Time = 0.0;
	/** How long the arm has been far behind the plan. */
	double Stalled = 0.0;
	/** How long the machine has been driving to where it stands next. */
	double DriveTime = 0.0;
	int32 Buckets = 0;
	/** What was in the bucket and the truck before the last dump. */
	double BucketKg = 0.0;
	double TruckKg = 0.0;
	/** Passes since the last dump. */
	int32 Passes = 0;
	ELoading Loading = ELoading::None;
	double LoadingTime = 0.0;
	/** Coming back from the truck, not from the end of another pass. */
	bool bFromTruck = false;
	double SeenSwing = 0.0;
	/** Where this load goes, in degrees. */
	double DumpSwing = 0.0;
	FDumpSpot Spot = {};
	/** The middle of the pile, across the area. */
	double PileAcross = 0.0;
	bool bSentOff = false;
	bool bDone = false;
	FVector LastTarget = FVector::ZeroVector;
	/** How high the machine stands and how much it rises toward the bucket, as its tilt sensors would tell. Centimeters, and per centimeter. */
	double StandsUp = 0.0;
	double Rises = 0.0;
	double LastSwing = 0.0;
};
