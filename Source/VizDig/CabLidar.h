#pragma once

#include "Components/SceneCaptureComponent2D.h"
#include "SoilSimulation.h"
#include "CabLidar.generated.h"

class ASoilPit;
class FRHIGPUTextureReadback;
struct FGradeTarget;

enum class ELidarHit : uint8
{
	Ground,
	/** The machine sees its own arm and bucket. These never reach the map. */
	Machine
};

struct FLidarPoint
{
	/** From the middle of the pit at ground level, in meters. */
	FVector3f At = FVector3f::ZeroVector;
	ELidarHit Hit = ELidarHit::Ground;
};

/** How the lidar's map of the ground compares with the ground the simulation knows. */
struct FLidarCheck
{
	/** Share of the target area the lidar has ever seen, 0 to 1. */
	double Seen = 0.0;
	/** Share of the target area seen in the last second. */
	double Fresh = 0.0;
	/** Lidar height minus true height, over the cells it has seen. */
	double RmsCm = 0.0;
	double BiasCm = 0.0;
	/** Half the cells are closer than this. */
	double MedianCm = 0.0;
	/** Share within tolerance of the target, going by the lidar alone. */
	double InTolerance = 0.0;
};

/** Builds a height map of the pit out of scans, one square per cell of the soil's own scan. A square never seen is not a number. */
struct VIZDIG_API FLidarMap
{
	FSoilHeightfield Ground;
	/** When each square was last seen, in seconds. */
	TArray<double> SeenAt;

	void Reset(const FIntPoint& Size, double CellSizeM, const FVector2D& OriginM);
	void Add(TConstArrayView<FLidarPoint> Points, double Now);
	FLidarCheck Check(const FSoilHeightfield& Truth, const FGradeTarget& Target, double ToleranceCm, double Now) const;
};

/**
 * A spinning lidar at the front corner of the cab roof, with the figures of a common 128-channel wide-view scanner.
 * Unreal renders the depth it can see, so it sees the same dirt the player does and nothing behind the bucket or a bank.
 * Only the part of its turn that faces the dig is scanned.
 */
UCLASS()
class VIZDIG_API UCabLidar : public USceneCaptureComponent2D
{
	GENERATED_BODY()

public:
	UCabLidar();
	virtual ~UCabLidar() override;

	static constexpr int32 Channels = 128;
	static constexpr double ViewDegrees = 90.0;
	/** The part of each turn that is simulated. */
	static constexpr double AroundDegrees = 110.0;
	/** Around a full turn. */
	static constexpr int32 StepsPerTurn = 1024;
	static constexpr double ScansPerSecond = 10.0;
	/** One standard deviation of a single range. */
	static constexpr double RangeNoiseCm = 2.0;
	static constexpr double MaxRangeCm = 3500.0;

	void Start(ASoilPit& InPit, USceneComponent* InBucket);
	/** Forgets what it has seen. */
	void Forget();

	const FLidarMap& GetMap() const { return Map; }
	/** The latest scan. */
	const TArray<FLidarPoint>& GetPoints() const { return Points; }
	double GetTime() const { return Time; }
	/** Goes up with every scan. */
	uint32 GetScanNumber() const { return ScanNumber; }

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	void ReadScan(const TArray<float>& Depths);
	/** Safe to call from any thread, as long as nothing is moving. */
	bool IsMachine(const FVector& World) const;

	/** A part of the machine, where it was when the scan was taken. */
	struct FPart
	{
		TWeakObjectPtr<UPrimitiveComponent> Mesh;
		FTransform Then;
		FBox Box;
		/** A ball around the part, room included, to pass over most points quickly. */
		FVector Middle;
		double ReachSquared = 0.0;
		bool bBucket = false;
	};

	enum class EStage : uint8 { Idle, Drawn, Copying };

	TWeakObjectPtr<ASoilPit> Pit;
	TWeakObjectPtr<USceneComponent> Bucket;
	FLidarMap Map;
	TArray<FLidarPoint> Points;
	TArray<FPart> Machine;
	TSharedPtr<FRHIGPUTextureReadback, ESPMode::ThreadSafe> Readback;
	/** Filled on the render thread. */
	struct FResult
	{
		TArray<float> Depths;
		TAtomic<bool> bReady{ false };
	};
	TSharedPtr<FResult, ESPMode::ThreadSafe> Result;
	EStage Stage = EStage::Idle;
	FTransform ScanFrom;
	double Time = 0.0;
	double SinceScan = 0.0;
	uint32 ScanNumber = 0;
};
