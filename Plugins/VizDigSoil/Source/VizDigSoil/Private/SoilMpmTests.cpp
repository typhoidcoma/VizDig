#include "SoilMpmSolver.h"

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
	constexpr float FrameSeconds = 1.f / 60.f;

	/** A block of soil on the floor in the middle of the domain, 8 particles per cell. */
	TArray<FSoilParticle> MakeBlock(const FSoilMpmSettings& Settings, const FVector3f& SizeM)
	{
		const float Spacing = Settings.CellSizeM * 0.5f;
		const FIntVector Count(FMath::RoundToInt(SizeM.X / Spacing), FMath::RoundToInt(SizeM.Y / Spacing), FMath::RoundToInt(SizeM.Z / Spacing));
		const FVector3f Origin(
			0.5f * (Settings.GridSize.X * Settings.CellSizeM - Count.X * Spacing),
			0.5f * (Settings.GridSize.Y * Settings.CellSizeM - Count.Y * Spacing),
			FSoilMpmSolver::Border * Settings.CellSizeM);
		FRandomStream Random(1);
		TArray<FSoilParticle> Out;
		Out.Reserve(Count.X * Count.Y * Count.Z);
		for (int32 Z = 0; Z < Count.Z; ++Z)
		for (int32 Y = 0; Y < Count.Y; ++Y)
		for (int32 X = 0; X < Count.X; ++X)
		{
			const FVector3f Jitter(Random.FRandRange(-0.2f, 0.2f), Random.FRandRange(-0.2f, 0.2f), Random.FRandRange(-0.2f, 0.2f));
			FSoilParticle& P = Out.AddDefaulted_GetRef();
			P.Position = Origin + (FVector3f(X + 0.5f, Y + 0.5f, Z + 0.5f) + Jitter) * Spacing;
		}
		return Out;
	}

	struct FRun
	{
		TArray<FSoilParticle> Particles;
		int32 StepsPerFrame = 0;
		/** Wall time per simulated frame with the GPU drained, so it includes submission cost. */
		double MsPerFrame = 0.0;
	};

	FRun Simulate(const FSoilMpmSettings& Settings, const TArray<FSoilParticle>& Initial, int32 NumFrames, int32 WarmupFrames)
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
			for (int32 Frame = 0; Frame < NumFrames; ++Frame)
			{
				if (Frame == WarmupFrames)
				{
					RHICmdList.SubmitAndBlockUntilGPUIdle();
					Start = FPlatformTime::Seconds();
				}
				FRDGBuilder GraphBuilder(RHICmdList);
				Solver.AddSteps(GraphBuilder, Run.StepsPerFrame, FrameSeconds / Run.StepsPerFrame);
				GraphBuilder.Execute();
				if (Frame % 8 == 7)
				{
					// Keep the queue short so a long run can't trip the driver's GPU timeout.
					RHICmdList.SubmitAndBlockUntilGPUIdle();
				}
			}
			RHICmdList.SubmitAndBlockUntilGPUIdle();
			Run.MsPerFrame = 1000.0 * (FPlatformTime::Seconds() - Start) / (NumFrames - WarmupFrames);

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
	for (const float Cell : { 0.10f, 0.08f, 0.05f })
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

namespace VizDigSoilTests
{
	struct FKey { double Time, X, Z, MouthUpDeg; };
	/** Enter, drag, curl, lift, hold, dump. Mouth angle is above horizontal. */
	const FKey DigPath[] = {
		{ 0.0, 1.10, 2.30, -50 }, { 0.6, 1.10, 2.30, -50 }, { 1.6, 1.20, 1.35, -45 }, { 2.2, 1.50, 0.98, -20 }, { 3.8, 2.90, 0.98, 0 },
		{ 5.0, 3.30, 1.45, 80 }, { 6.0, 3.30, 2.35, 90 }, { 8.0, 3.30, 2.35, 90 }, { 9.0, 3.30, 2.35, -80 }, { 10.0, 3.30, 2.35, -80 } };
	constexpr double HoldStart = 7.0, HoldEnd = 8.0, DigEnd = 10.0;

