#pragma once

#include "CoreMinimal.h"

/** The parts of one load cycle, in the order they happen. */
enum class ECyclePhase : uint8
{
	Dig,
	/** Carrying a load to the truck. */
	Swing,
	Dump,
	Return,
	/** Standing by while the truck is away. */
	Wait,
	Count
};

/** What the timer watches. All of it is measured, so it times a person, a script or a planner the same way. */
struct FCycleSample
{
	double PayloadKg = 0.0;
	/** The bucket is below ground level. */
	bool bBucketInGround = false;
	/** The operator is opening the bucket. */
	bool bDumping = false;
	bool bTruckAway = false;
};

struct FCycleRecord
{
	double Seconds[int32(ECyclePhase::Count)] = {};
	/** In the bucket when it started to dump. */
	double LoadKg = 0.0;
	/** False if the job ended before the bucket was back in the ground. */
	bool bComplete = true;

	double Total() const;
	/** Without waiting for the truck. */
	double Working() const { return Total() - Seconds[int32(ECyclePhase::Wait)]; }
};

/** Splits work into load cycles. A cycle runs from one time the bucket enters the ground to the next. */
class VIZDIG_API FCycleTimer
{
public:
	void Update(double Dt, const FCycleSample& Now);
	/** Ends the job. The last cycle counts if its load was dumped. */
	void Finish();
	void Reset() { *this = FCycleTimer(); }

	/** False until the bucket first enters the ground. */
	bool HasStarted() const { return bStarted; }
	ECyclePhase GetPhase() const { return Phase; }
	const FCycleRecord& GetCurrent() const { return Current; }
	const TArray<FCycleRecord>& GetFinished() const { return Finished; }
	/** Mean load of every finished cycle, and mean times of the complete ones. A cut-off return would make cycles look faster. */
	FCycleRecord Average() const;
	/** Since the bucket first entered the ground. */
	double GetElapsed() const { return Elapsed; }

private:
	bool bStarted = false;
	bool bDumped = false;
	ECyclePhase Phase = ECyclePhase::Dig;
	FCycleRecord Current;
	TArray<FCycleRecord> Finished;
	double Elapsed = 0.0;
};
