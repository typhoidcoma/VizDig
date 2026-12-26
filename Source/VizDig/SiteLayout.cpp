#include "SiteLayout.h"

namespace
{
	double BoxDistance(const FBox2D& Box, const FVector2D& P)
	{
		const FVector2D D = (P - Box.GetCenter()).GetAbs() - Box.GetExtent();
		return FVector2D(FMath::Max(D.X, 0.0), FMath::Max(D.Y, 0.0)).Size() + FMath::Min(FMath::Max(D.X, D.Y), 0.0);
	}

	double Smooth(double From, double To, double X)
	{
		return FMath::SmoothStep(From, To, X);
	}

	FVector2D Heading(double Degrees)
	{
		const double R = FMath::DegreesToRadians(Degrees);
		return FVector2D(FMath::Cos(R), FMath::Sin(R));
	}

	constexpr double LaneY = 465.0;

	const FSiteSoil Soils[] = {
		{ TEXT("Blackland clay"), FLinearColor(0.095f, 0.070f, 0.050f), FLinearColor(0.200f, 0.150f, 0.100f) },
		{ TEXT("Red clay"), FLinearColor(0.240f, 0.098f, 0.050f), FLinearColor(0.330f, 0.150f, 0.075f) },
		{ TEXT("Caliche"), FLinearColor(0.360f, 0.285f, 0.195f), FLinearColor(0.480f, 0.410f, 0.310f) },
		{ TEXT("Sandy loam"), FLinearColor(0.235f, 0.150f, 0.085f), FLinearColor(0.330f, 0.225f, 0.130f) } };
}

// The truck's whole trip and the soil's area, with a margin.
const FBox2D FSiteLayout::WorkArea(FVector2D(-650, -850), FVector2D(2100, 920));
const FBox2D FSiteLayout::ViewArea(FVector2D(-300, -2300), FVector2D(3300, -850));

FSiteLayout::FSiteLayout(int32 InSeed)
	: Seed(InSeed)
{
	FRandomStream Random(HashCombine(GetTypeHash(InSeed), 0x51731u));
	NoiseOffset = FVector2D(Random.FRandRange(-4000.f, 4000.f), Random.FRandRange(-4000.f, 4000.f));
	HillHeight = Random.FRandRange(150.f, 650.f);
	Pad = FBox2D(FVector2D(-2300 - Random.FRandRange(0.f, 1000.f), -2300 - Random.FRandRange(0.f, 500.f)),
		FVector2D(3200 + Random.FRandRange(0.f, 1200.f), 2000 + Random.FRandRange(0.f, 700.f)));
	Soil = Soils[Random.RandHelper(UE_ARRAY_COUNT(Soils))];
	// From a low evening sun to mid-afternoon, never straight into the usual camera.
	Sun = FRotator(-Random.FRandRange(16.f, 48.f), Random.FRandRange(95.f, 215.f), 0.0);

	MakeBanks(Random);
	MakeRoad(Random);
	MakePlant(Random);
	MakeEdges(Random);
	MakePowerLine(Random);
}

double FSiteLayout::Noise(const FVector2D& P, double Size, int32 Layer) const
{
	return FMath::PerlinNoise2D(P / Size + NoiseOffset * 0.013 + FVector2D(Layer * 17.31, Layer * -9.77));
}

double FSiteLayout::PadDistance(const FVector2D& P) const
{
	return BoxDistance(Pad, P);
}

double FSiteLayout::WorkClearance(const FVector2D& P)
{
	return FMath::Min(BoxDistance(WorkArea, P), P.Size() - SwingRadius);
}

double FSiteLayout::Clearance(const FVector2D& P) const
{
	double Clear = WorkClearance(P);
	for (const TArray<FSitePlaced>& Placed : Pieces)
	{
		for (const FSitePlaced& Piece : Placed)
		{
			if (Piece.Radius > 0.0)
			{
				Clear = FMath::Min(Clear, FVector2D::Distance(P, FVector2D(Piece.Transform.GetLocation())) - Piece.Radius);
			}
		}
	}
	return Clear;
}