	FTransform BucketPose(double Time, double Y)
	{
		int32 I = 0;
		while (I + 2 < UE_ARRAY_COUNT(DigPath) && Time >= DigPath[I + 1].Time)
		{
			++I;
		}
		const FKey& A = DigPath[I];
		const FKey& B = DigPath[I + 1];
		const double T = FMath::SmoothStep(0.0, 1.0, FMath::Clamp((Time - A.Time) / (B.Time - A.Time), 0.0, 1.0));
		return FTransform(FRotator(FMath::Lerp(A.MouthUpDeg, B.MouthUpDeg, T), 0.0, 0.0), FVector(FMath::Lerp(A.X, B.X, T), Y, FMath::Lerp(A.Z, B.Z, T)));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVizDigSoilBucketTest, "VizDig.Soil.BucketDigsAndHolds", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)

bool FVizDigSoilBucketTest::RunTest(const FString& Parameters)
{
	using namespace VizDigSoilTests;
	FSoilMpmSettings Settings;
	Settings.GridSize = FIntVector(64, 36, 44);
	const TArray<FSoilParticle> Bench = MakeBlock(Settings, FVector3f(4.56f, 2.32f, 0.96f));
	const double CentreY = 0.5 * Settings.GridSize.Y * Settings.CellSizeM;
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
		TArray<TUniquePtr<FRHIGPUBufferReadback>> Readbacks;
		RHICmdList.SubmitAndBlockUntilGPUIdle();
		for (int32 Frame = 0; Frame < NumFrames; ++Frame)
		{
			const double FrameStart = FPlatformTime::Seconds();
			FSoilBucketMotion Bucket;
			Bucket.Start = BucketPose(Frame * FrameSeconds, CentreY);
			Bucket.End = BucketPose((Frame + 1) * FrameSeconds, CentreY);
			Readbacks.Add(MakeUnique<FRHIGPUBufferReadback>(TEXT("VizDig.SoilTotals")));
			{
				FRDGBuilder GraphBuilder(RHICmdList);
				Solver.AddSteps(GraphBuilder, Steps, FrameSeconds / Steps, &Bucket);
				AddEnqueueCopyPass(GraphBuilder, Readbacks.Last().Get(), GraphBuilder.RegisterExternalBuffer(Solver.GetBucketTotals()), sizeof(FSoilBucketTotals));
				GraphBuilder.Execute();
			}
			if (Frame % 4 == 3)
			{
				RHICmdList.SubmitAndBlockUntilGPUIdle();
			}
			Seconds += FPlatformTime::Seconds() - FrameStart;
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
	const auto PayloadKg = [&](int32 Frame) { return Totals[Frame].CavityParticles(Steps) * Mass; };
	const auto Force = [&](int32 Frame) { return Totals[Frame].Force(Settings, FrameSeconds); };

	double PeakDrag = 0.0;
	for (int32 Frame = FMath::RoundToInt(2.2 / FrameSeconds); Frame < FMath::RoundToInt(3.8 / FrameSeconds); ++Frame)
	{
		PeakDrag = FMath::Max(PeakDrag, -Force(Frame).X);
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
	const FTransform HoldPose = BucketPose(HoldEnd, CentreY);
	const double BucketBottom = HoldPose.GetLocation().Z - 0.4 - 0.1;
	double CarriedKg = 0.0, FallingKg = 0.0;
	int32 NumBad = 0;
	for (const FSoilParticle& P : AtHold)
	{
		CarriedKg += P.Position.Z >= BucketBottom ? Mass : 0.0;
		FallingKg += P.Position.Z < BucketBottom && P.Velocity.Z < -0.5f ? Mass : 0.0;
		NumBad += P.Position.ContainsNaN() || P.Velocity.ContainsNaN() ? 1 : 0;
	}
	for (const FSoilParticle& P : AtEnd)
	{
		NumBad += P.Position.ContainsNaN() || P.Velocity.ContainsNaN() ? 1 : 0;
	}
	// Densest 10% of cells inside the cavity, relative to undisturbed soil. The hold pose points the mouth straight up.
	TMap<FIntVector, int32> CavityCells;
	for (const FSoilParticle& P : AtHold)
	{
		const FVector L = HoldPose.InverseTransformPosition(FVector(P.Position));
		if (FMath::Abs(L.X) < 0.4 && FMath::Abs(L.Y) < 0.5 && FMath::Abs(L.Z) < 0.35)
		{
			++CavityCells.FindOrAdd(FIntVector(FMath::FloorToInt(L.X / Settings.CellSizeM), FMath::FloorToInt(L.Y / Settings.CellSizeM), FMath::FloorToInt(L.Z / Settings.CellSizeM)));
		}
	}
	TArray<int32> CellCounts;
	CavityCells.GenerateValueArray(CellCounts);
	CellCounts.Sort();
	const double DensePacking = CellCounts.Num() ? CellCounts[CellCounts.Num() * 9 / 10] / 8.0 : 0.0;
	const double Fill = PayloadKg(HoldLast) / (0.56 * Settings.DensityKgM3);
	const double Lost = 1.0 - PayloadKg(HoldLast) / FMath::Max(PayloadKg(HoldFirst), 1e-6);
	const double WeightN = CarriedKg * Settings.GravityMS2;
	AddInfo(FString::Printf(TEXT("SOIL bucket particles=%d payload_kg=%.0f fill=%.2f dense_packing=%.2f hold_loss=%.4f carried_kg=%.0f falling_kg=%.2f weight_n=%.0f force_n=%.0f noise_n=%.0f peak_drag_n=%.0f left_after_dump_kg=%.1f bad=%d ms_per_frame=%.2f"),
		Bench.Num(), PayloadKg(HoldLast), Fill, DensePacking, Lost, CarriedKg, FallingKg, WeightN, Mean, Noise, PeakDrag, PayloadKg(NumFrames - 1), NumBad, 1000.0 * Seconds / NumFrames));

	TestEqual(TEXT("Invalid particles"), NumBad, 0);
	TestTrue(TEXT("Bucket fills at least halfway"), PayloadKg(HoldLast) > 0.5 * 0.56 * Settings.DensityKgM3);
	TestTrue(TEXT("Soil in the bucket is not squeezed beyond 10%"), Fill < 1.1);
	TestTrue(TEXT("Bucket keeps its load while held"), FMath::Abs(Lost) < 0.01);
	TestTrue(TEXT("Force on the bucket matches the weight carried within 5%"), FMath::Abs(Mean - WeightN) < 0.05 * WeightN);
	TestTrue(TEXT("Force is steady while held"), Noise < 0.05 * WeightN);
	TestTrue(TEXT("Digging pushes back"), PeakDrag > 500.0);
	TestTrue(TEXT("Bucket empties"), PayloadKg(NumFrames - 1) < 0.05 * PayloadKg(HoldLast));
	return true;
}

#endif
