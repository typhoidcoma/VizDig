#include "PauseMenu.h"

#include "DumpTruck.h"
#include "EngineUtils.h"
#include "Excavator.h"
#include "GameFramework/PlayerController.h"
#include "GradeJob.h"
#include "HAL/IConsoleManager.h"
#include "HudPainter.h"
#include "InputCoreTypes.h"
#include "Kismet/KismetSystemLibrary.h"
#include "LoadingScreen.h"

using namespace Nascori;

namespace
{
	const FVector2f PanelSize(1480.f, 860.f);
	constexpr float Edge = 40.f;
	constexpr float RowsTop = 118.f, RowStep = 92.f, RowHeight = 80.f, RowWidth = 400.f;

	/** Text in [brackets] is drawn as a key. */
	struct FControl { const TCHAR* Action; const TCHAR* Pad; const TCHAR* Keys; };
	struct FControlGroup { const TCHAR* Name; TArray<FControl> Controls; };

	TArray<FControlGroup> Controls()
	{
		TArray<FControlGroup> Groups = {
			{ TEXT("ARM"), {
				{ TEXT("Swing left, right"), TEXT("[Left stick] left, right"), TEXT("[A] [D]") },
				{ TEXT("Stick out, in"), TEXT("[Left stick] up, down"), TEXT("[W] [S]") },
				{ TEXT("Boom down, up"), TEXT("[Right stick] up, down"), TEXT("[Down] [Up]") },
				{ TEXT("Bucket curl, dump"), TEXT("[Right stick] left, right"), TEXT("[Left] [Right]") },
				{ TEXT("Gently"), TEXT("Push the stick less"), TEXT("Hold [Shift]") } } },
			{ TEXT("TRACKS"), {
				{ TEXT("Left track"), TEXT("[LT]  back: hold [LB] too"), TEXT("[Space] + [W] [S] drive") },
				{ TEXT("Right track"), TEXT("[RT]  back: hold [RB] too"), TEXT("[Space] + [A] [D] turn") } } },
			{ TEXT("JOB"), {
				{ TEXT("Send the truck"), TEXT("[A]"), TEXT("[T]") },
				{ TEXT("Grade assist on, off"), TEXT("[B]  hold to pause it"), TEXT("[F]") },
				{ TEXT("Grade colors on the ground"), TEXT("[X]"), TEXT("[G]") },
				{ TEXT("Map or lidars"), TEXT("[View]"), TEXT("[L]") } } },
			{ TEXT("CAMERA"), {
				{ TEXT("Next view"), TEXT("[Y]"), TEXT("[1] [2] [3]") },
				{ TEXT("Look around"), TEXT("[D-pad]"), TEXT("Mouse") },
				{ TEXT("Zoom"), TEXT("Click [Right stick]"), TEXT("Mouse wheel") } } } };
		if (!ADumpTruck::IsUsed())
		{
			Groups[2].Controls.RemoveAt(0);
		}
		return Groups;
	}

	/** The widget's units per pixel of the painter, so the panel fits any window. */
	float ScaleFor(const FGeometry& Geometry)
	{
		const FVector2f Local(Geometry.GetLocalSize());
		return FMath::Max(0.1f, FMath::Min(Local.Y / 1080.f, Local.X / (PanelSize.X + 60.f)));
	}

	FVector2f CornerFor(const FGeometry& Geometry)
	{
		return 0.5f * (FVector2f(Geometry.GetLocalSize()) / ScaleFor(Geometry) - PanelSize);
	}

	/** Draws text with its [keys] boxed. */
	void PaintKeys(FHudPainter& P, const FString& Words, FVector2f At, const FLinearColor& Color)
	{
		const FSlateFontInfo Font = P.Words(13.f), KeyFont = P.Words(12.f, true);
		int32 From = 0;
		while (From < Words.Len())
		{
			const bool bKey = Words[From] == TEXT('[');
			int32 To = Words.Find(bKey ? TEXT("]") : TEXT("["), ESearchCase::CaseSensitive, ESearchDir::FromStart, From + 1);
			To = To == INDEX_NONE ? Words.Len() : To;
			const FString Part = Words.Mid(From + bKey, To - From - bKey);
			if (bKey)
			{
				const float W = FMath::Max(26.f, P.Measure(Part, KeyFont).X + 16.f);
				P.Box(At + FVector2f(0, -3), FVector2f(W, 25), Steel.CopyWithNewOpacity(0.55f * Color.A), 4.f);
				P.Layer += 1;
				P.Box(At + FVector2f(1, -2), FVector2f(W - 2, 23), Graphite, 4.f);
				P.Layer -= 1;
				P.Text(Part, At + FVector2f(0.5f * W, 0.5f), KeyFont, Color, EAlign::Center);
				At.X += W + 6.f;
			}
			else if (!Part.TrimStartAndEnd().IsEmpty())
			{
				At.X += P.Text(Part.TrimStartAndEnd(), At, Font, Color) + 6.f;
			}
			From = To + bKey;
		}
	}
}

