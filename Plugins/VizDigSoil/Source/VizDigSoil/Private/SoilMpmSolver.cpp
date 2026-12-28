#include "SoilMpmSolver.h"

#include "GlobalShader.h"
#include "HAL/IConsoleManager.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "ShaderCompilerCore.h"
#include "ShaderParameterStruct.h"

static TAutoConsoleVariable<float> CVarWakeSpeed(TEXT("VizDig.Soil.WakeSpeed"), 0.1f, TEXT("Loose soil moving faster than this keeps itself and its neighbors awake. Meters per second."), ECVF_RenderThreadSafe);
static TAutoConsoleVariable<float> CVarShakeSpeed(TEXT("VizDig.Soil.ShakeSpeed"), 0.4f, TEXT("The same for ground nobody has dug, which only shakes until it breaks. Meters per second."), ECVF_RenderThreadSafe);

BEGIN_SHADER_PARAMETER_STRUCT(FSoilMpmParameters, )
	SHADER_PARAMETER(FIntVector, GridSize)
	SHADER_PARAMETER(uint32, NumParticles)
	SHADER_PARAMETER(float, CellSize)
	SHADER_PARAMETER(float, DeltaTime)
	SHADER_PARAMETER(float, Mu)
	SHADER_PARAMETER(float, Lambda)
	SHADER_PARAMETER(float, GroundDamping)
	SHADER_PARAMETER(float, Density)
	SHADER_PARAMETER(float, SinFriction)
	SHADER_PARAMETER(float, SinLooseFriction)
	SHADER_PARAMETER(float, CohesionStrain)
	SHADER_PARAMETER(float, MaxSwell)
	SHADER_PARAMETER(float, CompactStrain)
	SHADER_PARAMETER(float, CompactIndex)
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
	SHADER_PARAMETER(uint32, NumSolids)
	SHADER_PARAMETER_ARRAY(FVector4f, SolidSize, [FSoilMpmSolver::MaxSolids])
	SHADER_PARAMETER_ARRAY(FVector4f, SolidCenter, [FSoilMpmSolver::MaxSolids])
	SHADER_PARAMETER_ARRAY(FVector4f, SolidAxisX, [FSoilMpmSolver::MaxSolids])
	SHADER_PARAMETER_ARRAY(FVector4f, SolidAxisY, [FSoilMpmSolver::MaxSolids])
	SHADER_PARAMETER_ARRAY(FVector4f, SolidAxisZ, [FSoilMpmSolver::MaxSolids])
	SHADER_PARAMETER_ARRAY(FVector4f, SolidVelocity, [FSoilMpmSolver::MaxSolids])
	SHADER_PARAMETER_ARRAY(FVector4f, SolidSpin, [FSoilMpmSolver::MaxSolids])
	SHADER_PARAMETER(uint32, NumTeeth)
	SHADER_PARAMETER(FVector4f, ToothLine)
	SHADER_PARAMETER(FVector4f, ToothHalf)
	SHADER_PARAMETER(float, ToothBaseX)
	SHADER_PARAMETER_ARRAY(FVector4f, ToothY, [FSoilTeeth::MaxTeeth / 4])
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

	static void ModifyCompilationEnvironment(const FGlobalShaderPermutationParameters& Parameters, FShaderCompilerEnvironment& OutEnvironment)
	{
		FGlobalShader::ModifyCompilationEnvironment(Parameters, OutEnvironment);
		OutEnvironment.CompilerFlags.Add(CFLAG_WaveOperations);
	}
};

class FSoilMarkMovingCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilMarkMovingCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilMarkMovingCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER(float, WakeSpeed)
		SHADER_PARAMETER(float, ShakeSpeed)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSoilParticle>, ParticlesIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, BlockMoving)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilWakeBlocksCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilWakeBlocksCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilWakeBlocksCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER(uint32, FrameMs)
		SHADER_PARAMETER(uint32, WakeMs)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, BlockMovingIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, BlockWake)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilSortBlocksCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilSortBlocksCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilSortBlocksCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, BlockWakeIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, BlockState)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilCountAwakeCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilCountAwakeCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilCountAwakeCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, BlockStateIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<FSoilParticle>, Particles)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, CellStart)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilPlaceCellsCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilPlaceCellsCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilPlaceCellsCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, CellStart)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint2>, Groups)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<uint>, StepArgs)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilListAwakeCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilListAwakeCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilListAwakeCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, BlockStateIn)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSoilParticle>, ParticlesIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, CellStart)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, AwakeList)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, TurnsIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<FSoilParticle>, SortedParticles)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float4>, SortedTurns)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilReturnAwakeCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilReturnAwakeCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilReturnAwakeCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSoilParticle>, ParticlesIn)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, TurnsIn)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, ListIn)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint2>, GroupsIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<FSoilParticle>, Particles)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float4>, Turns)
		RDG_BUFFER_ACCESS(Args, ERHIAccess::IndirectArgs)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilFinishListsCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilFinishListsCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilFinishListsCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<uint>, StepArgs)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<int>, ShellLoad)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilCountCellsCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilCountCellsCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilCountCellsCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSoilParticle>, ParticlesIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, CellCount)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilListShownCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilListShownCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilListShownCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_INCLUDE(FSoilMpmParameters, Common)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSoilParticle>, ParticlesIn)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, CellCountIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, ShownList)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<uint>, ShownArgs)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilThinShownCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilThinShownCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilThinShownCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, MaxShown)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, AllShownIn)
		SHADER_PARAMETER_RDG_BUFFER_SRV(Buffer<uint>, AllShownArgsIn)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, ShownList)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<uint>, ShownArgs)
		RDG_BUFFER_ACCESS(Args, ERHIAccess::IndirectArgs)
	END_SHADER_PARAMETER_STRUCT()
};

class FSoilFinishShownCS : public FSoilMpmShader
{
	DECLARE_GLOBAL_SHADER(FSoilFinishShownCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilFinishShownCS, FSoilMpmShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, MaxShown)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<uint>, ShownArgs)
	END_SHADER_PARAMETER_STRUCT()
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
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint2>, GroupsIn)
		RDG_BUFFER_ACCESS(Args, ERHIAccess::IndirectArgs)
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
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, BlockStateIn)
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
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float4>, Turns)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, GridVelocityIn)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, ListIn)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint2>, GroupsIn)
		RDG_BUFFER_ACCESS(Args, ERHIAccess::IndirectArgs)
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

