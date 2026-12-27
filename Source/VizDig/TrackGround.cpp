#include "TrackGround.h"

#include "SiteLayout.h"

#include "MachineSpec.h"

namespace
{
	/** Seconds after a track has left before the scan is trusted again. */
	constexpr double ScanDelay = 0.5;

	/** The first press on loose dirt, in newtons. */
	double FirstPress(double Loose, double Depth)
	{
		using namespace MachineSpec;
		constexpr double Area = RollerLengthM / (RollersPerTrack - 1) * TrackWidthM / FTrackPatch::NumSpots;
		constexpr double Firm = GroundStiffness / (2 * RollersPerTrack * FTrackPatch::NumSpots);
		const double Soft = FMath::Min(Depth, Loose);
		const double Give = Soft > 0.0 ? FMath::Min(Firm * Soft, 1000.0 * Area * (SinkCohesion / TrackWidthM + SinkFriction) * FMath::Pow(Soft, SinkPower)) : 0.0;
		// Once the loose part is packed, what is left is as hard as the ground under it.
		return Give + Firm * FMath::Max(0.0, Depth - Loose);
	}
}

double FTrackPatch::MeanHeight() const
{
	double Sum = 0.0;
	for (const FTrackSpot& Spot : Spots)
	{
		Sum += (Spot.Height - Spot.Sunk) / NumSpots;
	}
	return Sum;
}

double FTrackGround::Support(const FTrackSpot& Spot, double Depth)
{
	if (Depth <= 0.0)
	{
		return 0.0;
	}
	if (Depth >= Spot.Sunk)
	{
		return FirstPress(Spot.Loose, Depth);
	}
	// Packed dirt hardly springs back.
	constexpr double Firm = MachineSpec::GroundStiffness / (2 * MachineSpec::RollersPerTrack * FTrackPatch::NumSpots);
	return FMath::Max(0.0, FirstPress(Spot.Loose, Spot.Sunk) - Firm * (Spot.Sunk - Depth));
}

double FTrackGround::Kept(const FTrackSpot& Spot, double Depth)
{
	return FMath::Max(Spot.Sunk, FMath::Min(Depth, Spot.Loose));
}

void FTrackGround::SetScan(const FSoilHeightfield& Scan, const FTransform& Frame, double GroundZ, double Now)
{
	if (Scan.Size.X * Scan.Size.Y != Scan.HeightsM.Num() || Scan.HeightsM.IsEmpty())
	{
		return;
	}
	if (Size != Scan.Size)
	{
		Cells.Reset();
		Cells.SetNum(Scan.HeightsM.Num());
	}
	Version = Scan.Version;
	Size = Scan.Size;
	CellM = Scan.CellSizeM;
	FrameYaw = Frame.Rotator().Yaw;
	Origin = FVector2D(Frame.TransformPosition(FVector(Scan.OriginM * 100.0, 0.0))) / 100.0;
	const double Up = (Frame.GetLocation().Z - GroundZ) / 100.0;
	if (Ruts.Num() != Cells.Num())
	{
		Ruts.SetNumUninitialized(Cells.Num());
		for (int32 I = 0; I < Ruts.Num(); ++I)
		{
			Ruts[I] = float(RutAt(Origin + (FVector2D(I % Size.X + 0.5, I / Size.X + 0.5) * CellM).GetRotated(FrameYaw)));
		}
	}
	for (int32 I = 0; I < Cells.Num(); ++I)
	{
		FCell& C = Cells[I];
		// Dirt lying in a rut fills it.
		const float Seen = float(Scan.HeightsM[I] + Up), Height = FMath::Abs(Seen) < 0.02f ? Seen + Ruts[I] : Seen;
		if (Now - C.Touched > ScanDelay)
		{
			C.Height = Height;
			C.Loose = Scan.LooseM.IsValidIndex(I) ? Scan.LooseM[I] : 0.f;
			C.Sunk = 0.f;
		}
		else if (Height < C.Height - C.Sunk - 0.12f)
		{
			// Dug out from under the track, or slid away.
			C.Height = Height + C.Sunk;
		}
	}
}

