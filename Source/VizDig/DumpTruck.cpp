#include "DumpTruck.h"

#include "EngineUtils.h"
#include "Excavator.h"
#include "SiteEffects.h"
#include "SoilPit.h"

namespace
{
	/** The model was measured at 1.87 m tires, then scaled to the 1.6 m tires of a 25-tonne hauler. */
	constexpr double ModelScale = 1.6 / 1.87;
	constexpr double WheelRadius = 0.934 * ModelScale * 100.0;

	// Pins in the truck's side plane, in centimeters: X is forward and Y is up.
	const FVector2D Hinge = FVector2D(-360.0, 167.0) * ModelScale;
	const FVector2D RamBase = FVector2D(108.0, 94.0) * ModelScale;
	const FVector2D RamTop = FVector2D(-173.0, 261.0) * ModelScale;

	FVector ToModel(const FVector2D& P) { return FVector(0.0, P.X, P.Y); }

	/** Turns the side plane about the model's X axis, positive from forward toward up. */
	FQuat SideTurn(double Radians) { return FQuat(FVector::XAxisVector, Radians); }
}

ADumpTruck::ADumpTruck()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

FSoilBucketShape ADumpTruck::BedShape()
{
	// Outward planes in the truck's own frame (X sideways, Y forward, Z up), in meters before scaling.
	const FVector4f Walls[] = {
		FVector4f(0, 0, -1, -1.660f), // floor
		FVector4f(-0.803f, 0, -0.596f, -0.669f), FVector4f(0.803f, 0, -0.596f, -0.669f), // sloped sides
		FVector4f(-1, 0, 0, 1.361f), FVector4f(1, 0, 0, 1.361f), // upright sides
		FVector4f(0, -0.379f, -0.925f, -0.565f), // ramp up to the tail
		FVector4f(0, 0.906f, -0.422f, -0.007f) }; // front
	const FVector4f Openings[] = {
		FVector4f(0, 0, 1, 3.250f), // rim
		FVector4f(0, -0.918f, 0.397f, 5.310f) }; // tail
	const FVector4f Origin(0, float(Hinge.X / ModelScale / 100.0), float(Hinge.Y / ModelScale / 100.0), 0);
	const auto FromHinge = [&](TConstArrayView<FVector4f> Planes)
	{
		FSoilBucketShape::FPlanes Out;
		for (const FVector4f& P : Planes)
		{
			const float Offset = P.X * Origin.X + P.Y * Origin.Y + P.Z * Origin.Z;
			Out.Add(FVector4f(P.X, P.Y, P.Z, (P.W - Offset) * float(ModelScale)));
		}
		return Out;
	};
	return FSoilBucketShape::FromPlanes(FromHinge(Walls), FromHinge(Openings));
}

USceneComponent* ADumpTruck::FindPart(const TCHAR* PartName) const
{
	TInlineComponentArray<USceneComponent*> Found(this);
	USceneComponent* const* Part = Found.FindByPredicate([&](const USceneComponent* C) { return C->GetFName() == PartName; });
	return Part ? *Part : nullptr;
}

FTransform ADumpTruck::BedFrame() const
{
	return FTransform(SideTurn(FMath::DegreesToRadians(Tip)), ToModel(Hinge)) * GetActorTransform();
}

void ADumpTruck::ApplyPose()
{
	SetActorLocation(Home.TransformPosition(FVector(0.0, -Travel, 0.0)));
	const double Angle = FMath::DegreesToRadians(Tip);
	if (USceneComponent* Bed = FindPart(TEXT("Bed")))
	{
		Bed->SetRelativeLocationAndRotation(ToModel(Hinge), SideTurn(Angle));
	}
	const FVector2D Arm = RamTop - Hinge;
	const FVector2D Top = Hinge + FVector2D(FMath::Cos(Angle) * Arm.X - FMath::Sin(Angle) * Arm.Y, FMath::Sin(Angle) * Arm.X + FMath::Cos(Angle) * Arm.Y);
	const FVector2D Rest = RamTop - RamBase, Now = Top - RamBase;
	const FQuat Lean = SideTurn(FMath::Atan2(FVector2D::CrossProduct(Rest, Now), FVector2D::DotProduct(Rest, Now)));
	if (USceneComponent* Barrel = FindPart(TEXT("RamBarrel")))
	{
		Barrel->SetRelativeLocationAndRotation(ToModel(RamBase), Lean);
	}
	if (USceneComponent* Rod = FindPart(TEXT("RamRod")))
	{
		Rod->SetRelativeLocationAndRotation(ToModel(Top), Lean);
	}
	for (const TCHAR* Name : { TEXT("Wheel0"), TEXT("Wheel1"), TEXT("Wheel2") })
	{
		if (USceneComponent* Wheel = FindPart(Name))
		{
			Wheel->SetRelativeRotation(SideTurn(Travel / WheelRadius));
		}
	}
}

