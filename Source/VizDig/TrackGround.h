#pragma once

#include "CoreMinimal.h"
#include "SoilSimulation.h"

/** The ground under one small piece of a track. Meters. */
struct FTrackSpot
{
	/** Top of the ground before the track pressed into it. */
	double Height = 0.0;
	/** How much loose dirt there could still pack down. */
	double Loose = 0.0;
	/** How deep it has been pressed already. */
	double Sunk = 0.0;
};

/** The ground under one roller, and the slope around it: rise over run along world X and Y. */
struct FTrackPatch
{
	static constexpr int32 NumSpots = 9;
	FTrackSpot Spots[NumSpots];
	FVector2D Slope = FVector2D::ZeroVector;

	double MeanHeight() const;
};

/**
 * What the tracks stand on: the scanned pit, and around it hard ground with the ruts other machines have left.
 *
 * Loose dirt gives way as Bekker's pressure-sinkage law says, which off-road vehicle engineering has used since the 1950s, and
 * stays pressed. Remembering that cell by cell is how the Soil Contact Model does it, in Project Chrono for one.
 * The scan is a fraction of a second old and the solver presses the same dirt down, so while a track stands on a cell, the height it had
 * before counts. Otherwise the machine would sink into its own rut over and over.
 */
class VIZDIG_API FTrackGround
{
public:
	/** Frame places the scan in the world, whose units are centimeters. GroundZ is the height of the pad. Now is in seconds. */
	void SetScan(const FSoilHeightfield& Scan, const FTransform& Frame, double GroundZ, double Now);
	/** Ruts from earlier traffic. Without a site, the ground around the pit is level. */
	void SetSite(const TSharedPtr<const class FSiteLayout>& InSite) { Site = InSite; }
	uint32 GetVersion() const { return Version; }

	/** World position in meters, before and after pressing. Heights are from the pad. */
	FTrackSpot At(const FVector2D& World) const;
	/** Under a stretch of track with its middle at World, pointing along Ahead. */
	FTrackPatch Under(const FVector2D& World, const FVector2D& Ahead) const;

	/** A track lies over this rectangle, with its underside on the plane through Middle. Slope is rise over run in the world. */
	void Press(const FVector& Middle, const FVector2D& Ahead, double HalfLength, double HalfWidth, const FVector2D& Slope, double Now);

	/** Newtons that hold up one spot of track sunk this deep, in meters. */
	static double Support(const FTrackSpot& Spot, double Depth);
	/** The deepest a spot can be pressed for good. */
	static double Kept(const FTrackSpot& Spot, double Depth);

private:
	struct FCell
	{
		float Height = 0.f;
		float Loose = 0.f;
		float Sunk = 0.f;
		double Touched = -1.0e6;
	};
	const FCell* Cell(int32 X, int32 Y) const;
	FVector2D ToGrid(const FVector2D& World) const;

	double RutAt(const FVector2D& World) const;

	TSharedPtr<const FSiteLayout> Site;
	/** Ruts under the scan, which sees level ground there. */
	TArray<float> Ruts;
	TArray<FCell> Cells;
	FIntPoint Size = FIntPoint::ZeroValue;
	double CellM = 0.1;
	FVector2D Origin = FVector2D::ZeroVector;
	double FrameYaw = 0.0;
	uint32 Version = 0;
};
