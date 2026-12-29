#pragma once

#include "Blueprint/UserWidget.h"
#include "PauseMenu.generated.h"

class AExcavator;
class AGradeJob;
struct FHudPainter;

/** Stops the game and shows what an operator does between digs, beside every control. Works by mouse, keyboard or gamepad. */
UCLASS()
class VIZDIG_API UPauseMenu : public UUserWidget
{
	GENERATED_BODY()

public:
	UPauseMenu(const FObjectInitializer& Init);

	/** Pauses the game and shows the menu. Does nothing while the site is loading. */
	static void Open(APlayerController& Player);
	void Close();

protected:
	virtual void NativeTick(const FGeometry& Geometry, float DeltaSeconds) override;
	virtual int32 NativePaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const override;
	virtual FReply NativeOnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override;
	virtual FReply NativeOnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event) override;
	virtual FReply NativeOnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override;

private:
	enum ERow : int32 { Resume, Restart, Finish, Level, Script, ByLidar, Quit, NumRows };

	bool CanUse(int32 Row) const;
	void Step(int32 Way);
	void Use(int32 Row);
	/** The row under a pointer, or NumRows. */
	int32 RowAt(const FGeometry& Geometry, const FPointerEvent& Event) const;
	void PaintRows(FHudPainter& P, const FVector2f& Corner) const;
	void PaintControls(FHudPainter& P, const FVector2f& Corner) const;

	TWeakObjectPtr<AExcavator> Machine;
	TWeakObjectPtr<AGradeJob> Job;
	int32 Selected = Resume;
	bool bPad = false;
};
