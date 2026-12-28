#pragma once

#include "Components/SceneCaptureComponent2D.h"
#include "CabCamera.generated.h"

class FRHIGPUTextureReadback;

/** What a pixel shows. */
enum class ECameraLabel : uint8
{
	Other,
	Dirt,
	Machine,
	Truck
};

/** One picture, with the distance and the label of every pixel. */
struct FCameraShot
{
	int32 Width = 0;
	int32 Height = 0;
	double Time = 0.0;
	TArray<FColor> Color;
	/** Along the camera's view, in centimeters. */
	TArray<float> Depth;
	TArray<uint8> Label;
};

/**
 * A camera on the cab. Labels come from drawing the depth again without the dirt, without the machine and without the truck:
 * a pixel that gets further away showed the one that is gone. Takes several passes, so it only runs while a recording asks for pictures.
 */
UCLASS()
class VIZDIG_API UCabCamera : public USceneCaptureComponent2D
{
	GENERATED_BODY()

public:
	UCabCamera();
	virtual ~UCabCamera() override;

	static constexpr int32 Width = 960;
	static constexpr int32 Height = 540;
	static constexpr double AcrossDegrees = 80.0;

	/** Any of these may be null. */
	void Start(UPrimitiveComponent* Dirt, AActor* Machine, AActor* Truck);
	/** Asks for a picture of this frame. False if the last one is still on its way. */
	bool Shoot(double Time);
	/** Hands over a finished picture. Call every frame. */
	bool Collect(FCameraShot& Out);

private:
	/** The full picture's depth, then without dirt, machine and truck. */
	static constexpr int32 NumDepths = 4;
	USceneCaptureComponent2D* AddDepth(const TCHAR* Name);

	UPROPERTY(Transient)
	TObjectPtr<USceneCaptureComponent2D> Depths[NumDepths];

	enum class EStage : uint8 { Idle, Drawn, Copying };
	struct FResult
	{
		TArray<FColor> Color;
		TArray<float> Depths[NumDepths];
		TAtomic<bool> bReady{ false };
	};
	TSharedPtr<FRHIGPUTextureReadback, ESPMode::ThreadSafe> Readbacks[NumDepths + 1];
	TSharedPtr<FResult, ESPMode::ThreadSafe> Result;
	EStage Stage = EStage::Idle;
	uint64 DrawnFrame = 0;
	double ShotTime = 0.0;
};
