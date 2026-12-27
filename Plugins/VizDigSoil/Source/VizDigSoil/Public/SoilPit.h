#pragma once

#include "Components/PrimitiveComponent.h"
#include "GameFramework/Actor.h"
#include "SoilBucket.h"
#include "SoilSimulation.h"
#include "SoilPit.generated.h"

class FSoilRenderState;
class UDecalComponent;
class UMaterialInstanceDynamic;
class UStaticMeshComponent;
class UTexture2D;
struct FSoilMpmSettings;

/** What the soil does to the bucket, measured by the solver a few frames ago. World directions. */
struct FSoilLoad
{
	/** Newtons. */
	FVector Force = FVector::ZeroVector;
	/** Newton-meters about the origin of the bucket frame. */
	FVector Torque = FVector::ZeroVector;
	/** Soil inside the bucket. */
	double PayloadKg = 0.0;
	/** What the soil does to the container, its weight included. Torque is about the container's origin. World directions. */
	FVector ContainerForce = FVector::ZeroVector;
	FVector ContainerTorque = FVector::ZeroVector;
	/** Soil the container carries, with what is heaped above its rim. */
	double ContainerKg = 0.0;
	/** Particles being simulated. The rest are asleep. */
	int32 NumAwake = 0;
};

/**
 * Simulates a pit full of soil on the GPU and draws every particle as a few small clods.
 * The component's origin is at ground level in the middle of the pit.
 */
UCLASS()
class VIZDIGSOIL_API USoilComponent : public UPrimitiveComponent
{
	GENERATED_BODY()

public:
	USoilComponent();

	UPROPERTY(EditAnywhere, Category = "Soil")
	TObjectPtr<UMaterialInterface> SoilMaterial;

	/**
	 * The defaults are red Beaumont clay, from the Houston area. Highway embankments there are built from it, so Texas has had it tested a lot.
	 * Sources are in docs/machine.md.
	 */

	/** Internal friction angle of undisturbed ground, in degrees. Measured. */
	UPROPERTY(EditAnywhere, Category = "Soil", meta = (ClampMin = "5", ClampMax = "50", Units = "deg"))
	float FrictionAngle = 20.f;

	/** The same once it is dug into clods. Lumps of dry clay pile at 25 to 40 degrees. */
	UPROPERTY(EditAnywhere, Category = "Soil", meta = (ClampMin = "5", ClampMax = "50", Units = "deg"))
	float LooseFrictionAngle = 35.f;

	/** Weight of undisturbed ground. The default is the clay compacted near its best moisture, 24% water. */
	UPROPERTY(EditAnywhere, Category = "Soil", meta = (ClampMin = "800", ClampMax = "2500"))
	float BankDensity = 1910.f;

	/** Volume of dug soil over its volume in the ground. Caterpillar's figure for clay in its natural bed. */
	UPROPERTY(EditAnywhere, Category = "Soil", meta = (ClampMin = "1", ClampMax = "1.6"))
	float SwellFactor = 1.22f;

	/**
	 * How well undisturbed soil sticks together, which lets it stand in a steep cut. The clay measures 13 kPa when loaded for days and
	 * about 96 when loaded fast in fresh, well-packed samples. Real ground is cracked and weathered, so this is in between: 71 kPa squeezed on
	 * its own, which OSHA calls Type B.
	 */
	UPROPERTY(EditAnywhere, Category = "Soil", meta = (ClampMin = "0", ClampMax = "100", ForceUnits = "kPa"))
	float Cohesion = 25.f;

	/** Pressure at which freshly dug soil starts to pack down again. About what a heap 80 cm tall puts on its bottom. Estimate. */
	UPROPERTY(EditAnywhere, Category = "Soil", meta = (ClampMin = "0", ClampMax = "200", ForceUnits = "kPa"))
	float CompactFrom = 10.f;

	/** Grid cell size. Halving it costs about sixteen times as much. */
	UPROPERTY(EditAnywhere, Category = "Soil", meta = (ClampMin = "5", ClampMax = "20", Units = "cm"))
	float CellSize = 10.f;

	/** Length along X, width along Y, and depth. Use multiples of the cell size. */
	UPROPERTY(EditAnywhere, Category = "Soil")
	FVector PitSize = FVector(900, 720, 180);

	/** Space above and around the pit that soil can move through. Use multiples of the cell size. */
	UPROPERTY(EditAnywhere, Category = "Soil")
	FBox2D Area = FBox2D(FVector2D(-650, -970), FVector2D(1350, 710));

	UPROPERTY(EditAnywhere, Category = "Soil", meta = (Units = "cm"))
	double Headroom = 700.0;

	UPROPERTY(EditAnywhere, Category = "Soil", meta = (ClampMin = "1", ClampMax = "6"))
	int32 ClodsPerParticle = 3;

