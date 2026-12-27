#include "DumpTruck.h"
#include "Excavator.h"
#include "MachineFeel.h"
#include "MachineBalance.h"
#include "MachineSpec.h"
#include "SoilBucket.h"
#include "SoilSimulation.h"

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigLinkageTest, "VizDig.Machine.CylindersFitFullTravel", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FVizDigLinkageTest::RunTest(const FString& Parameters)
{
	const FHydraulicLinkage* Linkages[] = { &AExcavator::BoomLinkage, &AExcavator::StickLinkage, &AExcavator::BucketLinkage };
	const TCHAR* Names[] = { TEXT("boom"), TEXT("stick"), TEXT("bucket") };
	// The resting bucket hangs 35 cm up, and lowering the boom must bring it down.
	const double Rest = AExcavator::LowestPoint(AExcavator::BoomLinkage.RestLength(), AExcavator::StickLinkage.RestLength(), AExcavator::BucketLinkage.RestLength());
	TestNearlyEqual(TEXT("Resting bucket height"), Rest, 35.3, 1.0);
	TestTrue(TEXT("Lowering the boom lowers the bucket"), AExcavator::LowestPoint(AExcavator::BoomLinkage.RestLength() - 5.0, AExcavator::StickLinkage.RestLength(), AExcavator::BucketLinkage.RestLength()) < Rest);
	for (int32 I = 0; I < 3; ++I)
	{
		const FHydraulicLinkage& L = *Linkages[I];
		TestNearlyEqual(FString::Printf(TEXT("%s rests at zero"), Names[I]), L.AngleAt(L.RestLength()), 0.0, 1.0e-6);
		TestTrue(FString::Printf(TEXT("%s rest is inside its travel"), Names[I]), L.RestLength() > L.MinLength && L.RestLength() < L.MaxLength);
		// Fully out, the rod must still be in the barrel. Fully in, it must not come out of the base.
		TestTrue(FString::Printf(TEXT("%s rod stays in the barrel"), Names[I]), AExcavator::BarrelReach[I] + AExcavator::RodReach[I] - L.MaxLength >= 10.0);
		TestTrue(FString::Printf(TEXT("%s rod clears the base"), Names[I]), L.MinLength > AExcavator::RodReach[I] && L.MinLength > AExcavator::BarrelReach[I]);

		double Previous = 0.0, Largest = 0.0, PinError = 0.0;
		const double Direction = FMath::Sign(L.AngleAt(L.MaxLength) - L.AngleAt(L.MinLength));
		for (int32 S = 0; S <= 1000; ++S)
		{
			const double Length = FMath::Lerp(L.MinLength, L.MaxLength, S / 1000.0);
			const double Angle = L.AngleAt(Length);
			const FVector2D Rod = L.Joint + (L.RodPin - L.Joint).GetRotated(FMath::RadiansToDegrees(Angle));
			PinError = FMath::Max(PinError, FMath::Abs((Rod - L.BasePin).Size() - Length));
			if (S > 0)
			{
				TestTrue(TEXT("Joint always turns the same way"), (Angle - Previous) * Direction > 0.0);
				Largest = FMath::Max(Largest, FMath::Abs(Angle - Previous) / ((L.MaxLength - L.MinLength) / 1000.0));
			}
			Previous = Angle;
		}
		TestTrue(TEXT("Pins stay the cylinder's length apart"), PinError < 1.0e-6);
		AddInfo(FString::Printf(TEXT("MACHINE %s min_deg=%.1f max_deg=%.1f peak_deg_per_cm=%.2f pin_error_cm=%.1e"), Names[I],
			FMath::RadiansToDegrees(L.AngleAt(L.MinLength)), FMath::RadiansToDegrees(L.AngleAt(L.MaxLength)), FMath::RadiansToDegrees(Largest), PinError));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigTeethTest, "VizDig.Machine.TeethGoWhereAsked", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FVizDigTeethTest::RunTest(const FString& Parameters)
{
	int32 NumSolved = 0;
	for (double Reach = 430.0; Reach <= 740.0; Reach += 10.0)
	{
		for (double Depth = 0.0; Depth <= 60.0; Depth += 10.0)
		{
			FVector L;
			if (!AExcavator::SolveTeeth(Reach, -Depth, 8.0, L))
			{
				AddError(FString::Printf(TEXT("No level pass at %.0f cm out, %.0f cm deep"), Reach, Depth));
				continue;
			}
			++NumSolved;
			// With the teeth down 8 degrees, they are the lowest part of the machine.
			TestNearlyEqual(FString::Printf(TEXT("Lowest point %.0f cm out"), Reach), AExcavator::LowestPoint(L.X, L.Y, L.Z), -Depth, 0.5);
		}
	}
	TestEqual(TEXT("Points checked"), NumSolved, 32 * 7);
	FVector Unused;
	TestFalse(TEXT("Out of reach"), AExcavator::SolveTeeth(1500.0, 0.0, 8.0, Unused));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigAssistTest, "VizDig.Machine.AssistHoldsGrade", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FVizDigAssistTest::RunTest(const FString& Parameters)
{
	const FHydraulicLinkage* Linkages[] = { &AExcavator::BoomLinkage, &AExcavator::StickLinkage, &AExcavator::BucketLinkage };
	const FCylinderSpeeds Speeds = GetDefault<AExcavator>()->GetSpeeds();
	constexpr double Grade = -30.0;
	for (const double Dt : { 1.0 / 60.0, 1.0 / 30.0 })
	{
		FVector L;
		TestTrue(TEXT("Starts above the far end"), AExcavator::SolveTeeth(720.0, 40.0, 20.0, L));
		FMachineAxis Axes[3];
		double Lowest = 1.0e9, WorstPull = 0.0, WorstTilt = 0.0;
		TOptional<double> HoldTilt;
		const auto Run = [&](const FExcavatorLevers& Wanted, double Seconds, double MeasureAfter)
		{
			for (double T = 0.0; T < Seconds; T += Dt)
			{
				const FExcavatorLevers Out = AExcavator::AssistLevers(Wanted, L, FVector(Axes[0].Speed, Axes[1].Speed, Axes[2].Speed), Speeds, AExcavator::LowestPoint(L.X, L.Y, L.Z) - Grade, HoldTilt);
				const double Levers[3] = { Out.BoomUp, -Out.StickOut, Out.BucketCurl };
				for (int32 I = 0; I < 3; ++I)
				{
					const double Full = Speeds.At(I, Levers[I]);
					L[I] = Axes[I].Step(L[I], Levers[I], Full, Full / 0.4, Full / 0.25, Linkages[I]->MinLength, Linkages[I]->MaxLength, Dt);
				}
				const double Above = AExcavator::LowestPoint(L.X, L.Y, L.Z) - Grade;
				Lowest = FMath::Min(Lowest, Above);
				WorstTilt = HoldTilt && T < 2.0 ? FMath::Max(WorstTilt, FMath::RadiansToDegrees(FMath::Abs(AExcavator::BucketTilt(L) - *HoldTilt))) : WorstTilt;
				WorstPull = T > MeasureAfter ? FMath::Max(WorstPull, FMath::Abs(Above)) : WorstPull;
			}
		};
		// Hold the boom down hard, then only pull the stick.
		FExcavatorLevers Levers;
		Levers.BoomUp = -1.0;
		Run(Levers, 3.0, 2.0);
		const double Deepest = Lowest;
		Levers.BoomUp = 0.0;
		Levers.StickOut = -1.0;
		HoldTilt = AExcavator::BucketTilt(L);
		Run(Levers, 3.5, 0.5);
		TestTrue(TEXT("Still lets the stick come all the way in"), L.Y > 390.0);
		AddInfo(FString::Printf(TEXT("MACHINE assist dt=%.3f boom_down_lowest_cm=%.2f pull_worst_cm=%.2f lowest_cm=%.2f tilt_worst_deg=%.2f bucket_cm=%.1f"), Dt, Deepest, WorstPull, Lowest, WorstTilt, L.Z));
		TestTrue(TEXT("The bucket keeps its angle"), WorstTilt < 3.0);
		TestTrue(TEXT("Boom held down doesn't cut below grade"), Deepest > -1.0);
		TestTrue(TEXT("Pulling the stick alone stays inside the job's 3 cm tolerance"), WorstPull < 2.5);
		TestTrue(TEXT("Never cuts deeper than the tolerance"), Lowest > -2.5);
	}
	// Out of the way when it isn't needed.
	FExcavatorLevers Up;
	Up.BoomUp = 0.7;
	FVector L;
	AExcavator::SolveTeeth(600.0, 40.0, 10.0, L);
	TestEqual(TEXT("Raising the boom is untouched"), AExcavator::AssistLevers(Up, L, FVector::ZeroVector, Speeds, 70.0).BoomUp, 0.7);
	TestEqual(TEXT("Does nothing by itself"), AExcavator::AssistLevers(FExcavatorLevers(), L, FVector::ZeroVector, Speeds, -10.0).BoomUp, 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigLoadTest, "VizDig.Machine.SoilLoadReachesCylinders", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FVizDigLoadTest::RunTest(const FString& Parameters)
{
	// Hang 10 kN from the resting bucket and check each cylinder by moments about its joint.
	const FHydraulicLinkage* Linkages[] = { &AExcavator::BoomLinkage, &AExcavator::StickLinkage, &AExcavator::BucketLinkage };
	const FVector2D Hook(FSoilBucketShape::ExcavatorOriginCm());
	const FVector2D Weight(0.0, -10000.0);
	const FVector Loads = AExcavator::CylinderLoads(Linkages[0]->RestLength(), Linkages[1]->RestLength(), Linkages[2]->RestLength(), Weight, 0.0);
	for (int32 I = 0; I < 3; ++I)
	{
		const FHydraulicLinkage& L = *Linkages[I];
		const double WeightMoment = FVector2D::CrossProduct(Hook - L.Joint, Weight);
		const double PushMoment = FVector2D::CrossProduct(L.RodPin - L.Joint, (L.RodPin - L.BasePin).GetSafeNormal());
		TestNearlyEqual(TEXT("Cylinder load balances the weight"), Loads[I], WeightMoment / PushMoment, 5.0);
		AddInfo(FString::Printf(TEXT("MACHINE load joint=%d newtons=%.0f by_moments=%.0f"), I, Loads[I], WeightMoment / PushMoment));
	}
	TestTrue(TEXT("Weight in the bucket resists raising the boom"), Loads.X < 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSpecTest, "VizDig.Machine.MatchesPublishedFigures", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FVizDigSpecTest::RunTest(const FString& Parameters)
{
	using namespace MachineSpec;
	const FHydraulicLinkage* Linkages[] = { &AExcavator::BoomLinkage, &AExcavator::StickLinkage, &AExcavator::BucketLinkage };
	const FCylinderSpeeds Speeds = GetDefault<AExcavator>()->GetSpeeds();
	// Digging force: the most a cylinder can push at the teeth, square to a line from the joint.
	const FVector2D Teeth(364, -224);
	double Dig[3] = {};
	for (int32 I = 1; I < 3; ++I)
	{
		const FHydraulicLinkage& L = *Linkages[I];
		for (double Length = L.MinLength + 1.0; Length < L.MaxLength; Length += 1.0)
		{
			const double Arm = 0.02 / FMath::Abs(L.AngleAt(Length + 0.01) - L.AngleAt(Length - 0.01));
			Dig[I] = FMath::Max(Dig[I], Cylinders[I].Force(PressureMPa * 1.0e6, true) * Arm / (Teeth - L.Joint).Size() / 1000.0);
		}
	}
	TestNearlyEqual(TEXT("Bucket digging force, kN (sheet: 210)"), Dig[2], 210.0, 10.0);
	TestTrue(TEXT("Stick digging force, kN (sheet: 144 to 185 by stick length)"), Dig[1] > 144.0 && Dig[1] < 185.0);

	// Turning on the spot is hard work, but within what the tracks can pull. A wide curve is easy.
	const auto TurnShare = [](double Left, double Right) { return TurnPull(Left, Right) / (0.5 * DrawbarN); };
	TestTrue(TEXT("Turning on the spot shifts to low gear without stalling"), TurnShare(1.0, -1.0) > ShiftDown && Relief(TurnShare(1.0, -1.0)) > 0.9);
	TestTrue(TEXT("So does pivoting on one track"), TurnShare(1.0, 0.0) > ShiftDown && Relief(TurnShare(1.0, 0.0)) > 0.9);
	TestTrue(TEXT("Wide curves take less"), TurnShare(1.0, 0.9) < TurnShare(1.0, 0.0));
	TestEqual(TEXT("Straight ahead takes none"), TurnShare(1.0, 1.0), 0.0);
	TestNearlyEqual(TEXT("Turning left is the same the other way"), TurnShare(-1.0, 1.0), -TurnShare(1.0, -1.0), 1.0e-9);

	// No lever asks for more oil than the pumps have.
	const auto Alone = [&](int32 I, double Way)
	{
		FVector Asked = FVector::ZeroVector;
		Asked[I] = Way * Speeds.At(I, Way);
		return PumpShare(Asked, FVector::ZeroVector, 0.0, false);
	};
	for (int32 I = 0; I < 3; ++I)
	{
		TestTrue(TEXT("Pumps can run each cylinder flat out alone"), FMath::Min(Alone(I, 1.0), Alone(I, -1.0)) > 0.99);
	}
	const FVector All(Speeds.Longer);
	const double Together = PumpShare(All, FVector::ZeroVector, 0.0, false);
	TestTrue(TEXT("Everything at once is much slower"), Together < 0.5);
	TestTrue(TEXT("Heavy loads slow it further"), PumpShare(FVector(All.X, 0, 0), FVector(0.9, 0, 0), 0.0, false) < 0.7);

	// Ground to full height, against a shop manual's 3.3 to 4.1 s for a machine this size.
	const FHydraulicLinkage& B = AExcavator::BoomLinkage;
	FVector Reach;
	TestTrue(TEXT("Arm reaches 7.4 m at ground level"), AExcavator::SolveTeeth(740.0, 0.0, 8.0, Reach));
	const double RaiseSeconds = (B.MaxLength - Reach.X) / Speeds.Longer.X + 0.3;
	TestTrue(TEXT("Time to raise the boom, s"), RaiseSeconds > 2.8 && RaiseSeconds < 4.3);
	const double CurlSeconds = (Linkages[2]->MaxLength - Linkages[2]->MinLength) / Speeds.Longer.Z + 0.3;
	TestTrue(TEXT("Time to curl the bucket, s (shop manual: 2.9 to 3.5)"), CurlSeconds > 2.9 && CurlSeconds < 3.5);

	const FVector Weight = AExcavator::WeightLoads(Reach.X, Reach.Y, Reach.Z);
	const double Held = -Weight.X / Cylinders[0].Force(PressureMPa * 1.0e6, true);
	TestTrue(TEXT("Holding up the empty arm takes a fair part of the boom's strength"), Held > 0.1 && Held < 0.45);
	const auto Accel = [&](const FVector& L, double Kg) { return FMath::RadiansToDegrees(SwingTorqueKNm * 1000.0 / AExcavator::SwingInertia(L.X, L.Y, L.Z, Kg)); };
	const FVector Tucked(347, 385, 326);
	TestTrue(TEXT("Swings more slowly reaching out with a load"), Accel(Reach, 2500.0) < 0.75 * Accel(Tucked, 0.0));
	AddInfo(FString::Printf(TEXT("MACHINE spec bucket_kN=%.0f stick_kN=%.0f all_levers=%.2f boom_up_s=%.2f curl_s=%.2f arm_weight_share=%.2f swing_accel_tucked=%.1f swing_accel_out_loaded=%.1f"),
		Dig[2], Dig[1], Together, RaiseSeconds, CurlSeconds, Held, Accel(Tucked, 0.0), Accel(Reach, 2500.0)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigBalanceTest, "VizDig.Machine.TipsAndSlides", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FVizDigBalanceTest::RunTest(const FString& Parameters)
{
	constexpr double Dt = 1.0 / 60.0;
	FVector Reach;
	TestTrue(TEXT("Arm reaches 7.4 m at ground level"), AExcavator::SolveTeeth(740.0, 0.0, 8.0, Reach));
	const auto Weights = [&](double Swing)
	{
		TStaticArray<FMachineWeight, 6> Out;
		FMachineWeight W[6];
		AExcavator::PlaceWeights(Reach.X, Reach.Y, Reach.Z, Swing, W);
		for (int32 I = 0; I < 6; ++I) { Out[I] = W[I]; }
		return Out;
	};
	const auto Run = [&](FMachineBalance& Body, double Swing, const FSoilPush& Soil, double Seconds)
	{
		for (double T = 0.0; T < Seconds && Body.GetTilt() < 0.2; T += Dt) { Body.Step(Dt, Weights(Swing), Soil, {}); }
	};
	double Mass = 0.0;
	for (const FMachineWeight& W : Weights(0.0)) { Mass += W.Kg; }
	TestNearlyEqual(TEXT("Weighs what the sheet says"), Mass, MachineSpec::OperatingKg, 1.0);

	// Standing still, it stays put.
	FMachineBalance Rest;
	Rest.Reset(FVector2D(2.8, 0.0), 0.3, Weights(0.0));
	const FVector Before = Rest.GetLocation();
	Run(Rest, 0.0, FSoilPush(), 10.0);
	TestTrue(TEXT("Stays put at rest"), FVector::Dist(Before, Rest.GetLocation()) < 1.0e-4);
	TestTrue(TEXT("Stands level"), Rest.GetTilt() < 0.002 && FMath::Abs(Rest.GetLocation().Z) < 0.01);

	// Hang a weight until it tips. The sheet's lift ratings are 75% of that, for a machine without its bucket.
	const auto TipKg = [&](double Swing, double Radius)
	{
		double Low = 0.0, High = 40000.0;
		TStaticArray<FMachineWeight, 6> Bare = Weights(Swing);
		Bare[5].Kg = 1.0;
		while (High - Low > 50.0)
		{
			const double Kg = 0.5 * (Low + High);
			FMachineBalance Body;
			Body.Reset(FVector2D::ZeroVector, 0.0, Bare);
			FSoilPush Load;
			Load.At = FRotator(0.0, Swing, 0.0).RotateVector(FVector(Radius, 0.0, 0.5));
			Load.PayloadKg = Kg;
			Load.Force = FVector(0.0, 0.0, -9.81 * Kg);
			// Slowly, so it isn't dropped on.
			for (double T = 0.0; T < 6.0 && Body.GetTilt() < 0.1; T += Dt)
			{
				FSoilPush Now = Load;
				const double Share = FMath::Min(1.0, T / 2.0);
				Now.PayloadKg *= Share;
				Now.Force *= Share;
				Body.Step(Dt, Bare, Now, {});
			}
			(Body.GetTilt() < 0.1 ? Low : High) = Kg;
		}
		return Low;
	};
	const double Side6 = 0.75 * TipKg(90.0, 6.0), Side75 = 0.75 * TipKg(90.0, 7.5), Front75 = 0.75 * TipKg(0.0, 7.5);
	AddInfo(FString::Printf(TEXT("MACHINE stop rated_kg side_6.0m=%.0f side_7.5m=%.0f front_7.5m=%.0f"), Side6, Side75, Front75));
	TestNearlyEqual(TEXT("Rated lift over the side at 6 m, kg (sheet: 9150 to 9850)"), Side6, 9500.0, 950.0);
	TestNearlyEqual(TEXT("Rated lift over the side at 7.5 m, kg (sheet: 6750 to 7850)"), Side75, 7000.0, 850.0);
	TestNearlyEqual(TEXT("Rated lift over the front at 7.5 m, kg (sheet: 10750 to 10950)"), Front75, 10850.0, 1100.0);

	// Drag it by the bucket.
	const auto Drag = [&](double KN, double LiftKN)
	{
		FMachineBalance Body;
		Body.Reset(FVector2D::ZeroVector, 0.0, Weights(0.0));
		FSoilPush Soil;
		Soil.At = FVector(7.0, 0.0, 0.0);
		Soil.Force = FVector(KN, 0.0, LiftKN) * 1000.0;
		// Pulling the stick in, so the bucket keeps pushing into the soil.
		for (double T = 0.0; T < 1.0; T += Dt)
		{
			Soil.At.X -= 0.5 * Dt;
			Body.Step(Dt, Weights(0.0), Soil, {});
		}
		return Body.GetLocation().X;
	};
	TestTrue(TEXT("The strongest stick pull doesn't drag it"), Drag(165.0, 0.0) < 0.02);
	TestTrue(TEXT("More than its grip does"), Drag(300.0, 0.0) > 0.02);

	// Drive forward at 0.5 m/s with the soil pushing back on the bucket.
	const auto Push = [&](double KN)
	{
		FMachineBalance Body;
		Body.Reset(FVector2D::ZeroVector, 0.0, Weights(0.0));
		FSoilPush Soil;
		Soil.At = FVector(6.0, 0.0, 0.0);
		Soil.Force = FVector(-KN, 0.0, 0.0) * 1000.0;
		for (double T = 0.0; T < 2.0; T += Dt)
		{
			Body.Drive(FVector(0.5 * Dt, 0.0, 0.0), 0.0, Dt);
			Body.Step(Dt, Weights(0.0), Soil, {});
		}
		AddInfo(FString::Printf(TEXT("MACHINE stop push kN=%.0f moved_m=%.2f track_kN=%.0f"), KN, Body.GetLocation().X, Body.GetTrackForce().X / 1000.0));
		return Body.GetLocation().X;
	};
	TestTrue(TEXT("The tracks push a load they can grip against"), Push(150.0) > 0.95);
	TestTrue(TEXT("Past their grip they spin"), Push(400.0) < 0.25);

	// Press the bucket onto hard ground by lowering the boom.
	FMachineBalance Jack;
	Jack.Reset(FVector2D::ZeroVector, 0.0, Weights(0.0));
	double Pressed = 0.0, HighestLift = 0.0, Bounce = 0.0;
	for (double T = 0.0; T < 6.0; T += Dt)
	{
		const double Down = FMath::Clamp(0.25 * (T - 0.5), 0.0, 0.5);
		FPressPoint Points[2];
		for (int32 I = 0; I < 2; ++I)
		{
			Points[I].At = FVector(7.4, I ? 0.8 : -0.8, 0.02 - Down);
			Points[I].GroundZ = 0.0;
		}
		FSoilPush None;
		None.At = Points[0].At;
		Jack.Step(Dt, Weights(0.0), None, Points);
		HighestLift = FMath::Max(HighestLift, Jack.GetLift());
		Pressed = Jack.GetPressForce().Z / 1000.0;
		Bounce = T > 4.5 ? FMath::Max(Bounce, FMath::Abs(Jack.GetLift() - HighestLift)) : 0.0;
	}
	AddInfo(FString::Printf(TEXT("MACHINE stop jack lift_cm=%.1f tilt_deg=%.2f press_kN=%.0f bounce_cm=%.2f slid_cm=%.1f"), 100.0 * Jack.GetLift(), FMath::RadiansToDegrees(Jack.GetTilt()), Pressed, 100.0 * Bounce, 100.0 * Jack.GetLocation().X));
	TestTrue(TEXT("Pressing down raises the front of the tracks"), Jack.GetLift() > 0.1 && Jack.GetLift() < 0.35);
	// By moments about the rear rollers.
	double Moment = 0.0;
	for (const FMachineWeight& W : Weights(0.0)) { Moment += W.Kg * 9.81 * (W.At.X + 0.5 * MachineSpec::RollerLengthM); }
	TestNearlyEqual(TEXT("It takes the force that balances its weight, kN"), Pressed, Moment / (7.4 + 0.5 * MachineSpec::RollerLengthM) / 1000.0, 8.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigTruckBedTest, "VizDig.Machine.TruckBedShape", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FVizDigTruckBedTest::RunTest(const FString& Parameters)
{
	const FSoilBucketShape Box = FSoilBucketShape::Bed(FVector3f(3.0f, 1.3f, 0.5f));
	TestNearlyEqual(TEXT("Box volume"), Box.VolumeM3, 15.6, 0.01);
	const FSoilBucketShape Bed = ADumpTruck::BedShape();
	// The volume again, by counting points.
	int32 Inside = 0;
	constexpr double Step = 0.031;
	for (double X = -2.007; X < 2.0; X += Step)
	for (double Y = -2.003; Y < 6.0; Y += Step)
	for (double Z = -1.011; Z < 3.0; Z += Step)
	{
		Inside += Bed.Contains(FVector(X, Y, Z), 0.0) ? 1 : 0;
	}
	const double Counted = Inside * Step * Step * Step;
	AddInfo(FString::Printf(TEXT("MACHINE truck bed_m3=%.2f counted_m3=%.2f radius_m=%.2f"), Bed.VolumeM3, Counted, Bed.Radius));
	TestNearlyEqual(TEXT("Bed volume matches a count of points inside"), Bed.VolumeM3, Counted, 0.01 * Counted);
	TestTrue(TEXT("Middle of the bed is inside"), Bed.Contains(FVector(0.0, 2.5, 0.5)));
	TestFalse(TEXT("The hinge is under the floor"), Bed.Contains(FVector::ZeroVector));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigTruckSuspensionTest, "VizDig.Machine.TruckSettlesUnderLoad", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FVizDigTruckSuspensionTest::RunTest(const FString& Parameters)
{
	const FVector TailHinge(0.0, -3.08, 1.43);
	for (const double Dt : { 1.0 / 144.0, 1.0 / 60.0, 1.0 / 30.0 })
	{
		FTruckSuspension Truck;
		// Soil's push comes three frames late, and includes the load being shaken by the bed.
		TArray<double> Late = { 0.0, 0.0, 0.0 };
		double LastHeave = 0.0, LastSpeed = 0.0, Lowest = 0.0, Biggest = 0.0;
		const auto Run = [&](double Kg, const FVector& Middle, double Seconds)
		{
			Lowest = Biggest = 0.0;
			for (double T = 0.0; T < Seconds; T += Dt)
			{
				const double Speed = (Truck.GetHeave() - LastHeave) / Dt;
				Late.Add(-Kg * (9.81 + (Speed - LastSpeed) / Dt));
				LastHeave = Truck.GetHeave();
				LastSpeed = Speed;
				const FVector Force(0.0, 0.0, Late[0]);
				Late.RemoveAt(0);
				Truck.Step(Dt, Kg, Middle, TailHinge, Force, FVector::CrossProduct(Middle - TailHinge, Force), 0.0);
				Lowest = FMath::Min(Lowest, Truck.GetHeave());
				Biggest = T > Seconds - 1.0 ? FMath::Max(Biggest, FMath::Abs(Truck.GetHeave() - LastHeave) / Dt) : 0.0;
			}
		};
		Run(2000.0, FVector(0.6, -1.5, 2.0), 6.0);
		const double Bucket = Truck.GetHeave(), Lean = Truck.GetTilt().Y, BucketLowest = Lowest;
		Run(25000.0, FVector(0.0, -1.5, 2.0), 10.0);
		const double Full = Truck.GetHeave(), Pitch = Truck.GetTilt().X, Shake = Biggest;
		Run(0.0, FVector::ZeroVector, 10.0);
		AddInfo(FString::Printf(TEXT("MACHINE truck dt=%.4f bucket_mm=%.1f (lowest %.1f) lean_deg=%.3f full_mm=%.1f pitch_deg=%.2f shake_mm_s=%.2f empty_mm=%.3f"), Dt, 1000.0 * Bucket, 1000.0 * BucketLowest,
			FMath::RadiansToDegrees(Lean), 1000.0 * Full, FMath::RadiansToDegrees(Pitch), 1000.0 * Shake, 1000.0 * Truck.GetHeave()));
		TestTrue(TEXT("One bucket sinks it a few millimeters"), Bucket < -0.002 && Bucket > -0.015);
		TestTrue(TEXT("It dips further before it settles"), BucketLowest < 1.1 * Bucket);
		TestTrue(TEXT("It leans toward the load"), Lean > 0.0);
		TestTrue(TEXT("A full load sinks it 4 to 10 cm"), Full < -0.04 && Full > -0.10);
		TestTrue(TEXT("A load near the back lifts the nose"), Pitch > 0.0);
		TestTrue(TEXT("A full load comes to rest"), Shake < 0.001);
		TestNearlyEqual(TEXT("Empty again, it rises back"), Truck.GetHeave(), 0.0, 0.0005);

		// A load high up in the raised bed, thrown to one side once. It is shaken by the lean, and pushes back late.
		Truck.Reset();
		constexpr double Kg = 11000.0;
		const FVector High(0.0, -1.5, 3.7);
		TArray<double> Sideways = { 0.0, 0.0, 0.0 };
		double LastX = 0.0, LastSpeedX = 0.0, First = 0.0, End = 0.0;
		for (double T = 0.0; T < 12.0; T += Dt)
		{
			const double X = Truck.GetTilt().Y * High.Z, Speed = (X - LastX) / Dt;
			Sideways.Add(-Kg * (Speed - LastSpeedX) / Dt + (T < 0.3 ? 0.2 * 9.81 * Kg : 0.0));
			LastX = X;
			LastSpeedX = Speed;
			const FVector Force(Sideways[0], 0.0, -9.81 * Kg);
			Sideways.RemoveAt(0);
			Truck.Step(Dt, Kg, High, TailHinge, Force, FVector::CrossProduct(High - TailHinge, Force), 0.0);
			double& Most = T < 2.0 ? First : End;
			Most = T < 2.0 || T > 11.0 ? FMath::Max(Most, FMath::Abs(FMath::RadiansToDegrees(Truck.GetTilt().Y))) : 0.0;
		}
		AddInfo(FString::Printf(TEXT("MACHINE truck raised dt=%.4f first_deg=%.2f end_deg=%.3f"), Dt, First, End));
		TestTrue(TEXT("A shove leans the raised bed"), First > 0.05);
		TestTrue(TEXT("And the lean dies away"), End < 0.1 * First);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigAxisTest, "VizDig.Machine.CylindersStopSoftly", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FVizDigAxisTest::RunTest(const FString& Parameters)
{
	constexpr double Max = 100.0, Speed = 40.0, Accel = 100.0, Decel = 160.0;
	for (const double Dt : { 1.0 / 144.0, 1.0 / 60.0, 1.0 / 20.0 })
	{
		FMachineAxis Axis;
		double Position = 0.0, LastSpeed = 0.0, Hardest = 0.0;
		for (double T = 0.0; T < 5.0; T += Dt)
		{
			Position = Axis.Step(Position, 1.0, Speed, Accel, Decel, 0.0, Max, Dt);
			Hardest = FMath::Max(Hardest, FMath::Abs(Axis.Speed - LastSpeed) / Dt);
			LastSpeed = Axis.Speed;
		}
		TestNearlyEqual(TEXT("Reaches the end"), Position, Max, 0.5);
		TestTrue(TEXT("Stops"), FMath::Abs(Axis.Speed) < 1.0);
		TestTrue(TEXT("Never jolts at the end"), Hardest <= Decel * 1.5);
		AddInfo(FString::Printf(TEXT("MACHINE stop dt=%.4f end=%.3f speed=%.4f hardest=%.1f"), Dt, Position, Axis.Speed, Hardest));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigTracksTest, "VizDig.Machine.TracksStayOffHoles", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FVizDigTracksTest::RunTest(const FString& Parameters)
{
	// A 9 x 7 m pit starting 2 m in front of the machine.
	FSoilHeightfield Ground;
	Ground.Size = FIntPoint(90, 70);
	Ground.CellSizeM = 0.1;
	Ground.OriginM = FVector2D(2.0, -3.5);
	Ground.HeightsM.Init(0.f, 90 * 70);
	Ground.LooseM.Init(0.f, 90 * 70);
	double Now = 0.0;
	FTrackGround Soil;
	const auto Scan = [&]
	{
		// Long enough after the tracks were anywhere.
		Now += 10.0;
		Soil.SetScan(Ground, FTransform::Identity, 0.0, Now);
	};
	const auto Fill = [&](int32 FromX, float Height, float Loose = 0.f)
	{
		for (int32 Y = 0; Y < 70; ++Y)
		{
			for (int32 X = FromX; X < 90; ++X)
			{
				Ground.HeightsM[Y * 90 + X] = Height;
				Ground.LooseM[Y * 90 + X] = Loose;
			}
		}
		Scan();
	};
	FMachineWeight Weights[6];
	FVector Arm;
	TestTrue(TEXT("Arm reaches 7.4 m at ground level"), AExcavator::SolveTeeth(740.0, 0.0, 8.0, Arm));
	AExcavator::PlaceWeights(Arm.X, Arm.Y, Arm.Z, 0.0, Weights);
	FVector2D Weight = FVector2D::ZeroVector;
	for (const FMachineWeight& W : Weights) { Weight += W.Kg / MachineSpec::OperatingKg * FVector2D(W.At); }
	const auto Trouble = [&](double X, double Yaw = 0.0) { return AExcavator::TrackTrouble(Soil, FVector2D(X, 0.0), FMath::DegreesToRadians(Yaw), Weight); };

	// Where the tracks may go.
	Fill(0, 0.f);
	TestTrue(TEXT("Ground that hasn't been dug holds the machine"), Trouble(4.0) < 0.01);
	Fill(40, -0.4f);
	TestTrue(TEXT("It can lean over the edge of a shallow cut"), Trouble(5.5) < 1.0);
	Fill(40, -1.2f);
	TestTrue(TEXT("Clear short of a deep hole"), Trouble(3.3) < 0.01);
	TestTrue(TEXT("Not into it"), Trouble(6.5) > 1.0);
	TestTrue(TEXT("Turning can't put it in either"), Trouble(6.5, 180.0) > 1.0);
	Fill(40, 0.3f);
	TestTrue(TEXT("Drives up onto spread dirt"), Trouble(5.0) < 1.0);
	Fill(40, 0.8f);
	TestTrue(TEXT("Not into a tall pile"), Trouble(4.0) > 1.0);
	// One crumb of spilled dirt.
	Fill(0, 0.f);
	Ground.HeightsM[50 * 90 + 34] = 0.38f;
	Scan();
	TestTrue(TEXT("A crumb doesn't stop it"), Trouble(4.5) < 1.0);
	// A trench narrower than its tracks are long.
	Fill(0, 0.f);
	for (int32 I = 0; I < 90 * 70; ++I) { Ground.HeightsM[I] = I % 90 >= 20 && I % 90 < 28 ? -1.5f : 0.f; }
	Scan();
	TestTrue(TEXT("The tracks bridge a narrow trench"), Trouble(4.75) < 0.05);
	TestTrue(TEXT("Stays on the site"), AExcavator::CountBlockedTrack(FTransform(FVector(-5000.0, 0, 0))) > 0);

	// How it stands. Settles at a place, then reports.
	constexpr double Dt = 1.0 / 60.0;
	const auto Stand = [&](double X, double Seconds)
	{
		FMachineBalance Body;
		Body.Reset(FVector2D(X, 0.0), 0.0, Weights, &Soil);
		for (double T = 0.0; T < Seconds; T += Dt)
		{
			Now += Dt;
			Body.Step(Dt, Weights, FSoilPush(), {}, FVector2D::ZeroVector, &Soil);
			const FVector Up = Body.GetRotation().GetUpVector();
			for (const double Side : { -0.5, 0.5 })
			{
				const FVector At = Body.GetLocation() + Body.GetRotation().RotateVector(FMachineBalance::OnModel(FVector(0.0, Side * MachineSpec::GaugeM, 0.0)));
				Soil.Press(At, FVector2D(1.0, 0.0), 2.2, 0.52, FVector2D(Up) / -Up.Z, Now);
			}
		}
		return Body;
	};
	Fill(0, 0.f);
	const FMachineBalance Firm = Stand(6.0, 2.0);
	Fill(0, 0.3f, 0.056f);
	const FMachineBalance Soft = Stand(6.0, 3.0);
	const double Sunk = 0.3 - Soft.GetLocation().Z;
	// The scan sees the packed dirt, but the machine must not sink again for that.
	for (float& Height : Ground.HeightsM) { Height = float(0.3 - Sunk); }
	Soil.SetScan(Ground, FTransform::Identity, 0.0, Now);
	const FMachineBalance Again = Stand(6.0, 2.0);
	// A side slope of 8 degrees.
	for (int32 I = 0; I < 90 * 70; ++I)
	{
		Ground.HeightsM[I] = float(0.14 * ((I / 90 + 0.5) * 0.1 - 3.5));
		Ground.LooseM[I] = 0.f;
	}
	Scan();
	const FMachineBalance Side = Stand(6.0, 3.0);
	AddInfo(FString::Printf(TEXT("MACHINE stop ground firm_mm=%.1f loose_sink_cm=%.1f again_cm=%.1f slope_deg=%.1f slid_cm=%.1f"), -1000.0 * Firm.GetLocation().Z, 100.0 * Sunk, 100.0 * (0.3 - Again.GetLocation().Z), FMath::RadiansToDegrees(Side.GetTilt()), 100.0 * FMath::Abs(Side.GetLocation().Y)));
	TestTrue(TEXT("Firm ground gives only millimeters"), FMath::Abs(Firm.GetLocation().Z) < 0.01);
	TestTrue(TEXT("Loose dirt gives a few centimeters"), Sunk > 0.015 && Sunk < 0.06);
	TestTrue(TEXT("Its own rut doesn't pull it deeper"), FMath::Abs(Again.GetLocation().Z - Soft.GetLocation().Z) < 0.01);
	TestNearlyEqual(TEXT("It leans with the ground"), FMath::RadiansToDegrees(Side.GetTilt()), 8.0, 1.0);
	TestTrue(TEXT("It doesn't slide down that"), FMath::Abs(Side.GetLocation().Y) < 0.05);

	// Drive down into a 40 cm hole and out the far side, without being thrown.
	Fill(0, 0.f);
	for (int32 I = 0; I < 90 * 70; ++I) { Ground.HeightsM[I] = I % 90 >= 25 && I % 90 < 55 ? -0.4f : 0.f; }
	Scan();
	FMachineBalance Drives;
	Drives.Reset(FVector2D(1.0, 0.0), 0.0, Weights, &Soil);
	double Lowest = 0.0, Highest = 0.0, Steepest = 0.0;
	for (double T = 0.0; T < 14.0; T += Dt)
	{
		Drives.Drive(FVector(0.8 * Dt, 0.0, 0.8 * Dt * Drives.GetGroundSlope().X), 0.0, Dt);
		Drives.Step(Dt, Weights, FSoilPush(), {}, FVector2D::ZeroVector, &Soil);
		Lowest = FMath::Min(Lowest, Drives.GetLocation().Z);
		Highest = FMath::Max(Highest, Drives.GetLocation().Z);
		Steepest = FMath::Max(Steepest, FMath::RadiansToDegrees(Drives.GetTilt()));
	}
	AddInfo(FString::Printf(TEXT("MACHINE stop hole x=%.2f lowest_cm=%.0f highest_cm=%.0f steepest_deg=%.1f end_cm=%.1f end_deg=%.2f"), Drives.GetLocation().X, 100.0 * Lowest, 100.0 * Highest, Steepest, 100.0 * Drives.GetLocation().Z, FMath::RadiansToDegrees(Drives.GetTilt())));
	TestTrue(TEXT("Dips into the hole"), Lowest < -0.1);
	TestTrue(TEXT("Isn't thrown out of it"), Highest < 0.35 && Steepest < 16.0);
	TestTrue(TEXT("Ends level on the far side"), FMath::Abs(Drives.GetLocation().Z) < 0.02 && Drives.GetTilt() < 0.01);

	// The arm holds up to its relief pressure, then gives way.
	const double Hold = MachineSpec::Cylinders[1].Force(MachineSpec::LinePressureMPa * 1.0e6, true);
	TestEqual(TEXT("A cylinder holds what it can push"), MachineSpec::GivesWay(AExcavator::LoadShare(1, -MachineSpec::Cylinders[1].Force(MachineSpec::PressureMPa * 1.0e6, true))), 0.0);
	TestTrue(TEXT("It slips past its relief valve"), MachineSpec::GivesWay(AExcavator::LoadShare(1, -1.1 * Hold)) > 0.3);
	FVector Loads = AExcavator::WeightLoads(Arm.X, Arm.Y, Arm.Z) + AExcavator::CylinderLoads(Arm.X, Arm.Y, Arm.Z, FVector2D(-MachineSpec::TrackGrip * MachineSpec::OperatingKg * 9.81, 0.0), 0.0);
	AddInfo(FString::Printf(TEXT("MACHINE stop wall push boom=%.2f stick=%.2f bucket=%.2f of relief"), AExcavator::LoadShare(0, Loads.X), AExcavator::LoadShare(1, Loads.Y), AExcavator::LoadShare(2, Loads.Z)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigFeelTest, "VizDig.Machine.StrainIsFeltFirst", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FVizDigFeelTest::RunTest(const FString&)
{
	const auto Feel = [](double Effort, double Held) { return FMachineFeel::From(Effort, Held, 0.0, 0.0, 0.0); };
	TestTrue(TEXT("Light work is quiet"), Feel(0.4, 0.5).Rumble == 0.0 && Feel(0.4, 0.5).Buzz == 0.0);
	TestTrue(TEXT("A load that does no harm yet is felt clearly"), Feel(0.0, 1.05).Rumble > 0.4);
	TestTrue(TEXT("A stall is felt, but less than harm is"), Feel(1.0, 0.0).Rumble > 0.15 && Feel(1.0, 0.0).Rumble < Feel(0.0, FMachineDamage::WearsAt).Rumble);
	TestTrue(TEXT("Both motors are full where a cylinder bursts"), Feel(0.0, FMachineDamage::BurstsAt).Rumble > 0.99 && Feel(0.0, FMachineDamage::BurstsAt).Buzz > 0.99);
	TestTrue(TEXT("Tracks coming off the ground are felt at once"), FMachineFeel::From(0.0, 0.0, 0.0, 0.0, 0.05).Rumble > 0.2);
	double Last = 0.0;
	for (double Held = 0.0; Held < 2.0; Held += 0.01)
	{
		const FMachineFeel Now = Feel(0.0, Held);
		TestTrue(TEXT("More load never feels like less"), Now.Rumble + Now.Buzz >= Last);
		Last = Now.Rumble + Now.Buzz;
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigDamageTest, "VizDig.Machine.AbuseBreaksIt", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FVizDigDamageTest::RunTest(const FString&)
{
	constexpr double Dt = 1.0 / 60.0;
	// Work inside the limits costs nothing.
	FMachineDamage Fair;
	for (int32 Joint = 0; Joint < 4; ++Joint) { Fair.Overload(Joint, 1.05, 600.0); }
	Fair.Slam(false, 0.9);
	Fair.Slam(true, 0.9);
	Fair.Drop(0.3);
	Fair.SwingInGround(0.1, 600.0);
	Fair.DigWithTracks(0.05, 600.0);
	TestEqual(TEXT("Careful work does no harm"), Fair.GetWear(Fair.GetWorst()), 0.0);
	for (int32 Joint = 0; Joint < 3; ++Joint)
	{
		FMachineDamage Burst;
		for (double T = 0.0; T < 0.2; T += Dt) { Burst.Overload(Joint, 1.6, Dt); }
		TestFalse(TEXT("A short overload is a warning"), Burst.IsBroken());
		TestTrue(TEXT("The operator is told"), Burst.IsHurting());
		for (double T = 0.0; T < 1.0; T += Dt) { Burst.Overload(Joint, 1.6, Dt); }
		TestTrue(TEXT("A cylinder bursts far past its relief valve"), Burst.IsBroken() && Burst.GetWorst() == EMachinePart(Joint));
		// The part that broke first stays the reason.
		Burst.Slam(true, 20.0);
		TestEqual(TEXT("Nothing wears once it is broken"), Burst.GetWear(EMachinePart::SwingDrive), 0.0);
	}
	// The model faces its own Y, with the cab ahead of the bed.
	const ADumpTruck* Truck = GetDefault<ADumpTruck>();
	TestTrue(TEXT("The cab is out of bounds for a load, however high"), Truck->IsOverCab(FVector(0.0, 300.0, 600.0)) && Truck->IsOverCab(FVector(-100.0, 200.0, 350.0)));
	TestFalse(TEXT("The bed is not"), Truck->IsOverCab(FVector(0.0, -120.0, 450.0)) || Truck->IsOverCab(FVector(0.0, 160.0, 450.0)) || Truck->IsOverCab(FVector(200.0, 300.0, 450.0)));
	const auto TimesToBreak = [](TFunctionRef<void(FMachineDamage&)> Abuse)
	{
		FMachineDamage Now;
		int32 Times = 0;
		while (!Now.IsBroken() && Times < 100000) { Abuse(Now); ++Times; }
		return Times;
	};
	const int32 Slams = TimesToBreak([](FMachineDamage& D) { D.Slam(false, 2.4); });
	const int32 Stops = TimesToBreak([](FMachineDamage& D) { D.EndOfStroke(1, 1.0, 1.0); });
	const double Swings = Dt * TimesToBreak([](FMachineDamage& D) { D.SwingInGround(1.0, Dt); });
	AddInfo(FString::Printf(TEXT("MACHINE stop damage slams=%d end_stops=%d swing_s=%.1f"), Slams, Stops, Swings));
	TestTrue(TEXT("It takes several slams"), Slams >= 4 && Slams <= 20);
	TestTrue(TEXT("It takes many end stops"), Stops >= 25);
	TestTrue(TEXT("It takes seconds of swinging in the dirt"), Swings > 5.0 && Swings < 20.0);
	TestTrue(TEXT("A full-speed swing into a bank breaks it"), TimesToBreak([](FMachineDamage& D) { D.Slam(true, 6.5); }) == 1);
	return true;
}

#endif