void FSiteLayout::MakeBanks(FRandomStream& Random)
{
	// The main cut always stands behind the machines, as seen from the usual camera. Some sites have a second one.
	const int32 NumBanks = Random.FRand() < 0.55f ? 2 : 1;
	for (int32 I = 0; I < NumBanks; ++I)
	{
		FBank& Bank = Banks.AddDefaulted_GetRef();
		Bank.Uphill = Heading(I == 0 ? Random.FRandRange(78.f, 108.f) : Random.FRandRange(166.f, 194.f));
		// Clear of the whole pad, wavy edge included.
		double Reach = -UE_BIG_NUMBER;
		for (const FVector2D& Corner : { Pad.Min, Pad.Max, FVector2D(Pad.Min.X, Pad.Max.Y), FVector2D(Pad.Max.X, Pad.Min.Y) })
		{
			Reach = FMath::Max(Reach, FVector2D::DotProduct(Corner, Bank.Uphill));
		}
		Bank.Point = Bank.Uphill * (Reach + 200.0);
		// The second one starts beyond the road, which would otherwise cut it in two.
		Bank.HalfLength = I == 0 ? Random.FRandRange(4200.f, 7500.f) : Random.FRandRange(2400.f, 3200.f);
		Bank.Middle = I == 0 ? Random.FRandRange(-900.f, 900.f) : Bank.HalfLength + 700.0;
		const float Steps = Random.FRand();
		const int32 NumSteps = Steps < 0.45f ? 1 : Steps < 0.85f ? 2 : 3;
		const double Rise = Random.FRandRange(380.f, 600.f) / FMath::Pow(double(NumSteps), 0.4);
		double Toe = 0.0;
		for (int32 Step = 0; Step < NumSteps; ++Step)
		{
			const double StepRise = Rise * Random.FRandRange(0.8f, 1.2f);
			Bank.Steps.Add(FVector2D(Toe, StepRise));
			Toe += StepRise * 0.45 + Random.FRandRange(220.f, 420.f);
		}
	}
}

double FSiteLayout::Natural(const FVector2D& P, FSiteGround* Out) const
{
	const double Away = PadDistance(P);
	if (Away <= 0.0)
	{
		return 0.0;
	}
	// Rolling country, starting gently at the pad's edge.
	const double Hills = 0.62 * Noise(P, 7300, 1) + 0.28 * Noise(P, 2900, 2) + 0.1 * Noise(P, 1100, 3) + 0.12;
	double Height = HillHeight * (Hills * Smooth(0.0, 6000.0, Away) + 5.0 * (Noise(P, 61000, 19) + 0.25) * Smooth(12000.0, 90000.0, Away)) + 9.0 * Noise(P, 210, 4) * Smooth(0.0, 500.0, Away);
	double Cut = 0.0, Top = 0.0, Rubble = 0.0;
	for (const FBank& Bank : Banks)
	{
		const FVector2D Along(-Bank.Uphill.Y, Bank.Uphill.X);
		const double T = FMath::Abs(FVector2D::DotProduct(P, Along) - Bank.Middle);
		const double Size = 1.0 - Smooth(0.55 * Bank.HalfLength, Bank.HalfLength, T);
		if (Size <= 0.0)
		{
			continue;
		}
		// Machine-cut faces wander a little and have bites taken out of them.
		const double S = FVector2D::DotProduct(P - Bank.Point, Bank.Uphill) + 110.0 * Noise(P, 780, 5) + 42.0 * Noise(P, 190, 6) + 10.0 * Noise(P, 62, 7);
		double Rise = 0.0;
		for (const FVector2D& Step : Bank.Steps)
		{
			// About 65 degrees, with a softer foot where soil has crumbled down.
			const double Width = Step.Y * 0.45;
			const double Face = FMath::Clamp((S - Step.X) / Width, 0.0, 1.0);
			const double Foot = 0.09 * Smooth(-90.0, 30.0, S - Step.X) * (1.0 - Face);
			Rise += Step.Y * (Face + Foot);
			Cut = FMath::Max(Cut, Size * Smooth(-30.0, 10.0, S - Step.X) * (1.0 - Smooth(Width, Width + 40.0, S - Step.X)));
			Rubble = FMath::Max(Rubble, Size * Smooth(-260.0, -40.0, S - Step.X) * (1.0 - Smooth(0.0, 70.0, S - Step.X)));
		}
		Height += Rise * Size;
		const double LastTop = Bank.Steps.Last().X + Bank.Steps.Last().Y * 0.45;
		Top = FMath::Max(Top, Size * Smooth(LastTop - 5.0, LastTop + 120.0, S));
		// Ground between the steps, and in front, has been worked.
		Cut = FMath::Max(Cut, 0.55 * Size * Smooth(-50.0, 0.0, S) * (1.0 - Smooth(LastTop, LastTop + 60.0, S)));
	}
	if (Out)
	{
		const double Edge = Away + 260.0 * Noise(P, 640, 8) + 90.0 * Noise(P, 170, 9);
		Out->Cut = float(Cut);
		Out->Rubble = float(Rubble);
		Out->Field = float(FMath::Max(Top, Smooth(330.0, 620.0, Edge) * (1.0 - FMath::Min(1.0, 2.0 * FMath::Max(Cut, Rubble)))));
	}
	return Height;
}

