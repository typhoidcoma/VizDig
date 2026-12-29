#include "Excavator.h"
#include "MachineFeel.h"

#include "Algo/Sort.h"
#include "CabCamera.h"
#include "CabLidar.h"

#include "Camera/CameraTypes.h"
#include "Components/StaticMeshComponent.h"
#include "DumpTruck.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GradeJob.h"
#include "GradeScript.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"
#include "JobHud.h"
#include "JobSite.h"
#include "LoadingScreen.h"
#include "MachineBalance.h"
#include "MachineSpec.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "MachineSound.h"
#include "SensorRecorder.h"
#include "SiteEffects.h"
#include "SiteLayout.h"
#include "SoilPit.h"

static TAutoConsoleVariable<int32> CVarStart(TEXT("VizDig.Machine.Start"), -1, TEXT("Where the machine starts. -1: a new random place on the pad each time. 0: in place to dig. Any other number: that start, the same every time."));
static TAutoConsoleVariable<int32> CVarSense(TEXT("VizDig.Script.Sense"), 0, TEXT("What the scripted dig goes by. 0: the simulation's own ground and the machine's exact pose. 1: the lidar's map, and the machine's sensors with their errors. 2: the same, and where its bucket has been."));
static TAutoConsoleVariable<int32> CVarSenseSeed(TEXT("VizDig.Sense.Seed"), 1, TEXT("Picks the errors of the machine's sensors. The same number gives the same errors."));
static TAutoConsoleVariable<int32> CVarLidarOnBoom(TEXT("VizDig.Lidar.OnBoom"), 1, TEXT("Where the second lidar is. 1: under the boom, looking into the cut. 0: the other front corner of the cab roof. Set it before pressing Play."));
static TAutoConsoleVariable<int32> CVarView(TEXT("VizDig.Machine.View"), 0, TEXT("The view to start in. 0: around the machine. 1: the operator's. 2: the bucket."));
static TAutoConsoleVariable<int32> CVarLevel(TEXT("VizDig.Level"), 1, TEXT("How hard the next job is, from 1 to 5. Sets how far off the machine starts, and how big, deep, sloped and exact the dig is."));
static TAutoConsoleVariable<float> CVarRumble(TEXT("VizDig.Rumble"), 1.f, TEXT("How strongly the controller shakes with the machine. 0 turns it off."));
static TAutoConsoleVariable<int32> CVarMachineLog(TEXT("VizDig.Machine.Log"), 0, TEXT("Write the arm's motion and loads for every frame to Saved/MachineLog.csv when play ends."));
static TAutoConsoleVariable<int32> CVarMachineDemo(TEXT("VizDig.Machine.Demo"), 0, TEXT("Work the levers from a script. 1 digs, swings and dumps in a loop. 2 digs too deep, to stall the arm. 3 digs the job's target grade. 4 leans on hard ground, to lift the tracks. 5 pushes dirt by driving. 6 drives over what it dug. 7 drives the bucket into the end of the pit. 8 slams the bucket down. 9 swings it into the sides of the pit. 10 swings a load over the truck's cab. 11 jacks the machine up as far as it goes. 12 drives in from a random start and then digs as 3 does."));

namespace
{
	// Model space, in centimeters: X is to the machine's left, Y is forward, Z is up.
	const FVector HousePivot(-85, -169, -158);
	const FVector BoomPivot(-121, -174, -54);
	const FVector StickPivot(-121, 440, 174);
	const FVector BucketPivot(-122, 448, -61);

	/** A barrel or rod mesh. Its axis passes through Point at Degrees above forward, both measured from the mesh. */
	struct FCylinderPart
	{
		const TCHAR* Name;
		FVector2D Point;
		double Degrees;
		bool bRod;
	};

	const FCylinderPart CylinderParts[] = {
		{ TEXT("SM_polySurface817"), { -99.3, -110.7 }, 59.50, false },
		{ TEXT("SM_polySurface818"), { -99.0, -111.0 }, 59.65, false },
		{ TEXT("SM_polySurface813"), { 53.1, 149.6 }, 59.65, true },
		{ TEXT("SM_polySurface814"), { 53.1, 149.6 }, 59.65, true },
		{ TEXT("SM_polySurface819"), { 126.5, 192.4 }, 9.10, false },
		{ TEXT("SM_polySurface815"), { 475.3, 249.1 }, 9.20, true },
		{ TEXT("SM_polySurface820"), { 520.7, 214.6 }, 267.30, false },
		{ TEXT("SM_polySurface816"), { 508.1, -97.5 }, 268.10, true } };

	FVector2D Side(const FVector& V) { return FVector2D(V.Y, V.Z); }
	FVector2D Turn(const FVector2D& V, double Radians)
	{
		const double C = FMath::Cos(Radians), S = FMath::Sin(Radians);
		return FVector2D(C * V.X - S * V.Y, S * V.X + C * V.Y);
	}

	double TravelToLength(const FHydraulicLinkage& L, double Travel) { return FMath::Lerp(L.MinLength, L.MaxLength, FMath::Clamp(Travel, 0.0, 1.0)); }
	double RestTravel(const FHydraulicLinkage& L) { return (L.RestLength() - L.MinLength) / (L.MaxLength - L.MinLength); }

	/** Where the demo wants the cylinders (cm) and swing (degrees) until a given time. */
	struct FDemoKey { double Until, Boom, Stick, Bucket, Swing, Drive = 0.0; };
	const FDemoKey DeepDemo[] = {
		{ 2.0, 300, 367, 243, 0 }, // over the far end
		{ 5.0, 274, 361, 233, 0 }, // teeth to the bottom
		{ 11.0, 269, 385, 230, 0 }, // drag deep
		{ 14.0, 280, 368, 303, 0 }, // curl while buried
		{ 18.0, 332, 374, 322, 0 }, // lift
		{ 20.0, 332, 374, 322, 0 }, // hold
	};
	/** Uses the bucket as a blade: teeth 15 cm down, then forward, back and up. */
	const TArray<FDemoKey>& PushDemo()
	{
		static const TArray<FDemoKey> Keys = []
		{
			FVector Over(300, 366, 251), In(285, 364, 242);
			AExcavator::SolveTeeth(460.0, 40.0, 0.0, Over);
			AExcavator::SolveTeeth(460.0, -15.0, 0.0, In);
			return TArray<FDemoKey>{
				{ 4.0, Over.X, Over.Y, Over.Z, 0 },
				{ 6.0, In.X, In.Y, In.Z, 0 },
				{ 10.0, In.X, In.Y, In.Z, 0, 1.0 },
				{ 14.0, In.X, In.Y, In.Z, 0, -1.0 },
				{ 16.0, Over.X, Over.Y, Over.Z, 0 } };
		}();
		return Keys;
	}
	/** Digs a hole, drops the dirt beside it, then drives over both and back. */
	const FDemoKey RoughDemo[] = {
		{ 2.0, 300, 367, 243, 0 },
		{ 4.0, 274, 361, 233, 0 }, // teeth deep
		{ 7.0, 269, 385, 230, 0 }, // drag
		{ 9.0, 280, 385, 303, 0 }, // curl
		{ 11.0, 325, 385, 322, 20 }, // lift
		{ 13.5, 325, 372, 250, 20 }, // dump beside the hole
		{ 15.5, 350, 385, 322, 0 },
		{ 22.5, 350, 385, 322, 0, 0.5 }, // over it
		{ 29.5, 350, 385, 322, 0, -0.5 },
		{ 30.5, 350, 385, 322, 0 },
	};
	/** Lowers the bucket into the ground and drives against it, on into the end of the pit. */
	const TArray<FDemoKey>& WallDemo()
	{
		static const TArray<FDemoKey> Keys = []
		{
			FVector Over(300, 366, 251), In(285, 364, 242);
			AExcavator::SolveTeeth(600.0, 40.0, 0.0, Over);
			AExcavator::SolveTeeth(600.0, -70.0, 20.0, In);
			return TArray<FDemoKey>{
				{ 3.0, Over.X, Over.Y, Over.Z, 0 },
				{ 7.0, In.X, In.Y, In.Z, 0 },
				{ 17.0, -1.0, 0.0, 0.0, 0, 1.0 }, // the arm's levers at rest
				{ 20.0, -1.0, 0.0, 0.0, 0 } };
		}();
		return Keys;
	}
	const FDemoKey PressDemo[] = {
		{ 4.0, 320, 275, 260, 12 }, // over hard ground past the pit, with the tail clear of the truck
		{ 9.0, 240, 275, 260, 12 }, // lean on it until the tracks lift
		{ 11.0, 240, 275, 260, 14 }, // drag it round
		{ 15.0, 320, 275, 260, 14 }, // set it down again
	};
	const FDemoKey Demo[] = {
		{ 2.0, 302, 366, 251, 0 }, // over the far end
		{ 4.0, 285, 364, 242, 0 }, // teeth in
		{ 6.5, 277, 389, 234, 0 }, // drag
		{ 8.0, 287, 388, 266, 0 }, // start the curl
		{ 9.5, 296, 386, 296, 0 }, // curl
		{ 12.5, 347, 385, 326, 0 }, // lift, with the stick tucked in so the load sits level
		{ 16.5, 347, 385, 326, -66.5 }, // swing over the truck
		{ 20.0, 347, 360, 266, -66.5 }, // dump
		{ 21.5, 347, 360, 266, -66.5 }, // let it fall
		{ 24.0, 347, 360, 266, 0 }, // swing back
		{ 25.0, 302, 366, 251, 0 }, // back to the pit
	};
	/** Drops the bucket on hard ground at full speed, over and over. */
	const FDemoKey SlamDemo[] = {
		{ 2.5, 330, 275, 260, 12 },
		{ 5.0, 240, 275, 260, 12 },
	};
	/** Swings the arm into the sides of the pit with the bucket below ground. */
	const TArray<FDemoKey>& SwingDemo()
	{
		static const TArray<FDemoKey> Keys = []
		{
			FVector In(285, 364, 242);
			AExcavator::SolveTeeth(600.0, -20.0, 20.0, In);
			return TArray<FDemoKey>{
				{ 4.0, In.X, In.Y, In.Z, 0 },
				{ 7.0, In.X, In.Y, In.Z, 80 },
				{ 10.0, In.X, In.Y, In.Z, -80 } };
		}();
		return Keys;
	}
	/** Takes a load past the bed and over the truck's cab. */
	const FDemoKey CabDemo[] = {
		{ 2.0, 302, 366, 251, 0 }, { 4.0, 285, 364, 242, 0 }, { 6.5, 277, 389, 234, 0 }, { 8.0, 287, 388, 266, 0 }, { 9.5, 296, 386, 296, 0 },
		{ 12.5, 347, 385, 326, 0 },
		{ 14.5, 347, 340, 326, 0 }, // stick out, to clear the cab
		{ 22.0, 347, 340, 326, -140 },
	};
	/** Jacks the machine up as far as the arm goes. */
	const FDemoKey JackDemo[] = {
		{ 4.0, 320, 330, 260, 12 },
		{ 12.0, 232, 330, 260, 12 },
		{ 16.0, 320, 330, 260, 12 },
	};

	TConstArrayView<FDemoKey> DemoScript(int32 Kind)
	{
		switch (Kind)
		{
		case 2: return DeepDemo;
		case 4: return PressDemo;
		case 5: return PushDemo();
		case 6: return RoughDemo;
		case 7: return WallDemo();
		case 8: return SlamDemo;
		case 9: return SwingDemo();
		case 10: return CabDemo;
		case 11: return JackDemo;
		default: return Demo;
		}
	}
}

const FHydraulicLinkage AExcavator::BoomLinkage{ Side(FVector(0, -174, -54)), { -99.2, -110.9 }, { 55.3, 145.1 }, 232.0, 349.0 };
const FHydraulicLinkage AExcavator::StickLinkage{ Side(FVector(0, 440, 174)), { 124.2, 194.8 }, { 478.2, 249.1 }, 250.0, 394.0 };
const FHydraulicLinkage AExcavator::BucketLinkage{ Side(FVector(0, 448, -61)), { 526.4, 209.8 }, { 515.4, -76.5 }, 218.0, 326.0 };
const double AExcavator::BarrelReach[3] = { 186.0, 219.5, 168.7 };
const double AExcavator::RodReach[3] = { 218.4, 244.4, 167.6 };

namespace
{
	constexpr double TrackBottom = -261.3;
	/** From the middle of the machine to the middle of each track, on the 3D model. */
	constexpr double TrackAcross = 100.0 * MachineSpec::ModelTrackM;
	/** The tracks stop where the machine would lean further than this, in degrees. Real ones are kept off much steeper ground than they can climb. */
	constexpr double MaxTrackSlope = 14.0;
	/** Room under the belly, and the tallest bank the tracks run up. Estimates. */
	constexpr double ClearanceM = 0.48;
	constexpr double TallestStepM = 0.45;
	/** The counterweight's back edge behind the swing center, and its bottom above the ground. */
	constexpr double TailBack = 414.0;
	constexpr double TailBottom = 99.0;
	/** Middle of the bucket and half its outside width, across the machine. */
	constexpr double BucketX = -121.6, BucketHalfWidth = 82.0, StickHalfWidth = 30.0;
	/** How far the bucket sinks into hard ground before the arm is simply stopped. */
	constexpr double PressCm = 6.0;
	/** The steepest a 336E may travel, from its manual. Leaning further ends the job, and the arm can't push the machine up any more. */
	constexpr double MaxTiltDegrees = 35.0;

	/** From the side plane, and a distance across it, to centimeters forward, right and up from under the swing center. */
	FVector ToMachine(double Across, const FVector2D& P, double Swing)
	{
		const FVector Local = FRotator(0.0, Swing, 0.0).RotateVector(FVector(Across, P.X, P.Y) - FVector(HousePivot.X, HousePivot.Y, TrackBottom));
		return FVector(Local.Y, -Local.X, Local.Z);
	}

	/** The bucket from the side, at rest. The first point is the teeth. */
	const FVector2D BucketOutline[] = { { 364, -224 }, { 411, -225 }, { 505, -226 }, { 560, -215 }, { 580, -181 }, { 581, -163 }, { 571, -133 }, { 537, -111 } };
	/** Calls Visit(point in the machine's side plane, half width) for corners of the bucket and stick. */
	template <typename FVisit>
	void VisitOutline(double Boom, double Stick, double Bucket, FVisit&& Visit)
	{
		static const FVector2D StickOutline[] = { { 420, -71 }, { 458, -71 }, { 478, 265 }, { 531, 212 } };
		const FHydraulicLinkage& B = AExcavator::BoomLinkage;
		const FHydraulicLinkage& S = AExcavator::StickLinkage;
		const FHydraulicLinkage& K = AExcavator::BucketLinkage;
		const double BoomAngle = B.AngleAt(Boom), StickAngle = S.AngleAt(Stick), BucketAngle = K.AngleAt(Bucket);
		const auto About = [](const FVector2D& P, const FVector2D& Joint, double Angle) { return Joint + Turn(P - Joint, Angle); };
		const auto Carry = [&](const FVector2D& P) { return About(About(P, S.Joint, StickAngle), B.Joint, BoomAngle); };
		for (const FVector2D& P : BucketOutline) { Visit(Carry(About(P, K.Joint, BucketAngle)), BucketHalfWidth); }
		for (const FVector2D& P : StickOutline) { Visit(Carry(P), StickHalfWidth); }
	}
}

AExcavator::ESenseBy AExcavator::GetSenseBy()
{
	return ESenseBy(FMath::Clamp(CVarSense.GetValueOnGameThread(), 0, 2));
}

int32 AExcavator::GetSenseSeed()
{
	return CVarSenseSeed.GetValueOnGameThread();
}

bool AExcavator::IsLidarOnBoom()
{
	return CVarLidarOnBoom.GetValueOnGameThread() != 0;
}

double AExcavator::BoomDegrees(double BoomLength)
{
	return FMath::RadiansToDegrees(BoomLinkage.AngleAt(BoomLength));
}

FTransform AExcavator::AsSensed(const FTransform& Exact, bool bOnBoom) const
{
	const USceneComponent* House = FindPart(TEXT("House"));
	const USceneComponent* Boom = FindPart(TEXT("Boom"));
	if (!IsSensing() || !House || !Boom)
	{
		return Exact;
	}
	const FMachinePose True = GetPose(), Sensed = GetMeasuredPose();
	const FTransform& Turns = House->GetComponentTransform();
	FTransform OnHouse = Exact.GetRelativeTransform(Turns);
	if (bOnBoom)
	{
		// What rides on the boom is also off by the boom's own error.
		const double Off = BoomLinkage.AngleAt(Sensed.Lengths.X) - BoomLinkage.AngleAt(True.Lengths.X);
		OnHouse = Exact.GetRelativeTransform(Boom->GetComponentTransform()) * FTransform(FQuat(FVector::XAxisVector, Off)) * Boom->GetComponentTransform().GetRelativeTransform(Turns);
	}
	return OnHouse * FTransform(FRotator(0.0, Sensed.Swing - True.Swing, 0.0)) * Turns.GetRelativeTransform(True.Machine) * Sensed.Machine;
}

