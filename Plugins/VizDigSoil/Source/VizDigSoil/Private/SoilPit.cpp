#include "SoilPit.h"

#include "Components/DecalComponent.h"
#include "Components/StaticMeshComponent.h"
#include "DynamicRHI.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "GlobalShader.h"
#include "HAL/IConsoleManager.h"
#include "LocalVertexFactory.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialRenderProxy.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveUniformShaderParametersBuilder.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderResource.h"
#include "RHIGPUReadback.h"
#include "SceneManagement.h"
#include "ShaderParameterStruct.h"
#include "SoilMpmSolver.h"
#include "SoilStart.h"
#include "TextureResource.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogVizDigSoil, Log, All);

static TAutoConsoleVariable<int32> CVarSoilSimulate(TEXT("VizDig.Soil.Simulate"), 1, TEXT("Run the soil solver."));
static TAutoConsoleVariable<int32> CVarSoilShadows(TEXT("VizDig.Soil.Shadows"), 1, TEXT("Let the dirt cast shadows."), ECVF_RenderThreadSafe);
static TAutoConsoleVariable<int32> CVarSoilView(TEXT("VizDig.Soil.View"), 0, TEXT("1 colors the dirt by what the solver is doing with it. Gray: asleep, not simulated. Blue to yellow: awake, from still to 3 m/s."), ECVF_RenderThreadSafe);
static TAutoConsoleVariable<int32> CVarSoilDraw(TEXT("VizDig.Soil.Draw"), 1, TEXT("Draw soil."), ECVF_RenderThreadSafe);

class FSoilBuildClodsCS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FSoilBuildClodsCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilBuildClodsCS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, ClodsPerParticle)
		SHADER_PARAMETER(float, SpacingCm)
		SHADER_PARAMETER(FVector3f, OriginCm)
		SHADER_PARAMETER(float, MovedSeconds)
		SHADER_PARAMETER(uint32, SolverView)
		SHADER_PARAMETER(FUintVector3, WakeBlocks)
		SHADER_PARAMETER(float, BlockSizeM)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, BlockWakeIn)
		SHADER_PARAMETER(uint32, NumShells)
		SHADER_PARAMETER_ARRAY(FVector4f, ShellPlanes, [FSoilMpmSolver::MaxShells * FSoilBucketShape::MaxPlanes])
		SHADER_PARAMETER_ARRAY(FUintVector4, ShellCounts, [FSoilMpmSolver::MaxShells])
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSoilParticle>, ParticlesIn)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, TurnsIn)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, ShownList)
		SHADER_PARAMETER_RDG_BUFFER_SRV(Buffer<uint>, ShownArgsIn)
		RDG_BUFFER_ACCESS(Args, ERHIAccess::IndirectArgs)
		SHADER_PARAMETER_UAV(RWBuffer<float>, OutPositions)
		SHADER_PARAMETER_UAV(RWBuffer<float>, OutCasters)
		SHADER_PARAMETER_UAV(RWBuffer<uint>, OutTangents)
		SHADER_PARAMETER_UAV(RWBuffer<uint>, OutColors)
		SHADER_PARAMETER_UAV(RWBuffer<uint>, OutMotion)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM6);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSoilBuildClodsCS, "/VizDigSoil/Private/SoilClods.usf", "BuildClodsCS", SF_Compute);

