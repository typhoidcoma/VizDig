#pragma once

#include "CoreMinimal.h"

/**
 * The inside of a bucket: a convex side profile, extruded sideways. Meters.
 * In the bucket's own frame X is forward, Y is sideways and Z is up.
 */
struct FSoilBucketShape
{
	static constexpr int32 MaxEdges = 12;

	/** Outward normal (X, Z) and distance from the origin of each steel side of the profile. W is unused. */
	TArray<FVector4f, TInlineAllocator<MaxEdges>> Edges;
	/** The open side. */
	FVector4f Mouth = FVector4f(ForceInitToZero);
	float HalfWidth = 0.f;
	/** Longest distance from the origin to a corner of the cavity. */
	float Radius = 0.f;
	double VolumeM3 = 0.0;

	/** Includes soil touching the steel, within Tolerance. */
	bool Contains(const FVector& P, double Tolerance = 0.005) const
	{
		bool bInside = FMath::Abs(P.Y) <= HalfWidth + Tolerance && P.X * Mouth.X + P.Z * Mouth.Y <= Mouth.Z;
		for (const FVector4f& Edge : Edges)
		{
			bInside &= P.X * Edge.X + P.Z * Edge.Y <= Edge.Z + Tolerance;
		}
		return bInside;
	}

	/** Corners in order from the lip, around the back, to the other end of the mouth. Must be convex. */
	static FSoilBucketShape FromProfile(TConstArrayView<FVector2f> Corners, float InHalfWidth)
	{
		check(Corners.Num() >= 3 && Corners.Num() <= MaxEdges);
		FSoilBucketShape Out;
		Out.HalfWidth = InHalfWidth;
		FVector2f Middle = FVector2f::ZeroVector;
		for (const FVector2f& Corner : Corners)
		{
			Middle += Corner / Corners.Num();
			Out.Radius = FMath::Max(Out.Radius, FMath::Sqrt(Corner.SizeSquared() + InHalfWidth * InHalfWidth));
		}
		double Area = 0.0;
		for (int32 I = 0; I < Corners.Num(); ++I)
		{
			const FVector2f A = Corners[I];
			const FVector2f B = Corners[(I + 1) % Corners.Num()];
			FVector2f Normal = FVector2f(B.Y - A.Y, A.X - B.X).GetSafeNormal();
			Normal *= FVector2f::DotProduct(Normal, A - Middle) < 0.f ? -1.f : 1.f;
			const FVector4f Edge(Normal.X, Normal.Y, FVector2f::DotProduct(Normal, A), 0.f);
			if (I + 1 < Corners.Num())
			{
				Out.Edges.Add(Edge);
			}
			else
			{
				Out.Mouth = Edge;
			}
			Area += 0.5 * FVector2f::CrossProduct(A - Middle, B - Middle);
		}
		Out.VolumeM3 = FMath::Abs(Area) * 2.0 * InHalfWidth;
		return Out;
	}

	/** A plain box with its mouth facing forward. */
	static FSoilBucketShape Box(const FVector3f& Half)
	{
		return FromProfile({ FVector2f(Half.X, -Half.Z), FVector2f(-Half.X, -Half.Z), FVector2f(-Half.X, Half.Z), FVector2f(Half.X, Half.Z) }, Half.Y);
	}

	/** An open-topped box centered on its frame, for a truck bed. X is lengthwise. */
	static FSoilBucketShape Bed(const FVector3f& Half)
	{
		return FromProfile({ FVector2f(Half.X, Half.Z), FVector2f(Half.X, -Half.Z), FVector2f(-Half.X, -Half.Z), FVector2f(-Half.X, Half.Z) }, Half.Y);
	}

	/** The excavator model's bucket as it hangs at rest, measured from its mesh. The origin is ExcavatorOrigin in the model's side view. */
	static FVector2f ExcavatorOriginCm() { return FVector2f(510.f, -165.f); }
	static FSoilBucketShape Excavator()
	{
		static const FVector2f ModelCm[] = { { 411, -217.5f }, { 544, -217 }, { 559, -209 }, { 571.4f, -197.5f }, { 575.5f, -180.2f }, { 576, -163.5f }, { 573.5f, -150.7f }, { 567, -137.6f }, { 552, -126 }, { 487.6f, -99 } };
		TArray<FVector2f> Corners;
		for (const FVector2f& P : ModelCm)
		{
			Corners.Add((P - ExcavatorOriginCm()) / 100.f);
		}
		return FromProfile(Corners, 0.723f);
	}
};
