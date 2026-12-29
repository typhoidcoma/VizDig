#pragma once

#include "Blueprint/UserWidget.h"
#include "GameFramework/HUD.h"
#include "Styling/SlateBrush.h"
#include "JobHud.generated.h"

class AExcavator;
class AGradeJob;
class UTexture2D;
struct FCompositeFont;
struct FCycleRecord;
struct FHudPainter;

/**
 * The operator's display: grade score, loads, cut and fill map, cycle timing, and the report when the job ends.
 * It only reads the job. WBP_JobHud sets the style.
 */
UCLASS()
class VIZDIG_API UJobHud : public UUserWidget
{
	GENERATED_BODY()

public:
	UJobHud(const FObjectInitializer& Init);

	UPROPERTY(EditAnywhere, Category = "Style")
	FLinearColor Accent;

	UPROPERTY(EditAnywhere, Category = "Style", meta = (ClampMin = "0", ClampMax = "1"))
	float PanelOpacity = 0.86f;

	/** Makes the whole display bigger or smaller. */
	UPROPERTY(EditAnywhere, Category = "Style", meta = (ClampMin = "0.5", ClampMax = "2"))
	float Size = 1.f;

	/** Numbers change this many times a second, so they can be read. */
	UPROPERTY(EditAnywhere, Category = "Style", meta = (ClampMin = "1", ClampMax = "30"))
	float UpdatesPerSecond = 5.f;

	/** Color of ground this far above (cut) or below (fill) the target. */
	static FLinearColor GradeColor(double ErrorCm, double ToleranceCm);

protected:
	virtual void NativeConstruct() override;
	virtual void NativeTick(const FGeometry& Geometry, float DeltaSeconds) override;
	virtual int32 NativePaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const override;

private:
	/** What the panels show. Copied from the job a few times a second. */
	struct FReadings
	{
		double RmsCm = 0.0;
		double InTolerance = 0.0;
		double CutM3 = 0.0;
		double FillM3 = 0.0;
		double OutsideM3 = 0.0;
		double BucketKg = 0.0;
		double BucketFill = 0.0;
		double TruckKg = 0.0;
		double MovedKg = 0.0;
		double TonnesPerHour = 0.0;
		double Fps = 0.0;
		double GpuMs = 0.0;
		double Score = 0.0;
		double BucketCm = 0.0;
		bool bBucketOver = false;
	};

	void UpdateMap();
	/** Draws the latest scan as points, seen from behind and above the machine. */
	void UpdateCloud();
	void PaintLidar(FHudPainter& P, const FVector2f& At, float Width) const;
	void PaintGrade(FHudPainter& P) const;
	void PaintLoad(FHudPainter& P) const;
	void PaintMapPanel(FHudPainter& P) const;
	void PaintMap(FHudPainter& P, const FVector2f& At, float Width) const;
	/** Height of the map when it is this wide. */
	float MapHeight(float Width) const;
	float MapPanelHeight() const;
	void PaintMapKey(FHudPainter& P, const FVector2f& At, float Width) const;
	void PaintDepthGauge(FHudPainter& P) const;
	/** Wear on the machine, and the time left. */
	void PaintMachine(FHudPainter& P) const;
	void PaintCompare(FHudPainter& P, const FVector2f& At, float Width) const;
	void PaintCycle(FHudPainter& P) const;
	void PaintStatus(FHudPainter& P) const;
	/** What to do and what it takes, until the clock starts. */
	void PaintBrief(FHudPainter& P) const;
	void PaintDepths(FHudPainter& P) const;
	void PaintReport(FHudPainter& P) const;
	/** Live is the phase to draw in the accent color, or -1. Returns the bar's end. */
	float PaintCycleBar(FHudPainter& P, const FCycleRecord& Cycle, const FVector2f& At, float Height, float PerSecond, int32 Live, bool bNames) const;

	TWeakObjectPtr<AExcavator> Machine;
	TWeakObjectPtr<AGradeJob> Job;
	FReadings Now;
	double SinceUpdate = 1.0;
	double SinceShot = 0.0;
	int32 NumShots = 0;
	double Frames = 0.0;
	double FrameSeconds = 0.0;
	double GpuTotal = 0.0;
	uint32 MapVersion = 0;
	uint32 CloudScan = 0;
	bool bShowLidar = false;
	/** The script went by the sensors last frame. */
	bool bWasByLidar = false;

	UPROPERTY()
	TObjectPtr<UObject> NumberFace;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> Map;
	FSlateBrush MapBrush;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> Cloud;
	FSlateBrush CloudBrush;
	TSharedPtr<FCompositeFont> NumberFont;
};

/** Puts the display on screen. */
UCLASS()
class VIZDIG_API AExcavatorHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	UPROPERTY(Transient)
	TObjectPtr<UJobHud> Display;
};