class FSoilClodDrawArgsCS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FSoilClodDrawArgsCS);
	SHADER_USE_PARAMETER_STRUCT(FSoilClodDrawArgsCS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, ClodsPerParticle)
		SHADER_PARAMETER_RDG_BUFFER_SRV(Buffer<uint>, ShownArgsIn)
		SHADER_PARAMETER_UAV(RWBuffer<uint>, OutDrawArgs)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM6);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSoilClodDrawArgsCS, "/VizDigSoil/Private/SoilClods.usf", "ClodDrawArgsCS", SF_Compute);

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
	FSoilRenderState(const FSoilMpmSettings& InSettings, TArray<FSoilParticle>&& InInitial, int32 InClodsPerParticle, const FVector& InOriginCm)
		: Settings(InSettings)
		, Initial(MoveTemp(InInitial))
		, ClodsPerParticle(InClodsPerParticle)
		, OriginCm(InOriginCm)
		, NumParticles(Initial.Num())
		, MaxShown(FSoilMpmSolver::GetMaxShown(InSettings, NumParticles))
		, NumClods(MaxShown * ClodsPerParticle)
		, Positions(TEXT("VizDig.SoilPositions"), NumClods * 6 * 12, PF_R32_FLOAT, PF_R32_FLOAT)
		, Casters(TEXT("VizDig.SoilCasters"), NumClods * 6 * 12, PF_R32_FLOAT, PF_R32_FLOAT)
		, Tangents(TEXT("VizDig.SoilTangents"), NumClods * 6 * 8, PF_R8G8B8A8_SNORM, PF_R32_UINT)
		, Colors(TEXT("VizDig.SoilColors"), NumClods * 6 * 4, PF_R8G8B8A8, PF_R32_UINT)
		, Motions(TEXT("VizDig.SoilMotions"), NumClods * 6 * 8, PF_G16R16F, PF_R32_UINT)
		, Indices(NumClods)
	{
	}

	void Init(FRHICommandListImmediate& RHICmdList)
	{
		Positions.InitResource(RHICmdList);
		Casters.InitResource(RHICmdList);
		Tangents.InitResource(RHICmdList);
		Colors.InitResource(RHICmdList);
		Motions.InitResource(RHICmdList);
		Indices.InitResource(RHICmdList);
		DrawArgs = RHICmdList.CreateBuffer(FRHIBufferCreateDesc::CreateVertex(TEXT("VizDig.SoilDrawArgs"), 5 * sizeof(uint32))
			.AddUsage(EBufferUsageFlags::Static | EBufferUsageFlags::UnorderedAccess | EBufferUsageFlags::DrawIndirect)
			.SetInitialState(ERHIAccess::IndirectArgs));
		DrawArgsView = RHICmdList.CreateUnorderedAccessView(DrawArgs, FRHIViewDesc::CreateBufferUAV().SetType(FRHIViewDesc::EBufferType::Typed).SetFormat(PF_R32_UINT));
		{
			FRDGBuilder GraphBuilder(RHICmdList);
			Solver.Initialize(GraphBuilder, Settings, Initial);
			GraphBuilder.Execute();
		}
		Initial.Empty();
		Update(RHICmdList, 0, 0.f, {});
	}

	void Release()
	{
		SurfaceReadback.Reset();
		ShownReadback.Reset();
		for (FPendingTotals& Slot : Pending)
		{
			Slot.Readback.Reset();
		}
		Positions.ReleaseResource();
		Casters.ReleaseResource();
		Tangents.ReleaseResource();
		Colors.ReleaseResource();
		Motions.ReleaseResource();
		Indices.ReleaseResource();
		DrawArgsView.SafeRelease();
		DrawArgs.SafeRelease();
	}

	void Update(FRHICommandListImmediate& RHICmdList, int32 NumSteps, float StepSeconds, TConstArrayView<FSoilBucketMotion> Shells, TConstArrayView<FSoilSolidMotion> Solids = {})
	{
		constexpr ERHIAccess Drawn = ERHIAccess::VertexOrIndexBuffer | ERHIAccess::SRVMask;
		const auto Move = [&](ERHIAccess From, ERHIAccess To)
		{
			RHICmdList.Transition({
				FRHITransitionInfo(Positions.VertexBufferRHI, From, To),
				FRHITransitionInfo(Casters.VertexBufferRHI, From, To),
				FRHITransitionInfo(Tangents.VertexBufferRHI, From, To),
				FRHITransitionInfo(Colors.VertexBufferRHI, From, To),
				FRHITransitionInfo(Motions.VertexBufferRHI, From, To) });
		};
		ReadTotals();
		ReadSurface();
		ReadShown();
		Move(Drawn, ERHIAccess::UAVCompute);
		RHICmdList.Transition(FRHITransitionInfo(DrawArgs, ERHIAccess::IndirectArgs, ERHIAccess::UAVCompute));
		{
			FRDGBuilder GraphBuilder(RHICmdList);
			if (NumSteps > 0)
			{
				// One scan at a time. Its result arrives a few frames later.
				SinceScan += double(NumSteps) * StepSeconds;
				const bool bScan = !bScanPending && SinceScan >= ScanSeconds;
				Solver.AddSteps(GraphBuilder, NumSteps, StepSeconds, Shells, bScan, Solids);
				if (bScan)
				{
					RequestSurface(GraphBuilder);
				}
				RequestTotals(GraphBuilder, NumSteps, double(NumSteps) * StepSeconds);
			}
			FRDGBufferRef ShownArgs = nullptr;
			FRDGBufferRef Shown = Solver.ListShown(GraphBuilder, MaxShown, ShownArgs);
			RequestShown(GraphBuilder, ShownArgs);
			const FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
			auto* DrawParameters = GraphBuilder.AllocParameters<FSoilClodDrawArgsCS::FParameters>();
			DrawParameters->ClodsPerParticle = ClodsPerParticle;
			DrawParameters->ShownArgsIn = GraphBuilder.CreateSRV(ShownArgs, PF_R32_UINT);
			DrawParameters->OutDrawArgs = DrawArgsView;
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("VizDigSoilDrawArgs"), ERDGPassFlags::Compute | ERDGPassFlags::NeverCull, TShaderMapRef<FSoilClodDrawArgsCS>(ShaderMap), DrawParameters, FIntVector(1, 1, 1));

			auto* Parameters = GraphBuilder.AllocParameters<FSoilBuildClodsCS::FParameters>();
			Parameters->ShownList = GraphBuilder.CreateSRV(Shown);
			Parameters->ShownArgsIn = GraphBuilder.CreateSRV(ShownArgs, PF_R32_UINT);
			Parameters->Args = ShownArgs;
			Parameters->ClodsPerParticle = ClodsPerParticle;
			Parameters->SpacingCm = Settings.CellSizeM * 50.f;
			Parameters->OriginCm = OriginCm;
			Parameters->MovedSeconds = NumSteps * StepSeconds;
			Parameters->SolverView = CVarSoilView.GetValueOnRenderThread() != 0;
			const auto Blocks = [](int32 Nodes) { return uint32(FMath::DivideAndRoundUp(Nodes, 4)); };
			Parameters->WakeBlocks = FUintVector3(Blocks(Settings.GridSize.X), Blocks(Settings.GridSize.Y), Blocks(Settings.GridSize.Z));
			Parameters->BlockSizeM = 4.f * Settings.CellSizeM;
			Parameters->BlockWakeIn = GraphBuilder.CreateSRV(GraphBuilder.RegisterExternalBuffer(Solver.GetBlockWake()));
			Parameters->NumShells = Shells.Num();
			for (int32 S = 0; S < Shells.Num(); ++S)
			{
				const FTransform& Frame = Shells[S].End;
				int32 NumPlanes = 0;
				for (const auto* Planes : { &Shells[S].Shape.Walls, &Shells[S].Shape.Openings })
				{
					for (const FVector4f& Plane : *Planes)
					{
						const FVector Normal = Frame.TransformVectorNoScale(FVector(Plane.X, Plane.Y, Plane.Z));
						Parameters->ShellPlanes[S * FSoilBucketShape::MaxPlanes + NumPlanes++] = FVector4f(FVector3f(Normal), float(Plane.W + (Normal | Frame.GetLocation())));
					}
				}
				Parameters->ShellCounts[S] = FUintVector4(Shells[S].Shape.Walls.Num(), NumPlanes, 0, 0);
			}
			Parameters->ParticlesIn = GraphBuilder.CreateSRV(GraphBuilder.RegisterExternalBuffer(Solver.GetParticles()));
			Parameters->TurnsIn = GraphBuilder.CreateSRV(GraphBuilder.RegisterExternalBuffer(Solver.GetTurns()));
			Parameters->OutPositions = Positions.WriteView;
			Parameters->OutCasters = Casters.WriteView;
			Parameters->OutTangents = Tangents.WriteView;
			Parameters->OutColors = Colors.WriteView;
			Parameters->OutMotion = Motions.WriteView;
			const TShaderMapRef<FSoilBuildClodsCS> Shader(ShaderMap);
			// The graph can't see who reads the vertex buffers, so it must not drop this pass.
			GraphBuilder.AddPass(RDG_EVENT_NAME("VizDigSoilClods"), Parameters, ERDGPassFlags::Compute | ERDGPassFlags::NeverCull, [Parameters, Shader, ShownArgs](FRHICommandList& PassCmdList)
			{
				ShownArgs->MarkResourceAsUsed();
				FComputeShaderUtils::DispatchIndirect(PassCmdList, Shader, *Parameters, ShownArgs->GetIndirectRHICallBuffer(), 0);
			});
			GraphBuilder.Execute();
		}
		Move(ERHIAccess::UAVCompute, Drawn);
		RHICmdList.Transition(FRHITransitionInfo(DrawArgs, ERHIAccess::UAVCompute, ERHIAccess::IndirectArgs));
	}

	const FSoilMpmSettings Settings;
	TArray<FSoilParticle> Initial;
	const int32 ClodsPerParticle;
	const FVector3f OriginCm;
	const int32 NumParticles;
	/** Most particles drawn at once. Only those next to open space are. */
	const int32 MaxShown;
	const int32 NumClods;
	/** How many clods were drawn a few frames ago. */
	int32 GetClodsLately() const { return ClodsLately; }
	FBufferRHIRef DrawArgs;
	FUnorderedAccessViewRHIRef DrawArgsView;
	/** Written on the render thread, read on the game thread. Solver directions. */
	FSoilLoad GetLoad() const
	{
		FScopeLock Lock(&LoadLock);
		return Load;
	}
	bool GetSurface(FSoilHeightfield& Out) const
	{
		FScopeLock Lock(&LoadLock);
		if (Out.Version == Surface.Version)
		{
			return false;
		}
		Out = Surface;
		return true;
	}
	FSoilMpmSolver Solver;
	FSoilVertexBuffer Positions;
	FSoilVertexBuffer Casters;
	FSoilVertexBuffer Tangents;
	FSoilVertexBuffer Colors;
	FSoilVertexBuffer Motions;
	FSoilIndexBuffer Indices;

