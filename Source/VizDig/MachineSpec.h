#pragma once

#include "HydraulicLinkage.h"

/**
 * The machine's numbers. Unless marked as an estimate, they are from Caterpillar's sheet for the 336 with a reach boom and
 * 2.27 m3 bucket, the class ours is modeled on. Sources are in docs/machine.md.
 */
namespace MachineSpec
{
	/** Two main pumps of 279 L/min, in cubic centimeters per second. */
	constexpr double PumpFlow = 2.0 * 279000.0 / 60.0;
	/** 232 kW at the engine. The share that reaches the oil is an estimate. */
	constexpr double HydraulicWatts = 232000.0 * 0.85;
	constexpr double PressureMPa = 35.0;
	constexpr double SwingPressureMPa = 29.4;
	constexpr double SwingTorqueKNm = 144.0;

	/**
	 * Boom, stick, bucket. Rods are estimates.
	 * The model's boom cylinders are shorter than the real ones, on shorter lever arms. A 150 mm bore becomes 166 mm so that a full
	 * stroke takes the same oil and lifts as much. The bucket's 150 mm becomes 142 mm to match its digging force, as the model
	 * has no four-bar linkage.
	 */
	constexpr FCylinderStrength Cylinders[3] = { { 0.166, 0.115, 2 }, { 0.170, 0.120, 1 }, { 0.142, 0.100, 1 } };

	/** Oil the swing motor takes for each radian of swing: torque divided by pressure, in cubic centimeters. */
	constexpr double SwingOilPerRadian = SwingTorqueKNm * 1000.0 / SwingPressureMPa;
	/** The boom comes down mostly on its own weight, with oil passed from one end of the cylinder to the other. Estimate. */
	constexpr double BoomDownOil = 0.3;

	/** Boom with its lines, pins and stick cylinder, plus half of the boom cylinders. Stick with bucket cylinder. Bucket. Kilograms. */
	constexpr double ArmKg[3] = { 3220.0 + 335.0, 1800.0, 1590.0 };
	constexpr double CounterweightKg = 7560.0;
	/** The rest of the machine above the tracks: base machine less counterweight and undercarriage. */
	constexpr double HouseKg = 25390.0 - 7560.0 - 8400.0;
	/** How far from the swing center these sit on average, in meters. Estimates from the drawing. */
	constexpr double CounterweightM = 3.0;
	constexpr double HouseM = 1.7;

	/** With the arm, bucket, fuel and operator. What isn't listed above is mostly track shoes, so it goes with the undercarriage. */
	constexpr double OperatingKg = 36600.0;
	constexpr double UndercarriageKg = OperatingKg - HouseKg - CounterweightKg - ArmKg[0] - ArmKg[1] - ArmKg[2];
	/** Track length between end rollers, and between the middles of the tracks. The 3D model's tracks are a little bigger. */
	constexpr double RollerLengthM = 4.04;
	constexpr double GaugeM = 2.59;
	/** How far behind the swing center the house balances. Set to match the sheet's lift ratings, which are 75% of the tipping load. */
	constexpr double HouseBackM = 1.2;
	/** Tracks on firm soil: sideways hold over weight, and newtons for each meter they sink. Estimates. */
	constexpr double TrackGrip = 0.7;
	constexpr double GroundStiffness = 1.0e8;

	/**
	 * How much of what the cylinders are asked for the pumps can give. Asked is in cm/s, positive for longer. Shares are how much of
	 * its strength each cylinder is using. Swing is in radians per second. It is served first.
	 */
	VIZDIG_API double PumpShare(const FVector& Asked, const FVector& Shares, double Swing, bool bSwingSpeedingUp);

	/** The most the tracks can pull, both together. */
	constexpr double DrawbarN = 295000.0;
	/** Low travel gear over high: 3.2 and 5.0 km/h on Hitachi's ZX350LC-7. Caterpillar only gives the top speed. */
	constexpr double LowGear = 0.64;
	/** High gear can pull this much less, so the motors shift down here. As a share of the strongest pull. */
	constexpr double ShiftDown = 0.45;
	constexpr double ShiftUp = 0.3;
	/**
	 * What each track must pull to turn the machine, in newtons, for these track speeds. Turning drags the tracks sideways over the
	 * ground. It takes the most when turning on the spot, and little on a wide curve. Positive turns right.
	 */
	VIZDIG_API double TurnPull(double LeftSpeed, double RightSpeed);
	/** Share of the pumps' oil the cylinders are asking for. */
	VIZDIG_API double OilShare(const FVector& Asked);

	/** Speed left at a load, given as a share of strength. Oil escapes over the relief valve near the limit, down to a stall. */
	inline double Relief(double Share)
	{
		constexpr double Opens = 0.7;
		return FMath::Clamp((1.0 - Share) / (1.0 - Opens), 0.0, 1.0);
	}
}