FVector2D FTrackGround::ToGrid(const FVector2D& World) const
{
	return (World - Origin).GetRotated(-FrameYaw) / CellM;
}

const FTrackGround::FCell* FTrackGround::Cell(int32 X, int32 Y) const
{
	return X >= 0 && Y >= 0 && X < Size.X && Y < Size.Y ? &Cells[Y * Size.X + X] : nullptr;
}

double FTrackGround::RutAt(const FVector2D& World) const
{
	return Site ? Site->RutHeight(World * 100.0) / 100.0 : 0.0;
}

FTrackSpot FTrackGround::At(const FVector2D& World) const
{
	FTrackSpot Out;
	if (Cells.IsEmpty())
	{
		Out.Height = RutAt(World);
		return Out;
	}
	// Between the middles of the four nearest cells.
	const FVector2D P = ToGrid(World) - FVector2D(0.5);
	const int32 X = FMath::FloorToInt32(P.X), Y = FMath::FloorToInt32(P.Y);
	for (int32 I = 0; I < 4; ++I)
	{
		const int32 Dx = I & 1, Dy = I >> 1;
		const double Share = (Dx ? P.X - X : 1.0 - P.X + X) * (Dy ? P.Y - Y : 1.0 - P.Y + Y);
		if (const FCell* C = Cell(X + Dx, Y + Dy))
		{
			Out.Height += Share * C->Height;
			Out.Loose += Share * C->Loose;
			Out.Sunk += Share * C->Sunk;
		}
		else
		{
			Out.Height += Share * RutAt(World);
		}
	}
	return Out;
}

FTrackPatch FTrackGround::Under(const FVector2D& World, const FVector2D& Ahead) const
{
	using namespace MachineSpec;
	FTrackPatch Out;
	const FVector2D Right(-Ahead.Y, Ahead.X);
	constexpr double StepX = RollerLengthM / (RollersPerTrack - 1) / 3.0, StepY = TrackWidthM / 3.0;
	double Along = 0.0, Across = 0.0;
	for (int32 I = 0; I < 9; ++I)
	{
		const double X = I % 3 - 1, Y = I / 3 - 1;
		const FTrackSpot Spot = At(World + X * StepX * Ahead + Y * StepY * Right);
		Out.Spots[I] = Spot;
		Along += X * (Spot.Height - Spot.Sunk) / (6.0 * StepX);
		Across += Y * (Spot.Height - Spot.Sunk) / (6.0 * StepY);
	}
	Out.Slope = (Along * Ahead + Across * Right).GetClampedToMaxSize(0.5);
	return Out;
}

void FTrackGround::Press(const FVector& Middle, const FVector2D& Ahead, double HalfLength, double HalfWidth, const FVector2D& Slope, double Now)
{
	if (Cells.IsEmpty())
	{
		return;
	}
	const FVector2D Center = ToGrid(FVector2D(Middle)), Along = Ahead.GetRotated(-FrameYaw), Across(-Along.Y, Along.X);
	const double Reach = (HalfLength + HalfWidth) / CellM;
	for (int32 Y = FMath::Max(0, FMath::FloorToInt32(Center.Y - Reach)); Y <= FMath::Min(Size.Y - 1, FMath::CeilToInt32(Center.Y + Reach)); ++Y)
	{
		for (int32 X = FMath::Max(0, FMath::FloorToInt32(Center.X - Reach)); X <= FMath::Min(Size.X - 1, FMath::CeilToInt32(Center.X + Reach)); ++X)
		{
			const FVector2D Off = (FVector2D(X + 0.5, Y + 0.5) - Center) * CellM;
			if (FMath::Abs(Off | Along) > HalfLength || FMath::Abs(Off | Across) > HalfWidth)
			{
				continue;
			}
			FCell& C = Cells[Y * Size.X + X];
			const double Depth = C.Height - (Middle.Z + (Slope | Off.GetRotated(FrameYaw)));
			if (Depth > 0.0 || Now - C.Touched < ScanDelay)
			{
				if (Depth > -0.02)
				{
					C.Touched = Now;
				}
				C.Sunk = float(Kept({ C.Height, C.Loose, C.Sunk }, Depth));
			}
		}
	}
}
