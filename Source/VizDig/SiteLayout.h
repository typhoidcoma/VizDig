#pragma once

#include "CoreMinimal.h"
#include "SiteLayout.generated.h"

/** Things the layout places one by one, because where they stand matters. */
UENUM()
enum class ESitePiece : uint8
{
	SiltFence,
	Stake,
	Cone,
	Barrier,
	Trailer,
	Toilet,
	Pipes,
	FuelTank,
	LightTower,
	PowerPole,
	Wire,
	Foundation,
	ParkedTruck,
	ParkedExcavator,
	Container,
	Dumpster,
	Lumber,
	Rebar,
	TrenchBox,
	Manholes,
	CementPallet,
	Pallets,
	Drums,
	Tires,
	Generator,
	Fence,
	Sign,
	SurveyBase,
	Count UMETA(Hidden)
};

/** Kinds of ground that loose dressing can be scattered on. */
UENUM()
enum class ESiteZone : uint8
{
	/** Undisturbed ground, in natural clumps. */
	Field,
	/** Below cut banks and around spoil piles. */
	Rubble,
	/** Beside the haul road. */
	Shoulder,
	/** The worked pad, away from the machines. */
	Pad
};

/** The ground at one place. Shares run from 0 to 1. */
struct FSiteGround
{
	double Height = 0.0;
	float Road = 0.f;
	float Cut = 0.f;
	float Field = 0.f;
	float Loose = 0.f;
	float Rubble = 0.f;
};

struct FSitePlaced
{
	FTransform Transform;
	/** Space it takes up on the ground. */
	double Radius = 0.0;
};

/** Where something heavy drove before the job began, and what it left behind. Centimeters. */
struct FSiteTrail
{
	/** The middle of the vehicle, a point every StepCm. */
	TArray<FVector2D> Path;
	static constexpr double StepCm = 30.0;
	double HalfGauge = 0.0;
	double Width = 0.0;
	double Depth = 0.0;
	bool bTracked = false;
};

/** What the dirt looks like. Colors are linear. */
struct FSiteSoil
{
	const TCHAR* Name;
	FLinearColor Loose;
	FLinearColor Deep;
};

/**
 * Where everything on a job site goes, worked out from one seed. The same seed always gives the same site.
 *
 * Constraints come first: the ground the machines work on is dead flat, and nothing stands where they swing or drive.
 * The excavator is at the origin facing +X, and the truck drives along +X beside it. Units are centimeters.
 */
class VIZDIG_API FSiteLayout
{
public:
	explicit FSiteLayout(int32 InSeed);

	int32 Seed = 0;

	/** Everything the soil can reach. Its ground must be flat, because the solver's is. */
	static const FBox2D WorkArea;
	/** The pit, where the excavator stands to dig it, and the truck's lane. Graded dead level, without a rut. */
	static bool IsGraded(const FVector2D& P);
	/** Ruts here are shallower than one clod, because the solver takes its ground to be flat. */
	static constexpr double ShallowRut = 4.0;
	/** Ground that keeps track and tire marks: the biggest pad there can be. M_SiteGround and M_SoilClod read the marks with the same corners. */
	static const FBox2D MarksArea;
	/** Reach of the arm and tail, with room to spare. */
	static constexpr double SwingRadius = 1250.0;
	/** Between the usual camera and the machines. Nothing tall goes here. */
	static const FBox2D ViewArea;
	/** Half the size of the dressed site. */
	static constexpr double Extent = 26000.0;
	/** How far the bare ground carries on, to make a horizon. */
	static constexpr double Horizon = 400000.0;

	/** The graded pad. */
	FBox2D Pad;
	FSiteSoil Soil;
	FRotator Sun;
	TArray<FVector> Road;
	static constexpr double RoadHalfWidth = 380.0;

	const TArray<FSitePlaced>& GetPieces(ESitePiece Piece) const { return Pieces[int32(Piece)]; }
	FSiteGround Sample(const FVector2D& P) const;
	double Height(const FVector2D& P) const { return Sample(P).Height; }
	FVector Normal(const FVector2D& P) const;
	/** How much of a kind of dressing belongs here, from 0 to 1. */
	double ZoneShare(ESiteZone Zone, const FVector2D& P) const;
	/** Distance to the nearest place that must stay clear, or to anything placed. Negative inside. */
	double Clearance(const FVector2D& P) const;
	/** Distance to where the machines work. Negative inside. */
	static double WorkClearance(const FVector2D& P);

