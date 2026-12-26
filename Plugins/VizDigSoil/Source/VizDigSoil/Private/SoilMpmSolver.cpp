#include "SoilMpmSolver.h"

#include "GlobalShader.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "ShaderParameterStruct.h"

BEGIN_SHADER_PARAMETER_STRUCT(FSoilMpmParameters, )
	SHADER_PARAMETER(FIntVector, GridSize)
	SHADER_PARAMETER(uint32, NumParticles)
	SHADER_PARAMETER(float, CellSize)
	SHADER_PARAMETER(float, DeltaTime)
	SHADER_PARAMETER(float, Mu)
	SHADER_PARAMETER(float, Lambda)
	SHADER_PARAMETER(float, Density)
	SHADER_PARAMETER(float, FrictionAlpha)
	SHADER_PARAMETER(float, FloorFriction)
	SHADER_PARAMETER(float, Gravity)
	SHADER_PARAMETER(uint32, HasPit)
	SHADER_PARAMETER(float, GroundZ)
	SHADER_PARAMETER(FVector4f, PitRect)
	SHADER_PARAMETER(uint32, NumShells)
	SHADER_PARAMETER_ARRAY(FVector4f, ShellPlanes, [FSoilMpmSolver::MaxShells * FSoilBucketShape::MaxPlanes])
	SHADER_PARAMETER_ARRAY(FVector4f, ShellCounts, [FSoilMpmSolver::MaxShells])
	SHADER_PARAMETER_ARRAY(FVector4f, ShellSize, [FSoilMpmSolver::MaxShells])
	SHADER_PARAMETER_ARRAY(FVector4f, ShellCenter, [FSoilMpmSolver::MaxShells])
	SHADER_PARAMETER_ARRAY(FVector4f, ShellAxisX, [FSoilMpmSolver::MaxShells])
	SHADER_PARAMETER_ARRAY(FVector4f, ShellAxisY, [FSoilMpmSolver::MaxShells])
	SHADER_PARAMETER_ARRAY(FVector4f, ShellAxisZ, [FSoilMpmSolver::MaxShells])
	SHADER_PARAMETER_ARRAY(FVector4f, ShellVelocity, [FSoilMpmSolver::MaxShells])
	SHADER_PARAMETER_ARRAY(FVector4f, ShellSpin, [FSoilMpmSolver::MaxShells])
END_SHADER_PARAMETER_STRUCT()

class FSoilMpmShader : public FGlobalShader
{
public:
	FSoilMpmShader() = default;
	FSoilMpmShader(const ShaderMetaType::CompiledShaderInitializerType& Initializer) : FGlobalShader(Initializer) {}

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM6);
	}
};

class FSoilParticlesToGridCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilParticlesToGridCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilParticlesToGridCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSoilParticle>, ParticlesIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<int>, GridFixed)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, BlockUsed)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilResetBlocksCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilResetBlocksCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilResetBlocksCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<uint>, BlockArgs)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilListBlocksCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilListBlocksCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilListBlocksCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, BlockUsed)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, BlockList)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<uint>, BlockArgs)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilUpdateGridCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilUpdateGridCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilUpdateGridCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<int>, GridFixed)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float4>, GridVelocity)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, BlockListIn)
		RDG_BUFFER_ACCESS(Args, ERHIAccess::IndirectArgs)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<int>, ShellLoad)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilGridToParticlesCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilGridToParticlesCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilGridToParticlesCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<FSoilParticle>, Particles)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, GridVelocityIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<int>, ShellLoad)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilScanSurfaceCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilScanSurfaceCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilScanSurfaceCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER(FIntVector, SurfaceMin)
		SHADER_PARAMETER(FIntVector, SurfaceSize)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSoilParticle>, ParticlesIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, Surface)
	END_SHADER_PARAMETER_STRUCT()
};