private:
	/** The GPU runs behind, so bucket totals are read back a few frames late. */
	struct FPendingTotals
	{
		TUniquePtr<FRHIGPUBufferReadback> Readback;
		int32 NumSteps = 0;
		double Seconds = 0.0;
		uint64 Order = 0;
	};
	FPendingTotals Pending[4];
	uint64 NextOrder = 1;
	uint64 NewestRead = 0;
	mutable FCriticalSection LoadLock;
	FSoilLoad Load;

	static constexpr double ScanSeconds = 0.12;
	TUniquePtr<FRHIGPUBufferReadback> SurfaceReadback;
	bool bScanPending = false;
	double SinceScan = ScanSeconds;
	FSoilHeightfield Surface;

	TUniquePtr<FRHIGPUBufferReadback> ShownReadback;
	bool bShownPending = false;
	int32 ClodsLately = 0;

	void RequestShown(FRDGBuilder& GraphBuilder, FRDGBufferRef ShownArgs)
	{
		if (bShownPending)
		{
			return;
		}
		if (!ShownReadback)
		{
			ShownReadback = MakeUnique<FRHIGPUBufferReadback>(TEXT("VizDig.SoilShownCount"));
		}
		AddEnqueueCopyPass(GraphBuilder, ShownReadback.Get(), ShownArgs, 4 * sizeof(uint32));
		bShownPending = true;
	}

	void ReadShown()
	{
		if (bShownPending && ShownReadback->IsReady())
		{
			const uint32* Args = static_cast<const uint32*>(ShownReadback->Lock(4 * sizeof(uint32)));
			ClodsLately = FMath::Min(int32(Args[3]), MaxShown) * ClodsPerParticle;
			ShownReadback->Unlock();
			bShownPending = false;
		}
	}

	int32 NumSurfaceCells() const
	{
		return Settings.SurfaceCount();
	}

	void RequestSurface(FRDGBuilder& GraphBuilder)
	{
		if (!SurfaceReadback)
		{
			SurfaceReadback = MakeUnique<FRHIGPUBufferReadback>(TEXT("VizDig.SoilSurface"));
		}
		AddEnqueueCopyPass(GraphBuilder, SurfaceReadback.Get(), GraphBuilder.RegisterExternalBuffer(Solver.GetSurface()), NumSurfaceCells() * sizeof(uint32));
		bScanPending = true;
		SinceScan = 0.0;
	}

	void ReadSurface()
	{
		if (!bScanPending || !SurfaceReadback->IsReady())
		{
			return;
		}
		FSoilHeightfield Now;
		const int32 Num = NumSurfaceCells();
		const uint32* Cells = static_cast<const uint32*>(SurfaceReadback->Lock(Num * sizeof(uint32)));
		FSoilMpmSolver::ReadSurface(Settings, MakeArrayView(Cells, Num), Now);
		SurfaceReadback->Unlock();
		bScanPending = false;
		// Unique across resets, so nobody mistakes the new soil's first scan for one they have.
		static uint32 LastVersion = 0;
		Now.Version = ++LastVersion;
		FScopeLock Lock(&LoadLock);
		Surface = MoveTemp(Now);
	}

	void ReadTotals()
	{
		for (FPendingTotals& Slot : Pending)
		{
			if (Slot.NumSteps > 0 && Slot.Readback->IsReady())
			{
				FSoilBucketTotals Totals[FSoilMpmSolver::MaxShells];
				FMemory::Memcpy(Totals, Slot.Readback->Lock(sizeof(Totals)), sizeof(Totals));
				Slot.Readback->Unlock();
				if (Slot.Order > NewestRead)
				{
					NewestRead = Slot.Order;
					FScopeLock Lock(&LoadLock);
					Load.Force = Totals[0].Force(Settings, Slot.Seconds);
					Load.Torque = Totals[0].Torque(Settings, Slot.Seconds);
					Load.PayloadKg = Totals[0].CavityParticles(Slot.NumSteps) * Settings.ParticleMassKg();
					Load.ContainerForce = Totals[1].Force(Settings, Slot.Seconds);
					Load.ContainerTorque = Totals[1].Torque(Settings, Slot.Seconds);
					Load.NumAwake = Totals[0].NumAwake();
					Load.ContainerKg = Totals[1].CavityParticles(Slot.NumSteps) * Settings.ParticleMassKg();
				}
				Slot.NumSteps = 0;
			}
		}
	}

	void RequestTotals(FRDGBuilder& GraphBuilder, int32 NumSteps, double Seconds)
	{
		for (FPendingTotals& Slot : Pending)
		{
			if (Slot.NumSteps == 0)
			{
				if (!Slot.Readback)
				{
					Slot.Readback = MakeUnique<FRHIGPUBufferReadback>(TEXT("VizDig.SoilTotals"));
				}
				AddEnqueueCopyPass(GraphBuilder, Slot.Readback.Get(), GraphBuilder.RegisterExternalBuffer(Solver.GetBucketTotals()), FSoilMpmSolver::MaxShells * sizeof(FSoilBucketTotals));
				Slot.NumSteps = NumSteps;
				Slot.Seconds = Seconds;
				Slot.Order = NextOrder++;
				return;
			}
		}
	}
};

