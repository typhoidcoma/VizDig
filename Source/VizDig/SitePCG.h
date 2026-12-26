#pragma once

#include "PCGSettings.h"
#include "SiteLayout.h"
#include "SitePCG.generated.h"

/** Makes a point for each thing of one kind that the site's layout has placed. */
UCLASS(BlueprintType, ClassGroup = (Procedural))
class VIZDIG_API UPCGSitePiecesSettings : public UPCGSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = Settings)
	ESitePiece Piece = ESitePiece::Stake;

#if WITH_EDITOR
	virtual FName GetDefaultNodeName() const override { return TEXT("SitePieces"); }
	virtual FText GetDefaultNodeTitle() const override { return NSLOCTEXT("VizDig", "SitePieces", "Site Pieces"); }
	virtual FText GetNodeTooltipText() const override { return NSLOCTEXT("VizDig", "SitePiecesTip", "Points where the job site's layout places things of one kind."); }
	virtual EPCGSettingsType GetType() const override { return EPCGSettingsType::Spatial; }
#endif

protected:
	virtual TArray<FPCGPinProperties> InputPinProperties() const override { return {}; }
	virtual TArray<FPCGPinProperties> OutputPinProperties() const override { return DefaultPointOutputPinProperties(); }
	virtual FPCGElementPtr CreateElement() const override;
};

/** Drops points onto the site's ground, and keeps those that suit one kind of ground and stay clear of the machines. */
UCLASS(BlueprintType, ClassGroup = (Procedural))
class VIZDIG_API UPCGSiteGroundSettings : public UPCGSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = Settings)
	ESiteZone Zone = ESiteZone::Field;

	/** Share of points kept where the ground suits them fully. */
	UPROPERTY(EditAnywhere, Category = Settings, meta = (ClampMin = "0", ClampMax = "1"))
	double Amount = 1.0;

	/** Room to leave around the machines and everything the layout placed. */
	UPROPERTY(EditAnywhere, Category = Settings, meta = (Units = "cm"))
	double Clearance = 50.0;

	/** How far to lean with the slope. 0 stays upright. */
	UPROPERTY(EditAnywhere, Category = Settings, meta = (ClampMin = "0", ClampMax = "1"))
	double FollowSlope = 0.0;

	/** Steeper ground than this gets nothing. */
	UPROPERTY(EditAnywhere, Category = Settings, meta = (ClampMin = "0", ClampMax = "90", Units = "deg"))
	double MaxSlope = 40.0;

#if WITH_EDITOR
	virtual FName GetDefaultNodeName() const override { return TEXT("SiteGround"); }
	virtual FText GetDefaultNodeTitle() const override { return NSLOCTEXT("VizDig", "SiteGround", "Site Ground"); }
	virtual FText GetNodeTooltipText() const override { return NSLOCTEXT("VizDig", "SiteGroundTip", "Drops points onto the job site and keeps those that belong there."); }
	virtual EPCGSettingsType GetType() const override { return EPCGSettingsType::Spatial; }
#endif

protected:
	virtual TArray<FPCGPinProperties> InputPinProperties() const override { return DefaultPointInputPinProperties(); }
	virtual TArray<FPCGPinProperties> OutputPinProperties() const override { return DefaultPointOutputPinProperties(); }
	virtual FPCGElementPtr CreateElement() const override;
};
