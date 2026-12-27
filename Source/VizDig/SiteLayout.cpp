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
	/** Squares the solid things on the pad are mapped in, and that a machine's way is searched in. */
	constexpr double ObstacleCell = 20.0;
	constexpr double MachineStep = 50.0;
	constexpr double RutCell = 10.0;
	/** The pit with the slabs around it and the excavator's place at its end, and the truck's whole lane. */
	const FBox2D DigArea(FVector2D(-150, -850), FVector2D(1300, 640));
	const FBox2D TruckLane(FVector2D(-1100, -695), FVector2D(2600, -280));

	/** Distance from the nearest ground that must stay level. */
	double GradedDistance(const FVector2D& P)
	{
		return FMath::Min(BoxDistance(DigArea, P), BoxDistance(TruckLane, P));
	}

	const FSiteSoil Soils[] = {
		{ TEXT("Blackland clay"), FLinearColor(0.095f, 0.070f, 0.050f), FLinearColor(0.200f, 0.150f, 0.100f) },
		{ TEXT("Red clay"), FLinearColor(0.240f, 0.098f, 0.050f), FLinearColor(0.330f, 0.150f, 0.075f) },
		{ TEXT("Caliche"), FLinearColor(0.360f, 0.285f, 0.195f), FLinearColor(0.480f, 0.410f, 0.310f) },
		{ TEXT("Sandy loam"), FLinearColor(0.235f, 0.150f, 0.085f), FLinearColor(0.330f, 0.225f, 0.130f) } };
}

// The truck's whole trip and the soil's area, with a margin.
const FBox2D FSiteLayout::WorkArea(FVector2D(-650, -850), FVector2D(2100, 920));
const FBox2D FSiteLayout::MarksArea(FVector2D(-3300, -2800), FVector2D(4400, 2700));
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
	// Mid to late afternoon in a Texas fall. It rakes across the usual view from the left, so everything has a lit side and a long shadow.
	Sun = FRotator(-Random.FRandRange(24.f, 38.f), Random.FRandRange(35.f, 65.f), 0.0);

	MakeBanks(Random);
	MakeRoad(Random);
	MakePlant(Random);
	MakeEdges(Random);
	MakePowerLine(Random);
	MakeYard();
	MakeFence();
	MapObstacles();
	MakeRuts();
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
	if (const double Rut = RutHeight(P); Rut != 0.0)
	{
		Ground.Height += Rut;
		// Crumbs lie along the edges, and nothing grows where wheels go.
		Ground.Loose = FMath::Max(Ground.Loose, float(0.7 * Smooth(0.5, 5.0, Rut)));
		Ground.Field *= float(1.0 - Smooth(1.0, 5.0, FMath::Abs(Rut)));
	}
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

bool FSiteLayout::IsFree(const FVector2D& P, double Radius, bool bNeedsFlat, bool bLow) const
{
	double RoadHeight = 0.0;
	if (Clearance(P) < Radius || (!bLow && BoxDistance(ViewArea, P) < Radius) || RoadDistance(P, RoadHeight) < RoadHalfWidth + Radius)
	{
		return false;
	}
	for (const FPile& Pile : Piles)
	{
		if (FVector2D::Distance(P, Pile.Center) <= Pile.Radius * Pile.Stretch + Radius)
		{
			return false;
		}
	}
	double Low = UE_BIG_NUMBER, High = -UE_BIG_NUMBER;
	for (int32 I = 0; I < 12 && bNeedsFlat; ++I)
	{
		const double H = Height(P + Heading(I * 30.0) * Radius);
		Low = FMath::Min(Low, H);
		High = FMath::Max(High, H);
	}
	return !bNeedsFlat || High - Low < 18.0;
}

