#include "LoadingScreen.h"

#include "AssetCompilingManager.h"
#include "ContentStreaming.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Excavator.h"
#include "GradeJob.h"
#include "HAL/IConsoleManager.h"
#include "HudPainter.h"
#include "JobSite.h"
#include "MoviePlayer.h"
#include "PipelineStateCache.h"
#include "ShaderCompiler.h"
#include "Widgets/SLeafWidget.h"

using namespace Nascori;

DEFINE_LOG_CATEGORY_STATIC(LogLoading, Log, All);

static TAutoConsoleVariable<int32> CVarLoading(TEXT("VizDig.LoadingScreen"), 1, TEXT("Cover the view until the site has finished loading."));

namespace
{
	enum ELoadStep { LoadLevel, LoadSite, LoadSoil, LoadTextures, LoadShaders, LoadFrames, NumLoadSteps };
	const TCHAR* StepNames[] = { TEXT("LEVEL"), TEXT("SITE"), TEXT("SOIL"), TEXT("TEXTURES"), TEXT("SHADERS"), TEXT("FRAME RATE") };
	static_assert(UE_ARRAY_COUNT(StepNames) == NumLoadSteps);

	/** Frames that must arrive on time before the screen goes. The first ones after loading also let the lighting settle. */
	constexpr int32 WantedFrames = 45;
	constexpr double SlowFrame = 1.0 / 20.0;
	/** Never keep someone waiting on a count that has stopped falling. */
	constexpr double GiveUpSeconds = 12.0;
	constexpr double FadeSeconds = 0.7;
}

/** The pictures, loaded once and kept, because the level-load copy of the screen is drawn while everything else is being replaced. */
struct FLoadingArt
{
	FSlateBrush Splash;
	FSlateBrush Logo;

	static const FLoadingArt& Get()
	{
		static const FLoadingArt Art = []
		{
			FLoadingArt Out;
			const auto Fill = [](FSlateBrush& Brush, const TCHAR* Path)
			{
				if (UTexture2D* Texture = LoadObject<UTexture2D>(nullptr, Path))
				{
					Texture->AddToRoot();
					Brush.SetResourceObject(Texture);
					// Not the texture's current size, which is a placeholder's while the editor is still building it.
					Brush.ImageSize = FVector2f(Texture->GetImportedSize());
				}
			};
			Fill(Out.Splash, TEXT("/Game/VizDig/UI/T_Brand_Splash.T_Brand_Splash"));
			Fill(Out.Logo, TEXT("/Game/VizDig/UI/T_Brand_Logo.T_Brand_Logo"));
			return Out;
		}();
		return Art;
	}
};

