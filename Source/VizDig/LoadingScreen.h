#pragma once

#include "Subsystems/WorldSubsystem.h"
#include "LoadingScreen.generated.h"

class SLoadingScreen;

/**
 * Covers the view until the site has stopped popping in: props placed, soil measured, textures sharp, shaders ready and frames steady.
 * The machines and the job clock wait for it. Another copy of the same screen covers the time before the level exists.
 */
UCLASS()
class VIZDIG_API ULoadingScreen : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** False once the screen starts to fade, and always false in tests, which have no view to cover. */
	static bool IsUp(const UWorld* World);

	/** Shows the screen while a level loads, before there is a world to draw in. */
	static void CoverLevelLoads();

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& World) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual TStatId GetStatId() const override;

private:
	/** How much is left to do in a step. Zero means it is done. */
	int32 Remaining(int32 Step) const;
	void Remove();

	TSharedPtr<SLoadingScreen> Screen;
	bool bUp = false;
	bool bMessagesWereOn = true;
	int32 Step = 0;
	/** The most that was left to do in this step, and the least so far. */
	int32 Most = 0;
	int32 Least = MAX_int32;
	int32 SteadyFrames = 0;
	double Started = 0.0;
	double LastProgress = 0.0;
	double FadeStart = 0.0;
};