void AExcavator::TraceBucket()
{
	if (!IsSensing() || GetSenseBy() == ESenseBy::Lidar || !Pit.IsValid() || !Lidars[0] || GroundMap->SeenAt.IsEmpty())
	{
		return;
	}
	const FMachinePose Pose = GetMeasuredPose();
	const FTransform ToPit = Pose.Machine.GetRelativeTransform(Pit->Soil->GetComponentTransform());
	// The cut itself. The side cutters reach a little further.
	constexpr double CutHalfWidth = 72.0;
	TArray<FVector, TInlineAllocator<16>> Left, Right;
	VisitOutline(Pose.Lengths.X, Pose.Lengths.Y, Pose.Lengths.Z, [&](const FVector2D& P, double HalfWidth)
	{
		if (HalfWidth == BucketHalfWidth)
		{
			Left.Add(ToPit.TransformPosition(ToMachine(BucketX + CutHalfWidth, P, Pose.Swing)) / 100.0);
			Right.Add(ToPit.TransformPosition(ToMachine(BucketX - CutHalfWidth, P, Pose.Swing)) / 100.0);
		}
	});
	// The first point is the tips of the teeth and the second the lip. Dirt is left standing between the teeth, so the ground there counts as
	// cut no deeper than the lip.
	Left[0].Z = FMath::Max(Left[0].Z, Left[1].Z);
	Right[0].Z = FMath::Max(Right[0].Z, Right[1].Z);
	GroundMap->AddBucket(Left, Right, Lidars[0]->GetTime());
}

bool AExcavator::IsShortDemo()
{
	return CVarMachineDemo.GetValueOnGameThread() == 1;
}

int32 AExcavator::GetLevel()
{
	return FMath::Clamp(CVarLevel.GetValueOnGameThread(), 1, 5);
}

void AExcavator::SetLevel(int32 Level)
{
	CVarLevel->Set(FMath::Clamp(Level, 1, 5), ECVF_SetByConsole);
}

bool AExcavator::IsScripted()
{
	return CVarMachineDemo.GetValueOnGameThread() != 0;
}

bool AExcavator::IsScriptOnJob()
{
	const int32 Kind = CVarMachineDemo.GetValueOnGameThread();
	return Kind == 3 || Kind == 12;
}

bool AExcavator::StartsInPlace()
{
	return IsScripted() && CVarMachineDemo.GetValueOnGameThread() != 12;
}

double AExcavator::BucketTilt(const FVector& Lengths)
{
	return BoomLinkage.AngleAt(Lengths.X) + StickLinkage.AngleAt(Lengths.Y) + BucketLinkage.AngleAt(Lengths.Z);
}

bool AExcavator::IsFollowingGrade(const FExcavatorLevers& Wanted, double AboveCm)
{
	// Caterpillar's takes over within about 10 cm.
	constexpr double FollowWithin = 10.0;
	return Wanted.BoomUp == 0.0 && Wanted.StickOut != 0.0 && FMath::Abs(AboveCm) < FollowWithin;
}

FExcavatorLevers AExcavator::AssistLevers(const FExcavatorLevers& Wanted, const FVector& Lengths, const FVector& Speeds, const FCylinderSpeeds& MaxSpeeds, double AboveCm, const TOptional<double>& HoldTilt)
{
	FExcavatorLevers Out = Wanted;
	if (Wanted.BoomUp == 0.0 && Wanted.StickOut == 0.0 && Wanted.BucketCurl == 0.0)
	{
		return Out;
	}
	const bool bFollow = IsFollowingGrade(Wanted, AboveCm);
	// Look a moment ahead. The lowest point can jump from the teeth to the back of the bucket, and the boom needs time to react.
	constexpr double LookAhead = 0.05;
	FVector Soon = Lengths + Speeds * LookAhead;
	const FHydraulicLinkage* Linkages[3] = { &BoomLinkage, &StickLinkage, &BucketLinkage };
	for (int32 I = 0; I < 3; ++I)
	{
		Soon[I] = FMath::Clamp(Soon[I], Linkages[I]->MinLength, Linkages[I]->MaxLength);
	}
	AboveCm = FMath::Min(AboveCm, AboveCm + LowestPoint(Soon.X, Soon.Y, Soon.Z) - LowestPoint(Lengths.X, Lengths.Y, Lengths.Z));
	// How the bucket's lowest point moves for each centimeter of each cylinder.
	constexpr double Small = 0.05;
	FVector Rise;
	for (int32 I = 0; I < 3; ++I)
	{
		FVector Low = Soon, High = Soon;
		Low[I] -= Small;
		High[I] += Small;
		Rise[I] = (LowestPoint(High.X, High.Y, High.Z) - LowestPoint(Low.X, Low.Y, Low.Z)) / (2.0 * Small);
	}
	if (bFollow && HoldTilt && Wanted.BucketCurl == 0.0)
	{
		// Turn the bucket back by as much as the boom and stick turn it.
		const auto Turns = [&](int32 I) { return (Linkages[I]->AngleAt(Soon[I] + Small) - Linkages[I]->AngleAt(Soon[I] - Small)) / (2.0 * Small); };
		constexpr double Catch = 9.0;
		const double Speed = (Catch * (*HoldTilt - BucketTilt(Soon)) - Speeds.X * Turns(0) - Speeds.Y * Turns(1)) / Turns(2);
		Out.BucketCurl = FMath::Clamp(Speed / MaxSpeeds.At(2, Speed), -1.0, 1.0);
		// The stick can turn the bucket faster than its own cylinder can turn it back.
		const double Asked = Wanted.StickOut * MaxSpeeds.At(1, -Wanted.StickOut) * Turns(1) / Turns(2);
		constexpr double Spare = 0.8;
		Out.StickOut *= FMath::Min(1.0, Spare * MaxSpeeds.At(2, Asked) / FMath::Max(FMath::Abs(Asked), 1.0));
	}
	const double Others = Speeds.Y * Rise.Y + Speeds.Z * Rise.Z;
	// Closes a share of the gap each second. Going down, slowly enough that the cylinders can stop in time.
	const double Rate = AboveCm > 0.0 ? 2.5 : 9.0;
	const double ToGrade = -Rate * AboveCm;
	// The boom comes down faster than it goes up.
	const double PerLever = MaxSpeeds.At(0, bFollow ? ToGrade - Others : FMath::Min(ToGrade - Others, Wanted.BoomUp)) * Rise.X;
	if ((!bFollow && Others + Wanted.BoomUp * PerLever >= ToGrade) || PerLever < 1.0)
	{
		return Out;
	}
	Out.BoomUp = FMath::Clamp((ToGrade - Others) / PerLever, -1.0, 1.0);
	// Where the boom couldn't keep up with the other levers, slow them down to match it.
	const double Ahead = -Out.StickOut * MaxSpeeds.At(1, -Out.StickOut) * Rise.Y + Out.BucketCurl * MaxSpeeds.At(2, Out.BucketCurl) * Rise.Z;
	const double Needed = FMath::Abs(Ahead / PerLever);
	constexpr double Most = 0.3;
	if (Needed > Most)
	{
		Out.StickOut *= Most / Needed;
		Out.BucketCurl *= Most / Needed;
	}
	return Out;
}

double AExcavator::LowestPoint(double Boom, double Stick, double Bucket)
{
	double Lowest = UE_BIG_NUMBER;
	VisitOutline(Boom, Stick, Bucket, [&](const FVector2D& P, double) { Lowest = FMath::Min(Lowest, P.Y - TrackBottom); });
	return Lowest;
}

double AExcavator::BucketBehindTeeth(double Pitch, double Depth)
{
	constexpr int32 Num = UE_ARRAY_COUNT(BucketOutline);
	FVector2D P[Num];
	double Lowest = UE_BIG_NUMBER, Out = 0.0;
	for (int32 I = 0; I < Num; ++I)
	{
		P[I] = Turn(BucketOutline[I] - BucketOutline[0], FMath::DegreesToRadians(Pitch));
		Lowest = FMath::Min(Lowest, P[I].Y);
	}
	const double Ground = Lowest + Depth;
	for (int32 I = 0; I < Num; ++I)
	{
		const FVector2D& A = P[I];
		const FVector2D& B = P[(I + 1) % Num];
		if (A.Y < Ground)
		{
			Out = FMath::Max(Out, A.X);
		}
		if ((A.Y < Ground) != (B.Y < Ground))
		{
			Out = FMath::Max(Out, FMath::Lerp(A.X, B.X, (Ground - A.Y) / (B.Y - A.Y)));
		}
	}
	return Out;
}

double AExcavator::GetBucketHeight() const
{
	double Lowest = UE_BIG_NUMBER;
	const FTransform& Machine = GetActorTransform();
	VisitOutline(BoomLength, StickLength, BucketLength, [&](const FVector2D& P, double HalfWidth)
	{
		for (const double Edge : { -HalfWidth, HalfWidth })
		{
			Lowest = FMath::Min(Lowest, Machine.TransformPosition(ToMachine(BucketX + Edge, P, Swing)).Z);
		}
	});
	return Lowest - (HasActorBegunPlay() ? Home.GetLocation().Z : Machine.GetLocation().Z);
}

bool AExcavator::IsBucketInGround() const
{
	const double Height = GetBucketHeight();
	return Height < -PressCm || (Height < 0.0 && Body.GetPressForce().IsZero());
}

bool AExcavator::SolveTeeth(double Reach, double Height, double Pitch, FVector& OutLengths)
{
	const FVector2D RestTeeth(364, -224);
	const double Tilt = FMath::DegreesToRadians(Pitch);
	const FVector2D Teeth(Reach + HousePivot.Y, Height + TrackBottom);
	const FVector2D Wrist = Teeth - Turn(RestTeeth - BucketLinkage.Joint, Tilt);
	const FVector2D FromBoom = Wrist - BoomLinkage.Joint;
	const FVector2D RestBoom = StickLinkage.Joint - BoomLinkage.Joint, RestStick = BucketLinkage.Joint - StickLinkage.Joint;
	const double BoomSize = RestBoom.Size(), StickSize = RestStick.Size(), Far = FromBoom.Size();
	const double Cosine = (BoomSize * BoomSize + Far * Far - StickSize * StickSize) / (2.0 * BoomSize * Far);
	if (FMath::Abs(Cosine) > 1.0)
	{
		return false;
	}
	const auto Heading = [](const FVector2D& V) { return FMath::Atan2(V.Y, V.X); };
	// The elbow is always above the line from the boom's foot to the bucket's pin.
	const double Boom = Heading(FromBoom) + FMath::Acos(Cosine);
	const FVector2D Elbow = BoomLinkage.Joint + BoomSize * FVector2D(FMath::Cos(Boom), FMath::Sin(Boom));
	const double Angles[3] = { FMath::UnwindRadians(Boom - Heading(RestBoom)), FMath::UnwindRadians(Heading(Wrist - Elbow) - Heading(RestStick) - (Boom - Heading(RestBoom))), 0.0 };
	const double BucketAngle = FMath::UnwindRadians(Tilt - Angles[0] - Angles[1]);
	const FHydraulicLinkage* Linkages[3] = { &BoomLinkage, &StickLinkage, &BucketLinkage };
	for (int32 I = 0; I < 3; ++I)
	{
		const FHydraulicLinkage& L = *Linkages[I];
		const double Wanted = I < 2 ? Angles[I] : BucketAngle;
		double Low = L.MinLength, High = L.MaxLength;
		const double Way = L.AngleAt(High) > L.AngleAt(Low) ? 1.0 : -1.0;
		if (Way * (Wanted - L.AngleAt(Low)) < 0.0 || Way * (Wanted - L.AngleAt(High)) > 0.0)
		{
			return false;
		}
		for (int32 Step = 0; Step < 32; ++Step)
		{
			const double Half = 0.5 * (Low + High);
			(Way * (L.AngleAt(Half) - Wanted) < 0.0 ? Low : High) = Half;
		}
		OutLengths[I] = Low;
	}
	return true;
}

TOptional<FString> AExcavator::FindTouch() const
{
	TInlineComponentArray<UStaticMeshComponent*> Meshes(this);
	TArray<FOverlapResult> Found;
	FComponentQueryParams Query(SCENE_QUERY_STAT(MachineTouch), this);
	for (UStaticMeshComponent* Mesh : Meshes)
	{
		Found.Reset();
		GetWorld()->ComponentOverlapMulti(Found, Mesh, Mesh->GetComponentLocation(), Mesh->GetComponentQuat(), Query, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects));
		for (const FOverlapResult& Hit : Found)
		{
			const AActor* Other = Hit.GetActor();
			if (Other && Other == Truck.Get())
			{
				UE_LOG(LogTemp, Display, TEXT("TOUCH %s against %s, swing=%.1f"), *Mesh->GetName(), *GetNameSafe(Hit.GetComponent()), Swing);
				return FString(TEXT("dump truck"));
			}
			const UStaticMeshComponent* Prop = Cast<UStaticMeshComponent>(Hit.GetComponent());
			if (Prop && Prop->GetStaticMesh() && Cast<AJobSite>(Other))
			{
				FString Name = Prop->GetStaticMesh()->GetName();
				Name.RemoveFromStart(TEXT("SM_Site_"));
				return FName::NameToDisplayString(Name, false).ToLower();
			}
		}
	}
	return {};
}

bool AExcavator::IsInWayOf(const AActor& Other, const FVector& Move) const
{
	TInlineComponentArray<UStaticMeshComponent*> Meshes(this);
	TArray<FHitResult> Hits;
	FComponentQueryParams Query(SCENE_QUERY_STAT(MachineInWay), this);
	for (UStaticMeshComponent* Mesh : Meshes)
	{
		// The other moving toward the machine is the same as the machine moving toward it.
		Hits.Reset();
		const FVector At = Mesh->GetComponentLocation();
		GetWorld()->ComponentSweepMulti(Hits, Mesh, At, At - Move, Mesh->GetComponentQuat(), Query);
		if (Hits.ContainsByPredicate([&](const FHitResult& Hit) { return Hit.GetActor() == &Other; }))
		{
			return true;
		}
	}
	return false;
}

double AExcavator::Overrun(const FTransform& Machine) const
{
	const ASoilPit* Soil = Pit.Get();
	// An empty bucket has nothing to lose outside the soil's area, so it can go anywhere the tracks take it.
	const bool bLoaded = GetPayloadKg() > 50.0;
	double Worst = 0.0;
	// How far below the top of a spoil pile a point is. Zero over open ground.
	const auto InPile = [&](const FVector& World)
	{
		const double Top = Site ? Site->SpoilHeight(FVector2D(World)) : 0.0;
		return Top > 0.0 ? Top - (World.Z - Home.GetLocation().Z) : 0.0;
	};
	// The counterweight swings wide of the tracks. Its bottom edge, from corner to corner.
	for (const double Side : { -167.0, 0.0, 167.0 })
	{
		Worst = FMath::Max(Worst, InPile(Machine.TransformPosition(FRotator(0.0, Swing, 0.0).RotateVector(FVector(-TailBack, Side, TailBottom)))));
	}
	VisitOutline(BoomLength, StickLength, BucketLength, [&](const FVector2D& P, double HalfWidth)
	{
		for (const double Edge : { -HalfWidth, HalfWidth })
		{
			FVector World = Machine.TransformPosition(ToMachine(BucketX + Edge, P, Swing));
			Worst = FMath::Max(Worst, InPile(World));
			if (!Soil)
			{
				Worst = FMath::Max(Worst, Home.GetLocation().Z - World.Z);
				continue;
			}
			const bool bOnBucket = HalfWidth == BucketHalfWidth;
			double HardZ = 0.0;
			if (bOnBucket && Soil->GetHardGround(World, HardZ) && World.Z < HardZ)
			{
				// The bucket can lean on hard ground, which pushes back through the machine's balance.
				Worst = FMath::Max(Worst, HardZ - World.Z - PressCm);
				World.Z = HardZ;
			}
			Worst = FMath::Max(Worst, Soil->Overrun(World, bLoaded && bOnBucket));
		}
	});
	return Worst;
}

int32 AExcavator::CountBlockedTrack(const FTransform& Machine, const FSiteLayout* Site)
{
	// The tracks on the ground, in centimeters from the swing center: X forward, Y right.
	constexpr double Back = -340.0, Front = 260.0, Inside = 112.0, Outside = 212.0, Step = 20.0;
	int32 Blocked = 0;
	for (double X = Back; X <= Front; X += Step)
	{
		for (double Out = Inside; Out <= Outside; Out += Step)
		{
			for (const double Y : { -Out, Out })
			{
				const FVector2D World(Machine.TransformPosition(FVector(X, Y, 0.0)));
				Blocked += Site ? !Site->IsOnPad(World) || Site->SpoilHeight(World) > 10.0 : !FSiteLayout::WorkArea.IsInside(World);
			}
		}
	}
	return Blocked;
}

