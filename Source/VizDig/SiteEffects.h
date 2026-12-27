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
 * Fine dirt that runs off a moving bucket is grains that only fall. The dirt that counts is in the soil simulation.
 * Oil from a burst cylinder is mist, made of the same puffs, and drops that fly, fall and stain the ground.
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

	/** Covers FSiteLayout::MarksArea. 0 is untouched and 1 is pressed deepest. */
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

	UPROPERTY(EditAnywhere, Category = "Oil")
	TObjectPtr<UMaterialInterface> MistMaterial;

	UPROPERTY(EditAnywhere, Category = "Oil")
	TObjectPtr<UMaterialInterface> OilMaterial;

	UPROPERTY(EditAnywhere, Category = "Oil")
	TObjectPtr<UStaticMesh> DropMesh;

	UPROPERTY(EditAnywhere, Category = "Dirt")
	TObjectPtr<UMaterialInterface> GrainMaterial;

	UPROPERTY(EditAnywhere, Category = "Dirt")
	TObjectPtr<UStaticMesh> GrainMesh;

	/**
	 * Presses a strip of tread into the dirt. Pitch is the length of one repeat, and Phase moves the pattern along the strip.
	 * Centimeters, in world space. Strength is how crisp it is, from 0 to 1.
	 */
	void Press(EImprint Imprint, const FVector2D& Center, double YawDegrees, double Length, double Width, double Pitch, double Phase, bool bMirror = false, double Strength = 1.0);
	/** Takes away this run's marks, and leaves the ones that were there before. */
	void ClearMarks();

	/** Size is the puff's width when it starts. Thickness is its opacity, 0 to 1. It stays behind when whatever raised it moves on. */
	void Puff(const FVector& Location, const FVector& Velocity, double Size, double Thickness);

	/** One grain of loose dirt that falls until it is out of sight. World space, cm/s. */
	void DropGrain(const FVector& From, const FVector& Velocity);

	/** Sprays hydraulic oil for one frame. Along is the way out of the leak, and Strength goes from 1 down to 0, and bBurst is the first frame. */
	void SprayOil(const FVector& From, const FVector& Along, double Strength, bool bBurst, double Dt);
	/** Oil leaves no stain here, where the ground is dug and its height isn't known. World space. */
	void SetDugArea(const FBox2D& Area) { Dug = Area; }
	void ClearOil();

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
		double Strength;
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
	/** Puffs that share a material. */
	struct FCloud
	{
		TArray<FPuff> Puffs;
		int32 Next = 0;
		bool bShown = false;
		UInstancedStaticMeshComponent* Mesh = nullptr;
	};
	struct FDrop
	{
		FVector Location = FVector::ZeroVector;
		FVector Velocity = FVector::ZeroVector;
		/** Centimeters across. Zero if unused. */
		double Size = 0.0;
		bool bLanded = false;
	};
	static constexpr int32 MaxPuffs = 320;
	static constexpr int32 MaxMist = 280;
	static constexpr int32 MaxDrops = 800;
	static constexpr int32 MaxGrains = 3000;

	void DrawStamps();
	void WipeMarks();
	UInstancedStaticMeshComponent* AddPool(UStaticMesh* Mesh, UMaterialInterface* Material, int32 Count, int32 NumData);
	static FPuff* AddPuff(FCloud& Cloud, const FVector& Location, const FVector& Velocity, double Size, double Thickness);
	void DrawPuffs(FCloud& Cloud, double Dt);
	void DrawDrops(double Dt);
	void DrawGrains(double Dt);

	TArray<FStamp> Stamps;
	FCloud Dusty;
	FCloud Misty;
	TArray<FDrop> Drops;
	int32 NextDrop = 0;
	TArray<FDrop> Grains;
	int32 NextGrain = 0;
	bool bGrainsFalling = false;
	bool bGrainsShown = false;
	/** Drops still in the air. With none, nothing needs drawing again. */
	bool bDropsFlying = false;
	double OwedDrops = 0.0;
	double OwedMist = 0.0;
	FBox2D Dug = FBox2D(ForceInit);

	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> Dust;
	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> Mist;
	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> Oil;
	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> FallingDirt;
};