void FSiteLayout::MakeRoad(FRandomStream& Random)
{
	// Straight through the truck's lane, then winding off over the country at one end or both.
	TArray<FVector2D> West, East;
	const auto Wind = [&](TArray<FVector2D>& Path, FVector2D At, double Start, double Turn)
	{
		const double Bend = Random.FRandRange(0.6f, 1.3f), Phase = Random.FRandRange(0.f, 6.28f);
		double Away = 0.0;
		while (FMath::Max(FMath::Abs(At.X), FMath::Abs(At.Y)) < 2.5 * Extent)
		{
			Path.Add(At);
			Away += 300.0;
			const double Settle = Smooth(0.0, 5000.0, Away);
			At += Heading(Start + Turn * Settle + 16.0 * Settle * FMath::Sin(Phase + Bend * Away / 3000.0)) * 300.0;
		}
	};
	// Bending toward the camera's side keeps it out of the main cut.
	Wind(West, FVector2D(Pad.Min.X, LaneY), 180.0, Random.FRandRange(0.f, 38.f));
	if (Random.FRand() < 0.6f)
	{
		Wind(East, FVector2D(Pad.Max.X, LaneY), 0.0, -Random.FRandRange(0.f, 38.f));
	}
	else
	{
		East.Add(FVector2D(Pad.Max.X - 500.0, LaneY));
	}
	TArray<FVector2D> Path;
	for (int32 I = West.Num() - 1; I >= 0; --I)
	{
		Path.Add(West[I]);
	}
	for (double X = Pad.Min.X + 300.0; X < East[0].X - 150.0; X += 300.0)
	{
		Path.Add(FVector2D(X, LaneY));
	}
	Path.Append(East);
	TArray<double> Heights;
	for (const FVector2D& P : Path)
	{
		Heights.Add(Natural(P));
	}
	// Graded: no sudden climbs.
	for (int32 Pass = 0; Pass < 60; ++Pass)
	{
		for (int32 I = 1; I + 1 < Path.Num(); ++I)
		{
			Heights[I] = PadDistance(Path[I]) <= 0.0 ? 0.0 : 0.25 * Heights[I - 1] + 0.5 * Heights[I] + 0.25 * Heights[I + 1];
		}
	}
	// And never steeper than a loaded truck can climb, working outward from the pad.
	const double MaxClimb = 0.1;
	int32 First = 0, Last = Path.Num() - 1;
	while (PadDistance(Path[First]) > 0.0) { ++First; }
	while (PadDistance(Path[Last]) > 0.0) { --Last; }
	const auto Limit = [&](int32 I, int32 Inner)
	{
		const double Most = MaxClimb * FVector2D::Distance(Path[I], Path[Inner]);
		Heights[I] = FMath::Clamp(Heights[I], Heights[Inner] - Most, Heights[Inner] + Most);
	};
	for (int32 I = First - 1; I >= 0; --I) { Limit(I, I + 1); }
	for (int32 I = Last + 1; I < Path.Num(); ++I) { Limit(I, I - 1); }
	for (int32 I = 0; I < Path.Num(); ++I)
	{
		Road.Add(FVector(Path[I], Heights[I]));
	}
}

