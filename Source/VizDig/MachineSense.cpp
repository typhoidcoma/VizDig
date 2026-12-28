#include "MachineSense.h"

#include "Excavator.h"

namespace
{
	/** How long the satellite error takes to wander off, and how long a jolt stays in a tilt sensor's reading. Seconds. Assumptions. */
	constexpr double PlaceSeconds = 60.0;
	constexpr double TiltSeconds = 0.3;
}

double FMachineSense::Bell()
{
	return FMath::Sqrt(-2.0 * FMath::Loge(FMath::Max(1.0e-6, 1.0 - double(Random.GetFraction())))) * FMath::Cos(UE_DOUBLE_TWO_PI * Random.GetFraction());
}

void FMachineSense::Reset(int32 Seed, const FSenseErrors& InErrors)
{
	Errors = InErrors;
	Random.Initialize(Seed);
	Place = FVector(Bell() * Errors.LevelCm, Bell() * Errors.LevelCm, Bell() * Errors.UpCm);
	Heading = Bell() * Errors.Heading;
	Swing = Bell() * Errors.Swing;
	for (int32 I = 0; I < 5; ++I)
	{
		Fixed[I] = Bell() * Errors.TiltFixed;
		Moving[I] = 0.0;
	}
}

void FMachineSense::Update(double Dt, double Speed)
{
	// Each error leans back toward zero while noise pushes it about, which keeps its size the same at any frame rate.
	const auto Wander = [&](double& Value, double Size, double Seconds)
	{
		const double Keep = FMath::Exp(-Dt / Seconds);
		Value = Keep * Value + FMath::Sqrt(1.0 - Keep * Keep) * Size * Bell();
	};
	Wander(Place.X, Errors.LevelCm, PlaceSeconds);
	Wander(Place.Y, Errors.LevelCm, PlaceSeconds);
	Wander(Place.Z, Errors.UpCm, PlaceSeconds);
	for (double& Tilt : Moving)
	{
		Wander(Tilt, Errors.TiltMoving * FMath::Clamp(Speed, 0.0, 1.0), TiltSeconds);
	}
}

FMachinePose FMachineSense::Measure(const FMachinePose& True) const
{
	const auto Off = [&](int32 I) { return FMath::DegreesToRadians(Fixed[I] + Moving[I]); };
	FMachinePose Out;
	const FQuat Lean = FQuat(FVector::XAxisVector, Off(1)) * FQuat(FVector::YAxisVector, -Off(0));
	Out.Machine = FTransform(True.Machine.GetRotation() * Lean, True.Machine.GetLocation() + Place, True.Machine.GetScale3D());
	Out.Machine.SetRotation(FQuat(FVector::ZAxisVector, FMath::DegreesToRadians(Heading)) * Out.Machine.GetRotation());
	Out.Swing = True.Swing + Swing;
	const FHydraulicLinkage* Linkages[3] = { &AExcavator::BoomLinkage, &AExcavator::StickLinkage, &AExcavator::BucketLinkage };
	// The body's lean along the arm.
	const double Facing = FMath::DegreesToRadians(True.Swing);
	double Below = FMath::Cos(Facing) * Off(0) + FMath::Sin(Facing) * Off(1);
	for (int32 I = 0; I < 3; ++I)
	{
		const double Tilt = Off(2 + I);
		Out.Lengths[I] = Linkages[I]->LengthAt(Linkages[I]->AngleAt(True.Lengths[I]) + Tilt - Below);
		Below = Tilt;
	}
	return Out;
}