double AExcavator::TrackTrouble(const FTrackGround& Ground, const FVector2D& Location, double Yaw, const FVector2D& Weight)
{
	FVector Points[FMachineBalance::NumTrackPoints];
	FMachineBalance::GetGroundPoints(Ground, Location, Yaw, Points);
	const FVector2D Ahead(FMath::Cos(Yaw), FMath::Sin(Yaw)), Right(-Ahead.Y, Ahead.X);
	const auto Place = [&](double X, double Y) { return Location + X * Ahead + Y * Right; };
	const FVector Middle = FMachineBalance::OnModel(FVector(Weight, 0.0));
	const FVector2D Center = Place(Middle.X, Middle.Y);
	FVector2D Slope;
	const double Height = FMachineBalance::Rest(Points, Center, Slope);
	double Worst = FMath::Atan(Slope.Size()) / FMath::DegreesToRadians(MaxTrackSlope);
	const auto Above = [&](double X, double Y)
	{
		const FVector2D At = Place(X, Y);
		const FTrackSpot Spot = Ground.At(At);
		return Spot.Height - Spot.Sunk - Height - (Slope | (At - Center));
	};
	// Dirt under its belly, and banks its tracks would run into.
	for (double X = -2.4; X <= 1.7; X += 0.4)
	{
		for (double Y = -0.8; Y <= 0.81; Y += 0.4)
		{
			Worst = FMath::Max(Worst, Above(X, Y) / ClearanceM);
		}
	}
	for (const double X : { -3.0, 2.3 })
	{
		for (const double Off : { -0.35, 0.0, 0.35 })
		{
			for (const double Side : { -1.0, 1.0 })
			{
				Worst = FMath::Max(Worst, Above(X, Side * MachineSpec::ModelTrackM + Off) / TallestStepM);
			}
		}
	}
	return Worst;
}

void AExcavator::ReadGround()
{
	if (Pit.IsValid() && Pit->Soil->GetSurface(Scan))
	{
		TrackSoil.SetScan(Scan, Pit->Soil->GetComponentTransform(), Home.GetLocation().Z, GetWorld()->GetTimeSeconds());
	}
}

double AExcavator::LoadShare(int32 Joint, double Load)
{
	// Oil shut in at one end of the cylinder carries it. A load that pushes the cylinder longer squeezes the rod's end.
	const double Holds = Joint < 3 ? MachineSpec::Cylinders[Joint].Force(MachineSpec::LinePressureMPa * 1.0e6, Load < 0.0) : MachineSpec::SwingTorqueKNm * 1000.0 * MachineSpec::LinePressureMPa / MachineSpec::PressureMPa;
	return FMath::Abs(Load) / Holds;
}

void AExcavator::GiveWay(double Dt)
{
	const FCylinderSpeeds Speeds = GetSpeeds();
	const FHydraulicLinkage* Linkages[3] = { &BoomLinkage, &StickLinkage, &BucketLinkage };
	double* Positions[4] = { &BoomLength, &StickLength, &BucketLength, &Swing };
	FMachineAxis* Axes[4] = { &BoomAxis, &StickAxis, &BucketAxis, &SwingAxis };
	for (int32 Joint = 0; Joint < 4; ++Joint)
	{
		// One bad reading from the soil shouldn't open a valve.
		const double Share = LoadShare(Joint, Loads[Joint]);
		HeldShare[Joint] += (1.0 - FMath::Exp(-Dt / 0.06)) * (Share - HeldShare[Joint]);
		const double Give = MachineSpec::GivesWay(FMath::Min(Share, HeldShare[Joint]));
		if (Give <= 0.0)
		{
			continue;
		}
		const double Way = FMath::Sign(Loads[Joint]);
		double& Position = *Positions[Joint];
		const double Start = Position, Allowed = Overrun() + 0.01;
		Position += Way * Give * Dt * (Joint < 3 ? MachineSpec::SlipSpeed * Speeds.At(Joint, Way) : MachineSpec::SwingSlipSpeed * SwingSpeed);
		if (Joint < 3)
		{
			Position = FMath::Clamp(Position, Linkages[Joint]->MinLength, Linkages[Joint]->MaxLength);
		}
		if (Overrun() > Allowed)
		{
			Position = Start;
			continue;
		}
		// It can't push on against the load.
		if (Axes[Joint]->Speed * Way < 0.0)
		{
			Axes[Joint]->Speed = 0.0;
		}
		GiveTime = 0.4;
	}
}

bool AExcavator::GiveToTracks(const FTransform& To, double Newtons, double Allowed, double Dt)
{
	// The bucket is up against something that won't move, and the tracks push it that way.
	const FVector Bucket = BucketFrame().GetLocation();
	const FVector Going = (To.TransformPosition(GetActorTransform().InverseTransformPosition(Bucket)) - Bucket).GetSafeNormal();
	const FVector Force = -Newtons * Going;
	const USceneComponent* House = FindPart(TEXT("House"));
	const FVector Up = House->GetComponentQuat().GetUpVector(), Forward = House->GetComponentQuat().RotateVector(FVector::YAxisVector);
	const FVector Cylinder = WeightLoads(BoomLength, StickLength, BucketLength) + CylinderLoads(BoomLength, StickLength, BucketLength, FVector2D(Force | Forward, Force | Up), 0.0);
	const double Now[4] = { Cylinder.X, Cylinder.Y, Cylinder.Z, ((Bucket - House->GetComponentLocation()) / 100.0 ^ Force) | Up };
	const FCylinderSpeeds Speeds = GetSpeeds();
	const FHydraulicLinkage* Linkages[3] = { &BoomLinkage, &StickLinkage, &BucketLinkage };
	double* Positions[4] = { &BoomLength, &StickLength, &BucketLength, &Swing };
	// The one that is furthest past its limit goes first.
	int32 Order[4] = { 0, 1, 2, 3 };
	Algo::SortBy(Order, [&](int32 Joint) { return -LoadShare(Joint, Now[Joint]); });
	for (const int32 Joint : Order)
	{
		const double Give = MachineSpec::GivesWay(LoadShare(Joint, Now[Joint]));
		if (Give <= 0.0)
		{
			break;
		}
		const double Start = *Positions[Joint], Way = FMath::Sign(Now[Joint]), Most = Give * Dt * (Joint < 3 ? MachineSpec::SlipSpeed * Speeds.At(Joint, Way) : MachineSpec::SwingSlipSpeed * SwingSpeed);
		constexpr int32 Tries = 8;
		for (int32 Try = 1; Try <= Tries; ++Try)
		{
			*Positions[Joint] = Start + Way * Most * Try / Tries;
			if (Joint < 3 && (*Positions[Joint] < Linkages[Joint]->MinLength || *Positions[Joint] > Linkages[Joint]->MaxLength))
			{
				break;
			}
			if (Overrun(To) <= Allowed)
			{
				GiveTime = 0.4;
				return true;
			}
		}
		*Positions[Joint] = Start;
	}
	return false;
}

void AExcavator::DriveTracks(double Dt, const FExcavatorLevers& Levers, double Oil)
{
	{
		// Each track's push against the way it is going.
		const double Ahead = Body.GetTrackForce() | FVector2D(FRotator(0.0, GetActorRotation().Yaw, 0.0).Vector());
		const double Twist = Body.GetTrackTwist() / MachineSpec::GaugeM + MachineSpec::TurnPull(Tracks[0].Speed, Tracks[1].Speed);
		const double Left = (0.5 * Ahead + Twist) * FMath::Sign(Levers.LeftTrack), Right = (0.5 * Ahead - Twist) * FMath::Sign(Levers.RightTrack);
		const double Share = FMath::Clamp(FMath::Max(Left, Right) / (0.5 * MachineSpec::DrawbarN), 0.0, 1.0);
		TrackShare = Share + (TrackShare - Share) * FMath::Exp(-Dt / (Share > TrackShare ? 0.15 : 0.4));
	}
	// The travel motors shift by themselves, by how hard they work.
	bLowGear = TrackShare > (bLowGear ? MachineSpec::ShiftUp : MachineSpec::ShiftDown);
	Gear = FMath::FInterpConstantTo(Gear, bLowGear ? MachineSpec::LowGear : 1.0, Dt, 0.9);
	if (Levers.LeftTrack == 0.0 && Levers.RightTrack == 0.0 && Tracks[0].Speed == 0.0 && Tracks[1].Speed == 0.0)
	{
		if (bRolling)
		{
			RollTracks(0.0, 0.0);
		}
		return;
	}
	const FTransform Now = GetActorTransform();
	const double ArmAllowed = Overrun(Now) + 0.01;
	const int32 TrackAllowed = CountBlockedTrack(Now, Site.Get());
	FMachineWeight Weights[6];
	PlaceWeights(BoomLength, StickLength, BucketLength, Swing, Weights);
	FVector2D Weight = FVector2D::ZeroVector;
	for (const FMachineWeight& W : Weights)
	{
		Weight += W.Kg / MachineSpec::OperatingKg * FVector2D(W.At);
	}
	const auto Trouble = [&](const FTransform& To) { return TrackTrouble(TrackSoil, FVector2D(To.GetLocation()) / 100.0, FMath::DegreesToRadians(To.Rotator().Yaw), Weight); };
	// Where it stands may already be too steep, and then it can still go wherever that gets better.
	const double TroubleAllowed = FMath::Max(1.0, Trouble(Now) + 1.0e-3);
	const FVector2D Slope = Body.GetGroundSlope();
	const auto Moved = [&](double Ahead, double Right)
	{
		FVector Move = Ahead * FRotator(0.0, Now.Rotator().Yaw, 0.0).Vector();
		Move.Z = Slope | FVector2D(Move);
		return FTransform(FRotator(0.0, Right, 0.0) + Now.Rotator(), Now.GetLocation() + Move, Now.GetScale3D());
	};
	const auto TracksClear = [&](const FTransform& To) { return CountBlockedTrack(To, Site.Get()) <= TrackAllowed && Trouble(To) <= TroubleAllowed; };
	const auto IsClear = [&](const FTransform& To) { return TracksClear(To) && Overrun(To) <= ArmAllowed; };
	const double Decel = DriveSpeed / 0.6;
	const FMachineAxis Start[2] = { Tracks[0], Tracks[1] };
	// What the machine does when its tracks roll this far: centimeters ahead, and degrees to the right.
	const auto Ahead = [](const FVector2D& Rolled) { return 0.5 * (Rolled.X + Rolled.Y); };
	const auto Turned = [](const FVector2D& Rolled) { return FMath::RadiansToDegrees((Rolled.X - Rolled.Y) / (2.0 * TrackAcross)); };
	const auto After = [&](const FVector2D& Rolled) { return Moved(Ahead(Rolled), Turned(Rolled)); };
	const auto Stop = [&](double Speed) { return FMath::Sign(Speed) * FMath::Square(Speed) / (2.0 * Decel); };
	// The engine's power runs out before the pressure does.
	const double TopSpeed = Gear * DriveSpeed;
	const double PowerSpeed = 100.0 * MachineSpec::HydraulicWatts / FMath::Max(1.0, TrackShare * MachineSpec::DrawbarN);
	const double Strength = Oil * FMath::Min(MachineSpec::Relief(TrackShare), PowerSpeed / TopSpeed);
	for (const double Give : { Strength, 0.0 })
	{
		Tracks[0] = Start[0];
		Tracks[1] = Start[1];
		const FVector2D Rolled(Tracks[0].Step(0.0, Give * Levers.LeftTrack, TopSpeed, DriveSpeed, Decel, -1.0e9, 1.0e9, Dt), Tracks[1].Step(0.0, Give * Levers.RightTrack, TopSpeed, DriveSpeed, Decel, -1.0e9, 1.0e9, Dt));
		// Look at where it would come to rest if the levers were let go now.
		const FTransform Rest = After(Rolled + FVector2D(Stop(Tracks[0].Speed), Stop(Tracks[1].Speed)));
		const auto Go = [&](const FVector2D& Rolls)
		{
			const FTransform To = After(Rolls);
			Body.Drive((To.GetLocation() - Now.GetLocation()) / 100.0, FMath::DegreesToRadians(Turned(Rolls)), Dt);
			SetActorTransform(To);
			RollTracks(Ahead(Rolls), Turned(Rolls));
		};
		if (IsClear(Rest) || (Give == 0.0 && IsClear(After(Rolled))))
		{
			Go(Rolled);
			return;
		}
		if (Give > 0.0 && TracksClear(Rest))
		{
			// The arm is in the way. The tracks push it aside if they can push harder than its cylinders hold.
			const double Radius = FMath::Max(1.0, FVector::Dist2D(BucketFrame().GetLocation(), Now.GetLocation()) / 100.0);
			const double Pull = FMath::Min(MachineSpec::DrawbarN, MachineSpec::TrackGrip * MachineSpec::OperatingKg * 9.81);
			const bool bTurning = FMath::Abs(Ahead(Rolled)) < 0.25 * FMath::Abs(Rolled.X - Rolled.Y);
			const double Newtons = Pull * FMath::Max(FMath::Abs(Levers.LeftTrack), FMath::Abs(Levers.RightTrack)) * (bTurning ? 0.5 * MachineSpec::GaugeM / Radius : 1.0);
			for (const double Part : { 1.0, 0.5, 0.25 })
			{
				if (GiveToTracks(After(Part * Rolled), Newtons, ArmAllowed, Dt))
				{
					Tracks[0].Speed *= Part;
					Tracks[1].Speed *= Part;
					ApplyPose();
					Go(Part * Rolled);
					TrackShare = FMath::Max(TrackShare, 0.8);
					return;
				}
			}
		}
		LimitTime = 0.5;
		// Or it may be the bucket that is up against something.
		bTrackLimit = !TracksClear(Rest);
	}
	Tracks[0].Speed = Tracks[1].Speed = 0.0;
}

void AExcavator::ResetBalance()
{
	FMachineWeight Weights[6];
	PlaceWeights(BoomLength, StickLength, BucketLength, Swing, Weights);
	// Whatever it stood on before may have been put back since. The next scan tells.
	TrackSoil = FTrackGround();
	TrackSoil.SetSite(Site);
	Scan = FSoilHeightfield();
	Body.Reset(FVector2D(GetActorLocation()) / 100.0, FMath::DegreesToRadians(GetActorRotation().Yaw), Weights, &TrackSoil);
	LastDriveSpeed = LiftTime = SlideTime = 0.0;
	DropSpeed = LiftedM = BucketSpeed = 0.0;
	for (double& Z : CornerZ) { Z = 0.0; }
}

bool AExcavator::IsInHardGround() const
{
	bool bIn = false;
	VisitOutline(BoomLength, StickLength, BucketLength, [&](const FVector2D& P, double HalfWidth)
	{
		for (const double Edge : { -HalfWidth, HalfWidth })
		{
			FVector World = GetActorTransform().TransformPosition(ToMachine(BucketX + Edge, P, Swing));
			double HardZ = Home.GetLocation().Z;
			if ((!Pit.IsValid() || Pit->GetHardGround(World, HardZ)) && World.Z < HardZ)
			{
				bIn |= World.Z < HardZ - PressCm;
				World.Z = HardZ;
			}
			bIn |= Pit.IsValid() && Pit->Overrun(World, false) > 0.0;
		}
	});
	return bIn;
}

void AExcavator::Strain(double Dt, const FExcavatorLevers& Levers, const FVector& BucketVelocity)
{
	Damage.Update(Dt);
	for (int32 Joint = 0; Joint < 4; ++Joint)
	{
		// A valve sheds a short jolt, so wear follows the load more slowly than the valve does.
		const double Share = LoadShare(Joint, Loads[Joint]);
		StrainShare[Joint] += (1.0 - FMath::Exp(-Dt / 0.12)) * (Share - StrainShare[Joint]);
		Damage.Overload(Joint, FMath::Min(StrainShare[Joint], Share), Dt);
	}
	const bool bDug = IsBucketInGround();
	if (bDug && FMath::Abs(Levers.SwingRight) > 0.2)
	{
		Damage.SwingInGround(FMath::Abs(Loads[3]) / (MachineSpec::SwingTorqueKNm * 1000.0), Dt);
	}
	const double Drive = 0.5 * (Tracks[0].Speed + Tracks[1].Speed);
	if (bDug && Drive != 0.0)
	{
		FVector Force, Torque;
		GetBucketLoad(Force, Torque);
		Damage.DigWithTracks(-FMath::Sign(Drive) * (Force | GetActorForwardVector()) / MachineSpec::DrawbarN, Dt);
	}

	// The arm lifted the tracks and let them fall.
	double Fastest = 0.0;
	for (int32 I = 0; I < 4; ++I)
	{
		const FVector Corner(I < 2 ? 200.0 : -240.0, I % 2 ? TrackAcross : -TrackAcross, 0.0);
		const double Z = GetActorTransform().TransformPosition(Corner).Z;
		if (CornerZ[I] != 0.0)
		{
			Fastest = FMath::Max(Fastest, (CornerZ[I] - Z) / 100.0 / Dt);
		}
		CornerZ[I] = Z;
	}
	DropSpeed = FMath::Max(Fastest, DropSpeed * FMath::Exp(-Dt / 0.1));
	const double Lift = Body.GetLift();
	if (IsDriving())
	{
		LiftedM = 0.0;
	}
	else if (Lift > 0.08)
	{
		LiftedM = FMath::Max(LiftedM, Lift);
	}
	else if (LiftedM > 0.0 && Lift < 0.03)
	{
		Damage.Drop(DropSpeed);
		Sound->Hit(TEXT("Slam"), DropSpeed, GetActorLocation(), 0.8);
		Knock = FMath::Max(Knock, FMath::Min(1.0, DropSpeed));
		LiftedM = 0.0;
	}
	BucketSpeed = BucketVelocity.Size();
}