double FSiteLayout::RoadDistance(const FVector2D& P, double& OutHeight) const
{
	double Best = UE_BIG_NUMBER;
	for (int32 I = 0; I + 1 < Road.Num(); ++I)
	{
		const FVector2D A(Road[I]), AB = FVector2D(Road[I + 1]) - A;
		const double T = FMath::Clamp(FVector2D::DotProduct(P - A, AB) / AB.SizeSquared(), 0.0, 1.0);
		const double D = FVector2D::DistSquared(P, A + AB * T);
		if (D < Best)
		{
			Best = D;
			OutHeight = FMath::Lerp(Road[I].Z, Road[I + 1].Z, T);
		}
	}
	return FMath::Sqrt(Best);
}

double FSiteLayout::PileHeight(const FPile& Pile, const FVector2D& P) const
{
	const FVector2D D = (P - Pile.Center).GetRotated(-Pile.Yaw);
	const double R = FVector2D(D.X / Pile.Stretch, D.Y).Size() + 0.12 * Pile.Radius * Noise(P, 170, 10);
	// Straight sides at the angle soil rests at, with a rounded crest.
	const double Cone = Pile.Height * (1.0 - R / Pile.Radius);
	const double Crest = Pile.Height * 0.8;
	return Cone <= 0.0 ? 0.0 : Cone > Crest ? Crest + (Cone - Crest) * 0.35 : Cone;
}

FSiteGround FSiteLayout::Sample(const FVector2D& P) const
{
	FSiteGround Ground;
	Ground.Height = Natural(P, &Ground);
	const double Work = WorkClearance(P);
	if (Road.Num() > 1)
	{
		double RoadHeight = 0.0;
		const double D = RoadDistance(P, RoadHeight) + 30.0 * Noise(P, 420, 11);
		const double Shoulder = 160.0 + 1.6 * FMath::Abs(Ground.Height - RoadHeight);
		const double On = 1.0 - Smooth(RoadHalfWidth, RoadHalfWidth + Shoulder, D);
		Ground.Height = FMath::Lerp(Ground.Height, RoadHeight, On);
		Ground.Road = float(1.0 - Smooth(RoadHalfWidth - 60.0, RoadHalfWidth + 70.0, D));
		Ground.Field *= float(1.0 - Smooth(0.35, 0.75, On));
		Ground.Cut *= 1.f - Ground.Road;
		// Wheel ruts, and the ridge a grader leaves along each side. Never where soil can land.
		const double Rough = Smooth(0.0, 400.0, Work);
		const double Rut = FMath::Exp(-FMath::Square((FMath::Abs(D) - 105.0) / 32.0));
		const double Ridge = FMath::Exp(-FMath::Square((D - RoadHalfWidth - 45.0) / 38.0)) * Smooth(0.0, 300.0, PadDistance(P));
		Ground.Height += Rough * (Ridge * (26.0 + 12.0 * Noise(P, 130, 12)) - Rut * (6.0 + 3.0 * Noise(P, 330, 13)));
		Ground.Rubble *= 1.f - Ground.Road;
	}
	for (const FPile& Pile : Piles)
	{
		const double H = PileHeight(Pile, P);
		Ground.Height += H;
		Ground.Loose = FMath::Max(Ground.Loose, float(Smooth(0.0, 25.0, H)));
		const double Edge = FVector2D::Distance(P, Pile.Center) / (Pile.Radius * Pile.Stretch);
		Ground.Rubble = FMath::Max(Ground.Rubble, float(0.8 * (1.0 - Smooth(1.05, 1.45, Edge)) * Smooth(0.75, 0.95, Edge)));
	}
	Ground.Field *= 1.f - Ground.Loose;
	// The pad is trafficked but not smooth.
	Ground.Height += 3.0 * Noise(P, 95, 14) * Smooth(0.0, 300.0, Work) * (1.0 - Ground.Road);
	return Ground;
}

FVector FSiteLayout::Normal(const FVector2D& P) const
{
	constexpr double D = 15.0;
	return FVector(Height(P - FVector2D(D, 0)) - Height(P + FVector2D(D, 0)), Height(P - FVector2D(0, D)) - Height(P + FVector2D(0, D)), 2.0 * D).GetSafeNormal();
}

