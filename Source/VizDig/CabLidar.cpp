#include "CabLidar.h"

#include "Async/ParallelFor.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Grade.h"
#include "RHIGPUReadback.h"
#include "RenderingThread.h"
#include "SoilPit.h"
#include "TextureResource.h"

static TAutoConsoleVariable<int32> CVarLidar(TEXT("VizDig.Lidar"), 1, TEXT("Scan the dig with the lidar on the cab. 0 turns it off."));

namespace
{
	/** Fine enough that a beam's pixel is within 0.1 degrees of the beam. The distance is exact for the pixel. */
	constexpr int32 Pixels = 1024;
	/** Closer than this to the machine's own metal counts as the machine. */
	constexpr double SelfCm = 6.0;
	/** Dirt heaped in the bucket or pouring off it isn't ground. */
	constexpr double BucketRoomCm = 25.0;
}

void FLidarMap::Reset(const FIntPoint& Size, double CellSizeM, const FVector2D& OriginM)
{
	Ground.Size = Size;
	Ground.CellSizeM = CellSizeM;
	Ground.OriginM = OriginM;
	Ground.HeightsM.Init(NAN, Size.X * Size.Y);
	++Ground.Version;
	SeenAt.Init(-1.0, Size.X * Size.Y);
}

void FLidarMap::Add(TConstArrayView<FLidarPoint> Points, double Now)
{
	TArray<TPair<int32, float>> Hits;
	Hits.Reserve(Points.Num());
	for (const FLidarPoint& Point : Points)
	{
		const FIntPoint Cell(FMath::FloorToInt32((Point.At.X - Ground.OriginM.X) / Ground.CellSizeM), FMath::FloorToInt32((Point.At.Y - Ground.OriginM.Y) / Ground.CellSizeM));
		if (Point.Hit == ELidarHit::Ground && Cell.X >= 0 && Cell.Y >= 0 && Cell.X < Ground.Size.X && Cell.Y < Ground.Size.Y)
		{
			Hits.Emplace(Cell.X + Ground.Size.X * Cell.Y, Point.At.Z);
		}
	}
	Hits.Sort();
	for (int32 First = 0; First < Hits.Num();)
	{
		int32 End = First;
		while (End < Hits.Num() && Hits[End].Key == Hits[First].Key)
		{
			++End;
		}
		// The middle one, so a stray clod in the air doesn't count.
		const int32 Middle = (First + End) / 2;
		const float Height = (End - First) % 2 ? Hits[Middle].Value : 0.5f * (Hits[Middle - 1].Value + Hits[Middle].Value);
		float& Known = Ground.HeightsM[Hits[First].Key];
		// Small differences are mostly noise, so average them out. A big one means the ground has moved.
		constexpr float Moved = 0.05f, Blend = 0.25f;
		Known = FMath::IsFinite(Known) && FMath::Abs(Height - Known) < Moved ? FMath::Lerp(Known, Height, Blend) : Height;
		SeenAt[Hits[First].Key] = Now;
		First = End;
	}
	++Ground.Version;
}

FLidarCheck FLidarMap::Check(const FSoilHeightfield& Truth, const FGradeTarget& Target, double ToleranceCm, double Now) const
{
	FLidarCheck Out;
	if (Truth.Size != Ground.Size)
	{
		return Out;
	}
	int32 Num = 0, NumFresh = 0;
	double Sum = 0.0, Squares = 0.0;
	TArray<float> Off;
	for (int32 I = 0; I < Ground.HeightsM.Num(); ++I)
	{
		const FVector2D P = Ground.OriginM + FVector2D(I % Ground.Size.X + 0.5, I / Ground.Size.X + 0.5) * Ground.CellSizeM;
		if (!Target.Area.IsInside(P))
		{
			continue;
		}
		++Num;
		if (FMath::IsFinite(Ground.HeightsM[I]))
		{
			const double Error = 100.0 * (Ground.HeightsM[I] - Truth.HeightsM[I]);
			Sum += Error;
			Squares += Error * Error;
			Off.Add(float(FMath::Abs(Error)));
			NumFresh += Now - SeenAt[I] <= 1.0;
		}
	}
	if (Off.Num() > 0)
	{
		Off.Sort();
		Out.Seen = double(Off.Num()) / Num;
		Out.Fresh = double(NumFresh) / Num;
		Out.RmsCm = FMath::Sqrt(Squares / Off.Num());
		Out.BiasCm = Sum / Off.Num();
		Out.MedianCm = Off[Off.Num() / 2];
		Out.InTolerance = EvaluateGrade(Ground, Target, ToleranceCm).InTolerance;
	}
	return Out;
}

