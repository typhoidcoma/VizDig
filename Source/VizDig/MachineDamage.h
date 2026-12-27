#pragma once

#include "CoreMinimal.h"

enum class EMachinePart : uint8
{
	BoomCylinder,
	StickCylinder,
	BucketCylinder,
	SwingDrive,
	Frame,
	Count
};

/**
 * Wear from abusing the machine. What counts as abuse is Caterpillar's "Restricted Operation" list in the 336E operator's manual,
 * SEBU8559. The manual gives no amounts, so how much each one costs is our estimate, and wear that takes months is squeezed into one job.
 * A part breaks when its wear reaches 1.
 */
class VIZDIG_API FMachineDamage
{
public:
	/** A cylinder bursts in one second at this many times what its relief valve holds, and sooner above it. Below WearsAt the valve copes. Estimates. */
	static constexpr double BurstsAt = 1.5;
	static constexpr double WearsAt = 1.1;
	/** Wear grows no faster past this many times that range, so nothing bursts in less than about half a second. */
	static constexpr double MostOver = 1.4;
	/** Slower than these, setting the bucket or the tracks down does no harm, in m/s. */
	static constexpr double SafeTouch = 1.0;
	static constexpr double SafeDrop = 0.4;

	/** Joints are boom, stick, bucket and swing. Share is the load over what the joint's relief valve holds. */
	void Overload(int32 Joint, double Share, double Dt);
	/** A cylinder ran into its end with the lever held. Both are shares of the most it can do. */
	void EndOfStroke(int32 Joint, double Speed, double Load);
	/** The arm hit something solid, in m/s. */
	void Slam(bool bSwinging, double Speed);
	/** Swinging with the teeth in the ground. Share of the swing's strongest torque. */
	void SwingInGround(double Share, double Dt);
	/** Digging with the tracks. Share of their strongest pull. */
	void DigWithTracks(double Share, double Dt);
	/** Lifted tracks came down, in m/s. */
	void Drop(double Speed);

	void Reset() { *this = FMachineDamage(); }
	/** Lets the message about the last damage fade. */
	void Update(double Dt);

	double GetWear(EMachinePart Part) const { return Wear[int32(Part)]; }
	EMachinePart GetWorst() const;
	bool IsBroken() const { return GetWear(GetWorst()) >= 1.0; }
	/** Enough was done just now to tell the operator. */
	bool IsHurting() const { return Recent > 0.004; }
	/** What did the last damage. */
	const TCHAR* GetCause() const { return Cause; }
	static const TCHAR* GetName(EMachinePart Part);
	/** For the report, as in "You blew the boom cylinder". */
	static const TCHAR* GetFailure(EMachinePart Part);

private:
	void Add(EMachinePart Part, double Amount, const TCHAR* Why);

	double Wear[int32(EMachinePart::Count)] = {};
	double Recent = 0.0;
	const TCHAR* Cause = TEXT("");
};
