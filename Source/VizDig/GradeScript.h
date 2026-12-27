#pragma once

#include "CoreMinimal.h"
#include "Excavator.h"

class ADumpTruck;
class AGradeJob;

/**
 * Digs a job's target grade by fixed rules. A long area is dug from several places, backing up in between.
 * What it can reach from one place is split into lanes, one bucket wide, fanning out from the machine.
 * Each pass goes to the lane with the most left to cut that still fits in the bucket. Like an operator, it keeps a light
 * bucket in the cut and takes another pass instead of swinging a few shavings away.
 * It only moves the levers, so the machine's speed, strength and limits apply as they do to a person.
 * It is a script, not autonomy: it uses the measured ground to choose a lane and to stop, and nothing else.
 */
class FGradeScript
{
public:
	/** Lengths are the boom, stick and bucket cylinders. */
	FExcavatorLevers Update(double Dt, const AExcavator& Machine, AGradeJob& Job, ADumpTruck* Truck, const FVector& Lengths, double Swing);
	void Reset() { *this = FGradeScript(); }

private:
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
		/** Distance in front of the machine. */
		double Near = 0.0;
		double Far = 0.0;
		/** Cells of the scanned ground, by index. */
		TArray<int32> Cells;
		/** Passes made at full depth. Each one shaves off a little more, so a lane only gets a few. */
		int32 FinalPasses = 0;
		/** Times the bucket got stuck here. After the first it only goes in teeth down, and after the second it stays away. */
		int32 TimesStuck = 0;
	};

	/** Sorts out where to stand. Far end first, so the machine backs away over ground it hasn't dug. */
	void PlanStations(const AExcavator& Machine, const AGradeJob& Job);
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

	/** A place to stand, and the part of the target to dig from there, both along the machine's forward direction in world space. */
	struct FStation
	{
		double Stand = 0.0;
		double From = 0.0;
		double To = 0.0;
	};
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
	bool bSentOff = false;
	bool bDone = false;
	FVector LastTarget = FVector::ZeroVector;
	/** How high the machine stands and how much it rises toward the bucket, as its tilt sensors would tell. Centimeters, and per centimeter. */
	double StandsUp = 0.0;
	double Rises = 0.0;
	double LastSwing = 0.0;
};