IMPLEMENT_GLOBAL_SHADER(FSoilScanSurfaceCS, "/VizDigSoil/Private/SoilMpm.usf", "ScanSurfaceCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilParticlesToGridCS, "/VizDigSoil/Private/SoilMpm.usf", "ParticlesToGridCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilResetBlocksCS, "/VizDigSoil/Private/SoilMpm.usf", "ResetBlocksCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilListBlocksCS, "/VizDigSoil/Private/SoilMpm.usf", "ListBlocksCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilUpdateGridCS, "/VizDigSoil/Private/SoilMpm.usf", "UpdateGridCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilGridToParticlesCS, "/VizDigSoil/Private/SoilMpm.usf", "GridToParticlesCS", SF_Compute);

float FSoilMpmSettings::MaxTimeStep(float MaxSpeedMS) const
{
	const float PWaveModulus = YoungsModulusPa * (1.f - PoissonRatio) / ((1.f + PoissonRatio) * (1.f - 2.f * PoissonRatio));
	return 0.4f * CellSizeM / (FMath::Sqrt(PWaveModulus / DensityKgM3) + MaxSpeedMS);
}

FIntVector FSoilMpmSettings::SurfaceMin() const
{
	return FIntVector(FMath::RoundToInt(PitMinM.X / CellSizeM), FMath::RoundToInt(PitMinM.Y / CellSizeM), FSoilMpmSolver::Border);
}

FIntVector FSoilMpmSettings::SurfaceSize() const
{
	const FVector2f Size = (PitMaxM - PitMinM) / CellSizeM;
	return FIntVector(FMath::RoundToInt(Size.X), FMath::RoundToInt(Size.Y), FMath::RoundToInt((GroundM + 1.f) / CellSizeM) - FSoilMpmSolver::Border);
}

void FSoilMpmSolver::ReadSurface(const FSoilMpmSettings& Settings, TConstArrayView<uint32> Cells, FSoilHeightfield& Out)
{
	const FIntVector Size = Settings.SurfaceSize();
	check(Cells.Num() == Size.X * Size.Y * Size.Z);
	const double H = Settings.CellSizeM;
	Out.Size = FIntPoint(Size.X, Size.Y);
	Out.CellSizeM = H;
	Out.OriginM = FVector2D(Size.X, Size.Y) * -0.5 * H;
	Out.HeightsM.SetNumUninitialized(Size.X * Size.Y);
	const float Floor = float(Settings.SurfaceMin().Z * H - Settings.GroundM);
	// Nearly empty is a gap. Sharing grains leaves thin slivers beside steep faces, and those count.
	constexpr uint32 Gap = 8 * 1024 / 100;
	for (int32 Column = 0; Column < Out.HeightsM.Num(); ++Column)
	{
		uint32 Grains = 0;
		for (int32 Z = 0; Z < Size.Z; ++Z)
		{
			const uint32 Cell = Cells[Column + Size.X * Size.Y * Z];
			// The top of the ground can be a thin layer, so count this cell before stopping.
			Grains += Cell;
			if (Cell < Gap)
			{
				break;
			}
		}
		Out.HeightsM[Column] = Floor + float(Grains / (8.0 * 1024.0) * H);
	}
}

FVector FSoilBucketTotals::Force(const FSoilMpmSettings& Settings, double Seconds) const
{
	// Matches LoadScale in SoilMpm.usf.
	return FVector(Values[0], Values[1], Values[2]) * (Settings.ParticleMassKg() / (4096.0 * Seconds));
}

FVector FSoilBucketTotals::Torque(const FSoilMpmSettings& Settings, double Seconds) const
{
	return FVector(Values[3], Values[4], Values[5]) * (Settings.ParticleMassKg() / (4096.0 * Seconds));
}

void FSoilMpmSolver::Initialize(FRDGBuilder& GraphBuilder, const FSoilMpmSettings& InSettings, TConstArrayView<FSoilParticle> InitialParticles)
{
	check(IsInRenderingThread() && InitialParticles.Num() > 0);
	Settings = InSettings;
	NumParticles = InitialParticles.Num();

	FRDGBufferRef ParticleBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FSoilParticle), NumParticles), TEXT("VizDig.SoilParticles"));
	GraphBuilder.QueueBufferUpload(ParticleBuffer, InitialParticles.GetData(), InitialParticles.Num() * sizeof(FSoilParticle));
	Particles = GraphBuilder.ConvertToExternalBuffer(ParticleBuffer);

	const int32 NumNodes = Settings.GridSize.X * Settings.GridSize.Y * Settings.GridSize.Z;
	FRDGBufferRef Grid = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(int32), NumNodes * 4), TEXT("VizDig.SoilGridFixed"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(Grid), 0u);
	GridFixed = GraphBuilder.ConvertToExternalBuffer(Grid);

	const FIntVector Blocks = FComputeShaderUtils::GetGroupCount(Settings.GridSize, 4);
	FRDGBufferRef Used = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), Blocks.X * Blocks.Y * Blocks.Z), TEXT("VizDig.SoilBlockUsed"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(Used), 0u);
	BlockUsed = GraphBuilder.ConvertToExternalBuffer(Used);
}