double FSiteLayout::ZoneShare(ESiteZone Zone, const FVector2D& P) const
{
	const FSiteGround Ground = Sample(P);
	switch (Zone)
	{
	case ESiteZone::Field:
		return Ground.Field * Smooth(-0.35, 0.3, Noise(P, 900, 15) + 0.5 * Noise(P, 260, 16));
	case ESiteZone::Rubble:
		return Ground.Rubble;
	case ESiteZone::Shoulder:
	{
		double RoadHeight = 0.0;
		const double D = RoadDistance(P, RoadHeight);
		return PadDistance(P) > 0.0 ? Smooth(RoadHalfWidth - 20.0, RoadHalfWidth + 60.0, D) * (1.0 - Smooth(RoadHalfWidth + 120.0, RoadHalfWidth + 330.0, D)) : 0.0;
	}
	case ESiteZone::Pad:
		return PadDistance(P) < 350.0 ? (1.0 - Ground.Road) * (1.0 - Ground.Field) * Smooth(-0.1, 0.45, Noise(P, 420, 17)) : 0.0;
	}
	return 0.0;
}

bool FSiteLayout::FindSpot(FRandomStream& Random, const FBox2D& Where, double Radius, bool bNeedsFlat, FVector2D& Out) const
{
	for (int32 Try = 0; Try < 400; ++Try)
	{
		const FVector2D P(FMath::Lerp(Where.Min.X, Where.Max.X, double(Random.FRand())), FMath::Lerp(Where.Min.Y, Where.Max.Y, double(Random.FRand())));
		double RoadHeight = 0.0;
		if (Clearance(P) < Radius || BoxDistance(ViewArea, P) < Radius || RoadDistance(P, RoadHeight) < RoadHalfWidth + Radius)
		{
			continue;
		}
		bool bClear = true;
		for (const FPile& Pile : Piles)
		{
			bClear &= FVector2D::Distance(P, Pile.Center) > Pile.Radius * Pile.Stretch + Radius;
		}
		double Low = UE_BIG_NUMBER, High = -UE_BIG_NUMBER;
		for (int32 I = 0; I < 12 && bNeedsFlat && bClear; ++I)
		{
			const double H = Height(P + Heading(I * 30.0) * Radius);
			Low = FMath::Min(Low, H);
			High = FMath::Max(High, H);
		}
		if (bClear && (!bNeedsFlat || High - Low < 18.0))
		{
			Out = P;
			return true;
		}
	}
	return false;
}

void FSiteLayout::Place(ESitePiece Piece, const FVector2D& P, double Yaw, double Radius, const FVector& Scale)
{
	FSitePlaced& Placed = Pieces[int32(Piece)].AddDefaulted_GetRef();
	Placed.Transform = FTransform(FRotator(0, Yaw, 0), FVector(P, Height(P)), Scale);
	Placed.Radius = Radius;
}

