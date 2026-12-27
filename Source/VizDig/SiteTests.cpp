#include "Async/ParallelFor.h"
#include "Misc/AutomationTest.h"
#include "SiteLayout.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSiteSameSeedTest, "VizDig.Site.SameSeedSameSite", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSiteSameSeedTest::RunTest(const FString&)
{
	TSet<uint32> Seen;
	for (int32 Seed = 1; Seed <= 24; ++Seed)
	{
		const uint32 First = FSiteLayout(Seed).Hash();
		TestEqual(FString::Printf(TEXT("Seed %d built twice"), Seed), FSiteLayout(Seed).Hash(), First);
		Seen.Add(First);
	}
	TestEqual(TEXT("Different sites from 24 seeds"), Seen.Num(), 24);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSiteDiggableTest, "VizDig.Site.EverySiteWorks", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSiteDiggableTest::RunTest(const FString&)
{
	constexpr int32 NumSeeds = 400;
	TArray<FString> Problems;
	Problems.SetNum(NumSeeds);
	TArray<int32> Counts[int32(ESitePiece::Count)];
	for (TArray<int32>& Count : Counts)
	{
		Count.SetNumZeroed(NumSeeds);
	}
	TArray<int32> NoStart;
	NoStart.SetNumZeroed(NumSeeds);
	ParallelFor(NumSeeds, [&](int32 I)
	{
		const FSiteLayout Site(1000 + I * 7);
		FString& Problem = Problems[I];
		const auto Fail = [&](const FString& Text) { if (Problem.IsEmpty()) { Problem = FString::Printf(TEXT("Seed %d: %s"), Site.Seed, *Text); } };
		// The solver's ground is flat, so the site's must be too.
		for (double X = FSiteLayout::WorkArea.Min.X; X <= FSiteLayout::WorkArea.Max.X; X += 50)
		{
			for (double Y = FSiteLayout::WorkArea.Min.Y; Y <= FSiteLayout::WorkArea.Max.Y; Y += 50)
			{
				const FSiteGround G = Site.Sample(FVector2D(X, Y));
				const bool bLevel = FSiteLayout::IsGraded(FVector2D(X, Y));
				// Old ruts may show around the dig, but only shallow ones.
				if (G.Height < (bLevel ? -0.01 : -FSiteLayout::ShallowRut) || G.Height > (bLevel ? 0.01 : 2.0) || G.Loose > (bLevel ? 0.0 : 0.3) || G.Cut > 0.f || G.Field > 0.f)
				{
					Fail(FString::Printf(TEXT("work area not flat and clear at %.0f, %.0f (%.2f cm)"), X, Y, G.Height));
				}
			}
		}
		for (double Angle = 0; Angle < 360; Angle += 5)
		{
			for (double R = 0; R <= FSiteLayout::SwingRadius; R += 125)
			{
				const double H = Site.Height(FVector2D(R, 0).GetRotated(Angle));
				if (H > 10.0 || H < -25.0)
				{
					Fail(FString::Printf(TEXT("ground is %.1f cm high inside the swing circle"), H));
				}
			}
		}
		if (Site.GetTrails().Num() < 8)
		{
			Fail(FString::Printf(TEXT("only %d ruts"), Site.GetTrails().Num()));
		}
		TArray<FSitePlaced> Solid;
		for (int32 Kind = 0; Kind < int32(ESitePiece::Count); ++Kind)
		{
			const TArray<FSitePlaced>& Pieces = Site.GetPieces(ESitePiece(Kind));
			Counts[Kind][I] = Pieces.Num();
			for (const FSitePlaced& Piece : Pieces)
			{
				const FVector At = Piece.Transform.GetLocation();
				const FVector2D P(At);
				if (FSiteLayout::WorkClearance(P) < Piece.Radius)
				{
					Fail(FString::Printf(TEXT("piece kind %d stands where the machines work"), Kind));
				}
				if (Kind != int32(ESitePiece::Wire) && FMath::Abs(At.Z - Site.Height(P)) > 1.0)
				{
					Fail(FString::Printf(TEXT("piece kind %d is %.1f cm off the ground"), Kind, At.Z - Site.Height(P)));
				}
				if (Piece.Radius > 100.0)
				{
					for (const FSitePlaced& Other : Solid)
					{
						if (FVector2D::Distance(P, FVector2D(Other.Transform.GetLocation())) < Piece.Radius + Other.Radius - 1.0)
						{
							Fail(FString::Printf(TEXT("piece kind %d overlaps another"), Kind));
						}
					}
					Solid.Add(Piece);
				}
			}
		}
		// Every random start must be drivable, at every level.
		const FTransform Work(FVector(280, 0, 0));
		const FBox2D Dig(FVector2D(200, -480), FVector2D(1100, 240));
		for (int32 Level = 1; Level <= 5; ++Level)
		{
			FTransform Start, Again;
			if (!Site.FindStart(I + Level, Level, Work, Dig, Start) || !Site.FindStart(I + Level, Level, Work, Dig, Again) || !Start.Equals(Again))
			{
				++NoStart[I];
				continue;
			}
			// Its tracks and tail, turning right round.
			for (double Angle = 0; Angle < 360; Angle += 10)
			{
				if (Site.IsBlocked(FVector2D(Start.GetLocation()) + FVector2D(445, 0).GetRotated(Angle)))
				{
					Fail(FString::Printf(TEXT("no room to turn at start level %d"), Level));
				}
			}
		}
		if (Site.GetPieces(ESitePiece::Trailer).IsEmpty())
		{
			Fail(TEXT("no room for the trailer"));
		}
		if (Site.Road.Num() < 20)
		{
			Fail(TEXT("no road out"));
		}
		for (int32 R = 0; R + 1 < Site.Road.Num(); ++R)
		{
			const double Run = FVector2D::Distance(FVector2D(Site.Road[R]), FVector2D(Site.Road[R + 1]));
			if (FMath::Abs(Site.Road[R + 1].Z - Site.Road[R].Z) > 0.101 * Run)
			{
				Fail(FString::Printf(TEXT("road climbs %.0f%%"), 100.0 * FMath::Abs(Site.Road[R + 1].Z - Site.Road[R].Z) / Run));
			}
		}
	});
	int32 Missing = 0;
	for (const int32 Count : NoStart)
	{
		Missing += Count;
	}
	AddInfo(FString::Printf(TEXT("SITE starts missing: %d of %d"), Missing, 5 * NumSeeds));
	TestTrue(TEXT("Nearly every start number has a place"), Missing <= NumSeeds / 20);
	int32 NumBad = 0;
	for (const FString& Problem : Problems)
	{
		if (!Problem.IsEmpty() && ++NumBad <= 8)
		{
			AddError(Problem);
		}
	}
	FString Totals;
	for (const TArray<int32>& Count : Counts)
	{
		Totals += FString::Printf(TEXT(" %d-%d"), FMath::Min(Count), FMath::Max(Count));
	}
	AddInfo(FString::Printf(TEXT("SITE checked=%d bad=%d pieces per site by kind:%s"), NumSeeds, NumBad, *Totals));
	return true;
}

#endif