/** Only draws, because the level-load copy is drawn from another thread. */
class SLoadingScreen : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SLoadingScreen) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&)
	{
		SetCanTick(false);
		Splash = FLoadingArt::Get().Splash;
		Logo = FLoadingArt::Get().Logo;
	}

	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1920, 1080); }

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle&, bool) const override
	{
		const FVector2f Local(Geometry.GetLocalSize());
		const float Scale = FMath::Max(0.1f, Local.Y / 1080.f);
		const float Alpha = 1.f - Fade;
		FHudPainter P{ Geometry, Out, Layer, Scale, Local.X / Scale, 1080.f, nullptr, Faded(NasaOrange, Alpha), Alpha };

		P.Box(FVector2f::ZeroVector, FVector2f(P.Width, P.Height), Faded(Carbon, Alpha));
		P.Layer += 2;
		const auto Picture = [&](const FSlateBrush& Brush, const FVector2f& At, const FVector2f& Size)
		{
			if (Brush.GetResourceObject())
			{
				FSlateDrawElement::MakeBox(Out, P.Layer, P.At(At, Size), &Brush, ESlateDrawEffect::None, FLinearColor(1.f, 1.f, 1.f, Alpha));
			}
		};
		// The picture covers the window whatever its shape, losing some of its edges.
		const FVector2f Art = Splash.ImageSize * FMath::Max(P.Width / Splash.ImageSize.X, P.Height / Splash.ImageSize.Y);
		Picture(Splash, 0.5f * (FVector2f(P.Width, P.Height) - Art), Art);

		// Dark behind the progress, so it reads over the dirt.
		P.Layer += 1;
		constexpr float Shade = 380.f;
		FSlateDrawElement::MakeGradient(Out, P.Layer, P.At(FVector2f(0.f, P.Height - Shade), FVector2f(P.Width, Shade)),
			{ FSlateGradientStop(FVector2f(0.f, 0.f), Faded(Carbon, 0.f)), FSlateGradientStop(FVector2f(0.f, 0.6f * Shade), Faded(Carbon, 0.82f * Alpha)), FSlateGradientStop(FVector2f(0.f, Shade), Faded(Carbon, 0.95f * Alpha)) }, Orient_Horizontal);

		P.Layer += 1;
		const float Left = 120.f, Wide = P.Width - 2.f * Left, Base = P.Height - 130.f;
		// In the open sky, upper right.
		const float LogoWide = FMath::Min(780.f, 0.42f * P.Width);
		const float LogoHigh = LogoWide * Logo.ImageSize.Y / Logo.ImageSize.X;
		Picture(Logo, FVector2f(P.Width - Left - LogoWide, 130.f), FVector2f(LogoWide, LogoHigh));
		P.Text(FString::Printf(TEXT("Created by %s"), Author), FVector2f(P.Width - Left, 130.f + LogoHigh + 24.f), P.Words(30.f, true), Faded(Bone, Alpha), EAlign::Right);
		P.Text(FString::FromInt(FMath::RoundToInt(100.f * Shown)) + TEXT("%"), FVector2f(Left + Wide, Base - 70.f), P.Digits(36.f), Faded(Bone, Alpha), EAlign::Right);

		P.Box(FVector2f(Left, Base), FVector2f(Wide, 6.f), Faded(Steel, 0.45f * Alpha));
		P.Layer += 1;
		P.Box(FVector2f(Left, Base), FVector2f(Wide * Shown, 6.f), P.Accent);

		// One column per step: done, live or still to come.
		const float Column = Wide / float(NumLoadSteps);
		for (int32 I = 0; I < NumLoadSteps; ++I)
		{
			const float X = Left + I * Column;
			const bool bLive = I == Step;
			P.Box(FVector2f(X, Base + 34.f), FVector2f(10.f, 10.f), bLive ? P.Accent : Faded(I < Step ? Bone : Steel, I < Step ? Alpha : 0.5f * Alpha));
			P.Text(StepNames[I], FVector2f(X + 22.f, Base + 29.f), P.Caps(13.f, bLive), Faded(I <= Step ? Bone : Steel, Alpha));
		}
		return P.Layer + 4;
	}

	void Set(int32 InStep, float InShown, float InFade)
	{
		Step = InStep;
		Shown = InShown;
		Fade = InFade;
		Invalidate(EInvalidateWidgetReason::Paint);
	}

	float GetShown() const { return Shown; }

private:
	static FLinearColor Faded(const FLinearColor& Color, float Alpha) { return Color.CopyWithNewOpacity(Color.A * Alpha); }

	FSlateBrush Splash;
	FSlateBrush Logo;
	int32 Step = LoadLevel;
	float Shown = 0.03f;
	float Fade = 0.f;
};

bool ULoadingScreen::IsUp(const UWorld* World)
{
	const ULoadingScreen* Loading = World ? World->GetSubsystem<ULoadingScreen>() : nullptr;
	return Loading && Loading->bUp;
}

void ULoadingScreen::CoverLevelLoads()
{
	if (!IsMoviePlayerEnabled())
	{
		return;
	}
	GetMoviePlayer()->OnPrepareLoadingScreen().AddLambda([]
	{
		if (CVarLoading.GetValueOnAnyThread() == 0)
		{
			return;
		}
		FLoadingScreenAttributes Attributes;
		Attributes.WidgetLoadingScreen = SNew(SLoadingScreen);
		Attributes.bMoviesAreSkippable = false;
		GetMoviePlayer()->SetupLoadingScreen(Attributes);
	});
}

bool ULoadingScreen::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && FApp::CanEverRender() && Super::ShouldCreateSubsystem(Outer);
}