UCabLidar::UCabLidar()
{
	PrimaryComponentTick.bCanEverTick = true;
	// After everything has moved, so the scan is taken from where the picture is drawn.
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
	CaptureSource = SCS_SceneDepth;
	// Depth only, as one more pass of the main picture. Much cheaper than a picture of its own.
	bRenderInMainRenderer = true;
	bCaptureEveryFrame = false;
	bCaptureOnMovement = false;
	FOVAngle = float(AroundDegrees);
	MaxViewDistanceOverride = float(MaxRangeCm);
}

UCabLidar::~UCabLidar() = default;

void UCabLidar::Start(ASoilPit& InPit, USceneComponent* InBucket)
{
	Pit = &InPit;
	Bucket = InBucket;
	TextureTarget = NewObject<UTextureRenderTarget2D>(this);
	TextureTarget->RenderTargetFormat = RTF_R32f;
	TextureTarget->ClearColor = FLinearColor::Black;
	TextureTarget->InitAutoFormat(Pixels, Pixels);
	TextureTarget->UpdateResourceImmediate(true);
	Forget();
}

void UCabLidar::Forget()
{
	Points.Reset();
	Map.SeenAt.Reset();
	Map.Ground.HeightsM.Reset();
	Map.Ground.Size = FIntPoint::ZeroValue;
}

void UCabLidar::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	Time += DeltaTime;
	SinceScan += DeltaTime;
	if (!Pit.IsValid() || !TextureTarget)
	{
		return;
	}
	if (Stage == EStage::Copying && Result->bReady)
	{
		Stage = EStage::Idle;
		ReadScan(Result->Depths);
	}
	else if (Stage == EStage::Copying)
	{
		ENQUEUE_RENDER_COMMAND(VizDigLidarPoll)([Copy = Readback, Out = Result](FRHICommandListImmediate&)
		{
			if (Out->bReady || !Copy->IsReady())
			{
				return;
			}
			int32 Pitch = 0;
			if (const float* Data = static_cast<const float*>(Copy->Lock(Pitch)))
			{
				Out->Depths.SetNumUninitialized(Pixels * Pixels);
				for (int32 Y = 0; Y < Pixels; ++Y)
				{
					FMemory::Memcpy(&Out->Depths[Y * Pixels], Data + Y * Pitch, Pixels * sizeof(float));
				}
			}
			Copy->Unlock();
			Out->bReady = true;
		});
	}
	else if (Stage == EStage::Drawn)
	{
		// The scan was drawn with the last frame. Fetch it without making the graphics card wait.
		Stage = EStage::Copying;
		Readback = MakeShared<FRHIGPUTextureReadback, ESPMode::ThreadSafe>(TEXT("VizDigLidar"));
		Result = MakeShared<FResult, ESPMode::ThreadSafe>();
		ENQUEUE_RENDER_COMMAND(VizDigLidarCopy)([Copy = Readback, Target = TextureTarget->GameThread_GetRenderTargetResource()](FRHICommandListImmediate& RHICmdList)
		{
			FRHITexture* Texture = Target->GetRenderTargetTexture();
			RHICmdList.Transition(FRHITransitionInfo(Texture, ERHIAccess::Unknown, ERHIAccess::CopySrc));
			Copy->EnqueueCopy(RHICmdList, Texture, FIntVector::ZeroValue, 0, FIntVector(Pixels, Pixels, 1));
			RHICmdList.Transition(FRHITransitionInfo(Texture, ERHIAccess::CopySrc, ERHIAccess::SRVMask));
		});
	}
	if (Stage == EStage::Idle && SinceScan >= 1.0 / ScansPerSecond && CVarLidar.GetValueOnGameThread() != 0)
	{
		Stage = EStage::Drawn;
		SinceScan = 0.0;
		ScanFrom = GetComponentTransform();
		Machine.Reset();
		TInlineComponentArray<UStaticMeshComponent*> Meshes(GetOwner());
		for (UStaticMeshComponent* Mesh : Meshes)
		{
			if (Mesh->IsVisible() && Mesh->GetStaticMesh() && Mesh->IsCollisionEnabled())
			{
				const bool bBucket = Bucket.IsValid() && (Mesh == Bucket.Get() || Mesh->IsAttachedTo(Bucket.Get()));
				const FBoxSphereBounds Ball = Mesh->GetStaticMesh()->GetBounds().TransformBy(Mesh->GetComponentTransform());
				Machine.Add({ Mesh, Mesh->GetComponentTransform(), Mesh->GetStaticMesh()->GetBoundingBox(), Ball.Origin, FMath::Square(Ball.SphereRadius + 2.0 * BucketRoomCm), bBucket });
			}
		}
		CaptureSceneDeferred();
	}
}