static FAutoConsoleCommandWithWorld PauseCommand(TEXT("VizDig.Pause"), TEXT("Opens the pause menu. The editor uses Escape to end play."), FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
{
	if (APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr)
	{
		UPauseMenu::Open(*Player);
	}
}));

static FAutoConsoleCommandWithWorld RestartCommand(TEXT("VizDig.Restart"), TEXT("Starts a fresh pit at the current level, as Restart in the pause menu does."), FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
{
	const APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
	if (AExcavator* Machine = Player ? Cast<AExcavator>(Player->GetPawn()) : nullptr)
	{
		Machine->Do(EOperatorCommand::Restart);
	}
}));

UPauseMenu::UPauseMenu(const FObjectInitializer& Init)
	: Super(Init)
{
	SetIsFocusable(true);
}

void UPauseMenu::Open(APlayerController& Player)
{
	UWorld* World = Player.GetWorld();
	AExcavator* Pawn = Cast<AExcavator>(Player.GetPawn());
	if (!Pawn || World->IsPaused() || ULoadingScreen::IsUp(World) || !Player.SetPause(true))
	{
		return;
	}
	UPauseMenu* Menu = CreateWidget<UPauseMenu>(&Player);
	Menu->Machine = Pawn;
	Menu->bPad = Pawn->IsOnGamepad();
	for (AGradeJob* Found : TActorRange<AGradeJob>(World))
	{
		Menu->Job = Found;
		break;
	}
	Menu->AddToViewport(100);
	// A key held now would otherwise still count as held afterwards.
	Player.FlushPressedKeys();
	FInputModeUIOnly Mode;
	Mode.SetWidgetToFocus(Menu->TakeWidget());
	Player.SetInputMode(Mode);
	Player.SetShowMouseCursor(true);
}

void UPauseMenu::Close()
{
	if (APlayerController* Player = GetOwningPlayer())
	{
		Player->SetShowMouseCursor(false);
		Player->SetInputMode(FInputModeGameOnly());
		Player->SetPause(false);
	}
	RemoveFromParent();
}

void UPauseMenu::NativeTick(const FGeometry& Geometry, float DeltaSeconds)
{
	Super::NativeTick(Geometry, DeltaSeconds);
	// Clicking another window and coming back can lose it.
	if (FSlateApplication::Get().IsActive() && !HasAnyUserFocus())
	{
		SetFocus();
	}
}

bool UPauseMenu::CanUse(int32 Row) const
{
	return Row != Finish || (Job.IsValid() && Job->GetStage() == EJobStage::Working);
}

void UPauseMenu::Step(int32 Way)
{
	do
	{
		Selected = (Selected + Way + NumRows) % NumRows;
	} while (!CanUse(Selected));
}

void UPauseMenu::Use(int32 Row)
{
	if (!CanUse(Row) || !Machine.IsValid())
	{
		return;
	}
	switch (Row)
	{
	case Resume: Close(); break;
	case Restart: Close(); Machine->Do(EOperatorCommand::Restart); break;
	case Finish: Close(); Machine->Do(EOperatorCommand::Finish); break;
	case Script: Close(); Machine->Do(EOperatorCommand::WatchScript); break;
	case ByLidar: Close(); Machine->Do(EOperatorCommand::WatchByLidar); break;
	case Level: AExcavator::SetLevel(AExcavator::GetLevel() % 5 + 1); break;
	case Quit: UKismetSystemLibrary::QuitGame(this, GetOwningPlayer(), EQuitPreference::Quit, false); break;
	default: break;
	}
}

