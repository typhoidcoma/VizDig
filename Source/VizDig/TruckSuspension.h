#pragma once

#include "CoreMinimal.h"

/**
 * The truck's body on its tires and suspension, moved by whatever the soil does to the bed. It sinks, pitches and leans; the wheels stay down.
 * Works in the truck's own frame and in meters: X sideways, Y forward, Z up from the ground. Zero is the empty truck at rest.
 */
class VIZDIG_API FTruckSuspension
{
public:
	/** Axles along the truck, and the middle of the tires across it. */
	static constexpr double Axles[3] = { 3.276, -1.091, -2.859 };
	static constexpr double Across = 0.97;
	/** Body, frame and bed above the springs. A 25-tonne hauler weighs about 23 t empty. Estimate. */
	static constexpr double BodyKg = 18500.0;

	void Reset() { *this = FTruckSuspension(); }
	/** Force and torque from the soil, with the torque about At. LoadAt is the middle of the load. Accel is the truck speeding up forward, in m/s2. */
	void Step(double Dt, double LoadKg, const FVector& LoadAt, const FVector& At, const FVector& Force, const FVector& Torque, double Accel);

	/** Moves a point of the resting body to where it is now. In centimeters, to go straight into components. */
	FTransform GetSway() const;
	/** Upward, in meters. */
	double GetHeave() const { return Heave; }
	/** Radians. X is nose up, and Y is leaning. */
	const FVector2D& GetTilt() const { return Tilt; }

private:
	/** Where the body balances, along the truck. */
	static constexpr double MiddleY = 0.2;
	double Heave = 0.0;
	double HeaveSpeed = 0.0;
	FVector2D Tilt = FVector2D::ZeroVector;
	FVector2D TiltSpeed = FVector2D::ZeroVector;
	/** The soil's push, smoothed: its upward part, and its torque about the body's middle at ground level. */
	FVector Push = FVector::ZeroVector;
};
