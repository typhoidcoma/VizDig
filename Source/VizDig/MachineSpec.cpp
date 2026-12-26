#include "MachineSpec.h"

double MachineSpec::PumpShare(const FVector& Asked, const FVector& Shares, double Swing, bool bSwingSpeedingUp)
{
	double Flow = 0.0, Watts = 0.0;
	for (int32 I = 0; I < 3; ++I)
	{
		const bool bLonger = Asked[I] > 0.0;
		// Newtons per pascal is square meters.
		const double AreaCm2 = 1.0e4 * Cylinders[I].Force(1.0, bLonger);
		const double Oil = FMath::Abs(Asked[I]) * AreaCm2 * (I == 0 && !bLonger ? BoomDownOil : 1.0);
		Flow += Oil;
		Watts += Oil * Shares[I] * PressureMPa;
	}
	const double SwingFlow = FMath::Abs(Swing) * SwingOilPerRadian;
	// Once up to speed, the swing only has to overcome drag. Estimate.
	const double SwingWatts = SwingFlow * (bSwingSpeedingUp ? SwingPressureMPa : 0.2 * SwingPressureMPa);
	const double FlowLeft = FMath::Max(0.2 * PumpFlow, PumpFlow - SwingFlow), WattsLeft = FMath::Max(0.2 * HydraulicWatts, HydraulicWatts - SwingWatts);
	return FMath::Min3(1.0, FlowLeft / FMath::Max(Flow, 1.0), WattsLeft / FMath::Max(Watts, 1.0));
}
