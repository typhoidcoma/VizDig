#pragma once

#include "Components/PrimitiveComponent.h"
#include "GameFramework/Actor.h"
#include "SoilBin.generated.h"

class FSoilRenderState;
class UStaticMeshComponent;

/** Simulates soil on the GPU and draws every particle as a small clod. Component origin is the corner of the solver's domain. */
UCLASS()
class VIZDIGSOIL_API USoilComponent : public UPrimitiveComponent
{
	GENERATED_BODY()

public:
	USoilComponent();

	UPROPERTY(EditAnywhere, Category = "Soil")
	TObjectPtr<UMaterialInterface> SoilMaterial;

	/** Internal friction angle in degrees. */
	UPROPERTY(EditAnywhere, Category = "Soil", meta = (ClampMin = "5", ClampMax = "50", Units = "deg"))
	float FrictionAngle = 35.f;

	/** Moves soil forward. Bucket poses are in meters, in component space. */
	void Advance(float Seconds, const FTransform& BucketStart, const FTransform& BucketEnd);

	int32 GetNumParticles() const { return NumParticles; }

	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
	virtual int32 GetNumMaterials() const override { return 1; }
	virtual UMaterialInterface* GetMaterial(int32 Index) const override { return SoilMaterial; }
	virtual void GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials = false) const override;
	virtual void OnRegister() override;
	virtual void OnUnregister() override;

private:
	TSharedPtr<FSoilRenderState, ESPMode::ThreadSafe> State;
	int32 NumParticles = 0;
};

/** A bin of soil with a simple bucket digging in a loop. Runs in Play. */
UCLASS()
class VIZDIGSOIL_API ASoilBin : public AActor
{
	GENERATED_BODY()

public:
	ASoilBin();

	UPROPERTY(VisibleAnywhere, Category = "Soil")
	TObjectPtr<USoilComponent> Soil;

	UPROPERTY(VisibleAnywhere, Category = "Soil")
	TObjectPtr<USceneComponent> Bucket;

	UPROPERTY(VisibleAnywhere, Category = "Soil")
	TArray<TObjectPtr<UStaticMeshComponent>> BucketPlates;

	UPROPERTY(VisibleAnywhere, Category = "Soil")
	TArray<TObjectPtr<UStaticMeshComponent>> BinWalls;

	virtual void Tick(float DeltaSeconds) override;

private:
	double LoopTime = 0.0;
	double ReportTime = 0.0;
	double ReportGpuMs = 0.0;
	int32 ReportFrames = 0;
};
