#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HydraulicLinkage.h"
#include "SoilBucket.h"
#include "TruckSuspension.h"
#include "DumpTruck.generated.h"

class ASoilPit;

enum class ETruckStage : uint8
{
	Parked,
	/** Reversing away with the load. */
	Backing,
	Tipping,
	/** Creeping forward with the bed up, so the load can run out from under the tail. */
	Clearing,
	Returning,
	/** Pulling up beside a machine that has moved. */
	Spotting
};

/**
 * An articulated dump truck. Its bed is a real container in the soil solver, so it holds, weighs, carries and tips what lands in it.
 * The model faces +Y with its origin on the ground.
 */
UCLASS()
class VIZDIG_API ADumpTruck : public AActor
{
	GENERATED_BODY()

public:
	ADumpTruck();

	/** Whether jobs are loaded into a truck. Without one, the dirt is piled beside the cut. Read when play begins. */
	static bool IsUsed();

	/** How far the truck reverses before it tips. */
	UPROPERTY(EditAnywhere, Category = "Truck", meta = (ClampMin = "0", Units = "cm"))
	double TripLength = 900.0;

	/** How far forward of its start the truck may go to stay beside the machine. */
	UPROPERTY(EditAnywhere, Category = "Truck", meta = (ClampMin = "0", Units = "cm"))
	double FollowLength = 300.0;

	UPROPERTY(EditAnywhere, Category = "Truck", meta = (ClampMin = "10", ForceUnits = "cm/s"))
	double DriveSpeed = 250.0;

	/** What this class of truck is built to carry. */
	UPROPERTY(EditAnywhere, Category = "Truck", meta = (ClampMin = "1", ForceUnits = "t"))
	double RatedTonnes = 25.0;

	/** Reverses, tips the load out, and comes back. Does nothing if already under way. */
	void StartTrip();
	bool IsParked() const { return Stage == ETruckStage::Parked; }
	bool IsSpotting() const { return Stage == ETruckStage::Spotting; }
	/** Waiting for the machine to get out of its way. */
	bool IsHeldUp() const { return bHeldUp; }

	/** How the body sits on its springs. */
	const FTruckSuspension& GetSuspension() const { return Suspension; }

	/** Soil in the bed, up to its rim. */
	double GetLoadKg() const;

	/** No room for another load of this size, by weight or by the level volume of the bed. */
	bool IsFull(double NextKg) const;

	/** Everything the truck has carried off, plus what is in the bed now. */
	double GetMovedKg() const { return HauledKg + (IsParked() ? GetLoadKg() : TripKg); }

	/** Buckets loaded since the bed was last empty. */
	int32 GetPasses() const { return Passes; }

	/** The inside of the bed, in meters from its hinge. */
	static FSoilBucketShape BedShape();
	/** Straight above the cab and hood, at any height. */
	bool IsOverCab(const FVector& World) const;
	/** Highest the bed tips, in degrees. Past this the bed meets the back of the frame. */
	static constexpr double MaxTip = 55.0;

	/** Puts the truck back where it started, bed down. */
	void Reset();

	virtual void BeginPlay() override;
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void Tick(float DeltaSeconds) override;

private:
	USceneComponent* FindPart(const TCHAR* PartName) const;
	FTransform BedFrame() const;
	void ApplyPose();
	void PoseParts();
	/** The body moves on its springs under the load and the brakes. */
	void Sway(double Dt);
	/** Drives, tips and parks. */
	void Work(double Dt);
	void CountPasses(double Dt);
	/** Leaves tire marks and dust. */
	void MarkGround();
	/** Engine, reversing alarm, the bed's ram, and dirt landing in it or sliding out. */
	void MakeSound(double Dt);
	/** Where to stop to be beside the machine, as a distance reversed from the start. */
	double FindSpot() const;
	/** The machine has settled somewhere new, and its bucket is out of the way. */
	bool ShouldMoveUp(double Dt);

	TWeakObjectPtr<ASoilPit> Pit;
	FTransform Home;
	TWeakObjectPtr<class AExcavator> Machine;
	/** Where the truck is parked or returning to, as a distance reversed from the start. */
	double Spot = 0.0;
	/** How long the machine has stood still, in seconds. */
	double StillTime = 0.0;
	/** Distance reversed when the tires last left marks and last raised dust, and the load when tipping last did. */
	double MarkedAt = 0.0;
	double DustedAt = 0.0;
	double TipDustKg = 0.0;
	ETruckStage Stage = ETruckStage::Parked;
	double StageTime = 0.0;
	/** Distance reversed from the start, in centimeters. */
	double Travel = 0.0;
	/** Bed angle in degrees. */
	double Tip = 0.0;
	FMachineAxis DriveAxis;
	FMachineAxis TipAxis;
	FTruckSuspension Suspension;
	/** Everything that rides on the springs, and where it rests. */
	TArray<TPair<TWeakObjectPtr<USceneComponent>, FTransform>> Sprung;
	/** Forward speed last frame, in cm/s. */
	double LastSpeed = 0.0;
	/** For the sound: load last frame, soil that just landed, soil sliding out in kg/s, and seconds since the last thud. */
	double HeardKg = 0.0;
	double LandedKg = 0.0;
	double SlidingKgS = 0.0;
	double SinceThud = 100.0;

	UPROPERTY()
	TObjectPtr<class UMachineSound> Sound;

	bool bHeldUp = false;
	int32 Passes = 0;
	/** Load when the last pass was counted, and last frame, in kilograms. */
	double CountedKg = 0.0;
	double LastKg = 0.0;
	/** Tipped out on finished trips, and loaded at the start of this one. */
	double HauledKg = 0.0;
	double TripKg = 0.0;
	/** How long the load has been steady, in seconds. */
	double SteadyTime = 0.0;
};