void ADumpTruck::BeginPlay()
{
	Super::BeginPlay();
	Home = GetActorTransform();
	for (ASoilPit* Found : TActorRange<ASoilPit>(GetWorld()))
	{
		Pit = Found;
		break;
	}
	for (AExcavator* Found : TActorRange<AExcavator>(GetWorld()))
	{
		Machine = Found;
		MachineHome = Found->GetActorLocation();
		break;
	}
	Reset();
}

void ADumpTruck::Reset()
{
	Stage = ETruckStage::Parked;
	StageTime = Travel = MarkedAt = DustedAt = TipDustKg = Spot = StillTime = Tip = CountedKg = LastKg = SteadyTime = HauledKg = TripKg = 0.0;
	Passes = 0;
	DriveAxis = TipAxis = FMachineAxis();
	ApplyPose();
	if (Pit.IsValid())
	{
		Pit->Soil->ClearContainer();
		Pit->Soil->SetContainer(BedShape(), BedFrame());
	}
}

double ADumpTruck::FindSpot() const
{
	const FVector Moved = Machine.IsValid() ? Machine->GetActorLocation() - MachineHome : FVector::ZeroVector;
	// The truck reverses toward its own -Y.
	return FMath::Clamp(-(Moved | Home.GetUnitAxis(EAxis::Y)), -FollowLength, FMath::Max(0.0, TripLength - 300.0));
}

bool ADumpTruck::ShouldMoveUp(double Dt)
{
	if (!Machine.IsValid())
	{
		return false;
	}
	StillTime = Machine->IsDriving() ? 0.0 : StillTime + Dt;
	const double Across = GetActorTransform().InverseTransformPosition(Machine->GetBucketLocation()).X;
	return StillTime > 0.7 && FMath::Abs(FindSpot() - Travel) > 25.0 && FMath::Abs(Across) > 330.0;
}

bool ADumpTruck::IsInLane(const FVector& WorldPoint) const
{
	const FVector P = Home.InverseTransformPosition(WorldPoint);
	const FVector2D Along(-TripLength - 483.0 * ModelScale, FollowLength + 660.0 * ModelScale);
	return FMath::Abs(P.X) < 168.0 * ModelScale + 15.0 && P.Y > Along.X && P.Y < Along.Y;
}

void ADumpTruck::StartTrip()
{
	if (Stage == ETruckStage::Parked)
	{
		Stage = ETruckStage::Backing;
		StageTime = 0.0;
		TripKg = GetLoadKg();
	}
}

void ADumpTruck::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// The same clamp as the excavator, so truck and soil stay in step.
	const double Dt = FMath::Min(double(DeltaSeconds), 1.0 / 30.0);
	if (Stage == ETruckStage::Parked)
	{
		CountPasses(Dt);
		if (!ShouldMoveUp(Dt))
		{
			return;
		}
		Stage = ETruckStage::Spotting;
		StageTime = 0.0;
		TripKg = GetLoadKg();
		Spot = FindSpot();
	}
	StageTime += Dt;
	const auto Next = [&](ETruckStage To)
	{
		Stage = To;
		StageTime = 0.0;
	};
	// Gentle enough that the load does not slide off the open tail.
	const auto Drive = [&](double Lever, double Min, double Max) { Travel = DriveAxis.Step(Travel, Lever, DriveSpeed, 80.0, 80.0, Min, Max, Dt); };
	const auto TipBed = [&](double Lever) { Tip = TipAxis.Step(Tip, Lever, 10.0, 8.0, 8.0, 0.0, MaxTip, Dt); };
	// Room to creep forward out of the pile.
	const double ClearTo = FMath::Max(Spot, TripLength - 200.0);
	switch (Stage)
	{
	case ETruckStage::Backing:
		Drive(1.0, Spot, TripLength);
		if (Travel > TripLength - 1.0)
		{
			DriveAxis.Speed = 0.0;
			Next(ETruckStage::Tipping);
		}
		break;
	case ETruckStage::Tipping:
		TipBed(1.0);
		if (Tip > MaxTip - 0.5 && StageTime > 7.0)
		{
			Next(ETruckStage::Clearing);
		}
		break;
	case ETruckStage::Clearing:
		TipBed(1.0);
		Drive(-0.2, ClearTo, TripLength);
		if (Travel < ClearTo + 1.0)
		{
			Spot = FindSpot();
			Next(ETruckStage::Returning);
		}
		break;
	case ETruckStage::Returning:
		TipBed(-1.0);
		// Keep to a crawl until the bed is most of the way down.
		Drive(Tip > 25.0 ? -0.2 : -1.0, Spot, TripLength);
		if (Travel < Spot + 0.5 && Tip < 0.05)
		{
			Travel = Spot;
			Tip = 0.0;
			DriveAxis = TipAxis = FMachineAxis();
			Passes = 0;
			CountedKg = GetLoadKg();
			// Dirt that stuck to the bed was not delivered.
			HauledKg += TripKg - CountedKg;
			Next(ETruckStage::Parked);
		}
		break;
	case ETruckStage::Spotting:
	{
		const double Way = FMath::Sign(Spot - Travel);
		Drive(Way, FMath::Min(Travel, Spot), FMath::Max(Travel, Spot));
		if (FMath::Abs(Travel - Spot) < 0.5)
		{
			Travel = Spot;
			DriveAxis = FMachineAxis();
			Next(ETruckStage::Parked);
		}
		break;
	}
	default:
		break;
	}
	ApplyPose();
	MarkGround();
	if (Pit.IsValid())
	{
		Pit->Soil->SetContainer(BedShape(), BedFrame());
	}
}

