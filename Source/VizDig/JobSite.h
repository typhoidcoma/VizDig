#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Containers/Ticker.h"
#include "JobSite.generated.h"

class ADirectionalLight;
class FSiteLayout;
class UMaterialInterface;
class UMaterialParameterCollection;
class UPCGComponent;
class USiteEffects;
class UProceduralMeshComponent;

/**
 * An earthwork site around the machines, made from a seed: ground, haul road, cut banks, soil color and sun.
 * Its PCG graph dresses it. The seed is saved with the level, so the site is permanent: it never changes until someone picks another seed.
 */
UCLASS()
class VIZDIG_API AJobSite : public AActor
{
	GENERATED_BODY()

public:
	AJobSite();

	/** The same number always gives the same site. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Site")
	int32 Seed = 1;

	UPROPERTY(EditAnywhere, Category = "Site")
	TObjectPtr<UMaterialInterface> GroundMaterial;

	/** Carries the soil color to the ground and to the live dirt. */
	UPROPERTY(EditAnywhere, Category = "Site")
	TObjectPtr<UMaterialParameterCollection> SoilColors;

	UPROPERTY(VisibleAnywhere, Category = "Site")
	TObjectPtr<UPCGComponent> Dressing;

	UPROPERTY(VisibleAnywhere, Category = "Site")
	TObjectPtr<USiteEffects> Effects;

	/** Picks a new seed and builds that site. */
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Site")
	void NewSite();

	/** Builds the site for the current seed. */
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Site")
	void Rebuild();

	UFUNCTION(BlueprintCallable, Category = "Site")
	void SetSeed(int32 InSeed);

	/** Such as "Site 4821, Red clay". */
	FString Describe() const;
	/** Tread marks in the ruts that were there before the job. */
	void PressOldPrints();

	TSharedPtr<const FSiteLayout> GetLayout() const { return Layout; }
	/** Everything the site is dressed with has been placed. */
	bool IsDressed() const { return bDressed; }

	virtual void PostRegisterAllComponents() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void BeginDestroy() override;
#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& Event) override;
#endif

private:
	void BuildGround();
	void ApplyLook();
	void Dress();
	void OnDressed(UPCGComponent* Component);

	UPROPERTY(Transient, DuplicateTransient)
	TObjectPtr<UProceduralMeshComponent> Ground;

	TSharedPtr<const FSiteLayout> Layout;
	FTSTicker::FDelegateHandle PendingDress;
	bool bDressed = false;
	double DressStart = 0.0;
	double GroundMs = 0.0;
};
