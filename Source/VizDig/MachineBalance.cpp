#include "MachineBalance.h"

#include "MachineSpec.h"

namespace
{
	constexpr double Gravity = 9.81;
	constexpr double SubStep = 0.001;
	/** The tracks are held at the middle of their end rollers. */
	const FVector TrackCorners[4] = {
		{ MachineSpec::RollerLengthM / 2, -MachineSpec::GaugeM / 2, 0 }, { MachineSpec::RollerLengthM / 2, MachineSpec::GaugeM / 2, 0 },
		{ -MachineSpec::RollerLengthM / 2, -MachineSpec::GaugeM / 2, 0 }, { -MachineSpec::RollerLengthM / 2, MachineSpec::GaugeM / 2, 0 } };

	/** A symmetric 3x3 matrix by rows. */
	struct FInertia
	{
		FVector Rows[3] = { FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector };

		void Add(double Kg, const FVector& R, double Spread)
		{
			const double Round = Kg * (R.SizeSquared() + Spread * Spread);
			for (int32 I = 0; I < 3; ++I)
			{
				Rows[I] -= Kg * R[I] * R;
				Rows[I][I] += Round;
			}
		}

		FInertia Inverse() const
		{
			FInertia Out;
			const double Scale = 1.0 / (Rows[0] | (Rows[1] ^ Rows[2]));
			Out.Rows[0] = Scale * (Rows[1] ^ Rows[2]);
			Out.Rows[1] = Scale * (Rows[2] ^ Rows[0]);
			Out.Rows[2] = Scale * (Rows[0] ^ Rows[1]);
			return Out;
		}

		FVector operator*(const FVector& V) const { return FVector(Rows[0] | V, Rows[1] | V, Rows[2] | V); }
	};
}

void FMachineBalance::Reset(const FVector2D& InLocation, double Yaw, TConstArrayView<FMachineWeight> Weights)
{
	*this = FMachineBalance();
	Location = FVector(InLocation, 0.0);
	Rotation = FQuat(FVector::ZAxisVector, Yaw);
	for (int32 I = 0; I < 60; ++I)
	{
		Step(1.0 / 30.0, Weights, FSoilPush(), {});
	}
}

void FMachineBalance::Drive(const FVector2D& Move, double Yaw, double Dt)
{
	DriveVelocity = FVector(Move, 0.0) / FMath::Max(Dt, 1.0e-4);
	DriveSpin = Yaw / FMath::Max(Dt, 1.0e-4);
	const FVector2D Center(Location);
	for (FContact& Contact : Tracks)
	{
		Contact.Grip = Center + Move + (Contact.Grip - Center).GetRotated(FMath::RadiansToDegrees(Yaw));
	}
	Location += FVector(Move, 0.0);
	Rotation = FQuat(FVector::ZAxisVector, Yaw) * Rotation;
}

FVector FMachineBalance::Push(FContact& Contact, const FVector& At, const FVector& Moving, double GroundZ, double Stiffness, double Damping, double Friction, double& OutSlip)
{
	const double Depth = GroundZ - At.Z;
	if (Depth <= 0.0)
	{
		Contact.bGripping = false;
		return FVector::ZeroVector;
	}
	const FVector2D Flat(At);
	if (!Contact.bGripping)
	{
		Contact.bGripping = true;
		Contact.Grip = Flat;
	}
	const double Up = FMath::Max(0.0, Stiffness * Depth - Damping * Moving.Z);
	const double Side = 0.7 * Stiffness;
	FVector2D Hold = Side * (Contact.Grip - Flat) - Damping * FVector2D(Moving);
	const double Most = Friction * Up;
	if (Hold.SizeSquared() > Most * Most)
	{
		Hold = Hold.GetSafeNormal() * Most;
		// The grip gives way and trails behind.
		Contact.Grip = Flat + Hold / Side;
		OutSlip = FMath::Max(OutSlip, FVector2D(Moving).Size());
	}
	return FVector(Hold, Up);
}