TStatId ULoadingScreen::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(ULoadingScreen, STATGROUP_Tickables);
}

void ULoadingScreen::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);
	UGameViewportClient* View = World.GetGameViewport();
	if (!View || CVarLoading.GetValueOnGameThread() == 0 || !TActorIterator<AExcavator>(&World))
	{
		return;
	}
	bUp = true;
	// The engine's own notes, such as "Preparing Shaders", would show on top.
	bMessagesWereOn = GAreScreenMessagesEnabled;
	GAreScreenMessagesEnabled = false;
	Step = LoadSite;
	Started = LastProgress = FPlatformTime::Seconds();
	Screen = SNew(SLoadingScreen);
	Screen->Set(Step, 1.f / float(NumLoadSteps), 0.f);
	// Above the operator's display.
	View->AddViewportWidgetContent(Screen.ToSharedRef(), 1000);
}

void ULoadingScreen::Remove()
{
	if (Screen)
	{
		if (UGameViewportClient* View = GetWorld()->GetGameViewport())
		{
			View->RemoveViewportWidgetContent(Screen.ToSharedRef());
		}
		Screen.Reset();
		GAreScreenMessagesEnabled = bMessagesWereOn;
	}
	bUp = false;
}

void ULoadingScreen::Deinitialize()
{
	Remove();
	Super::Deinitialize();
}

int32 ULoadingScreen::Remaining(int32 InStep) const
{
	switch (InStep)
	{
	case LoadSite:
		for (const AJobSite* Site : TActorRange<AJobSite>(GetWorld()))
		{
			return Site->IsDressed() ? 0 : 1;
		}
		return 0;
	case LoadSoil:
		for (const AGradeJob* Job : TActorRange<AGradeJob>(GetWorld()))
		{
			return Job->GetGround().Size.X > 0 ? 0 : 1;
		}
		return 0;
	case LoadTextures:
		return IStreamingManager::Get().GetNumWantingResources();
	case LoadShaders:
		return int32(PipelineStateCache::NumActivePrecacheRequests()) + FAssetCompilingManager::Get().GetNumRemainingAssets() + (GShaderCompilingManager ? GShaderCompilingManager->GetNumRemainingJobs() : 0);
	default:
		return FMath::Max(0, WantedFrames - SteadyFrames);
	}
}

void ULoadingScreen::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!Screen)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (!bUp)
	{
		const float Fade = float((Now - FadeStart) / FadeSeconds);
		if (Fade >= 1.f)
		{
			Remove();
			return;
		}
		Screen->Set(NumLoadSteps, 1.f, FMath::SmoothStep(0.f, 1.f, Fade));
		return;
	}

	// One late frame sets the count back a little. A run of them holds it at zero.
	SteadyFrames = Step != LoadFrames ? 0 : DeltaSeconds < SlowFrame ? SteadyFrames + 1 : FMath::Max(0, SteadyFrames - 8);
	const int32 Left = Remaining(Step);
	Most = FMath::Max(Most, Left);
	if (Left < Least)
	{
		Least = Left;
		LastProgress = Now;
	}
	const bool bStuck = Now - LastProgress > GiveUpSeconds;
	if (Left == 0 || bStuck)
	{
		UE_LOG(LogLoading, Display, TEXT("LOADING %s %s at %.1f s, %d left of %d"), StepNames[Step], bStuck ? TEXT("gave up") : TEXT("ready"), Now - Started, Left, Most);
		++Step;
		Most = 0;
		Least = MAX_int32;
		LastProgress = Now;
		if (Step == NumLoadSteps)
		{
			bUp = false;
			FadeStart = Now;
			return;
		}
	}
	// The bar only ever moves forward.
	const float Done = Most > 0 ? 1.f - float(Least) / Most : 0.f;
	const float Target = FMath::Max(Screen->GetShown(), (Step + FMath::Clamp(Done, 0.f, 1.f)) / float(NumLoadSteps));
	Screen->Set(Step, FMath::FInterpTo(Screen->GetShown(), Target, FMath::Min(DeltaSeconds, 0.1f), 9.f), 0.f);
}
