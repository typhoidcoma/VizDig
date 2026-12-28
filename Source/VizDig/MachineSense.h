#pragma once

#include "CoreMinimal.h"

/** Where the machine stands and how its arm is held. */
struct FMachinePose
{
	FTransform Machine = FTransform::Identity;
	/** Boom, stick and bucket cylinders, in centimeters. */
	FVector Lengths = FVector::ZeroVector;
	/** Degrees. */
	double Swing = 0.0;
};

/** One standard deviation of each sensor's error. Sources are in docs/provenance.md. */
struct FSenseErrors
{
	/** Satellite positioning with a base station, in centimeters. */
	double LevelCm = 0.8;
	double UpCm = 1.5;
	/** Tilt sensors on the body, boom, stick and bucket, in degrees: a fixed part, and a part that comes with motion. */
	double TiltFixed = 0.05;
	double TiltMoving = 0.1;
	/** From two antennas on the machine, and from the swing's own sensor, in degrees. Assumptions, without a source. */
	double Heading = 0.1;
	double Swing = 0.1;

	static FSenseErrors None() { return { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 }; }
};

/**
 * What the machine's own sensors make of its pose. Positioning says where it stands, tilt sensors how each part leans, and the swing has its own.
 * Every error comes from the seed, so the same run gives the same errors.
 */
class VIZDIG_API FMachineSense
{
public:
	void Reset(int32 Seed, const FSenseErrors& InErrors = FSenseErrors());
	/** Moves the errors on. Speed is how fast the arm is moving, as a share of full speed. */
	void Update(double Dt, double Speed);
	FMachinePose Measure(const FMachinePose& True) const;

private:
	double Bell();

	FSenseErrors Errors = FSenseErrors::None();
	FRandomStream Random;
	/** In centimeters. Drifts slowly, as satellite positions do. */
	FVector Place = FVector::ZeroVector;
	double Heading = 0.0;
	double Swing = 0.0;
	/** Body nose, body side, boom, stick, bucket. Each leans against level ground, so a joint is off by the difference of two. Degrees. */
	double Fixed[5] = {};
	double Moving[5] = {};
};
