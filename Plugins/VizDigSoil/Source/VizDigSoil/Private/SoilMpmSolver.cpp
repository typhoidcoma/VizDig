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
	SHADER_PARAMETER(uint32, HasBucket)
	SHADER_PARAMETER(uint32, NumBucketEdges)
	SHADER_PARAMETER_ARRAY(FVector4f, BucketEdges, [FSoilBucketShape::MaxEdges])
	SHADER_PARAMETER(FVector4f, BucketMouth)
	SHADER_PARAMETER(float, BucketHalfWidth)
	SHADER_PARAMETER(float, BucketRadius)
	SHADER_PARAMETER(FVector3f, BucketCenter)
	SHADER_PARAMETER(FVector3f, BucketAxisX)
	SHADER_PARAMETER(FVector3f, BucketAxisY)
	SHADER_PARAMETER(FVector3f, BucketAxisZ)
	SHADER_PARAMETER(FVector3f, BucketVelocity)
	SHADER_PARAMETER(FVector3f, BucketSpin)
	SHADER_PARAMETER(float, BucketWall)
	SHADER_PARAMETER(float, BucketFriction)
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
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<int>, BucketLoad)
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
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<int>, BucketLoad)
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
}

void FSoilMpmSolver::AddSteps(FRDGBuilder& GraphBuilder, int32 NumSteps, float StepSeconds, const FSoilBucketMotion* Bucket)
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
	Common.HasBucket = Bucket ? 1 : 0;
	Common.BucketCenter = Common.BucketVelocity = Common.BucketSpin = FVector3f::ZeroVector;
	Common.HasPit = Settings.bHasPit ? 1 : 0;
	Common.GroundZ = Settings.GroundM;
	Common.PitRect = FVector4f(Settings.PitMinM.X, Settings.PitMinM.Y, Settings.PitMaxM.X, Settings.PitMaxM.Y);
	Common.NumBucketEdges = 0;
	Common.BucketMouth = FVector4f(ForceInitToZero);
	Common.BucketHalfWidth = Common.BucketRadius = 0.f;
	for (FVector4f& Edge : Common.BucketEdges)
	{
		Edge = FVector4f(ForceInitToZero);
	}
	Common.BucketAxisX = FVector3f::XAxisVector;
	Common.BucketAxisY = FVector3f::YAxisVector;
	Common.BucketAxisZ = FVector3f::ZAxisVector;
	Common.BucketWall = Common.BucketFriction = 0.f;
	if (Bucket)
	{
		const double Seconds = double(NumSteps) * StepSeconds;
		FQuat Turn = Bucket->End.GetRotation() * Bucket->Start.GetRotation().Inverse();
		Turn.EnforceShortestArcWith(FQuat::Identity);
		Common.BucketVelocity = FVector3f((Bucket->End.GetLocation() - Bucket->Start.GetLocation()) / Seconds);
		Common.BucketSpin = FVector3f(Turn.ToRotationVector() / Seconds);
		Common.NumBucketEdges = Bucket->Shape.Edges.Num();
		for (int32 I = 0; I < Bucket->Shape.Edges.Num(); ++I)
		{
			Common.BucketEdges[I] = Bucket->Shape.Edges[I];
		}
		Common.BucketMouth = Bucket->Shape.Mouth;
		Common.BucketHalfWidth = Bucket->Shape.HalfWidth;
		Common.BucketRadius = Bucket->Shape.Radius;
		Common.BucketWall = Bucket->WallM;
		Common.BucketFriction = Bucket->Friction;
	}

	FRDGBufferRef ParticleBuffer = GraphBuilder.RegisterExternalBuffer(Particles);
	FRDGBufferRef FixedBuffer = GraphBuilder.RegisterExternalBuffer(GridFixed);
	const int32 NumNodes = Settings.GridSize.X * Settings.GridSize.Y * Settings.GridSize.Z;
	FRDGBufferRef VelocityBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), NumNodes), TEXT("VizDig.SoilGridVelocity"));

	FRDGBufferRef TotalsBuffer = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(int32), sizeof(FSoilBucketTotals) / sizeof(int32)), TEXT("VizDig.SoilBucketTotals"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(TotalsBuffer), 0u);
	BucketTotals = GraphBuilder.ConvertToExternalBuffer(TotalsBuffer);

	const FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
	const TShaderMapRef<FSoilParticlesToGridCS> ToGrid(ShaderMap);
	const TShaderMapRef<FSoilUpdateGridCS> UpdateGrid(ShaderMap);
	const TShaderMapRef<FSoilGridToParticlesCS> ToParticles(ShaderMap);
	const FIntVector ParticleGroups(FMath::DivideAndRoundUp(NumParticles, 64), 1, 1);
	const FIntVector GridGroups = FComputeShaderUtils::GetGroupCount(Settings.GridSize, 4);

	for (int32 Step = 0; Step < NumSteps; ++Step)
	{
		if (Bucket)
		{
			const double Alpha = double(Step + 1) / NumSteps;
			const FQuat Rotation = FQuat::Slerp(Bucket->Start.GetRotation(), Bucket->End.GetRotation(), Alpha);
			Common.BucketCenter = FVector3f(FMath::Lerp(Bucket->Start.GetLocation(), Bucket->End.GetLocation(), Alpha));
			Common.BucketAxisX = FVector3f(Rotation.GetAxisX());
			Common.BucketAxisY = FVector3f(Rotation.GetAxisY());
			Common.BucketAxisZ = FVector3f(Rotation.GetAxisZ());
		}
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
			Parameters->BucketLoad = GraphBuilder.CreateUAV(TotalsBuffer);
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("UpdateGrid"), UpdateGrid, Parameters, GridGroups);
		}
		{
			auto* Parameters = GraphBuilder.AllocParameters<FSoilGridToParticlesCS::FParameters>();
			Parameters->Common = Common;
			Parameters->Particles = GraphBuilder.CreateUAV(ParticleBuffer);
			Parameters->GridVelocityIn = GraphBuilder.CreateSRV(VelocityBuffer);
			Parameters->BucketLoad = GraphBuilder.CreateUAV(TotalsBuffer);
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("GridToParticles"), ToParticles, Parameters, ParticleGroups);
		}
	}
}
