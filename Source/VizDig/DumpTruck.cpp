#include "DumpTruck.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "EngineUtils.h"
#include "Excavator.h"
#include "LoadingScreen.h"
#include "MachineSound.h"
#include "SiteEffects.h"
#include "SoilPit.h"

static TAutoConsoleVariable<int32> CVarTruck(TEXT("VizDig.Truck"), 0, TEXT("1 loads the dirt into a dump truck. 0 piles it beside the cut. Takes effect when play begins."));

bool ADumpTruck::IsUsed()
{
	return CVarTruck.GetValueOnGameThread() != 0;
}

namespace
{
	/** The model was measured at 1.87 m tires, then scaled to the 1.6 m tires of a 25-tonne hauler. */
	constexpr double ModelScale = 1.6 / 1.87;
	constexpr double WheelRadius = 0.934 * ModelScale * 100.0;

	// Pins in the truck's side plane, in centimeters: X is forward and Y is up.
	const FVector2D Hinge = FVector2D(-360.0, 167.0) * ModelScale;
	const FVector2D RamBase = FVector2D(108.0, 94.0) * ModelScale;
	const FVector2D RamTop = FVector2D(-173.0, 261.0) * ModelScale;
	/** There is a ram on each side. They lean outward, so their pins are this far from the middle. */
	constexpr double RamBaseOut = 62.5;
	constexpr double RamTopOut = 109.1;

	FVector ToModel(const FVector2D& P) { return FVector(0.0, P.X, P.Y); }

	/** Turns the side plane about the model's X axis, positive from forward toward up. */
	FQuat SideTurn(double Radians) { return FQuat(FVector::XAxisVector, Radians); }
}

ADumpTruck::ADumpTruck()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Sound = CreateDefaultSubobject<UMachineSound>(TEXT("Sound"));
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

bool ADumpTruck::IsOverCab(const FVector& World) const
{
	// Ahead of the bed, measured on the model.
	const FVector At = GetActorTransform().InverseTransformPosition(World);
	return FMath::Abs(At.X) < 125.0 && At.Y > 190.0 && At.Y < 565.0;
}

FTransform ADumpTruck::BedFrame() const
{
	return FTransform(SideTurn(FMath::DegreesToRadians(Tip)), ToModel(Hinge)) * Suspension.GetSway() * GetActorTransform();
}

void ADumpTruck::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	// So that the parts line up in the editor too.
	PoseParts();
}

void ADumpTruck::ApplyPose()
{
	SetActorLocation(Home.TransformPosition(FVector(0.0, -Travel, 0.0)));
	PoseParts();
}

void ADumpTruck::PoseParts()
{
	const double Angle = FMath::DegreesToRadians(Tip);
	const FTransform Sway = Suspension.GetSway();
	const auto Set = [&](USceneComponent* Part, const FTransform& Rest)
	{
		const FTransform Now = Rest * Sway;
		Part->SetRelativeLocationAndRotation(Now.GetLocation(), Now.GetRotation());
	};
	for (const TPair<TWeakObjectPtr<USceneComponent>, FTransform>& Part : Sprung)
	{
		if (Part.Key.IsValid())
		{
			Set(Part.Key.Get(), Part.Value);
		}
	}
	if (USceneComponent* Bed = FindPart(TEXT("Bed")))
	{
		Set(Bed, FTransform(SideTurn(Angle), ToModel(Hinge)));
	}
	const FVector2D Arm = RamTop - Hinge;
	const FVector2D Top = Hinge + FVector2D(FMath::Cos(Angle) * Arm.X - FMath::Sin(Angle) * Arm.Y, FMath::Sin(Angle) * Arm.X + FMath::Cos(Angle) * Arm.Y);
	const FVector2D Rest = RamTop - RamBase, Now = Top - RamBase;
	const FQuat Lean = SideTurn(FMath::Atan2(FVector2D::CrossProduct(Rest, Now), FVector2D::DotProduct(Rest, Now)));
	const auto SetRam = [&](const TCHAR* BarrelName, const TCHAR* RodName, double Side)
	{
		// Both parts lie on the line from pin to pin, so the rod slides down the middle of the barrel.
		const FVector From = ToModel(RamBase) + FVector(Side * RamBaseOut, 0.0, 0.0), To = ToModel(Top) + FVector(Side * RamTopOut, 0.0, 0.0);
		const FQuat Turn = FQuat::FindBetweenVectors(ToModel(Now), To - From) * Lean;
		if (USceneComponent* Barrel = FindPart(BarrelName))
		{
			Set(Barrel, FTransform(Turn, From));
		}
		if (USceneComponent* Rod = FindPart(RodName))
		{
			Set(Rod, FTransform(Turn, To));
		}
	};
	SetRam(TEXT("RamBarrel"), TEXT("RamRod"), 1.0);
	SetRam(TEXT("RamBarrel2"), TEXT("RamRod2"), -1.0);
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
	if (!IsUsed())
	{
		Destroy();
		return;
	}
	Home = GetActorTransform();
	TInlineComponentArray<UStaticMeshComponent*> Meshes(this);
	for (UStaticMeshComponent* Mesh : Meshes)
	{
		// Only so that the excavator can be found touching it.
		Mesh->SetCollisionProfileName(UCollisionProfile::BlockAllDynamic_ProfileName);
		Mesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Mesh->SetGenerateOverlapEvents(false);
	}
	for (USceneComponent* Part : RootComponent->GetAttachChildren())
	{
		// The wheels stay on the ground, and the rest are posed on their own.
		const FString PartName = Part->GetName();
		if (!PartName.StartsWith(TEXT("Wheel")) && PartName != TEXT("Bed") && !PartName.StartsWith(TEXT("Ram")))
		{
			Sprung.Emplace(Part, Part->GetRelativeTransform());
		}
	}
	for (ASoilPit* Found : TActorRange<ASoilPit>(GetWorld()))
	{
		Pit = Found;
		break;
	}
	for (AExcavator* Found : TActorRange<AExcavator>(GetWorld()))
	{
		Machine = Found;
		break;
	}
	Reset();
}

