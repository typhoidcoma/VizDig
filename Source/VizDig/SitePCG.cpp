#include "SitePCG.h"

#include "Async/ParallelFor.h"
#include "Data/PCGBasePointData.h"
#include "Helpers/PCGHelpers.h"
#include "JobSite.h"
#include "PCGComponent.h"
#include "PCGContext.h"
#include "PCGPin.h"

namespace
{
	TSharedPtr<const FSiteLayout> FindLayout(const FPCGContext* Context)
	{
		const UPCGComponent* Component = Cast<UPCGComponent>(Context->ExecutionSource.GetObject());
		const AJobSite* Site = Component ? Cast<AJobSite>(Component->GetOwner()) : nullptr;
		if (!Site || !Site->GetLayout())
		{
			PCGE_LOG_C(Error, GraphAndLog, Context, NSLOCTEXT("VizDig", "NoSite", "This node only works in a graph run by a Job Site."));
			return nullptr;
		}
		return Site->GetLayout();
	}

	/** The layout lives on the actor, so results can't be reused between sites and must be read on the game thread. */
	class FSiteElement : public IPCGElement
	{
	public:
		virtual bool IsCacheable(const UPCGSettings*) const override { return false; }
		virtual bool CanExecuteOnlyOnMainThread(FPCGContext*) const override { return true; }
	};

	class FSitePiecesElement : public FSiteElement
	{
	protected:
		virtual bool ExecuteInternal(FPCGContext* Context) const override
		{
			const UPCGSitePiecesSettings* Settings = Context->GetInputSettings<UPCGSitePiecesSettings>();
			const TSharedPtr<const FSiteLayout> Layout = FindLayout(Context);
			if (!Layout)
			{
				return true;
			}
			const TArray<FSitePlaced>& Pieces = Layout->GetPieces(Settings->Piece);
			UPCGBasePointData* Points = FPCGContext::NewPointData_AnyThread(Context);
			Points->SetNumPoints(Pieces.Num());
			Points->AllocateProperties(EPCGPointNativeProperties::Transform | EPCGPointNativeProperties::Seed);
			auto Transforms = Points->GetTransformValueRange(false);
			auto Seeds = Points->GetSeedValueRange(false);
			for (int32 I = 0; I < Pieces.Num(); ++I)
			{
				Transforms[I] = Pieces[I].Transform;
				Seeds[I] = PCGHelpers::ComputeSeedFromPosition(Pieces[I].Transform.GetLocation());
			}
			Context->OutputData.TaggedData.Emplace_GetRef().Data = Points;
			return true;
		}
	};

	class FSiteGroundElement : public FSiteElement
	{
	protected:
		virtual bool ExecuteInternal(FPCGContext* Context) const override
		{
			const UPCGSiteGroundSettings* Settings = Context->GetInputSettings<UPCGSiteGroundSettings>();
			const TSharedPtr<const FSiteLayout> Layout = FindLayout(Context);
			if (!Layout)
			{
				return true;
			}
			for (const FPCGTaggedData& Input : Context->InputData.GetInputsByPin(PCGPinConstants::DefaultInputLabel))
			{
				const UPCGBasePointData* In = Cast<UPCGBasePointData>(Input.Data);
				if (!In)
				{
					continue;
				}
				const auto InTransforms = In->GetConstTransformValueRange();
				const auto InSeeds = In->GetConstSeedValueRange();
				const int32 Num = In->GetNumPoints();
				TArray<FTransform> Dropped;
				TArray<uint8> Keep;
				Dropped.SetNum(Num);
				Keep.SetNumZeroed(Num);
				const double MinUp = FMath::Cos(FMath::DegreesToRadians(Settings->MaxSlope));
				ParallelFor(Num, [&](int32 I)
				{
					const FVector2D P(InTransforms[I].GetLocation());
					if (FMath::Max(FMath::Abs(P.X), FMath::Abs(P.Y)) > FSiteLayout::Extent)
					{
						return;
					}
					// Each point draws its own number, so the outcome doesn't depend on order.
					FRandomStream Random(HashCombine(uint32(InSeeds[I]), uint32(Layout->Seed)));
					if (Random.FRand() >= Settings->Amount * Layout->ZoneShare(Settings->Zone, P) || Layout->Clearance(P) < Settings->Clearance)
					{
						return;
					}
					const FVector Up = Layout->Normal(P);
					if (Up.Z < MinUp)
					{
						return;
					}
					FTransform T = InTransforms[I];
					T.SetLocation(FVector(P, Layout->Height(P)));
					T.SetRotation(FQuat::FindBetweenNormals(FVector::UpVector, FMath::Lerp(FVector::UpVector, Up, Settings->FollowSlope).GetSafeNormal()) * T.GetRotation());
					Dropped[I] = T;
					Keep[I] = 1;
				});
				TArray<int32> Kept;
				for (int32 I = 0; I < Num; ++I)
				{
					if (Keep[I])
					{
						Kept.Add(I);
					}
				}
				UPCGBasePointData* Out = FPCGContext::NewPointData_AnyThread(Context);
				FPCGInitializeFromDataParams Params(In);
				Params.bInheritSpatialData = false;
				Out->InitializeFromDataWithParams(Params);
				Out->SetPointsFrom(In, Kept);
				Out->AllocateProperties(EPCGPointNativeProperties::Transform);
				auto Transforms = Out->GetTransformValueRange(false);
				for (int32 I = 0; I < Kept.Num(); ++I)
				{
					Transforms[I] = Dropped[Kept[I]];
				}
				FPCGTaggedData& Output = Context->OutputData.TaggedData.Add_GetRef(Input);
				Output.Data = Out;
				Output.Pin = PCGPinConstants::DefaultOutputLabel;
			}
			return true;
		}
	};
}

FPCGElementPtr UPCGSitePiecesSettings::CreateElement() const
{
	return MakeShared<FSitePiecesElement>();
}

FPCGElementPtr UPCGSiteGroundSettings::CreateElement() const
{
	return MakeShared<FSiteGroundElement>();
}
