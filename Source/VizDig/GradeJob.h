#pragma once

#include "CabLidar.h"
#include "CycleTimer.h"
#include "GameFramework/Actor.h"
#include "Grade.h"
#include "SoilSimulation.h"
#include "GradeJob.generated.h"

class ADumpTruck;
class AExcavator;
class ASoilPit;
class UDecalComponent;
class UMaterialInstanceDynamic;
class UTexture2D;

enum class EJobStage : uint8
{
	/** Waiting for the bucket to first enter the ground. */
	Ready,
	Working,
	Done
};

/** A finished run of a job, read from its report. */
struct FJobRun
{
	double Score = 0.0;
	double RmsCm = 0.0;
	double InTolerance = 0.0;
	double Seconds = 0.0;
};

/**
 * A digging job: a target grade to reach, scored from the simulated ground as it changes.
 * Times every load cycle, colors the soil by how far it is from grade, and writes a report when the job ends.
 */
UCLASS()
class VIZDIG_API AGradeJob : public AActor
{
	GENERATED_BODY()

public:
	AGradeJob();

	/** Middle of the area to grade, from the middle of the pit. */
	UPROPERTY(EditAnywhere, Category = "Job", meta = (Units = "cm"))
	FVector2D Center = FVector2D(60, -30);

	UPROPERTY(EditAnywhere, Category = "Job", meta = (Units = "cm"))
	FVector2D Size = FVector2D(560, 400);

	UPROPERTY(EditAnywhere, Category = "Job", meta = (ClampMin = "0", Units = "cm"))
	double Depth = 30.0;

	/** Rise along X, in percent. */
	UPROPERTY(EditAnywhere, Category = "Job", meta = (ClampMin = "-20", ClampMax = "20", Units = "percent"))
	double Slope = 0.0;

	UPROPERTY(EditAnywhere, Category = "Job", meta = (ClampMin = "0.5", Units = "cm"))
	double Tolerance = 3.0;

	/** Finishing in this time or less earns full points for speed. */
	UPROPERTY(EditAnywhere, Category = "Job", meta = (ClampMin = "1", Units = "s"))
	double ParTime = 550.0;

	/** This much of the area has to be within tolerance to pass. A script stops there, and a person decides when to stop. The same on every level, because the tolerance gets tighter. */
	UPROPERTY(EditAnywhere, Category = "Job", meta = (ClampMin = "1", ClampMax = "100", Units = "percent"))
	double PassMark = 60.0;

	/** The job fails after this many times the par time. 0 never does. */
	UPROPERTY(EditAnywhere, Category = "Job", meta = (ClampMin = "0"))
	double TimeLimit = 3.0;

	/** A decal material that takes the texture parameter Grade. */
	UPROPERTY(EditAnywhere, Category = "Job")
	TObjectPtr<UMaterialInterface> OverlayMaterial;

