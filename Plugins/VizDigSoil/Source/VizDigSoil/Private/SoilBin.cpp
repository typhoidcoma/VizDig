#include "SoilBin.h"

#include "Components/StaticMeshComponent.h"
#include "DynamicRHI.h"
#include "Engine/StaticMesh.h"
#include "GlobalShader.h"
#include "HAL/IConsoleManager.h"
#include "LocalVertexFactory.h"
#include "Materials/Material.h"
#include "Materials/MaterialRenderProxy.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveUniformShaderParametersBuilder.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderResource.h"
#include "SceneManagement.h"
#include "ShaderParameterStruct.h"
#include "SoilDemoPath.h"
#include "SoilMpmSolver.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogVizDigSoil, Log, All);

static TAutoConsoleVariable<int32> CVarSoilSimulate(TEXT("VizDig.Soil.Simulate"), 1, TEXT("Run the soil solver."));
static TAutoConsoleVariable<int32> CVarSoilDraw(TEXT("VizDig.Soil.Draw"), 1, TEXT("Draw soil."), ECVF_RenderThreadSafe);

class FSoilBuildClodsCS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FSoilBuildClodsCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilBuildClodsCS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, NumParticles)
		SHADER_PARAMETER(float, RadiusCm)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSoilParticle>, ParticlesIn)
		SHADER_PARAMETER_UAV(RWBuffer<float>, OutPositions)
		SHADER_PARAMETER_UAV(RWBuffer<uint>, OutTangents)
		SHADER_PARAMETER_UAV(RWBuffer<uint>, OutColors)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM6);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSoilBuildClodsCS, "/VizDigSoil/Private/SoilClods.usf", "BuildClodsCS", SF_Compute);

/** A vertex buffer that compute shaders write and the vertex factory reads. */
class FSoilVertexBuffer : public FVertexBuffer
{
public:
	FSoilVertexBuffer(const TCHAR* InName, uint32 InBytes, EPixelFormat InReadFormat, EPixelFormat InWriteFormat)
		: Name(InName), Bytes(InBytes), ReadFormat(InReadFormat), WriteFormat(InWriteFormat) {}

	virtual void InitRHI(FRHICommandListBase& RHICmdList) override
	{
		VertexBufferRHI = RHICmdList.CreateBuffer(FRHIBufferCreateDesc::CreateVertex(Name, Bytes)
			.AddUsage(EBufferUsageFlags::Static | EBufferUsageFlags::UnorderedAccess | EBufferUsageFlags::ShaderResource)
			.SetInitialState(ERHIAccess::VertexOrIndexBuffer | ERHIAccess::SRVMask));
		ReadView = RHICmdList.CreateShaderResourceView(VertexBufferRHI, FRHIViewDesc::CreateBufferSRV().SetType(FRHIViewDesc::EBufferType::Typed).SetFormat(ReadFormat));
		WriteView = RHICmdList.CreateUnorderedAccessView(VertexBufferRHI, FRHIViewDesc::CreateBufferUAV().SetType(FRHIViewDesc::EBufferType::Typed).SetFormat(WriteFormat));
	}

	virtual void ReleaseRHI() override
	{
		ReadView.SafeRelease();
		WriteView.SafeRelease();
		FVertexBuffer::ReleaseRHI();
	}

	FShaderResourceViewRHIRef ReadView;
	FUnorderedAccessViewRHIRef WriteView;

private:
	const TCHAR* Name;
	uint32 Bytes;
	EPixelFormat ReadFormat;
	EPixelFormat WriteFormat;
};

class FSoilIndexBuffer : public FIndexBuffer
{
public:
	explicit FSoilIndexBuffer(int32 InNumClods) : NumClods(InNumClods) {}