void AExcavator::FindLeak(int32 Joint, FVector& OutAt, FVector& OutAlong) const
{
	const double BoomAngle = BoomLinkage.AngleAt(BoomLength), StickAngle = StickLinkage.AngleAt(StickLength), BucketAngle = BucketLinkage.AngleAt(BucketLength);
	const auto About = [](const FVector2D& P, const FVector2D& Pin, double Angle) { return Pin + Turn(P - Pin, Angle); };
	const auto OnBoom = [&](const FVector2D& P) { return About(P, BoomLinkage.Joint, BoomAngle); };
	const auto OnStick = [&](const FVector2D& P) { return OnBoom(About(P, StickLinkage.Joint, StickAngle)); };
	const FVector2D Base = Joint == 0 ? BoomLinkage.BasePin : Joint == 1 ? OnBoom(StickLinkage.BasePin) : OnStick(BucketLinkage.BasePin);
	const FVector2D Rod = Joint == 0 ? OnBoom(BoomLinkage.RodPin) : Joint == 1 ? OnStick(StickLinkage.RodPin) : OnStick(About(BucketLinkage.RodPin, BucketLinkage.Joint, BucketAngle));
	const FVector2D Way = (Rod - Base).GetSafeNormal();
	// The seal sits where the rod comes out of the barrel. Oil leaves across the rod, on the side away from the arm.
	const FVector2D Out = (0.35 * Way + (Joint == 1 ? 1.0 : -1.0) * FVector2D(-Way.Y, Way.X)).GetSafeNormal();
	const FTransform& Machine = GetActorTransform();
	const FVector2D Seal = Base + BarrelReach[Joint] * Way;
	OutAt = Machine.TransformPosition(ToMachine(BucketX, Seal, Swing));
	OutAlong = (Machine.TransformPosition(ToMachine(BucketX, Seal + 100.0 * Out, Swing)) - OutAt).GetSafeNormal();
	// The boom's cylinders are a pair, one on each side of it.
	const FVector Side = (Machine.TransformPosition(ToMachine(BucketX + 1.0, Seal, Swing)) - OutAt).GetSafeNormal();
	const TCHAR* Barrels[3] = { TEXT("SM_polySurface817"), TEXT("SM_polySurface819"), TEXT("SM_polySurface820") };
	if (const UPrimitiveComponent* Barrel = Cast<UPrimitiveComponent>(FindPart(Barrels[Joint])))
	{
		OutAt += ((Barrel->Bounds.Origin - OutAt) | Side) * Side;
	}
}

void AExcavator::ShowBreak(double Dt)
{
	if (BrokenTime < 0.0)
	{
		return;
	}
	const EMachinePart Part = Damage.GetWorst();
	USiteEffects* Effects = USiteEffects::Get(GetWorld());
	const double Left = FMath::Exp(-BrokenTime / 1.5);
	if (Effects && Part < EMachinePart::SwingDrive)
	{
		FVector At, Along;
		FindLeak(int32(Part), At, Along);
		if (Pit.IsValid())
		{
			const FVector Middle = Pit->GetActorLocation();
			Effects->SetDugArea(FBox2D(FVector2D(Middle) - 0.5 * FVector2D(Pit->Soil->PitSize), FVector2D(Middle) + 0.5 * FVector2D(Pit->Soil->PitSize)));
		}
		Effects->SprayOil(At, Along, Left > 0.03 ? Left : 0.0, BrokenTime == 0.0, Dt);
	}
	else if (Effects && BrokenTime == 0.0)
	{
		for (int32 I = 0; I < 28; ++I)
		{
			const FVector Out = FRotator(0.0, 360.0 * I / 28.0, 0.0).Vector();
			Effects->Puff(GetActorLocation() + 190.0 * Out + FVector(0.0, 0.0, 25.0), 260.0 * Out + FVector(0.0, 0.0, 60.0), 110.0, 0.8);
		}
	}
	if (Part < EMachinePart::SwingDrive)
	{
		// Nothing holds the joint now but the oil still running out of it, so the arm comes down on its own weight.
		const FHydraulicLinkage* Linkages[3] = { &BoomLinkage, &StickLinkage, &BucketLinkage };
		double* Lengths[3] = { &BoomLength, &StickLength, &BucketLength };
		const int32 Joint = int32(Part);
		const double Way = FMath::Sign(WeightLoads(BoomLength, StickLength, BucketLength)[Joint]);
		const double Start = *Lengths[Joint], Allowed = Overrun() + 0.01;
		*Lengths[Joint] = FMath::Clamp(Start + Way * Dt * 0.4 * GetSpeeds().At(Joint, Way) * FMath::Min(1.0, BrokenTime / 0.5), Linkages[Joint]->MinLength, Linkages[Joint]->MaxLength);
		if (Overrun() > Allowed)
		{
			*Lengths[Joint] = Start;
		}
	}
	BrokenTime += Dt;
}

void AExcavator::CheckFailure()
{
	const TOptional<FString> Touched = FindTouch();
	if (Touched)
	{
		Job->Fail(TEXT("You touched the ") + *Touched);
	}
	else if (Damage.IsBroken())
	{
		BrokenTime = 0.0;
		Sound->Hit(Damage.GetWorst() < EMachinePart::SwingDrive ? TEXT("Burst") : TEXT("Slam"), 1.4, GetActorTransform().TransformPosition(FVector(250.0, 0.0, 250.0)));
		// The bang goes through the seat.
		SpringSpeed += FVector(FMath::FRandRange(-60.0, 60.0), FMath::FRandRange(-60.0, 60.0), 180.0);
		Job->Fail(FMachineDamage::GetFailure(Damage.GetWorst()), Damage.GetCause());
	}
	else if (FMath::RadiansToDegrees(Body.GetTilt()) > MaxTiltDegrees)
	{
		Job->Fail(TEXT("You leaned the machine too far"), FString::Printf(TEXT("Past %.0f degrees"), MaxTiltDegrees));
	}
	else if (Truck.IsValid() && Truck->IsParked() && GetPayloadKg() > 100.0 && Truck->IsOverCab(GetBucketLocation()))
	{
		Job->Fail(TEXT("You swung a load over the truck's cab"), TEXT("The driver is in there"));
	}
	if (Job->HasFailed())
	{
		BoomAxis.Speed = StickAxis.Speed = BucketAxis.Speed = SwingAxis.Speed = Tracks[0].Speed = Tracks[1].Speed = 0.0;
	}
}

void AExcavator::Balance(double Dt)
{
	FMachineWeight Weights[6];
	PlaceWeights(BoomLength, StickLength, BucketLength, Swing, Weights);
	const FTransform Start = GetActorTransform();
	const double GroundZ = Home.GetLocation().Z;
	FSoilPush Soil;
	Soil.At = Start.InverseTransformPosition(BucketFrame().GetLocation()) / 100.0;
	if (bSoilPushesBack && Pit.IsValid())
	{
		const FSoilLoad Load = Pit->Soil->GetLoad();
		Soil.Force = Load.Force;
		Soil.Torque = Load.Torque;
		Soil.PayloadKg = FMath::Max(0.0, Load.PayloadKg);
	}
	TArray<FPressPoint, TInlineAllocator<16>> Press;
	VisitOutline(BoomLength, StickLength, BucketLength, [&](const FVector2D& P, double HalfWidth)
	{
		if (HalfWidth != BucketHalfWidth)
		{
			return;
		}
		for (const double Edge : { -HalfWidth, HalfWidth })
		{
			const FVector At = ToMachine(BucketX + Edge, P, Swing);
			FPressPoint& Point = Press.AddDefaulted_GetRef();
			Point.At = At / 100.0;
			double HardZ = GroundZ;
			if (!Pit.IsValid() || Pit->GetHardGround(Start.TransformPosition(At), HardZ))
			{
				Point.GroundZ = (HardZ - GroundZ) / 100.0;
			}
		}
	});
	const double DriveNow = 0.5 * (Tracks[0].Speed + Tracks[1].Speed) / 100.0;
	const FVector2D DriveAccel = FVector2D(FRotator(0.0, Start.Rotator().Yaw, 0.0).Vector()) * FMath::Clamp((DriveNow - LastDriveSpeed) / FMath::Max(Dt, 1.0e-4), -4.0, 4.0);
	LastDriveSpeed = DriveNow;
	Body.Step(Dt, Weights, Soil, Press, DriveAccel, &TrackSoil);
	{
		// Loose dirt stays pressed where the tracks have been.
		const FVector Up = Body.GetRotation().GetUpVector();
		const FVector2D Ahead = FVector2D(Body.GetRotation().GetAxisX()).GetSafeNormal(), Slope = FVector2D(Up) / -Up.Z;
		for (const double Side : { -0.5, 0.5 })
		{
			const FVector At = Body.GetLocation() + Body.GetRotation().RotateVector(FMachineBalance::OnModel(FVector(0.0, Side * MachineSpec::GaugeM, 0.0)));
			TrackSoil.Press(At, Ahead, 0.5 * MachineSpec::RollerLengthM + 0.2, 0.5 * MachineSpec::TrackWidthM, Slope, GetWorld()->GetTimeSeconds());
		}
	}

	const auto Pose = [&] { return FTransform(Body.GetRotation(), Body.GetLocation() * 100.0 + FVector(0.0, 0.0, GroundZ), Start.GetScale3D()); };
	if (Body.GetSlideSpeed() > 0.02)
	{
		if (CountBlockedTrack(Pose(), Site.Get()) > CountBlockedTrack(Start, Site.Get()))
		{
			Body.StopSliding();
			LimitTime = 0.5;
			bTrackLimit = true;
		}
	}
	// Small slips happen all the time.
	// Rough ground leaves part of a track in the air too, so it only counts while the arm pushes down.
	const double PushedUp = Body.GetPressForce().Z + Soil.Force.Z + 9.81 * Soil.PayloadKg;
	LiftTime = Body.GetLift() > 0.03 && PushedUp > 15000.0 ? 0.4 : FMath::Max(0.0, LiftTime - Dt);
	GiveTime = FMath::Max(0.0, GiveTime - Dt);
	SlideTime = Body.GetSlideSpeed() > 0.05 ? 0.4 : FMath::Max(0.0, SlideTime - Dt);
	const FTransform To = Pose();
	if (!To.Equals(Start, 1.0e-5) && (FVector::Dist(To.GetLocation(), Start.GetLocation()) > 0.01 || To.GetRotation().AngularDistance(Start.GetRotation()) > 1.0e-5))
	{
		SetActorTransform(To);
	}
	if (Body.GetSlideSpeed() > 0.1)
	{
		SinceDust[0] += Body.GetSlideSpeed() * 100.0 * Dt;
		if (SinceDust[0] > 28.0)
		{
			SinceDust[0] = 0.0;
			if (USiteEffects* Effects = USiteEffects::Get(GetWorld()))
			{
				const double Side = FMath::RandBool() ? 164.0 : -164.0;
				Effects->Puff(To.TransformPosition(FVector(FMath::FRandRange(-250.0, 200.0), Side, 12.0)), FVector(0.0, 0.0, 35.0), 85.0, 0.5);
			}
		}
	}
}

void AExcavator::RollTracks(double Ahead, double Right)
{
	// Middle of each track across the machine, and where it lies on the ground, in centimeters from the swing center.
	constexpr double Across = TrackAcross, Width = 100.0 * MachineSpec::TrackWidthM, Middle = -100.0 * MachineSpec::ModelTrackBackM, Length = 484.0;
	constexpr double ShoePitch = 22.06;
	static const TCHAR* Meshes[2] = { TEXT("SM_tire1_pCylinder25"), TEXT("SM_tire1_pCylinder26") };
	USiteEffects* Effects = USiteEffects::Get(GetWorld());
	bRolling = false;
	for (int32 I = 0; I < 2; ++I)
	{
		const double Side = I == 0 ? -1.0 : 1.0;
		const double Moved = Ahead - Side * FMath::DegreesToRadians(Right) * Across;
		TrackTravel[I] += Moved;
		bRolling |= TrackTravel[I] != FrameTravel[I];
		double Offset = FMath::Fmod(TrackTravel[I], ShoePitch);
		Offset += Offset < 0.0 ? ShoePitch : 0.0;
		if (UPrimitiveComponent* Track = Cast<UPrimitiveComponent>(FindPart(Meshes[I])))
		{
			// Shoes, then wheels. Each is for now and last frame, so the renderer knows how they moved and keeps them sharp.
			Track->SetCustomPrimitiveDataVector4(0, FVector4(Offset, Offset - TrackTravel[I] + FrameTravel[I], TrackTravel[I], FrameTravel[I]));
		}
		SinceMark[I] += FMath::Abs(Moved);
		SinceDust[I] += FMath::Abs(Moved);
		if (!Effects)
		{
			continue;
		}
		const FTransform& Machine = GetActorTransform();
		if (SinceMark[I] > 6.0)
		{
			SinceMark[I] = 0.0;
			// A shoe on the ground stays where it is while the machine passes over it, so its bars are pressed in the same place each time.
			Effects->Press(EImprint::Track, FVector2D(Machine.TransformPosition(FVector(Middle, Side * Across, 0.0))), GetActorRotation().Yaw, Length, Width, ShoePitch, -TrackTravel[I]);
		}
		if (SinceDust[I] > 20.0)
		{
			SinceDust[I] = 0.0;
			// Shoes lift off at the trailing end, and that is where dirt falls from them.
			const FVector At = Machine.TransformPosition(FVector(Middle - FMath::Sign(Moved) * (0.5 * Length + 25.0), Side * (Across + FMath::FRandRange(-45.0, 45.0)), 15.0));
			Effects->Puff(At, FVector(0.0, 0.0, 30.0), 110.0, 0.75);
		}
	}
}

bool AExcavator::IsSwitchedOff() const
{
	return Job.IsValid() && Job->IsReportUp();
}

FMachineFeel AExcavator::GetFeel() const
{
	const double Dig = IsBucketInGround() ? FMath::Min(1.0, SoilForce / 100000.0) * FMath::Min(1.0, 2.0 * BucketSpeed) : 0.0;
	return FMachineFeel::From(Effort, FMath::Max3(StrainShare[0], StrainShare[1], StrainShare[2]), Dig, Knock, IsDriving() ? 0.0 : Body.GetLift());
}

void AExcavator::Rumble(double Dt)
{
	const FMachineFeel Feel = GetFeel();
	Knock *= FMath::Exp(-Dt / 0.12);
	APlayerController* Player = Cast<APlayerController>(GetController());
	const double Strength = CVarRumble.GetValueOnGameThread();
	const bool bWorking = Job.IsValid() && Job->GetStage() != EJobStage::Done && !ULoadingScreen::IsUp(GetWorld());
	if (!Player || !bOnGamepad || !bWorking || IsScripted() || Strength <= 0.0)
	{
		return;
	}
	// Each lasts a little longer than a frame, so the motors stop by themselves when nothing asks for more.
	constexpr float Seconds = 0.1f;
	FeelHandles[0] = Player->PlayDynamicForceFeedback(float(Strength * Feel.Rumble), Seconds, true, false, true, false, EDynamicForceFeedbackAction::Start, FeelHandles[0]);
	FeelHandles[1] = Player->PlayDynamicForceFeedback(float(Strength * Feel.Buzz), Seconds, false, true, false, true, EDynamicForceFeedbackAction::Start, FeelHandles[1]);
}

