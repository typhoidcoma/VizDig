#pragma once

#include "CoreMinimal.h"
#include "MachineDamage.h"

/**
 * What an operator would feel through the seat and the levers, for the controller's two motors, each from 0 to 1.
 * It comes from the same loads that stall and break the machine, so it builds up before anything is harmed. The amounts are chosen by feel.
 */
struct FMachineFeel
{
	/** Low and heavy: iron under load. */
	double Rumble = 0.0;
	/** High and sharp: oil forced over a relief valve. */
	double Buzz = 0.0;

	/** The first load that can be felt on a cylinder, as a share of what its line relief valve holds. */
	static constexpr double HeldFrom = 0.55;

	/**
	 * Effort is the hardest-working joint's load as a share of what it can push, where 1 is a stall. Held is the worst cylinder's load
	 * as a share of what its line relief valve holds. Dig is how hard the teeth work through dirt, and Knock how hard something just hit, both from 0 to 1.
	 * Lift is how far the arm has raised the tracks, in meters.
	 */
	static FMachineFeel From(double Effort, double Held, double Dig, double Knock, double Lift)
	{
		const auto Rise = [](double From, double To, double X) { return FMath::Clamp((X - From) / (To - From), 0.0, 1.0); };
		const double Near = Rise(HeldFrom, FMachineDamage::WearsAt, Held), Past = Rise(FMachineDamage::WearsAt, FMachineDamage::BurstsAt, Held);
		// The seat tips as soon as the tracks leave the ground, long before the load is dangerous.
		const double Tipped = Lift > 0.02 ? 0.25 + 0.25 * Rise(0.02, 0.4, Lift) : 0.0;
		FMachineFeel Out;
		Out.Rumble = FMath::Max(FMath::Max3(0.12 * FMath::Min(1.0, Dig) + 0.23 * Rise(0.5, 1.0, Effort), 0.6 * Near + 0.4 * Past, FMath::Min(1.0, Knock)), Tipped);
		Out.Buzz = FMath::Max(0.25 * Rise(0.75, 1.0, Effort), Held > FMachineDamage::WearsAt ? 0.6 + 0.4 * Past : 0.4 * Near * Near);
		return Out;
	}
};
