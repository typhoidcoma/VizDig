#pragma once

#include "CoreMinimal.h"
#include "Excavator.h"

class ADumpTruck;
class AGradeJob;

/**
 * Digs a job's target grade by fixed rules. A long area is dug from several places, backing up in between.
 * What it can reach from one place is split into lanes, one bucket wide, fanning out from the machine.
 * Each bucket goes to the lane with the most left to cut, for one level pass a little deeper than the lane is now.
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
	struct FKey
	{
		double Seconds;
		/** Cylinder lengths at the end of the move. */
		FVector Lengths;
		double Swing;
		/** For a move that keeps the bucket on a straight line: the teeth's distance from the machine, the height of the bucket's lowest point, and pitch in degrees. */
		bool bStraight;
		FVector Line;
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
		/** The bucket got stuck here, so leave it alone. */
		bool bBlocked = false;
	};

	/** Sorts out where to stand. Far end first, so the machine backs away over ground it hasn't dug. */
	void PlanStations(const AExcavator& Machine, const AGradeJob& Job);
	void PlanLanes(const AExcavator& Machine, const AGradeJob& Job);
	/** Returns false if there is nothing left worth a bucket. */
	bool PlanBucket(const AExcavator& Machine, const AGradeJob& Job, const FVector& Lengths, double Swing);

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
	bool bDone = false;
	FVector LastTarget = FVector::ZeroVector;
	double LastSwing = 0.0;
};
