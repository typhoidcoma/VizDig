#pragma once

#include "CoreMinimal.h"
#include "Excavator.h"

class ADumpTruck;
class AGradeJob;

/**
 * Digs a job's target grade from a fixed plan: level passes, each a little deeper, then clean-up passes at full depth.
 * It only moves the levers, so the machine's speed, strength and limits apply as they do to a person.
 * It is a script, not autonomy. The one thing it reacts to is the job's score, to decide when to stop.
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

	void PlanBucket(const AExcavator& Machine, const AGradeJob& Job, const FVector& Lengths, double Swing);

	TArray<FKey> Keys;
	int32 Next = 0;
	double Time = 0.0;
	int32 Buckets = 0;
	bool bDone = false;
	FVector LastTarget = FVector::ZeroVector;
	double LastSwing = 0.0;
};