bool UCabLidar::IsMachine(const FVector& World) const
{
	for (const FPart& Part : Machine)
	{
		if (FVector::DistSquared(World, Part.Middle) > Part.ReachSquared)
		{
			continue;
		}
		// Where the point was on the part when it was scanned.
		const FVector Local = Part.Then.InverseTransformPosition(World);
		const double Room = (Part.bBucket ? BucketRoomCm : SelfCm) / FMath::Max(1.0e-3, Part.Then.GetScale3D().GetAbsMin());
		if (!Part.Box.ExpandBy(Room).IsInsideOrOn(Local))
		{
			continue;
		}
		if (Part.bBucket)
		{
			return true;
		}
		if (Part.Mesh.IsValid() && Part.Mesh->OverlapComponent(Part.Mesh->GetComponentTransform().TransformPosition(Local), FQuat::Identity, FCollisionShape::MakeSphere(float(SelfCm))))
		{
			return true;
		}
	}
	return false;
}

void UCabLidar::ReadScan(const TArray<float>& Depths)
{
	FSoilHeightfield Truth;
	if (Depths.IsEmpty() || (Map.SeenAt.IsEmpty() && !Pit->Soil->GetSurface(Truth)))
	{
		return;
	}
	if (Map.SeenAt.IsEmpty())
	{
		// Only its layout is used: the same squares, so the two can be compared.
		Map.Reset(Truth.Size, Truth.CellSizeM, Truth.OriginM);
	}
	const FTransform ToPit = Pit->Soil->GetComponentTransform();
	const double Tan = FMath::Tan(FMath::DegreesToRadians(0.5 * AroundDegrees));
	const FVector PitSize = Pit->Soil->PitSize;
	const double Leak = 5.0 - PitSize.Z;
	constexpr int32 Steps = int32(StepsPerTurn * AroundDegrees / 360.0);
	TArray<FLidarPoint> Found[Steps];
	ParallelFor(Steps, [&](int32 Step)
	{
		FRandomStream Random(int32(HashCombine(ScanNumber, Step)));
		Found[Step].Reserve(Channels);
		const double Around = FMath::DegreesToRadians(((Step + 0.5) / Steps - 0.5) * AroundDegrees);
		for (int32 Channel = 0; Channel < Channels; ++Channel)
		{
			const double Up = FMath::DegreesToRadians(((Channel + 0.5) / Channels - 0.5) * ViewDegrees);
			const int32 X = FMath::FloorToInt32((FMath::Tan(Around) / Tan + 1.0) * 0.5 * Pixels);
			const int32 Y = FMath::FloorToInt32((1.0 - FMath::Tan(Up) / FMath::Cos(Around) / Tan) * 0.5 * Pixels);
			if (X < 0 || Y < 0 || X >= Pixels || Y >= Pixels)
			{
				continue;
			}
			const double Depth = Depths[X + Pixels * Y];
			const FVector Ray(1.0, ((X + 0.5) / Pixels * 2.0 - 1.0) * Tan, (1.0 - (Y + 0.5) / Pixels * 2.0) * Tan);
			const double Length = Ray.Size(), Range = Depth * Length;
			if (Depth <= 0.0 || Range > MaxRangeCm)
			{
				continue;
			}
			const FVector Exact = ScanFrom.TransformPositionNoScale(Ray * Depth);
			const FVector InPit = ToPit.InverseTransformPosition(Exact);
			if (InPit.Z < Leak && FMath::Abs(InPit.X) < 0.5 * PitSize.X + 5.0 && FMath::Abs(InPit.Y) < 0.5 * PitSize.Y + 5.0)
			{
				// Slipped between the clods to the pit's hard floor. Real ground has no such gaps.
				continue;
			}
			// Two uniform numbers make one bell-curved one.
			const double Noise = RangeNoiseCm * FMath::Sqrt(-2.0 * FMath::Loge(FMath::Max(1.0e-6, 1.0 - double(Random.GetFraction())))) * FMath::Cos(UE_DOUBLE_TWO_PI * Random.GetFraction());
			const FVector Measured = ScanFrom.TransformPositionNoScale(Ray * (Depth * (Range + Noise) / Range));
			Found[Step].Add({ FVector3f(ToPit.InverseTransformPosition(Measured) / 100.0), IsMachine(Exact) ? ELidarHit::Machine : ELidarHit::Ground });
		}
	});
	Points.Reset(Steps * Channels);
	for (const TArray<FLidarPoint>& Some : Found)
	{
		Points.Append(Some);
	}
	Map.Add(Points, Time);
	++ScanNumber;
}