FReply UPauseMenu::NativeOnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event)
{
	const FKey Key = Event.GetKey();
	bPad = Key.IsGamepadKey();
	const auto Is = [&](std::initializer_list<FKey> Keys) { return Algo::AnyOf(Keys, [&](const FKey& Other) { return Other == Key; }); };
	if (Is({ EKeys::Up, EKeys::W, EKeys::Gamepad_DPad_Up, EKeys::Gamepad_LeftStick_Up })) { Step(-1); }
	else if (Is({ EKeys::Down, EKeys::S, EKeys::Gamepad_DPad_Down, EKeys::Gamepad_LeftStick_Down })) { Step(1); }
	else if (Selected == Level && Is({ EKeys::Left, EKeys::A, EKeys::Gamepad_DPad_Left, EKeys::Gamepad_LeftStick_Left })) { AExcavator::SetLevel(AExcavator::GetLevel() - 1); }
	else if (Selected == Level && Is({ EKeys::Right, EKeys::D, EKeys::Gamepad_DPad_Right, EKeys::Gamepad_LeftStick_Right })) { AExcavator::SetLevel(AExcavator::GetLevel() + 1); }
	// The press that opened the menu may still be held.
	else if (!Event.IsRepeat() && Is({ EKeys::Enter, EKeys::SpaceBar, EKeys::Gamepad_FaceButton_Bottom })) { Use(Selected); }
	else if (!Event.IsRepeat() && Is({ EKeys::Escape, EKeys::Gamepad_FaceButton_Right, EKeys::Gamepad_Special_Right })) { Close(); }
	// The console still opens.
	else if (Key == EKeys::Tilde) { return FReply::Unhandled(); }
	return FReply::Handled();
}

int32 UPauseMenu::RowAt(const FGeometry& Geometry, const FPointerEvent& Event) const
{
	const FVector2f At = FVector2f(Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition())) / ScaleFor(Geometry) - CornerFor(Geometry) - FVector2f(Edge, RowsTop);
	const int32 Row = FMath::FloorToInt32(At.Y / RowStep);
	return At.X >= 0.f && At.X <= RowWidth && Row >= 0 && Row < NumRows && At.Y - Row * RowStep <= RowHeight && CanUse(Row) ? Row : int32(NumRows);
}

FReply UPauseMenu::NativeOnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event)
{
	const int32 Row = RowAt(Geometry, Event);
	if (Row != NumRows && !Event.GetCursorDelta().IsNearlyZero())
	{
		Selected = Row;
		bPad = false;
	}
	return FReply::Handled();
}

FReply UPauseMenu::NativeOnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event)
{
	const int32 Row = RowAt(Geometry, Event);
	if (Row != NumRows && Event.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		Selected = Row;
		Use(Row);
	}
	return FReply::Handled();
}

int32 UPauseMenu::NativePaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const
{
	Layer = Super::NativePaint(Args, Geometry, CullingRect, Out, Layer, Style, bParentEnabled);
	const FVector2f Local(Geometry.GetLocalSize());
	const float Scale = ScaleFor(Geometry);
	FHudPainter P{ Geometry, Out, Layer + 1, Scale, Local.X / Scale, Local.Y / Scale, nullptr, NasaOrange, 0.94f };
	P.Box(FVector2f::ZeroVector, FVector2f(P.Width, P.Height), Carbon.CopyWithNewOpacity(0.45f));
	P.Layer += 2;
	const FVector2f Corner = CornerFor(Geometry);
	P.Panel(Corner, PanelSize);
	P.Title(TEXT("PAUSED"), Corner + FVector2f(Edge, 32));
	P.Text(TEXT("VIZDIG"), Corner + FVector2f(Edge, 46), P.Words(28.f, true), Bone);
	P.Text(FString::Printf(TEXT("Created by %s"), Author), Corner + FVector2f(Edge, 84), P.Words(13.f), Steel);
	P.Box(Corner + FVector2f(Edge + RowWidth + 36.f, 32), FVector2f(1, PanelSize.Y - 64.f), Line);
	PaintRows(P, Corner + FVector2f(Edge, RowsTop));
	PaintControls(P, Corner + FVector2f(Edge + RowWidth + 72.f, 32));
	PaintKeys(P, bPad ? TEXT("[D-pad] choose  [A] select  [B] resume") : TEXT("[Up] [Down] choose  [Enter] select  [Esc] resume"), Corner + FVector2f(Edge, PanelSize.Y - 58.f), Steel);
	return P.Layer + 6;
}