IMPLEMENT_GLOBAL_SHADER(FSoilMarkMovingCS, "/VizDigSoil/Private/SoilMpm.usf", "MarkMovingCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilWakeBlocksCS, "/VizDigSoil/Private/SoilMpm.usf", "WakeBlocksCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilSortBlocksCS, "/VizDigSoil/Private/SoilMpm.usf", "SortBlocksCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilCountAwakeCS, "/VizDigSoil/Private/SoilMpm.usf", "CountAwakeCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilPlaceCellsCS, "/VizDigSoil/Private/SoilMpm.usf", "PlaceCellsCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilListAwakeCS, "/VizDigSoil/Private/SoilMpm.usf", "ListAwakeCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilReturnAwakeCS, "/VizDigSoil/Private/SoilMpm.usf", "ReturnAwakeCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilFinishListsCS, "/VizDigSoil/Private/SoilMpm.usf", "FinishListsCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilCountCellsCS, "/VizDigSoil/Private/SoilMpm.usf", "CountCellsCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilListShownCS, "/VizDigSoil/Private/SoilMpm.usf", "ListShownCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilThinShownCS, "/VizDigSoil/Private/SoilMpm.usf", "ThinShownCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilFinishShownCS, "/VizDigSoil/Private/SoilMpm.usf", "FinishShownCS", SF_Compute);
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

/**
 * The scan shares each grain over three columns each way, which smears a wall into the floor beside it by a sixth of its height.
 * This finds the line of heights that smears into the measured one. Only steps too steep to be rough ground are undone,
 * so the smoothing still hides the grain. What one column loses its neighbor gains, so the volume stays the same.
 */
static void SharpenSteps(TArrayView<float> Heights, int32 First, int32 Stride, int32 Num)
{
	// The difference in height between two columns, in meters, where a step starts to count and where it fully counts.
	constexpr float Rough = 0.05f, Wall = 0.12f;
	TArray<float, TInlineAllocator<128>> Line, Next;
	Line.SetNumUninitialized(Num);
	Next.SetNumUninitialized(Num);
	for (int32 I = 0; I < Num; ++I)
	{
		Line[I] = Heights[First + I * Stride];
	}
	for (int32 Pass = 0; Pass < 20; ++Pass)
	{
		float Before = 0.f;
		for (int32 I = 0; I < Num; ++I)
		{
			const float Step = I + 1 < Num ? Line[I + 1] - Line[I] : 0.f;
			const float After = Step * FMath::SmoothStep(Rough, Wall, FMath::Abs(Step));
			Next[I] = Heights[First + I * Stride] - (After - Before) / 6.f;
			Before = After;
		}
		Swap(Line, Next);
	}
	for (int32 I = 0; I < Num; ++I)
	{
		Heights[First + I * Stride] = Line[I];
	}
}

void FSoilMpmSolver::ReadSurface(const FSoilMpmSettings& Settings, TConstArrayView<uint32> Cells, FSoilHeightfield& Out)
{
	const FIntVector Size = Settings.SurfaceSize();
	check(Cells.Num() == Settings.SurfaceCount());
	const double H = Settings.CellSizeM;
	Out.Size = FIntPoint(Size.X, Size.Y);
	Out.CellSizeM = H;
	Out.OriginM = FVector2D(Size.X, Size.Y) * -0.5 * H;
	Out.HeightsM.SetNumUninitialized(Size.X * Size.Y);
	Out.LooseM.SetNumUninitialized(Size.X * Size.Y);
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
		Out.LooseM[Column] = float(Cells[Column + Size.X * Size.Y * Size.Z] / (8.0 * 1024.0) * H);
	}
	for (int32 Y = 0; Y < Size.Y; ++Y)
	{
		SharpenSteps(Out.HeightsM, Y * Size.X, 1, Size.X);
	}
	for (int32 X = 0; X < Size.X; ++X)
	{
		SharpenSteps(Out.HeightsM, X, Size.X, Size.Y);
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

	FRDGBufferRef TurnBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), NumParticles), TEXT("VizDig.SoilTurns"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(TurnBuffer), 0u);
	Turns = GraphBuilder.ConvertToExternalBuffer(TurnBuffer);

	const int32 NumNodes = Settings.GridSize.X * Settings.GridSize.Y * Settings.GridSize.Z;
	FRDGBufferRef Grid = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(int32), NumNodes * 4), TEXT("VizDig.SoilGridFixed"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(Grid), 0u);
	GridFixed = GraphBuilder.ConvertToExternalBuffer(Grid);

	const FIntVector Blocks = FComputeShaderUtils::GetGroupCount(Settings.GridSize, 4);
	FRDGBufferRef Used = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), Blocks.X * Blocks.Y * Blocks.Z), TEXT("VizDig.SoilBlockUsed"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(Used), 0u);
	BlockUsed = GraphBuilder.ConvertToExternalBuffer(Used);
	FRDGBufferRef Wake = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), Blocks.X * Blocks.Y * Blocks.Z), TEXT("VizDig.SoilBlockWake"));
	// Long enough for loose soil to start falling, which then keeps it awake.
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(Wake), !Settings.bSleep ? uint32(MAX_int32) : Settings.bStartAsleep ? 0u : 1000u);
	BlockWake = GraphBuilder.ConvertToExternalBuffer(Wake);
}

int32 FSoilMpmSolver::GetMaxShown(const FSoilMpmSettings& Settings, int32 NumParticles)
{
	// Untouched ground shows 16 for each column. The rest is for dug dirt, which shows most of its grains once it is spread out.
	// The small pit needs as much room for that as the big one: a 30 t pile beside it takes about 320,000 in all.
	return FMath::Min(NumParticles, FMath::Max(380000, 40 * Settings.SurfaceSize().X * Settings.SurfaceSize().Y));
}

