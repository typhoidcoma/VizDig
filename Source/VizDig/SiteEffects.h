#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "SiteEffects.generated.h"

class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UStaticMesh;
class UTextureRenderTarget2D;

/**
 * What the machines do to the site besides digging it: marks pressed into the dirt, and dust.
 * Marks are drawn into one texture that the ground materials read, and only while something drives.
 * Dust is a small fixed pool of soft puffs. With nothing in the air it costs nothing.
 */
UCLASS()
class VIZDIG_API USiteEffects : public UActorComponent
{
	GENERATED_BODY()

public:
	USiteEffects();

	/** On the dust, so it isn't taken for part of the site's dressing. */
	static const FName Tag;

	/** The site's effects, or null if there is no site or effects are off. */
	static USiteEffects* Get(const UWorld* World);

	/** Covers FSiteLayout::WorkArea. 0 is untouched and 1 is pressed deepest. */
	UPROPERTY(EditAnywhere, Category = "Marks")
	TObjectPtr<UTextureRenderTarget2D> Marks;

	UPROPERTY(EditAnywhere, Category = "Dust")
	TObjectPtr<UMaterialInterface> DustMaterial;

	UPROPERTY(EditAnywhere, Category = "Dust")
	TObjectPtr<UStaticMesh> DustMesh;

	/** Presses a flat strip into the dirt with ribs across it. Phase moves the ribs along the strip. Centimeters, in world space. */
	void Press(const FVector2D& Center, double YawDegrees, double Length, double Width, double RibSpacing, double RibWidth, double Phase);
	void ClearMarks();

	/** Size is the puff's width when it starts. Thickness is its opacity, 0 to 1. */
	void Puff(const FVector& Location, const FVector& Velocity, double Size, double Thickness);

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	struct FStamp
	{
		FVector2D Center;
		FVector2D Size;
		double Yaw;
		float Value;
	};
	struct FPuff
	{
		FVector Location;
		FVector Velocity;
		double Size = 0.0;
		double Thickness = 0.0;
		double Seed = 0.0;
		double Age = 0.0;
		double Life = 0.0;
	};
	static constexpr int32 MaxPuffs = 96;

	void DrawStamps();
	void DrawPuffs(double Dt);

	/** Flat parts, then ribs, so a strip never covers its own ribs. */
	TArray<FStamp> Flats;
	TArray<FStamp> Ribs;
	TArray<FPuff> Puffs;
	int32 NextPuff = 0;
	bool bDustShown = false;

	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> Dust;
};
