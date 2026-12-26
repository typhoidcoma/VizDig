#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "SiteEffects.generated.h"

class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UStaticMesh;
class UTexture2D;
class UTextureRenderTarget2D;

/** What is pressed into the dirt. Each is a height map taken from the machine's own model. */
enum class EImprint : uint8
{
	Tire,
	Track
};

/**
 * What the machines do to the site besides digging it: marks pressed into the dirt, and dust.
 * Marks are drawn into one texture that the ground materials read, and only while something drives.
 * Dust is a fixed pool of soft puffs that hang where they were raised. With nothing in the air it costs nothing.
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

	/** One tread block, and one shoe. They repeat along the strip, with the tire's outer edge at V 0. */
	UPROPERTY(EditAnywhere, Category = "Marks")
	TObjectPtr<UTexture2D> TireImprint;

	UPROPERTY(EditAnywhere, Category = "Marks")
	TObjectPtr<UTexture2D> TrackImprint;

	UPROPERTY(EditAnywhere, Category = "Dust")
	TObjectPtr<UMaterialInterface> DustMaterial;

	UPROPERTY(EditAnywhere, Category = "Dust")
	TObjectPtr<UStaticMesh> DustMesh;

	/**
	 * Presses a strip of tread into the dirt. Pitch is the length of one repeat, and Phase moves the pattern along the strip.
	 * Centimeters, in world space.
	 */
	void Press(EImprint Imprint, const FVector2D& Center, double YawDegrees, double Length, double Width, double Pitch, double Phase, bool bMirror = false);
	void ClearMarks();

	/** Size is the puff's width when it starts. Thickness is its opacity, 0 to 1. It stays behind when whatever raised it moves on. */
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
		double FromU;
		double ToU;
		EImprint Imprint;
		bool bMirror;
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
	static constexpr int32 MaxPuffs = 320;

	void DrawStamps();
	void DrawPuffs(double Dt);

	TArray<FStamp> Stamps;
	TArray<FPuff> Puffs;
	int32 NextPuff = 0;
	bool bDustShown = false;

	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> Dust;
};
