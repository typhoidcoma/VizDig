#include "TruckSuspension.h"

void FTruckSuspension::Step(double Dt, double LoadKg, const FVector& LoadAt, const FVector& At, const FVector& Force, const FVector& Torque, double Accel)
{
	// A 23.5R25 tire gives about 9 cm under 10 t. The front also has a suspension cylinder in line. The rear beams are stiff. Newtons per meter.
	constexpr double Stiffness[3] = { 0.35e6, 0.95e6, 0.95e6 };
	/** Damping force over spring force, in seconds. About a fifth of critical: a couple of bounces. */
	constexpr double Damping = 0.03;
	constexpr double BalanceHeight = 1.5;

	const FVector Turn = Torque + FVector::CrossProduct(At - FVector(0.0, MiddleY, 0.0), Force);
	// Soil forces come a few frames late and rattle from step to step.
	Push = FMath::Lerp(FVector(Force.Z, Turn.X, Turn.Y), Push, FMath::Exp(-Dt / 0.04));

	// The load moves with the body. Leaving it out would let a late force from a load heavier than the body build on itself.
	const double Kg = BodyKg + FMath::Max(0.0, LoadKg);
	// High up in a raised bed, it makes the truck much slower to roll.
	const double Load = Kg - BodyKg, Ahead = LoadAt.Y - MiddleY;
	const double PitchInertia = Kg * FMath::Square(2.2) + Load * (FMath::Square(Ahead) + FMath::Square(LoadAt.Z));
	const double RollInertia = Kg * FMath::Square(1.1) + Load * (FMath::Square(LoadAt.X) + FMath::Square(LoadAt.Z));
	constexpr int32 Parts = 4;
	const double H = Dt / Parts;
	for (int32 Part = 0; Part < Parts; ++Part)
	{
		// Speeding up lifts the nose.
		double Up = Push.X, Pitch = Push.Y + Kg * Accel * BalanceHeight, Roll = Push.Z;
		for (int32 Axle = 0; Axle < 3; ++Axle)
		{
			for (const double X : { -Across, Across })
			{
				const double Y = Axles[Axle] - MiddleY;
				const double Rise = Heave + Tilt.X * Y - Tilt.Y * X, Speed = HeaveSpeed + TiltSpeed.X * Y - TiltSpeed.Y * X;
				const double Spring = -Stiffness[Axle] * (Rise + Damping * Speed);
				Up += Spring;
				Pitch += Spring * Y;
				Roll -= Spring * X;
			}
		}
		HeaveSpeed += Up / Kg * H;
		TiltSpeed += FVector2D(Pitch / PitchInertia, Roll / RollInertia) * H;
		Heave = FMath::Clamp(Heave + HeaveSpeed * H, -0.15, 0.1);
		// The stops.
		const double Most = FMath::DegreesToRadians(4.0);
		Tilt = FVector2D(FMath::Clamp(Tilt.X + TiltSpeed.X * H, -Most, Most), FMath::Clamp(Tilt.Y + TiltSpeed.Y * H, -Most, Most));
	}
}

FTransform FTruckSuspension::GetSway() const
{
	const FQuat Turn = FQuat::MakeFromRotationVector(FVector(Tilt.X, Tilt.Y, 0.0));
	const FVector Middle(0.0, 100.0 * MiddleY, 0.0);
	return FTransform(Turn, Middle - Turn.RotateVector(Middle) + FVector(0.0, 0.0, 100.0 * Heave));
}