class FSoilSceneProxy final : public FPrimitiveSceneProxy
{
public:
	FSoilSceneProxy(const USoilComponent* Component, TSharedPtr<FSoilRenderState, ESPMode::ThreadSafe> InState)
		: FPrimitiveSceneProxy(Component)
		, State(InState)
		, Factory(GetScene().GetFeatureLevel(), "FSoilSceneProxy")
		, CasterFactory(GetScene().GetFeatureLevel(), "FSoilSceneProxyCaster")
		, Material(Component->SoilMaterial ? Component->SoilMaterial.Get() : UMaterial::GetDefaultMaterial(MD_Surface))
		, ViewMaterial(GEngine ? GEngine->VertexColorViewModeMaterial_ColorOnly.Get() : nullptr)
		, Relevance(Material->GetRelevance_Concurrent(GetScene().GetShaderPlatform()))
	{
		bVerifyUsedMaterials = false;
		// The dirt moves though the component doesn't. Without this, anti-aliasing smears it.
		bAlwaysHasVelocity = true;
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
		Data.TextureCoordinatesSRV = State->Motions.ReadView;
		Data.NumTexCoords = 2;
		Factory.SetData(RHICmdList, Data);
		Factory.InitResource(RHICmdList);
		Data.PositionComponent.VertexBuffer = &State->Casters;
		Data.PositionComponentSRV = State->Casters.ReadView;
		CasterFactory.SetData(RHICmdList, Data);
		CasterFactory.InitResource(RHICmdList);
	}