	/** Height of whatever solid thing stands here, such as a container, a parked machine or a spoil pile. Zero on open ground. */
	double ObstacleHeight(const FVector2D& P) const;
	/** Height of loose dirt heaped here. Zero on open ground and where a prop stands. */
	double SpoilHeight(const FVector2D& P) const;
	/** Ruts left by earlier traffic: below zero in a wheel's path, and above it where the dirt was squeezed out beside one. */
	double RutHeight(const FVector2D& P) const;
	const TArray<FSiteTrail>& GetTrails() const { return Trails; }
	bool IsOnPad(const FVector2D& P) const { return PadDistance(P) <= 0.0; }
	/** Nowhere to drive: something is in the way, or it is off the graded pad. */
	bool IsBlocked(const FVector2D& P) const { return PadDistance(P) > 0.0 || ObstacleHeight(P) > 10.0; }

	/**
	 * Somewhere on the pad to start the machine, so that getting set up is part of the job. The same number always gives the same place.
	 * Level 1 is a few meters from Work and nearly square to it. Level 5 is anywhere on the pad, facing any way.
	 * There is always room for the arm and to turn there, and a way to drive from there to Work. KeepOff is the ground to be dug.
	 */
	bool FindStart(int32 Number, int32 Level, const FTransform& Work, const FBox2D& KeepOff, FTransform& Out) const;
	/** Whether the tracks fit all the way from one place to another. */
	bool CanDriveBetween(const FVector2D& From, const FVector2D& To) const { return FindRoute(From, To).Num() > 0; }
	/** Room around a machine standing or driving here, counting the truck's lane as taken. */
	bool HasRoom(const FVector2D& P, double Radius) const;
	/** Places to drive to in turn, in straight lines, ending at To. Empty if there is no way. */
	TArray<FVector2D> FindRoute(const FVector2D& From, const FVector2D& To) const;

	/** A number that changes if anything about the site does. */
	uint32 Hash() const;

private:
	/** A straight cut into higher ground, in one or more steps. */
	struct FBank
	{
		FVector2D Point;
		FVector2D Uphill;
		TArray<FVector2D> Steps; // Distance from the toe, and rise.
		double Middle = 0.0;
		double HalfLength = 0.0;
	};
	struct FPile
	{
		FVector2D Center;
		double Radius = 0.0;
		double Height = 0.0;
		double Stretch = 1.0;
		double Yaw = 0.0;
	};

	double Noise(const FVector2D& P, double Size, int32 Layer) const;
	double PadDistance(const FVector2D& P) const;
	void MapObstacles();
	/** Ground before the road is graded through it. */
	double Natural(const FVector2D& P, FSiteGround* Out = nullptr) const;
	double PileHeight(const FPile& Pile, const FVector2D& P) const;
	/** Distance from the middle of the road, and the road's height there. */
	double RoadDistance(const FVector2D& P, double& OutHeight) const;
	/** Room for a circle clear of the work, the road, spoil and everything placed. Low things may stand in front of the camera. */
	bool IsFree(const FVector2D& P, double Radius, bool bNeedsFlat, bool bLow = false) const;
	bool FindSpot(FRandomStream& Random, const FBox2D& Where, double Radius, bool bNeedsFlat, FVector2D& Out, bool bLow = false) const;
	/** Panels of a fence that follows the ground, wherever Allowed says one may stand. */
	void PlacePanels(ESitePiece Piece, const FVector2D& From, const FVector2D& To, double Length, TFunctionRef<FVector2D(const FVector2D&)> Bend, TFunctionRef<bool(const FVector2D&, const FSiteGround&)> Allowed);
	void Place(ESitePiece Piece, const FVector2D& P, double Yaw, double Radius, const FVector& Scale = FVector::OneVector);

	void MakeRoad(FRandomStream& Random);
	void MakeBanks(FRandomStream& Random);
	void MakePlant(FRandomStream& Random);
	void MakeEdges(FRandomStream& Random);
	void MakePowerLine(FRandomStream& Random);
	/** What is being built, what it is built from, and what the crew has parked and stacked around it. */
	void MakeYard();
	void MakeFence();
	/** Last, so that everything else is already in the way. */
	void MakeRuts();

	FVector2D NoiseOffset;
	double HillHeight = 0.0;
	TArray<FBank> Banks;
	TArray<FPile> Piles;
	TArray<FSitePlaced> Pieces[int32(ESitePiece::Count)];
	/** Heights of solid things over the pad, in centimeters. */
	TArray<uint16> Obstacles;
	/** The same, for the spoil piles alone. */
	TArray<uint16> Spoil;
	double Read(const TArray<uint16>& Map, const FVector2D& P) const;
	FIntPoint ObstacleSize = FIntPoint::ZeroValue;
	TArray<FSiteTrail> Trails;
	/** Heights over MarksArea, in centimeters. */
	TArray<float> Ruts;
	FIntPoint RutSize = FIntPoint::ZeroValue;
};