void AExcavator::MakeSound(double Dt, const FExcavatorLevers& Levers)
{
	Sound->SetInCab(View == EExcavatorView::Operator);
	Sound->SetMuted(ULoadingScreen::IsUp(GetWorld()));

	if (Job.IsValid() && Job->GetStage() == EJobStage::Done)
	{
		// Nothing works any more, whatever it was doing when the job ended. The engine idles until the report, then runs down.
		for (const TCHAR* Name : { TEXT("EngineLoad"), TEXT("Hydraulics"), TEXT("Tracks"), TEXT("TrackSqueal"), TEXT("Dig"), TEXT("Pour") })
		{
			Sound->Loop(Name, 0.0, 1.0, GetActorLocation(), Dt);
		}
		Revs = 0.0;
		RestTime = 100.0;
		FallingKgS = 0.0;
		const FVector Hood = GetActorTransform().TransformPosition(FRotator(0.0, Swing, 0.0).RotateVector(FVector(-220.0, 0.0, 190.0)));
		Sound->Loop(TEXT("Engine"), IsSwitchedOff() ? 0.0 : 0.55, IsSwitchedOff() ? 0.45 : 1.0, Hood, IsSwitchedOff() ? 0.3 * Dt : Dt);
		Sound->Loop(TEXT("Wind"), 0.5, 1.0, GetActorLocation(), Dt);
		return;
	}

	const FCylinderSpeeds Speeds = GetSpeeds();
	const FMachineAxis* Axes[3] = { &BoomAxis, &StickAxis, &BucketAxis };
	// Oil on the move, as a share of what one cylinder takes at full speed.
	double Flow = 0.6 * FMath::Abs(SwingAxis.Speed) / SwingSpeed;
	for (int32 Joint = 0; Joint < 3; ++Joint)
	{
		Flow += FMath::Abs(Axes[Joint]->Speed) / Speeds.At(Joint, Axes[Joint]->Speed);
	}
	Flow = FMath::Min(Flow, 1.6);
	const double Drive = 0.5 * (FMath::Abs(Tracks[0].Speed) + FMath::Abs(Tracks[1].Speed)) / 100.0, Scrub = FMath::Abs(Tracks[0].Speed - Tracks[1].Speed) / 100.0;
	const bool bAsked = FMath::Max(FMath::Max3(FMath::Abs(Levers.BoomUp), FMath::Abs(Levers.StickOut), FMath::Abs(Levers.BucketCurl)), FMath::Max3(FMath::Abs(Levers.SwingRight), FMath::Abs(Levers.LeftTrack), FMath::Abs(Levers.RightTrack))) > 0.05;
	RestTime = bAsked ? 0.0 : RestTime + Dt;
	Revs = FMath::FInterpConstantTo(Revs, RestTime < 5.0 ? 1.0 : 0.0, Dt, RestTime < 5.0 ? 1.3 : 0.6);
	const double Load = bAsked ? FMath::Min(1.0, FMath::Max(Effort, Drive > 0.0 ? TrackShare : 0.0)) : 0.0;

	const FTransform& Machine = GetActorTransform();
	const auto OnHouse = [&](const FVector& At) { return Machine.TransformPosition(FRotator(0.0, Swing, 0.0).RotateVector(At)); };
	const FVector Hood = OnHouse(FVector(-220.0, 0.0, 190.0)), Pump = OnHouse(FVector(60.0, 0.0, 170.0)), Bucket = GetBucketLocation();
	// A governor holds the speed, so load is heard mostly as a deeper, louder note and a small drop.
	Sound->Loop(TEXT("Engine"), 0.55 + 0.3 * Revs, 1.0 + 0.55 * Revs - 0.12 * Load, Hood, Dt);
	Sound->Loop(TEXT("EngineLoad"), 0.75 * Revs * Load, 1.0 + 0.2 * Revs - 0.1 * Load, Hood, Dt);
	// The valve starts to sing before it opens all the way, which is the operator's cue to ease off.
	const double Sing = IsGivingWay() ? 1.0 : FMath::Min(1.0, 1.6 * GetFeel().Buzz);
	const double Running = 0.5 * FMath::Sqrt(FMath::Min(1.0, Flow));
	Sound->Loop(TEXT("Hydraulics"), FMath::Lerp(Running, 0.9, Sing), FMath::Lerp(0.75 + 0.3 * Flow, 1.5, Sing), Pump, Dt);
	Sound->Loop(TEXT("Tracks"), FMath::Min(1.0, 1.1 * FMath::Sqrt(Drive)), 0.7 + 0.3 * Drive, GetActorLocation(), Dt);
	Sound->Loop(TEXT("TrackSqueal"), FMath::Min(0.7, 0.6 * Scrub), 0.8 + 0.2 * Drive, GetActorLocation(), Dt);
	const bool bDigs = IsBucketInGround();
	Sound->Loop(TEXT("Dig"), bDigs ? FMath::Min(2.0, 1.7 * FMath::Sqrt(BucketSpeed) * (0.6 + SoilForce / 100000.0)) : 0.0, 0.88 + 0.12 * FMath::Min(BucketSpeed, 1.5), Bucket, Dt);
	Sound->Loop(TEXT("Pour"), FMath::Min(1.2, FallingKgS / 600.0), 0.9, Bucket, Dt);
	Sound->Loop(TEXT("Wind"), 0.5, 1.0, Bucket, Dt);
	SinceScrape += Dt;
	if (LimitTime > 0.0 && !bTrackLimit && BucketSpeed > 0.25 && SinceScrape > 2.6)
	{
		SinceScrape = 0.0;
		Sound->Hit(TEXT("Scrape"), 0.5 * FMath::Min(BucketSpeed, 1.2), Bucket);
	}
}

void AExcavator::DustFromBucket(double Dt)
{
	const double Now = FMath::Max(0.0, GetPayloadKg());
	SpilledKg = GetBucketHeight() > 30.0 ? SpilledKg + FMath::Max(0.0, LastPayloadKg - Now) : 0.0;
	if (Dt > 0.0)
	{
		FallingKgS = FMath::FInterpTo(FallingKgS, GetBucketHeight() > 30.0 ? FMath::Max(0.0, LastPayloadKg - Now) / Dt : 0.0, Dt, 6.0);
	}
	LastPayloadKg = Now;
	constexpr double KgPerPuff = 70.0;
	if (SpilledKg > KgPerPuff)
	{
		SpilledKg = 0.0;
		if (USiteEffects* Effects = USiteEffects::Get(GetWorld()))
		{
			Effects->Puff(GetBucketLocation() + FVector(FMath::FRandRange(-60.0, 60.0), FMath::FRandRange(-60.0, 60.0), -110.0), FVector(0.0, 0.0, -60.0), 130.0, 0.6);
		}
	}
}

void AExcavator::TrickleFromBucket(double Dt)
{
	const FTransform Frame = BucketFrame(), Before = TrickleFrame;
	TrickleFrame = Frame;
	const double Height = GetBucketHeight();
	SinceDug = Height < 5.0 ? 0.0 : SinceDug + Dt;
	const double Fill = Job.IsValid() ? FMath::Min(1.0, Job->FillFactor(FMath::Max(0.0, GetPayloadKg()))) : 0.0;
	USiteEffects* Effects = USiteEffects::Get(GetWorld());
	if (!Effects || Dt <= 0.0 || Height < 5.0 || Fill < 0.15)
	{
		return;
	}
	// Along the rim, in the bucket's own frame: the lip between the teeth, and up both side edges.
	static const FVector Rim[] = { { -102, -50, -52 }, { -102, 0, -52 }, { -102, 50, -52 }, { -84, -79, -28 }, { -60, -79, 8 }, { -34, -79, 48 }, { -84, 79, -28 }, { -60, 79, 8 }, { -34, 79, 48 } };
	constexpr int32 Num = UE_ARRAY_COUNT(Rim);
	double Lowest = UE_BIG_NUMBER, Total = 0.0, Flow[Num];
	for (const FVector& P : Rim)
	{
		Lowest = FMath::Min(Lowest, Frame.TransformPosition(P).Z);
	}
	for (int32 I = 0; I < Num; ++I)
	{
		// It runs to the lowest part of the rim, in a few streams that come and go.
		const double Above = Frame.TransformPosition(Rim[I]).Z - Lowest;
		Flow[I] = FMath::Exp(-Above / 45.0) * FMath::Max(0.0, 0.35 + 1.6 * FMath::PerlinNoise1D(float(1.1 * GetWorld()->GetTimeSeconds() + 17.3 * I)));
		Total += Flow[I];
	}
	// Most of the loose dirt comes off as the bucket leaves the ground, and then whatever the motion shakes free.
	const double Shake = FMath::Min(1.0, (Frame.GetLocation() - Before.GetLocation()).Size() / Dt / 250.0);
	OwedGrains += 3600.0 * Fill * (0.05 + 0.45 * Shake + 0.6 * FMath::Exp(-SinceDug / 1.6)) * FMath::Min(1.0, Total) * Dt;
	for (; OwedGrains >= 1.0; OwedGrains -= 1.0)
	{
		double Pick = FMath::FRand() * Total;
		int32 I = 0;
		while (I < Num - 1 && Pick > Flow[I])
		{
			Pick -= Flow[I++];
		}
		// Narrow ropes, thicker in the middle. Spread over the frame's motion, or they fall in clumps.
		const auto Spread = [] { return FMath::FRandRange(-1.0, 1.0) * FMath::FRand(); };
		const FVector Local = Rim[I] + FVector(9.0 * Spread(), (I < 3 ? 26.0 : 3.0) * Spread(), 9.0 * Spread());
		const FVector Now = Frame.TransformPosition(Local), Then = Before.TransformPosition(Local), Velocity = (Now - Then) / Dt;
		const double Ago = FMath::FRand() * Dt;
		Effects->DropGrain(Now - Velocity * Ago - FVector(0.0, 0.0, 490.0 * Ago * Ago), 0.9 * Velocity + 14.0 * FMath::VRand() - FVector(0.0, 0.0, 981.0 * Ago));
	}
}

FTransform AExcavator::BucketFrame() const
{
	const USceneComponent* Bucket = FindPart(TEXT("Bucket"));
	if (!Bucket)
	{
		return FTransform::Identity;
	}
	// The soil's bucket faces +X where the model faces +Y.
	const FVector2f Origin = FSoilBucketShape::ExcavatorOriginCm();
	const FTransform Local(FRotator(0, 90, 0), FVector(BucketX, Origin.X, Origin.Y) - BucketPivot);
	return Local * Bucket->GetComponentTransform();
}

double AExcavator::GetPayloadKg() const
{
	return Pit.IsValid() ? Pit->Soil->GetLoad().PayloadKg : -1.0;
}

AExcavator::AExcavator()
	: BoomTravel(RestTravel(BoomLinkage))
	, StickTravel(RestTravel(StickLinkage))
	, BucketTravel(RestTravel(BucketLinkage))
{
	PrimaryActorTick.bCanEverTick = true;
	// Before the soil, so the soil sees where the bucket is this frame.
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	AutoPossessPlayer = EAutoReceiveInput::Player0;
	Sound = CreateDefaultSubobject<UMachineSound>(TEXT("Sound"));
	SetView(EExcavatorView(FMath::Clamp(CVarView.GetValueOnGameThread(), 0, 2)));
}

USceneComponent* AExcavator::FindPart(const TCHAR* PartName) const
{
	const TWeakObjectPtr<USceneComponent>* Part = Parts.Find(FName(PartName));
	return Part ? Part->Get() : nullptr;
}

void AExcavator::LoadStart()
{
	Parts.Reset();
	TInlineComponentArray<USceneComponent*> Found(this);
	for (USceneComponent* Part : Found)
	{
		Parts.Add(Part->GetFName(), Part);
		if (UPrimitiveComponent* Mesh = Cast<UPrimitiveComponent>(Part))
		{
			// The target drawn on the ground must not land on the bucket.
			Mesh->SetReceivesDecals(false);
			// The cylinders move the machine, not physics. Collision only finds out what it touches.
			Mesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Mesh->SetGenerateOverlapEvents(false);
		}
	}
	BoomLength = TravelToLength(BoomLinkage, BoomTravel);
	StickLength = TravelToLength(StickLinkage, StickTravel);
	BucketLength = TravelToLength(BucketLinkage, BucketTravel);
	Swing = SwingDegrees;
	BoomAxis = StickAxis = BucketAxis = SwingAxis = Tracks[0] = Tracks[1] = FMachineAxis();
	Gear = 1.0;
	bLowGear = false;
	FMemory::Memzero(Loads);
	FMemory::Memzero(Shares);
	ApplyPose();
}

void AExcavator::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	LoadStart();
}

void AExcavator::BeginPlay()
{
	Super::BeginPlay();
	Home = GetActorTransform();
	LoadStart();
	ResetBalance();
	for (ASoilPit* Found : TActorRange<ASoilPit>(GetWorld()))
	{
		Pit = Found;
		Pit->Soil->SetBucketShape(FSoilBucketShape::Excavator());
		break;
	}
	for (ADumpTruck* Found : TActorRange<ADumpTruck>(GetWorld()))
	{
		Truck = Found;
		// So the soil sees where the truck is this frame.
		AddTickPrerequisiteActor(Found);
		break;
	}
	for (AGradeJob* Found : TActorRange<AGradeJob>(GetWorld()))
	{
		Job = Found;
		break;
	}
	for (const AJobSite* Found : TActorRange<AJobSite>(GetWorld()))
	{
		// The site may not have built its own yet. The same seed gives the same layout.
		Site = Found->GetLayout() ? Found->GetLayout() : MakeShared<const FSiteLayout>(Found->Seed);
		break;
	}
	GradeScript = MakeShared<FGradeScript>();
	GoToStart(StartsInPlace());
	AddLidars();
}

void AExcavator::AddLidars()
{
	USceneComponent* House = FindPart(TEXT("House"));
	if (!House || !Pit.IsValid())
	{
		return;
	}
	// On a bracket off the front corner of the cab roof, on the door side, leaning out over the dig. Retrofit kits on real machines sit here.
	const FVector Mount(74, -34, 88);
	// The second one is under the boom, turning about an axis across it, so it looks down into a cut the roof's lidar sees only the far side of.
	// Research machines carry one there. The bucket and stick never come within a meter of it.
	const bool bOnBoom = IsLidarOnBoom();
	USceneComponent* Boom = FindPart(TEXT("Boom"));
	const FVector Mounts[2] = { Mount, bOnBoom ? FVector(-121, 200, 104) : FVector(-30, -34, 88) };
	const FRotator Aims[2] = { FRotator(-35, 105, 0), bOnBoom ? FRotator(-50, 90, 90) : FRotator(-35, 90, 0) };
	USceneComponent* const Parents[2] = { House, bOnBoom ? Boom : House };
	const FVector Pivots[2] = { HousePivot, bOnBoom ? BoomPivot : HousePivot };
	GroundMap = MakeShared<FLidarMap>();
	for (int32 I = 0; I < FMath::Max(1, UCabLidar::Count()); ++I)
	{
		Lidars[I] = NewObject<UCabLidar>(this, I == 0 ? TEXT("CabLidar") : TEXT("SecondLidar"));
		Lidars[I]->SetupAttachment(Parents[I]);
		// The scanned part of its turn faces the middle of the machine's reach, not straight ahead of the corner.
		Lidars[I]->SetRelativeLocationAndRotation(Mounts[I] - Pivots[I], Aims[I]);
		Lidars[I]->RegisterComponent();
		Lidars[I]->Start(*Pit, FindPart(TEXT("Bucket")), GroundMap.ToSharedRef(), I);
	}

	UStaticMesh* Round = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	const auto Finish = [&](const TCHAR* Like) { const UStaticMeshComponent* Part = Cast<UStaticMeshComponent>(FindPart(Like)); return Part ? Part->GetMaterial(0) : nullptr; };
	UMaterialInterface* Steel = Finish(TEXT("SM_polySurface825"));
	UMaterialInterface* Dark = Finish(TEXT("SM_polySurface821"));
	// From one end to the other, in model space.
	const auto Tube = [&](const FVector& From, const FVector& To, double Across, UMaterialInterface* Material, int32 On = 0)
	{
		UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(this);
		Part->SetupAttachment(Parents[On]);
		Part->SetStaticMesh(Round);
		Part->SetRelativeLocationAndRotation(0.5 * (From + To) - Pivots[On], FRotationMatrix::MakeFromZ(To - From).Rotator());
		Part->SetRelativeScale3D(FVector(Across, Across, (To - From).Size()) / 100.0);
		Part->SetMaterial(0, Material);
		Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Part->RegisterComponent();
		for (UCabLidar* Lidar : Lidars)
		{
			if (Lidar) { Lidar->HideComponent(Part); }
		}
	};
	const FVector Lean = FRotator(-35, 90, 0).RotateVector(FVector::UpVector);
	if (bOnBoom && Lidars[1])
	{
		// On its side, held by a bracket on the boom's underside.
		const FVector Side(1, 0, 0);
		Tube(Mounts[1] - Side * 4.5, Mounts[1] + Side * 4.5, 9.0, Dark, 1);
		Tube(Mounts[1] + Side * 4.5, Mounts[1] + Side * 8.0, 11.0, Steel, 1);
		Tube(Mounts[1] + Side * 6.5, Mounts[1] + Side * 6.5 + FVector(0, 0, 24), 5.0, Steel, 1);
	}
	for (int32 I = 0; I < (bOnBoom ? 1 : 2) && Lidars[I]; ++I)
	{
		Tube(Mounts[I] - Lean * 4.5, Mounts[I] + Lean * 4.5, 9.0, Dark);
		Tube(Mounts[I] - Lean * 8.0, Mounts[I] - Lean * 4.5, 11.0, Steel);
		Tube(FVector(I == 0 ? 68 : -24, -72, 89), Mounts[I] - Lean * 7.0, 4.0, Steel);
	}
	if (FSensorRecorder::IsAsked())
	{
		Recorder = MakeShared<FSensorRecorder>();
		// One beside each lidar. On the rail along the roof, the roof would be in the way.
		for (int32 I = 0; I < 2; ++I)
		{
			const FVector At = Mounts[I] + (I == 0 ? FVector(-16, 4, 4) : bOnBoom ? FVector(-16, 0, 0) : FVector(16, 4, 4));
			UCabCamera* Camera = NewObject<UCabCamera>(this, I == 0 ? TEXT("CabCamera") : TEXT("SecondCamera"));
			Camera->SetupAttachment(Parents[I]);
			Camera->SetRelativeLocationAndRotation(At - Pivots[I], I == 1 && bOnBoom ? FRotator(-50, 90, 0) : FRotator(-32, I == 0 ? 105 : 95, 0));
			Camera->RegisterComponent();
			Camera->Start(Pit->Soil, this, Truck.Get());
			Cameras.Add(Camera);
		}
	}
	// The rail along the roof's edge, its feet, and the arm that holds the lidar out in front.
	const FVector Front(68, -72, 89), Back(68, -226, 89);
	Tube(Back, Front, 10.0, Steel);
	for (const double Along : { 0.12, 0.88 })
	{
		const FVector Foot = FMath::Lerp(Back, Front, Along);
		Tube(Foot - FVector(0, 0, 14), Foot, 5.0, Dark);
		// A camera's lens, looking out to the side.
		const FVector Lens = FMath::Lerp(Back, Front, Along * 0.92 + 0.02);
		Tube(Lens, Lens + FVector(5.6, 0, 0), 5.0, Dark);
	}
}

