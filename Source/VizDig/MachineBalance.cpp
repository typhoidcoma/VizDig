#include "MachineBalance.h"

namespace
{
	constexpr double Gravity = 9.81;
	constexpr double SubStep = 0.001;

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

const FVector& FMachineBalance::GetTrackPoint(int32 Index)
{
	static const TArray<FVector> Points = []
	{
		using namespace MachineSpec;
		TArray<FVector> Out;
		for (int32 I = 0; I < RollersPerTrack; ++I)
		{
			for (const double Side : { -0.5, 0.5 })
			{
				Out.Add(FVector(RollerLengthM * (double(I) / (RollersPerTrack - 1) - 0.5), Side * GaugeM, 0.0));
			}
		}
		// Where the tracks curve up around the idler and the sprocket. They only touch a bank or a pile. Estimates.
		for (const double X : { 2.35, -2.35 })
		{
			for (const double Side : { -0.5, 0.5 })
			{
				Out.Add(FVector(X, Side * GaugeM, 0.3));
			}
		}
		return Out;
	}();
	return Points[Index];
}

void FMachineBalance::GetGroundPoints(const FTrackGround& Ground, const FVector2D& Location, double Yaw, FVector (&Out)[NumTrackPoints])
{
	const FVector2D Ahead(FMath::Cos(Yaw), FMath::Sin(Yaw));
	for (int32 I = 0; I < NumTrackPoints; ++I)
	{
		const FVector P = OnModel(GetTrackPoint(I));
		const FVector2D World = Location + P.X * Ahead + P.Y * FVector2D(-Ahead.Y, Ahead.X);
		Out[I] = FVector(World, Ground.Under(World, Ahead).MeanHeight() - P.Z);
	}
}

double FMachineBalance::Rest(TConstArrayView<FVector> Points, const FVector2D& Center, FVector2D& OutSlope)
{
	// It rests on three of them, with the weight between them and none of the others higher.
	constexpr double Close = 1.0e-4;
	for (int32 A = 0; A < Points.Num(); ++A)
	{
		for (int32 B = A + 1; B < Points.Num(); ++B)
		{
			for (int32 C = B + 1; C < Points.Num(); ++C)
			{
				const FVector2D U(Points[B] - Points[A]), V(Points[C] - Points[A]), W = Center - FVector2D(Points[A]);
				const double Area = U ^ V;
				if (FMath::Abs(Area) < 0.05)
				{
					continue;
				}
				const double ShareB = (W ^ V) / Area, ShareC = (U ^ W) / Area;
				if (ShareB < -Close || ShareC < -Close || ShareB + ShareC > 1.0 + Close)
				{
					continue;
				}
				const double Bz = Points[B].Z - Points[A].Z, Cz = Points[C].Z - Points[A].Z;
				const FVector2D Slope((Bz * V.Y - Cz * U.Y) / Area, (Cz * U.X - Bz * V.X) / Area);
				bool bAbove = true;
				for (int32 I = 0; I < Points.Num() && bAbove; ++I)
				{
					bAbove = Points[I].Z <= Points[A].Z + (Slope | FVector2D(Points[I] - Points[A])) + Close;
				}
				if (bAbove)
				{
					OutSlope = Slope;
					return Points[A].Z + (Slope | W);
				}
			}
		}
	}
	OutSlope = FVector2D::ZeroVector;
	return 0.0;
}

void FMachineBalance::Reset(const FVector2D& InLocation, double Yaw, TConstArrayView<FMachineWeight> Weights, const FTrackGround* Ground)
{
	*this = FMachineBalance();
	Location = FVector(InLocation, 0.0);
	Rotation = FQuat(FVector::ZAxisVector, Yaw);
	if (Ground)
	{
		// Lay it on the ground. Dropped on level, it would be buried on one side of a slope and get thrown.
		FVector Points[NumTrackPoints];
		GetGroundPoints(*Ground, InLocation, Yaw, Points);
		FVector2D Slope;
		const FVector2D Middle = InLocation + FVector2D(Rotation.RotateVector(OnModel(FVector::ZeroVector)));
		const double Height = Rest(Points, Middle, Slope);
		Location.Z = Height + (Slope | (InLocation - Middle));
		Rotation = FQuat::FindBetweenNormals(FVector::ZAxisVector, FVector(-Slope, 1.0).GetSafeNormal()) * Rotation;
	}
	for (int32 I = 0; I < 60; ++I)
	{
		Step(1.0 / 30.0, Weights, FSoilPush(), {}, FVector2D::ZeroVector, Ground);
	}
}

void FMachineBalance::Drive(const FVector& Move, double Yaw, double Dt)
{
	DriveVelocity = Move / FMath::Max(Dt, 1.0e-4);
	DriveSpin = Yaw / FMath::Max(Dt, 1.0e-4);
	const FVector2D Center(Location);
	for (FContact& Contact : Tracks)
	{
		Contact.Grip = Center + FVector2D(Move) + (Contact.Grip - Center).GetRotated(FMath::RadiansToDegrees(Yaw));
	}
	Location += Move;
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
	return Hold(Contact, At, Moving, FMath::Max(0.0, Stiffness * Depth - Damping * Moving.Z), FVector::ZAxisVector, Stiffness, Damping, Friction, OutSlip);
}

FVector FMachineBalance::Hold(FContact& Contact, const FVector& At, const FVector& Moving, double Up, const FVector& Normal, double Stiffness, double Damping, double Friction, double& OutSlip)
{
	const FVector2D Flat(At);
	if (!Contact.bGripping)
	{
		Contact.bGripping = true;
		Contact.Grip = Flat;
	}
	const double Side = 0.7 * Stiffness;
	FVector2D Along = Side * (Contact.Grip - Flat) - Damping * FVector2D(Moving);
	const double Most = Friction * Up;
	if (Along.SizeSquared() > Most * Most)
	{
		Along = Along.GetSafeNormal() * Most;
		// The grip gives way and trails behind.
		Contact.Grip = Flat + Along / Side;
		OutSlip = FMath::Max(OutSlip, FVector2D(Moving).Size());
	}
	return Up * Normal + FVector(Along, 0.0);
}

void FMachineBalance::Step(double Dt, TConstArrayView<FMachineWeight> Weights, const FSoilPush& Soil, TConstArrayView<FPressPoint> Press, const FVector2D& DriveAccel, const FTrackGround* Ground)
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