	virtual ~FSoilSceneProxy() override
	{
		Factory.ReleaseResource();
		CasterFactory.ReleaseResource();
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
			Mesh.MaterialRenderProxy = (ViewMaterial && CVarSoilView.GetValueOnAnyThread() != 0 ? ViewMaterial : Material)->GetRenderProxy();
			Mesh.Type = PT_TriangleList;
			Mesh.DepthPriorityGroup = SDPG_World;
			Mesh.ReverseCulling = IsLocalToWorldDeterminantNegative();
			FMeshBatchElement& Element = Mesh.Elements[0];
			Element.IndexBuffer = &State->Indices;
			Element.PrimitiveUniformBufferResource = &Uniforms.UniformBuffer;
			Element.FirstIndex = 0;
			// The GPU decides how many.
			Element.NumPrimitives = 0;
			Element.IndirectArgsBuffer = State->DrawArgs;
			Element.IndirectArgsOffset = 0;
			Element.MinVertexIndex = 0;
			Element.MaxVertexIndex = State->NumClods * 6 - 1;
			Mesh.CastShadow = false;
			Collector.AddMesh(ViewIndex, Mesh);

			// Virtual shadow maps skip a draw whose size only the GPU knows. So the shadows get their own, sized by the count from a few frames ago.
			if (const int32 NumClods = State->GetClodsLately(); NumClods > 0)
			{
				FMeshBatch& Caster = Collector.AllocateMesh();
				Caster.VertexFactory = &CasterFactory;
				Caster.MaterialRenderProxy = Material->GetRenderProxy();
				Caster.Type = PT_TriangleList;
				Caster.DepthPriorityGroup = SDPG_World;
				Caster.ReverseCulling = Mesh.ReverseCulling;
				Caster.CastShadow = true;
				Caster.bUseForMaterial = false;
				Caster.bUseForDepthPass = false;
				FMeshBatchElement& All = Caster.Elements[0];
				All.IndexBuffer = &State->Indices;
				All.PrimitiveUniformBuffer = GetUniformBuffer();
				All.FirstIndex = 0;
				All.NumPrimitives = NumClods * 8;
				All.MinVertexIndex = 0;
				All.MaxVertexIndex = NumClods * 6 - 1;
				Collector.AddMesh(ViewIndex, Caster);
			}
		}
	}

	virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override
	{
		FPrimitiveViewRelevance Result;
		Result.bDrawRelevance = IsShown(View) && CVarSoilDraw.GetValueOnRenderThread() != 0;
		Result.bShadowRelevance = IsShadowCast(View) && CVarSoilDraw.GetValueOnRenderThread() != 0 && CVarSoilShadows.GetValueOnRenderThread() != 0;
		Result.bDynamicRelevance = true;
		Result.bRenderInMainPass = ShouldRenderInMainPass();
		Relevance.SetPrimitiveViewRelevance(Result);
		Result.bVelocityRelevance = DrawsVelocity() && Result.bOpaque && Result.bRenderInMainPass;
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
	FLocalVertexFactory CasterFactory;
	UMaterialInterface* Material;
	UMaterialInterface* ViewMaterial;
	FMaterialRelevance Relevance;
};

USoilComponent::USoilComponent()
{
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	Mobility = EComponentMobility::Movable;
	// Only meshes cast shadows unless told to.
	CastShadow = true;
}

FSoilMpmSettings USoilComponent::MakeSettings() const
{
	FSoilMpmSettings Settings;
	Settings.CellSizeM = CellSize / 100.f;
	Settings.FrictionAngleDeg = FrictionAngle;
	Settings.LooseFrictionAngleDeg = LooseFrictionAngle;
	Settings.DensityKgM3 = BankDensity;
	Settings.CohesionPa = 1000.f * Cohesion;
	Settings.SwellFactor = SwellFactor;
	Settings.CompactPa = 1000.f * CompactFrom;
	const FVector Origin = SolverOrigin();
	const FVector Size = FVector(Area.Max, Headroom) - Origin - FVector(FSoilMpmSolver::Border * CellSize);
	// Nodes at both ends, plus the border.
	const auto Cells = [&](double Length) { return FMath::RoundToInt(Length / CellSize) + 2 * FSoilMpmSolver::Border + 1; };
	Settings.GridSize = FIntVector(Cells(Size.X), Cells(Size.Y), Cells(Size.Z));
	Settings.bHasPit = true;
	Settings.bStartAsleep = true;
	Settings.GroundM = float(-Origin.Z / 100.0);
	Settings.PitMinM = FVector2f((FVector2D(-PitSize.X, -PitSize.Y) * 0.5 - FVector2D(Origin)) / 100.0);
	Settings.PitMaxM = FVector2f((FVector2D(PitSize.X, PitSize.Y) * 0.5 - FVector2D(Origin)) / 100.0);
	return Settings;
}