void AExcavator::GoToStart(bool bAtWork)
{
	const int32 Asked = CVarStart.GetValueOnGameThread();
	StartNumber = 0;
	StartLevel = GetLevel();
	const bool bTrench = Job.IsValid() && Job->IsTrench();
	FTransform At = bTrench ? Job->GetWorkSpot(Home) : Home;
	// A trench is dug from one spot, so it starts there, unless a random start is asked for.
	if (!bAtWork && (bTrench ? Asked > 0 : Asked != 0) && Site && Pit.IsValid())
	{
		const int32 Number = Asked > 0 ? Asked : FMath::RandRange(1000, 9999);
		const FVector2D Center(Pit->GetActorLocation()), Half(0.5 * FVector2D(Pit->Soil->PitSize));
		if (Site->FindStart(Number, StartLevel, Home, FBox2D(Center - Half, Center + Half), At))
		{
			StartNumber = Number;
		}
	}
	SetActorTransform(At);
	Sense.Reset(GetSenseSeed());
	Route.Reset();
	bDroveIn = false;
	LoadStart();
	Damage.Reset();
	BrokenTime = -1.0;
	for (double& Speed : StrokeSpeed) { Speed = 0.0; }
	for (double& Held : HeldShare) { Held = 0.0; }
	for (double& Held : StrainShare) { Held = 0.0; }
	Knock = 0.0;
	for (double& Load : Loads) { Load = 0.0; }
	SlamSpeed[0] = SlamSpeed[1] = SlamHeld[0] = SlamHeld[1] = 0.0;
	ResetBalance();
	UE_LOG(LogTemp, Display, TEXT("START number=%d level=%d away_m=%.1f turned=%.0f"), StartNumber, GetStartLevel(), FVector::Dist2D(At.GetLocation(), Home.GetLocation()) / 100.0, FMath::FindDeltaAngleDegrees(Home.Rotator().Yaw, At.Rotator().Yaw));
}

void AExcavator::EndPlay(const EEndPlayReason::Type Reason)
{
	WriteLog();
	Recorder.Reset();
	Super::EndPlay(Reason);
}

void AExcavator::WriteLog()
{
	if (!Log.IsEmpty())
	{
		FFileHelper::SaveStringToFile(TEXT("time,boom_cm,stick_cm,bucket_cm,swing_deg,boom_v,stick_v,bucket_v,swing_v,soil_n,boom_n,stick_n,bucket_n,swing_nm,effort,payload_kg,truck_kg,pitch_deg,roll_deg,lift_cm,slide_mps,moved_x_cm,bucket_cm_up,drive_cms,track_n,truck_mm,truck_nose_deg,truck_lean_deg,camera_cm,up_cm,ground_deg,boom_held,stick_held,bucket_held,swing_held,gives,wear,strain,rumble,buzz\n") + Log, *(FPaths::ProjectSavedDir() / TEXT("MachineLog.csv")));
	}
}

FVector AExcavator::CylinderLoads(double Boom, double Stick, double Bucket, const FVector2D& Force, double Torque)
{
	// Virtual work: how the bucket moves for a small change in each cylinder.
	const auto Pose = [](const FVector& L)
	{
		const double BoomAngle = BoomLinkage.AngleAt(L.X), StickAngle = StickLinkage.AngleAt(L.Y), BucketAngle = BucketLinkage.AngleAt(L.Z);
		FVector2D P(FSoilBucketShape::ExcavatorOriginCm());
		P = BucketLinkage.Joint + Turn(P - BucketLinkage.Joint, BucketAngle);
		P = StickLinkage.Joint + Turn(P - StickLinkage.Joint, StickAngle);
		P = BoomLinkage.Joint + Turn(P - BoomLinkage.Joint, BoomAngle);
		return FVector(P.X, P.Y, BoomAngle + StickAngle + BucketAngle);
	};
	constexpr double Small = 0.01;
	FVector Out;
	for (int32 I = 0; I < 3; ++I)
	{
		FVector Low(Boom, Stick, Bucket), High = Low;
		Low[I] -= Small;
		High[I] += Small;
		const FVector Change = (Pose(High) - Pose(Low)) / (2.0 * Small);
		// Centimeters per centimeter, and radians per centimeter.
		Out[I] = Force.X * Change.X + Force.Y * Change.Y + Torque * Change.Z * 100.0;
	}
	return Out;
}

namespace
{
	/** Where the boom, stick and bucket balance, in the rest pose of the machine's side plane. Estimates. */
	const FVector2D BalancePoints[3] = { { 110, 140 }, { 455, 80 }, { 470, -165 } };

	/** Where they are now. Payload goes with the bucket. */
	void PlaceBalancePoints(double Boom, double Stick, double Bucket, FVector2D (&Out)[3])
	{
		const double Angles[3] = { AExcavator::BoomLinkage.AngleAt(Boom), AExcavator::StickLinkage.AngleAt(Stick), AExcavator::BucketLinkage.AngleAt(Bucket) };
		const FVector2D Joints[3] = { AExcavator::BoomLinkage.Joint, AExcavator::StickLinkage.Joint, AExcavator::BucketLinkage.Joint };
		for (int32 Part = 0; Part < 3; ++Part)
		{
			Out[Part] = BalancePoints[Part];
			for (int32 I = Part; I >= 0; --I)
			{
				Out[Part] = Joints[I] + Turn(Out[Part] - Joints[I], Angles[I]);
			}
		}
	}
}

void AExcavator::PlaceWeights(double Boom, double Stick, double Bucket, double SwingDegrees, FMachineWeight (&Out)[6])
{
	using namespace MachineSpec;
	FVector2D At[3];
	PlaceBalancePoints(Boom, Stick, Bucket, At);
	const FRotator Turned(0.0, SwingDegrees, 0.0);
	Out[0] = { FVector(0.0, 0.0, 0.5), UndercarriageKg, 1.4 };
	Out[1] = { Turned.RotateVector(FVector(-HouseBackM, 0.0, 1.9)), HouseKg, 1.2 };
	Out[2] = { Turned.RotateVector(FVector(-CounterweightM, 0.0, 1.7)), CounterweightKg, 0.8 };
	constexpr double Spread[3] = { 1.9, 0.8, 0.5 };
	for (int32 Part = 0; Part < 3; ++Part)
	{
		Out[3 + Part] = { ToMachine(BucketX, At[Part], SwingDegrees) / 100.0, ArmKg[Part], Spread[Part] };
	}
}

FVector AExcavator::WeightLoads(double Boom, double Stick, double Bucket)
{
	// How the arm's height energy changes with each cylinder's length.
	constexpr double Small = 0.01, Gravity = 9.81;
	FVector Out = FVector::ZeroVector;
	for (int32 I = 0; I < 3; ++I)
	{
		FVector Low(Boom, Stick, Bucket), High = Low;
		Low[I] -= Small;
		High[I] += Small;
		FVector2D Below[3], Above[3];
		PlaceBalancePoints(Low.X, Low.Y, Low.Z, Below);
		PlaceBalancePoints(High.X, High.Y, High.Z, Above);
		for (int32 Part = 0; Part < 3; ++Part)
		{
			Out[I] -= MachineSpec::ArmKg[Part] * Gravity * (Above[Part].Y - Below[Part].Y) / (2.0 * Small);
		}
	}
	return Out;
}

double AExcavator::SwingInertia(double Boom, double Stick, double Bucket, double PayloadKg)
{
	using namespace MachineSpec;
	FVector2D At[3];
	PlaceBalancePoints(Boom, Stick, Bucket, At);
	double Sum = CounterweightKg * FMath::Square(CounterweightM) + HouseKg * FMath::Square(HouseM);
	for (int32 Part = 0; Part < 3; ++Part)
	{
		const double Kg = ArmKg[Part] + (Part == 2 ? FMath::Max(0.0, PayloadKg) : 0.0);
		Sum += Kg * FMath::Square((At[Part].X - HousePivot.Y) / 100.0);
	}
	// The boom is long enough that its own length counts.
	const double Level = 6.5 * FMath::Cos(BoomLinkage.AngleAt(Boom) + 0.36);
	return Sum + ArmKg[0] * Level * Level / 12.0;
}

void AExcavator::GetBucketLoad(FVector& OutForce, FVector& OutTorque) const
{
	const FSoilLoad Load = Pit.IsValid() ? Pit->Soil->GetLoad() : FSoilLoad();
	OutForce = Load.Force + Body.GetPressForce();
	OutTorque = Load.Torque + Body.GetPressTorque();
}

void AExcavator::UpdateLoads(double Dt)
{
	const FVector Weight = WeightLoads(BoomLength, StickLength, BucketLength);
	double Now[4] = { Weight.X, Weight.Y, Weight.Z, 0.0 };
	SoilForce = 0.0;
	if (bSoilPushesBack && Pit.IsValid())
	{
		FVector Force, Torque;
		GetBucketLoad(Force, Torque);
		SoilForce = Force.Size();
		const USceneComponent* House = FindPart(TEXT("House"));
		const FVector Up = House->GetComponentQuat().GetUpVector();
		const FVector Forward = House->GetComponentQuat().RotateVector(FVector::YAxisVector);
		const FVector Cylinders = CylinderLoads(BoomLength, StickLength, BucketLength,
			FVector2D(Force | Forward, Force | Up), Torque | (Forward ^ Up));
		const FVector Arm = (BucketFrame().GetLocation() - House->GetComponentLocation()) / 100.0;
		Now[0] += Cylinders.X;
		Now[1] += Cylinders.Y;
		Now[2] += Cylinders.Z;
		Now[3] = ((Arm ^ Force) + Torque) | Up;
	}
	// Soil force is noisy from frame to frame.
	const double Blend = 1.0 - FMath::Exp(-Dt / 0.02);
	for (int32 I = 0; I < 4; ++I)
	{
		Loads[I] += Blend * (Now[I] - Loads[I]);
	}
}

void AExcavator::ApplyPose()
{
	USceneComponent* House = FindPart(TEXT("House"));
	USceneComponent* Boom = FindPart(TEXT("Boom"));
	USceneComponent* Stick = FindPart(TEXT("Stick"));
	USceneComponent* Bucket = FindPart(TEXT("Bucket"));
	if (!House || !Boom || !Stick || !Bucket)
	{
		return;
	}
	House->SetRelativeRotation(FRotator(0.0, Swing, 0.0));
	const double BoomAngle = BoomLinkage.AngleAt(BoomLength);
	const double StickAngle = StickLinkage.AngleAt(StickLength);
	const double BucketAngle = BucketLinkage.AngleAt(BucketLength);
	Boom->SetRelativeRotation(FQuat(FVector::XAxisVector, BoomAngle));
	Stick->SetRelativeRotation(FQuat(FVector::XAxisVector, StickAngle));
	Bucket->SetRelativeRotation(FQuat(FVector::XAxisVector, BucketAngle));
	PoseCylinder(BoomLinkage, BoomAngle, House, Boom, HousePivot, 0, 4);
	PoseCylinder(StickLinkage, StickAngle, Boom, Stick, BoomPivot, 4, 2);
	PoseCylinder(BucketLinkage, BucketAngle, Stick, Bucket, StickPivot, 6, 2);
}

void AExcavator::PoseCylinder(const FHydraulicLinkage& Linkage, double Angle, USceneComponent* Parent, USceneComponent* Joint, const FVector& ParentPivot, int32 FirstPart, int32 NumParts)
{
	// Work in the frame of the part that holds the barrel.
	const FVector2D Origin = Side(ParentPivot);
	const FVector2D Base = Linkage.BasePin - Origin;
	const FVector2D Rod = Linkage.Joint - Origin + Turn(Linkage.RodPin - Linkage.Joint, Angle);
	const double Direction = FMath::Atan2(Rod.Y - Base.Y, Rod.X - Base.X);
	for (int32 I = FirstPart; I < FirstPart + NumParts; ++I)
	{
		const FCylinderPart& Part = CylinderParts[I];
		USceneComponent* Mesh = FindPart(Part.Name);
		if (!Mesh)
		{
			continue;
		}
		// Slide the mesh so its axis runs through both pins.
		const double MeshDirection = FMath::DegreesToRadians(Part.Degrees);
		const FVector2D Axis(FMath::Cos(MeshDirection), FMath::Sin(MeshDirection));
		const FVector2D RestPin = Part.bRod ? Linkage.RodPin : Linkage.BasePin;
		const FVector2D Anchor = Part.Point + Axis * FVector2D::DotProduct(RestPin - Part.Point, Axis);
		const FVector2D Offset = (Part.bRod ? Rod : Base) - Turn(Anchor, Direction - MeshDirection);
		FTransform Pose(FQuat(FVector::XAxisVector, Direction - MeshDirection), FVector(-ParentPivot.X, Offset.X, Offset.Y));
		if (Mesh->GetAttachParent() == Joint)
		{
			Pose = Pose.GetRelativeTransform(Joint->GetRelativeTransform());
		}
		Mesh->SetRelativeTransform(Pose);
	}
}

bool AExcavator::IsAsked(const APlayerController& Player, EOperatorCommand Command)
{
	const auto Pressed = [&](const FKey& Key, const FKey& Button) { return Player.WasInputKeyJustPressed(Key) || Player.WasInputKeyJustPressed(Button); };
	if (ULoadingScreen::IsUp(Player.GetWorld()))
	{
		return false;
	}
	switch (Command)
	{
	// Only on the report, where the truck has nothing left to do.
	case EOperatorCommand::Restart: return Pressed(EKeys::Enter, EKeys::Gamepad_FaceButton_Bottom);
	case EOperatorCommand::Overlay: return Pressed(EKeys::G, EKeys::Gamepad_FaceButton_Left);
	case EOperatorCommand::Truck: return Pressed(EKeys::T, EKeys::Gamepad_FaceButton_Bottom);
	case EOperatorCommand::Assist: return Pressed(EKeys::F, EKeys::Gamepad_FaceButton_Right);
	case EOperatorCommand::Lidar: return Pressed(EKeys::L, EKeys::Gamepad_Special_Left);
	case EOperatorCommand::NextView: return Player.WasInputKeyJustPressed(EKeys::Gamepad_FaceButton_Top);
	case EOperatorCommand::Pause: return Pressed(EKeys::Escape, EKeys::Gamepad_Special_Right);
	default: return false;
	}
}

void AExcavator::Do(EOperatorCommand Command)
{
	if (Command == EOperatorCommand::Finish && Job.IsValid())
	{
		Job->Finish();
	}
	const bool bByLidar = Command == EOperatorCommand::WatchByLidar, bWatch = bByLidar || Command == EOperatorCommand::WatchScript;
	if (bWatch)
	{
		// Watch the script do the job, or take the levers back if it already does it this way.
		const bool bTakeBack = IsScripted() && IsScriptedBySensors() == bByLidar;
		CVarMachineDemo->Set(bTakeBack ? 0 : 3, ECVF_SetByConsole);
		CVarSense->Set(int32(bByLidar && !bTakeBack ? ESenseBy::LidarAndBucket : ESenseBy::PerfectGround), ECVF_SetByConsole);
	}
	if (!bWatch && Command != EOperatorCommand::Restart)
	{
		return;
	}
	// First, because it picks the next dig, and where the machine stands depends on it.
	if (Job.IsValid())
	{
		Job->Restart();
	}
	GoToStart(StartsInPlace());
	if (USiteEffects* Effects = USiteEffects::Get(GetWorld()))
	{
		Effects->ClearMarks();
		Effects->ClearOil();
	}
	DemoTime = 0.0;
	DemoLoads = 0;
	if (Recorder)
	{
		// The last one is closed first.
		Recorder.Reset();
		Recorder = MakeShared<FSensorRecorder>();
	}
	GradeScript->Reset();
	if (Pit.IsValid())
	{
		Pit->ResetSoil();
	}
	if (Truck.IsValid())
	{
		Truck->Reset();
	}
}

