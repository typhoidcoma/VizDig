#include "SoilBucket.h"

namespace
{
	double Beyond(const FVector4f& Plane, const FVector& P)
	{
		return P.X * Plane.X + P.Y * Plane.Y + P.Z * Plane.Z - Plane.W;
	}
}

bool FSoilBucketShape::Contains(const FVector& P, double Tolerance) const
{
	for (const FVector4f& Wall : Walls)
	{
		if (Beyond(Wall, P) > Tolerance)
		{
			return false;
		}
	}
	for (const FVector4f& Opening : Openings)
	{
		if (Beyond(Opening, P) > 0.0)
		{
			return false;
		}
	}
	return true;
}

FSoilBucketShape FSoilBucketShape::FromPlanes(TConstArrayView<FVector4f> InWalls, TConstArrayView<FVector4f> InOpenings)
{
	FSoilBucketShape Out;
	Out.Walls = FPlanes(InWalls);
	Out.Openings = FPlanes(InOpenings);
	FPlanes All = Out.Walls;
	All.Append(Out.Openings);
	check(All.Num() >= 4 && All.Num() <= MaxPlanes);

	// Corners are where three planes meet without being cut off by another.
	const auto Normal = [&](int32 I) { return FVector(All[I].X, All[I].Y, All[I].Z); };
	FBox Bounds(ForceInit);
	TArray<TArray<FVector>, TInlineAllocator<MaxPlanes>> Faces;
	Faces.SetNum(All.Num());
	for (int32 I = 0; I < All.Num(); ++I)
	for (int32 J = I + 1; J < All.Num(); ++J)
	for (int32 K = J + 1; K < All.Num(); ++K)
	{
		const double Det = Normal(I) | (Normal(J) ^ Normal(K));
		if (FMath::Abs(Det) < 1e-4)
		{
			continue;
		}
		const FVector P = ((Normal(J) ^ Normal(K)) * All[I].W + (Normal(K) ^ Normal(I)) * All[J].W + (Normal(I) ^ Normal(J)) * All[K].W) / Det;
		bool bCorner = true;
		for (const FVector4f& Plane : All)
		{
			bCorner &= Beyond(Plane, P) < 1e-4;
		}
		if (bCorner)
		{
			Bounds += P;
			Out.Radius = FMath::Max(Out.Radius, float(P.Size()));
			for (const int32 Face : { I, J, K })
			{
				Faces[Face].Add(P);
			}
		}
	}
	check(Bounds.IsValid);

	// Sum the pyramids from the middle of the space to each face.
	const FVector Middle = Bounds.GetCenter();
	for (int32 F = 0; F < All.Num(); ++F)
	{
		TArray<FVector>& Corners = Faces[F];
		if (Corners.Num() < 3)
		{
			continue;
		}
		FVector Center = FVector::ZeroVector;
		for (const FVector& P : Corners)
		{
			Center += P / Corners.Num();
		}
		FVector U, V;
		Normal(F).FindBestAxisVectors(U, V);
		const auto Angle = [&](const FVector& P) { return FMath::Atan2((P - Center) | V, (P - Center) | U); };
		Corners.Sort([&](const FVector& A, const FVector& B) { return Angle(A) < Angle(B); });
		double Area = 0.0;
		for (int32 I = 0; I < Corners.Num(); ++I)
		{
			Area += 0.5 * ((Corners[I] - Center) ^ (Corners[(I + 1) % Corners.Num()] - Center)).Size();
		}
		Out.VolumeM3 -= Area * Beyond(All[F], Middle) / 3.0;
	}
	return Out;
}

FSoilBucketShape FSoilBucketShape::FromProfile(TConstArrayView<FVector2f> Corners, float HalfWidth)
{
	check(Corners.Num() >= 3);
	FVector2f Middle = FVector2f::ZeroVector;
	for (const FVector2f& Corner : Corners)
	{
		Middle += Corner / Corners.Num();
	}
	FPlanes Walls = { FVector4f(0, 1, 0, HalfWidth), FVector4f(0, -1, 0, HalfWidth) };
	FPlanes Mouth;
	for (int32 I = 0; I < Corners.Num(); ++I)
	{
		const FVector2f A = Corners[I];
		const FVector2f B = Corners[(I + 1) % Corners.Num()];
		FVector2f Normal = FVector2f(B.Y - A.Y, A.X - B.X).GetSafeNormal();
		Normal *= FVector2f::DotProduct(Normal, A - Middle) < 0.f ? -1.f : 1.f;
		(I + 1 < Corners.Num() ? Walls : Mouth).Add(FVector4f(Normal.X, 0.f, Normal.Y, FVector2f::DotProduct(Normal, A)));
	}
	return FromPlanes(Walls, Mouth);
}

FSoilBucketShape FSoilBucketShape::Box(const FVector3f& Half)
{
	return FromProfile({ FVector2f(Half.X, -Half.Z), FVector2f(-Half.X, -Half.Z), FVector2f(-Half.X, Half.Z), FVector2f(Half.X, Half.Z) }, Half.Y);
}

FSoilBucketShape FSoilBucketShape::Bed(const FVector3f& Half)
{
	return FromProfile({ FVector2f(Half.X, Half.Z), FVector2f(Half.X, -Half.Z), FVector2f(-Half.X, -Half.Z), FVector2f(-Half.X, Half.Z) }, Half.Y);
}

FSoilBucketShape FSoilBucketShape::Excavator()
{
	static const FVector2f ModelCm[] = { { 411, -217.5f }, { 544, -217 }, { 559, -209 }, { 571.4f, -197.5f }, { 575.5f, -180.2f }, { 576, -163.5f }, { 573.5f, -150.7f }, { 567, -137.6f }, { 552, -126 }, { 487.6f, -99 } };
	TArray<FVector2f> Corners;
	for (const FVector2f& P : ModelCm)
	{
		Corners.Add((P - ExcavatorOriginCm()) / 100.f);
	}
	FSoilBucketShape Out = FromProfile(Corners, 0.723f);
	const auto At = [](double X, double Z) { return (FVector2f(X, Z) - ExcavatorOriginCm()) / 100.f; };
	Out.Teeth.Y = { -0.645f, -0.343f, 0.f, 0.343f, 0.645f };
	Out.Teeth.BaseX = At(424.6, 0).X;
	Out.Teeth.Shoulder = At(398.2, -218.0);
	Out.Teeth.Tip = At(364.5, -222.9);
	Out.Teeth.ShoulderHalf = FVector2f(0.075f, 0.0695f);
	Out.Teeth.TipHalf = FVector2f(0.052f, 0.009f);
	// The model's floor is 8 cm thick, its back 5 to 6.
	Out.SteelM = 0.07f;
	// The cutting edge and side cutters.
	Out.EdgeM = 0.03f;
	Out.EdgeTaperM = 0.3f;
	return Out;
}
