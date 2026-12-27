#include "MachineSound.h"

#include "Components/AudioComponent.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"

static TAutoConsoleVariable<float> CVarSoundVolume(TEXT("VizDig.Sound.Volume"), 1.f, TEXT("Loudness of the machines and the wind. 0 is silent."));
static TAutoConsoleVariable<FString> CVarSoundSolo(TEXT("VizDig.Sound.Solo"), TEXT(""), TEXT("Plays only this loop, such as Dig, Engine or Hydraulics, to tune it by ear. Empty plays everything."));

namespace
{
	/** What a closed cab lets through. */
	constexpr float CabHertz = 1400.f;
	constexpr double CabVolume = 0.6;
	/** Brings the mix up to the usual loudness of a game, with room left for the bangs. Set from recordings of the output. */
	constexpr double LoopGain = 2.0;
	constexpr double HitGain = 1.7;
}

UMachineSound::UMachineSound()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UMachineSound::BeginPlay()
{
	Super::BeginPlay();
	// Not in the constructor: that would hold them for as long as the editor runs, and importing a new version over one would crash it.
	for (const TCHAR* Name : { TEXT("Engine"), TEXT("EngineLoad"), TEXT("Hydraulics"), TEXT("Tracks"), TEXT("TrackSqueal"), TEXT("Dig"), TEXT("Pour"), TEXT("TruckEngine"), TEXT("Beeper"), TEXT("Wind"),
		TEXT("Scrape"), TEXT("BedThud"), TEXT("Clunk1"), TEXT("Clunk2"), TEXT("Clunk3"), TEXT("Slam"), TEXT("Burst") })
	{
		Sounds.Add(Name, LoadObject<USoundBase>(nullptr, *FString::Printf(TEXT("/Game/VizDig/Audio/S_%s.S_%s"), Name, Name)));
	}
}

void UMachineSound::Loop(FName Name, double Volume, double Pitch, const FVector& At, double Dt)
{
	FLoop& Now = Loops.FindOrAdd(Name);
	UAudioComponent* Player = Now.Player.Get();
	if (!Player)
	{
		USoundBase* Sound = Sounds.FindRef(Name);
		if (!Sound || Volume <= 0.0)
		{
			return;
		}
		Player = NewObject<UAudioComponent>(GetOwner(), NAME_None, RF_Transient);
		Player->SetupAttachment(GetOwner()->GetRootComponent());
		Player->bAutoDestroy = false;
		Player->SetSound(Sound);
		Player->SetVolumeMultiplier(0.f);
		Player->RegisterComponent();
		Player->Play();
		Now.Player = Player;
		Now.Pitch = Pitch;
	}
	// Quick to speak up and slower to die away, as moving iron does.
	const FString Solo = CVarSoundSolo.GetValueOnGameThread();
	const bool bSilent = bMuted || (!Solo.IsEmpty() && Name != FName(*Solo));
	Now.Volume = FMath::FInterpTo(Now.Volume, bSilent ? 0.0 : Volume, Dt, Volume > Now.Volume ? 12.0 : 6.0);
	Now.Pitch = FMath::FInterpTo(Now.Pitch, Pitch, Dt, 8.0);
	Player->SetWorldLocation(At);
	Player->SetVolumeMultiplier(float(LoopGain * Now.Volume * (bInCab ? CabVolume : 1.0) * CVarSoundVolume.GetValueOnGameThread()));
	Player->SetPitchMultiplier(float(FMath::Clamp(Now.Pitch, 0.4, 2.5)));
	Player->SetLowPassFilterEnabled(bInCab);
	Player->SetLowPassFilterFrequency(CabHertz);
}

void UMachineSound::Hit(FName Name, double Volume, const FVector& At, double Pitch)
{
	USoundBase* Sound = Sounds.FindRef(Name);
	const double Loud = FMath::Min(Volume, 1.5) * (bInCab ? CabVolume : 1.0) * CVarSoundVolume.GetValueOnGameThread();
	if (Sound && !bMuted && Loud > 0.02)
	{
		UGameplayStatics::PlaySoundAtLocation(this, Sound, At, float(HitGain * Loud * FMath::FRandRange(0.9, 1.0)), float(Pitch * FMath::FRandRange(0.93, 1.07)));
	}
}

void UMachineSound::Clunk(double Volume, const FVector& At)
{
	static const FName Names[] = { TEXT("Clunk1"), TEXT("Clunk2"), TEXT("Clunk3") };
	Hit(Names[FMath::RandHelper(3)], Volume, At, 0.85);
}