	// The ground hardly changes over one frame, so look at it once.
	FTrackPatch Patches[NumTrackPoints];
	GroundMiddle = FVector2D(Location + Rotation.RotateVector(OnModel(Center)));
	GroundHeight = 0.0;
	GroundSlope = FVector2D::ZeroVector;
	if (Ground)
	{
		const FVector2D Ahead = FVector2D(Rotation.GetAxisX()).GetSafeNormal();
		for (int32 I = 0; I < NumTrackPoints; ++I)
		{
			Patches[I] = Ground->Under(FVector2D(Location + Rotation.RotateVector(OnModel(GetTrackPoint(I)))), Ahead);
		}
		FVector Points[NumTrackPoints];
		GetGroundPoints(*Ground, FVector2D(Location), FMath::Atan2(Ahead.Y, Ahead.X), Points);
		GroundHeight = Rest(Points, GroundMiddle, GroundSlope);
	}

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

		for (int32 I = 0; I < NumTrackPoints; ++I)
		{
			const FVector Arm = Rotation.RotateVector(GetTrackPoint(I) - Center);
			const FVector At = Middle + Arm, Speed = Moving + (Spin ^ Arm);
			const double Underside = Middle.Z + Rotation.RotateVector(OnModel(GetTrackPoint(I)) - Center).Z;
			double Up = 0.0;
			for (const FTrackSpot& Spot : Patches[I].Spots)
			{
				Up += FTrackGround::Support(Spot, Spot.Height - Underside);
			}
			if (Up <= 0.0)
			{
				Tracks[I].bGripping = false;
				continue;
			}
			// Climbing out of deep contact is slowed down, so a step in the ground lifts the machine and doesn't throw it.
			constexpr double Damping = 2.4e6 / NumRollers, Climb = 0.3;
			const FVector Normal = FVector(-Patches[I].Slope, 1.0).GetSafeNormal();
			Up = FMath::Max(0.0, Up - FMath::Max(Damping, Up / Climb) * (Speed | Normal));
			const FVector F = Hold(Tracks[I], At, Speed, Up, Normal, GroundStiffness / NumRollers, Damping, TrackGrip, SlideSpeed);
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
	for (const int32 Corner : { 0, 1, NumRollers - 2, NumRollers - 1 })
	{
		const FVector At = Location + Rotation.RotateVector(OnModel(GetTrackPoint(Corner)));
		Highest = FMath::Max(Highest, At.Z - GroundHeight - (GroundSlope | (FVector2D(At) - GroundMiddle)));
	}
	return Highest;
}

double FMachineBalance::GetTilt() const
{
	return FMath::Acos(FMath::Clamp(Rotation.GetUpVector().Z, -1.0, 1.0));
}