void FSoilMpmSolver::AddSteps(FRDGBuilder& GraphBuilder, int32 NumSteps, float StepSeconds, TConstArrayView<FSoilBucketMotion> Shells, bool bScanSurface)
{
	check(IsInRenderingThread() && Particles.IsValid() && Shells.Num() <= MaxShells);
	RDG_EVENT_SCOPE(GraphBuilder, "VizDigSoil");

	const float SinPhi = FMath::Sin(FMath::DegreesToRadians(Settings.FrictionAngleDeg));
	FSoilMpmParameters Common;
	FMemory::Memzero(Common);
	Common.GridSize = Settings.GridSize;
	Common.NumParticles = NumParticles;
	Common.CellSize = Settings.CellSizeM;
	Common.DeltaTime = StepSeconds;
	Common.Mu = Settings.YoungsModulusPa / (2.f * (1.f + Settings.PoissonRatio));
	Common.Lambda = Settings.YoungsModulusPa * Settings.PoissonRatio / ((1.f + Settings.PoissonRatio) * (1.f - 2.f * Settings.PoissonRatio));
	Common.Density = Settings.DensityKgM3;
	Common.FrictionAlpha = FMath::Sqrt(2.f / 3.f) * 2.f * SinPhi / (3.f - SinPhi);
	Common.FloorFriction = Settings.FloorFriction;
	Common.Gravity = Settings.GravityMS2;
	Common.HasPit = Settings.bHasPit ? 1 : 0;
	Common.GroundZ = Settings.GroundM;
	Common.PitRect = FVector4f(Settings.PitMinM.X, Settings.PitMinM.Y, Settings.PitMaxM.X, Settings.PitMaxM.Y);
	Common.NumShells = Shells.Num();
	for (int32 S = 0; S < Shells.Num(); ++S)
	{
		const FSoilBucketMotion& Shell = Shells[S];
		const double Seconds = double(NumSteps) * StepSeconds;
		FQuat Turn = Shell.End.GetRotation() * Shell.Start.GetRotation().Inverse();
		Turn.EnforceShortestArcWith(FQuat::Identity);
		Common.ShellVelocity[S] = FVector4f(FVector3f((Shell.End.GetLocation() - Shell.Start.GetLocation()) / Seconds), 0.f);
		Common.ShellSpin[S] = FVector4f(FVector3f(Turn.ToRotationVector() / Seconds), 0.f);
		int32 NumPlanes = 0;
		for (const auto* Planes : { &Shell.Shape.Walls, &Shell.Shape.Openings })
		{
			for (const FVector4f& Plane : *Planes)
			{
				Common.ShellPlanes[S * FSoilBucketShape::MaxPlanes + NumPlanes++] = Plane;
			}
		}
		check(NumPlanes <= FSoilBucketShape::MaxPlanes);
		Common.ShellCounts[S] = FVector4f(float(Shell.Shape.Walls.Num()), float(NumPlanes), 0.f, 0.f);
		Common.ShellSize[S] = FVector4f(Shell.Shape.Radius, Shell.WallM, Shell.Friction, 0.f);
	}

	FRDGBufferRef ParticleBuffer = GraphBuilder.RegisterExternalBuffer(Particles);
	FRDGBufferRef FixedBuffer = GraphBuilder.RegisterExternalBuffer(GridFixed);
	const int32 NumNodes = Settings.GridSize.X * Settings.GridSize.Y * Settings.GridSize.Z;
	FRDGBufferRef VelocityBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), NumNodes), TEXT("VizDig.SoilGridVelocity"));

	FRDGBufferRef TotalsBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(int32), MaxShells * sizeof(FSoilBucketTotals) / sizeof(int32)), TEXT("VizDig.SoilBucketTotals"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(TotalsBuffer), 0u);
	BucketTotals = GraphBuilder.ConvertToExternalBuffer(TotalsBuffer);

	const FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
	const TShaderMapRef<FSoilParticlesToGridCS> ToGrid(ShaderMap);
	const TShaderMapRef<FSoilResetBlocksCS> ResetBlocks(ShaderMap);
	const TShaderMapRef<FSoilListBlocksCS> ListBlocks(ShaderMap);
	const TShaderMapRef<FSoilUpdateGridCS> UpdateGrid(ShaderMap);
	const TShaderMapRef<FSoilGridToParticlesCS> ToParticles(ShaderMap);
	const FIntVector ParticleGroups(FMath::DivideAndRoundUp(NumParticles, 64), 1, 1);
	const FIntVector Blocks = FComputeShaderUtils::GetGroupCount(Settings.GridSize, 4);
	const int32 NumBlocks = Blocks.X * Blocks.Y * Blocks.Z;
	const FIntVector BlockGroups(FMath::DivideAndRoundUp(NumBlocks, 64), 1, 1);
	FRDGBufferRef UsedBuffer = GraphBuilder.RegisterExternalBuffer(BlockUsed);
	FRDGBufferRef ListBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), NumBlocks), TEXT("VizDig.SoilBlockList"));
	FRDGBufferRef ArgsBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateIndirectDesc(3), TEXT("VizDig.SoilBlockArgs"));

	for (int32 Step = 0; Step < NumSteps; ++Step)
	{
		const double Alpha = double(Step + 1) / NumSteps;
		for (int32 S = 0; S < Shells.Num(); ++S)
		{
			const FSoilBucketMotion& Shell = Shells[S];
			const FQuat Rotation = FQuat::Slerp(Shell.Start.GetRotation(), Shell.End.GetRotation(), Alpha);
			Common.ShellCenter[S] = FVector4f(FVector3f(FMath::Lerp(Shell.Start.GetLocation(), Shell.End.GetLocation(), Alpha)), 0.f);
			Common.ShellAxisX[S] = FVector4f(FVector3f(Rotation.GetAxisX()), 0.f);
			Common.ShellAxisY[S] = FVector4f(FVector3f(Rotation.GetAxisY()), 0.f);
			Common.ShellAxisZ[S] = FVector4f(FVector3f(Rotation.GetAxisZ()), 0.f);
		}
		{
			auto* Parameters = GraphBuilder.AllocParameters<FSoilParticlesToGridCS::FParameters>();
			Parameters->Common = Common;
			Parameters->ParticlesIn = GraphBuilder.CreateSRV(ParticleBuffer);
			Parameters->GridFixed = GraphBuilder.CreateUAV(FixedBuffer);
			Parameters->BlockUsed = GraphBuilder.CreateUAV(UsedBuffer);
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("ParticlesToGrid"), ToGrid, Parameters, ParticleGroups);
		}
		{
			auto* Parameters = GraphBuilder.AllocParameters<FSoilResetBlocksCS::FParameters>();
			Parameters->BlockArgs = GraphBuilder.CreateUAV(ArgsBuffer, PF_R32_UINT);
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("ResetBlocks"), ResetBlocks, Parameters, FIntVector(1, 1, 1));
		}
		{
			auto* Parameters = GraphBuilder.AllocParameters<FSoilListBlocksCS::FParameters>();
			Parameters->Common = Common;
			Parameters->BlockUsed = GraphBuilder.CreateUAV(UsedBuffer);
			Parameters->BlockList = GraphBuilder.CreateUAV(ListBuffer);
			Parameters->BlockArgs = GraphBuilder.CreateUAV(ArgsBuffer, PF_R32_UINT);
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("ListBlocks"), ListBlocks, Parameters, BlockGroups);
		}
		{
			auto* Parameters = GraphBuilder.AllocParameters<FSoilUpdateGridCS::FParameters>();
			Parameters->Common = Common;
			Parameters->GridFixed = GraphBuilder.CreateUAV(FixedBuffer);
			Parameters->GridVelocity = GraphBuilder.CreateUAV(VelocityBuffer);
			Parameters->BlockListIn = GraphBuilder.CreateSRV(ListBuffer);
			Parameters->Args = ArgsBuffer;
			Parameters->ShellLoad = GraphBuilder.CreateUAV(TotalsBuffer);
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("UpdateGrid"), UpdateGrid, Parameters, ArgsBuffer, 0);
		}
		{
			auto* Parameters = GraphBuilder.AllocParameters<FSoilGridToParticlesCS::FParameters>();
			Parameters->Common = Common;
			Parameters->Particles = GraphBuilder.CreateUAV(ParticleBuffer);
			Parameters->GridVelocityIn = GraphBuilder.CreateSRV(VelocityBuffer);
			Parameters->ShellLoad = GraphBuilder.CreateUAV(TotalsBuffer);
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("GridToParticles"), ToParticles, Parameters, ParticleGroups);
		}
	}

	if (bScanSurface && Settings.bHasPit)
	{
		// Common still holds the shells where the last step left them.
		const FIntVector Size = Settings.SurfaceSize();
		FRDGBufferRef SurfaceBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), Size.X * Size.Y * Size.Z), TEXT("VizDig.SoilSurface"));
		AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(SurfaceBuffer), 0u);
		auto* Parameters = GraphBuilder.AllocParameters<FSoilScanSurfaceCS::FParameters>();
		Parameters->Common = Common;
		Parameters->SurfaceMin = Settings.SurfaceMin();
		Parameters->SurfaceSize = Size;
		Parameters->ParticlesIn = GraphBuilder.CreateSRV(ParticleBuffer);
		Parameters->Surface = GraphBuilder.CreateUAV(SurfaceBuffer);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("ScanSurface"), TShaderMapRef<FSoilScanSurfaceCS>(ShaderMap), Parameters, ParticleGroups);
		Surface = GraphBuilder.ConvertToExternalBuffer(SurfaceBuffer);
	}
}