	void SetBucketShape(const FSoilBucketShape& InShape) { Shape = InShape; }
	/** Adds a second steel container that holds soil, such as a truck bed. Frame is in world space. Call again to move it. */
	void SetContainer(const FSoilBucketShape& InShape, const FTransform& Frame);
	/** Forgets the container, so the next SetContainer places it without sweeping it through the soil. */
	void ClearContainer() { bHasContainer = false; }
	/**
	 * Where the machine's tracks are now, in world space: X along each track and Z up, from its middle. They push the soil as they
	 * move. Size is half the distance between end wheels, wheel radius and half width, in centimeters. Belt speeds are in cm/s.
	 */
	void SetTracks(const FVector& Size, const FTransform (&Frames)[2], const double (&BeltSpeeds)[2]);
	/** Moves soil forward while the bucket moves. Bucket frames are in world space. */
	void Advance(double Seconds, const FTransform& BucketStart, const FTransform& BucketEnd);
	/** Puts all soil back. */
	void ResetSoil();

	FSoilLoad GetLoad() const;
	/** In the ground, and once dug. kg/m3. */
	double GetDensity() const { return BankDensity; }
	double GetLooseDensity() const { return BankDensity / SwellFactor; }
	/**
	 * The ground in the pit as last scanned, about eight times a second. Meters, from this component's origin.
	 * Does nothing and returns false if Out already holds the latest scan.
	 */
	bool GetSurface(FSoilHeightfield& Out) const;
	int32 GetNumParticles() const { return NumParticles; }

	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
	virtual int32 GetNumMaterials() const override { return 1; }
	virtual UMaterialInterface* GetMaterial(int32 Index) const override { return SoilMaterial; }
	virtual void GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials = false) const override;
	virtual void OnRegister() override;
	virtual void OnUnregister() override;

private:
	FSoilMpmSettings MakeSettings() const;
	/** Component-space position of the solver's origin. */
	FVector SolverOrigin() const;

	TSharedPtr<FSoilRenderState, ESPMode::ThreadSafe> State;
	FSoilBucketShape Shape = FSoilBucketShape::Excavator();
	FSoilBucketShape ContainerShape;
	FTransform ContainerStart;
	FTransform ContainerEnd;
	bool bHasContainer = false;
	FVector TrackSize = FVector::ZeroVector;
	FTransform TrackStart[2];
	FTransform TrackEnd[2];
	double TrackBelt[2] = {};
	bool bHasTracks = false;
	int32 NumParticles = 0;
};

/** A pit of soil and the ground around it. A machine drives it by calling MoveBucket. */
UCLASS()
class VIZDIGSOIL_API ASoilPit : public AActor
{
	GENERATED_BODY()

public:
	ASoilPit();

	UPROPERTY(VisibleAnywhere, Category = "Soil")
	TObjectPtr<USoilComponent> Soil;

	UPROPERTY(VisibleAnywhere, Category = "Soil")
	TArray<TObjectPtr<UStaticMeshComponent>> Ground;

	UPROPERTY(EditAnywhere, Category = "Soil")
	TObjectPtr<UMaterialInterface> GroundMaterial;

	/**
	 * A decal that lays the surrounding ground over soil nobody has touched, so the pit has no edge until it is dug.
	 * Takes the texture parameter Untouched, 1 where the soil is as it was, and the vector PitArea, its corner and size in world space.
	 */
	UPROPERTY(EditAnywhere, Category = "Soil")
	TObjectPtr<UMaterialInterface> TopsoilMaterial;

	UPROPERTY(EditAnywhere, Category = "Soil", meta = (Units = "cm"))
	double GroundReach = 4000.0;

	/** Puts all the soil back as it was. */
	void ResetSoil();

	/** Changes how much ground can be dug, and starts it fresh. Its cost follows its volume. Has to fit inside GroundReach, in multiples of two cells. */
	void SetPitSize(const FVector& Size);

	/** Moves soil forward while the bucket moves. Bucket frames are in world space. */
	void MoveBucket(double Seconds, const FTransform& Start, const FTransform& End);

	/** How far a point on the machine is past where it may go: into the ground or the pit's sides, or for the bucket, out of the soil's area. */
	double Overrun(const FVector& WorldPoint, bool bOnBucket) const;

	/** Height of the ground that can't be dug under a point: around the pit, or its floor. False where the pit's side is in the way. */
	bool GetHardGround(const FVector& WorldPoint, double& OutWorldZ) const;

	virtual void OnConstruction(const FTransform& Transform) override;

private:
	/** Fits the solid ground and the decal around the pit. */
	void PlaceGround();
	/** Takes the decal off soil that has moved since the start. */
	void UpdateTopsoil();

	UPROPERTY(VisibleAnywhere, Category = "Soil")
	TObjectPtr<UDecalComponent> Topsoil;
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> TopsoilInstance;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> UntouchedMap;
	FSoilHeightfield Surface;
	/** Heights when play began, and whether each cell still has them. */
	TArray<float> StartHeights;
	TArray<uint8> Untouched;
	double ReportTime = 0.0;
	double ReportGpuMs = 0.0;
	double LastReport = 0.0;
	int32 ReportFrames = 0;
};
