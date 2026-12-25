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
	END_SHADER_PARAMETER_STRUCT()
};

IMPLEMENT_GLOBAL_SHADER(FSoilParticlesToGridCS, "/VizDigSoil/Private/SoilMpm.usf", "ParticlesToGridCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilUpdateGridCS, "/VizDigSoil/Private/SoilMpm.usf", "UpdateGridCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSoilGridToParticlesCS, "/VizDigSoil/Private/SoilMpm.usf", "GridToParticlesCS", SF_Compute);

float FSoilMpmSettings::MaxTimeStep(float MaxSpeedMS) const
{
	const float PWaveModulus = YoungsModulusPa * (1.f - PoissonRatio) / ((1.f + PoissonRatio) * (1.f - 2.f * PoissonRatio));
	return 0.4f * CellSizeM / (FMath::Sqrt(PWaveModulus / DensityKgM3) + MaxSpeedMS);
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
}

void FSoilMpmSolver::AddSteps(FRDGBuilder& GraphBuilder, int32 NumSteps, float StepSeconds)
{
	check(IsInRenderingThread() && Particles.IsValid());
	RDG_EVENT_SCOPE(GraphBuilder, "VizDigSoil");

	const float SinPhi = FMath::Sin(FMath::DegreesToRadians(Settings.FrictionAngleDeg));
	FSoilMpmParameters Common;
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

	FRDGBufferRef ParticleBuffer = GraphBuilder.RegisterExternalBuffer(Particles);
	FRDGBufferRef FixedBuffer = GraphBuilder.RegisterExternalBuffer(GridFixed);
	const int32 NumNodes = Settings.GridSize.X * Settings.GridSize.Y * Settings.GridSize.Z;
	FRDGBufferRef VelocityBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), NumNodes), TEXT("VizDig.SoilGridVelocity"));

	const FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
	const TShaderMapRef<FSoilParticlesToGridCS> ToGrid(ShaderMap);
	const TShaderMapRef<FSoilUpdateGridCS> UpdateGrid(ShaderMap);
	const TShaderMapRef<FSoilGridToParticlesCS> ToParticles(ShaderMap);
	const FIntVector ParticleGroups(FMath::DivideAndRoundUp(NumParticles, 64), 1, 1);
	const FIntVector GridGroups = FComputeShaderUtils::GetGroupCount(Settings.GridSize, 4);

	for (int32 Step = 0; Step < NumSteps; ++Step)
	{
		{
			auto* Parameters = GraphBuilder.AllocParameters<FSoilParticlesToGridCS::FParameters>();
			Parameters->Common = Common;
			Parameters->ParticlesIn = GraphBuilder.CreateSRV(ParticleBuffer);
			Parameters->GridFixed = GraphBuilder.CreateUAV(FixedBuffer);
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("ParticlesToGrid"), ToGrid, Parameters, ParticleGroups);
		}
		{
			auto* Parameters = GraphBuilder.AllocParameters<FSoilUpdateGridCS::FParameters>();
			Parameters->Common = Common;
			Parameters->GridFixed = GraphBuilder.CreateUAV(FixedBuffer);
			Parameters->GridVelocity = GraphBuilder.CreateUAV(VelocityBuffer);
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("UpdateGrid"), UpdateGrid, Parameters, GridGroups);
		}
		{
			auto* Parameters = GraphBuilder.AllocParameters<FSoilGridToParticlesCS::FParameters>();
			Parameters->Common = Common;
			Parameters->Particles = GraphBuilder.CreateUAV(ParticleBuffer);
			Parameters->GridVelocityIn = GraphBuilder.CreateSRV(VelocityBuffer);
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("GridToParticles"), ToParticles, Parameters, ParticleGroups);
		}
	}
}
