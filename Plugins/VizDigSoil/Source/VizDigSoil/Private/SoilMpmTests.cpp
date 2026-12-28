#include "SoilMpmSolver.h"
#include "SoilPit.h"
#include "SoilStart.h"

#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "RHIGPUReadback.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace VizDigSoilTests
{
	using namespace VizDigSoil;
	constexpr float FrameSeconds = 1.f / 60.f;

	/** The dirt in the scene. */
	FSoilMpmSettings SiteSoil()
	{
		const USoilComponent* Pit = GetDefault<USoilComponent>();
		FSoilMpmSettings Settings;
		Settings.FrictionAngleDeg = Pit->FrictionAngle;
		Settings.LooseFrictionAngleDeg = Pit->LooseFrictionAngle;
		Settings.DensityKgM3 = Pit->BankDensity;
		Settings.CohesionPa = 1000.f * Pit->Cohesion;
		Settings.SwellFactor = Pit->SwellFactor;
		return Settings;
	}

	/** Cell size of the dirt in the scene, in meters. Tests are laid out in whole cells of it. */
	float SiteCell() { return GetDefault<USoilComponent>()->CellSize / 100.f; }
	float WholeCells(double Meters) { return float(FMath::RoundToInt(Meters / SiteCell())) * SiteCell(); }
	FIntVector GridFor(double X, double Y, double Z) { return FIntVector(FMath::CeilToInt(X / SiteCell() - 0.01), FMath::CeilToInt(Y / SiteCell() - 0.01), FMath::CeilToInt(Z / SiteCell() - 0.01)); }

	/** Cuts a pit into solid ground, down to the bottom of the grid. */
	void SetPit(FSoilMpmSettings& Settings, const FVector2f& From, const FVector2f& To, double Depth)
	{
		Settings.bHasPit = true;
		Settings.GroundM = FSoilMpmSolver::Border * SiteCell() + WholeCells(Depth);
		Settings.PitMinM = FVector2f(WholeCells(From.X), WholeCells(From.Y));
		Settings.PitMaxM = FVector2f(WholeCells(To.X), WholeCells(To.Y));
	}

	/** Undisturbed soil from the bottom of the pit up to Top. */
	TArray<FSoilParticle> FillPit(const FSoilMpmSettings& Settings, float Top)
	{
		const float Floor = FSoilMpmSolver::Border * Settings.CellSizeM;
		const FVector2f Size = Settings.PitMaxM - Settings.PitMinM;
		TArray<FSoilParticle> Ground = MakeBlock(Settings, FVector3f(Settings.PitMinM.X, Settings.PitMinM.Y, Floor), FVector3f(Size.X, Size.Y, Top - Floor));
		SettleUnderWeight(Settings, Settings.GroundM, Ground);
		return Ground;
	}

	struct FRun
	{
		TArray<FSoilParticle> Particles;
		int32 StepsPerFrame = 0;
		/** Wall time per simulated frame with the GPU drained, so it includes submission cost. */
		double MsPerFrame = 0.0;
		/** For each frame with a bucket. */
		TArray<FSoilBucketTotals> Totals;
	};

	/** PoseShell gives the bucket for each frame, if there is one. */
	FRun Simulate(const FSoilMpmSettings& Settings, const TArray<FSoilParticle>& Initial, int32 NumFrames, int32 WarmupFrames, TFunction<FSoilBucketMotion(int32)> PoseShell = nullptr,
		TFunction<void(int32, const FSoilParticle*)> Watch = nullptr, int32 WatchEvery = 1, TFunction<FSoilSolidMotion(int32)> PoseTrack = nullptr)
	{
		FRun Run;
		Run.StepsPerFrame = FMath::CeilToInt(FrameSeconds / Settings.MaxTimeStep());
		ENQUEUE_RENDER_COMMAND(VizDigSoilTest)([&](FRHICommandListImmediate& RHICmdList)
		{
			FSoilMpmSolver Solver;
			{
				FRDGBuilder GraphBuilder(RHICmdList);
				Solver.Initialize(GraphBuilder, Settings, Initial);
				GraphBuilder.Execute();
			}
			double Start = 0.0;
			TArray<TUniquePtr<FRHIGPUBufferReadback>> TotalsBack;
			for (int32 Frame = 0; Frame < NumFrames; ++Frame)
			{
				if (Frame == WarmupFrames)
				{
					RHICmdList.SubmitAndBlockUntilGPUIdle();
					Start = FPlatformTime::Seconds();
				}
				FRDGBuilder GraphBuilder(RHICmdList);
				TArray<FSoilBucketMotion> Shells;
				if (PoseShell)
				{
					Shells.Add(PoseShell(Frame));
				}
				TArray<FSoilSolidMotion> Tracks;
				if (PoseTrack)
				{
					Tracks.Add(PoseTrack(Frame));
				}
				Solver.AddSteps(GraphBuilder, Run.StepsPerFrame, FrameSeconds / Run.StepsPerFrame, Shells, false, Tracks);
				if (PoseShell)
				{
					TotalsBack.Add(MakeUnique<FRHIGPUBufferReadback>(TEXT("VizDig.SoilTotals")));
					AddEnqueueCopyPass(GraphBuilder, TotalsBack.Last().Get(), GraphBuilder.RegisterExternalBuffer(Solver.GetBucketTotals()), sizeof(FSoilBucketTotals));
				}
				GraphBuilder.Execute();
				if (Watch && Frame % WatchEvery == 0)
				{
					const uint32 Size = Solver.GetNumParticles() * sizeof(FSoilParticle);
					FRHIGPUBufferReadback Back(TEXT("VizDig.SoilWatch"));
					FRDGBuilder CopyBuilder(RHICmdList);
					AddEnqueueCopyPass(CopyBuilder, &Back, CopyBuilder.RegisterExternalBuffer(Solver.GetParticles()), Size);
					CopyBuilder.Execute();
					RHICmdList.SubmitAndBlockUntilGPUIdle();
					Watch(Frame, static_cast<const FSoilParticle*>(Back.Lock(Size)));
					Back.Unlock();
				}
				if (Frame % 8 == 7)
				{
					// Keep the queue short so a long run can't trip the driver's GPU timeout.
					RHICmdList.SubmitAndBlockUntilGPUIdle();
				}
			}
			RHICmdList.SubmitAndBlockUntilGPUIdle();
			Run.MsPerFrame = 1000.0 * (FPlatformTime::Seconds() - Start) / (NumFrames - WarmupFrames);
			for (const TUniquePtr<FRHIGPUBufferReadback>& Back : TotalsBack)
			{
				FMemory::Memcpy(&Run.Totals.AddDefaulted_GetRef(), Back->Lock(sizeof(FSoilBucketTotals)), sizeof(FSoilBucketTotals));
				Back->Unlock();
			}

			const uint32 Bytes = Solver.GetNumParticles() * sizeof(FSoilParticle);
			FRHIGPUBufferReadback Readback(TEXT("VizDig.SoilReadback"));
			{
				FRDGBuilder GraphBuilder(RHICmdList);
				AddEnqueueCopyPass(GraphBuilder, &Readback, GraphBuilder.RegisterExternalBuffer(Solver.GetParticles()), Bytes);
				GraphBuilder.Execute();
			}
			RHICmdList.SubmitAndBlockUntilGPUIdle();
			Run.Particles.SetNumUninitialized(Solver.GetNumParticles());
			FMemory::Memcpy(Run.Particles.GetData(), Readback.Lock(Bytes), Bytes);
			Readback.Unlock();
		});
		FlushRenderingCommands();
		// Every sum on the grid is in whole numbers, so a run repeats bit for bit. A change meant only to be faster must leave these alone.
		UE_LOG(LogTemp, Display, TEXT("SOIL hash particles=%d frames=%d grains=%08x loads=%08x"), Run.Particles.Num(), NumFrames,
			FCrc::MemCrc32(Run.Particles.GetData(), Run.Particles.Num() * sizeof(FSoilParticle)), FCrc::MemCrc32(Run.Totals.GetData(), Run.Totals.Num() * sizeof(FSoilBucketTotals)));
		return Run;
	}

	struct FPile
	{
		int32 NumBad = 0;
		double MeanSpeed = 0.0;
		double AngleDeg = 0.0;
		double PeakM = 0.0;
		/** Median particles per cell below the surface, relative to the 8 it started with. */
		double Packing = 0.0;
		double MeanPacking = 0.0;
	};

	FPile Measure(const FSoilMpmSettings& Settings, const TArray<FSoilParticle>& Particles)
	{
		FPile Pile;
		const float H = Settings.CellSizeM;
		const FIntVector N = Settings.GridSize;
		const float Floor = FSoilMpmSolver::Border * H;
		TArray<int32> Counts;
		Counts.SetNumZeroed(N.X * N.Y * N.Z);
		TArray<float> Top;
		Top.SetNumZeroed(N.X * N.Y);
		for (const FSoilParticle& P : Particles)
		{
			const FIntVector C(FMath::FloorToInt(P.Position.X / H), FMath::FloorToInt(P.Position.Y / H), FMath::FloorToInt(P.Position.Z / H));
			if (P.Position.ContainsNaN() || P.Velocity.ContainsNaN() || C.X < 0 || C.Y < 0 || C.Z < 0 || C.X >= N.X || C.Y >= N.Y || C.Z >= N.Z)
			{
				++Pile.NumBad;
				continue;
			}
			Pile.MeanSpeed += P.Velocity.Size() / Particles.Num();
			++Counts[C.X + N.X * (C.Y + N.Y * C.Z)];
			float& Column = Top[C.X + N.X * C.Y];
			Column = FMath::Max(Column, P.Position.Z - Floor);
		}

		// Average surface height by distance from the centre, then fit the slope between 20% and 80% of the peak.
		const int32 NumRings = FMath::Min(N.X, N.Y) / 2 - FSoilMpmSolver::Border;
		TArray<double> Sum, Num;
		Sum.SetNumZeroed(NumRings);
		Num.SetNumZeroed(NumRings);
		TArray<int32> Interior;
		for (int32 Y = 0; Y < N.Y; ++Y)
		for (int32 X = 0; X < N.X; ++X)
		{
			const float Column = Top[X + N.X * Y];
			const int32 Ring = FMath::FloorToInt(FVector2f(X + 0.5f - 0.5f * N.X, Y + 0.5f - 0.5f * N.Y).Size());
			if (Ring < NumRings)
			{
				Sum[Ring] += Column;
				Num[Ring] += 1.0;
			}
			for (int32 Z = 0; (Z + 2) * H < Column; ++Z)
			{
				Interior.Add(Counts[X + N.X * (Y + N.Y * (Z + FSoilMpmSolver::Border))]);
			}
		}
		for (int32 R = 0; R < NumRings; ++R)
		{
			Sum[R] /= FMath::Max(Num[R], 1.0);
			Pile.PeakM = FMath::Max(Pile.PeakM, Sum[R]);
		}
		double Sr = 0, Sz = 0, Srr = 0, Srz = 0, K = 0;
		for (int32 R = 0; R < NumRings; ++R)
		{
			if (Sum[R] > 0.2 * Pile.PeakM && Sum[R] < 0.8 * Pile.PeakM)
			{
				const double Radius = (R + 0.5) * H;
				Sr += Radius; Sz += Sum[R]; Srr += Radius * Radius; Srz += Radius * Sum[R]; K += 1;
			}
		}
		if (K >= 2)
		{
			Pile.AngleDeg = FMath::RadiansToDegrees(FMath::Atan(-(K * Srz - Sr * Sz) / (K * Srr - Sr * Sr)));
		}
		Interior.Sort();
		double Inside = 0.0;
		for (const int32 Count : Interior) { Inside += Count / (8.0 * Interior.Num()); }
		Pile.MeanPacking = Inside;
		Pile.Packing = Interior.Num() ? Interior[Interior.Num() / 2] / 8.0 : 0.0;
		return Pile;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilPileTest, "VizDig.Soil.PileFollowsFriction", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilPileTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	double Angles[2] = {};
	const float Frictions[2] = { 20.f, 40.f };
	for (int32 I = 0; I < 2; ++I)
	{
		FSoilMpmSettings Settings;
		Settings.GridSize = FIntVector(88, 88, 24);
		Settings.FrictionAngleDeg = Frictions[I];
		const TArray<FSoilParticle> Block = MakeBlock(Settings, FVector3f(2.f, 2.f, 1.2f));
		const FRun Run = Simulate(Settings, Block, 240, 0);
		const FPile Pile = Measure(Settings, Run.Particles);
		Angles[I] = Pile.AngleDeg;
		AddInfo(FString::Printf(TEXT("SOIL pile friction=%.0f angle=%.1f peak_m=%.2f packing=%.3f mean_speed=%.4f bad=%d particles=%d steps_per_frame=%d ms_per_frame=%.2f"),
			Frictions[I], Pile.AngleDeg, Pile.PeakM, Pile.Packing, Pile.MeanSpeed, Pile.NumBad, Block.Num(), Run.StepsPerFrame, Run.MsPerFrame));
		TestEqual(TEXT("Particles lost or invalid"), Pile.NumBad, 0);
		TestTrue(TEXT("Pile has come to rest"), Pile.MeanSpeed < 0.02);
		TestTrue(TEXT("Pile is no steeper than its friction angle"), Pile.AngleDeg < Frictions[I] + 3.0);
		TestTrue(TEXT("Interior keeps its volume within 10%"), FMath::Abs(Pile.Packing - 1.0) <= 0.1);
	}
	TestTrue(TEXT("More friction makes a clearly steeper pile"), Angles[1] > Angles[0] + 5.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilSpeedTest, "VizDig.Soil.Speed", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::PerfFilter)

bool FVizDigSoilSpeedTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// The same 12.8 m3 of moving soil at each cell size.
	for (const float Cell : { 0.10f, 0.08f, 0.075f, 0.05f })
	{
		FSoilMpmSettings Settings;
		Settings.CellSizeM = Cell;
		const auto Cells = [Cell](float Meters) { return FMath::DivideAndRoundUp(FMath::CeilToInt(Meters / Cell) + 2 * FSoilMpmSolver::Border, 4) * 4; };
		Settings.GridSize = FIntVector(Cells(6.f), Cells(6.f), Cells(2.f));
		const TArray<FSoilParticle> Block = MakeBlock(Settings, FVector3f(3.2f, 3.2f, 1.25f));
		const FRun Run = Simulate(Settings, Block, 90, 30);
		const FPile Pile = Measure(Settings, Run.Particles);
		AddInfo(FString::Printf(TEXT("SOIL speed cell_m=%.2f particles=%d nodes=%d steps_per_frame=%d ms_per_frame=%.2f ms_per_step=%.3f bad=%d"),
			Cell, Block.Num(), Settings.GridSize.X * Settings.GridSize.Y * Settings.GridSize.Z, Run.StepsPerFrame, Run.MsPerFrame, Run.MsPerFrame / Run.StepsPerFrame, Pile.NumBad));
		TestEqual(TEXT("Particles lost or invalid"), Pile.NumBad, 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilUnloadTest, "VizDig.Soil.NoVoidsUnderDugGround", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilUnloadTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// Ground that has just lost the 60 cm above it, while the bucket hovers over it for a minute and keeps the top awake.
	// It should spring up a little and stay whole.
	FSoilMpmSettings Settings;
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(5.6, 5.6, 8);
	SetPit(Settings, FVector2f(0.8f, 0.8f), FVector2f(4.8f, 4.8f), 2.6);
	Settings.bStartAsleep = true;
	const TArray<FSoilParticle> Ground = FillPit(Settings, Settings.GroundM - WholeCells(0.6));
	const auto HeightAt = [](int32 Frame) { return 3.0 + 0.3 * FMath::Cos(UE_DOUBLE_TWO_PI * Frame / 120.0); };
	const FRun Run = Simulate(Settings, Ground, 3600, 0, [&](int32 Frame)
	{
		FSoilBucketMotion Bucket;
		Bucket.Shape = FSoilBucketShape::Box(FVector3f(0.3f, 0.3f, 0.2f));
		Bucket.WallM = 1.25f * SiteCell();
		Bucket.Start = FTransform(FVector(2.8, 2.8, HeightAt(Frame)));
		Bucket.End = FTransform(FVector(2.8, 2.8, HeightAt(Frame + 1)));
		return Bucket;
	});
	TMap<FIntVector, int32> Cells;
	double Rise = 0.0;
	for (int32 I = 0; I < Ground.Num(); ++I)
	{
		const FVector3f& P = Run.Particles[I].Position;
		++Cells.FindOrAdd(FIntVector(FMath::FloorToInt(P.X / Settings.CellSizeM), FMath::FloorToInt(P.Y / Settings.CellSizeM), FMath::FloorToInt(P.Z / Settings.CellSizeM)));
		Rise += 100.0 * (P.Z - Ground[I].Position.Z) / Ground.Num();
	}
	int32 Fewest = MAX_int32;
	// All but the outer cells and the top two.
	const auto CellAt = [&](float Meters) { return FMath::RoundToInt(Meters / Settings.CellSizeM); };
	for (int32 Z = FSoilMpmSolver::Border; Z < CellAt(Settings.GroundM - WholeCells(0.6)) - 2; ++Z)
	for (int32 Y = CellAt(Settings.PitMinM.Y) + 1; Y < CellAt(Settings.PitMaxM.Y) - 1; ++Y)
	for (int32 X = CellAt(Settings.PitMinM.X) + 1; X < CellAt(Settings.PitMaxM.X) - 1; ++X)
	{
		Fewest = FMath::Min(Fewest, Cells.FindRef(FIntVector(X, Y, Z)));
	}
	AddInfo(FString::Printf(TEXT("SOIL unload particles=%d mean_rise_cm=%.2f fewest_in_a_cell=%d of 8"), Ground.Num(), Rise, Fewest));
	TestTrue(TEXT("No holes open up inside the ground"), Fewest >= 4);
	TestTrue(TEXT("The ground springs back less than 2 cm"), FMath::Abs(Rise) < 2.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilSleepTest, "VizDig.Soil.RestingSoilSleeps", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilSleepTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// A pit about the size of the scene's. Woken all at once, undisturbed ground should not sink.
	FSoilMpmSettings Settings;
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(8.4, 10, 4);
	SetPit(Settings, FVector2f(1.0f, 1.0f), FVector2f(7.0f, 9.0f), 1.3);
	const TArray<FSoilParticle> Ground = FillPit(Settings, Settings.GroundM);
	double Ms[2] = {};
	for (const bool bAsleep : { false, true })
	{
		Settings.bSleep = bAsleep;
		Settings.bStartAsleep = bAsleep;
		const FRun Run = Simulate(Settings, Ground, 90, 30);
		double Sunk = 0.0, Furthest = 0.0;
		for (int32 I = 0; I < Ground.Num(); ++I)
		{
			const FVector3f Moved = Run.Particles[I].Position - Ground[I].Position;
			Sunk -= 100.0 * Moved.Z / Ground.Num();
			Furthest = FMath::Max(Furthest, 100.0 * Moved.Size());
		}
		Ms[bAsleep ? 1 : 0] = Run.MsPerFrame;
		AddInfo(FString::Printf(TEXT("SOIL rest asleep=%d particles=%d mean_sink_cm=%.3f furthest_cm=%.2f ms_per_frame=%.2f"), bAsleep, Ground.Num(), Sunk, Furthest, Run.MsPerFrame));
		TestTrue(TEXT("Undisturbed ground sinks less than half a centimeter"), FMath::Abs(Sunk) < 0.5);
		if (bAsleep)
		{
			TestEqual(TEXT("Sleeping soil doesn't move"), Furthest, 0.0);
		}
	}
	TestTrue(TEXT("Sleeping costs under a tenth as much"), Ms[1] < 0.1 * Ms[0]);
	return true;
}

namespace VizDigSoilTests
{
	/** Bucket pitch in degrees; positive lifts the front. */
	struct FKey { double Time, X, Z, PitchDeg; };

	/** A scripted dig: enter, drag, curl, lift, hold, dump. */
	struct FDig
	{
		const TCHAR* Name;
		FSoilMpmSettings Settings;
		TArray<FSoilParticle> Bench;
		FSoilBucketShape Shape;
		TArray<FKey> Path;
		double DragStart, DragEnd, HoldStart, HoldEnd;
		/** Soil above this height during the hold is in the bucket. */
		double CarriedAboveM;
	};

	FTransform BucketPose(const TArray<FKey>& Path, double Time, double Y)
	{
		int32 I = 0;
		while (I + 2 < Path.Num() && Time >= Path[I + 1].Time)
		{
			++I;
		}
		const FKey& A = Path[I];
		const FKey& B = Path[I + 1];
		const double T = FMath::SmoothStep(0.0, 1.0, FMath::Clamp((Time - A.Time) / (B.Time - A.Time), 0.0, 1.0));
		return FTransform(FRotator(FMath::Lerp(A.PitchDeg, B.PitchDeg, T), 0.0, 0.0), FVector(FMath::Lerp(A.X, B.X, T), Y, FMath::Lerp(A.Z, B.Z, T)));
	}

	void RunDig(FAutomationTestBase& Test, const FDig& Dig);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilBucketTest, "VizDig.Soil.BucketDigsAndHolds", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilBucketTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	FDig Dig;
	Dig.Name = TEXT("box");
	Dig.Settings.GridSize = FIntVector(64, 36, 44);
	Dig.Bench = MakeBlock(Dig.Settings, FVector3f(4.56f, 2.32f, 0.96f));
	Dig.Shape = FSoilBucketShape::Box(FVector3f(0.4f, 0.5f, 0.35f));
	Dig.Path = {
		{ 0.0, 1.10, 2.30, -50 }, { 0.6, 1.10, 2.30, -50 }, { 1.6, 1.20, 1.35, -45 }, { 2.2, 1.50, 0.98, -20 }, { 3.8, 2.90, 0.98, 0 },
		{ 5.0, 3.30, 1.45, 80 }, { 6.0, 3.30, 2.35, 90 }, { 8.0, 3.30, 2.35, 90 }, { 9.0, 3.30, 2.35, -80 }, { 10.0, 3.30, 2.35, -80 } };
	Dig.DragStart = 2.2;
	Dig.DragEnd = 3.8;
	Dig.HoldStart = 7.0;
	Dig.HoldEnd = 8.0;
	Dig.CarriedAboveM = 1.85;
	RunDig(*this, Dig);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilPitTest, "VizDig.Soil.ExcavatorBucketDigsPit", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilPitTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// A 5 x 3.6 x 1.3 m pit with a meter of solid ground around it.
	FDig Dig;
	Dig.Name = TEXT("excavator");
	Dig.Settings.CellSizeM = SiteCell();
	Dig.Settings.GridSize = GridFor(7.7, 6.3, 6);
	SetPit(Dig.Settings, FVector2f(1.3f, 1.3f), FVector2f(6.3f, 4.9f), 1.3);
	Dig.Bench = FillPit(Dig.Settings, Dig.Settings.GroundM);
	Dig.Shape = FSoilBucketShape::Excavator();
	const double G = Dig.Settings.GroundM;
	Dig.Path = {
		{ 0.0, 4.6, G + 2.2, 25 }, { 0.5, 4.6, G + 2.2, 25 }, { 1.6, 4.6, G + 0.9, 25 }, { 2.4, 4.3, G + 0.4, 20 }, { 4.2, 2.6, G + 0.1, -5 },
		{ 5.2, 2.6, G + 0.7, -45 }, { 6.4, 3.4, G + 2.2, -50 }, { 10.4, 3.4, G + 2.2, -50 }, { 12.0, 3.4, G + 2.2, 120 }, { 13.0, 3.4, G + 2.2, 120 } };
	Dig.DragStart = 2.4;
	Dig.DragEnd = 4.2;
	// The heap above the rim needs a few seconds to settle.
	Dig.HoldStart = 9.4;
	Dig.HoldEnd = 10.4;
	Dig.CarriedAboveM = G + 1.0;
	// Soil at rest sleeps, as in the scene.
	Dig.Settings.bStartAsleep = true;
	RunDig(*this, Dig);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilHeapSettlesTest, "VizDig.Soil.HeapedBedSettles", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilHeapSettlesTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// More than fits a bed shaped like the hauler's, with a ramp up to an open tail. Some falls off, and then it has to stop.
	FSoilMpmSettings Settings;
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(13.2, 5.2, 4.8);
	const FVector4f Walls[] = {
		FVector4f(0, 0, -1, 0.f),
		FVector4f(0, -0.803f, -0.596f, 0.55f), FVector4f(0, 0.803f, -0.596f, 0.55f),
		FVector4f(0, -1, 0, 1.16f), FVector4f(0, 1, 0, 1.16f),
		FVector4f(-0.379f, 0, -0.925f, 0.40f),
		FVector4f(0.906f, 0, -0.422f, 2.0f) };
	const FVector4f Openings[] = { FVector4f(0, 0, 1, 1.36f), FVector4f(-0.918f, 0, 0.397f, 2.9f) };
	FSoilBucketMotion Bed;
	Bed.Shape = FSoilBucketShape::FromPlanes(Walls, Openings);
	Bed.WallM = 1.25f * SiteCell();
	Bed.Start = Bed.End = FTransform(FVector(5.2, 2.6, 1.6));
	const TArray<FSoilParticle> Drop = MakeBlock(Settings, FVector3f(3.6f, 1.8f, 1.2f), FVector3f(3.3f, 1.7f, 2.0f));
	constexpr int32 NumFrames = 1500;
	// Halfway through it moves up 3 m, starting and stopping as the hauler does.
	constexpr int32 MoveAt = 900;
	const auto At = [&](int32 Frame)
	{
		constexpr double Accel = 0.8, Far = 3.0;
		const double Half = FMath::Sqrt(Far / Accel), T = FMath::Clamp((Frame - MoveAt) * FrameSeconds, 0.0, 2.0 * Half);
		const double X = T < Half ? 0.5 * Accel * T * T : Far - 0.5 * Accel * FMath::Square(2.0 * Half - T);
		return FTransform(Bed.End.GetLocation() + FVector(X, 0, 0));
	};
	// Every 5 s.
	TArray<double> Heights;
	TArray<int32> Tightest;
	const FRun Run = Simulate(Settings, Drop, NumFrames, 0, [&](int32 Frame)
	{
		FSoilBucketMotion Now = Bed;
		Now.Start = At(Frame);
		Now.End = At(Frame + 1);
		return Now;
	}, [&](int32 Frame, const FSoilParticle* P)
	{
		// How high the load stands and how tightly it is packed. Soil can be crushed without any falling out.
		TMap<FIntVector, int32> Cells;
		const FTransform Frames = At(Frame + 1);
		double Sum = 0.0;
		int32 Num = 0, Most = 0;
		for (int32 I = 0; I < Drop.Num(); ++I)
		{
			const FVector Local = Frames.InverseTransformPosition(FVector(P[I].Position));
			if (Bed.Shape.Contains(Local))
			{
				Sum += Local.Z;
				++Num;
				Most = FMath::Max(Most, ++Cells.FindOrAdd(FIntVector(FVector(P[I].Position) / Settings.CellSizeM)));
			}
		}
		Heights.Add(Sum / FMath::Max(Num, 1));
		Tightest.Add(Most);
	}, 300);
	const auto Kg = [&](int32 Second) { return Run.Totals[FMath::Min(60 * Second, NumFrames - 1)].CavityParticles(Run.StepsPerFrame) * Settings.ParticleMassKg(); };
	FString Line;
	for (int32 S = 1; S <= NumFrames / 60; S += 2)
	{
		Line += FString::Printf(TEXT(" %.0f"), Kg(S));
	}
	AddInfo(FString::Printf(TEXT("SOIL heap bed_m3=%.1f dropped_kg=%.0f in_bed_kg:%s middle_m: %.3f %.3f %.3f tightest=%d"), Bed.Shape.VolumeM3, Drop.Num() * Settings.ParticleMassKg(), *Line,
		Heights[1], Heights[2], Heights.Last(), Tightest.Last()));
	// What it counts has to match what the steel feels.
	FVector Push = FVector::ZeroVector;
	double Counted = 0.0;
	constexpr int32 From = 13 * 60, To = 15 * 60;
	for (int32 Frame = From; Frame < To; ++Frame)
	{
		Push += Run.Totals[Frame].Force(Settings, FrameSeconds) / (To - From);
		Counted += Run.Totals[Frame].CavityParticles(Run.StepsPerFrame) * Settings.ParticleMassKg() / (To - From);
	}
	AddInfo(FString::Printf(TEXT("SOIL heap counted_kg=%.0f weighed_kg=%.0f level_kg=%.0f"), Counted, -Push.Z / 9.81, Bed.Shape.VolumeM3 * Settings.DensityKgM3));
	TestTrue(TEXT("The count matches the weight on the bed"), FMath::Abs(Counted + Push.Z / 9.81) < 0.03 * Counted);
	TestTrue(TEXT("Most of the heap stays"), Kg(25) > 0.6 * Drop.Num() * Settings.ParticleMassKg());
	TestTrue(TEXT("The heap stops spilling"), Kg(5) - Kg(14) < 20.0);
	TestTrue(TEXT("The load keeps its volume"), Heights[2] > 0.98 * Heights[1] && Heights.Last() > 0.95 * Heights[1]);
	TestTrue(TEXT("Soil isn't crushed beyond 3 times its density anywhere"), Tightest.Last() <= 24);
	TestTrue(TEXT("Moving up loses little of it"), Kg(14) - Kg(25) < 0.05 * Kg(14));
	TestTrue(TEXT("It is still again afterward"), Kg(22) - Kg(25) < 20.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilTruckBedTest, "VizDig.Soil.TruckBedHoldsLoad", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilTruckBedTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// About 3.7 t dropped 0.8 m into a raised bed, low enough not to splash over the side, parked at an angle to the grid.
	FSoilMpmSettings Settings;
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(8.4, 6.4, 5.6);
	const FVector Center(4.2, 3.2, 2.6);
	const TArray<FSoilParticle> Drop = MakeBlock(Settings, FVector3f(3.2f, 2.5f, 2.9f), FVector3f(2.0f, 1.4f, 0.8f));
	FSoilBucketMotion Shells[2];
	// The digging bucket waits empty in a corner, so the bed is the second shell, as in the scene.
	Shells[0].Shape = FSoilBucketShape::Excavator();
	Shells[0].Start = Shells[0].End = FTransform(FVector(1.2, 1.2, 4.0));
	Shells[1].Shape = FSoilBucketShape::Bed(FVector3f(3.0f, 1.3f, 0.53f));
	Shells[1].Start = Shells[1].End = FTransform(FRotator(0, 20, 0), Center);
	Shells[0].WallM = Shells[1].WallM = 1.25f * SiteCell();
	constexpr int32 NumFrames = 360;
	const int32 Steps = FMath::CeilToInt(FrameSeconds / Settings.MaxTimeStep());
	FSoilBucketTotals Totals[FSoilMpmSolver::MaxShells];
	TArray<FSoilParticle> After;
	ENQUEUE_RENDER_COMMAND(VizDigSoilTruckBed)([&](FRHICommandListImmediate& RHICmdList)
	{
		FSoilMpmSolver Solver;
		{
			FRDGBuilder GraphBuilder(RHICmdList);
			Solver.Initialize(GraphBuilder, Settings, Drop);
			GraphBuilder.Execute();
		}
		const uint32 Bytes = Solver.GetNumParticles() * sizeof(FSoilParticle);
		FRHIGPUBufferReadback TotalsBack(TEXT("VizDig.SoilTotals")), ParticlesBack(TEXT("VizDig.SoilReadback"));
		for (int32 Frame = 0; Frame < NumFrames; ++Frame)
		{
			FRDGBuilder GraphBuilder(RHICmdList);
			Solver.AddSteps(GraphBuilder, Steps, FrameSeconds / Steps, Shells);
			if (Frame == NumFrames - 1)
			{
				AddEnqueueCopyPass(GraphBuilder, &TotalsBack, GraphBuilder.RegisterExternalBuffer(Solver.GetBucketTotals()), sizeof(Totals));
				AddEnqueueCopyPass(GraphBuilder, &ParticlesBack, GraphBuilder.RegisterExternalBuffer(Solver.GetParticles()), Bytes);
			}
			GraphBuilder.Execute();
			if (Frame % 8 == 7 || Frame == NumFrames - 1)
			{
				RHICmdList.SubmitAndBlockUntilGPUIdle();
			}
		}
		FMemory::Memcpy(Totals, TotalsBack.Lock(sizeof(Totals)), sizeof(Totals));
		TotalsBack.Unlock();
		After.SetNumUninitialized(Solver.GetNumParticles());
		FMemory::Memcpy(After.GetData(), ParticlesBack.Lock(Bytes), Bytes);
		ParticlesBack.Unlock();
	});
	FlushRenderingCommands();

	const double DroppedKg = Drop.Num() * Settings.ParticleMassKg();
	const double BedKg = Totals[1].CavityParticles(Steps) * Settings.ParticleMassKg();
	const double BucketKg = Totals[0].CavityParticles(Steps) * Settings.ParticleMassKg();
	const double ForceN = -Totals[1].Force(Settings, FrameSeconds).Z;
	const double WeightN = DroppedKg * Settings.GravityMS2;
	int32 NumOutside = 0, NumBad = 0;
	double Highest = 0.0;
	for (const FSoilParticle& P : After)
	{
		NumBad += P.Position.ContainsNaN() || P.Velocity.ContainsNaN() ? 1 : 0;
		NumOutside += Shells[1].Shape.Contains(Shells[1].End.InverseTransformPosition(FVector(P.Position))) ? 0 : 1;
		Highest = FMath::Max(Highest, double(P.Position.Z) - (Center.Z - 0.53));
	}
	AddInfo(FString::Printf(TEXT("SOIL truck bed_m3=%.1f dropped_kg=%.0f in_bed_kg=%.0f outside=%d weight_n=%.0f force_n=%.0f highest_m=%.2f bad=%d"),
		Shells[1].Shape.VolumeM3, DroppedKg, BedKg, NumOutside, WeightN, ForceN, Highest, NumBad));
	TestEqual(TEXT("Invalid particles"), NumBad, 0);
	TestEqual(TEXT("Particles outside the bed"), NumOutside, 0);
	TestNearlyEqual(TEXT("Bed weighs all the soil"), BedKg, DroppedKg, 0.01 * DroppedKg);
	TestNearlyEqual(TEXT("Force on the bed matches the weight"), ForceN, WeightN, 0.05 * WeightN);
	TestEqual(TEXT("Empty bucket reads empty"), BucketKg, 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilHoldTest, "VizDig.Soil.FullBucketHoldsStill", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilHoldTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	FSoilMpmSettings Settings;
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(4.8, 4, 5.6);
	constexpr int32 NumFrames = 600;
	const int32 Steps = FMath::CeilToInt(FrameSeconds / Settings.MaxTimeStep());
	// The mouth level, then tipped 14 degrees toward the lip. Both are well below the slope at which this soil slides.
	for (const double Pitch : { -57.0, -43.0 })
	{
		FSoilBucketMotion Bucket;
		Bucket.Shape = FSoilBucketShape::Excavator();
		Bucket.WallM = 1.25f * SiteCell();
		Bucket.Start = Bucket.End = FTransform(FRotator(Pitch, 0, 0), FVector(2.4, 2.0, 3.0));
		const TArray<FSoilParticle> Fill = MakeBlock(Settings, FVector3f(1.0f, 1.0f, 1.5f), FVector3f(3.0f, 2.0f, 3.0f)).FilterByPredicate([&](const FSoilParticle& P)
		{
			return Bucket.Shape.Contains(Bucket.End.InverseTransformPosition(FVector(P.Position)), -0.02);
		});
		FSoilBucketTotals Totals;
		ENQUEUE_RENDER_COMMAND(VizDigSoilHold)([&](FRHICommandListImmediate& RHICmdList)
		{
			FSoilMpmSolver Solver;
			{
				FRDGBuilder GraphBuilder(RHICmdList);
				Solver.Initialize(GraphBuilder, Settings, Fill);
				GraphBuilder.Execute();
			}
			FRHIGPUBufferReadback Readback(TEXT("VizDig.SoilTotals"));
			for (int32 Frame = 0; Frame < NumFrames; ++Frame)
			{
				FRDGBuilder GraphBuilder(RHICmdList);
				Solver.AddSteps(GraphBuilder, Steps, FrameSeconds / Steps, MakeArrayView(&Bucket, 1));
				if (Frame == NumFrames - 1)
				{
					AddEnqueueCopyPass(GraphBuilder, &Readback, GraphBuilder.RegisterExternalBuffer(Solver.GetBucketTotals()), sizeof(Totals));
				}
				GraphBuilder.Execute();
				if (Frame % 8 == 7)
				{
					RHICmdList.SubmitAndBlockUntilGPUIdle();
				}
			}
			FMemory::Memcpy(&Totals, Readback.Lock(sizeof(Totals)), sizeof(Totals));
			Readback.Unlock();
		});
		FlushRenderingCommands();
		const double StartKg = Fill.Num() * Settings.ParticleMassKg();
		const double EndKg = Totals.CavityParticles(Steps) * Settings.ParticleMassKg();
		AddInfo(FString::Printf(TEXT("SOIL hold pitch=%.0f start_kg=%.0f after_10s_kg=%.0f"), Pitch, StartKg, EndKg));
		TestTrue(TEXT("A full bucket held still loses less than 0.5% in 10 s"), EndKg > 0.995 * StartKg);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilHeapedBucketTest, "VizDig.Soil.HeapedBucketStopsSpilling", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilHeapedBucketTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// Loose dirt as in the scene, poured into the bucket until it runs over. What stays has to come to rest.
	FSoilMpmSettings Settings = SiteSoil();
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(5.6, 4.8, 6.4);
	Settings.CompactPa = 10000.f;
	const FVector Middle(2.8, 2.4, 3.4);
	const float Stretch = FMath::Pow(Settings.SwellFactor, 1.f / 3.f);
	for (const double Pitch : { -57.0, -43.0 })
	{
		FSoilBucketMotion Bucket;
		Bucket.Shape = FSoilBucketShape::Excavator();
		Bucket.WallM = 1.25f * SiteCell();
		Bucket.Start = Bucket.End = FTransform(FRotator(Pitch, 0, 0), Middle);
		TArray<FSoilParticle> Drop;
		for (FSoilParticle P : MakeBlock(Settings, FVector3f(1.0f, 1.0f, 1.0f), FVector3f(3.6f, 2.8f, 4.0f)))
		{
			P.Position = FVector3f(Middle) + (P.Position - FVector3f(Middle)) * Stretch;
			P.Shear = FVector4f(0, 0, 0, 4096.f + float(FMath::Loge(Settings.SwellFactor)));
			const FVector L = Bucket.End.InverseTransformPosition(FVector(P.Position));
			bool bBetween = P.Position.Z < 4.7f;
			for (const FVector4f& W : Bucket.Shape.Walls)
			{
				bBetween &= W.X * L.X + W.Y * L.Y + W.Z * L.Z - W.W < -0.02;
			}
			if (bBetween)
			{
				Drop.Add(P);
			}
		}
		constexpr int32 NumFrames = 1500;
		const FRun Run = Simulate(Settings, Drop, NumFrames, 0, [&](int32) { return Bucket; });
		const auto Kg = [&](int32 Second) { return Run.Totals[FMath::Min(60 * Second, NumFrames - 1)].CavityParticles(Run.StepsPerFrame) * Settings.ParticleMassKg(); };
		FString Line;
		for (int32 S = 1; S <= NumFrames / 60; S += 2)
		{
			Line += FString::Printf(TEXT(" %.0f"), Kg(S));
		}
		AddInfo(FString::Printf(TEXT("SOIL heaped pitch=%.0f dropped_kg=%.0f level_kg=%.0f in_bucket_kg:%s"), Pitch, Drop.Num() * Settings.ParticleMassKg(), Bucket.Shape.VolumeM3 * Settings.DensityKgM3 / Settings.SwellFactor, *Line));
		TestTrue(TEXT("The heap comes to rest"), Kg(10) - Kg(25) < 0.01 * Kg(10));
		TestTrue(TEXT("It holds a heap"), Kg(25) > Bucket.Shape.VolumeM3 * Settings.DensityKgM3 / Settings.SwellFactor);
	}
	return true;
}

void VizDigSoilTests::RunDig(FAutomationTestBase& Test, const FDig& Dig)
{
	const FSoilMpmSettings& Settings = Dig.Settings;
	const TArray<FSoilParticle>& Bench = Dig.Bench;
	const double HoldStart = Dig.HoldStart, HoldEnd = Dig.HoldEnd, DigEnd = Dig.Path.Last().Time;
	const double FullKg = Dig.Shape.VolumeM3 * Settings.DensityKgM3;
	const double CentreY = Settings.bHasPit ? 0.5 * (Settings.PitMinM.Y + Settings.PitMaxM.Y) : 0.5 * Settings.GridSize.Y * Settings.CellSizeM;
	const int32 NumFrames = FMath::RoundToInt(DigEnd / FrameSeconds);
	const int32 HoldFirst = FMath::RoundToInt(HoldStart / FrameSeconds);
	const int32 HoldLast = FMath::RoundToInt(HoldEnd / FrameSeconds) - 1;
	const int32 Steps = FMath::CeilToInt(FrameSeconds / Settings.MaxTimeStep());
	// -SoilDump writes particle positions every fourth frame for a debug video.
	const bool bDump = FParse::Param(FCommandLine::Get(), TEXT("SoilDump"));
	const FString DumpDir = FPaths::ProjectSavedDir() / TEXT("SoilDump");

	TArray<FSoilBucketTotals> Totals;
	Totals.SetNumZeroed(NumFrames);
	TArray<FSoilParticle> AtHold, AtEnd;
	FSoilHeightfield Before, Holding;
	double Seconds = 0.0;
	ENQUEUE_RENDER_COMMAND(VizDigSoilDig)([&](FRHICommandListImmediate& RHICmdList)
	{
		FSoilMpmSolver Solver;
		{
			FRDGBuilder GraphBuilder(RHICmdList);
			Solver.Initialize(GraphBuilder, Settings, Bench);
			GraphBuilder.Execute();
		}
		const auto ReadParticles = [&](TArray<FSoilParticle>& Out)
		{
			const uint32 Bytes = Solver.GetNumParticles() * sizeof(FSoilParticle);
			FRHIGPUBufferReadback Readback(TEXT("VizDig.SoilReadback"));
			FRDGBuilder GraphBuilder(RHICmdList);
			AddEnqueueCopyPass(GraphBuilder, &Readback, GraphBuilder.RegisterExternalBuffer(Solver.GetParticles()), Bytes);
			GraphBuilder.Execute();
			RHICmdList.SubmitAndBlockUntilGPUIdle();
			Out.SetNumUninitialized(Solver.GetNumParticles());
			FMemory::Memcpy(Out.GetData(), Readback.Lock(Bytes), Bytes);
			Readback.Unlock();
		};
		const auto ReadSurface = [&](FSoilHeightfield& Out)
		{
			const int32 Num = Settings.SurfaceCount();
			FRHIGPUBufferReadback Readback(TEXT("VizDig.SoilSurface"));
			FRDGBuilder GraphBuilder(RHICmdList);
			AddEnqueueCopyPass(GraphBuilder, &Readback, GraphBuilder.RegisterExternalBuffer(Solver.GetSurface()), Num * sizeof(uint32));
			GraphBuilder.Execute();
			RHICmdList.SubmitAndBlockUntilGPUIdle();
			FSoilMpmSolver::ReadSurface(Settings, MakeArrayView(static_cast<const uint32*>(Readback.Lock(Num * sizeof(uint32))), Num), Out);
			Readback.Unlock();
		};
		TArray<TUniquePtr<FRHIGPUBufferReadback>> Readbacks;
		RHICmdList.SubmitAndBlockUntilGPUIdle();
		for (int32 Frame = 0; Frame < NumFrames; ++Frame)
		{
			const double FrameStart = FPlatformTime::Seconds();
			FSoilBucketMotion Bucket;
			Bucket.Shape = Dig.Shape;
			Bucket.WallM = 1.25f * Settings.CellSizeM;
			Bucket.Start = BucketPose(Dig.Path, Frame * FrameSeconds, CentreY);
			Bucket.End = BucketPose(Dig.Path, (Frame + 1) * FrameSeconds, CentreY);
			Readbacks.Add(MakeUnique<FRHIGPUBufferReadback>(TEXT("VizDig.SoilTotals")));
			{
				FRDGBuilder GraphBuilder(RHICmdList);
				Solver.AddSteps(GraphBuilder, Steps, FrameSeconds / Steps, MakeArrayView(&Bucket, 1), Settings.bHasPit && (Frame == 0 || Frame == HoldLast));
				AddEnqueueCopyPass(GraphBuilder, Readbacks.Last().Get(), GraphBuilder.RegisterExternalBuffer(Solver.GetBucketTotals()), sizeof(FSoilBucketTotals));
				GraphBuilder.Execute();
			}
			if (Frame % 4 == 3)
			{
				RHICmdList.SubmitAndBlockUntilGPUIdle();
			}
			Seconds += FPlatformTime::Seconds() - FrameStart;
			if (Settings.bHasPit && (Frame == 0 || Frame == HoldLast))
			{
				ReadSurface(Frame == 0 ? Before : Holding);
			}
			if (Frame == HoldLast)
			{
				ReadParticles(AtHold);
			}
			if (bDump && Frame % 4 == 3)
			{
				TArray<FSoilParticle> Now;
				ReadParticles(Now);
				TArray<FVector3f> Positions;
				Positions.Reserve(Now.Num());
				for (const FSoilParticle& P : Now)
				{
					Positions.Add(P.Position);
				}
				FFileHelper::SaveArrayToFile(TArrayView<const uint8>(reinterpret_cast<const uint8*>(Positions.GetData()), Positions.Num() * sizeof(FVector3f)),
					*(DumpDir / FString::Printf(TEXT("f%04d.bin"), Frame / 4)));
			}
		}
		ReadParticles(AtEnd);
		for (int32 Frame = 0; Frame < NumFrames; ++Frame)
		{
			FMemory::Memcpy(&Totals[Frame], Readbacks[Frame]->Lock(sizeof(FSoilBucketTotals)), sizeof(FSoilBucketTotals));
			Readbacks[Frame]->Unlock();
		}
	});
	FlushRenderingCommands();

	const double Mass = Settings.ParticleMassKg();
	int32 MostAwake = 0;
	for (const FSoilBucketTotals& Frame : Totals)
	{
		MostAwake = FMath::Max(MostAwake, Frame.NumAwake());
	}
	Test.AddInfo(FString::Printf(TEXT("SOIL %s most_awake=%d of %d, awake_at_hold=%d, awake_at_end=%d"), Dig.Name, MostAwake, Bench.Num(), Totals[HoldLast].NumAwake(), Totals.Last().NumAwake()));
	const auto PayloadKg = [&](int32 Frame) { return Totals[Frame].CavityParticles(Steps) * Mass; };
	const auto Force = [&](int32 Frame) { return Totals[Frame].Force(Settings, FrameSeconds); };

	double PeakDrag = 0.0;
	for (int32 Frame = FMath::RoundToInt(Dig.DragStart / FrameSeconds); Frame < FMath::RoundToInt(Dig.DragEnd / FrameSeconds); ++Frame)
	{
		PeakDrag = FMath::Max(PeakDrag, FMath::Abs(Force(Frame).X));
	}
	double Mean = 0.0, Square = 0.0;
	const int32 HoldFrames = HoldLast - HoldFirst + 1;
	for (int32 Frame = HoldFirst; Frame <= HoldLast; ++Frame)
	{
		const double Down = -Force(Frame).Z;
		Mean += Down / HoldFrames;
		Square += Down * Down / HoldFrames;
	}
	const double Noise = FMath::Sqrt(FMath::Max(0.0, Square - Mean * Mean));

	// Everything still in the air at the end of the hold is carried by the bucket.
	const FTransform HoldPose = BucketPose(Dig.Path, HoldEnd, CentreY);
	const double BucketBottom = Dig.CarriedAboveM;
	double CarriedKg = 0.0, FallingKg = 0.0;
	int32 NumBad = 0, NumInGround = 0;
	for (const FSoilParticle& P : AtHold)
	{
		CarriedKg += P.Position.Z >= BucketBottom ? Mass : 0.0;
		FallingKg += P.Position.Z < BucketBottom && P.Velocity.Z < -0.5f ? Mass : 0.0;
		NumBad += P.Position.ContainsNaN() || P.Velocity.ContainsNaN() ? 1 : 0;
	}
	for (const FSoilParticle& P : AtEnd)
	{
		NumBad += P.Position.ContainsNaN() || P.Velocity.ContainsNaN() ? 1 : 0;
		if (Settings.bHasPit)
		{
			const bool bInPit = P.Position.X > Settings.PitMinM.X - 0.01f && P.Position.X < Settings.PitMaxM.X + 0.01f && P.Position.Y > Settings.PitMinM.Y - 0.01f && P.Position.Y < Settings.PitMaxM.Y + 0.01f;
			NumInGround += P.Position.Z < Settings.GroundM - 0.01f && !bInPit ? 1 : 0;
		}
	}
	// Densest 10% of cells inside the cavity, relative to undisturbed soil.
	TMap<FIntVector, int32> CavityCells;
	double BelowRimKg = 0.0;
	for (const FSoilParticle& P : AtHold)
	{
		const FVector L = HoldPose.InverseTransformPosition(FVector(P.Position));
		if (Dig.Shape.Contains(L))
		{
			BelowRimKg += Mass;
			++CavityCells.FindOrAdd(FIntVector(FMath::FloorToInt(L.X / Settings.CellSizeM), FMath::FloorToInt(L.Y / Settings.CellSizeM), FMath::FloorToInt(L.Z / Settings.CellSizeM)));
		}
	}
	TArray<int32> CellCounts;
	CavityCells.GenerateValueArray(CellCounts);
	CellCounts.Sort();
	const double DensePacking = CellCounts.Num() ? CellCounts[CellCounts.Num() * 9 / 10] / 8.0 : 0.0;
	const double Fill = BelowRimKg / FullKg;
	const double Lost = 1.0 - PayloadKg(HoldLast) / FMath::Max(PayloadKg(HoldFirst), 1e-6);
	const double WeightN = CarriedKg * Settings.GravityMS2;
	Test.AddInfo(FString::Printf(TEXT("SOIL %s bucket_m3=%.2f particles=%d payload_kg=%.0f fill=%.2f dense_packing=%.2f hold_loss=%.4f carried_kg=%.0f falling_kg=%.2f weight_n=%.0f force_n=%.0f noise_n=%.0f peak_drag_n=%.0f left_after_dump_kg=%.1f bad=%d in_ground=%d ms_per_frame=%.2f"),
		Dig.Name, Dig.Shape.VolumeM3, Bench.Num(), PayloadKg(HoldLast), Fill, DensePacking, Lost, CarriedKg, FallingKg, WeightN, Mean, Noise, PeakDrag, PayloadKg(NumFrames - 1), NumBad, NumInGround, 1000.0 * Seconds / NumFrames));

	if (Settings.bHasPit)
	{
		// The hole in the scanned surface should be the soil that left it: what is in the bucket, or lying on the ground around the pit.
		double Rms = 0.0, Hole = 0.0, Gone = 0.0;
		const double CellArea = FMath::Square(Before.CellSizeM);
		for (int32 I = 0; I < Before.HeightsM.Num(); ++I)
		{
			Rms += FMath::Square(100.0 * Before.HeightsM[I]) / Before.HeightsM.Num();
			Hole += (Before.HeightsM[I] - Holding.HeightsM[I]) * CellArea;
		}
		for (const FSoilParticle& P : AtHold)
		{
			const bool bOverPit = P.Position.X > Settings.PitMinM.X && P.Position.X < Settings.PitMaxM.X && P.Position.Y > Settings.PitMinM.Y && P.Position.Y < Settings.PitMaxM.Y;
			Gone += P.Position.Z >= BucketBottom || !bOverPit ? Mass / Settings.DensityKgM3 : 0.0;
		}
		Test.AddInfo(FString::Printf(TEXT("SOIL surface flat_rms_cm=%.2f hole_m3=%.3f soil_gone_m3=%.3f"), FMath::Sqrt(Rms), Hole, Gone));
		Test.TestTrue(TEXT("Untouched ground scans flat within 1 cm"), FMath::Sqrt(Rms) < 1.0);
		Test.TestNearlyEqual(TEXT("Scanned hole matches the soil removed"), Hole, Gone, 0.03 * Gone);
	}

	FString History;
	for (double T = HoldEnd - 4.0; T <= HoldEnd; T += 0.5)
	{
		History += FString::Printf(TEXT(" %.0f"), PayloadKg(FMath::Min(FMath::RoundToInt(T / FrameSeconds), HoldLast)));
	}
	Test.AddInfo(FString::Printf(TEXT("SOIL %s payload_kg every 0.5 s to the end of the hold:%s"), Dig.Name, *History));
	Test.TestEqual(TEXT("Invalid particles"), NumBad, 0);
	Test.TestEqual(TEXT("Particles inside solid ground"), NumInGround, 0);
	Test.TestTrue(TEXT("Bucket fills at least halfway"), Fill > 0.5);
	Test.TestTrue(TEXT("Soil in the bucket is not squeezed beyond 10%"), Fill < 1.1);
	Test.TestTrue(TEXT("The payload counts the heap too"), FMath::Abs(PayloadKg(HoldLast) - CarriedKg) < 0.05 * CarriedKg);
	Test.TestTrue(TEXT("Bucket keeps its load while held"), FMath::Abs(Lost) < 0.01);
	Test.TestTrue(TEXT("Force on the bucket matches the weight carried within 5%"), FMath::Abs(Mean - WeightN) < 0.05 * WeightN);
	Test.TestTrue(TEXT("Force is steady while held"), Noise < 0.05 * WeightN);
	Test.TestTrue(TEXT("Digging pushes back"), PeakDrag > 500.0);
	Test.TestTrue(TEXT("Bucket empties"), PayloadKg(NumFrames - 1) < 0.05 * PayloadKg(HoldLast));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilWobbleTest, "VizDig.Soil.GroundDoesNotWobble", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilWobbleTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// The bucket cuts for half a second and stops dead. Ground well away from it should hardly move, and settle at once.
	const auto Jab = [&](float Damping)
	{
		FSoilMpmSettings Settings = SiteSoil();
		Settings.CellSizeM = SiteCell();
		Settings.GridSize = GridFor(6.6, 5.1, 4.4);
		Settings.GroundDamping = Damping;
		SetPit(Settings, FVector2f(0.8f, 0.4f), FVector2f(5.8f, 4.6f), 1.8);
		Settings.bStartAsleep = true;
		const TArray<FSoilParticle> Bench = FillPit(Settings, Settings.GroundM);
		const FQuat Turn(FVector::YAxisVector, -FMath::DegreesToRadians(25.0));
		const FSoilTeeth Teeth = FSoilBucketShape::Excavator().Teeth;
		const FVector Tip = Turn.RotateVector(FVector(Teeth.Tip.X, 0.0, Teeth.Tip.Y - Teeth.TipHalf.Y));
		constexpr double Moving = 0.6, Speed = 1.0;
		const auto Pose = [&](double T)
		{
			const double Along = Speed * FMath::Min(T, Moving);
			return FTransform(Turn, FVector(4.4 - Along, 2.5, Settings.GroundM + 0.05 - 0.6 * Along) - Tip);
		};
		// Whole ground near the surface, 0.6 to 1.5 m ahead of where the teeth stop.
		TArray<int32> Spots;
		for (int32 I = 0; I < Bench.Num(); ++I)
		{
			const FVector3f& P = Bench[I].Position;
			const double Ahead = 3.8 - P.X;
			if (P.Z > Settings.GroundM - 0.2f && Ahead > 0.6 && Ahead < 1.5 && FMath::Abs(P.Y - 2.5) < 0.8)
			{
				Spots.Add(I);
			}
		}
		double Most = 0.0, Late[4] = {};
		constexpr int32 LateFrames[] = { 6, 15, 30, 60 };
		const int32 Stop = FMath::RoundToInt(Moving / FrameSeconds);
		const FRun Run = Simulate(Settings, Bench, Stop + 63, 0, [&](int32 Frame)
		{
			FSoilBucketMotion Bucket;
			Bucket.Shape = FSoilBucketShape::Excavator();
			Bucket.WallM = 1.25f * SiteCell();
			Bucket.Start = Pose(Frame * FrameSeconds);
			Bucket.End = Pose((Frame + 1) * FrameSeconds);
			return Bucket;
		}, [&](int32 Frame, const FSoilParticle* Now)
		{
			double Moved = 0.0, Shake = 0.0;
			for (const int32 I : Spots)
			{
				Moved += (Now[I].Position - Bench[I].Position).Size() / Spots.Num();
				Shake += Now[I].Velocity.SizeSquared() / Spots.Num();
			}
			Most = FMath::Max(Most, Moved);
			for (int32 I = 0; I < 4; ++I)
			{
				// Two snapshots, so one taken between swings doesn't hide the wobble.
				if (Frame - Stop == LateFrames[I] || Frame - Stop == LateFrames[I] - 3)
				{
					Late[I] = FMath::Max(Late[I], FMath::Sqrt(Shake));
				}
			}
		}, 3);
		int32 Awake = 0;
		double Peak = 0.0;
		for (const FSoilBucketTotals& Totals : Run.Totals)
		{
			Awake = FMath::Max(Awake, Totals.NumAwake());
			Peak = FMath::Max(Peak, Totals.Force(Settings, FrameSeconds).Size());
		}
		AddInfo(FString::Printf(TEXT("SOIL wobble damping=%.0f moved_mm=%.1f shake_mm_s after 0.1/0.25/0.5/1.0 s: %.1f %.1f %.1f %.1f most_awake=%d of %d peak_n=%.0f steps_per_frame=%d"),
			Damping, 1000.0 * Most, 1000.0 * Late[0], 1000.0 * Late[1], 1000.0 * Late[2], 1000.0 * Late[3], Awake, Bench.Num(), Peak, Run.StepsPerFrame));
		return TPair<double, double>(Most, Late[1]);
	};
	const TPair<double, double> Free = Jab(0.f), Damped = Jab(FSoilMpmSettings().GroundDamping);
	TestTrue(TEXT("Still a quarter second after the bucket stops, under 3 mm/s"), Damped.Value < 0.003);
	TestTrue(TEXT("The bucket moves ground half a meter away less than a millimeter"), Damped.Key < 0.001);
	TestTrue(TEXT("Damping is what stops it"), Free.Value > 5.0 * Damped.Value);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilTrackTest, "VizDig.Soil.TracksPackLooseDirt", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilTrackTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// One track drives across the pit, once over undisturbed ground and once over 30 cm of loose dirt.
	FSoilMpmSettings Settings = SiteSoil();
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(6.6, 5.1, 4.4);
	Settings.CompactPa = 10000.f;
	SetPit(Settings, FVector2f(0.8f, 0.4f), FVector2f(5.8f, 4.6f), 1.8);
	Settings.bStartAsleep = true;
	struct FRut { double DepthCm = 0, SwellBefore = 0, SwellAfter = 0, DraggedCm = 0, BesideCm = 0; };
	const auto Pass = [&](double LooseM, double SinkM)
	{
		const float Top = Settings.GroundM - float(LooseM / Settings.SwellFactor);
		TArray<FSoilParticle> Bench = FillPit(Settings, Settings.GroundM);
		if (LooseM > 0.0)
		{
			// What fills the layer once it has swelled. The rest of the block makes way.
			const float Bottom = Settings.GroundM - float(LooseM);
			Bench.RemoveAllSwap([&](const FSoilParticle& P) { return P.Position.Z > Bottom && P.Position.Z < Top; });
			for (FSoilParticle& P : Bench)
			{
				if (P.Position.Z > Bottom)
				{
					P.Position.Z = Settings.GroundM - (Settings.GroundM - P.Position.Z) * float(Settings.SwellFactor);
					P.Affine0 = P.Affine1 = P.Affine2 = FVector4f(0, 0, 0, 1);
					P.Shear = FVector4f(0, 0, 0, 4096.f + float(FMath::Loge(Settings.SwellFactor)));
				}
			}
		}
		constexpr double Speed = 1.3, From = -2.0, To = 8.6;
		const int32 NumFrames = FMath::RoundToInt((To - From) / Speed / FrameSeconds);
		const FRun Run = Simulate(Settings, Bench, NumFrames, 0, nullptr, nullptr, 1, [&](int32 Frame)
		{
			FSoilSolidMotion Track;
			Track.Size = FVector3f(1.9f, 0.5f, 0.52f);
			Track.BeltSpeed = float(Speed);
			Track.Start = FTransform(FVector(From + Speed * Frame * FrameSeconds, 2.5, Settings.GroundM + 0.5 - SinkM));
			Track.End = FTransform(FVector(From + Speed * (Frame + 1) * FrameSeconds, 2.5, Settings.GroundM + 0.5 - SinkM));
			return Track;
		});
		FRut Out;
		double Before[2] = {}, After[2] = {};
		int32 Num = 0;
		for (int32 I = 0; I < Bench.Num(); ++I)
		{
			const auto Add = [&](const FSoilParticle& P, double (&Sum)[2])
			{
				const double Side = FMath::Abs(P.Position.Y - 2.5);
				if (P.Position.X > 2.5f && P.Position.X < 4.5f && (Side < 0.3 || (Side > 1.2 && Side < 1.5)))
				{
					// Height in centimeters, by volume.
					Sum[Side < 0.3 ? 0 : 1] += 100.0 * FMath::Cube(double(Settings.CellSizeM)) / 8.0 * FMath::Exp(FMath::Frac(double(P.Shear.W))) / (2.0 * 0.6);
				}
			};
			Add(Bench[I], Before);
			Add(Run.Particles[I], After);
			const FVector3f& P = Bench[I].Position;
			if (P.X > 2.5f && P.X < 4.5f && FMath::Abs(P.Y - 2.5f) < 0.3f && P.Z > Settings.GroundM - 0.25f)
			{
				++Num;
				Out.SwellBefore += FMath::Exp(FMath::Frac(double(Bench[I].Shear.W)));
				Out.SwellAfter += FMath::Exp(FMath::Frac(double(Run.Particles[I].Shear.W)));
				Out.DraggedCm += 100.0 * (Run.Particles[I].Position.X - P.X);
			}
		}
		const auto Surface = [&](const TArray<FSoilParticle>& Grains)
		{
			TArray<float> Tops;
			Tops.Init(0.f, 20 * 6);
			for (const FSoilParticle& P : Grains)
			{
				const int32 X = FMath::FloorToInt32((P.Position.X - 2.5f) * 10.f), Y = FMath::FloorToInt32((P.Position.Y - 2.2f) * 10.f);
				if (X >= 0 && X < 20 && Y >= 0 && Y < 6)
				{
					Tops[Y * 20 + X] = FMath::Max(Tops[Y * 20 + X], P.Position.Z);
				}
			}
			double Mean = 0.0;
			for (const float Top : Tops) { Mean += 100.0 * Top / Tops.Num(); }
			return Mean;
		};
		Out.DepthCm = Surface(Bench) - Surface(Run.Particles);
		Out.BesideCm = Before[1] - After[1];
		Out.SwellBefore /= Num;
		Out.SwellAfter /= Num;
		Out.DraggedCm /= Num;
		AddInfo(FString::Printf(TEXT("SOIL track loose_cm=%.0f sunk_cm=%.1f rut_cm=%.1f beside_cm=%.1f swell=%.3f to %.3f dragged_cm=%.1f bad=%d"),
			100.0 * LooseM, 100.0 * SinkM, Out.DepthCm, Out.BesideCm, Out.SwellBefore, Out.SwellAfter, Out.DraggedCm, Measure(Settings, Run.Particles).NumBad));
		return Out;
	};
	// The machine keeps its tracks 1 cm clear here, so that the few millimeters firm ground gives don't count.
	const FRut Firm = Pass(0.0, -0.006), Loose = Pass(0.3, 0.04);
	TestTrue(TEXT("Firm ground hardly marks"), FMath::Abs(Firm.DepthCm) < 1.5);
	TestTrue(TEXT("Loose dirt keeps part of the rut"), Loose.DepthCm > 1.0 && Loose.DepthCm < 4.5);
	TestTrue(TEXT("Loose dirt is packed tighter"), Loose.SwellAfter < Loose.SwellBefore - 0.03);
	TestTrue(TEXT("The belt rolls over the dirt and doesn't plow it"), FMath::Abs(Loose.DraggedCm) < 5.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilTeethTest, "VizDig.Soil.TeethCutTheGround", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilTeethTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	FSoilMpmSettings Settings = SiteSoil();
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(6.6, 3.7, 3.6);
	SetPit(Settings, FVector2f(0.8f, 0.4f), FVector2f(5.8f, 3.2f), 0.7);
	Settings.bStartAsleep = true;
	const TArray<FSoilParticle> Bench = FillPit(Settings, Settings.GroundM);
	constexpr double MiddleY = 1.8, Lead = 0.6, Speed = 0.6, Travel = 1.5;

	struct FCut { double FirstN = 0, MeanN = 0, UpN = 0, Path = 0, Beside = 0, Below = 0, LeftM = 0; };
	const auto Cut = [&](const FSoilBucketShape& Shape, double Pitch, double TipDepth)
	{
		// Teeth point along -X, and turning this way drops them.
		const FQuat Turn(FVector::YAxisVector, -FMath::DegreesToRadians(Pitch));
		const FSoilTeeth Teeth = FSoilBucketShape::Excavator().Teeth;
		const FVector Tip = Turn.RotateVector(FVector(Teeth.Tip.X, 0.0, Teeth.Tip.Y - Teeth.TipHalf.Y));
		const auto Pose = [&](double T)
		{
			// Down through the surface at a slant, then level.
			const double Along = T * Speed;
			const double Down = FMath::Min(1.0, Along / Lead);
			return FTransform(Turn, FVector(4.6 - Along, MiddleY, Settings.GroundM + FMath::Lerp(0.05, -TipDepth, Down)) - Tip);
		};
		const int32 NumFrames = FMath::RoundToInt((Lead + Travel) / Speed / FrameSeconds);
		const FRun Run = Simulate(Settings, Bench, NumFrames, 0, [&](int32 Frame)
		{
			FSoilBucketMotion Bucket;
			Bucket.Shape = Shape;
			Bucket.WallM = 1.25f * SiteCell();
			Bucket.Start = Pose(Frame * FrameSeconds);
			Bucket.End = Pose((Frame + 1) * FrameSeconds);
			return Bucket;
		});
		FCut Out;
		const int32 First = NumFrames * 2 / 3;
		for (int32 Frame = First; Frame < NumFrames; ++Frame)
		{
			const FVector Force = Run.Totals[Frame].Force(Settings, FrameSeconds);
			Out.MeanN += Force.X / (NumFrames - First);
			Out.UpN += Force.Z / (NumFrames - First);
		}
		// The first 25 cm at full depth, before the bucket fills.
		const int32 Level = FMath::RoundToInt(Lead / Speed / FrameSeconds), Quarter = FMath::RoundToInt(0.25 / Speed / FrameSeconds);
		for (int32 Frame = Level; Frame < Level + Quarter; ++Frame)
		{
			Out.FirstN += Run.Totals[Frame].Force(Settings, FrameSeconds).X / Quarter;
		}
		// How broken soil is along the level part of the path: in the teeth's way, well beside them, and well below them.
		double Num[3] = {}, Broke[3] = {}, LeftM3 = 0.0;
		for (int32 I = 0; I < Bench.Num(); ++I)
		{
			const FVector3f& From = Bench[I].Position;
			const FVector Now(Run.Particles[I].Position);
			const double Depth = Settings.GroundM - From.Z, Side = FMath::Abs(From.Y - MiddleY);
			if (Now.X > 2.9 && Now.X < 3.6 && FMath::Abs(Now.Y - MiddleY) < 0.6 && !Shape.Contains(Pose(NumFrames * FrameSeconds).InverseTransformPosition(Now)))
			{
				LeftM3 += FMath::Cube(double(Settings.CellSizeM)) / 8.0 * FMath::Exp(FMath::Frac(double(Run.Particles[I].Shear.W)));
			}
			if (From.X < 2.7f || From.X > 3.7f)
			{
				continue;
			}
			const int32 Row = Depth > 0.03 && Depth < TipDepth - 0.03 && Side < 0.7 ? 0 : Depth < 0.2 && Side > 1.1 && Side < 1.3 ? 1 : Depth > TipDepth + 0.15 && Depth < TipDepth + 0.25 && Side < 0.6 ? 2 : 3;
			if (Row < 3)
			{
				Num[Row] += 1.0;
				Broke[Row] += FMath::Min(1.0, FMath::FloorToDouble(Run.Particles[I].Shear.W) / 4096.0);
			}
		}
		Out.Path = Broke[0] / FMath::Max(1.0, Num[0]);
		Out.Beside = Broke[1] / FMath::Max(1.0, Num[1]);
		Out.Below = Broke[2] / FMath::Max(1.0, Num[2]);
		// Height of what the bucket left behind, from ground level.
		Out.LeftM = LeftM3 / (0.7 * 1.2) - WholeCells(0.7);
		return Out;
	};
	const FSoilBucketShape With = FSoilBucketShape::Excavator();
	FSoilBucketShape Without = With;
	Without.Teeth = FSoilTeeth();
	// Tipped so the teeth are 12 cm down and the lip only just skims the ground.
	const FCut Rake = Cut(With, 17.0, 0.12), Bare = Cut(Without, 17.0, 0.12);
	AddInfo(FString::Printf(TEXT("SOIL teeth rake_n=%.0f up_n=%.0f broken_path=%.2f broken_beside=%.2f broken_below=%.2f no_teeth_n=%.0f no_teeth_broken=%.2f"),
		Rake.MeanN, Rake.UpN, Rake.Path, Rake.Beside, Rake.Below, Bare.MeanN, Bare.Path));
	TestTrue(TEXT("Teeth alone break the ground in their path"), Rake.Path > 0.8);
	TestTrue(TEXT("Ground beside and below them stays whole"), FMath::Max(Rake.Beside, Rake.Below) < 0.2);
	TestTrue(TEXT("Without teeth the same path hardly breaks it"), Bare.Path < 0.5 * Rake.Path);
	TestTrue(TEXT("Breaking ground takes force"), Rake.MeanN > 2.0 * FMath::Max(500.0, Bare.MeanN));

	// A full-width cut, against the textbook trial wedge for a flat blade: the slip angle that lets the soil go most easily.
	constexpr double Pitch = 25.0, CutDepth = 0.25, Width = 1.45;
	const FCut Deep = Cut(With, Pitch, CutDepth);
	const double Phi = FMath::DegreesToRadians(Settings.FrictionAngleDeg), Delta = FMath::Atan(0.4), Rakes = FMath::DegreesToRadians(Pitch);
	double Least = 1.0e12;
	for (double Slip = 0.2; Slip < 1.2; Slip += 0.005)
	{
		const double Weight = 0.5 * Settings.DensityKgM3 * Settings.GravityMS2 * CutDepth * CutDepth * (1.0 / FMath::Tan(Rakes) + 1.0 / FMath::Tan(Slip));
		const double Whole = Rakes + Delta + Slip + Phi;
		if (FMath::Sin(Whole) > 0.05)
		{
			Least = FMath::Min(Least, (Weight * FMath::Sin(Slip + Phi) + Settings.CohesionPa * CutDepth / FMath::Sin(Slip) * FMath::Cos(Phi)) / FMath::Sin(Whole));
		}
	}
	const double Textbook = Least * FMath::Sin(Rakes + Delta) * Width;
	AddInfo(FString::Printf(TEXT("SOIL teeth deep_cut_first_n=%.0f then_n=%.0f up_n=%.0f wedge_n=%.0f"), Deep.FirstN, Deep.MeanN, Deep.UpN, Textbook));

	// How far below its lowest point a grading pass really leaves the ground.
	for (const double Depth : { 0.08, 0.15 })
	{
		const FCut Pass = Cut(With, 8.0, Depth), Blunt = Cut(Without, 8.0, Depth);
		AddInfo(FString::Printf(TEXT("SOIL teeth grade pass_cm=%.0f left_cm=%.1f without_teeth_cm=%.1f force_n=%.0f up_n=%.0f"), 100.0 * Depth, 100.0 * Pass.LeftM, 100.0 * Blunt.LeftM, Pass.MeanN, Pass.UpN));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilTeethGapTest, "VizDig.Soil.DirtFallsBetweenTeeth", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilTeethGapTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// Loose dirt poured over the lip and teeth of a bucket held still. Ahead of the lip there is steel only where the teeth are,
	// so what lands between them has to fall through.
	// Counted from one cell past the lip, since the grid can't place an edge closer than that.
	FSoilMpmSettings Settings = SiteSoil();
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(5.6, 4.8, 6.4);
	Settings.CompactPa = 10000.f;
	const FSoilBucketShape Shape = FSoilBucketShape::Excavator();
	const FSoilTeeth& Teeth = Shape.Teeth;
	const float LipX = (411.f - FSoilBucketShape::ExcavatorOriginCm().X) / 100.f;
	for (const double Pitch : { 0.0, -20.0, -43.0, -57.0 })
	{
		FSoilBucketMotion Bucket;
		Bucket.Shape = Shape;
		Bucket.WallM = 1.25f * SiteCell();
		Bucket.Start = Bucket.End = FTransform(FRotator(Pitch, 0, 0), FVector(2.8, 2.4, 3.4));
		// Above the row of teeth and the front of the floor, 50 cm deep.
		const FVector Over = Bucket.End.TransformPosition(FVector(LipX - 0.05, 0.0, Teeth.Shoulder.Y));
		TArray<FSoilParticle> Drop;
		for (FSoilParticle P : MakeBlock(Settings, FVector3f(float(Over.X) - 0.45f, float(Over.Y) - 0.7f, float(Over.Z) + 0.1f), FVector3f(0.9f, 1.4f, 0.8f)))
		{
			const FVector L = Bucket.End.InverseTransformPosition(FVector(P.Position));
			if (L.Z > Teeth.Shoulder.Y + 0.12 && L.X < LipX + 0.4)
			{
				P.Shear = FVector4f(0, 0, 0, 4096.f + float(FMath::Loge(Settings.SwellFactor)));
				Drop.Add(P);
			}
		}
		const FRun Run = Simulate(Settings, Drop, 300, 0, [&](int32) { return Bucket; });
		int32 Hanging = 0, OnTeeth = 0, Still = 0, Inside = 0;
		for (const FSoilParticle& P : Run.Particles)
		{
			const FVector L = Bucket.End.InverseTransformPosition(FVector(P.Position));
			Inside += Shape.Contains(L) ? 1 : 0;
			if (L.X > LipX - SiteCell() || L.X < Teeth.Tip.X || FMath::Abs(L.Y) > 0.645 || L.Z < Teeth.Tip.Y - 0.05 || L.Z > Teeth.Shoulder.Y + 0.4)
			{
				continue;
			}
			double Side = 1.0;
			for (const float Y : Teeth.Y) { Side = FMath::Min(Side, FMath::Abs(L.Y - Y)); }
			const bool bGap = Side > Teeth.ShoulderHalf.X + 0.02;
			(bGap ? Hanging : OnTeeth) += 1;
			Still += bGap && P.Velocity.Size() < 0.1f ? 1 : 0;
		}
		AddInfo(FString::Printf(TEXT("SOIL gaps pitch=%.0f dropped_kg=%.0f in_bucket_kg=%.0f between_teeth_kg=%.1f of_it_still_kg=%.1f on_teeth_kg=%.1f"),
			Pitch, Drop.Num() * Settings.ParticleMassKg(), Inside * Settings.ParticleMassKg(), Hanging * Settings.ParticleMassKg(), Still * Settings.ParticleMassKg(), OnTeeth * Settings.ParticleMassKg()));
		TestTrue(TEXT("Dirt doesn't hang between the teeth"), Hanging * Settings.ParticleMassKg() < 2.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilTrenchTest, "VizDig.Soil.TrenchWallsStand", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilTrenchTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// A trench in clay this strong stands with straight sides, however long the bucket works in it. The bucket never touches a side here.
	FSoilMpmSettings Settings = SiteSoil();
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(7.5, 5.4, 4.8);
	SetPit(Settings, FVector2f(0.6f, 0.45f), FVector2f(6.9f, 4.95f), 1.95);
	Settings.bStartAsleep = true;
	const double Floor = Settings.GroundM - WholeCells(1.15), Middle = WholeCells(2.7);
	const TArray<FSoilParticle> Whole = FillPit(Settings, Settings.GroundM);
	const FSoilTeeth Teeth = FSoilBucketShape::Excavator().Teeth;
	const TCHAR* Names[] = { TEXT("hovering"), TEXT("jabbing the floor"), TEXT("stirring loose dirt") };
	for (int32 Case = 0; Case < 3; ++Case)
	{
		constexpr double Half = 1.05;
		const FBox2D Trench(FVector2D(WholeCells(1.8), Middle - Half), FVector2D(WholeCells(5.7), Middle + Half));
		TArray<FSoilParticle> Ground = Whole;
		Ground.RemoveAll([&](const FSoilParticle& P) { return Trench.IsInside(FVector2D(P.Position.X, P.Position.Y)) && P.Position.Z > Floor; });
		const int32 NumWhole = Ground.Num();
		if (Case == 2)
		{
			// 45 cm of dirt already dug.
			for (const FSoilParticle& P : Whole)
			{
				if (Trench.IsInside(FVector2D(P.Position.X, P.Position.Y)) && P.Position.Z > Floor && P.Position.Z < Floor + 0.45)
				{
					Ground.Add(P);
					Ground.Last().Shear = FVector4f(0, 0, 0, 4096.f + float(FMath::Loge(Settings.SwellFactor)));
				}
			}
		}
		const FQuat Turn(FVector::YAxisVector, -FMath::DegreesToRadians(15.0));
		const FVector Tip = Turn.RotateVector(FVector(Teeth.Tip.X, 0.0, Teeth.Tip.Y - Teeth.TipHalf.Y));
		// Up and down once a second at up to 0.8 m/s, or back and forth along the floor every three.
		const auto Pose = [&](double T)
		{
			if (Case == 2) { return FTransform(Turn, FVector(2.75 + 0.55 * FMath::Cos(UE_DOUBLE_TWO_PI * T / 3.0), Middle, Floor + 0.1) - Tip); }
			return FTransform(Turn, FVector(2.8, Middle, Floor + (Case == 0 ? 0.45 : 0.12) + 0.13 * FMath::Cos(UE_DOUBLE_TWO_PI * T) + (Case == 1 ? -0.09 : 0.0)) - Tip);
		};
		constexpr int32 Frames = 481, Every = 480;
		FString Text;
		double Sunk = 0.0;
		Simulate(Settings, Ground, Frames, 0, [&](int32 Frame)
		{
			FSoilBucketMotion Bucket;
			Bucket.Shape = FSoilBucketShape::Excavator();
			Bucket.WallM = 1.25f * SiteCell();
			Bucket.Start = Pose(Frame * FrameSeconds);
			Bucket.End = Pose((Frame + 1) * FrameSeconds);
			return Bucket;
		}, [&](int32 Frame, const FSoilParticle* Now)
		{
			// Ground beside the trench, by distance from it: how far it moved, how much of its bond it lost, and how fast it moves.
			double Moved[4] = {}, Lost[4] = {}, Fast[4] = {};
			int32 Num[4] = {};
			for (int32 I = 0; I < NumWhole; ++I)
			{
				const double Away = FMath::Sqrt(Trench.ComputeSquaredDistanceToPoint(FVector2D(Ground[I].Position.X, Ground[I].Position.Y)));
				if (Away > 0.0 && Away < 0.6 && Ground[I].Position.Z > Floor)
				{
					const int32 Bin = int32(Away / 0.15);
					Moved[Bin] += (Now[I].Position - Ground[I].Position).Size();
					Lost[Bin] += FMath::FloorToDouble(Now[I].Shear.W) / 4096.0;
					Fast[Bin] += Now[I].Velocity.Size();
					++Num[Bin];
				}
			}
			Text += FString::Printf(TEXT(" | %ds moved_mm"), int32(Frame / 60.0 + 0.5));
			for (int32 B = 0; B < 4; ++B) { Text += FString::Printf(TEXT(" %.1f"), 1000.0 * Moved[B] / Num[B]); }
			Text += TEXT(" broken%");
			for (int32 B = 0; B < 4; ++B) { Text += FString::Printf(TEXT(" %.1f"), 100.0 * Lost[B] / Num[B]); }
			Text += FString::Printf(TEXT(" mm/s %.1f"), 1000.0 * Fast[0] / Num[0]);
			Sunk = 1000.0 * Moved[0] / Num[0];
		}, Every);
		AddInfo(FString::Printf(TEXT("SOIL trench %s%s"), Names[Case], *Text));
		TestTrue(FString::Printf(TEXT("The sides stand with the bucket %s, moving less than 10 mm"), Names[Case]), Sunk < 10.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilBankTest, "VizDig.Soil.BankStandsLooseSlumps", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilBankTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// The pit's soil, as a freestanding block 1 m tall. Undisturbed it should stand, and broken up it should slump and take up more space.
	FSoilMpmSettings Settings = SiteSoil();
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(6.4, 6.4, 3.2);
	const float Tall = WholeCells(1.0);
	TArray<FSoilParticle> Block = MakeBlock(Settings, FVector3f(WholeCells(1.6), WholeCells(1.6), Tall));
	SettleUnderWeight(Settings, FSoilMpmSolver::Border * Settings.CellSizeM + Tall, Block);
	double Highest[4] = {}, Swell[4] = {}, Angle[4] = {}, Packing[4] = {};
	for (int32 Case = 0; Case < 4; ++Case)
	{
		// Undisturbed, the same soil already broken, broken soil dropped from 0.8 m, which pulls it apart, and the same drop without swell.
		Settings.SwellFactor = Case == 3 ? 1.f : SiteSoil().SwellFactor;
		TArray<FSoilParticle> Start = Block;
		for (FSoilParticle& P : Start)
		{
			P.Shear.W = Case > 0 ? 4096.f : 0.f;
			P.Position.Z += Case >= 2 ? 0.8f : 0.f;
		}
		const FRun Run = Simulate(Settings, Start, 240, 0);
		const FPile Pile = Measure(Settings, Run.Particles);
		Highest[Case] = Pile.PeakM;
		Angle[Case] = Pile.AngleDeg;
		Packing[Case] = Pile.MeanPacking;
		for (const FSoilParticle& P : Run.Particles)
		{
			Swell[Case] += FMath::Exp(FMath::Frac(P.Shear.W)) / Run.Particles.Num();
		}
		TestEqual(TEXT("Invalid particles"), Pile.NumBad, 0);
		AddInfo(FString::Printf(TEXT("SOIL bank case=%d peak_m=%.2f angle=%.1f swell=%.3f packing=%.2f speed=%.3f"), Case, Pile.PeakM, Pile.AngleDeg, Swell[Case], Pile.MeanPacking, Pile.MeanSpeed));
	}
	TestTrue(TEXT("Undisturbed soil stands"), Highest[0] > 0.93 * Tall);
	TestTrue(TEXT("Undisturbed soil doesn't swell by itself"), Swell[0] < 1.01);
	TestTrue(TEXT("Broken soil slumps to a natural slope"), Angle[1] > 15.0 && Angle[1] < 38.0);
	TestTrue(TEXT("Tumbled soil takes up more space, up to the swell factor"), Swell[2] > 1.1 && Swell[2] < 1.24);
	TestTrue(TEXT("Swollen soil really takes up the extra space"), Packing[3] / Packing[2] > 1.1 && Packing[3] / Packing[2] < 1.35);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilSlideTest, "VizDig.Soil.DirtSlidesOffSteel", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilSlideTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// A 30 cm layer of loose dirt on the floor of a long steel box, tilted with its open end down. A block on a slope speeds up by
	// g (sin - friction cos), and stays put below the angle where that is zero.
	FSoilMpmSettings Settings = SiteSoil();
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(10, 3.2, 7.2);
	const FVector Middle(4.5, 1.6, 4.2);
	for (const double Tilt : { 10.0, 20.0, 30.0, 40.0, 50.0 })
	{
		FSoilBucketMotion Tray;
		Tray.Shape = FSoilBucketShape::Box(FVector3f(1.6f, 0.7f, 0.5f));
		Tray.WallM = 1.25f * SiteCell();
		Tray.Start = Tray.End = FTransform(FQuat(FVector::YAxisVector, FMath::DegreesToRadians(Tilt)), Middle);
		TArray<FSoilParticle> Slab;
		TArray<double> From;
		for (FSoilParticle P : MakeBlock(Settings, FVector3f(-1.5f, -0.7f, -0.5f), FVector3f(1.4f, 1.4f, 0.3f)))
		{
			P.Position = FVector3f(Tray.Start.TransformPosition(FVector(P.Position)));
			P.Shear.W = 4096.f;
			Slab.Add(P);
		}
		// Where the layer's middle is along the slope, each frame.
		TArray<double> Along;
		Simulate(Settings, Slab, 90, 0, [&](int32) { return Tray; }, [&](int32, const FSoilParticle* Now)
		{
			double Sum = 0.0;
			for (int32 I = 0; I < Slab.Num(); ++I) { Sum += Tray.Start.InverseTransformPosition(FVector(Now[I].Position)).X / Slab.Num(); }
			Along.Add(Sum);
		});
		// Speeding up between 0.4 and 0.7 s: after the last of it has let go, since soil nearly at rest is held still, and before the front
		// reaches the edge.
		const auto Speed = [&](int32 Frame) { return (Along[Frame + 2] - Along[Frame - 2]) / (4.0 * FrameSeconds); };
		const double Gains = (Speed(42) - Speed(24)) / (18.0 * FrameSeconds);
		const double Slope = FMath::DegreesToRadians(Tilt);
		const double Expected = FMath::Max(0.0, Settings.GravityMS2 * (FMath::Sin(Slope) - Tray.Friction * FMath::Cos(Slope)));
		AddInfo(FString::Printf(TEXT("SOIL slide tilt=%.0f gains=%.2f expected=%.2f speed_at_0.6s=%.2f moved_1.4s_cm=%.1f"), Tilt, Gains, Expected, Speed(36), 100.0 * (Along[85] - Along[0])));
		TestTrue(TEXT("Dirt slides on steel as its friction says"), FMath::Abs(Gains - Expected) < 0.6);
	}

	// Lone grains dropped through the bucket and beside it, too far apart to touch. Each has to fall freely until it lands.
	FSoilBucketMotion Bucket;
	Bucket.Shape = FSoilBucketShape::Excavator();
	Bucket.WallM = 1.25f * SiteCell();
	Bucket.Start = Bucket.End = FTransform(FRotator(-57.0, 0, 0), FVector(4.5, 1.6, 3.0));
	TArray<FSoilParticle> Grains;
	for (double X = 3.0; X < 6.2; X += 0.35)
	for (double Y = 0.6; Y < 2.8; Y += 0.35)
	{
		FSoilParticle& P = Grains.AddDefaulted_GetRef();
		P.Position = FVector3f(X, Y, 4.6f);
		P.Shear.W = 4096.f;
	}
	TArray<FVector3f> Was;
	int32 Hung = 0, Seen = 0;
	double Highest = 0.0;
	const TArray<FSoilParticle> Landed = Simulate(Settings, Grains, 120, 0, [&](int32) { return Bucket; }, [&](int32 Frame, const FSoilParticle* Now)
	{
		for (int32 I = 0; I < Grains.Num(); ++I)
		{
			const FVector P(Now[I].Position);
			const FVector L = Bucket.Start.InverseTransformPosition(P);
			double Inside = -1e6;
			for (const FVector4f& W : Bucket.Shape.Walls) { Inside = FMath::Max(Inside, W.X * L.X + W.Y * L.Y + W.Z * L.Z - W.W); }
			const bool bNear = FMath::Abs(Inside) < 0.02 || (Inside > 0.0 && Inside < 0.16);
			if (Frame > 0 && !bNear && P.Z > 0.45)
			{
				++Seen;
				if (Now[I].Velocity.Z > Was[I].Z - 0.5 * 9.81 * FrameSeconds)
				{
					++Hung;
					Highest = FMath::Max(Highest, FMath::Abs(Inside));
					if (Hung % 40 == 1) { AddInfo(FString::Printf(TEXT("SOIL hung frame=%d from_steel_cm=%.1f z=%.2f speed=%.2f was=%.2f"), Frame, 100.0 * Inside, P.Z, Now[I].Velocity.Z, Was[I].Z)); }
				}
			}
		}
		Was.SetNum(Grains.Num());
		for (int32 I = 0; I < Grains.Num(); ++I) { Was[I] = Now[I].Velocity; }
	}).Particles;
	// Beside the bucket, everything has to lie on the floor.
	double Hover = 0.0, Outside = 0.0;
	const float Floor = FSoilMpmSolver::Border * Settings.CellSizeM;
	for (const FSoilParticle& P : Landed)
	{
		if (P.Position.Z < 1.5f) { Outside += 1.0; Hover = FMath::Max(Hover, double(P.Position.Z - Floor)); }
	}
	AddInfo(FString::Printf(TEXT("SOIL hover landed=%.0f of %d highest_cm=%.1f"), Outside, Grains.Num(), 100.0 * Hover));
	AddInfo(FString::Printf(TEXT("SOIL hung total=%d of %d furthest_from_steel_cm=%.1f"), Hung, Seen, 100.0 * Highest));
	TestTrue(TEXT("Grains in the air fall freely"), Hung < 0.02 * Seen);
	TestTrue(TEXT("Grains don't hover over the floor"), Hover < 0.01);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilColumnTest, "VizDig.Soil.ColumnsCollapseAsMeasured", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilColumnTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// Half a column between smooth walls on a rough floor, let go all at once. Dry soil has no size of its own, so lab columns scale up.
	// Rods: Nguyen, Bui and Fukagawa (arXiv 1512.05180), 48 collapses of aluminium rods with a friction angle of 21.9 degrees.
	// Sand: Lube et al. 2005 (Phys. Rev. E 72, 041301), as quoted by Dunatunga and Kamrin (arXiv 1411.5447).
	const float Cell = SiteCell(), WidthM = WholeCells(1.0);
	constexpr int32 Across = 4, Border = FSoilMpmSolver::Border;
	for (const bool bRods : { true, false })
	for (const float Ratio : { 0.5f, 1.f, 1.5f, 3.f, 4.f })
	{
		const double Runout = bRods ? (Ratio < 0.65f ? 3.25 * FMath::Pow(Ratio, 0.96) : Ratio < 1.5f ? 3.25 * FMath::Pow(Ratio, 0.96) : 3.8 * FMath::Pow(Ratio, 0.73))
			: Ratio < 1.8f ? 1.2 * Ratio : 1.9 * FMath::Pow(Ratio, 2.0 / 3.0);
		// Only the rods have a law for this.
		const double Height = !bRods ? 0.0 : Ratio <= 0.65f ? 1.0 : 1.0 / (1.42 * FMath::Pow(Ratio, 2.0 / 3.0));
		FSoilMpmSettings Settings;
		Settings.CellSizeM = Cell;
		Settings.GridSize = FIntVector(FMath::CeilToInt((WidthM * (1.0 + 1.5 * Runout)) / Cell) + 2 * Border, Across + 2 * Border + 1, FMath::CeilToInt(Ratio * WidthM / Cell) + 2 * Border + 2);
		Settings.FrictionAngleDeg = bRods ? 21.9f : 35.f;
		Settings.DensityKgM3 = bRods ? 2080.f : 1600.f;
		const float Edge = Border * Cell;
		TArray<FSoilParticle> Column = MakeBlock(Settings, FVector3f(Edge, Edge, Edge), FVector3f(WidthM, Across * Cell, Ratio * WidthM));
		SettleUnderWeight(Settings, Edge + Ratio * WidthM, Column);
		const FRun Run = Simulate(Settings, Column, FMath::CeilToInt((2.0 + 6.0 * FMath::Sqrt(Ratio * WidthM / 9.81)) / FrameSeconds), 0);
		// How deep the soil lies in each slice, by volume. The front ends where it gets thinner than one grain, and the last grain that still
		// touches another lies further out.
		TArray<double> Depth;
		Depth.SetNumZeroed(Settings.GridSize.X);
		double Speed = 0.0, Top = 0.0;
		for (const FSoilParticle& P : Run.Particles)
		{
			Depth[FMath::Clamp(FMath::FloorToInt(P.Position.X / Cell), 0, Settings.GridSize.X - 1)] += Cell / (8.0 * Across);
			Speed += P.Velocity.Size() / Run.Particles.Num();
			Top = FMath::Max(Top, double(P.Position.Z - Edge));
		}
		int32 Front = Border, Last = Border;
		while (Front < Depth.Num() && Depth[Front] >= 0.5 * Cell) { ++Front; }
		while (Last < Depth.Num() && Depth[Last] > 0.0) { ++Last; }
		const double Near = ((Front - Border) * Cell - WidthM) / WidthM, Far = ((Last - Border) * Cell - WidthM) / WidthM;
		AddInfo(FString::Printf(TEXT("SOIL column soil=%s a=%.1f runout=%.2f..%.2f measured=%.2f height=%.2f rods_measured=%.2f speed=%.3f ms_per_frame=%.2f"),
			bRods ? TEXT("rods") : TEXT("sand"), Ratio, Near, Far, Runout, Top / (Ratio * WidthM), Height, Speed, Run.MsPerFrame));
		TestTrue(TEXT("The column has come to rest"), Speed < 0.02);
		if (bRods)
		{
			TestTrue(TEXT("What is left standing is as tall as measured, within 15%"), FMath::Abs(Top / (Ratio * WidthM) / Height - 1.0) < 0.15);
		}
		else if (Ratio >= 1.f)
		{
			// Lower columns spread into a sheet thinner than a cell, which the grid can't follow. The rods, which slide further, show it most.
			TestTrue(TEXT("Sand runs out as far as measured, within 20%"), FMath::Abs(Far / Runout - 1.0) < 0.2);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilShownTest, "VizDig.Soil.AllVisibleDirtIsDrawn", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilShownTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// The trench's ground after a lot of digging: broken up and lying loose and rough, with the dirt from it spread out beside the pit.
	FSoilMpmSettings Settings = SiteSoil();
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(6.4, 8.2, 4.4);
	SetPit(Settings, FVector2f(0.4f, 0.4f), FVector2f(6.f, 4.8f), 2.0);
	// Meters of broken ground, and meters of dirt in the pile. The third pile is about 15 t and the last 30 t.
	const FVector2f Cases[] = { { 0.f, 0.f }, { 0.8f, 0.f }, { 0.8f, 0.6f }, { 1.6f, 1.2f } };
	for (const FVector2f& Case : Cases)
	{
		const float LooseM = Case.X;
		TArray<FSoilParticle> Ground = FillPit(Settings, Settings.GroundM - (LooseM > 0.f ? WholeCells(0.4) : 0.f));
		const float From = Settings.GroundM - WholeCells(0.4) - LooseM;
		for (FSoilParticle& P : Ground)
		{
			if (LooseM > 0.f && P.Position.Z > From)
			{
				P.Shear.W = 4096.f;
				P.Position.Z = From + 1.4f * (P.Position.Z - From) + 0.1f;
			}
		}
		if (Case.Y > 0.f)
		{
			for (FSoilParticle& P : MakeBlock(Settings, FVector3f(WholeCells(0.45), WholeCells(5.2), Settings.GroundM), FVector3f(WholeCells(5.5), WholeCells(2.4), WholeCells(Case.Y))))
			{
				P.Shear.W = 4096.f;
				P.Position.Z = Settings.GroundM + 1.4f * (P.Position.Z - Settings.GroundM) + 0.1f;
				Ground.Add(P);
			}
		}
		const FRun Run = Simulate(Settings, Ground, LooseM > 0.f ? 150 : 1, 0);
		const int32 Most = FSoilMpmSolver::GetMaxShown(Settings, Run.Particles.Num());

		// The most room it could want, what it gets in the game, and what it does when there is far too little.
		TArray<uint32> Lists[4];
		int32 Counts[4] = {};
		const int32 Rooms[4] = { Run.Particles.Num(), Most, 60000, 60000 };
		for (int32 I = 0; I < 4; ++I)
		{
			ENQUEUE_RENDER_COMMAND(VizDigSoilShown)([&, I](FRHICommandListImmediate& RHICmdList)
			{
				FSoilMpmSolver Solver;
				FRHIGPUBufferReadback ListBack(TEXT("VizDig.SoilShownBack")), ArgsBack(TEXT("VizDig.SoilShownArgsBack"));
				FRDGBuilder GraphBuilder(RHICmdList);
				Solver.Initialize(GraphBuilder, Settings, Run.Particles);
				FRDGBufferRef Args = nullptr;
				FRDGBufferRef List = Solver.ListShown(GraphBuilder, Rooms[I], Args);
				AddEnqueueCopyPass(GraphBuilder, &ListBack, List, Rooms[I] * sizeof(uint32));
				AddEnqueueCopyPass(GraphBuilder, &ArgsBack, Args, 4 * sizeof(uint32));
				GraphBuilder.Execute();
				RHICmdList.SubmitAndBlockUntilGPUIdle();
				Counts[I] = static_cast<const uint32*>(ArgsBack.Lock(4 * sizeof(uint32)))[3];
				ArgsBack.Unlock();
				const uint32* Ids = static_cast<const uint32*>(ListBack.Lock(Rooms[I] * sizeof(uint32)));
				for (int32 J = 0; J < Counts[I]; ++J)
				{
					Lists[I].Add(Ids[J] & 0xffffff);
				}
				ListBack.Unlock();
			});
			FlushRenderingCommands();
			Lists[I].Sort();
		}

		// The highest grain above each cell can always be seen from above.
		const FIntVector N = Settings.GridSize;
		TArray<int32> Top;
		Top.Init(INDEX_NONE, N.X * N.Y);
		for (int32 I = 0; I < Run.Particles.Num(); ++I)
		{
			const FVector3f& P = Run.Particles[I].Position;
			int32& Best = Top[FMath::FloorToInt(P.X / Settings.CellSizeM) + N.X * FMath::FloorToInt(P.Y / Settings.CellSizeM)];
			Best = Best == INDEX_NONE || Run.Particles[Best].Position.Z < P.Z ? I : Best;
		}
		const TSet<uint32> Drawn(Lists[1]);
		int32 Seen = 0, Missing = 0;
		for (const int32 I : Top)
		{
			Seen += I != INDEX_NONE;
			Missing += I != INDEX_NONE && !Drawn.Contains(I);
		}
		// Short of room, each end of the pit should lose the same share.
		const auto LowEnd = [&](const TArray<uint32>& List)
		{
			int32 Count = 0;
			for (const uint32 I : List) { Count += Run.Particles[I].Position.Y < 0.5f * (Settings.PitMinM.Y + Settings.PitMaxM.Y); }
			return double(Count) / FMath::Max(List.Num(), 1);
		};
		AddInfo(FString::Printf(TEXT("SOIL shown loose_m=%.1f pile_m=%.1f particles=%d wanted=%d room=%d drawn=%d top_missing=%d of %d, with room for %d: drawn=%d same_twice=%d low_end=%.3f of %.3f"),
			LooseM, Case.Y, Run.Particles.Num(), Counts[0], Most, Counts[1], Missing, Seen, Rooms[2], Counts[2], Lists[2] == Lists[3], LowEnd(Lists[2]), LowEnd(Lists[0])));
		TestTrue(TEXT("There is room for all the dirt that can be seen"), Counts[0] < 0.9 * Most);
		TestEqual(TEXT("Grains on top that aren't drawn"), Missing, 0);
		TestTrue(TEXT("Short of room, it uses most of it"), Counts[0] <= Rooms[2] || Counts[2] > 0.9 * Rooms[2]);
		TestTrue(TEXT("Short of room, it leaves out the same grains every frame, or they flicker"), Lists[2] == Lists[3]);
		TestTrue(TEXT("Short of room, no part of the pit goes missing"), FMath::Abs(LowEnd(Lists[2]) - LowEnd(Lists[0])) < 0.02);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilWallsTest, "VizDig.Soil.WallsReadSharp", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilWallsTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	// Ground made by hand, smeared the way the scan smears it, has to come back as it was made.
	FSoilMpmSettings Settings;
	Settings.CellSizeM = SiteCell();
	Settings.GridSize = GridFor(7.7, 6.3, 6);
	SetPit(Settings, FVector2f(1.3f, 1.3f), FVector2f(6.3f, 4.9f), 1.3);
	const FIntVector Size = Settings.SurfaceSize();
	const double H = Settings.CellSizeM;
	const double FloorM = Settings.SurfaceMin().Z * H - Settings.GroundM;
	const auto Read = [&](TFunctionRef<double(int32, int32)> Ground, FSoilHeightfield& Out)
	{
		TArray<uint32> Cells;
		Cells.SetNumZeroed(Settings.SurfaceCount());
		for (int32 Y = 0; Y < Size.Y; ++Y)
		{
			for (int32 X = 0; X < Size.X; ++X)
			{
				double Smeared = 0.0;
				for (int32 J = -1; J <= 1; ++J)
				{
					for (int32 I = -1; I <= 1; ++I)
					{
						Smeared += (I ? 1.0 : 4.0) * (J ? 1.0 : 4.0) / 36.0 * Ground(FMath::Clamp(X + I, 0, Size.X - 1), FMath::Clamp(Y + J, 0, Size.Y - 1));
					}
				}
				double Left = (Smeared - FloorM) / H;
				for (int32 Z = 0; Z < Size.Z && Left > 0.0; ++Z, Left -= 1.0)
				{
					Cells[X + Size.X * (Y + Size.Y * Z)] = FMath::RoundToInt(FMath::Min(Left, 1.0) * 8.0 * 1024.0);
				}
			}
		}
		FSoilMpmSolver::ReadSurface(Settings, Cells, Out);
	};
	const auto Worst = [&](TFunctionRef<double(int32, int32)> Ground, const FSoilHeightfield& Out)
	{
		double Most = 0.0;
		for (int32 I = 0; I < Out.HeightsM.Num(); ++I)
		{
			Most = FMath::Max(Most, FMath::Abs(Out.HeightsM[I] - Ground(I % Size.X, I / Size.X)));
		}
		return 100.0 * Most;
	};
	const FIntRect Box(Size.X / 5, Size.Y / 5, Size.X * 4 / 5, Size.Y * 4 / 5);
	for (const double Depth : { 0.25, 0.3, 0.5, 0.8 })
	{
		const auto Ground = [&](int32 X, int32 Y) { return Box.Contains(FIntPoint(X, Y)) ? -Depth : 0.0; };
		FSoilHeightfield Out;
		Read(Ground, Out);
		double Hole = 0.0;
		for (const float Height : Out.HeightsM)
		{
			Hole -= Height * H * H;
		}
		const double Dug = Depth * Box.Area() * H * H, Off = Worst(Ground, Out);
		AddInfo(FString::Printf(TEXT("SOIL walls depth_cm=%.0f worst_cm=%.2f hole_m3=%.4f dug_m3=%.4f"), 100.0 * Depth, Off, Hole, Dug));
		// The worst is the one column just outside each corner, where the smear is too faint to tell from rough ground.
		TestTrue(TEXT("A square hole reads square, within 2 cm"), Off < 2.0);
		TestTrue(TEXT("Its volume is still right"), FMath::Abs(Hole / Dug - 1.0) < 0.002);
	}
	// A slope is not a wall, and should read as it always has.
	const auto Slope = [&](int32 X, int32 Y) { return -0.3 - 0.2 * H * FMath::Abs(X - Size.X / 2); };
	FSoilHeightfield Out;
	Read(Slope, Out);
	TestTrue(TEXT("A gentle slope is left alone"), Worst(Slope, Out) < 1.0);
	return true;
}

#endif