FExcavatorLevers AExcavator::ReadLevers(const APlayerController& Player) const
{
	// The report uses some of the same keys.
	if (ULoadingScreen::IsUp(GetWorld()) || (Job.IsValid() && Job->GetStage() == EJobStage::Done))
	{
		return FExcavatorLevers();
	}
	// A key is all or nothing, which is too coarse to finish a grade. Shift eases the levers.
	const double KeyLever = Player.IsInputKeyDown(EKeys::LeftShift) || Player.IsInputKeyDown(EKeys::RightShift) ? 0.3 : 1.0;
	const auto Keys = [&](const FKey& Plus, const FKey& Minus) { return KeyLever * (double(Player.IsInputKeyDown(Plus)) - double(Player.IsInputKeyDown(Minus))); };
	const auto Pad = [&](const FKey& Key)
	{
		// The only dead zone. It also keeps one lever still while the other on the same stick moves.
		constexpr double DeadZone = 0.15;
		const double V = Player.GetInputAnalogKeyState(Key);
		// Squared, for fine control near the centre.
		return FMath::Sign(V) * FMath::Square(FMath::Max(0.0, (FMath::Abs(V) - DeadZone) / (1.0 - DeadZone)));
	};
	const auto Mix = [](double A, double B) { return FMath::Clamp(A + B, -1.0, 1.0); };
	FExcavatorLevers Out;
	// ISO layout. On a gamepad, pushing the right stick forward lowers the boom, as in a real cab.
	// FSceneViewport flips this one axis, so forward arrives as negative.
	const double Across = Mix(Keys(EKeys::D, EKeys::A), Pad(EKeys::Gamepad_LeftX));
	const double Ahead = Mix(Keys(EKeys::W, EKeys::S), Pad(EKeys::Gamepad_LeftY));
	const bool bTracks = Player.IsInputKeyDown(EKeys::SpaceBar);
	Out.SwingRight = bTracks ? 0.0 : Across;
	Out.StickOut = bTracks ? 0.0 : Ahead;
	// Each hand has one track, like the pedals in a cab. The trigger is how hard, and holding the bumper above it is backward.
	const auto Track = [&](const FKey& Trigger, const FKey& Back) { return Player.IsInputKeyDown(Back) ? -Pad(Trigger) : Pad(Trigger); };
	Out.LeftTrack = Mix(bTracks ? Mix(Ahead, Across) : 0.0, Track(EKeys::Gamepad_LeftTriggerAxis, EKeys::Gamepad_LeftShoulder));
	Out.RightTrack = Mix(bTracks ? Mix(Ahead, -Across) : 0.0, Track(EKeys::Gamepad_RightTriggerAxis, EKeys::Gamepad_RightShoulder));
	Out.BoomUp = Mix(Keys(EKeys::Up, EKeys::Down), Pad(EKeys::Gamepad_RightY));
	Out.BucketCurl = Mix(Keys(EKeys::Left, EKeys::Right), -Pad(EKeys::Gamepad_RightX));
	return Out;
}

FExcavatorLevers AExcavator::DriveIn()
{
	const FVector2D Here(GetActorLocation()), To(Home.GetLocation()), Ahead(Home.GetUnitAxis(EAxis::X));
	if (Route.IsEmpty() && Site)
	{
		// Comes in from behind, turning first where its tail has room to go all the way around.
		const FVector2D Aside = Ahead.GetRotated(90.0);
		FVector2D Behind = To - 450.0 * Ahead;
		double Nearest = UE_BIG_NUMBER;
		for (double Back = 450.0; Back <= 1000.0; Back += 50.0)
		{
			for (double Side = -300.0; Side <= 300.0; Side += 50.0)
			{
				const FVector2D Spot = To - Back * Ahead + Side * Aside;
				const double Cost = Back + 2.0 * FMath::Abs(Side);
				if (Cost < Nearest && Site->HasRoom(Spot, 420.0))
				{
					Nearest = Cost;
					Behind = Spot;
				}
			}
		}
		Route = Site->FindRoute(Here, Behind);
		UE_LOG(LogTemp, Display, TEXT("ROUTE start=%d places=%d from=%.0f,%.0f turning at %.0f,%.0f"), StartNumber, Route.Num(), Here.X, Here.Y, Behind.X, Behind.Y);
		Route.Add(To);
	}
	FExcavatorLevers Out;
	// Bucket tucked in and off the ground.
	Out.BoomUp = FMath::Clamp((330.0 - BoomLength) / 12.0, -1.0, 1.0);
	Out.StickOut = -FMath::Clamp((385.0 - StickLength) / 12.0, -1.0, 1.0);
	Out.BucketCurl = FMath::Clamp((322.0 - BucketLength) / 12.0, -1.0, 1.0);
	if (GetBucketHeight() < 60.0)
	{
		return Out;
	}
	const auto Steer = [&](double Degrees, double Forward)
	{
		const double Turn = FMath::Clamp(Degrees / 20.0, -1.0, 1.0);
		Out.LeftTrack = FMath::Clamp(Forward + Turn, -1.0, 1.0);
		Out.RightTrack = FMath::Clamp(Forward - Turn, -1.0, 1.0);
	};
	const double Yaw = GetActorRotation().Yaw;
	// The arm points ahead where there is room for it, and otherwise the nearest way that is clear of the truck and the site's things.
	double Around = 0.0, Least = UE_BIG_NUMBER;
	const auto IsArmClear = [&](double Turn)
	{
		const FVector2D Way = FVector2D(1.0, 0.0).GetRotated(Yaw + Swing + Turn);
		// And its tail, which swings out the other way.
		if (Site && !Site->HasRoom(Here - 270.0 * Way, 130.0))
		{
			return false;
		}
		for (double Reach = 300.0; Reach <= 800.0; Reach += 100.0)
		{
			if (Site && !Site->HasRoom(Here + Reach * Way, 130.0))
			{
				return false;
			}
		}
		return true;
	};
	for (const double Side : { -1.0, 1.0 })
	{
		// Only as far as it can go without passing over anything, unless it is in the way already.
		const bool bClearNow = IsArmClear(0.0);
		for (double Turn = 0.0; Turn <= 180.0; Turn += 5.0)
		{
			const bool bClear = IsArmClear(Side * Turn);
			if (!bClear && bClearNow)
			{
				break;
			}
			const double Cost = Turn * 0.2 + FMath::Abs(FMath::FindDeltaAngleDegrees(0.0, Swing + Side * Turn));
			if (bClear && Cost < Least)
			{
				Least = Cost;
				Around = Side * Turn;
			}
		}
	}
	if (FMath::Abs(Around) < 5.0)
	{
		Around = Least < UE_BIG_NUMBER && FMath::Abs(Swing) < 5.0 ? -Swing : 0.0;
	}
	Out.SwingRight = FMath::Clamp(Around / 25.0, -1.0, 1.0);
	if (FMath::Abs(Around) > 25.0)
	{
		return Out;
	}
	if (Route.Num() > 1 && FVector2D::Distance(Here, Route[0]) < 60.0)
	{
		Route.RemoveAt(0);
	}
	const double Far = FVector2D::Distance(Here, Route[0]);
	if (Route.Num() == 1 && ((Route[0] - Here) | Ahead) < 5.0)
	{
		const double Off = FMath::FindDeltaAngleDegrees(Yaw, Home.Rotator().Yaw);
		if (FMath::Abs(Off) > 0.5)
		{
			Steer(4.0 * Off, 0.0);
		}
		else if (Tracks[0].Speed == 0.0 && Tracks[1].Speed == 0.0)
		{
			bDroveIn = true;
			UE_LOG(LogTemp, Display, TEXT("ROUTE done, off by %.0f cm and %.1f degrees, wear %.3f"), Far, Off, Damage.GetWear(Damage.GetWorst()));
		}
		return Out;
	}
	const double Off = FMath::FindDeltaAngleDegrees(Yaw, FMath::RadiansToDegrees(FMath::Atan2(Route[0].Y - Here.Y, Route[0].X - Here.X)));
	Steer(Off, FMath::Abs(Off) > 12.0 ? 0.0 : FMath::Clamp(Far / 150.0, 0.15, 0.8));
	return Out;
}

void AExcavator::Work(double Dt, const FExcavatorLevers& Levers)
{
	const FTransform Before = BucketFrame();
	LimitTime = FMath::Max(0.0, LimitTime - Dt);
	UpdateLoads(Dt);
	Effort = 0.0;
	// Load against each way a joint can be pushed, as a share of its strength. Load that helps doesn't count.
	// Soil force arrives a few frames late, so reacting to it at once makes the arm surge and stop over and over.
	const double Rise = FMath::Exp(-Dt / 0.15), Fall = FMath::Exp(-Dt / 0.4);
	for (int32 Joint = 0; Joint < 4; ++Joint)
	{
		for (int32 Way = 0; Way < 2; ++Way)
		{
			const double Strength = Joint < 3 ? MachineSpec::Cylinders[Joint].Force(MachineSpec::PressureMPa * 1.0e6, Way == 1) : MachineSpec::SwingTorqueKNm * 1000.0;
			const double Now = FMath::Clamp((Way == 1 ? -1.0 : 1.0) * Loads[Joint] / Strength, 0.0, 1.0);
			double& Share = Shares[Joint][Way];
			Share = Now + (Share - Now) * (Now > Share ? Rise : Fall);
		}
	}
	const auto Resistance = [&](int32 Joint, double Lever)
	{
		if (Lever == 0.0)
		{
			return 0.0;
		}
		const double Share = Shares[Joint][Lever > 0.0 ? 1 : 0];
		Effort = FMath::Max(Effort, Share);
		return Share;
	};
	// Moves one axis, easing to a stop where the bucket would run past a limit.
	const auto MoveWithin = [&](FMachineAxis& Axis, double& Position, double Lever, double MaxSpeed, double Accel, double Decel, double Min, double Max)
	{
		const FMachineAxis StartAxis = Axis;
		const double Start = Position;
		const double Allowed = Overrun() + 0.01;
		const bool bTooSteep = FMath::RadiansToDegrees(Body.GetTilt()) > MaxTiltDegrees;
		const double Lowest = bTooSteep ? GetBucketHeight() : 0.0;
		const int32 Swinging = &Axis == &SwingAxis ? 1 : 0;
		for (const double Try : { Lever, 0.0 })
		{
			Axis = StartAxis;
			const double Next = Axis.Step(Start, Try, MaxSpeed, Accel, Decel, Min, Max, Dt);
			// Where it would come to rest if the lever were let go now.
			Position = FMath::Clamp(Next + FMath::Sign(Axis.Speed) * FMath::Square(Axis.Speed) / (2.0 * Decel), Min, Max);
			const bool bClear = Overrun() <= Allowed && (!bTooSteep || GetBucketHeight() >= Lowest);
			// The arm is braked here so that it can't go through solid ground. An operator still on the lever would have hit it.
			const bool bSlams = !bClear && Try != 0.0 && FMath::Abs(Lever) > 0.3 && IsInHardGround();
			Position = Next;
			if (bSlams)
			{
				if (SinceSlam[Swinging] > 0.4)
				{
					SlamSpeed[Swinging] = BucketSpeed;
					SlamHeld[Swinging] = 0.0;
				}
				SinceSlam[Swinging] = 0.0;
				SlamHeld[Swinging] += Dt;
				if (SlamHeld[Swinging] > 0.1)
				{
					Damage.Slam(Swinging == 1, SlamSpeed[Swinging]);
					if (SlamSpeed[Swinging] > 0.3)
					{
						Sound->Clunk(0.45 * SlamSpeed[Swinging], GetBucketLocation());
						Knock = FMath::Max(Knock, FMath::Min(1.0, 0.45 * SlamSpeed[Swinging]));
					}
					SlamSpeed[Swinging] = 0.0;
				}
			}
			if (bClear)
			{
				return;
			}
			LimitTime = 0.5;
			bTrackLimit = false;
		}
		if (Overrun() > Allowed)
		{
			Position = Start;
			Axis.Speed = 0.0;
		}
	};
	for (double& Since : SinceSlam) { Since += Dt; }
	const FCylinderSpeeds Speeds = GetSpeeds();
	// Extending the stick cylinder pulls the stick in.
	const FVector Asked(Levers.BoomUp, -Levers.StickOut, Levers.BucketCurl);
	FVector AskedSpeed, AskedShare;
	for (int32 I = 0; I < 3; ++I)
	{
		AskedSpeed[I] = Asked[I] * Speeds.At(I, Asked[I]);
		AskedShare[I] = Shares[I][Asked[I] > 0.0 ? 1 : 0];
	}
	const bool bSwingSpeedingUp = Levers.SwingRight * SwingAxis.Speed > 0.0 && FMath::Abs(SwingAxis.Speed) < 0.95 * FMath::Abs(Levers.SwingRight) * SwingSpeed;
	// Driving and digging at once share the oil.
	// Each track runs off one of the two pumps.
	const double DriveOil = 0.5 * (FMath::Abs(Levers.LeftTrack) + FMath::Abs(Levers.RightTrack));
	const double Oil = 1.0 / FMath::Max(1.0, DriveOil + (DriveOil > 0.0 ? MachineSpec::OilShare(AskedSpeed) : 0.0));
	const double Pumps = Oil * MachineSpec::PumpShare(AskedSpeed, AskedShare, Levers.SwingRight != 0.0 ? FMath::DegreesToRadians(SwingAxis.Speed) : 0.0, bSwingSpeedingUp);
	const auto Move = [&](int32 Joint, FMachineAxis& Axis, double& Length, const FHydraulicLinkage& Linkage)
	{
		const double Lever = Asked[Joint], MaxSpeed = Speeds.At(Joint, Lever != 0.0 ? Lever : Axis.Speed);
		// Soil also stops the arm faster than its own brakes.
		const double Share = Resistance(Joint, Lever);
		// About 0.4 s to full speed and 0.25 s to stop.
		MoveWithin(Axis, Length, Lever * Pumps * MachineSpec::Relief(Share), MaxSpeed, MaxSpeed / 0.4, MaxSpeed / 0.25 * (1.0 + 4.0 * Share), Linkage.MinLength, Linkage.MaxLength);
		// Its cushion slows it at the end, so go by how fast it came in.
		StrokeSpeed[Joint] = FMath::Max(FMath::Abs(Axis.Speed) / MaxSpeed, StrokeSpeed[Joint] * FMath::Exp(-Dt / 0.3));
		const double Room = FMath::Min(Length - Linkage.MinLength, Linkage.MaxLength - Length);
		if (Room > 3.0)
		{
			bAtEnd[Joint] = false;
		}
		else if (Room < 0.2 && !bAtEnd[Joint])
		{
			bAtEnd[Joint] = true;
			if (Lever * (Length - 0.5 * (Linkage.MinLength + Linkage.MaxLength)) > 0.0 && FMath::Abs(Lever) > 0.7)
			{
				Damage.EndOfStroke(Joint, StrokeSpeed[Joint], GetPayloadKg() / 3000.0);
				Sound->Clunk(0.6 * StrokeSpeed[Joint], GetActorTransform().TransformPosition(FVector(300.0, 0.0, 250.0)));
				Knock = FMath::Max(Knock, 0.4 * StrokeSpeed[Joint]);
			}
		}
	};
	Move(0, BoomAxis, BoomLength, BoomLinkage);
	Move(1, StickAxis, StickLength, StickLinkage);
	Move(2, BucketAxis, BucketLength, BucketLinkage);

	// The motor's torque against everything it has to turn, starting and stopping.
	const double SwingAccel = FMath::RadiansToDegrees(MachineSpec::SwingTorqueKNm * 1000.0 / SwingInertia(BoomLength, StickLength, BucketLength, GetPayloadKg()));
	const double SwingShare = Resistance(3, Levers.SwingRight);
	MoveWithin(SwingAxis, Swing, Levers.SwingRight * MachineSpec::Relief(SwingShare), SwingSpeed, SwingAccel * (1.0 - 0.8 * SwingShare), SwingAccel * (1.0 + 4.0 * SwingShare), -1.0e9, 1.0e9);
	GiveWay(Dt);
	ShowBreak(Dt);
	ApplyPose();
	const FVector BucketVelocity = Dt > 0.0 ? (BucketFrame().GetLocation() - Before.GetLocation()) / 100.0 / Dt : FVector::ZeroVector;
	ReadGround();
	DriveTracks(Dt, Levers, Oil);
	Balance(Dt);
	if (Job.IsValid() && Job->GetStage() != EJobStage::Done && !ULoadingScreen::IsUp(GetWorld()))
	{
		if (Dt > 0.0)
		{
			Strain(Dt, Levers, BucketVelocity);
		}
		CheckFailure();
	}
}