	virtual void InitRHI(FRHICommandListBase& RHICmdList) override
	{
		// Vertices are -X +X -Y +Y -Z +Z.
		static const uint32 Faces[24] = { 1, 5, 3, 3, 5, 0, 0, 5, 2, 2, 5, 1, 3, 4, 1, 0, 4, 3, 2, 4, 0, 1, 4, 2 };
		TArray<uint32> Indices;
		Indices.SetNumUninitialized(NumClods * 24);
		for (int32 I = 0; I < Indices.Num(); ++I)
		{
			Indices[I] = (I / 24) * 6 + Faces[I % 24];
		}
		const uint32 Bytes = Indices.Num() * sizeof(uint32);
		IndexBufferRHI = RHICmdList.CreateBuffer(FRHIBufferCreateDesc::CreateIndex<uint32>(TEXT("VizDig.SoilIndices"), Indices.Num())
			.AddUsage(EBufferUsageFlags::Static)
			.SetInitialState(ERHIAccess::VertexOrIndexBuffer | ERHIAccess::SRVMask));
		void* Data = RHICmdList.LockBuffer(IndexBufferRHI, 0, Bytes, RLM_WriteOnly);
		FMemory::Memcpy(Data, Indices.GetData(), Bytes);
		RHICmdList.UnlockBuffer(IndexBufferRHI);
	}

private:
	int32 NumClods;
};

/** Solver and mesh buffers. Shared by the component and its proxy, used only on the render thread after creation. */
class FSoilRenderState
{
public:
	FSoilRenderState(const FSoilMpmSettings& InSettings, TArray<FSoilParticle>&& InInitial)
		: Settings(InSettings)
		, Initial(MoveTemp(InInitial))
		, NumClods(Initial.Num())
		, Positions(TEXT("VizDig.SoilPositions"), NumClods * 6 * 12, PF_R32_FLOAT, PF_R32_FLOAT)
		, Tangents(TEXT("VizDig.SoilTangents"), NumClods * 6 * 8, PF_R8G8B8A8_SNORM, PF_R32_UINT)
		, Colors(TEXT("VizDig.SoilColors"), NumClods * 6 * 4, PF_R8G8B8A8, PF_R32_UINT)
		, Indices(NumClods)
	{
	}

	void Init(FRHICommandListImmediate& RHICmdList)
	{
		Positions.InitResource(RHICmdList);
		Tangents.InitResource(RHICmdList);
		Colors.InitResource(RHICmdList);
		Indices.InitResource(RHICmdList);
		{
			FRDGBuilder GraphBuilder(RHICmdList);
			Solver.Initialize(GraphBuilder, Settings, Initial);
			GraphBuilder.Execute();
		}
		Initial.Empty();
		Update(RHICmdList, 0, 0.f, nullptr);
	}

	void Release()
	{
		Positions.ReleaseResource();
		Tangents.ReleaseResource();
		Colors.ReleaseResource();
		Indices.ReleaseResource();
	}

	void Update(FRHICommandListImmediate& RHICmdList, int32 NumSteps, float StepSeconds, const FSoilBucketMotion* Bucket)
	{
		constexpr ERHIAccess Drawn = ERHIAccess::VertexOrIndexBuffer | ERHIAccess::SRVMask;
		const auto Move = [&](ERHIAccess From, ERHIAccess To)
		{
			RHICmdList.Transition({
				FRHITransitionInfo(Positions.VertexBufferRHI, From, To),
				FRHITransitionInfo(Tangents.VertexBufferRHI, From, To),
				FRHITransitionInfo(Colors.VertexBufferRHI, From, To) });
		};
		Move(Drawn, ERHIAccess::UAVCompute);
		{
			FRDGBuilder GraphBuilder(RHICmdList);
			if (NumSteps > 0)
			{
				Solver.AddSteps(GraphBuilder, NumSteps, StepSeconds, Bucket);
			}
			auto* Parameters = GraphBuilder.AllocParameters<FSoilBuildClodsCS::FParameters>();
			Parameters->NumParticles = NumClods;
			Parameters->RadiusCm = Settings.CellSizeM * 100.f * 0.36f;
			Parameters->ParticlesIn = GraphBuilder.CreateSRV(GraphBuilder.RegisterExternalBuffer(Solver.GetParticles()));
			Parameters->OutPositions = Positions.WriteView;
			Parameters->OutTangents = Tangents.WriteView;
			Parameters->OutColors = Colors.WriteView;
			const TShaderMapRef<FSoilBuildClodsCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("VizDigSoilClods"), ERDGPassFlags::Compute | ERDGPassFlags::NeverCull, Shader, Parameters,
				FIntVector(FMath::DivideAndRoundUp(NumClods, 64), 1, 1));
			GraphBuilder.Execute();
		}
		Move(ERHIAccess::UAVCompute, Drawn);
	}

	const FSoilMpmSettings Settings;
	TArray<FSoilParticle> Initial;
	const int32 NumClods;
	FSoilMpmSolver Solver;
	FSoilVertexBuffer Positions;
	FSoilVertexBuffer Tangents;
	FSoilVertexBuffer Colors;
	FSoilIndexBuffer Indices;
};