	EJobStage GetStage() const { return Stage; }
	const FGradeResult& GetResult() const { return Result; }
	const FSoilHeightfield& GetGround() const { return Ground; }
	/** How well the lidar on the cab knows the ground. */
	const FLidarCheck& GetLidarCheck() const { return LidarCheck; }
	const FCycleTimer& GetTimer() const { return Timer; }
	const AExcavator* GetMachine() const { return Machine.Get(); }
	const ADumpTruck* GetTruck() const { return Truck.Get(); }
	const ASoilPit* GetPit() const { return Pit.Get(); }
	FGradeTarget GetTarget() const;
	/** Which random dig this is, and how hard. Zero for the standard job. */
	int32 GetPitNumber() const { return PitNumber; }
	int32 GetPitLevel() const { return PitNumber > 0 ? PitLevel : 0; }
	bool IsTrench() const { return bTrench; }
	/** Where the machine starts to dig a trench: in line with it, and close enough to reach all of it. Other digs start from Home. */
	FTransform GetWorkSpot(const FTransform& Home) const;
	/** Error before any digging. */
	double GetStartRmsCm() const { return StartResult.RmsCm; }
	/** Soil put in the truck since the job began, or set down outside the pit if there is no truck. */
	double GetMovedKg() const;
	double GetTonnesPerHour() const;
	/** How much of the cut is done, from 0 to 1. */
	double GetCutDone() const;
	FJobScore GetScore() const { return HasFailed() ? FJobScore() : ScoreJob(StartResult, Result, Timer.GetElapsed(), ParTime); }
	/** This run, best earlier run by a person without grade assist, and best run by the script. Unset if there isn't one. */
	FJobRun GetRun() const;
	const TOptional<FJobRun>& GetPersonBest() const { return PersonBest; }
	const TOptional<FJobRun>& GetScriptBest() const { return ScriptBest; }
	/** Time from first touching the levers until the bucket first cut the target area, when the machine started somewhere else. Not part of the score. */
	double GetSetupSeconds() const { return SetupSeconds; }
	/** A script worked the levers for some of this run. */
	bool WasScripted() const { return bScripted; }
	/** Grade assist worked the boom for some of this run. */
	bool WasAssisted() const { return bAssisted; }
	const TOptional<FJobRun>& GetAssistBest() const { return AssistBest; }
	/** Would finishing now pass, or did it. */
	bool HasPassed() const { return !HasFailed() && FPassRule{ PassMark }.Passes(StartResult, Result); }
	bool IsTooWide() const { return FPassRule::IsTooWide(StartResult, Result); }
	/** How much may be dug outside the area. */
	double GetOutsideLimitM3() const { return FPassRule::OutsideLimitM3(StartResult); }
	/** A or Enter ends a job that has passed. The truck needs A. */
	bool HasQuickFinish() const { return Stage == EJobStage::Working && !bScripted && HasPassed(); }
	/** So a double press doesn't skip the report. */
	bool CanRestart() const { return Stage == EJobStage::Done && SinceDone > 0.7; }
	/** How far the bucket's cut is above the target, in centimeters. False if the bucket isn't over the target area. */
	bool GetBucketAboveTarget(double& OutCm) const;
	/** Payload as a share of what the bucket holds level full. */
	double FillFactor(double PayloadKg) const;
	int32 GetSiteSeed() const;
	/** The report's file, once the job is done. */
	const FString& GetReportPath() const { return ReportPath; }
	bool IsOverlayShown() const { return bShowOverlay; }

	void Restart();
	/** Ends the job and writes the report. */
	void Finish();
	/** Ends the job at once with no score. What reads like "You touched the dump truck", and Why says more. */
	void Fail(const FString& What, const FString& Why = FString());
	/** The report waits a moment after a failure, so the operator sees what happened. */
	bool IsReportUp() const { return Stage == EJobStage::Done && (!HasFailed() || SinceDone > 3.5); }
	bool HasFailed() const { return !FailedBy.IsEmpty(); }
	const FString& GetFailure() const { return FailedBy; }
	const FString& GetFailureCause() const { return FailedWhy; }
	/** Seconds until the job fails, or unset if it has no limit. */
	TOptional<double> GetTimeLeft() const;
	void SetOverlayShown(bool bShow);

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void Tick(float DeltaSeconds) override;

private:
	/** Sets the target and the ground around it: a random dig, or the standard one set on this actor. */
	void ChoosePit();
	void UpdateOverlay();
	void WriteReport();
	/** Finds the best earlier runs of this same job among the saved reports. */
	void ReadBestRuns();
	void ReadRun(const FString& File);

	UPROPERTY()
	TObjectPtr<UDecalComponent> Overlay;
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> OverlayInstance;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> OverlayTexture;

	TWeakObjectPtr<ASoilPit> Pit;
	TWeakObjectPtr<AExcavator> Machine;
	TWeakObjectPtr<ADumpTruck> Truck;
	EJobStage Stage = EJobStage::Ready;
	/** The target set on this actor. */
	FDigPlan Standard;
	int32 PitNumber = 0;
	int32 PitLevel = 0;
	bool bTrench = false;
	FSoilHeightfield Ground;
	FGradeResult Result;
	FLidarCheck LidarCheck;
	uint32 LastScan = 0;
	FCycleTimer Timer;
	/** The first scan of the job. */
	FGradeResult StartResult;
	double SetupSeconds = 0.0;
	/** What ended the job early, if anything did. */
	FString FailedBy;
	FString FailedWhy;
	double SinceDone = 0.0;
	bool bScripted = false;
	bool bAssisted = false;
	TOptional<FJobRun> AssistBest;
	TOptional<FJobRun> PersonBest;
	TOptional<FJobRun> ScriptBest;
	/** Total when the job ended. */
	double MovedAtEnd = 0.0;
	/** Without a truck: set down outside the pit so far, and what the bucket carried out of the pit this time. */
	void WatchPile();
	double PiledKg = 0.0;
	double CarriedOutKg = 0.0;
	FString ReportPath;
	bool bShowOverlay = true;
};