FRDGBufferRef FSoilMpmSolver::ListShown(FRDGBuilder& GraphBuilder, int32 MaxShown, FRDGBufferRef& OutArgs) const
{
	FSoilMpmParameters Common;
	FMemory::Memzero(Common);
	Common.GridSize = Settings.GridSize;
	Common.NumParticles = NumParticles;
	Common.CellSize = Settings.CellSizeM;
	Common.HasPit = Settings.bHasPit ? 1 : 0;
	Common.GroundZ = Settings.GroundM;
	Common.PitRect = FVector4f(Settings.PitMinM.X, Settings.PitMinM.Y, Settings.PitMaxM.X, Settings.PitMaxM.Y);
	const FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
	const FIntVector ParticleGroups = FComputeShaderUtils::GetGroupCountWrapped(NumParticles, 64);
	check(ParticleGroups.Y == 1);
	FRDGBufferRef ParticleBuffer = GraphBuilder.RegisterExternalBuffer(Particles);
	FRDGBufferRef Counts = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), Settings.GridSize.X * Settings.GridSize.Y * Settings.GridSize.Z), TEXT("VizDig.SoilCellCount"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(Counts), 0u);
	FRDGBufferRef All = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), NumParticles), TEXT("VizDig.SoilAllShown"));
	FRDGBufferRef AllArgs = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateIndirectDesc(4), TEXT("VizDig.SoilAllShownArgs"));
	FRDGBufferRef List = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), MaxShown), TEXT("VizDig.SoilShown"));
	OutArgs = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateIndirectDesc(4), TEXT("VizDig.SoilShownArgs"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(AllArgs, PF_R32_UINT), 0u);
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(OutArgs, PF_R32_UINT), 0u);
	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilCountCellsCS::FParameters>();
		Parameters->Common = Common;
		Parameters->ParticlesIn = GraphBuilder.CreateSRV(ParticleBuffer);
		Parameters->CellCount = GraphBuilder.CreateUAV(Counts);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("CountCells"), TShaderMapRef<FSoilCountCellsCS>(ShaderMap), Parameters, ParticleGroups);
	}
	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilListShownCS::FParameters>();
		Parameters->Common = Common;
		Parameters->ParticlesIn = GraphBuilder.CreateSRV(ParticleBuffer);
		Parameters->CellCountIn = GraphBuilder.CreateSRV(Counts);
		Parameters->ShownList = GraphBuilder.CreateUAV(All);
		Parameters->ShownArgs = GraphBuilder.CreateUAV(AllArgs, PF_R32_UINT);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("ListShown"), TShaderMapRef<FSoilListShownCS>(ShaderMap), Parameters, ParticleGroups);
	}
	const auto Finish = [&](FRDGBufferRef Args, int32 Most)
	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilFinishShownCS::FParameters>();
		Parameters->MaxShown = Most;
		Parameters->ShownArgs = GraphBuilder.CreateUAV(Args, PF_R32_UINT);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("FinishShown"), TShaderMapRef<FSoilFinishShownCS>(ShaderMap), Parameters, FIntVector(1, 1, 1));
	};
	Finish(AllArgs, NumParticles);
	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilThinShownCS::FParameters>();
		Parameters->MaxShown = MaxShown;
		Parameters->AllShownIn = GraphBuilder.CreateSRV(All);
		Parameters->AllShownArgsIn = GraphBuilder.CreateSRV(AllArgs, PF_R32_UINT);
		Parameters->ShownList = GraphBuilder.CreateUAV(List);
		Parameters->ShownArgs = GraphBuilder.CreateUAV(OutArgs, PF_R32_UINT);
		Parameters->Args = AllArgs;
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("ThinShown"), TShaderMapRef<FSoilThinShownCS>(ShaderMap), Parameters, AllArgs, 0);
	}
	Finish(OutArgs, MaxShown);
	return List;
}