class FSoilSceneProxy final : public FPrimitiveSceneProxy
{
public:
	FSoilSceneProxy(const USoilComponent* Component, TSharedPtr<FSoilRenderState, ESPMode::ThreadSafe> InState)
		: FPrimitiveSceneProxy(Component)
		, State(InState)
		, Factory(GetScene().GetFeatureLevel(), "FSoilSceneProxy")
		, Material(Component->SoilMaterial ? Component->SoilMaterial.Get() : UMaterial::GetDefaultMaterial(MD_Surface))
		, Relevance(Material->GetRelevance_Concurrent(GetScene().GetShaderPlatform()))
	{
		bVerifyUsedMaterials = false;
	}

	virtual void CreateRenderThreadResources(FRHICommandListBase& RHICmdList) override
	{
		FLocalVertexFactory::FDataType Data;
		Data.PositionComponent = FVertexStreamComponent(&State->Positions, 0, 12, VET_Float3);
		Data.PositionComponentSRV = State->Positions.ReadView;
		Data.TangentBasisComponents[0] = FVertexStreamComponent(&State->Tangents, 0, 8, VET_PackedNormal, EVertexStreamUsage::ManualFetch);
		Data.TangentBasisComponents[1] = FVertexStreamComponent(&State->Tangents, 4, 8, VET_PackedNormal, EVertexStreamUsage::ManualFetch);
		Data.TangentsSRV = State->Tangents.ReadView;
		Data.ColorComponent = FVertexStreamComponent(&State->Colors, 0, 4, VET_Color, EVertexStreamUsage::ManualFetch);
		Data.ColorComponentsSRV = State->Colors.ReadView;
		Data.TextureCoordinatesSRV = GNullColorVertexBuffer.VertexBufferSRV;
		Factory.SetData(RHICmdList, Data);
		Factory.InitResource(RHICmdList);
	}

	virtual ~FSoilSceneProxy() override
	{
		Factory.ReleaseResource();
	}

	virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily, uint32 VisibilityMap, FMeshElementCollector& Collector) const override
	{
		for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ++ViewIndex)
		{
			if ((VisibilityMap & (1 << ViewIndex)) == 0)
			{
				continue;
			}
			FDynamicPrimitiveUniformBuffer& Uniforms = Collector.AllocateOneFrameResource<FDynamicPrimitiveUniformBuffer>();
			FPrimitiveUniformShaderParametersBuilder Builder;
			BuildUniformShaderParameters(Builder);
			Uniforms.Set(Collector.GetRHICommandList(), Builder);

			FMeshBatch& Mesh = Collector.AllocateMesh();
			Mesh.VertexFactory = &Factory;
			Mesh.MaterialRenderProxy = Material->GetRenderProxy();
			Mesh.Type = PT_TriangleList;
			Mesh.DepthPriorityGroup = SDPG_World;
			Mesh.ReverseCulling = IsLocalToWorldDeterminantNegative();
			FMeshBatchElement& Element = Mesh.Elements[0];
			Element.IndexBuffer = &State->Indices;
			Element.PrimitiveUniformBufferResource = &Uniforms.UniformBuffer;
			Element.FirstIndex = 0;
			Element.NumPrimitives = State->NumClods * 8;
			Element.MinVertexIndex = 0;
			Element.MaxVertexIndex = State->NumClods * 6 - 1;
			Collector.AddMesh(ViewIndex, Mesh);
		}
	}

	virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override
	{
		FPrimitiveViewRelevance Result;
		Result.bDrawRelevance = IsShown(View) && CVarSoilDraw.GetValueOnRenderThread() != 0;
		Result.bShadowRelevance = IsShadowCast(View) && CVarSoilDraw.GetValueOnRenderThread() != 0;
		Result.bDynamicRelevance = true;
		Result.bRenderInMainPass = ShouldRenderInMainPass();
		Relevance.SetPrimitiveViewRelevance(Result);
		return Result;
	}

	virtual SIZE_T GetTypeHash() const override
	{
		static size_t UniquePointer;
		return reinterpret_cast<SIZE_T>(&UniquePointer);
	}

	virtual uint32 GetMemoryFootprint() const override { return sizeof(*this) + GetAllocatedSize(); }

