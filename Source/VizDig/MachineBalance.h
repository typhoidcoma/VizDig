#pragma once

#include "CoreMinimal.h"
#include "MachineSpec.h"
#include "TrackGround.h"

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
 * friction, so pushing too hard with the arm lifts or drags it. Works in meters, with the pad at zero.
 */
class VIZDIG_API FMachineBalance
{
public:
	/** Where the tracks can touch the ground, in machine space: each roller, then the raised front and back of each track. */
	static constexpr int32 NumRollers = 2 * MachineSpec::RollersPerTrack;
	static constexpr int32 NumTrackPoints = NumRollers + 4;
	static const FVector& GetTrackPoint(int32 Index);
	/**
	 * The same place on the 3D model, whose tracks are bigger. It decides which ground a point stands on, so the machine follows the
	 * ground you see under it. The force acts at the real spot, which keeps its balance true.
	 */
	static FVector OnModel(const FVector& TrackPoint) { return FVector(TrackPoint.X - MachineSpec::ModelTrackBackM, TrackPoint.Y * MachineSpec::ModelTrackM / (0.5 * MachineSpec::GaugeM), TrackPoint.Z); }
	/** Stands the machine on the ground and lets it settle. Without any Ground it is level and hard. */
	void Reset(const FVector2D& Location, double Yaw, TConstArrayView<FMachineWeight> Weights, const FTrackGround* Ground = nullptr);
	/** The tracks drove it. Whatever tilt it has goes along. Yaw is in radians. Call before Step, with the same time. */
	void Drive(const FVector& Move, double Yaw, double Dt);
	/** Speeding up of the drive, in m/s2. */
	void Step(double Dt, TConstArrayView<FMachineWeight> Weights, const FSoilPush& Soil, TConstArrayView<FPressPoint> Press, const FVector2D& DriveAccel = FVector2D::ZeroVector, const FTrackGround* Ground = nullptr);
	/** Undoes sideways motion in the last step, where the ground would not let the tracks go. */
	void StopSliding();

	const FVector& GetLocation() const { return Location; }
	const FQuat& GetRotation() const { return Rotation; }
	/** How far the highest end roller is above where it would be if the machine just stood there. */
	double GetLift() const;
	/** Rise over run along world X and Y of the ground as a machine standing on it would lie. */
	const FVector2D& GetGroundSlope() const { return GroundSlope; }
	/**
	 * How a stiff frame comes to rest on these points: the lowest plane above all of them, with the weight at Center.
	 * Returns its height there and its slope.
	 */
	static double Rest(TConstArrayView<FVector> Points, const FVector2D& Center, FVector2D& OutSlope);
	/** Points for Rest: where the ground would touch each track point of a level machine. */
	static void GetGroundPoints(const FTrackGround& Ground, const FVector2D& Location, double Yaw, FVector (&Out)[NumTrackPoints]);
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
	/** The same with the push already known, and Normal away from the ground. */
	static FVector Hold(FContact& Contact, const FVector& At, const FVector& Velocity, double Up, const FVector& Normal, double Stiffness, double Damping, double Friction, double& OutSlip);

	FVector Location = FVector::ZeroVector;
	FQuat Rotation = FQuat::Identity;
	/** Of the swing center at ground level, and of the machine as a whole. */
	FVector Velocity = FVector::ZeroVector;
	FVector Spin = FVector::ZeroVector;
	FContact Tracks[NumTrackPoints];
	/** The plane the ground would hold the machine on: height at its middle, and slope. */
	double GroundHeight = 0.0;
	FVector2D GroundMiddle = FVector2D::ZeroVector;
	FVector2D GroundSlope = FVector2D::ZeroVector;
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