FVector USoilComponent::SolverOrigin() const
{
	// A whole number of cells from the pit's corner, so that its walls run along nodes.
	const FVector2D Corner = -0.5 * FVector2D(PitSize);
	const auto Cells = [&](double Length) { return FMath::CeilToDouble(Length / CellSize - 0.01); };
	return FVector(Corner - CellSize * FVector2D(Cells(Corner.X - Area.Min.X), Cells(Corner.Y - Area.Min.Y)), -PitSize.Z) - FVector(FSoilMpmSolver::Border * CellSize);
}

void USoilComponent::OnRegister()
{
	if (!State.IsValid() && FApp::CanEverRender() && !IsTemplate())
	{
		const FSoilMpmSettings Settings = MakeSettings();
		const FVector3f PitM = FVector3f(PitSize / 100.0);
		TArray<FSoilParticle> Particles = VizDigSoil::MakeBlock(Settings, FVector3f(Settings.PitMinM.X, Settings.PitMinM.Y, Settings.GroundM - PitM.Z), PitM);
		for (FSoilParticle& P : Particles)
		{
			P.Pad = FMath::Clamp((Settings.GroundM - P.Position.Z) / PitM.Z, 0.f, 1.f);
		}
		VizDigSoil::SettleUnderWeight(Settings, Settings.GroundM, Particles);
		NumParticles = Particles.Num();
		State = MakeShared<FSoilRenderState, ESPMode::ThreadSafe>(Settings, MoveTemp(Particles), FMath::Clamp(ClodsPerParticle, 1, 6), SolverOrigin());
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

void USoilComponent::Advance(double Seconds, const FTransform& BucketStart, const FTransform& BucketEnd)
{
	if (!State.IsValid() || Seconds <= 0.0 || CVarSoilSimulate.GetValueOnGameThread() == 0)
	{
		return;
	}
	const auto ToSolver = [&](const FTransform& World)
	{
		const FTransform Local = World.GetRelativeTransform(GetComponentTransform());
		return FTransform(Local.GetRotation(), (Local.GetLocation() - SolverOrigin()) / 100.0);
	};
	TArray<FSoilBucketMotion, TInlineAllocator<FSoilMpmSolver::MaxShells>> Shells;
	const auto AddShell = [&](const FTransform& Start, const FTransform& End, const FSoilBucketShape& InShape)
	{
		FSoilBucketMotion& Motion = Shells.AddDefaulted_GetRef();
		Motion.Start = ToSolver(Start);
		Motion.End = ToSolver(End);
		Motion.Shape = InShape;
		// Thicker than a cell, so soil on one side can't feel the other side through the grid.
		Motion.WallM = 1.25f * CellSize / 100.f;
	};
	AddShell(BucketStart, BucketEnd, Shape);
	if (bHasContainer)
	{
		AddShell(ContainerStart, ContainerEnd, ContainerShape);
		ContainerStart = ContainerEnd;
	}
	TArray<FSoilSolidMotion, TInlineAllocator<FSoilMpmSolver::MaxSolids>> Solids;
	for (int32 I = 0; bHasTracks && I < 2; ++I)
	{
		FSoilSolidMotion& Motion = Solids.AddDefaulted_GetRef();
		Motion.Start = ToSolver(TrackStart[I]);
		Motion.End = ToSolver(TrackEnd[I]);
		Motion.Size = FVector3f(TrackSize / 100.0);
		Motion.BeltSpeed = float(TrackBelt[I] / 100.0);
		TrackStart[I] = TrackEnd[I];
	}
	const int32 Steps = FMath::CeilToInt(Seconds / State->Settings.MaxTimeStep());
	ENQUEUE_RENDER_COMMAND(VizDigSoilUpdate)([State = State, Shells, Solids, Steps, Seconds](FRHICommandListImmediate& RHICmdList)
	{
		State->Update(RHICmdList, Steps, float(Seconds / Steps), Shells, Solids);
	});
}

void USoilComponent::SetContainer(const FSoilBucketShape& InShape, const FTransform& Frame)
{
	ContainerShape = InShape;
	ContainerStart = bHasContainer ? ContainerEnd : Frame;
	ContainerEnd = Frame;
	bHasContainer = true;
}

void USoilComponent::SetTracks(const FVector& Size, const FTransform (&Frames)[2], const double (&BeltSpeeds)[2])
{
	TrackSize = Size;
	for (int32 I = 0; I < 2; ++I)
	{
		// A machine that was put somewhere else must not plow its way there.
		const bool bPlaced = !bHasTracks || FVector::Dist(TrackEnd[I].GetLocation(), Frames[I].GetLocation()) > 50.0;
		TrackStart[I] = bPlaced ? Frames[I] : TrackEnd[I];
		TrackEnd[I] = Frames[I];
		TrackBelt[I] = BeltSpeeds[I];
	}
	bHasTracks = true;
}

void USoilComponent::ResetSoil()
{
	FComponentReregisterContext Reregister(this);
}

FSoilLoad USoilComponent::GetLoad() const
{
	FSoilLoad Load;
	if (State.IsValid() && CVarSoilSimulate.GetValueOnGameThread() != 0)
	{
		Load = State->GetLoad();
		Load.Force = GetComponentQuat().RotateVector(Load.Force);
		Load.Torque = GetComponentQuat().RotateVector(Load.Torque);
		Load.ContainerForce = GetComponentQuat().RotateVector(Load.ContainerForce);
		Load.ContainerTorque = GetComponentQuat().RotateVector(Load.ContainerTorque);
	}
	return Load;
}

bool USoilComponent::GetSurface(FSoilHeightfield& Out) const
{
	return State.IsValid() && State->GetSurface(Out);
}

FPrimitiveSceneProxy* USoilComponent::CreateSceneProxy()
{
	return State.IsValid() ? new FSoilSceneProxy(this, State) : nullptr;
}

FBoxSphereBounds USoilComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	return FBoxSphereBounds(FBox(FVector(Area.Min, -PitSize.Z), FVector(Area.Max, Headroom))).TransformBy(LocalToWorld);
}

void USoilComponent::GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials) const
{
	if (SoilMaterial)
	{
		OutMaterials.Add(SoilMaterial);
	}
}

