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
	/** Ground before the road is graded through it. */
	double Natural(const FVector2D& P, FSiteGround* Out = nullptr) const;
	double PileHeight(const FPile& Pile, const FVector2D& P) const;
	/** Distance from the middle of the road, and the road's height there. */
	double RoadDistance(const FVector2D& P, double& OutHeight) const;
	bool FindSpot(FRandomStream& Random, const FBox2D& Where, double Radius, bool bNeedsFlat, FVector2D& Out) const;
	void Place(ESitePiece Piece, const FVector2D& P, double Yaw, double Radius, const FVector& Scale = FVector::OneVector);

	void MakeRoad(FRandomStream& Random);
	void MakeBanks(FRandomStream& Random);
	void MakePlant(FRandomStream& Random);
	void MakeEdges(FRandomStream& Random);
	void MakePowerLine(FRandomStream& Random);

	FVector2D NoiseOffset;
	double HillHeight = 0.0;
	TArray<FBank> Banks;
	TArray<FPile> Piles;
	TArray<FSitePlaced> Pieces[int32(ESitePiece::Count)];
};
