#include "CycleTimer.h"

namespace
{
	/** Less than this is dirt stuck in the bucket, not a load. */
	constexpr double LeastLoadKg = 150.0;
}

double FCycleRecord::Total() const
{
	double Sum = 0.0;
	for (const double S : Seconds)
	{
		Sum += S;
	}
	return Sum;
}

void FCycleTimer::Update(double Dt, const FCycleSample& Now)
{
	const auto Begin = [&]
	{
		Current = FCycleRecord();
		bDumped = false;
		Phase = ECyclePhase::Dig;
	};
	if (!bStarted)
	{
		if (!Now.bBucketInGround)
		{
			return;
		}
		bStarted = true;
		Begin();
	}
	switch (Phase)
	{
	case ECyclePhase::Dig:
		// Coming up empty is still digging.
		if (!Now.bBucketInGround && Now.PayloadKg > LeastLoadKg)
		{
			Phase = ECyclePhase::Swing;
		}
		break;
	case ECyclePhase::Swing:
		if (Now.bBucketInGround)
		{
			// Went back for more, or put it back.
			Phase = ECyclePhase::Dig;
		}
		else if (Now.bDumping || Now.PayloadKg < LeastLoadKg)
		{
			Phase = ECyclePhase::Dump;
			Current.LoadKg = Now.PayloadKg;
		}
		break;
	case ECyclePhase::Dump:
		if (Now.PayloadKg < FMath::Max(0.1 * Current.LoadKg, 50.0) || Now.bBucketInGround)
		{
			Phase = ECyclePhase::Return;
			bDumped = true;
		}
		break;
	default:
		if (Now.bBucketInGround)
		{
			Finished.Add(Current);
			Begin();
		}
		else
		{
			Phase = Now.bTruckAway ? ECyclePhase::Wait : ECyclePhase::Return;
		}
		break;
	}
	// The bucket can come up too light to count as a load. Holding it up while the truck is away is still waiting, not digging.
	const bool bWaiting = Phase == ECyclePhase::Dig && !Now.bBucketInGround && Now.bTruckAway;
	Current.Seconds[int32(bWaiting ? ECyclePhase::Wait : Phase)] += Dt;
	Elapsed += Dt;
}

void FCycleTimer::Finish()
{
	if (bStarted && bDumped)
	{
		Current.bComplete = false;
		Finished.Add(Current);
	}
	Current = FCycleRecord();
	bStarted = bDumped = false;
}

FCycleRecord FCycleTimer::Average() const
{
	FCycleRecord Out;
	int32 NumTimed = 0;
	for (const FCycleRecord& Cycle : Finished)
	{
		NumTimed += Cycle.bComplete ? 1 : 0;
	}
	// With only a cut-off cycle to go on, that is still better than nothing.
	const bool bAll = NumTimed == 0;
	for (const FCycleRecord& Cycle : Finished)
	{
		for (int32 I = 0; I < int32(ECyclePhase::Count) && (bAll || Cycle.bComplete); ++I)
		{
			Out.Seconds[I] += Cycle.Seconds[I] / (bAll ? Finished.Num() : NumTimed);
		}
		Out.LoadKg += Cycle.LoadKg / Finished.Num();
	}
	return Out;
}