ASoilPit::ASoilPit()
{
	PrimaryActorTick.bCanEverTick = false;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Soil = CreateDefaultSubobject<USoilComponent>(TEXT("Soil"));
	Soil->SetupAttachment(RootComponent);
	Topsoil = CreateDefaultSubobject<UDecalComponent>(TEXT("Topsoil"));
	Topsoil->SetupAttachment(RootComponent);
	// Over the decals of the site and under the grade paint. Never negative: the renderer reads this as unsigned.
	Topsoil->SortOrder = 1;

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube"));
	for (const TCHAR* Name : { TEXT("GroundFront"), TEXT("GroundBack"), TEXT("GroundLeft"), TEXT("GroundRight"), TEXT("PitFloor") })
	{
		UStaticMeshComponent* Slab = CreateDefaultSubobject<UStaticMeshComponent>(Name);
		Slab->SetupAttachment(RootComponent);
		Slab->SetStaticMesh(Cube.Object);
		Ground.Add(Slab);
	}
}

void ASoilPit::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	PlaceGround();
}

void ASoilPit::SetPitSize(const FVector& Wanted)
{
	const FVector Size = Wanted.GridSnap(Soil->CellSize);
	if (Size == Soil->PitSize)
	{
		return;
	}
	Soil->PitSize = Size;
	PlaceGround();
	// Made again to fit the next scan.
	UntouchedMap = nullptr;
	ResetSoil();
}

void ASoilPit::PlaceGround()
{
	const FVector Half(Soil->PitSize.X / 2, Soil->PitSize.Y / 2, 0);
	// Looks straight down. A little past the rim, over clods that stick out.
	constexpr double Past = 12.0, Reach = 14.0;
	Topsoil->DecalSize = FVector(Reach, Half.Y + Past, Half.X + Past);
	Topsoil->SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator(-90.0, 0.0, 0.0));
	Topsoil->SetDecalMaterial(TopsoilMaterial);
	Topsoil->SetVisibility(TopsoilMaterial != nullptr);
	constexpr double FloorThickness = 20.0;
	const double Bottom = -Soil->PitSize.Z - FloorThickness;
	const double Far = GroundReach;
	const FBox Boxes[] = {
		FBox(FVector(Half.X, -Far, Bottom), FVector(Far, Far, 0)),
		FBox(FVector(-Far, -Far, Bottom), FVector(-Half.X, Far, 0)),
		FBox(FVector(-Half.X, -Far, Bottom), FVector(Half.X, -Half.Y, 0)),
		FBox(FVector(-Half.X, Half.Y, Bottom), FVector(Half.X, Far, 0)),
		FBox(FVector(-Half.X, -Half.Y, Bottom), FVector(Half.X, Half.Y, Bottom + FloorThickness)) };
	for (int32 I = 0; I < Ground.Num() && I < UE_ARRAY_COUNT(Boxes); ++I)
	{
		Ground[I]->SetRelativeLocation(Boxes[I].GetCenter());
		Ground[I]->SetRelativeScale3D(Boxes[I].GetSize() / 100.0);
		if (GroundMaterial)
		{
			Ground[I]->SetMaterial(0, GroundMaterial);
		}
	}
}

void ASoilPit::ResetSoil()
{
	Soil->ResetSoil();
	StartHeights.Reset();
	Surface = FSoilHeightfield();
}