void FSoilMpmSolver::AddSteps(FRDGBuilder& GraphBuilder, int32 NumSteps, float StepSeconds, TConstArrayView<FSoilBucketMotion> Shells, bool bScanSurface, TConstArrayView<FSoilSolidMotion> Solids)
{
	check(IsInRenderingThread() && Particles.IsValid() && Shells.Num() <= MaxShells && Solids.Num() <= MaxSolids);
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
	Common.GroundDamping = Settings.GroundDamping;
	Common.SinFriction = SinPhi;
	Common.SinLooseFriction = Settings.LooseFrictionAngleDeg > 0.f ? FMath::Sin(FMath::DegreesToRadians(Settings.LooseFrictionAngleDeg)) : SinPhi;
	// Where the friction cone, moved over by the cohesion, comes to a point.
	Common.CohesionStrain = Settings.CohesionPa / (FMath::Tan(FMath::DegreesToRadians(Settings.FrictionAngleDeg)) * (Common.Lambda + 2.f / 3.f * Common.Mu));
	Common.MaxSwell = FMath::Loge(Settings.SwellFactor);
	Common.CompactStrain = Settings.CompactPa / (Common.Lambda + 2.f / 3.f * Common.Mu);
	Common.CompactIndex = Settings.CompactIndex;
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
		Common.ShellCounts[S] = FVector4f(float(Shell.Shape.Walls.Num()), float(NumPlanes), Shell.Shape.EdgeTaperM, Shell.Shape.SteelM > 0.f && Shell.Shape.SteelM < Settings.CellSizeM ? 1.f : 0.f);
		Common.ShellSize[S] = FVector4f(Shell.Shape.Radius, Shell.Shape.SteelM > 0.f ? Shell.Shape.SteelM : Shell.WallM, Shell.Friction, Shell.Shape.EdgeM);
	}
	Common.NumSolids = Solids.Num();
	for (int32 S = 0; S < Solids.Num(); ++S)
	{
		const FSoilSolidMotion& Solid = Solids[S];
		const double Seconds = double(NumSteps) * StepSeconds;
		FQuat Turn = Solid.End.GetRotation() * Solid.Start.GetRotation().Inverse();
		Turn.EnforceShortestArcWith(FQuat::Identity);
		const FVector Speed = (Solid.End.GetLocation() - Solid.Start.GetLocation()) / Seconds, Spin = Turn.ToRotationVector() / Seconds;
		// The rocking of a machine that stands and digs doesn't count.
		const bool bMoves = Speed.Size() + Spin.Size() * Solid.Size.X + FMath::Abs(Solid.BeltSpeed) > 0.05;
		Common.SolidSize[S] = FVector4f(Solid.Size, Solid.Friction);
		Common.SolidVelocity[S] = FVector4f(FVector3f(Speed), bMoves ? 1.f : 0.f);
		Common.SolidSpin[S] = FVector4f(FVector3f(Spin), 0.f);
	}
	if (Shells.Num() > 0)
	{
		const FSoilTeeth& Teeth = Shells[0].Shape.Teeth;
		check(Teeth.Y.Num() <= FSoilTeeth::MaxTeeth);
		Common.NumTeeth = Teeth.Y.Num();
		Common.ToothBaseX = Teeth.BaseX;
		Common.ToothLine = FVector4f(Teeth.Shoulder.X, Teeth.Shoulder.Y, Teeth.Tip.X, Teeth.Tip.Y);
		Common.ToothHalf = FVector4f(Teeth.ShoulderHalf.X, Teeth.ShoulderHalf.Y, Teeth.TipHalf.X, Teeth.TipHalf.Y);
		for (int32 I = 0; I < Teeth.Y.Num(); ++I)
		{
			Common.ToothY[I / 4][I % 4] = Teeth.Y[I];
		}
	}

	FRDGBufferRef ParticleBuffer = GraphBuilder.RegisterExternalBuffer(Particles);
	FRDGBufferRef TurnBuffer = GraphBuilder.RegisterExternalBuffer(Turns);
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

	const auto PoseShells = [&](double Alpha)
	{
		for (int32 S = 0; S < Shells.Num(); ++S)
		{
			const FSoilBucketMotion& Shell = Shells[S];
			const FQuat Rotation = FQuat::Slerp(Shell.Start.GetRotation(), Shell.End.GetRotation(), Alpha);
			Common.ShellCenter[S] = FVector4f(FVector3f(FMath::Lerp(Shell.Start.GetLocation(), Shell.End.GetLocation(), Alpha)), 0.f);
			Common.ShellAxisX[S] = FVector4f(FVector3f(Rotation.GetAxisX()), 0.f);
			Common.ShellAxisY[S] = FVector4f(FVector3f(Rotation.GetAxisY()), 0.f);
			Common.ShellAxisZ[S] = FVector4f(FVector3f(Rotation.GetAxisZ()), 0.f);
		}
		for (int32 S = 0; S < Solids.Num(); ++S)
		{
			const FSoilSolidMotion& Solid = Solids[S];
			const FQuat Rotation = FQuat::Slerp(Solid.Start.GetRotation(), Solid.End.GetRotation(), Alpha);
			Common.SolidCenter[S] = FVector4f(FVector3f(FMath::Lerp(Solid.Start.GetLocation(), Solid.End.GetLocation(), Alpha)), Solid.BeltSpeed);
			Common.SolidAxisX[S] = FVector4f(FVector3f(Rotation.GetAxisX()), 0.f);
			Common.SolidAxisY[S] = FVector4f(FVector3f(Rotation.GetAxisY()), 0.f);
			Common.SolidAxisZ[S] = FVector4f(FVector3f(Rotation.GetAxisZ()), 0.f);
		}
	};

	// Decide what is awake for this whole call. A block is four cells, further than soil gets in one frame.
	const auto MakeBlocks = [&](const TCHAR* Name) { return GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), NumBlocks), Name); };
	FRDGBufferRef AwakeBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), NumParticles), TEXT("VizDig.SoilAwake"));
	FRDGBufferRef SortedBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FSoilParticle), NumParticles), TEXT("VizDig.SoilSorted"));
	FRDGBufferRef SortedTurnBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), NumParticles), TEXT("VizDig.SoilSortedTurns"));
	// Every block that holds soil can end in a group that isn't full.
	FRDGBufferRef GroupBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FUintVector2), NumParticles / 64 + FMath::Min(NumBlocks, NumParticles)), TEXT("VizDig.SoilGroups"));
	FRDGBufferRef CellBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), NumBlocks * 64), TEXT("VizDig.SoilCellStart"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(CellBuffer), 0u);
	FRDGBufferRef MovingBuffer = MakeBlocks(TEXT("VizDig.SoilBlockMoving")), StateBuffer = MakeBlocks(TEXT("VizDig.SoilBlockState"));
	FRDGBufferRef WakeBuffer = GraphBuilder.RegisterExternalBuffer(BlockWake);
	FRDGBufferRef StepArgs = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateIndirectDesc(4), TEXT("VizDig.SoilStepArgs"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(MovingBuffer), 0u);
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(StepArgs, PF_R32_UINT), 0u);
	const FIntVector SortGroups = FComputeShaderUtils::GetGroupCount(Blocks, 4);
	PoseShells(1.0);
	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilMarkMovingCS::FParameters>();
		Parameters->Common = Common;
		Parameters->WakeSpeed = CVarWakeSpeed.GetValueOnRenderThread();
		Parameters->ShakeSpeed = CVarShakeSpeed.GetValueOnRenderThread();
		Parameters->ParticlesIn = GraphBuilder.CreateSRV(ParticleBuffer);
		Parameters->BlockMoving = GraphBuilder.CreateUAV(MovingBuffer);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("MarkMoving"), TShaderMapRef<FSoilMarkMovingCS>(ShaderMap), Parameters, ParticleGroups);
	}
	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilWakeBlocksCS::FParameters>();
		Parameters->Common = Common;
		Parameters->FrameMs = FMath::Max(1, FMath::RoundToInt(1000.f * NumSteps * StepSeconds));
		Parameters->WakeMs = Settings.bSleep ? 500 : MAX_int32;
		Parameters->BlockMovingIn = GraphBuilder.CreateSRV(MovingBuffer);
		Parameters->BlockWake = GraphBuilder.CreateUAV(WakeBuffer);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("WakeBlocks"), TShaderMapRef<FSoilWakeBlocksCS>(ShaderMap), Parameters, SortGroups);
	}
	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilSortBlocksCS::FParameters>();
		Parameters->Common = Common;
		Parameters->BlockWakeIn = GraphBuilder.CreateSRV(WakeBuffer);
		Parameters->BlockState = GraphBuilder.CreateUAV(StateBuffer);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("SortBlocks"), TShaderMapRef<FSoilSortBlocksCS>(ShaderMap), Parameters, SortGroups);
	}
	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilCountAwakeCS::FParameters>();
		Parameters->Common = Common;
		Parameters->BlockStateIn = GraphBuilder.CreateSRV(StateBuffer);
		Parameters->Particles = GraphBuilder.CreateUAV(ParticleBuffer);
		Parameters->CellStart = GraphBuilder.CreateUAV(CellBuffer);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("CountAwake"), TShaderMapRef<FSoilCountAwakeCS>(ShaderMap), Parameters, ParticleGroups);
	}
	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilPlaceCellsCS::FParameters>();
		Parameters->Common = Common;
		Parameters->CellStart = GraphBuilder.CreateUAV(CellBuffer);
		Parameters->Groups = GraphBuilder.CreateUAV(GroupBuffer);
		Parameters->StepArgs = GraphBuilder.CreateUAV(StepArgs, PF_R32_UINT);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("PlaceCells"), TShaderMapRef<FSoilPlaceCellsCS>(ShaderMap), Parameters, Blocks);
	}
	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilListAwakeCS::FParameters>();
		Parameters->Common = Common;
		Parameters->BlockStateIn = GraphBuilder.CreateSRV(StateBuffer);
		Parameters->ParticlesIn = GraphBuilder.CreateSRV(ParticleBuffer);
		Parameters->CellStart = GraphBuilder.CreateUAV(CellBuffer);
		Parameters->AwakeList = GraphBuilder.CreateUAV(AwakeBuffer);
		Parameters->TurnsIn = GraphBuilder.CreateSRV(TurnBuffer);
		Parameters->SortedParticles = GraphBuilder.CreateUAV(SortedBuffer);
		Parameters->SortedTurns = GraphBuilder.CreateUAV(SortedTurnBuffer);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("ListAwake"), TShaderMapRef<FSoilListAwakeCS>(ShaderMap), Parameters, ParticleGroups);
	}
	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilFinishListsCS::FParameters>();
		Parameters->StepArgs = GraphBuilder.CreateUAV(StepArgs, PF_R32_UINT);
		Parameters->ShellLoad = GraphBuilder.CreateUAV(TotalsBuffer);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("FinishLists"), TShaderMapRef<FSoilFinishListsCS>(ShaderMap), Parameters, FIntVector(1, 1, 1));
	}

	for (int32 Step = 0; Step < NumSteps; ++Step)
	{
		PoseShells(double(Step + 1) / NumSteps);
		{
			auto* Parameters = GraphBuilder.AllocParameters<FSoilParticlesToGridCS::FParameters>();
			Parameters->Common = Common;
			Parameters->ParticlesIn = GraphBuilder.CreateSRV(SortedBuffer);
			Parameters->GridFixed = GraphBuilder.CreateUAV(FixedBuffer);
			Parameters->BlockUsed = GraphBuilder.CreateUAV(UsedBuffer);
			Parameters->GroupsIn = GraphBuilder.CreateSRV(GroupBuffer);
			Parameters->Args = StepArgs;
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("ParticlesToGrid"), ToGrid, Parameters, StepArgs, 0);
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
			Parameters->BlockStateIn = GraphBuilder.CreateSRV(StateBuffer);
			Parameters->Args = ArgsBuffer;
			Parameters->ShellLoad = GraphBuilder.CreateUAV(TotalsBuffer);
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("UpdateGrid"), UpdateGrid, Parameters, ArgsBuffer, 0);
		}
		{
			auto* Parameters = GraphBuilder.AllocParameters<FSoilGridToParticlesCS::FParameters>();
			Parameters->Common = Common;
			Parameters->Particles = GraphBuilder.CreateUAV(SortedBuffer);
			Parameters->Turns = GraphBuilder.CreateUAV(SortedTurnBuffer);
			Parameters->GridVelocityIn = GraphBuilder.CreateSRV(VelocityBuffer);
			Parameters->ShellLoad = GraphBuilder.CreateUAV(TotalsBuffer);
			Parameters->ListIn = GraphBuilder.CreateSRV(AwakeBuffer);
			Parameters->GroupsIn = GraphBuilder.CreateSRV(GroupBuffer);
			Parameters->Args = StepArgs;
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("GridToParticles"), ToParticles, Parameters, StepArgs, 0);
		}
	}

	{
		auto* Parameters = GraphBuilder.AllocParameters<FSoilReturnAwakeCS::FParameters>();
		Parameters->Common = Common;
		Parameters->ParticlesIn = GraphBuilder.CreateSRV(SortedBuffer);
		Parameters->TurnsIn = GraphBuilder.CreateSRV(SortedTurnBuffer);
		Parameters->ListIn = GraphBuilder.CreateSRV(AwakeBuffer);
		Parameters->GroupsIn = GraphBuilder.CreateSRV(GroupBuffer);
		Parameters->Particles = GraphBuilder.CreateUAV(ParticleBuffer);
		Parameters->Turns = GraphBuilder.CreateUAV(TurnBuffer);
		Parameters->Args = StepArgs;
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("ReturnAwake"), TShaderMapRef<FSoilReturnAwakeCS>(ShaderMap), Parameters, StepArgs, 0);
	}

	if (bScanSurface && Settings.bHasPit)
	{
		// Common still holds the shells where the last step left them.
		const FIntVector Size = Settings.SurfaceSize();
		FRDGBufferRef SurfaceBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), Settings.SurfaceCount()), TEXT("VizDig.SoilSurface"));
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