private:
	TSharedPtr<FSoilRenderState, ESPMode::ThreadSafe> State;
	FLocalVertexFactory Factory;
	UMaterialInterface* Material;
	FMaterialRelevance Relevance;
};

namespace
{
	FSoilMpmSettings BinSettings()
	{
		FSoilMpmSettings Settings;
		Settings.GridSize = FIntVector(64, 36, 44);
		return Settings;
	}
}

USoilComponent::USoilComponent()
{
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	Mobility = EComponentMobility::Movable;
}

void USoilComponent::OnRegister()
{
	if (!State.IsValid() && FApp::CanEverRender() && !IsTemplate())
	{
		FSoilMpmSettings Settings = BinSettings();
		Settings.FrictionAngleDeg = FrictionAngle;
		TArray<FSoilParticle> Particles = VizDigSoilDemo::MakeBlock(Settings, FVector3f(4.56f, 2.32f, 0.96f));
		const float Floor = FSoilMpmSolver::Border * Settings.CellSizeM;
		for (FSoilParticle& P : Particles)
		{
			P.Pad = 1.f - FMath::Clamp((P.Position.Z - Floor) / 0.96f, 0.f, 1.f);
		}
		NumParticles = Particles.Num();
		State = MakeShared<FSoilRenderState, ESPMode::ThreadSafe>(Settings, MoveTemp(Particles));
		ENQUEUE_RENDER_COMMAND(VizDigSoilInit)([State = State](FRHICommandListImmediate& RHICmdList) { State->Init(RHICmdList); });
	}
	Super::OnRegister();
}

void USoilComponent::OnUnregister()
{
	Super::OnUnregister();
	if (State.IsValid())
	{
		// The proxy is removed by an earlier render command, so this runs after its last use.
		ENQUEUE_RENDER_COMMAND(VizDigSoilRelease)([State = MoveTemp(State)](FRHICommandListImmediate&) { State->Release(); });
		State.Reset();
	}
}

void USoilComponent::Advance(float Seconds, const FTransform& BucketStart, const FTransform& BucketEnd)
{
	if (!State.IsValid() || Seconds <= 0.f || CVarSoilSimulate.GetValueOnGameThread() == 0)
	{
		return;
	}
	FSoilBucketMotion Motion;
	Motion.Start = BucketStart;
	Motion.End = BucketEnd;
	const int32 Steps = FMath::CeilToInt(Seconds / State->Settings.MaxTimeStep());
	ENQUEUE_RENDER_COMMAND(VizDigSoilUpdate)([State = State, Motion, Steps, Seconds](FRHICommandListImmediate& RHICmdList)
	{
		State->Update(RHICmdList, Steps, Seconds / Steps, &Motion);
	});
}

FPrimitiveSceneProxy* USoilComponent::CreateSceneProxy()
{
	return State.IsValid() ? new FSoilSceneProxy(this, State) : nullptr;
}

FBoxSphereBounds USoilComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	const FSoilMpmSettings Settings = BinSettings();
	return FBoxSphereBounds(FBox(FVector::ZeroVector, FVector(Settings.GridSize) * Settings.CellSizeM * 100.0)).TransformBy(LocalToWorld);
}

void USoilComponent::GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials) const
{
	if (SoilMaterial)
	{
		OutMaterials.Add(SoilMaterial);
	}
}