void ASoilPit::UpdateTopsoil()
{
	if (!TopsoilMaterial || !Soil->GetSurface(Surface))
	{
		return;
	}
	const FIntPoint Size = Surface.Size;
	const int32 Num = Surface.HeightsM.Num();
	bool bChanged = false;
	if (StartHeights.Num() != Num || !UntouchedMap)
	{
		StartHeights = Surface.HeightsM;
		Untouched.Init(255, Num);
		bChanged = true;
	}
	if (!UntouchedMap)
	{
		UntouchedMap = UTexture2D::CreateTransient(Size.X, Size.Y, PF_G8);
		UntouchedMap->SRGB = false;
		UntouchedMap->Filter = TF_Bilinear;
		UntouchedMap->AddressX = UntouchedMap->AddressY = TA_Clamp;
		UntouchedMap->UpdateResource();
		TopsoilInstance = UMaterialInstanceDynamic::Create(TopsoilMaterial, this);
		TopsoilInstance->SetTextureParameterValue(TEXT("Untouched"), UntouchedMap);
		const FVector Corner = GetActorLocation() - FVector(Soil->PitSize.X / 2, Soil->PitSize.Y / 2, 0.0);
		TopsoilInstance->SetVectorParameterValue(TEXT("PitArea"), FLinearColor(float(Corner.X), float(Corner.Y), float(Soil->PitSize.X), float(Soil->PitSize.Y)));
		Topsoil->SetDecalMaterial(TopsoilInstance);
	}
	// Ground that settles or leans a little keeps its crust. Spilled dirt covers it sooner.
	// Averaged with the cells around it, so one clod doesn't count.
	constexpr float Buried = 0.02f, Sunk = 0.05f;
	for (int32 Y = 0; Y < Size.Y; ++Y)
	{
		for (int32 X = 0; X < Size.X; ++X)
		{
			const int32 I = Y * Size.X + X;
			if (!Untouched[I])
			{
				continue;
			}
			float Change = 0.0f;
			int32 Count = 0;
			for (int32 NearY = FMath::Max(Y - 1, 0); NearY <= FMath::Min(Y + 1, Size.Y - 1); ++NearY)
			{
				for (int32 NearX = FMath::Max(X - 1, 0); NearX <= FMath::Min(X + 1, Size.X - 1); ++NearX)
				{
					const int32 Near = NearY * Size.X + NearX;
					Change += Surface.HeightsM[Near] - StartHeights[Near];
					++Count;
				}
			}
			Change /= Count;
			if (Change > Buried || Change < -Sunk)
			{
				Untouched[I] = 0;
				bChanged = true;
			}
		}
	}
	if (bChanged)
	{
		uint8* Texels = new uint8[Num];
		FMemory::Memcpy(Texels, Untouched.GetData(), Num);
		UntouchedMap->UpdateTextureRegions(0, 1, new FUpdateTextureRegion2D(0, 0, 0, 0, Size.X, Size.Y), Size.X, 1, Texels,
			[](uint8* Data, const FUpdateTextureRegion2D* Regions)
			{
				delete[] Data;
				delete Regions;
			});
	}
}

double ASoilPit::Overrun(const FVector& WorldPoint, bool bOnBucket) const
{
	const FVector P = GetActorTransform().InverseTransformPosition(WorldPoint);
	const FVector2D Side(P);
	const auto Outside = [&](const FVector2D& Min, const FVector2D& Max)
	{
		return FMath::Max(FMath::Max(Min.X - P.X, P.X - Max.X), FMath::Max(Min.Y - P.Y, P.Y - Max.Y));
	};
	double Out = 0.0;
	if (P.Z < 0.0)
	{
		// Leave room for the solver's thicker bucket walls.
		const double Gap = 0.8 * Soil->CellSize;
		const FVector2D Half(Soil->PitSize.X / 2 - Gap, Soil->PitSize.Y / 2 - Gap);
		Out = FMath::Max(Out, FMath::Min(-P.Z, Outside(-Half, Half)));
		Out = FMath::Max(Out, -(Soil->PitSize.Z - Gap) - P.Z);
	}
	if (!bOnBucket)
	{
		return Out;
	}
	const FVector2D Margin(3.0 * Soil->CellSize);
	Out = FMath::Max(Out, Outside(Soil->Area.Min + Margin, Soil->Area.Max - Margin));
	return FMath::Max(Out, P.Z - (Soil->Headroom - Margin.X));
}

bool ASoilPit::GetHardGround(const FVector& WorldPoint, double& OutWorldZ) const
{
	const FVector P = GetActorTransform().InverseTransformPosition(WorldPoint);
	const double Gap = 0.8 * Soil->CellSize;
	const double Past = FMath::Max(FMath::Abs(P.X) - Soil->PitSize.X / 2, FMath::Abs(P.Y) - Soil->PitSize.Y / 2) + Gap;
	if (Past > 0.0 && -P.Z > Past)
	{
		return false;
	}
	OutWorldZ = GetActorLocation().Z - (Past > 0.0 ? 0.0 : Soil->PitSize.Z - Gap);
	return true;
}

void ASoilPit::MoveBucket(double Seconds, const FTransform& Start, const FTransform& End)
{
	Soil->Advance(Seconds, Start, End);
	UpdateTopsoil();

	const double Now = FPlatformTime::Seconds();
	ReportTime += LastReport > 0.0 ? Now - LastReport : 0.0;
	LastReport = Now;
	ReportGpuMs += FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
	if (++ReportFrames && ReportTime >= 5.0)
	{
		UE_LOG(LogVizDigSoil, Display, TEXT("SOIL live fps=%.1f frame_ms=%.2f gpu_ms=%.2f particles=%d awake=%d payload_kg=%.0f container_kg=%.0f simulate=%d draw=%d"),
			ReportFrames / ReportTime, 1000.0 * ReportTime / ReportFrames, ReportGpuMs / ReportFrames, Soil->GetNumParticles(), Soil->GetLoad().NumAwake, Soil->GetLoad().PayloadKg, Soil->GetLoad().ContainerKg,
			CVarSoilSimulate.GetValueOnGameThread(), CVarSoilDraw.GetValueOnGameThread());
		ReportTime = ReportGpuMs = 0.0;
		ReportFrames = 0;
	}
}
