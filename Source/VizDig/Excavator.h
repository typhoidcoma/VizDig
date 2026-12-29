#pragma once

#include "GameFramework/Pawn.h"
#include "HydraulicLinkage.h"
#include "MachineBalance.h"
#include "MachineDamage.h"
#include "MachineSense.h"
#include "SoilSimulation.h"
#include "Excavator.generated.h"

/** What the operator asks for. Each value is -1 to 1. */
struct FExcavatorLevers
{
	double SwingRight = 0.0;
	double StickOut = 0.0;
	double BoomUp = 0.0;
	double BucketCurl = 0.0;
	/** Each track has its own lever. Positive rolls it forward. */
	double LeftTrack = 0.0;
	double RightTrack = 0.0;
};

/** Things an operator asks for that aren't levers. */
enum class EOperatorCommand : uint8
{
	Restart,
	WatchScript,
	WatchByLidar,
	Finish,
	Overlay,
	Truck,
	Assist,
	Lidar,
	NextView,
	Pause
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

	/** Cylinder speeds at full lever with nothing else moving. See docs/machine.md. */
	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (Units = "cm/s"))
	double BoomUpSpeed = 21.5;

	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (Units = "cm/s"))
	double BoomDownSpeed = 30.0;

	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (Units = "cm/s"))
	double StickInSpeed = 41.0;

	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (Units = "cm/s"))
	double StickOutSpeed = 48.0;

	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (Units = "cm/s"))
	double BucketCurlSpeed = 36.0;

	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (Units = "cm/s"))
	double BucketDumpSpeed = 43.0;

	FCylinderSpeeds GetSpeeds() const { return { { BoomUpSpeed, StickInSpeed, BucketCurlSpeed }, { BoomDownSpeed, StickOutSpeed, BucketDumpSpeed } }; }

	/** 8.75 rpm. */
	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (Units = "deg/s"))
	double SwingSpeed = 52.5;

	/** Track speed at full lever, 4.7 km/h. */
	UPROPERTY(EditAnywhere, Category = "Machine|Speed", meta = (ClampMin = "1", ForceUnits = "cm/s"))
	double DriveSpeed = 130.0;

	/** Height of the lowest point of the bucket and stick above the tracks, in centimeters, for the given cylinder lengths. */
	static double LowestPoint(double Boom, double Stick, double Bucket);
	/** How far the bucket reaches away from the machine past its teeth, below ground level, with its lowest point Depth down and tilted by Pitch degrees. */
	static double BucketBehindTeeth(double Pitch, double Depth);

	/**
	 * Cylinder lengths (boom, stick, bucket) that put the bucket's teeth at a point in front of the machine.
	 * Reach is from the swing center and Height from the ground, in centimeters. At 0 degrees the bucket's floor is level.
	 * Positive Pitch drops the teeth and negative curls the bucket. Returns false if the arm can't do it.
	 */
	static bool SolveTeeth(double Reach, double Height, double Pitch, FVector& OutLengths);

	/** Let the soil slow and stall the arm. */
	UPROPERTY(EditAnywhere, Category = "Machine|Strength")
	bool bSoilPushesBack = true;

	/**
	 * Force along each cylinder (boom, stick, bucket) from a load on the bucket, in newtons. Positive pushes the cylinder longer.
	 * Force is forward and up; Torque turns forward toward up, in newton-meters about the origin of the soil's bucket frame.
	 */
	static FVector CylinderLoads(double Boom, double Stick, double Bucket, const FVector2D& Force, double Torque);

	/** The same, from the weight of the boom, stick and empty bucket. */
	static FVector WeightLoads(double Boom, double Stick, double Bucket);
	/** What the swing has to turn, in kg m2. Grows as the arm reaches out and the bucket fills. */
	static double SwingInertia(double Boom, double Stick, double Bucket, double PayloadKg);

	/** Where the machine's weight sits. Machine space. Doesn't count soil in the bucket. */
	static void PlaceWeights(double Boom, double Stick, double Bucket, double SwingDegrees, FMachineWeight (&Out)[6]);

	/** The operator pressed this just now, by key or by gamepad. Finish and the two that watch the script have no button: they are in the pause menu. */
	static bool IsAsked(const class APlayerController& Player, EOperatorCommand Command);
	/** Starts over, finishes, or swaps between the operator and the script, which goes by the exact ground or by the machine's sensors. */
	void Do(EOperatorCommand Command);
	/** The operator last used a gamepad, not the keyboard. */
	bool IsOnGamepad() const { return bOnGamepad; }

	/** The hardest-working joint's load, as a share of what it can push. 1 is a stall. */
	double GetEffort() const { return Effort; }

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void PossessedBy(AController* NewController) override;
	/** Soil in the bucket, or less than zero if there is no pit to dig. */
	double GetPayloadKg() const;
	const class ADumpTruck* GetTruck() const { return Truck.Get(); }
	/** The scanner on the cab roof. Null until play begins. */
	class UCabLidar* GetLidar(int32 Number = 0) const { return Lidars[Number]; }
	/** What the scripted dig goes by. */
	enum class ESenseBy : uint8 { PerfectGround, Lidar, LidarAndBucket };
	static ESenseBy GetSenseBy();
	static int32 GetSenseSeed();
	/** The script is digging, and goes by the sensors. */
	static bool IsScriptedBySensors() { return IsScripted() && GetSenseBy() != ESenseBy::PerfectGround; }
	FMachinePose GetPose() const { return { GetActorTransform(), FVector(BoomLength, StickLength, BucketLength), Swing }; }
	/** The same as the machine's own sensors tell it. */
	FMachinePose GetMeasuredPose() const { return Sense.Measure(GetPose()); }
	/** The map is made with the sensors' errors in it. Not when nobody uses it, so the display shows what the lidar alone can do. */
	bool IsSensing() const { return Recorder.IsValid() || GetSenseBy() != ESenseBy::PerfectGround; }
	/** Where a place on the house would be if the sensors were right. */
	FTransform AsSensed(const FTransform& True, bool bOnBoom) const;
	/** The second lidar rides under the boom. If not, it sits on the cab roof's other corner. */
	static bool IsLidarOnBoom();
	/** A part of the model by name, or null. */
	USceneComponent* FindPart(const TCHAR* PartName) const;
	/** How far the boom is turned up from the pose it was modeled in, in degrees. */
	static double BoomDegrees(double BoomLength);
	/** True while the ground, the pit or the edge of the work area is holding the arm back. */
	bool IsAtLimit() const { return LimitTime > 0.0; }
	/** What the machine's meshes are touching that isn't part of the dig: the truck or anything on the site. Unset if nothing. */
	TOptional<FString> FindTouch() const;
	/** Whether the machine would be hit if Other moved this far in a straight line. */
	bool IsInWayOf(const AActor& Other, const FVector& Move) const;
	/** The last limit reached was the tracks', not the arm's. */
	bool IsTrackLimit() const { return bTrackLimit; }
	/** The arm is pushing hard enough to lift the tracks off the ground, or to drag them over it. */
	bool IsLifting() const { return LiftTime > 0.0; }
	bool IsSliding() const { return SlideTime > 0.0; }
	/** The tracks are moving or being asked to. */
	bool IsDriving() const { return Tracks[0].Speed != 0.0 || Tracks[1].Speed != 0.0 || LastLevers.LeftTrack != 0.0 || LastLevers.RightTrack != 0.0; }
	/** How much of the tracks would stand off the site's pad or on one of its spoil piles, in 20 cm squares. */
	static int32 CountBlockedTrack(const FTransform& Machine, const class FSiteLayout* Site = nullptr);
	/**
	 * How badly the ground suits the machine at a place, in meters and radians. Over 1 it would lean too far, or dirt would catch its
	 * belly or stop its tracks. Weight is where the machine balances, in machine space.
	 */
	static double TrackTrouble(const FTrackGround& Ground, const FVector2D& Location, double Yaw, const FVector2D& Weight);
	/** Load on a joint as a share of what its line relief valve holds. Cylinders in newtons, positive for longer. The swing in newton-meters. */
	static double LoadShare(int32 Joint, double Load);
	/** A load on the arm is pushing oil out over a relief valve. */
	bool IsGivingWay() const { return GiveTime > 0.0; }
	/** Wear from rough handling. A part that wears out ends the job. */
	const FMachineDamage& GetDamage() const { return Damage; }
	/** Where the job is dug from. The machine may start somewhere else. */
	const FTransform& GetWorkSpot() const { return HasActorBegunPlay() || IsActorBeginningPlay() ? Home : GetActorTransform(); }
	/** Which random start this is, or 0 if the machine started at the dig. */
	int32 GetStartNumber() const { return StartNumber; }
	/** How hard the next job is, from 1 to 5. */
	static int32 GetLevel();
	static void SetLevel(int32 Level);
	int32 GetStartLevel() const { return StartNumber > 0 ? StartLevel : 0; }
	/** The job is over and its report is up, so both machines have been switched off. */
	bool IsSwitchedOff() const;
	/** What the operator feels of the machine right now. */
	struct FMachineFeel GetFeel() const;
	/** What the operator or the script asked for this frame. */
	const FExcavatorLevers& GetLevers() const { return LastLevers; }
	/** Part of the bucket is below ground level. Leaning on hard ground doesn't count, though it sinks in a little. */
	bool IsBucketInGround() const;
	/** Lowest point of the bucket above the ground, in centimeters. Negative when it is in the ground. */
	double GetBucketHeight() const;
	/** After a couple of level passes the ground ends up about this much below the bucket's lowest point. Measured on scripted jobs. */
	static constexpr double CutsBelowCm = 0.5;
	/**
	 * Grade assist, as on a real machine. Works the boom so the bucket can't cut below grade, and while the stick moves
	 * with the boom lever at rest near grade, follows the grade. AboveCm is how far the bucket's cut is above grade now.
	 * While it follows, it also works the bucket to stay at HoldTilt, if given one and the bucket lever is at rest.
	 * Lengths and Speeds are for the boom, stick and bucket cylinders. Speeds are what they are doing now, not what was asked
	 * of them, because soil or the end of a cylinder's travel can hold them back.
	 */
	static FExcavatorLevers AssistLevers(const FExcavatorLevers& Wanted, const FVector& Lengths, const FVector& Speeds, const FCylinderSpeeds& MaxSpeeds, double AboveCm, const TOptional<double>& HoldTilt = {});
	/** Only the stick is asked to move, and the cut is close enough to grade for the assist to take the rest. */
	static bool IsFollowingGrade(const FExcavatorLevers& Wanted, double AboveCm);
	/** The bucket's turn from its place in the 3D model, in radians. Positive drops the teeth. */
	static double BucketTilt(const FVector& Lengths);
	bool IsAssistOn() const { return bAssist; }
	/** The operator holds the assist's button to work without it for a moment. */
	bool IsAssistOverridden() const { return bAssistPressed; }
	/** Grade assist changed the levers this frame. */
	bool IsAssisting() const { return bAssisting; }
	/** A script is working the levers. */
	static bool IsScripted();
	/** The script is digging the job, not one of the short demos. */
	static bool IsScriptOnJob();
	/** Most scripts only show the digging, so they start in place. */
	static bool StartsInPlace();
	/** Puts the machine at the dig, or at a random start as VizDig.Machine.Start says. */
	void GoToStart(bool bAtWork);
	/** What the arm can dig level without moving starts this far in front of the machine. Centimeters. */
	static constexpr double DigFrom = 430.0;
	/** It stands this much further back to dig a trench. Reaching further out holds the bucket more upright against the far end. */
	static constexpr double BackForTrench = 70.0;
	/** The bucket hangs this far to the right of the machine's swing center. */
	static constexpr double BucketRight = 37.0;
	/** The looping demo, where the truck leaves after two buckets only to show its trip. */
	static bool IsShortDemo();
	/** The middle of the bucket, in world space. */
	FVector GetBucketLocation() const { return BucketFrame().GetLocation(); }

	virtual void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;