void FSiteLayout::MakePlant(FRandomStream& Random)
{
	// Behind the machines, between the truck lane and the cut. Biggest first, so there is always room for the trailer.
	const FBox2D Back(FVector2D(Pad.Min.X, 900), FVector2D(Pad.Max.X, Pad.Max.Y));
	FVector2D P;
	if (FindSpot(Random, Back, 560.0, true, P))
	{
		// Its door side, which is +Y on the mesh, faces the work.
		const double Yaw = Random.FRandRange(-14.f, 14.f);
		Place(ESitePiece::Trailer, P, Yaw + 180.0, 560.0);
		const FVector2D Side = Heading(Yaw), Front = Heading(Yaw - 90.0);
		const double End = Random.FRand() < 0.5f ? -1.0 : 1.0;
		const FVector2D Toilet = P + Side * End * 700.0 + Front * 40.0;
		if (WorkClearance(Toilet) > 100.0 && PadDistance(Toilet) < 0.0)
		{
			Place(ESitePiece::Toilet, Toilet, Yaw + 180.0 + Random.FRandRange(-6.f, 6.f), 90.0);
		}
	}
	// Spoil from earlier digging, on and around the pad.
	const FBox2D Around(Pad.Min - FVector2D(1500, 300), Pad.Max + FVector2D(1500, 0));
	for (int32 I = 0, Num = Random.RandRange(2, 5); I < Num; ++I)
	{
		FPile Pile;
		Pile.Radius = Random.FRandRange(260.f, 520.f);
		Pile.Stretch = Random.FRandRange(1.f, 1.7f);
		Pile.Yaw = Random.FRandRange(0.f, 180.f);
		Pile.Height = Pile.Radius * Random.FRandRange(0.52f, 0.66f);
		if (FindSpot(Random, Around, Pile.Radius * Pile.Stretch * 1.15, false, Pile.Center))
		{
			Piles.Add(Pile);
		}
	}
	const FBox2D OnPad(Pad.Min + FVector2D(150, 150), Pad.Max - FVector2D(150, 150));
	for (int32 I = 0, Num = Random.RandRange(1, 2); I < Num && FindSpot(Random, OnPad, 350.0, true, P); ++I)
	{
		Place(ESitePiece::Pipes, P, Random.FRandRange(-25.f, 25.f), 340.0);
	}
	if (Random.FRand() < 0.75f && FindSpot(Random, OnPad, 200.0, true, P))
	{
		Place(ESitePiece::FuelTank, P, Random.FRandRange(0.f, 360.f), 170.0);
	}
	if (Random.FRand() < 0.8f && FindSpot(Random, OnPad, 260.0, true, P))
	{
		Place(ESitePiece::LightTower, P, FMath::RadiansToDegrees(FMath::Atan2(-P.Y, -P.X)), 230.0);
	}
	if (Random.FRand() < 0.7f && FindSpot(Random, OnPad, 420.0, true, P))
	{
		const double Yaw = Random.FRandRange(-20.f, 20.f);
		for (int32 I = 0, Num = Random.RandRange(3, 5); I < Num; ++I)
		{
			Place(ESitePiece::Barrier, P + Heading(Yaw) * (I - 0.5 * (Num - 1)) * 166.0, Yaw + Random.FRandRange(-3.f, 3.f), 80.0);
		}
	}
}

void FSiteLayout::MakeEdges(FRandomStream& Random)
{
	double RoadHeight = 0.0;
	// Survey stakes along the foot of each cut.
	for (const FBank& Bank : Banks)
	{
		const FVector2D Along(-Bank.Uphill.Y, Bank.Uphill.X);
		for (double T = -0.6 * Bank.HalfLength; T < 0.6 * Bank.HalfLength; T += 500.0)
		{
			const FVector2D P = Bank.Point + Along * (Bank.Middle + T) - Bank.Uphill * (170.0 + Random.FRandRange(0.f, 40.f));
			if (Clearance(P) > 60.0 && RoadDistance(P, RoadHeight) > RoadHalfWidth + 60.0 && Sample(P).Loose < 0.1f)
			{
				Place(ESitePiece::Stake, P, Random.FRandRange(0.f, 360.f), 0.0);
			}
		}
	}
	// And along both edges of the haul road.
	for (int32 I = 2; I + 2 < Road.Num(); I += 5)
	{
		const FVector2D At(Road[I]), Dir = (FVector2D(Road[I + 1]) - At).GetSafeNormal();
		for (const double Side : { -1.0, 1.0 })
		{
			const FVector2D P = At + FVector2D(-Dir.Y, Dir.X) * Side * (RoadHalfWidth + 150.0);
			if (PadDistance(P) > 0.0 && At.Size() < 14000.0 && Sample(P).Loose < 0.1f)
			{
				Place(ESitePiece::Stake, P, Random.FRandRange(0.f, 360.f), 0.0);
			}
		}
	}
	// Cones where the road comes onto the pad.
	for (const double Side : { -1.0, 1.0 })
	{
		for (int32 I = 0; I < 4; ++I)
		{
			const FVector2D P(Pad.Min.X + 150.0 + I * 260.0, LaneY + Side * (RoadHalfWidth + 60.0 + Random.FRandRange(-15.f, 15.f)));
			if (Clearance(P) > 40.0 && Sample(P).Loose < 0.05f)
			{
				Place(ESitePiece::Cone, P, Random.FRandRange(0.f, 90.f), 25.0);
			}
		}
	}
	// Silt fence along the open sides, down the slope from the pad. It stops for the road.
	const double Out = Random.FRandRange(500.f, 800.f);
	const FBox2D Line(Pad.Min - FVector2D(Out), Pad.Max + FVector2D(Out));
	const auto Fence = [&](const FVector2D& From, const FVector2D& To)
	{
		const FVector2D Dir = (To - From).GetSafeNormal(), Across(-Dir.Y, Dir.X);
		const auto Point = [&](double T) { const FVector2D P = From + Dir * T; return P + Across * 130.0 * Noise(P, 1300, 18); };
		for (double T = 0.0; T + 200.0 < FVector2D::Distance(From, To); T += 198.0)
		{
			const FVector2D A = Point(T), B = Point(T + 198.0);
			const FSiteGround GA = Sample(A), GB = Sample(B);
			if (RoadDistance(A, RoadHeight) < RoadHalfWidth + 220.0 || RoadDistance(B, RoadHeight) < RoadHalfWidth + 220.0 || GA.Loose + GB.Loose > 0.f || GA.Cut + GB.Cut > 0.1f)
			{
				continue;
			}
			const FVector Run(B - A, GB.Height - GA.Height);
			FSitePlaced& Panel = Pieces[int32(ESitePiece::SiltFence)].AddDefaulted_GetRef();
			Panel.Transform = FTransform(Run.Rotation(), FVector(A, GA.Height), FVector(Run.Size() / 200.0, 1, 1));
		}
	};
	Fence(Line.Min, FVector2D(Line.Max.X, Line.Min.Y));
	Fence(FVector2D(Line.Max.X, Line.Min.Y), FVector2D(Line.Max.X, Pad.Max.Y));
	if (Banks.Num() == 1)
	{
		Fence(FVector2D(Line.Min.X, Pad.Max.Y), Line.Min);
	}
}