ASoilBin::ASoilBin()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Soil = CreateDefaultSubobject<USoilComponent>(TEXT("Soil"));
	Soil->SetupAttachment(RootComponent);
	// The solver's floor sits three cells above its domain corner. Put that floor on the actor's origin.
	const FSoilMpmSettings Settings = BinSettings();
	const double Cm = Settings.CellSizeM * 100.0;
	const double Edge = FSoilMpmSolver::Border * Cm;
	Soil->SetRelativeLocation(FVector(0, 0, 1.0 - Edge));

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube"));
	const auto AddPlate = [&](const FString& Name, USceneComponent* Parent, const FVector& Centre, const FVector& Size)
	{
		UStaticMeshComponent* Plate = CreateDefaultSubobject<UStaticMeshComponent>(*Name);
		Plate->SetupAttachment(Parent);
		Plate->SetStaticMesh(Cube.Object);
		Plate->SetRelativeLocation(Centre);
		Plate->SetRelativeScale3D(Size / 100.0);
		Plate->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		return Plate;
	};

	Bucket = CreateDefaultSubobject<USceneComponent>(TEXT("Bucket"));
	Bucket->SetupAttachment(Soil);
	Bucket->SetRelativeTransform(FTransform(FQuat(VizDigSoilDemo::BucketPose(0.0, 0.0).GetRotation()), VizDigSoilDemo::BucketPose(0.0, 1.44).GetLocation() * 100.0));
	const FSoilBucketMotion Shape;
	const FVector H = FVector(Shape.HalfCavityM) * 100.0;
	const double W = Shape.WallM * 100.0;
	BucketPlates.Add(AddPlate(TEXT("BucketBack"), Bucket, FVector(-H.X - W / 2, 0, 0), FVector(W, 2 * (H.Y + W), 2 * (H.Z + W))));
	BucketPlates.Add(AddPlate(TEXT("BucketLeft"), Bucket, FVector(0, -H.Y - W / 2, 0), FVector(2 * H.X, W, 2 * (H.Z + W))));
	BucketPlates.Add(AddPlate(TEXT("BucketRight"), Bucket, FVector(0, H.Y + W / 2, 0), FVector(2 * H.X, W, 2 * (H.Z + W))));
	BucketPlates.Add(AddPlate(TEXT("BucketTop"), Bucket, FVector(0, 0, H.Z + W / 2), FVector(2 * H.X, 2 * H.Y, W)));
	BucketPlates.Add(AddPlate(TEXT("BucketBottom"), Bucket, FVector(0, 0, -H.Z - W / 2), FVector(2 * H.X, 2 * H.Y, W)));

	// Low walls where the solver's domain ends.
	const FVector Size = FVector(Settings.GridSize) * Cm;
	const double X0 = Edge - 5, X1 = Size.X - Edge, Y0 = Edge - 5, Y1 = Size.Y - Edge, T = 8, Z = 104;
	BinWalls.Add(AddPlate(TEXT("BinNear"), RootComponent, FVector((X0 + X1) / 2, Y0 - T / 2, Z / 2), FVector(X1 - X0 + 2 * T, T, Z)));
	BinWalls.Add(AddPlate(TEXT("BinFar"), RootComponent, FVector((X0 + X1) / 2, Y1 + T / 2, Z / 2), FVector(X1 - X0 + 2 * T, T, Z)));
	BinWalls.Add(AddPlate(TEXT("BinBack"), RootComponent, FVector(X0 - T / 2, (Y0 + Y1) / 2, Z / 2), FVector(T, Y1 - Y0, Z)));
	BinWalls.Add(AddPlate(TEXT("BinFront"), RootComponent, FVector(X1 + T / 2, (Y0 + Y1) / 2, Z / 2), FVector(T, Y1 - Y0, Z)));
}

void ASoilBin::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	using namespace VizDigSoilDemo;

	// Below 30 fps the soil runs slower than real time instead of taking ever longer steps.
	const double Step = FMath::Min(double(DeltaSeconds), 1.0 / 30.0);
	const double CentreY = 0.5 * BinSettings().GridSize.Y * BinSettings().CellSizeM;
	const double Next = FMath::Min(LoopTime + Step, LoopEnd);
	const FTransform Start = BucketPose(LoopTime, CentreY);
	const FTransform End = BucketPose(Next, CentreY);
	Soil->Advance(float(Next - LoopTime), Start, End);
	LoopTime = Next >= LoopEnd ? 0.0 : Next;
	Bucket->SetRelativeLocationAndRotation(End.GetLocation() * 100.0, End.GetRotation());

	ReportTime += DeltaSeconds;
	ReportGpuMs += FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
	if (++ReportFrames && ReportTime >= 5.0)
	{
		UE_LOG(LogVizDigSoil, Display, TEXT("SOIL live fps=%.1f frame_ms=%.2f gpu_ms=%.2f particles=%d simulate=%d draw=%d"),
			ReportFrames / ReportTime, 1000.0 * ReportTime / ReportFrames, ReportGpuMs / ReportFrames, Soil->GetNumParticles(),
			CVarSoilSimulate.GetValueOnGameThread(), CVarSoilDraw.GetValueOnGameThread());
		ReportTime = ReportGpuMs = 0.0;
		ReportFrames = 0;
	}
}
