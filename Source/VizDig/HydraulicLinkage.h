#pragma once

#include "CoreMinimal.h"

/**
 * A cylinder that turns a joint. Points are in the machine's side plane, in centimeters, in the rest pose:
 * X is forward and Y is up. Angles are in radians from the rest pose, positive when the joint turns up.
 */
struct FHydraulicLinkage
{
	FVector2D Joint;
	FVector2D BasePin;
	FVector2D RodPin;
	double MinLength;
	double MaxLength;

	double RestLength() const { return (RodPin - BasePin).Size(); }

	/** Joint angle that puts the pins exactly Length apart. */
	double AngleAt(double Length) const
	{
		const FVector2D A = BasePin - Joint;
		const FVector2D B = RodPin - Joint;
		const double Opening = FMath::Acos(FMath::Clamp((A.SizeSquared() + B.SizeSquared() - Length * Length) / (2.0 * A.Size() * B.Size()), -1.0, 1.0));
		const double Signed = FVector2D::CrossProduct(A, B);
		const double RestOpening = FMath::Atan2(FMath::Abs(Signed), FVector2D::DotProduct(A, B));
		return FMath::Sign(Signed) * (Opening - RestOpening);
	}

	/** The other way around, within the cylinder's travel. */
	double LengthAt(double Angle) const
	{
		const FVector2D A = BasePin - Joint;
		const FVector2D B = RodPin - Joint;
		const double Signed = FVector2D::CrossProduct(A, B);
		const double Opening = FMath::Atan2(FMath::Abs(Signed), FVector2D::DotProduct(A, B)) + FMath::Sign(Signed) * Angle;
		return FMath::Clamp(FMath::Sqrt(A.SizeSquared() + B.SizeSquared() - 2.0 * A.Size() * B.Size() * FMath::Cos(Opening)), MinLength, MaxLength);
	}
};

/** Full-lever speeds of the boom, stick and bucket cylinders, in cm/s. */
struct FCylinderSpeeds
{
	FVector Longer;
	FVector Shorter;

	double At(int32 Cylinder, double Way) const { return Way > 0.0 ? Longer[Cylinder] : Shorter[Cylinder]; }
};

/** A cylinder's strength, in meters and pascals. */
struct FCylinderStrength
{
	double Bore;
	double Rod;
	int32 Count;

	/** Newtons. Retracting is weaker because the rod takes up part of the piston. */
	constexpr double Force(double Pressure, bool bExtending) const
	{
		return Count * Pressure * UE_DOUBLE_PI * 0.25 * (Bore * Bore - (bExtending ? 0.0 : Rod * Rod));
	}
};

/** Speed of a cylinder or the swing. Ramps up and down, and always slows in time to stop at the end of its travel. */
struct FMachineAxis
{
	double Speed = 0.0;

	/** Returns the new position. Lever is -1 to 1. */
	double Step(double Position, double Lever, double MaxSpeed, double Accel, double Decel, double Min, double Max, double Dt)
	{
		const double Target = Lever * MaxSpeed;
		const bool bSlowing = FMath::Abs(Target) < FMath::Abs(Speed) || Target * Speed < 0.0;
		Speed = FMath::FInterpConstantTo(Speed, Target, Dt, bSlowing ? Decel : Accel);
		const double Room = FMath::Max(0.0, Speed > 0.0 ? Max - Position : Position - Min);
		// The fastest speed this step can end at and still stop in the room left.
		const double Limit = FMath::Max(0.0, -Decel * Dt + FMath::Sqrt(FMath::Square(Decel * Dt) + 2.0 * Decel * Room));
		Speed = FMath::Clamp(Speed, -Limit, Limit);
		return FMath::Clamp(Position + Speed * Dt, Min, Max);
	}
};