void FSiteLayout::MakePowerLine(FRandomStream& Random)
{
	// Across the country behind the cut, out toward the horizon.
	const double Yaw = Random.FRandRange(-28.f, 28.f);
	const FVector2D Dir = Heading(Yaw), Middle = Heading(Random.FRandRange(95.f, 140.f)) * Random.FRandRange(7500.f, 11000.f);
	constexpr double Span = 4200.0;
	TArray<FVector> Tops;
	double RoadHeight = 0.0;
	for (int32 I = -5; I <= 5; ++I)
	{
		FVector2D P = Middle + Dir * (I * Span);
		if (RoadDistance(P, RoadHeight) < RoadHalfWidth + 300.0)
		{
			P += FVector2D(-Dir.Y, Dir.X) * 900.0;
		}
		if (FMath::Max(FMath::Abs(P.X), FMath::Abs(P.Y)) > Extent - 500.0)
		{
			continue;
		}
		Place(ESitePiece::PowerPole, P, Yaw + 90.0, 0.0);
		Tops.Add(FVector(P, Height(P)));
	}
	for (int32 I = 0; I + 1 < Tops.Num(); ++I)
	{
		const FVector Run = Tops[I + 1] - Tops[I];
		const FVector Across = FVector(-Dir.Y, Dir.X, 0);
		for (const double Side : { -85.0, 0.0, 85.0 })
		{
			FSitePlaced& Wire = Pieces[int32(ESitePiece::Wire)].AddDefaulted_GetRef();
			// The mesh is 1 m long, 1 m wide and sags 1 m.
			Wire.Transform = FTransform(Run.Rotation(), Tops[I] + Across * Side + FVector(0, 0, 950), FVector(Run.Size() / 100.0, 0.03, 0.9));
		}
	}
}

uint32 FSiteLayout::Hash() const
{
	uint32 Crc = 0;
	const auto Add = [&](double Value)
	{
		const int64 Rounded = FMath::RoundToInt64(Value * 100.0);
		Crc = FCrc::MemCrc32(&Rounded, sizeof(Rounded), Crc);
	};
	for (double X = -6000; X <= 6000; X += 375)
	{
		for (double Y = -6000; Y <= 6000; Y += 375)
		{
			Add(Height(FVector2D(X, Y)));
		}
	}
	for (const TArray<FSitePlaced>& Placed : Pieces)
	{
		for (const FSitePlaced& Piece : Placed)
		{
			const FVector P = Piece.Transform.GetLocation();
			Add(P.X);
			Add(P.Y);
			Add(P.Z);
			Add(Piece.Transform.Rotator().Yaw);
		}
	}
	return Crc;
}
