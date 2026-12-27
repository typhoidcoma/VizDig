#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "MachineSound.generated.h"

class UAudioComponent;
class USoundBase;

/**
 * Plays a machine's sounds from what the machine is doing, frame by frame. The recordings are in Content/VizDig/Audio, and
 * docs/provenance.md says who made them. Loops fade in and out on their own, so callers only say how loud each should be now.
 */
UCLASS()
class VIZDIG_API UMachineSound : public UActorComponent
{
	GENERATED_BODY()

public:
	UMachineSound();
	virtual void BeginPlay() override;

	/** Keeps a loop at this loudness and pitch, both 1 as recorded. Call it every frame, with zero volume for silence. World space. */
	void Loop(FName Name, double Volume, double Pitch, const FVector& At, double Dt);
	/** Plays a sound once, a little different each time. */
	void Hit(FName Name, double Volume, const FVector& At, double Pitch = 1.0);
	/** One of the three metal knocks. */
	void Clunk(double Volume, const FVector& At);
	/** The camera is inside the cab, with the door shut. */
	void SetInCab(bool bInside) { bInCab = bInside; }
	/** Silences everything without stopping it, such as behind the loading screen. */
	void SetMuted(bool bMute) { bMuted = bMute; }

private:
	UPROPERTY(Transient)
	TMap<FName, TObjectPtr<USoundBase>> Sounds;

	struct FLoop
	{
		TWeakObjectPtr<UAudioComponent> Player;
		double Volume = 0.0;
		double Pitch = 1.0;
	};
	TMap<FName, FLoop> Loops;
	bool bInCab = false;
	bool bMuted = false;
};
