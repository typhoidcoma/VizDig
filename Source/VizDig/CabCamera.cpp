#include "CabCamera.h"

#include "Engine/TextureRenderTarget2D.h"
#include "GameFramework/Actor.h"
#include "RHIGPUReadback.h"
#include "RenderingThread.h"
#include "TextureResource.h"

namespace
{
	UTextureRenderTarget2D* MakeTarget(UObject* Outer, ETextureRenderTargetFormat Format)
	{
		UTextureRenderTarget2D* Target = NewObject<UTextureRenderTarget2D>(Outer);
		Target->RenderTargetFormat = Format;
		Target->ClearColor = FLinearColor::Black;
		Target->InitAutoFormat(UCabCamera::Width, UCabCamera::Height);
		Target->UpdateResourceImmediate(true);
		return Target;
	}

	template <typename T>
	void ReadRows(FRHIGPUTextureReadback& Copy, TArray<T>& Out)
	{
		int32 Pitch = 0;
		if (const T* Data = static_cast<const T*>(Copy.Lock(Pitch)))
		{
			Out.SetNumUninitialized(UCabCamera::Width * UCabCamera::Height);
			for (int32 Y = 0; Y < UCabCamera::Height; ++Y)
			{
				FMemory::Memcpy(&Out[Y * UCabCamera::Width], Data + Y * Pitch, UCabCamera::Width * sizeof(T));
			}
		}
		Copy.Unlock();
	}
}

UCabCamera::UCabCamera()
{
	CaptureSource = SCS_FinalColorLDR;
	bCaptureEveryFrame = false;
	bCaptureOnMovement = false;
	// Keeps the light and the anti-aliasing settled between pictures.
	bAlwaysPersistRenderingState = true;
	FOVAngle = float(AcrossDegrees);
}

UCabCamera::~UCabCamera() = default;

USceneCaptureComponent2D* UCabCamera::AddDepth(const TCHAR* Name)
{
	USceneCaptureComponent2D* Out = NewObject<USceneCaptureComponent2D>(GetOwner(), *(GetName() + Name));
	Out->SetupAttachment(this);
	Out->CaptureSource = SCS_SceneDepth;
	Out->bRenderInMainRenderer = true;
	Out->bCaptureEveryFrame = false;
	Out->bCaptureOnMovement = false;
	Out->FOVAngle = FOVAngle;
	Out->TextureTarget = MakeTarget(Out, RTF_R32f);
	Out->RegisterComponent();
	return Out;
}

void UCabCamera::Start(UPrimitiveComponent* Dirt, AActor* Machine, AActor* Truck)
{
	TextureTarget = MakeTarget(this, RTF_RGBA8);
	// Without this the picture is stored without its brightness curve, and far too dark.
	TextureTarget->TargetGamma = 2.2f;
	Depths[0] = AddDepth(TEXT("Depth"));
	if (Dirt)
	{
		Depths[1] = AddDepth(TEXT("Dirt"));
		Depths[1]->HideComponent(Dirt);
	}
	AActor* const Without[] = { Machine, Truck };
	for (int32 I = 0; I < 2; ++I)
	{
		if (Without[I])
		{
			Depths[2 + I] = AddDepth(I == 0 ? TEXT("Machine") : TEXT("Truck"));
			Depths[2 + I]->HideActorComponents(Without[I]);
		}
	}
}

bool UCabCamera::Shoot(double Time)
{
	if (Stage != EStage::Idle || !TextureTarget)
	{
		return false;
	}
	CaptureSceneDeferred();
	for (USceneCaptureComponent2D* Depth : Depths)
	{
		if (Depth)
		{
			Depth->CaptureSceneDeferred();
		}
	}
	Stage = EStage::Drawn;
	DrawnFrame = GFrameCounter;
	ShotTime = Time;
	return true;
}

bool UCabCamera::Collect(FCameraShot& Out)
{
	if (Stage == EStage::Drawn && GFrameCounter > DrawnFrame)
	{
		// Drawn with the last frame. Fetch it without making the graphics card wait.
		Stage = EStage::Copying;
		Result = MakeShared<FResult, ESPMode::ThreadSafe>();
		for (int32 I = 0; I <= NumDepths; ++I)
		{
			const USceneCaptureComponent2D* From = I == 0 ? this : Depths[I - 1].Get();
			Readbacks[I].Reset();
			if (!From)
			{
				continue;
			}
			Readbacks[I] = MakeShared<FRHIGPUTextureReadback, ESPMode::ThreadSafe>(TEXT("VizDigCamera"));
			ENQUEUE_RENDER_COMMAND(VizDigCameraCopy)([Copy = Readbacks[I], Target = From->TextureTarget->GameThread_GetRenderTargetResource()](FRHICommandListImmediate& RHICmdList)
			{
				FRHITexture* Texture = Target->GetRenderTargetTexture();
				RHICmdList.Transition(FRHITransitionInfo(Texture, ERHIAccess::Unknown, ERHIAccess::CopySrc));
				Copy->EnqueueCopy(RHICmdList, Texture, FIntVector::ZeroValue, 0, FIntVector(Width, Height, 1));
				RHICmdList.Transition(FRHITransitionInfo(Texture, ERHIAccess::CopySrc, ERHIAccess::SRVMask));
			});
		}
		return false;
	}
	if (Stage != EStage::Copying)
	{
		return false;
	}
	if (!Result->bReady)
	{
		ENQUEUE_RENDER_COMMAND(VizDigCameraPoll)([Color = Readbacks[0], A = Readbacks[1], B = Readbacks[2], C = Readbacks[3], D = Readbacks[4], Into = Result](FRHICommandListImmediate&)
		{
			const TSharedPtr<FRHIGPUTextureReadback, ESPMode::ThreadSafe> Copies[NumDepths] = { A, B, C, D };
			if (Into->bReady || !Color->IsReady())
			{
				return;
			}
			for (const auto& Copy : Copies)
			{
				if (Copy && !Copy->IsReady())
				{
					return;
				}
			}
			ReadRows(*Color, Into->Color);
			for (int32 I = 0; I < NumDepths; ++I)
			{
				if (Copies[I])
				{
					ReadRows(*Copies[I], Into->Depths[I]);
				}
			}
			Into->bReady = true;
		});
		return false;
	}
	Stage = EStage::Idle;
	Out.Width = Width;
	Out.Height = Height;
	Out.Time = ShotTime;
	Out.Color = MoveTemp(Result->Color);
	Out.Depth = MoveTemp(Result->Depths[0]);
	const int32 Num = Width * Height;
	if (Out.Color.Num() != Num || Out.Depth.Num() != Num)
	{
		return false;
	}
	Out.Label.Init(uint8(ECameraLabel::Other), Num);
	for (int32 I = 1; I < NumDepths; ++I)
	{
		const TArray<float>& Behind = Result->Depths[I];
		for (int32 P = 0; P < Behind.Num(); ++P)
		{
			// More than rounding.
			if (Behind[P] > Out.Depth[P] + 0.1f + 0.001f * Out.Depth[P])
			{
				Out.Label[P] = uint8(I);
			}
		}
	}
	return true;
}