void ADumpTruck::Reset()
{
	Stage = ETruckStage::Parked;
	StageTime = Travel = MarkedAt = DustedAt = TipDustKg = Spot = StillTime = Tip = CountedKg = LastKg = SteadyTime = HauledKg = TripKg = 0.0;
	Passes = 0;
	bHeldUp = false;
	DriveAxis = TipAxis = FMachineAxis();
	Suspension.Reset();
	LastSpeed = 0.0;
	ApplyPose();
	if (Pit.IsValid())
	{
		Pit->Soil->ClearContainer();
		Pit->Soil->SetContainer(BedShape(), BedFrame());
	}
}

double ADumpTruck::FindSpot() const
{
	const FVector Moved = Machine.IsValid() ? Machine->GetActorLocation() - Machine->GetWorkSpot().GetLocation() : FVector::ZeroVector;
	// The truck reverses toward its own -Y.
	const double Along = -(Moved | Home.GetUnitAxis(EAxis::Y)), Across = Moved | Home.GetUnitAxis(EAxis::X);
	// It waits by the dig while the machine is somewhere else on the site.
	constexpr double Near = 700.0;
	return FMath::Abs(Along) > Near || FMath::Abs(Across) > Near ? 0.0 : FMath::Clamp(Along, -FollowLength, FMath::Max(0.0, TripLength - 300.0));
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
	Work(Dt);
	Sway(Dt);
	ApplyPose();
	MarkGround();
	MakeSound(Dt);
	if (Pit.IsValid())
	{
		Pit->Soil->SetContainer(BedShape(), BedFrame());
	}
}