bool FSiteLayout::FindSpot(FRandomStream& Random, const FBox2D& Where, double Radius, bool bNeedsFlat, FVector2D& Out, bool bLow) const
{
	for (int32 Try = 0; Try < 400; ++Try)
	{
		const FVector2D P(FMath::Lerp(Where.Min.X, Where.Max.X, double(Random.FRand())), FMath::Lerp(Where.Min.Y, Where.Max.Y, double(Random.FRand())));
		if (IsFree(P, Radius, bNeedsFlat, bLow))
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
	const FBox2D Edge(Pad.Min - FVector2D(Out), Pad.Max + FVector2D(Out));
	const auto Fence = [&](const FVector2D& From, const FVector2D& To)
	{
		const FVector2D Dir = (To - From).GetSafeNormal(), Across(-Dir.Y, Dir.X);
		PlacePanels(ESitePiece::SiltFence, From, To, 198.0, [&](const FVector2D& P) { return P + Across * 130.0 * Noise(P, 1300, 18); },
			[&](const FVector2D& P, const FSiteGround& G) { return RoadDistance(P, RoadHeight) >= RoadHalfWidth + 220.0 && G.Loose <= 0.f && G.Cut <= 0.05f; });
	};
	Fence(Edge.Min, FVector2D(Edge.Max.X, Edge.Min.Y));
	Fence(FVector2D(Edge.Max.X, Edge.Min.Y), FVector2D(Edge.Max.X, Pad.Max.Y));
	if (Banks.Num() == 1)
	{
		Fence(FVector2D(Edge.Min.X, Pad.Max.Y), Edge.Min);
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

void FSiteLayout::PlacePanels(ESitePiece Piece, const FVector2D& From, const FVector2D& To, double Length, TFunctionRef<FVector2D(const FVector2D&)> Bend, TFunctionRef<bool(const FVector2D&, const FSiteGround&)> Allowed)
{
	const FVector2D Dir = (To - From).GetSafeNormal();
	for (double T = 0.0; T + Length + 2.0 < FVector2D::Distance(From, To); T += Length)
	{
		const FVector2D A = Bend(From + Dir * T), B = Bend(From + Dir * (T + Length));
		const FSiteGround GA = Sample(A), GB = Sample(B);
		if (!Allowed(A, GA) || !Allowed(B, GB))
		{
			continue;
		}
		const FVector Run(B - A, GB.Height - GA.Height);
		if (Piece == ESitePiece::Fence && FMath::Abs(Run.Z) > 0.3 * Length)
		{
			// Framed panels can't follow ground this steep.
			continue;
		}
		FSitePlaced& Panel = Pieces[int32(Piece)].AddDefaulted_GetRef();
		Panel.Transform = FTransform(Run.Rotation(), FVector(A, GA.Height), FVector(Run.Size() / 200.0, 1, 1));
	}
}

void FSiteLayout::MakeYard()
{
	// Its own numbers, so adding to the yard never moves what was already on a site.
	FRandomStream Random(HashCombine(GetTypeHash(Seed), 0x7A2D1u));
	const FBox2D OnPad(Pad.Min + FVector2D(100, 100), Pad.Max - FVector2D(100, 100));
	const FBox2D Back(FVector2D(OnPad.Min.X, 900), OnPad.Max), FarEnd(FVector2D(2100, OnPad.Min.Y), OnPad.Max);
	// Crews line things up with the work, never quite exactly.
	const double Square = Random.FRandRange(-5.f, 5.f);
	const auto Turn = [&](double Loose) { return Square + Random.FRandRange(-float(Loose), float(Loose)) + (Random.FRand() < 0.5f ? 180.0 : 0.0); };
	const auto Set = [&](ESitePiece Piece, const FBox2D& First, double Radius, double Yaw, FVector2D& Out, bool bLow = false)
	{
		// The first choice is only as good as the part of it that is on the pad.
		const FBox2D Here(FVector2D::Max(First.Min, OnPad.Min), FVector2D::Min(First.Max, OnPad.Max));
		if (!FindSpot(Random, Here, Radius, true, Out, bLow) && !FindSpot(Random, OnPad, Radius, true, Out, bLow))
		{
			return false;
		}
		Place(Piece, Out, Yaw, Radius);
		return true;
	};
	const auto Around = [](const FVector2D& P, double Reach) { return FBox2D(P - FVector2D(Reach), P + FVector2D(Reach)); };
	const auto Beside = [&](const TArray<FSitePlaced>& Placed, double Reach) { return Placed.IsEmpty() ? OnPad : Around(FVector2D(Placed[0].Transform.GetLocation()), Reach); };

	// Biggest first. The building the dig is for stands low, so it may be in view of the camera.
	FVector2D Building, P;
	const bool bBuilding = Set(ESitePiece::Foundation, FarEnd, 580.0, Square + 90.0, Building, true);
	Set(ESitePiece::ParkedTruck, FarEnd, 515.0, Turn(6.0) + 90.0, P);
	Set(ESitePiece::ParkedExcavator, Back, 585.0, Turn(18.0), P);
	FVector2D Store;
	const bool bStore = Set(ESitePiece::Container, Back, 335.0, Turn(4.0), Store);
	Set(ESitePiece::Dumpster, Beside(GetPieces(ESitePiece::Trailer), 1500.0), 320.0, Turn(10.0), P);

	// Building materials beside what they are for.
	const FBox2D ByBuilding = bBuilding ? Around(Building, 1250.0) : OnPad;
	Set(ESitePiece::Rebar, ByBuilding, 330.0, Turn(8.0), P, true);
	Set(ESitePiece::Lumber, ByBuilding, 330.0, Turn(8.0), P, true);
	const FBox2D ByPipes = Beside(GetPieces(ESitePiece::Pipes), 1000.0);
	Set(ESitePiece::Manholes, ByPipes, 220.0, Turn(20.0), P);
	Set(ESitePiece::TrenchBox, ByPipes, 260.0, Turn(12.0), P);

	const FBox2D ByStore = bStore ? Around(Store, 700.0) : OnPad;
	for (int32 I = 0, Num = Random.RandRange(1, 3); I < Num; ++I)
	{
		Set(ESitePiece::CementPallet, ByStore, 95.0, Turn(6.0), P);
	}
	Set(ESitePiece::Pallets, ByStore, 95.0, Turn(12.0), P);
	Set(ESitePiece::Generator, bBuilding ? Around(Building, 800.0) : ByStore, 60.0, Random.FRandRange(0.f, 360.f), P, true);
	Set(ESitePiece::Drums, Beside(GetPieces(ESitePiece::FuelTank), 500.0), 150.0, Random.FRandRange(0.f, 360.f), P, true);
	Set(ESitePiece::Tires, Beside(GetPieces(ESitePiece::ParkedTruck), 900.0), 120.0, Random.FRandRange(0.f, 360.f), P);
	Set(ESitePiece::SurveyBase, FBox2D(FVector2D(-1900, 900), FVector2D(2100, 1500)), 70.0, Random.FRandRange(0.f, 360.f), P);

	// Cones keep traffic off the building's corners.
	for (int32 I = 0; I < 4 && bBuilding; ++I)
	{
		const FVector2D Corner = Building + FVector2D(I & 1 ? 420.0 : -420.0, I & 2 ? 560.0 : -560.0).GetRotated(Square);
		double RoadHeight = 0.0;
		if (WorkClearance(Corner) > 40.0 && RoadDistance(Corner, RoadHeight) > RoadHalfWidth + 40.0 && PadDistance(Corner) < 0.0 && Sample(Corner).Loose < 0.05f)
		{
			Place(ESitePiece::Cone, Corner, Random.FRandRange(0.f, 90.f), 0.0);
		}
	}
	// Facing the traffic that comes in along the road, on whichever side has room.
	for (const double Side : { -1.0, 1.0 })
	{
		const FVector2D At(Pad.Min.X + 60.0, LaneY + Side * (RoadHalfWidth + 260.0));
		if (IsFree(At, 115.0, true))
		{
			Place(ESitePiece::Sign, At, 90.0, 115.0);
			break;
		}
	}
}

void FSiteLayout::MapObstacles()
{
	// The bounds of each mesh. This only finds room to start and drive; what the machine really touches is up to Unreal's collision.
	struct FSolid { ESitePiece Piece; FBox2D Base; double Height; };
	static const FSolid Solids[] = {
		{ ESitePiece::Barrier, FBox2D(FVector2D(-78, -25), FVector2D(79, 19)), 111 },
		{ ESitePiece::Trailer, FBox2D(FVector2D(-572, -136), FVector2D(505, 240)), 344 },
		{ ESitePiece::Toilet, FBox2D(FVector2D(-58, -58), FVector2D(58, 59)), 245 },
		{ ESitePiece::Pipes, FBox2D(FVector2D(-310, -140), FVector2D(310, 140)), 175 },
		{ ESitePiece::FuelTank, FBox2D(FVector2D(-125, -55), FVector2D(125, 55)), 164 },
		{ ESitePiece::LightTower, FBox2D(FVector2D(-110, -92), FVector2D(230, 92)), 771 },
		{ ESitePiece::Foundation, FBox2D(FVector2D(-470, -330), FVector2D(470, 330)), 176 },
		{ ESitePiece::ParkedTruck, FBox2D(FVector2D(-141, -485), FVector2D(141, 485)), 369 },
		{ ESitePiece::ParkedExcavator, FBox2D(FVector2D(-565, -216), FVector2D(561, 216)), 520 },
		{ ESitePiece::Container, FBox2D(FVector2D(-308, -122), FVector2D(305, 122)), 271 },
		{ ESitePiece::Dumpster, FBox2D(FVector2D(-288, -126), FVector2D(288, 126)), 172 },
		{ ESitePiece::Lumber, FBox2D(FVector2D(-246, -213), FVector2D(246, 60)), 91 },
		{ ESitePiece::Rebar, FBox2D(FVector2D(-316, -85), FVector2D(316, 85)), 21 },
		{ ESitePiece::TrenchBox, FBox2D(FVector2D(-240, -84), FVector2D(240, 84)), 212 },
		{ ESitePiece::Manholes, FBox2D(FVector2D(-144, -216), FVector2D(144, 66)), 191 },
		{ ESitePiece::CementPallet, FBox2D(FVector2D(-60, -57), FVector2D(60, 57)), 87 },
		{ ESitePiece::Pallets, FBox2D(FVector2D(-62, -53), FVector2D(63, 53)), 102 },
		{ ESitePiece::Drums, FBox2D(FVector2D(-32, -102), FVector2D(137, 32)), 93 },
		{ ESitePiece::Tires, FBox2D(FVector2D(-53, -66), FVector2D(105, 56)), 109 },
		{ ESitePiece::Generator, FBox2D(FVector2D(-41, -28), FVector2D(40, 28)), 58 },
		{ ESitePiece::Sign, FBox2D(FVector2D(-110, -10), FVector2D(110, 2)), 220 },
		{ ESitePiece::SurveyBase, FBox2D(FVector2D(-55, -63), FVector2D(55, 32)), 183 },
		{ ESitePiece::Cone, FBox2D(FVector2D(-19, -19), FVector2D(19, 19)), 71 },
		{ ESitePiece::Stake, FBox2D(FVector2D(-9, -5), FVector2D(9, 3)), 115 } };
	ObstacleSize = FIntPoint(FMath::CeilToInt32(Pad.GetSize().X / ObstacleCell), FMath::CeilToInt32(Pad.GetSize().Y / ObstacleCell));
	Obstacles.SetNumZeroed(ObstacleSize.X * ObstacleSize.Y);
	Spoil.SetNumZeroed(ObstacleSize.X * ObstacleSize.Y);
	const auto Fill = [&](TArray<uint16>& Map, const FVector2D& Center, double Reach, TFunctionRef<double(const FVector2D&)> HeightAt)
	{
		const FVector2D Low = (Center - FVector2D(Reach) - Pad.Min) / ObstacleCell, High = (Center + FVector2D(Reach) - Pad.Min) / ObstacleCell;
		for (int32 Y = FMath::Max(0, FMath::FloorToInt32(Low.Y)); Y <= FMath::Min(ObstacleSize.Y - 1, FMath::FloorToInt32(High.Y)); ++Y)
		{
			for (int32 X = FMath::Max(0, FMath::FloorToInt32(Low.X)); X <= FMath::Min(ObstacleSize.X - 1, FMath::FloorToInt32(High.X)); ++X)
			{
				uint16& Cell = Map[Y * ObstacleSize.X + X];
				Cell = FMath::Max(Cell, uint16(FMath::Clamp(HeightAt(Pad.Min + FVector2D(X + 0.5, Y + 0.5) * ObstacleCell), 0.0, 2000.0)));
			}
		}
	};
	for (const FSolid& Solid : Solids)
	{
		const double Reach = FMath::Max(Solid.Base.Min.Size(), FMath::Max(Solid.Base.Max.Size(), FVector2D(Solid.Base.Min.X, Solid.Base.Max.Y).Size()));
		for (const FSitePlaced& Piece : GetPieces(Solid.Piece))
		{
			const FTransform ToPiece = Piece.Transform.Inverse();
			Fill(Obstacles, FVector2D(Piece.Transform.GetLocation()), 1.5 * Reach + ObstacleCell, [&](const FVector2D& P)
			{
				return Solid.Base.ExpandBy(0.5 * ObstacleCell).IsInside(FVector2D(ToPiece.TransformPosition(FVector(P, 0.0)))) ? Solid.Height : 0.0;
			});
		}
	}
	for (const FPile& Pile : Piles)
	{
		Fill(Spoil, Pile.Center, 1.2 * Pile.Radius * Pile.Stretch, [&](const FVector2D& P) { return PileHeight(Pile, P); });
	}
	for (int32 I = 0; I < Spoil.Num(); ++I)
	{
		Obstacles[I] = FMath::Max(Obstacles[I], Spoil[I]);
	}
}

double FSiteLayout::ObstacleHeight(const FVector2D& P) const
{
	return Read(Obstacles, P);
}

double FSiteLayout::SpoilHeight(const FVector2D& P) const
{
	return Read(Spoil, P);
}

double FSiteLayout::Read(const TArray<uint16>& Map, const FVector2D& P) const
{
	const FIntPoint Cell(FMath::FloorToInt32((P.X - Pad.Min.X) / ObstacleCell), FMath::FloorToInt32((P.Y - Pad.Min.Y) / ObstacleCell));
	return Cell.X >= 0 && Cell.Y >= 0 && Cell.X < ObstacleSize.X && Cell.Y < ObstacleSize.Y ? Map[Cell.Y * ObstacleSize.X + Cell.X] : 0.0;
}

bool FSiteLayout::HasRoom(const FVector2D& P, double Radius) const
{
	// The truck's trip, and half its width. It is loaded on the excavator's left, where the operator can see into the bed, and stays clear of the tail.
	static const FBox2D Lane(FVector2D(-650, -695), FVector2D(2100, -280));
	if (PadDistance(P) > -Radius || BoxDistance(Lane, P) < Radius)
	{
		return false;
	}
	for (double Y = -Radius; Y <= Radius; Y += ObstacleCell)
	{
		for (double X = -Radius; X <= Radius; X += ObstacleCell)
		{
			if (X * X + Y * Y <= FMath::Square(Radius + ObstacleCell) && ObstacleHeight(P + FVector2D(X, Y)) > 10.0)
			{
				return false;
			}
		}
	}
	return true;
}

TArray<FVector2D> FSiteLayout::FindRoute(const FVector2D& From, const FVector2D& To) const
{
	// Half the machine's width and some to spare.
	constexpr double Wide = 260.0;
	const FIntPoint Size(FMath::CeilToInt32(Pad.GetSize().X / MachineStep), FMath::CeilToInt32(Pad.GetSize().Y / MachineStep));
	const auto CellAt = [&](const FVector2D& P) { return FIntPoint(FMath::Clamp(FMath::FloorToInt32((P.X - Pad.Min.X) / MachineStep), 0, Size.X - 1), FMath::Clamp(FMath::FloorToInt32((P.Y - Pad.Min.Y) / MachineStep), 0, Size.Y - 1)); };
	const FIntPoint First = CellAt(From), Goal = CellAt(To);
	const auto Middle = [&](const FIntPoint& Cell) { return Pad.Min + (FVector2D(Cell) + 0.5) * MachineStep; };
	// The cell before each one, plus one. 0 is not seen yet.
	TArray<int32> Before;
	Before.SetNumZeroed(Size.X * Size.Y);
	TArray<FIntPoint> Open = { First };
	Before[First.Y * Size.X + First.X] = First.Y * Size.X + First.X + 1;
	for (int32 I = 0; I < Open.Num(); ++I)
	{
		const FIntPoint At = Open[I];
		if (At == Goal)
		{
			TArray<FVector2D> Cells;
			for (FIntPoint Cell = Goal; Cell != First;)
			{
				Cells.Insert(Cell == Goal ? To : Middle(Cell), 0);
				const int32 Last = Before[Cell.Y * Size.X + Cell.X] - 1;
				Cell = FIntPoint(Last % Size.X, Last / Size.X);
			}
			if (Cells.IsEmpty())
			{
				return { To };
			}
			// Skip the cells that a straight line passes with room to spare.
			TArray<FVector2D> Route;
			FVector2D Here = From;
			for (int32 Next = 0; Next < Cells.Num(); ++Next)
			{
				const auto IsStraight = [&](const FVector2D& There)
				{
					const double Far = FVector2D::Distance(Here, There);
					for (double Along = 0.0; Along < Far - MachineStep; Along += 50.0)
					{
						if (!HasRoom(FMath::Lerp(Here, There, Along / Far), Wide))
						{
							return false;
						}
					}
					return true;
				};
				for (int32 Later = Cells.Num() - 1; Later > Next; --Later)
				{
					if (IsStraight(Cells[Later]))
					{
						Next = Later;
						break;
					}
				}
				Here = Cells[Next];
				Route.Add(Here);
			}
			return Route;
		}
		for (const FIntPoint& Way : { FIntPoint(1, 0), FIntPoint(-1, 0), FIntPoint(0, 1), FIntPoint(0, -1) })
		{
			const FIntPoint To2 = At + Way;
			if (To2.X < 0 || To2.Y < 0 || To2.X >= Size.X || To2.Y >= Size.Y || Before[To2.Y * Size.X + To2.X] != 0)
			{
				continue;
			}
			Before[To2.Y * Size.X + To2.X] = At.Y * Size.X + At.X + 1;
			if (To2 == Goal || HasRoom(Middle(To2), Wide))
			{
				Open.Add(To2);
			}
		}
	}
	return {};
}

bool FSiteLayout::FindStart(int32 Number, int32 Level, const FTransform& Work, const FBox2D& KeepOff, FTransform& Out) const
{
	FRandomStream Random(HashCombine(HashCombine(GetTypeHash(Seed), GetTypeHash(Number)), 0x3C6E1u));
	const double Hard = (FMath::Clamp(Level, 1, 5) - 1) / 4.0;
	const double Nearest = FMath::Lerp(350.0, 1000.0, Hard), Farthest = FMath::Lerp(900.0, 6000.0, Hard), MostTurn = FMath::Lerp(20.0, 180.0, Hard);
	// Enough to spin on the spot without the tracks or the tail touching anything.
	constexpr double Turning = 460.0, ArmReach = 900.0;
	const FVector2D To(Work.GetLocation());
	for (int32 Try = 0; Try < 3000; ++Try)
	{
		const FVector2D P(FMath::Lerp(Pad.Min.X, Pad.Max.X, double(Random.FRand())), FMath::Lerp(Pad.Min.Y, Pad.Max.Y, double(Random.FRand())));
		const double Yaw = Work.Rotator().Yaw + Random.FRandRange(-float(MostTurn), float(MostTurn)), Away = FVector2D::Distance(P, To);
		if (Away < Nearest || Away > Farthest || BoxDistance(KeepOff, P) < Turning || !HasRoom(P, Turning) || !CanDriveBetween(P, To))
		{
			continue;
		}
		// The arm starts out in front, past the turning circle.
		bool bArmFits = true;
		for (double Ahead = Turning; Ahead <= ArmReach && bArmFits; Ahead += 80.0)
		{
			bArmFits = HasRoom(P + Ahead * Heading(Yaw), 120.0);
		}
		if (!bArmFits)
		{
			continue;
		}
		Out = FTransform(FRotator(0.0, Yaw, 0.0), FVector(P, Work.GetLocation().Z), Work.GetScale3D());
		return true;
	}
	return false;
}

void FSiteLayout::MakeFence()
{
	double RoadHeight = 0.0;
	const auto Straight = [](const FVector2D& P) { return P; };
	const auto Allowed = [&](const FVector2D& P, const FSiteGround& G) { return RoadDistance(P, RoadHeight) >= RoadHalfWidth + 150.0 && G.Loose <= 0.f && G.Cut <= 0.1f; };
	// Along the top of each cut, where someone could fall in.
	for (const FBank& Bank : Banks)
	{
		const FVector2D Along(-Bank.Uphill.Y, Bank.Uphill.X);
		const FVector2D Middle = Bank.Point + Along * Bank.Middle + Bank.Uphill * (Bank.Steps.Last().X + Bank.Steps.Last().Y * 0.45 + 330.0);
		PlacePanels(ESitePiece::Fence, Middle - Along * 0.8 * Bank.HalfLength, Middle + Along * 0.8 * Bank.HalfLength, 200.0, Straight, Allowed);
	}
	// And across both ends of the site, open where the road comes through. The camera's side stays clear.
	constexpr double Out = 1150.0;
	PlacePanels(ESitePiece::Fence, FVector2D(Pad.Max.X + Out, Pad.Min.Y), FVector2D(Pad.Max.X + Out, Pad.Max.Y), 200.0, Straight, Allowed);
	if (Banks.Num() == 1)
	{
		PlacePanels(ESitePiece::Fence, FVector2D(Pad.Min.X - Out, Pad.Min.Y), FVector2D(Pad.Min.X - Out, Pad.Max.Y), 200.0, Straight, Allowed);
	}
}

bool FSiteLayout::IsGraded(const FVector2D& P)
{
	return GradedDistance(P) <= 0.0;
}

void FSiteLayout::MakeRuts()
{
	FRandomStream Random(HashCombine(GetTypeHash(Seed), 0x2A7E5u));
	struct FKeep
	{
		FVector2D At;
		double Radius;
	};
	TArray<FKeep> Keep;
	for (int32 Kind = 0; Kind < int32(ESitePiece::Count); ++Kind)
	{
		const bool bPanel = Kind == int32(ESitePiece::Fence) || Kind == int32(ESitePiece::SiltFence);
		for (const FSitePlaced& Piece : Pieces[Kind])
		{
			const FVector2D At(Piece.Transform.GetLocation());
			if (Kind != int32(ESitePiece::Wire) && BoxDistance(MarksArea, At) < 600.0)
			{
				Keep.Add({ At, FMath::Max(Piece.Radius, bPanel ? 110.0 : 15.0) });
			}
		}
	}
	for (const FPile& Pile : Piles)
	{
		Keep.Add({ Pile.Center, 1.15 * Pile.Radius * Pile.Stretch });
	}
	const auto KeepDistance = [&](const FVector2D& P, double Bigger)
	{
		double Nearest = UE_BIG_NUMBER;
		for (const FKeep& K : Keep)
		{
			if (K.Radius >= Bigger) { Nearest = FMath::Min(Nearest, FVector2D::Distance(P, K.At) - K.Radius); }
		}
		return Nearest;
	};

	// Drivers steer around whatever stands there now, and wander between the road, the stockpiles and the work.
	const FBox2D Near = Pad.ExpandBy(-180.0);
	constexpr double Step = FSiteTrail::StepCm;
	for (int32 Try = 0; Try < 90 && Trails.Num() < 22; ++Try)
	{
		FSiteTrail Trail;
		const float Kind = Random.FRand();
		// A loaded hauler, a digger on its tracks, or a wheel loader.
		Trail.bTracked = Kind > 0.55f && Kind < 0.75f;
		Trail.HalfGauge = Trail.bTracked ? 130.0 : Kind <= 0.55f ? 111.0 : 103.0;
		Trail.Width = Trail.bTracked ? 60.0 : Kind <= 0.55f ? 62.0 : 54.0;
		Trail.Depth = Trail.bTracked ? Random.FRandRange(4.f, 8.f) : Random.FRandRange(8.f, 18.f);
		const double Tightest = Trail.bTracked ? 600.0 : 850.0;
		FVector2D At(FMath::Lerp(Near.Min.X, Near.Max.X, double(Random.FRand())), FMath::Lerp(Near.Min.Y, Near.Max.Y, double(Random.FRand())));
		// Mostly the way the haul road runs.
		double Yaw = (Random.FRand() < 0.5f ? 0.0 : 180.0) + Random.FRandRange(-1.f, 1.f) * (Random.FRand() < 0.65f ? 28.0 : 90.0);
		double Curve = 0.0, Wanted = 0.0;
		const double Length = Random.FRandRange(1400.f, 5200.f);
		for (double Gone = 0.0; Gone < Length && Near.IsInside(At) && KeepDistance(At, 40.0) > 190.0; Gone += Step)
		{
			Trail.Path.Add(At);
			if (Trail.Path.Num() % 14 == 1)
			{
				Wanted = Random.FRandRange(-1.f, 1.f) * FMath::Abs(Random.FRandRange(-1.f, 1.f)) / Tightest;
				// Turn away from what lies ahead.
				const double Left = KeepDistance(At + 700.0 * Heading(Yaw - 30.0), 40.0), Right = KeepDistance(At + 700.0 * Heading(Yaw + 30.0), 40.0);
				if (FMath::Min(Left, Right) < 260.0) { Wanted = (Right > Left ? 0.9 : -0.9) / Tightest; }
			}
			Curve += FMath::Clamp(Wanted - Curve, -0.15 / Tightest, 0.15 / Tightest);
			Yaw += FMath::RadiansToDegrees(Curve * Step);
			At += Step * Heading(Yaw);
		}
		if (Trail.Path.Num() * Step > 900.0)
		{
			Trails.Add(MoveTemp(Trail));
		}
	}

	RutSize = FIntPoint(FMath::CeilToInt32(MarksArea.GetSize().X / RutCell), FMath::CeilToInt32(MarksArea.GetSize().Y / RutCell));
	const int32 NumCells = RutSize.X * RutSize.Y;
	TArray<float> Berm;
	Ruts.SetNumZeroed(NumCells);
	Berm.SetNumZeroed(NumCells);
	for (const FSiteTrail& Trail : Trails)
	{
		const double Half = 0.5 * Trail.Width, Reach = 2.2 * Half;
		const int32 Last = Trail.Path.Num() - 1;
		for (int32 I = 0; I < Last; ++I)
		{
			const FVector2D Ahead = (Trail.Path[I + 1] - Trail.Path[I]) / Step, Across(-Ahead.Y, Ahead.X);
			const double Ends = Smooth(0.0, 300.0, FMath::Min(I, Last - 1 - I) * Step);
			const double Deep = Ends * Trail.Depth * FMath::Clamp(0.8 + 0.7 * Noise(Trail.Path[I], 370, 20), 0.35, 1.15);
			for (const double Side : { -1.0, 1.0 })
			{
				const FVector2D Wheel = Trail.Path[I] + Side * Trail.HalfGauge * Across;
				const FVector2D Low = (Wheel - FVector2D(Reach + Step) - MarksArea.Min) / RutCell, High = (Wheel + FVector2D(Reach + Step) - MarksArea.Min) / RutCell;
				for (int32 Y = FMath::Max(0, FMath::FloorToInt32(Low.Y)); Y <= FMath::Min(RutSize.Y - 1, FMath::FloorToInt32(High.Y)); ++Y)
				{
					for (int32 X = FMath::Max(0, FMath::FloorToInt32(Low.X)); X <= FMath::Min(RutSize.X - 1, FMath::FloorToInt32(High.X)); ++X)
					{
						const FVector2D P = MarksArea.Min + FVector2D(X + 0.5, Y + 0.5) * RutCell, Off = P - Wheel;
						const double Along = Off | Ahead;
						const double D = FVector2D(Along - FMath::Clamp(Along, 0.0, Step), Off | Across).Size() + 5.0 * Noise(P, 45, 21);
						// A flat floor with steep sides, and a rounded ridge of what was squeezed out.
						const double Floor = Deep * (1.0 - Smooth(0.72 * Half, 1.25 * Half, D));
						const double Ridge = Deep * (0.32 + 0.3 * Noise(P, 60, 22)) * FMath::Exp(-FMath::Square((D - 1.5 * Half) / (0.32 * Half)));
						const int32 Cell = Y * RutSize.X + X;
						Ruts[Cell] = FMath::Max(Ruts[Cell], float(Floor));
						Berm[Cell] = FMath::Max(Berm[Cell], float(Ridge));
					}
				}
			}
		}
	}
	for (int32 I = 0; I < NumCells; ++I)
	{
		if (Ruts[I] == 0.f && Berm[I] == 0.f)
		{
			continue;
		}
		const FVector2D P = MarksArea.Min + FVector2D(I % RutSize.X + 0.5, I / RutSize.X + 0.5) * RutCell;
		// A later wheel flattens the ridge an earlier one left.
		double H = Berm[I] * (1.0 - Smooth(0.0, 5.0, Ruts[I])) - Ruts[I];
		H *= Smooth(25.0, 120.0, KeepDistance(P, 0.0)) * Smooth(15.0, 150.0, GradedDistance(P));
		// Shallow wherever the soil's solver reaches.
		const double Share = Smooth(20.0, 220.0, BoxDistance(WorkArea, P));
		Ruts[I] = float(H * FMath::Lerp(ShallowRut / 21.0, 1.0, Share));
	}
}

double FSiteLayout::RutHeight(const FVector2D& P) const
{
	const FVector2D At = (P - MarksArea.Min) / RutCell - FVector2D(0.5);
	const int32 X = FMath::FloorToInt32(At.X), Y = FMath::FloorToInt32(At.Y);
	if (Ruts.IsEmpty() || X < 0 || Y < 0 || X + 1 >= RutSize.X || Y + 1 >= RutSize.Y)
	{
		return 0.0;
	}
	const float* Row = &Ruts[Y * RutSize.X + X];
	return FMath::BiLerp(double(Row[0]), double(Row[1]), double(Row[RutSize.X]), double(Row[RutSize.X + 1]), At.X - X, At.Y - Y);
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
