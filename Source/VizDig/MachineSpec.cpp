#include "MachineSpec.h"

namespace
{
	/** Cubic centimeters per second. Asked is in cm/s, positive for longer. */
	double OilFor(int32 Cylinder, double Asked)
	{
		const bool bLonger = Asked > 0.0;
		// Newtons per pascal is square meters.
		const double AreaCm2 = 1.0e4 * MachineSpec::Cylinders[Cylinder].Force(1.0, bLonger);
		return FMath::Abs(Asked) * AreaCm2 * (Cylinder == 0 && !bLonger ? MachineSpec::BoomDownOil : 1.0);
	}
}

double MachineSpec::TurnPull(double LeftSpeed, double RightSpeed)
{
	const double Turning = LeftSpeed - RightSpeed;
	if (FMath::Abs(Turning) < 1.0e-3)
	{
		return 0.0;
	}
	// The usual formula for tracked vehicles: moment = grip x weight x length / 4, with the grip falling on wider turns.
	const double Radii = 0.5 * FMath::Abs((LeftSpeed + RightSpeed) / Turning);
	const double Moment = TrackGrip / (0.925 + 0.15 * Radii) * OperatingKg * 9.81 * RollerLengthM / 4.0;
	return FMath::Sign(Turning) * Moment / GaugeM;
}

double MachineSpec::OilShare(const FVector& Asked)
{
	return FMath::Min(1.0, (OilFor(0, Asked.X) + OilFor(1, Asked.Y) + OilFor(2, Asked.Z)) / PumpFlow);
}

double MachineSpec::PumpShare(const FVector& Asked, const FVector& Shares, double Swing, bool bSwingSpeedingUp)
{
	double Flow = 0.0, Watts = 0.0;
	for (int32 I = 0; I < 3; ++I)
	{
		const double Oil = OilFor(I, Asked[I]);
		Flow += Oil;
		Watts += Oil * Shares[I] * PressureMPa;
	}
	const double SwingFlow = FMath::Abs(Swing) * SwingOilPerRadian;
	// Once up to speed, the swing only has to overcome drag. Estimate.
	const double SwingWatts = SwingFlow * (bSwingSpeedingUp ? SwingPressureMPa : 0.2 * SwingPressureMPa);
	const double FlowLeft = FMath::Max(0.2 * PumpFlow, PumpFlow - SwingFlow), WattsLeft = FMath::Max(0.2 * HydraulicWatts, HydraulicWatts - SwingWatts);
	return FMath::Min3(1.0, FlowLeft / FMath::Max(Flow, 1.0), WattsLeft / FMath::Max(Watts, 1.0));
}