void ADumpTruck::MakeSound(double Dt)
{
	if (Dt <= 0.0)
	{
		return;
	}
	Sound->SetInCab(false);
	Sound->SetMuted(ULoadingScreen::IsUp(GetWorld()));
	const FTransform& Now = GetActorTransform();
	// The cab and engine are at the front, along +Y.
	const FVector Hood = Now.TransformPosition(FVector(0.0, 380.0, 150.0)), Bed = BedFrame().GetLocation();
	const bool bOff = Machine.IsValid() && Machine->IsSwitchedOff();
	const double Speed = FMath::Abs(DriveAxis.Speed) / DriveSpeed, Ram = FMath::Abs(TipAxis.Speed) / 10.0;
	Sound->Loop(TEXT("TruckEngine"), bOff ? 0.0 : 0.4 + 0.45 * FMath::Max(Speed, Ram), 1.0 + 0.6 * Speed + 0.35 * Ram, Hood, Dt);
	// Travel grows in reverse.
	Sound->Loop(TEXT("Beeper"), !bOff && DriveAxis.Speed > 1.0 ? 0.45 : 0.0, 1.0, Now.TransformPosition(FVector(0.0, -450.0, 120.0)), Dt);
	Sound->Loop(TEXT("Hydraulics"), bOff ? 0.0 : 0.5 * Ram, 0.8, Bed, Dt);

	const double Load = GetLoadKg(), Gained = Load - HeardKg;
	HeardKg = Load;
	SlidingKgS = FMath::FInterpTo(SlidingKgS, Tip > 5.0 ? FMath::Max(0.0, -Gained) / Dt : 0.0, Dt, 5.0);
	Sound->Loop(TEXT("Pour"), bOff ? 0.0 : FMath::Min(1.2, SlidingKgS / 2500.0), 0.8, Now.TransformPosition(FVector(0.0, -450.0, 60.0)), Dt);
	LandedKg = Tip > 5.0 ? 0.0 : LandedKg * FMath::Exp(-Dt / 0.5) + FMath::Max(0.0, Gained);
	SinceThud += Dt;
	if (LandedKg > 180.0 && SinceThud > 1.6)
	{
		SinceThud = 0.0;
		// A bare steel bed rings, and one with dirt in it doesn't.
		Sound->Hit(TEXT("BedThud"), Load < 4000.0 ? 0.9 : 0.55, Bed, Load < 4000.0 ? 1.0 : 0.85);
	}
}

void ADumpTruck::Sway(double Dt)
{
	if (!Pit.IsValid() || Dt <= 0.0)
	{
		return;
	}
	const FSoilLoad Load = Pit->Soil->GetLoad();
	const FTransform ToTruck = GetActorTransform();
	// It reverses as Travel grows.
	const double Speed = -DriveAxis.Speed, Accel = (Speed - LastSpeed) / Dt / 100.0;
	LastSpeed = Speed;
	// Middle of a full load, from the hinge at the tail. Estimate.
	const FVector LoadAt = ToTruck.InverseTransformPositionNoScale(BedFrame().TransformPosition(FVector(0.0, 200.0, 60.0))) / 100.0;
	Suspension.Step(Dt, Load.ContainerKg, LoadAt, ToTruck.InverseTransformPositionNoScale(BedFrame().GetLocation()) / 100.0,
		ToTruck.InverseTransformVectorNoScale(Load.ContainerForce), ToTruck.InverseTransformVectorNoScale(Load.ContainerTorque), FMath::Clamp(Accel, -3.0, 3.0));
}

void ADumpTruck::Work(double Dt)
{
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
	bHeldUp = false;
	const auto Next = [&](ETruckStage To)
	{
		Stage = To;
		StageTime = 0.0;
	};
	// Gentle enough that the load does not slide off the open tail.
	const auto Drive = [&](double Lever, double Min, double Max)
	{
		// A careful driver stops short of a machine in the way. It reverses toward its own -Y.
		constexpr double Brakes = 80.0, Spare = 50.0;
		const double Ahead = FMath::Square(DriveAxis.Speed) / (2.0 * Brakes) + Spare;
		bHeldUp = Machine.IsValid() && Machine->IsInWayOf(*this, -FMath::Sign(Lever) * Ahead * Home.GetUnitAxis(EAxis::Y));
		Travel = DriveAxis.Step(Travel, bHeldUp ? 0.0 : Lever, DriveSpeed, Brakes, Brakes, Min, Max, Dt);
	};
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
	constexpr double Across = 111.0, TireWidth = 56.0;
	// 24 blocks go around each tire.
	constexpr double Pitch = UE_TWO_PI * WheelRadius / 24.0;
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
				Effects->Press(EImprint::Tire, FVector2D(Now.TransformPosition(FVector(Side, Axle, 0.0))), Yaw, Length, TireWidth, Pitch, Travel + 0.5 * Length, Side < 0.0);
			}
		}
	}
	if (FMath::Abs(Travel - DustedAt) > 24.0)
	{
		// Travel grows in reverse. The last axle to pass leaves the dust behind it.
		const double Way = FMath::Sign(Travel - DustedAt);
		DustedAt = Travel;
		const double Speed = FMath::Clamp(FMath::Abs(DriveAxis.Speed) / DriveSpeed, 0.2, 1.0);
		for (const double Side : { -Across, Across })
		{
			const double Behind = Way > 0.0 ? Axles[0] + WheelRadius : Axles[2] - WheelRadius;
			Effects->Puff(Now.TransformPosition(FVector(Side + FMath::FRandRange(-45.0, 45.0), Behind, 25.0)), FVector(0.0, 0.0, 45.0), 180.0, Speed);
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