void ADumpTruck::MarkGround()
{
	USiteEffects* Effects = USiteEffects::Get(GetWorld());
	if (!Effects)
	{
		return;
	}
	// Axles along the truck, and the middle of the tires across it, in centimeters.
	constexpr double Axles[] = { 327.6, -109.1, -285.9 };
	constexpr double Across = 97.0, TireWidth = 52.0;
	const FTransform& Now = GetActorTransform();
	const double Yaw = GetActorRotation().Yaw + 90.0;
	if (FMath::Abs(Travel - MarkedAt) > 6.0)
	{
		// Long enough to cover the ground passed since the last mark.
		const double Length = FMath::Abs(Travel - MarkedAt) + 24.0;
		MarkedAt = Travel;
		for (const double Axle : Axles)
		{
			for (const double Side : { -Across, Across })
			{
				Effects->Press(FVector2D(Now.TransformPosition(FVector(Side, Axle, 0.0))), Yaw, Length, TireWidth, 16.0, 5.0, Travel + 0.5 * Length);
			}
		}
	}
	if (FMath::Abs(Travel - DustedAt) > 32.0)
	{
		DustedAt = Travel;
		const double Speed = FMath::Clamp(FMath::Abs(DriveAxis.Speed) / DriveSpeed, 0.2, 1.0);
		for (const double Side : { -Across, Across })
		{
			Effects->Puff(Now.TransformPosition(FVector(1.45 * Side, Axles[FMath::RandRange(0, 2)], 25.0)), FVector(0.0, 0.0, 45.0), 130.0, 0.8 * Speed);
		}
	}
	const double Load = GetLoadKg();
	if (Tip > 5.0 && TipDustKg - Load > 90.0)
	{
		TipDustKg = Load;
		Effects->Puff(Now.TransformPosition(FVector(FMath::FRandRange(-120.0, 120.0), -470.0, 50.0)), -40.0 * Now.GetUnitAxis(EAxis::Y) + FVector(0.0, 0.0, 50.0), 170.0, 0.7);
	}
	TipDustKg = Tip > 5.0 ? FMath::Max(TipDustKg, Load) : Load;
}

void ADumpTruck::CountPasses(double Dt)
{
	// A pass is a clear gain that has stopped growing, once the bucket has nothing left to pour.
	const double Load = GetLoadKg();
	SteadyTime = FMath::Abs(Load - LastKg) < 100.0 * Dt + 1.0 ? SteadyTime + Dt : 0.0;
	LastKg = Load;
	if (SteadyTime > 0.5 && Load > CountedKg + 200.0 && Pit.IsValid() && Pit->Soil->GetLoad().PayloadKg < 100.0)
	{
		++Passes;
		CountedKg = Load;
	}
}

double ADumpTruck::GetLoadKg() const
{
	return Pit.IsValid() ? Pit->Soil->GetLoad().ContainerKg : 0.0;
}

bool ADumpTruck::IsFull(double NextKg) const
{
	static const double LevelM3 = BedShape().VolumeM3;
	return Pit.IsValid() && GetLoadKg() + NextKg > FMath::Min(1000.0 * RatedTonnes, LevelM3 * Pit->Soil->GetLooseDensity());
}

double ADumpTruck::Overrun(const FVector& WorldPoint) const
{
	// Solid parts the arm must stay out of, in the model's space before scaling.
	static const FBox Solids[] = {
		FBox(FVector(-146, -483, 0), FVector(146, 126, 327)), // bed
		FBox(FVector(-146, 126, 0), FVector(146, 191, 389)), // canopy over the cab side
		FBox(FVector(-168, 191, 0), FVector(168, 660, 445)) }; // cab and hood
	const FVector P = GetActorTransform().InverseTransformPosition(WorldPoint) / ModelScale;
	double Worst = 0.0;
	for (const FBox& Solid : Solids)
	{
		const FVector Depth = Solid.GetExtent() - (P - Solid.GetCenter()).GetAbs();
		// Nothing gets out through the ground, so measure height from the top only.
		Worst = FMath::Max(Worst, FMath::Min3(Depth.X, Depth.Y, Solid.Max.Z - P.Z));
	}
	return Worst * ModelScale;
}