void FMachineBalance::Step(double Dt, TConstArrayView<FMachineWeight> Weights, const FSoilPush& Soil, TConstArrayView<FPressPoint> Press, const FVector2D& DriveAccel)
{
	using namespace MachineSpec;
	StepStart = FVector2D(Location);
	SlideSpeed = 0.0;
	PressForce = PressTorque = FVector::ZeroVector;
	TrackForce = FVector2D::ZeroVector;
	TrackTwist = 0.0;
	if (Dt <= 0.0 || Weights.IsEmpty())
	{
		return;
	}
	double Mass = 0.0;
	FVector Center = FVector::ZeroVector;
	for (const FMachineWeight& W : Weights)
	{
		Mass += W.Kg;
		Center += W.Kg * W.At;
	}
	Center /= Mass;

	// Moving parts push back on the machine as they speed up and slow down.
	FVector NowForce = FVector::ZeroVector, NowTorque = FVector::ZeroVector;
	const bool bMoving = bHasLast && LastAt.Num() == Weights.Num();
	LastAt.SetNum(Weights.Num());
	LastSpeed.SetNumZeroed(Weights.Num());
	FInertia Inertia;
	for (int32 I = 0; I < Weights.Num(); ++I)
	{
		const FMachineWeight& W = Weights[I];
		const FVector Speed = bMoving ? (W.At - LastAt[I]) / Dt : FVector::ZeroVector;
		// An arm that hits something stops at once here, which steel and oil never do.
		constexpr double Hardest = 12.0;
		const FVector Pushed = -W.Kg * ((Speed - LastSpeed[I]) / Dt).GetClampedToMaxSize(Hardest);
		NowForce += Pushed;
		NowTorque += (W.At - Center) ^ Pushed;
		LastAt[I] = W.At;
		LastSpeed[I] = Speed;
		Inertia.Add(W.Kg, Rotation.RotateVector(W.At - Center), W.Spread);
	}
	const FInertia Inverse = Inertia.Inverse();
	const double Blend = 1.0 - FMath::Exp(-Dt / 0.03);
	PartForce += Blend * (NowForce - PartForce);
	PartTorque += Blend * (NowTorque - PartTorque);

	const FVector ArmSpeed = bHasLast ? (Soil.At - LastSoilAt) / Dt : FVector::ZeroVector;
	LastSoilAt = Soil.At;
	if (PressContacts.Num() != Press.Num())
	{
		PressContacts.Init(FContact(), Press.Num());
		LastPress.Reset();
	}
	if (LastPress.Num() != Press.Num() || !bHasLast)
	{
		LastPress.Reset();
		for (const FPressPoint& P : Press) { LastPress.Add(P.At); }
	}
	bHasLast = true;

	const FVector Carried(0.0, 0.0, -Soil.PayloadKg * Gravity);
	const FVector Resisting = Soil.Force - Carried;
	const FVector Along = Resisting.GetSafeNormal();
	const int32 Steps = FMath::Max(1, FMath::CeilToInt32(Dt / SubStep));
	const double H = Dt / Steps;
	FVector Middle = Location + Rotation.RotateVector(Center);
	FVector Moving = Velocity + (Spin ^ (Middle - Location));
	const auto Driven = [&](const FVector& Arm) { return DriveVelocity + (FVector(0.0, 0.0, DriveSpin) ^ (Middle + Arm - Location)); };
	for (int32 S = 0; S < Steps; ++S)
	{
		FVector Force = FVector(0.0, 0.0, -Mass * Gravity) - Mass * FVector(DriveAccel, 0.0) + Rotation.RotateVector(PartForce);
		FVector Torque = Rotation.RotateVector(PartTorque);

		const FVector SoilArm = Rotation.RotateVector(Soil.At - Center);
		// Soil can hold the bucket but not throw it, so its push fades once the bucket backs away. Its force also arrives a few
		// frames late, and without this the machine would bounce on it.
		constexpr double Fades = 0.1;
		const double Away = (Moving + (Spin ^ SoilArm) + Driven(SoilArm) + Rotation.RotateVector(ArmSpeed)) | Along;
		const double Left = FMath::Clamp(1.0 - Away / Fades, 0.0, 1.0);
		const FVector SoilForce = Carried + Left * Resisting;
		Force += SoilForce;
		Torque += (SoilArm ^ SoilForce) + Left * Soil.Torque;

		for (int32 I = 0; I < 4; ++I)
		{
			const FVector Arm = Rotation.RotateVector(TrackCorners[I] - Center);
			const FVector F = Push(Tracks[I], Middle + Arm, Moving + (Spin ^ Arm), 0.0, GroundStiffness / 4.0, 3.0e5, TrackGrip, SlideSpeed);
			Force += F;
			Torque += Arm ^ F;
			TrackForce += FVector2D(F) / Steps;
			TrackTwist += ((Middle + Arm - Location) ^ F).Z / Steps;
		}
		const double T = double(S + 1) / Steps;
		for (int32 I = 0; I < Press.Num(); ++I)
		{
			const FVector Arm = Rotation.RotateVector(FMath::Lerp(LastPress[I], Press[I].At, T) - Center);
			const FVector Speed = Moving + (Spin ^ Arm) + Driven(Arm) + Rotation.RotateVector((Press[I].At - LastPress[I]) / Dt);
			double Unused = 0.0;
			const FVector F = Push(PressContacts[I], Middle + Arm, Speed, Press[I].GroundZ, 4.0e6, 4.0e4, 0.5, Unused);
			Force += F;
			Torque += Arm ^ F;
			PressForce += F / Steps;
			PressTorque += ((Arm - SoilArm) ^ F) / Steps;
		}

		Moving += H / Mass * Force;
		Spin += H * (Inverse * Torque);
		Middle += H * Moving;
		const double Turned = Spin.Size() * H;
		if (Turned > 1.0e-12)
		{
			Rotation = FQuat(Spin.GetSafeNormal(), Turned) * Rotation;
			Rotation.Normalize();
		}
	}
	for (int32 I = 0; I < Press.Num(); ++I)
	{
		LastPress[I] = Press[I].At;
	}
	DriveVelocity = FVector::ZeroVector;
	DriveSpin = 0.0;
	Location = Middle - Rotation.RotateVector(Center);
	Velocity = Moving - (Spin ^ (Middle - Location));
}

void FMachineBalance::StopSliding()
{
	const FVector2D Back = StepStart - FVector2D(Location);
	Location += FVector(Back, 0.0);
	Velocity.X = Velocity.Y = 0.0;
	Spin.Z = 0.0;
	for (FContact& Contact : Tracks)
	{
		Contact.Grip += Back;
	}
	SlideSpeed = 0.0;
}

double FMachineBalance::GetLift() const
{
	double Highest = 0.0;
	for (const FVector& Corner : TrackCorners)
	{
		Highest = FMath::Max(Highest, Location.Z + Rotation.RotateVector(Corner).Z);
	}
	return Highest;
}

double FMachineBalance::GetTilt() const
{
	return FMath::Acos(FMath::Clamp(Rotation.GetUpVector().Z, -1.0, 1.0));
}