void AExcavator::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// Below 30 fps the machine and soil run slower than real time together.
	const double Dt = FMath::Min(double(DeltaSeconds), 1.0 / 30.0);
	const int32 DemoKind = ULoadingScreen::IsUp(GetWorld()) ? 0 : CVarMachineDemo.GetValueOnGameThread();
	if (DemoKind != 0 && StartsInPlace() && StartNumber > 0)
	{
		GoToStart(true);
	}
	FExcavatorLevers Levers;
	if (const APlayerController* Player = Cast<APlayerController>(GetController()))
	{
		if (Job.IsValid() && Job->GetStage() == EJobStage::Done)
		{
			if (Job->CanRestart() && IsAsked(*Player, EOperatorCommand::Restart))
			{
				Do(EOperatorCommand::Restart);
			}
		}
		else if (Truck.IsValid() && IsAsked(*Player, EOperatorCommand::Truck))
		{
			Truck->StartTrip();
		}
		ReadView(*Player, Dt);
		Levers = ReadLevers(*Player);
		// The help shows the controls that were last used.
		for (const FKey& Key : { EKeys::W, EKeys::A, EKeys::S, EKeys::D, EKeys::Up, EKeys::Down, EKeys::Left, EKeys::Right, EKeys::SpaceBar })
		{
			bOnGamepad &= !Player->IsInputKeyDown(Key);
		}
		for (const FKey& Key : { EKeys::Gamepad_LeftX, EKeys::Gamepad_LeftY, EKeys::Gamepad_RightX, EKeys::Gamepad_RightY, EKeys::Gamepad_LeftTriggerAxis, EKeys::Gamepad_RightTriggerAxis })
		{
			bOnGamepad |= FMath::Abs(Player->GetInputAnalogKeyState(Key)) > 0.3;
		}
		for (const FKey& Key : { EKeys::Gamepad_FaceButton_Bottom, EKeys::Gamepad_FaceButton_Right, EKeys::Gamepad_FaceButton_Left, EKeys::Gamepad_FaceButton_Top, EKeys::Gamepad_LeftShoulder, EKeys::Gamepad_RightShoulder, EKeys::Gamepad_Special_Left, EKeys::Gamepad_Special_Right })
		{
			bOnGamepad |= Player->IsInputKeyDown(Key);
		}
		if (IsAsked(*Player, EOperatorCommand::Assist))
		{
			bAssistPressed = bAssist;
			bAssist = true;
			AssistPressTime = 0.0;
		}
		if (bAssistPressed)
		{
			// As with the trigger on a real joystick, hold it to work without the assist. A tap turns it off.
			AssistPressTime += Dt;
			if (!Player->IsInputKeyDown(EKeys::F) && !Player->IsInputKeyDown(EKeys::Gamepad_FaceButton_Right))
			{
				constexpr double Tap = 0.3;
				bAssist = AssistPressTime > Tap;
				bAssistPressed = false;
			}
		}
	}
	{
		const FCylinderSpeeds Top = GetSpeeds();
		Sense.Update(Dt, FMath::Max(FMath::Max(FMath::Abs(BoomAxis.Speed) / Top.At(0, BoomAxis.Speed), FMath::Abs(StickAxis.Speed) / Top.At(1, StickAxis.Speed)),
			FMath::Max(FMath::Abs(BucketAxis.Speed) / Top.At(2, BucketAxis.Speed), FMath::Abs(SwingAxis.Speed) / SwingSpeed)));
	}
	bAssisting = false;
	double AboveGrade = 0.0;
	const bool bAssistWorks = bAssist && !bAssistPressed && !IsScripted() && Job.IsValid() && Job->GetBucketAboveTarget(AboveGrade);
	const FVector Lengths(BoomLength, StickLength, BucketLength);
	if (!bAssistWorks || Levers.BucketCurl != 0.0 || !IsFollowingGrade(Levers, AboveGrade))
	{
		AssistTilt.Reset();
	}
	else if (!AssistTilt)
	{
		AssistTilt = BucketTilt(Lengths);
	}
	if (bAssistWorks)
	{
		const FExcavatorLevers Wanted = Levers;
		Levers = AssistLevers(Wanted, Lengths, FVector(BoomAxis.Speed, StickAxis.Speed, BucketAxis.Speed), GetSpeeds(), AboveGrade, AssistTilt);
		bAssisting = Levers.BoomUp != Wanted.BoomUp || Levers.StickOut != Wanted.StickOut || Levers.BucketCurl != Wanted.BucketCurl;
	}
	if (DemoKind == 12 && !bDroveIn)
	{
		Levers = DriveIn();
	}
	else if (DemoKind != 0 && IsScriptOnJob() && Job.IsValid())
	{
		const bool bPerfect = GetSenseBy() == ESenseBy::PerfectGround || !GroundMap;
		Levers = GradeScript->Update(Dt, *this, *Job, Truck.Get(), bPerfect ? GetPose() : GetMeasuredPose(), bPerfect ? Job->GetGround() : GroundMap->Ground);
	}
	else if (DemoKind != 0)
	{
		DemoTime += Dt;
		const TConstArrayView<FDemoKey> Script = DemoScript(DemoKind);
		if (DemoTime >= Script.Last().Until)
		{
			DemoTime = 0.0;
			// Two buckets, then the truck takes them away.
			if (++DemoLoads % 2 == 0 && Truck.IsValid())
			{
				Truck->StartTrip();
			}
		}
		if (Truck.IsValid() && !Truck->IsParked())
		{
			DemoTime = FMath::Min(DemoTime, Script[0].Until * 0.5);
		}
		const FDemoKey* Key = Script.GetData();
		while (DemoTime >= Key->Until)
		{
			++Key;
		}
		// Full lever until close, then ease off.
		const auto Toward = [](double Target, double Position, double Ease) { return FMath::Clamp((Target - Position) / Ease, -1.0, 1.0); };
		// Later buckets start from the hole the earlier ones left, so they dig deeper.
		const double Deeper = Key > Script.GetData() && Key < Script.GetData() + 3 ? FMath::Min(6.0 * DemoLoads, 12.0) : 0.0;
		Levers.BoomUp = Toward(Key->Boom - Deeper, BoomLength, 12.0);
		Levers.StickOut = -Toward(Key->Stick, StickLength, 12.0);
		Levers.BucketCurl = Toward(Key->Bucket, BucketLength, 12.0);
		Levers.SwingRight = Toward(Key->Swing, Swing, 25.0);
		Levers.LeftTrack = Levers.RightTrack = Key->Drive;
		if (Key->Boom < 0.0)
		{
			Levers.BoomUp = Levers.StickOut = Levers.BucketCurl = Levers.SwingRight = 0.0;
		}
	}

	const bool bFailed = Job.IsValid() && Job->HasFailed();
	if (bFailed)
	{
		// Everything stops where it is until the next try.
		Levers = FExcavatorLevers();
	}
	LastLevers = Levers;
	const FTransform BucketStart = BucketFrame();
	FrameTravel[0] = TrackTravel[0];
	FrameTravel[1] = TrackTravel[1];
	// In slices of at most 10 ms, so that contact with the ground works out the same at any frame rate.
	const int32 Slices = FMath::Max(1, FMath::CeilToInt(Dt / 0.01));
	for (int32 Slice = 0; Slice < Slices && (bFailed || !Job.IsValid() || !Job->HasFailed()); ++Slice)
	{
		Work(Dt / Slices, Levers);
	}
	TraceBucket();
	if (Recorder && Job.IsValid() && GroundMap && Lidars[0])
	{
		TArray<UCabLidar*, TInlineAllocator<2>> Scanning;
		for (int32 I = 0; I < UCabLidar::Count() && I < 2 && Lidars[I]; ++I) { Scanning.Add(Lidars[I]); }
		Recorder->Update(DeltaSeconds, *this, *Job, Scanning, ObjectPtrDecay(Cameras), *GroundMap);
	}
	DustFromBucket(Dt);
	TrickleFromBucket(Dt);
	MakeSound(Dt, Levers);
	Rumble(Dt);
	if (Pit.IsValid())
	{
		// The model's tracks, all the way round. Firm ground gives a little under them, and the soil there must not feel that.
		constexpr double Length = 484.0, ClearCm = 1.0;
		const UPrimitiveComponent* Track = Cast<UPrimitiveComponent>(FindPart(TEXT("SM_tire1_pCylinder25")));
		if (Track && TrackRadius <= 0.0)
		{
			TrackRadius = Track->CalcBounds(Track->GetComponentTransform().GetRelativeTransform(GetActorTransform())).BoxExtent.Z;
			UE_LOG(LogTemp, Display, TEXT("TRACK radius_cm=%.1f"), TrackRadius);
		}
		if (TrackRadius > 0.0)
		{
			const auto Frame = [&](double Side) { return FTransform(FVector(-100.0 * MachineSpec::ModelTrackBackM, Side * TrackAcross, TrackRadius + ClearCm)) * FTransform(GetActorQuat(), GetActorLocation()); };
			Pit->Soil->SetTracks(FVector(0.5 * Length - TrackRadius, TrackRadius, 50.0 * MachineSpec::TrackWidthM), { Frame(-1.0), Frame(1.0) }, { Tracks[0].Speed, Tracks[1].Speed });
		}
		Pit->MoveBucket(Dt, BucketStart, BucketFrame());
	}
	if (CVarMachineLog.GetValueOnGameThread() != 0)
	{
		LogTime += Dt;
		Log += FString::Printf(TEXT("%.4f,%.3f,%.3f,%.3f,%.3f,%.2f,%.2f,%.2f,%.2f,%.0f,%.0f,%.0f,%.0f,%.0f,%.3f,%.0f,%.0f,%.3f,%.3f,%.2f,%.3f,%.2f,%.2f,%.1f,%.0f,%.2f,%.3f,%.3f,%.2f,%.1f,%.1f,%.2f,%.2f,%.2f,%.2f,%d,%.3f,%.3f,%.3f,%.3f\n"), LogTime, BoomLength, StickLength, BucketLength, Swing,
			BoomAxis.Speed, StickAxis.Speed, BucketAxis.Speed, SwingAxis.Speed, SoilForce, Loads[0], Loads[1], Loads[2], Loads[3], Effort, FMath::Max(0.0, GetPayloadKg()), Truck.IsValid() ? Truck->GetLoadKg() : 0.0,
			GetActorRotation().Pitch, GetActorRotation().Roll, 100.0 * Body.GetLift(), Body.GetSlideSpeed(), GetActorLocation().X - Home.GetLocation().X, GetBucketHeight(), 0.5 * (Tracks[0].Speed + Tracks[1].Speed), Body.GetTrackForce() | FVector2D(GetActorForwardVector()),
			Truck.IsValid() ? 1000.0 * Truck->GetSuspension().GetHeave() : 0.0, Truck.IsValid() ? FMath::RadiansToDegrees(Truck->GetSuspension().GetTilt().X) : 0.0,
			Truck.IsValid() ? FMath::RadiansToDegrees(Truck->GetSuspension().GetTilt().Y) : 0.0, bSpringSet ? FVector::Dist(SpringAt, SpringMount) : 0.0,
			GetActorLocation().Z - Home.GetLocation().Z, FMath::RadiansToDegrees(FMath::Atan(Body.GetGroundSlope().Size())), HeldShare[0], HeldShare[1], HeldShare[2], HeldShare[3], IsGivingWay() ? 1 : 0, Damage.GetWear(Damage.GetWorst()), FMath::Max3(StrainShare[0], StrainShare[1], StrainShare[2]), GetFeel().Rumble, GetFeel().Buzz);
	}
}

void AExcavator::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	if (APlayerController* Player = Cast<APlayerController>(NewController))
	{
		Player->ClientSetHUD(AExcavatorHUD::StaticClass());
	}
}

/** How far back the camera sits from what it looks at. */
static double UsualDistance(EExcavatorView View)
{
	return View == EExcavatorView::Machine ? 1700.0 : 650.0;
}

void AExcavator::SetView(EExcavatorView NewView)
{
	View = NewView;
	bSpringSet = false;
	// Bucket and operator angles are relative to the house, so those views swing with it.
	Orbit = View == EExcavatorView::Machine ? FRotator(-20, -95, 0) : View == EExcavatorView::Bucket ? FRotator(-12, -100, 0) : FRotator(-12, 0, 0);
	OrbitDistance = ZoomTo = UsualDistance(View);
}

void AExcavator::ReadView(const APlayerController& Player, double Dt)
{
	if (Player.WasInputKeyJustPressed(EKeys::One)) { SetView(EExcavatorView::Machine); }
	if (Player.WasInputKeyJustPressed(EKeys::Two)) { SetView(EExcavatorView::Operator); }
	if (Player.WasInputKeyJustPressed(EKeys::Three)) { SetView(EExcavatorView::Bucket); }
	if (IsAsked(Player, EOperatorCommand::NextView)) { SetView(EExcavatorView((uint8(View) + 1) % 3)); }

	float X = 0.f, Y = 0.f;
	Player.GetInputMouseDelta(X, Y);
	// The sticks are the machine's levers, so the D-pad looks around. On the report it changes the level.
	const double LookSpeed = Job.IsValid() && Job->GetStage() == EJobStage::Done ? 0.0 : 70.0;
	const auto Pad = [&](const FKey& Plus, const FKey& Minus) { return LookSpeed * Dt * (double(Player.IsInputKeyDown(Plus)) - double(Player.IsInputKeyDown(Minus))); };
	Orbit.Yaw += X * 2.5 + Pad(EKeys::Gamepad_DPad_Right, EKeys::Gamepad_DPad_Left);
	Orbit.Pitch = FMath::Clamp(Orbit.Pitch + Y * 2.5 + Pad(EKeys::Gamepad_DPad_Up, EKeys::Gamepad_DPad_Down), -80.0, View == EExcavatorView::Operator ? 45.0 : 5.0);
	if (Player.WasInputKeyJustPressed(EKeys::MouseScrollUp)) { ZoomTo = FMath::Max(250.0, ZoomTo * 0.9); }
	if (Player.WasInputKeyJustPressed(EKeys::MouseScrollDown)) { ZoomTo = FMath::Min(4000.0, ZoomTo / 0.9); }
	if (Player.WasInputKeyJustPressed(EKeys::Gamepad_RightThumbstick))
	{
		// Usual, far, near, and round again.
		const double Usual = UsualDistance(View), Share = ZoomTo / Usual;
		ZoomTo = Usual * (Share > 1.25 ? 0.6 : Share > 0.8 ? 1.6 : 1.0);
	}
	OrbitDistance = FMath::FInterpTo(OrbitDistance, ZoomTo, Dt, 8.0);
}

FVector AExcavator::Spring(const FVector& Mount, double Dt, double Hertz, double Damping, double MaxCm)
{
	// Starting somewhere else is a cut, not a jolt.
	if (!bSpringSet || Dt <= 0.0 || FVector::DistSquared(Mount, SpringMount) > FMath::Square(100.0))
	{
		if (!bSpringSet || Dt > 0.0)
		{
			SpringAt = SpringMount = Mount;
			SpringSpeed = FVector::ZeroVector;
			bSpringSet = true;
		}
		return SpringAt - Mount;
	}
	const FVector From = SpringMount, MountSpeed = (Mount - From) / Dt;
	SpringMount = Mount;
	const double Rate = UE_DOUBLE_TWO_PI * Hertz;
	const int32 Substeps = FMath::Clamp(FMath::CeilToInt32(Dt / 0.004), 1, 25);
	const double H = Dt / Substeps;
	for (int32 Substep = 1; Substep <= Substeps; ++Substep)
	{
		// Pulled by where the mount is and damped by how it moves, so a steady swing or drive doesn't leave it behind.
		SpringSpeed += (Rate * Rate * (FMath::Lerp(From, Mount, double(Substep) / Substeps) - SpringAt) + 2.0 * Damping * Rate * (MountSpeed - SpringSpeed)) * H;
		SpringAt += SpringSpeed * H;
	}
	const FVector Off = (SpringAt - Mount).GetClampedToMaxSize(MaxCm);
	SpringAt = Mount + Off;
	return Off;
}

void AExcavator::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	OutResult.FOV = 70.f;
	const USceneComponent* House = FindPart(TEXT("House"));
	const USceneComponent* Bucket = FindPart(TEXT("Bucket"));
	if (!House || !Bucket)
	{
		Super::CalcCamera(DeltaTime, OutResult);
		return;
	}
	// The model faces its own +Y.
	const double Facing = House->GetComponentRotation().Yaw + 90.0;
	const FRotator Turned(Orbit.Pitch, Orbit.Yaw + (View == EExcavatorView::Machine ? GetActorRotation().Yaw : Facing), 0.0);
	if (View == EExcavatorView::Operator)
	{
		// Just ahead of the windscreen, because the cab glass is opaque.
		OutResult.FOV = 85.f;
		OutResult.Location = House->GetComponentTransform().TransformPosition(FVector(0, -30, 45) - HousePivot);
		// The cab leans with the machine.
		OutResult.Rotation = (FQuat::FindBetweenNormals(FVector::UpVector, GetActorUpVector()) * Turned.Quaternion()).Rotator();
		// The operator's head sways on a sprung seat, and nods as it does.
		const FVector Off = Spring(OutResult.Location, DeltaTime, 2.2, 0.35, 9.0);
		const FVector Ahead = FRotator(0.0, Facing, 0.0).Vector(), Side = FVector::CrossProduct(FVector::UpVector, Ahead);
		OutResult.Location += Off;
		constexpr double DegreesPerCm = 0.22;
		OutResult.Rotation.Pitch -= DegreesPerCm * (Off | Ahead);
		OutResult.Rotation.Roll += DegreesPerCm * (Off | Side);
		return;
	}
	FVector Target = View == EExcavatorView::Machine
		? GetActorLocation() + FRotator(0.0, GetActorRotation().Yaw, 0.0).RotateVector(FVector(560, 40, 110))
		: Bucket->GetComponentTransform().TransformPosition(FVector(0, 40, -90));
	if (View == EExcavatorView::Bucket)
	{
		// This one hangs from the arm, so it is looser.
		Target += Spring(Target, DeltaTime, 1.6, 0.4, 25.0);
	}
	OutResult.Location = Target - Turned.Vector() * OrbitDistance;
	OutResult.Location.Z = FMath::Max(OutResult.Location.Z, GetActorLocation().Z + 30.0);
	OutResult.Rotation = (Target - OutResult.Location).Rotation();
	if (BrokenTime >= 0.0 && BrokenTime < 1.0)
	{
		const double Shake = 0.9 * FMath::Exp(-BrokenTime / 0.18);
		OutResult.Rotation.Pitch += Shake * FMath::Sin(BrokenTime * 71.0);
		OutResult.Rotation.Yaw += 0.7 * Shake * FMath::Sin(BrokenTime * 53.0 + 1.0);
	}
}
