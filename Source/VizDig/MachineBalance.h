#pragma once

#include "CoreMinimal.h"

/** Part of the machine's weight. Machine space, in meters: X forward, Y right, Z up from the ground under the swing center. */
struct FMachineWeight
{
	FVector At = FVector::ZeroVector;
	double Kg = 0.0;
	/** How far the part's own weight is spread around that point, in meters. */
	double Spread = 0.0;
};

/** What the soil in and around the bucket does to the machine. World directions, newtons and meters. */
struct FSoilPush
{
	/** Machine space. */
	FVector At = FVector::ZeroVector;
	FVector Force = FVector::ZeroVector;
	FVector Torque = FVector::ZeroVector;
	/** Carried soil is part of Force too. */
	double PayloadKg = 0.0;
};

/** A corner of the bucket, in machine space, and the height of ground too hard to dig under it. Meters. */
struct FPressPoint
{
	FVector At = FVector::ZeroVector;
	double GroundZ = -1.0e6;
};

/**
 * The whole machine as one rigid body standing on its tracks. Nothing holds it down but weight, and nothing holds it in place but
 * friction, so pushing too hard with the arm lifts or drags it. Works in meters, with the ground at zero.
 */
class VIZDIG_API FMachineBalance
{
public:
	/** Stands the machine on level ground and lets it settle. */
	void Reset(const FVector2D& Location, double Yaw, TConstArrayView<FMachineWeight> Weights);
	/** The tracks drove it. Whatever tilt it has goes along. Yaw is in radians. Call before Step, with the same time. */
	void Drive(const FVector2D& Move, double Yaw, double Dt);
	/** Speeding up of the drive, in m/s2. */
	void Step(double Dt, TConstArrayView<FMachineWeight> Weights, const FSoilPush& Soil, TConstArrayView<FPressPoint> Press, const FVector2D& DriveAccel = FVector2D::ZeroVector);
	/** Undoes sideways motion in the last step, where the ground would not let the tracks go. */
	void StopSliding();

	const FVector& GetLocation() const { return Location; }
	const FQuat& GetRotation() const { return Rotation; }
	/** How far the highest corner of the tracks is off the ground. */
	double GetLift() const;
	/** Radians from level. */
	double GetTilt() const;
	/** How fast the tracks are being dragged over the ground, in m/s. */
	double GetSlideSpeed() const { return SlideSpeed; }
	/** What the ground did to the tracks over the last step: force, and torque about the upright through the swing center. */
	const FVector2D& GetTrackForce() const { return TrackForce; }
	double GetTrackTwist() const { return TrackTwist; }
	/** Force and torque from hard ground on the bucket over the last step. Torque is about where the soil pushes. */
	const FVector& GetPressForce() const { return PressForce; }
	const FVector& GetPressTorque() const { return PressTorque; }

private:
	struct FContact
	{
		FVector2D Grip = FVector2D::ZeroVector;
		bool bGripping = false;
	};
	/** Spring, damper and friction at one point. */
	static FVector Push(FContact& Contact, const FVector& At, const FVector& Velocity, double GroundZ, double Stiffness, double Damping, double Friction, double& OutSlip);

	FVector Location = FVector::ZeroVector;
	FQuat Rotation = FQuat::Identity;
	/** Of the swing center at ground level, and of the machine as a whole. */
	FVector Velocity = FVector::ZeroVector;
	FVector Spin = FVector::ZeroVector;
	FContact Tracks[4];
	TArray<FContact, TInlineAllocator<16>> PressContacts;
	TArray<FVector, TInlineAllocator<16>> LastPress;
	/** To work out how hard moving parts push back. */
	TArray<FVector, TInlineAllocator<8>> LastAt, LastSpeed;
	FVector PartForce = FVector::ZeroVector;
	FVector PartTorque = FVector::ZeroVector;
	FVector LastSoilAt = FVector::ZeroVector;
	bool bHasLast = false;
	/** How the tracks are carrying the machine, on top of Velocity and Spin. */
	FVector DriveVelocity = FVector::ZeroVector;
	double DriveSpin = 0.0;
	FVector2D TrackForce = FVector2D::ZeroVector;
	double TrackTwist = 0.0;
	FVector2D StepStart = FVector2D::ZeroVector;
	double SlideSpeed = 0.0;
	FVector PressForce = FVector::ZeroVector;
	FVector PressTorque = FVector::ZeroVector;
};