void UPauseMenu::PaintRows(FHudPainter& P, const FVector2f& Corner) const
{
	const int32 Next = AExcavator::GetLevel();
	const bool bByLidar = AExcavator::IsScriptedBySensors(), bExact = AExcavator::IsScripted() && !bByLidar;
	const FString Names[] = { TEXT("Resume"), TEXT("Restart"), TEXT("Finish and score"), FString::Printf(TEXT("Level %d"), Next), bExact ? TEXT("Take the levers") : TEXT("Watch the script"),
		bByLidar ? TEXT("Take the levers") : TEXT("Watch it dig by lidar"), TEXT("Quit") };
	const FString Notes[] = {
		TEXT("Back to the dig"),
		FString::Printf(TEXT("A fresh pit at level %d"), Next),
		!CanUse(Finish) ? FString(TEXT("Dig first")) : Job->HasPassed() ? FString(TEXT("You passed. See the report")) : FString::Printf(TEXT("Not passed yet: %.0f%% green, you need %.0f%%"), FMath::FloorToDouble(100.0 * Job->GetResult().InTolerance), Job->PassMark),
		TEXT("For the next pit, 1 to 5"),
		bExact ? TEXT("Starts a fresh pit for you") : TEXT("It knows the exact ground"),
		bByLidar ? TEXT("Starts a fresh pit for you") : TEXT("It only knows what its sensors tell it"),
		TEXT("Close the game") };
	static_assert(UE_ARRAY_COUNT(Names) == NumRows && UE_ARRAY_COUNT(Notes) == NumRows);
	for (int32 I = 0; I < NumRows; ++I)
	{
		const FVector2f At = Corner + FVector2f(0, I * RowStep);
		const bool bOn = I == Selected;
		const float Alpha = CanUse(I) ? 1.f : 0.35f;
		P.Box(At, FVector2f(RowWidth, RowHeight), bOn ? P.Accent : Graphite.CopyWithNewOpacity(0.8f * Alpha), 4.f);
		const FLinearColor Ink = bOn ? Carbon : Bone.CopyWithNewOpacity(Alpha);
		P.Text(Names[I], At + FVector2f(22, 13), P.Words(19.f, true), Ink);
		P.Text(Notes[I], At + FVector2f(22, 46), P.Words(12.f), bOn ? Carbon : Steel.CopyWithNewOpacity(Alpha));
		if (I == Level)
		{
			P.Layer += 1;
			for (int32 Step = 1; Step <= 5; ++Step)
			{
				P.Box(At + FVector2f(RowWidth - 22.f - 24.f * (6 - Step), 28), FVector2f(18, 24), (bOn ? Carbon : Bone).CopyWithNewOpacity(Step <= Next ? 1.f : 0.22f), 2.f);
			}
			P.Layer -= 1;
		}
	}
}

void UPauseMenu::PaintControls(FHudPainter& P, const FVector2f& Corner) const
{
	constexpr float PadAt = 300.f, KeysAt = 600.f, W = 896.f, RowH = 34.f;
	// The set in use is the brighter one.
	const FLinearColor PadInk = Bone.CopyWithNewOpacity(bPad ? 1.f : 0.6f), KeyInk = Bone.CopyWithNewOpacity(bPad ? 0.6f : 1.f);
	P.Text(TEXT("XBOX CONTROLLER"), Corner + FVector2f(PadAt, 0), P.Caps(12.f, true), bPad ? P.Accent : Steel);
	P.Text(TEXT("KEYBOARD AND MOUSE"), Corner + FVector2f(KeysAt, 0), P.Caps(12.f, true), bPad ? Steel : P.Accent);
	float Y = 0.f;
	for (const FControlGroup& Group : Controls())
	{
		P.Title(Group.Name, Corner + FVector2f(0, Y), W);
		Y += 38.f;
		for (const FControl& Control : Group.Controls)
		{
			P.Text(Control.Action, Corner + FVector2f(12, Y), P.Words(13.f), Bone);
			PaintKeys(P, Control.Pad, Corner + FVector2f(PadAt, Y), PadInk);
			PaintKeys(P, Control.Keys, Corner + FVector2f(KeysAt, Y), KeyInk);
			Y += RowH;
		}
		Y += 26.f;
	}
}