private:
	void LoadStart();
	void AddLidars();
	/** Marks where the bucket is as dug out, going by the machine's own sensors. */
	void TraceBucket();
	/** How far the bucket or stick would be past the ground, the pit or the work area, in centimeters. */
	double Overrun() const { return Overrun(GetActorTransform()); }
	/** The same, if the machine stood somewhere else. */
	double Overrun(const FTransform& Machine) const;
	/** Lets the machine tip, rock and slide on its tracks. */
	void Balance(double Dt);
	void ResetBalance();
	/** Takes in the latest scan of the pit. */
	void ReadGround();
	/** Lets joints slip that carry more than their relief valves hold. */
	void GiveWay(double Dt);
	/** Lets the arm slip so the machine can get to To with this much push behind it. False if the arm holds. */
	bool GiveToTracks(const FTransform& To, double Newtons, double Allowed, double Dt);
	/** What the soil and hard ground do to the bucket. World directions, newtons and newton-meters about the bucket frame. */
	void GetBucketLoad(FVector& OutForce, FVector& OutTorque) const;
	/** Oil is the share of what the levers ask for that the pumps have left. */
	void DriveTracks(double Dt, const FExcavatorLevers& Levers, double Oil);
	/** Turns the tracks, and leaves their marks and dust. Ahead is in centimeters and Right in degrees. */
	void RollTracks(double Ahead, double Right);
	/** Moves the machine through one slice of a frame. */
	void Work(double Dt, const FExcavatorLevers& Levers);
	/** Levers to drive from a random start to the dig, for the demo that tests the starts. */
	FExcavatorLevers DriveIn();
	/** Dust from soil falling out of the bucket. */
	void DustFromBucket(double Dt);
	/** Fine dirt that runs off the edges of a full bucket on the move. Only for looks: it is too fine for the soil simulation, and too little to weigh. */
	void TrickleFromBucket(double Dt);
	/** Seconds since the bucket left the ground, and what the trickle still owes. */
	double SinceDug = 0.0;
	double OwedGrains = 0.0;
	FTransform TrickleFrame;
	/** Engine, hydraulics, tracks and dirt, as loud as the machine is working. */
	void MakeSound(double Dt, const FExcavatorLevers& Levers);
	/** The bucket's frame as the soil sees it, in world space. */
	FTransform BucketFrame() const;
	void UpdateLoads(double Dt);
	/** The bucket or stick is in hard ground or the wall of the pit, further than it can lean. */
	bool IsInHardGround() const;
	/** Adds up what this frame did to the machine. Bucket speed is in m/s. */
	void Rumble(double Dt);
	void Strain(double Dt, const FExcavatorLevers& Levers, const FVector& BucketVelocity);
	/** Fails the job if the machine broke, tipped, or broke a safety rule. */
	void CheckFailure();
	/** After something broke: oil sprays, and the arm sags on a burst cylinder. */
	void ShowBreak(double Dt);
	/** Where oil would leave a burst cylinder, and which way. World space. */
	void FindLeak(int32 Joint, FVector& OutAt, FVector& OutAlong) const;
	void WriteLog();
	void ApplyPose();
	void PoseCylinder(const FHydraulicLinkage& Linkage, double Angle, USceneComponent* Parent, USceneComponent* Joint, const FVector& ParentPivot, int32 FirstPart, int32 NumParts);
	FExcavatorLevers ReadLevers(const class APlayerController& Player) const;
	void ReadView(const APlayerController& Player, double Dt);

	TMap<FName, TWeakObjectPtr<USceneComponent>> Parts;
	double BoomLength = 0.0;
	double StickLength = 0.0;
	double BucketLength = 0.0;
	double Swing = 0.0;
	FMachineAxis BoomAxis;
	FMachineAxis StickAxis;
	FMachineAxis BucketAxis;
	FMachineAxis SwingAxis;
	/** Left, right. In cm/s over the ground. */
	FMachineAxis Tracks[2];
	/** Top speed now, as a share of high gear. The travel motors shift down under load, and back up once it eases. */
	double Gear = 1.0;
	bool bLowGear = false;
	/** How far each track has run, in centimeters. Left, right. */
	double TrackTravel[2] = {};
	/** The same when this frame began. */
	double FrameTravel[2] = {};
	bool bRolling = false;
	/** Travel since each track last left marks, and since it last raised dust. */
	double SinceMark[2] = {};
	double SinceDust[2] = {};
	double LastPayloadKg = 0.0;
	double SpilledKg = 0.0;
	/** Soil leaving the raised bucket, in kg/s, smoothed. */
	double FallingKgS = 0.0;
	/** Only heard: 0 is low idle and 1 is working speed. The engine drops back a few seconds after the levers are let go. */
	double Revs = 0.0;
	double RestTime = 100.0;
	double SinceScrape = 100.0;
	FMachineBalance Body;
	FMachineDamage Damage;
	/** Bucket speed over the last frame, in m/s. */
	double BucketSpeed = 0.0;
	/** Speed at which the arm met something solid with the lever held, and how long ago that began. Arm, swing. */
	double SlamSpeed[2] = {};
	double SlamHeld[2] = {};
	double SinceSlam[2] = {};
	/** Fastest each cylinder went just now, as a share of its top speed, and whether it still sits at its end. */
	double StrokeSpeed[3] = {};
	bool bAtEnd[3] = {};
	/** Corners of the tracks: height last frame, in centimeters, and the fastest way down just now, in m/s. */
	double CornerZ[4] = {};
	double DropSpeed = 0.0;
	double LiftedM = 0.0;
	/** Seconds since something broke, or less than zero. */
	double BrokenTime = -1.0;
	FSoilHeightfield Scan;
	FTrackGround TrackSoil;
	/** Half the height of the model's tracks, in centimeters. Measured from the mesh. */
	double TrackRadius = 0.0;
	double HeldShare[4] = {};
	/** The same, smoothed for longer, for wear. */
	double StrainShare[4] = {};
	/** How hard something just hit, fading, from 0 to 1. */
	double Knock = 0.0;
	/** The controller's motors, so that each update replaces the last one. */
	uint64 FeelHandles[2] = {};
	/** Speed of the drive last frame, in m/s. */
	double LastDriveSpeed = 0.0;
	/** Keep the lifting and sliding messages up briefly. */
	double LiftTime = 0.0;
	double SlideTime = 0.0;
	double GiveTime = 0.0;
	/** Where the level puts the machine: in place to dig. */
	FTransform Home;
	int32 StartNumber = 0;
	int32 StartLevel = 0;
	TSharedPtr<const class FSiteLayout> Site;
	/** Share of their strongest pull the tracks are using, on the harder-working side. */
	double TrackShare = 0.0;
	bool bTrackLimit = false;
	FExcavatorLevers LastLevers;
	bool bAssist = false;
	/** Its button is down while it is on, and for how long. A tap turns it off. */
	bool bAssistPressed = false;
	double AssistPressTime = 0.0;
	/** The bucket's tilt when the assist began to follow the grade. */
	TOptional<double> AssistTilt;
	bool bOnGamepad = false;
	bool bAssisting = false;
	TSharedPtr<class FGradeScript> GradeScript;
	double DemoTime = 0.0;
	/** Where the drive-in demo goes next. */
	TArray<FVector2D> Route;
	bool bDroveIn = false;
	int32 DemoLoads = 0;
	/** Smoothed soil load on the boom, stick and bucket cylinders in newtons, and on the swing in newton-meters. */
	double Loads[4] = {};
	/** Share of its strength each joint is using, shortening and lengthening. Follows the load with a short delay. */
	double Shares[4][2] = {};
	double SoilForce = 0.0;
	double Effort = 0.0;
	double LogTime = 0.0;
	FString Log;
	/** Keeps the limit message up briefly so it does not flicker. */
	double LimitTime = 0.0;
	TWeakObjectPtr<class ASoilPit> Pit;
	TWeakObjectPtr<class ADumpTruck> Truck;
	TWeakObjectPtr<class AGradeJob> Job;

	/** Left and right. */
	UPROPERTY(Transient)
	TObjectPtr<class UCabLidar> Lidars[2];
	/** What they and the bucket have found. */
	TSharedPtr<struct FLidarMap> GroundMap;
	FMachineSense Sense;
	/** Null unless this run is recorded. */
	TSharedPtr<class FSensorRecorder> Recorder;
	UPROPERTY(Transient)
	TArray<TObjectPtr<class UCabCamera>> Cameras;

	UPROPERTY()
	TObjectPtr<class UMachineSound> Sound;

	EExcavatorView View = EExcavatorView::Machine;
	FRotator Orbit = FRotator::ZeroRotator;
	double OrbitDistance = 0.0;
	/** Where the zoom is heading. */
	double ZoomTo = 0.0;
	void SetView(EExcavatorView NewView);
	/** Where the camera is and how fast it moves, held to its mount by a spring. World space. */
	FVector SpringAt = FVector::ZeroVector;
	FVector SpringSpeed = FVector::ZeroVector;
	FVector SpringMount = FVector::ZeroVector;
	bool bSpringSet = false;
	/** Follows Mount like a head on a neck or a camera on a rubber mount. Returns how far it is from the mount, in centimeters. */
	FVector Spring(const FVector& Mount, double Dt, double Hertz, double Damping, double MaxCm);
};
