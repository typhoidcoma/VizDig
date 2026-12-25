#pragma once

#include "GameFramework/HUD.h"
#include "GameFramework/Pawn.h"
#include "HydraulicLinkage.h"
#include "Excavator.generated.h"

/** What the operator asks for. Each value is -1 to 1. */
struct FExcavatorLevers
{
	double SwingRight = 0.0;
	double StickOut = 0.0;
	double BoomUp = 0.0;
	double BucketCurl = 0.0;
};

UENUM()
enum class EExcavatorView : uint8
{
	Machine,
	Operator,
	Bucket
};

/**
 * A drivable excavator. The cylinders are the machine's state: levers set their speed, and the joint angles follow from their lengths.
 * The Blueprint supplies the parts. Joints are the scene components House, Boom, Stick and Bucket.
 */
UCLASS()
class VIZDIG_API AExcavator : public APawn
{
	GENERATED_BODY()

public:
	AExcavator();

	static const FHydraulicLinkage BoomLinkage;
	static const FHydraulicLinkage StickLinkage;
	static const FHydraulicLinkage BucketLinkage;
	/** How far each cylinder's fixed barrel reaches from its base pin, and its rod from the rod pin, in centimeters. Boom, stick, bucket. */
	static const double BarrelReach[3];
	static const double RodReach[3];

	/** Starting cylinder travel. 0 is fully retracted and 1 is fully extended. */
	UPROPERTY(EditAnywhere, Category = "Machine|Start", meta = (ClampMin = "0", ClampMax = "1"))
	double BoomTravel;

	UPROPERTY(EditAnywhere, Category = "Machine|Start", meta = (ClampMin = "0", ClampMax = "1"))
	double StickTravel;

	UPROPERTY(EditAnywhere, Category = "Machine|Start", meta = (ClampMin = "0", ClampMax = "1"))
	double BucketTravel;

	UPROPERTY(EditAnywhere, Category = "Machine|Start", meta = (Units = "deg"))
	double SwingDegrees = 0.0;

	/** Cylinder speeds at full lever. */
	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (Units = "cm/s"))
	double BoomSpeed = 36.0;

	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (Units = "cm/s"))
	double StickSpeed = 48.0;

	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (Units = "cm/s"))
	double BucketSpeed = 46.0;

	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (Units = "deg/s"))
	double SwingSpeed = 50.0;

	/** Stops the bucket at the height the tracks stand on. Turn off where the machine digs below itself. */
	UPROPERTY(EditAnywhere, Category = "Machine")
	bool bStopAtGround = true;

	/** Height of the lowest point of the bucket and stick above the tracks, in centimeters, for the given cylinder lengths. */
	static double LowestPoint(double Boom, double Stick, double Bucket);

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void PossessedBy(AController* NewController) override;
	virtual void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;

private:
	USceneComponent* FindPart(const TCHAR* PartName) const;
	void LoadStart();
	void ApplyPose();
	void PoseCylinder(const FHydraulicLinkage& Linkage, double Angle, USceneComponent* Parent, USceneComponent* Joint, const FVector& ParentPivot, int32 FirstPart, int32 NumParts);
	FExcavatorLevers ReadLevers(const class APlayerController& Player) const;
	void ReadView(const APlayerController& Player);

	TMap<FName, TWeakObjectPtr<USceneComponent>> Parts;
	double BoomLength = 0.0;
	double StickLength = 0.0;
	double BucketLength = 0.0;
	double Swing = 0.0;
	FMachineAxis BoomAxis;
	FMachineAxis StickAxis;
	FMachineAxis BucketAxis;
	FMachineAxis SwingAxis;
	double DemoTime = 0.0;

	EExcavatorView View = EExcavatorView::Machine;
	FRotator Orbit = FRotator::ZeroRotator;
	double OrbitDistance = 0.0;
	void SetView(EExcavatorView NewView);
};

/** One line that shows the controls. */
UCLASS()
class VIZDIG_API AExcavatorHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;
};
