#include "Excavator.h"

#include "Camera/CameraTypes.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"
#include "SoilPit.h"

static TAutoConsoleVariable<int32> CVarMachineDemo(TEXT("VizDig.Machine.Demo"), 0, TEXT("Work the levers from a script that digs, swings and dumps in a loop."));

namespace
{
	// Model space, in centimeters: X is to the machine's left, Y is forward, Z is up.
	const FVector HousePivot(-85, -169, -158);
	const FVector BoomPivot(-121, -174, -54);
	const FVector StickPivot(-121, 440, 174);
	const FVector BucketPivot(-122, 448, -61);

	/** A barrel or rod mesh. Its axis passes through Point at Degrees above forward, both measured from the mesh. */
	struct FCylinderPart
	{
		const TCHAR* Name;
		FVector2D Point;
		double Degrees;
		bool bRod;
	};

	const FCylinderPart CylinderParts[] = {
		{ TEXT("SM_polySurface817"), { -99.3, -110.7 }, 59.50, false },
		{ TEXT("SM_polySurface818"), { -99.0, -111.0 }, 59.65, false },
		{ TEXT("SM_polySurface813"), { 53.1, 149.6 }, 59.65, true },
		{ TEXT("SM_polySurface814"), { 53.1, 149.6 }, 59.65, true },
		{ TEXT("SM_polySurface819"), { 126.5, 192.4 }, 9.10, false },
		{ TEXT("SM_polySurface815"), { 475.3, 249.1 }, 9.20, true },
		{ TEXT("SM_polySurface820"), { 520.7, 214.6 }, 267.30, false },
		{ TEXT("SM_polySurface816"), { 508.1, -97.5 }, 268.10, true } };

	FVector2D Side(const FVector& V) { return FVector2D(V.Y, V.Z); }
	FVector2D Turn(const FVector2D& V, double Radians)
	{
		const double C = FMath::Cos(Radians), S = FMath::Sin(Radians);
		return FVector2D(C * V.X - S * V.Y, S * V.X + C * V.Y);
	}

	double TravelToLength(const FHydraulicLinkage& L, double Travel) { return FMath::Lerp(L.MinLength, L.MaxLength, FMath::Clamp(Travel, 0.0, 1.0)); }
	double RestTravel(const FHydraulicLinkage& L) { return (L.RestLength() - L.MinLength) / (L.MaxLength - L.MinLength); }

	/** Where the demo wants the cylinders (cm) and swing (degrees) until a given time. */
	struct FDemoKey { double Until, Boom, Stick, Bucket, Swing; };
	const FDemoKey Demo[] = {
		{ 2.0, 302, 366, 251, 0 }, // over the far end
		{ 4.0, 285, 364, 242, 0 }, // teeth in
		{ 6.5, 277, 389, 234, 0 }, // drag
		{ 8.0, 287, 388, 266, 0 }, // start the curl
		{ 9.5, 296, 386, 296, 0 }, // curl
		{ 12.5, 332, 374, 322, 0 }, // lift
		{ 16.0, 332, 374, 322, 60 }, // swing
		{ 20.0, 332, 320, 220, 60 }, // dump
		{ 21.5, 332, 320, 220, 60 }, // let it fall
		{ 25.0, 302, 366, 251, 0 }, // back to the pit
	};
}

const FHydraulicLinkage AExcavator::BoomLinkage{ Side(FVector(0, -174, -54)), { -99.2, -110.9 }, { 55.3, 145.1 }, 232.0, 349.0 };
const FHydraulicLinkage AExcavator::StickLinkage{ Side(FVector(0, 440, 174)), { 124.2, 194.8 }, { 478.2, 249.1 }, 250.0, 394.0 };
const FHydraulicLinkage AExcavator::BucketLinkage{ Side(FVector(0, 448, -61)), { 526.4, 209.8 }, { 515.4, -76.5 }, 218.0, 324.0 };
const double AExcavator::BarrelReach[3] = { 186.0, 219.5, 168.7 };
const double AExcavator::RodReach[3] = { 218.4, 244.4, 167.6 };

namespace
{
	constexpr double TrackBottom = -261.3;
	/** Middle of the bucket and half its outside width, across the machine. */
	constexpr double BucketX = -121.6, BucketHalfWidth = 82.0, StickHalfWidth = 30.0;

	/** Calls Visit(point in the machine's side plane, half width) for corners of the bucket and stick. */
	template <typename FVisit>
	void VisitOutline(double Boom, double Stick, double Bucket, FVisit&& Visit)
	{
		static const FVector2D BucketOutline[] = { { 364, -224 }, { 411, -225 }, { 505, -226 }, { 560, -215 }, { 580, -181 }, { 581, -163 }, { 571, -133 }, { 537, -111 } };
		static const FVector2D StickOutline[] = { { 420, -71 }, { 458, -71 }, { 478, 265 }, { 531, 212 } };
		const FHydraulicLinkage& B = AExcavator::BoomLinkage;
		const FHydraulicLinkage& S = AExcavator::StickLinkage;
		const FHydraulicLinkage& K = AExcavator::BucketLinkage;
		const double BoomAngle = B.AngleAt(Boom), StickAngle = S.AngleAt(Stick), BucketAngle = K.AngleAt(Bucket);
		const auto About = [](const FVector2D& P, const FVector2D& Joint, double Angle) { return Joint + Turn(P - Joint, Angle); };
		const auto Carry = [&](const FVector2D& P) { return About(About(P, S.Joint, StickAngle), B.Joint, BoomAngle); };
		for (const FVector2D& P : BucketOutline) { Visit(Carry(About(P, K.Joint, BucketAngle)), BucketHalfWidth); }
		for (const FVector2D& P : StickOutline) { Visit(Carry(P), StickHalfWidth); }
	}
}

double AExcavator::LowestPoint(double Boom, double Stick, double Bucket)
{
	double Lowest = UE_BIG_NUMBER;
	VisitOutline(Boom, Stick, Bucket, [&](const FVector2D& P, double) { Lowest = FMath::Min(Lowest, P.Y - TrackBottom); });
	return Lowest;
}

double AExcavator::Overrun() const
{
	const ASoilPit* Soil = Pit.Get();
	const FTransform ToWorld = FTransform(FRotator(0, -90, 0)) * GetActorTransform();
	const FVector BasePivot(HousePivot.X, HousePivot.Y, TrackBottom);
	const FRotator Turned(0.0, Swing, 0.0);
	double Worst = 0.0;
	VisitOutline(BoomLength, StickLength, BucketLength, [&](const FVector2D& P, double HalfWidth)
	{
		for (const double Edge : { -HalfWidth, HalfWidth })
		{
			const FVector World = ToWorld.TransformPosition(Turned.RotateVector(FVector(BucketX + Edge, P.X, P.Y) - BasePivot));
			Worst = FMath::Max(Worst, Soil ? Soil->Overrun(World, HalfWidth == BucketHalfWidth) : GetActorLocation().Z - World.Z);
		}
	});
	return Worst;
}

FTransform AExcavator::BucketFrame() const
{
	const USceneComponent* Bucket = FindPart(TEXT("Bucket"));
	if (!Bucket)
	{
		return FTransform::Identity;
	}
	// The soil's bucket faces +X where the model faces +Y.
	const FVector2f Origin = FSoilBucketShape::ExcavatorOriginCm();
	const FTransform Local(FRotator(0, 90, 0), FVector(BucketX, Origin.X, Origin.Y) - BucketPivot);
	return Local * Bucket->GetComponentTransform();
}

double AExcavator::GetPayloadKg() const
{
	return Pit.IsValid() ? Pit->Soil->GetPayloadKg() : -1.0;
}

AExcavator::AExcavator()
	: BoomTravel(RestTravel(BoomLinkage))
	, StickTravel(RestTravel(StickLinkage))
	, BucketTravel(RestTravel(BucketLinkage))
{
	PrimaryActorTick.bCanEverTick = true;
	// Before the soil, so the soil sees where the bucket is this frame.
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	AutoPossessPlayer = EAutoReceiveInput::Player0;
	SetView(EExcavatorView::Machine);
}

USceneComponent* AExcavator::FindPart(const TCHAR* PartName) const
{
	const TWeakObjectPtr<USceneComponent>* Part = Parts.Find(FName(PartName));
	return Part ? Part->Get() : nullptr;
}

void AExcavator::LoadStart()
{
	Parts.Reset();
	TInlineComponentArray<USceneComponent*> Found(this);
	for (USceneComponent* Part : Found)
	{
		Parts.Add(Part->GetFName(), Part);
	}
	BoomLength = TravelToLength(BoomLinkage, BoomTravel);
	StickLength = TravelToLength(StickLinkage, StickTravel);
	BucketLength = TravelToLength(BucketLinkage, BucketTravel);
	Swing = SwingDegrees;
	BoomAxis = StickAxis = BucketAxis = SwingAxis = FMachineAxis();
	ApplyPose();
}

void AExcavator::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	LoadStart();
}

void AExcavator::BeginPlay()
{
	Super::BeginPlay();
	LoadStart();
	for (ASoilPit* Found : TActorRange<ASoilPit>(GetWorld()))
	{
		Pit = Found;
		Pit->Soil->SetBucketShape(FSoilBucketShape::Excavator());
		break;
	}
}

void AExcavator::ApplyPose()
{
	USceneComponent* House = FindPart(TEXT("House"));
	USceneComponent* Boom = FindPart(TEXT("Boom"));
	USceneComponent* Stick = FindPart(TEXT("Stick"));
	USceneComponent* Bucket = FindPart(TEXT("Bucket"));
	if (!House || !Boom || !Stick || !Bucket)
	{
		return;
	}
	House->SetRelativeRotation(FRotator(0.0, Swing, 0.0));
	const double BoomAngle = BoomLinkage.AngleAt(BoomLength);
	const double StickAngle = StickLinkage.AngleAt(StickLength);
	const double BucketAngle = BucketLinkage.AngleAt(BucketLength);
	Boom->SetRelativeRotation(FQuat(FVector::XAxisVector, BoomAngle));
	Stick->SetRelativeRotation(FQuat(FVector::XAxisVector, StickAngle));
	Bucket->SetRelativeRotation(FQuat(FVector::XAxisVector, BucketAngle));
	PoseCylinder(BoomLinkage, BoomAngle, House, Boom, HousePivot, 0, 4);
	PoseCylinder(StickLinkage, StickAngle, Boom, Stick, BoomPivot, 4, 2);
	PoseCylinder(BucketLinkage, BucketAngle, Stick, Bucket, StickPivot, 6, 2);
}

void AExcavator::PoseCylinder(const FHydraulicLinkage& Linkage, double Angle, USceneComponent* Parent, USceneComponent* Joint, const FVector& ParentPivot, int32 FirstPart, int32 NumParts)
{
	// Work in the frame of the part that holds the barrel.
	const FVector2D Origin = Side(ParentPivot);
	const FVector2D Base = Linkage.BasePin - Origin;
	const FVector2D Rod = Linkage.Joint - Origin + Turn(Linkage.RodPin - Linkage.Joint, Angle);
	const double Direction = FMath::Atan2(Rod.Y - Base.Y, Rod.X - Base.X);
	for (int32 I = FirstPart; I < FirstPart + NumParts; ++I)
	{
		const FCylinderPart& Part = CylinderParts[I];
		USceneComponent* Mesh = FindPart(Part.Name);
		if (!Mesh)
		{
			continue;
		}
		// Slide the mesh so its axis runs through both pins.
		const double MeshDirection = FMath::DegreesToRadians(Part.Degrees);
		const FVector2D Axis(FMath::Cos(MeshDirection), FMath::Sin(MeshDirection));
		const FVector2D RestPin = Part.bRod ? Linkage.RodPin : Linkage.BasePin;
		const FVector2D Anchor = Part.Point + Axis * FVector2D::DotProduct(RestPin - Part.Point, Axis);
		const FVector2D Offset = (Part.bRod ? Rod : Base) - Turn(Anchor, Direction - MeshDirection);
		FTransform Pose(FQuat(FVector::XAxisVector, Direction - MeshDirection), FVector(-ParentPivot.X, Offset.X, Offset.Y));
		if (Mesh->GetAttachParent() == Joint)
		{
			Pose = Pose.GetRelativeTransform(Joint->GetRelativeTransform());
		}
		Mesh->SetRelativeTransform(Pose);
	}
}

FExcavatorLevers AExcavator::ReadLevers(const APlayerController& Player) const
{
	const auto Keys = [&](const FKey& Plus, const FKey& Minus) { return double(Player.IsInputKeyDown(Plus)) - double(Player.IsInputKeyDown(Minus)); };
	const auto Pad = [&](const FKey& Key)
	{
		constexpr double DeadZone = 0.15;
		const double V = Player.GetInputAnalogKeyState(Key);
		// Squared, for fine control near the centre.
		return FMath::Sign(V) * FMath::Square(FMath::Max(0.0, (FMath::Abs(V) - DeadZone) / (1.0 - DeadZone)));
	};
	const auto Mix = [](double A, double B) { return FMath::Clamp(A + B, -1.0, 1.0); };
	FExcavatorLevers Out;
	// ISO layout. On a gamepad, pushing the right stick forward lowers the boom, as in a real cab.
	Out.SwingRight = Mix(Keys(EKeys::D, EKeys::A), Pad(EKeys::Gamepad_LeftX));
	Out.StickOut = Mix(Keys(EKeys::W, EKeys::S), Pad(EKeys::Gamepad_LeftY));
	Out.BoomUp = Mix(Keys(EKeys::Up, EKeys::Down), -Pad(EKeys::Gamepad_RightY));
	Out.BucketCurl = Mix(Keys(EKeys::Left, EKeys::Right), -Pad(EKeys::Gamepad_RightX));
	return Out;
}

void AExcavator::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// Below 30 fps the machine and soil run slower than real time together.
	const double Dt = FMath::Min(double(DeltaSeconds), 1.0 / 30.0);
	FExcavatorLevers Levers;
	if (const APlayerController* Player = Cast<APlayerController>(GetController()))
	{
		if (Player->WasInputKeyJustPressed(EKeys::R))
		{
			LoadStart();
			if (Pit.IsValid())
			{
				Pit->Soil->ResetSoil();
			}
		}
		ReadView(*Player);
		Levers = ReadLevers(*Player);
	}
	if (CVarMachineDemo.GetValueOnGameThread() != 0)
	{
		DemoTime += Dt;
		if (DemoTime >= Demo[UE_ARRAY_COUNT(Demo) - 1].Until)
		{
			DemoTime = 0.0;
		}
		const FDemoKey* Key = Demo;
		while (DemoTime >= Key->Until)
		{
			++Key;
		}
		// Full lever until close, then ease off.
		const auto Toward = [](double Target, double Position, double Ease) { return FMath::Clamp((Target - Position) / Ease, -1.0, 1.0); };
		Levers.BoomUp = Toward(Key->Boom, BoomLength, 12.0);
		Levers.StickOut = -Toward(Key->Stick, StickLength, 12.0);
		Levers.BucketCurl = Toward(Key->Bucket, BucketLength, 12.0);
		Levers.SwingRight = Toward(Key->Swing, Swing, 25.0);
	}

	const FTransform BucketStart = BucketFrame();
	LimitTime = FMath::Max(0.0, LimitTime - Dt);
	// Moves one axis, easing to a stop where the bucket would run past a limit.
	const auto MoveWithin = [&](FMachineAxis& Axis, double& Position, double Lever, double MaxSpeed, double Accel, double Decel, double Min, double Max)
	{
		const FMachineAxis StartAxis = Axis;
		const double Start = Position;
		const double Allowed = Overrun() + 0.01;
		for (const double Try : { Lever, 0.0 })
		{
			Axis = StartAxis;
			const double Next = Axis.Step(Start, Try, MaxSpeed, Accel, Decel, Min, Max, Dt);
			// Where it would come to rest if the lever were let go now.
			Position = FMath::Clamp(Next + FMath::Sign(Axis.Speed) * FMath::Square(Axis.Speed) / (2.0 * Decel), Min, Max);
			const bool bClear = Overrun() <= Allowed;
			Position = Next;
			if (bClear)
			{
				return;
			}
			LimitTime = 0.5;
		}
		if (Overrun() > Allowed)
		{
			Position = Start;
			Axis.Speed = 0.0;
		}
	};
	const auto Move = [&](FMachineAxis& Axis, double& Length, const FHydraulicLinkage& Linkage, double Lever, double MaxSpeed)
	{
		// About 0.4 s to full speed and 0.25 s to stop.
		MoveWithin(Axis, Length, Lever, MaxSpeed, MaxSpeed / 0.4, MaxSpeed / 0.25, Linkage.MinLength, Linkage.MaxLength);
	};
	Move(BoomAxis, BoomLength, BoomLinkage, Levers.BoomUp, BoomSpeed);
	// Extending the stick cylinder pulls the stick in.
	Move(StickAxis, StickLength, StickLinkage, -Levers.StickOut, StickSpeed);
	Move(BucketAxis, BucketLength, BucketLinkage, Levers.BucketCurl, BucketSpeed);

	// The further out the bucket is, the harder the machine is to swing.
	double Reach = 600.0;
	const USceneComponent* House = FindPart(TEXT("House"));
	const USceneComponent* Bucket = FindPart(TEXT("Bucket"));
	if (House && Bucket)
	{
		Reach = FVector::Dist2D(House->GetComponentLocation(), Bucket->GetComponentLocation());
	}
	const double Inertia = 0.5 + 0.5 * FMath::Square(Reach / 600.0);
	MoveWithin(SwingAxis, Swing, Levers.SwingRight, SwingSpeed, SwingSpeed / (1.6 * Inertia), SwingSpeed / (1.1 * Inertia), -1.0e9, 1.0e9);
	ApplyPose();
	if (Pit.IsValid())
	{
		Pit->MoveBucket(Dt, BucketStart, BucketFrame());
	}
}

void AExcavator::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	if (APlayerController* Player = Cast<APlayerController>(NewController))
	{
		Player->ClientSetHUD(AExcavatorHUD::StaticClass());
	}
}

void AExcavator::SetView(EExcavatorView NewView)
{
	View = NewView;
	// Bucket and operator angles are relative to the house, so those views swing with it.
	Orbit = View == EExcavatorView::Machine ? FRotator(-14, -128, 0) : View == EExcavatorView::Bucket ? FRotator(-12, -100, 0) : FRotator(-12, 0, 0);
	OrbitDistance = View == EExcavatorView::Machine ? 1200.0 : 650.0;
}

void AExcavator::ReadView(const APlayerController& Player)
{
	if (Player.WasInputKeyJustPressed(EKeys::One)) { SetView(EExcavatorView::Machine); }
	if (Player.WasInputKeyJustPressed(EKeys::Two)) { SetView(EExcavatorView::Operator); }
	if (Player.WasInputKeyJustPressed(EKeys::Three)) { SetView(EExcavatorView::Bucket); }
	if (Player.WasInputKeyJustPressed(EKeys::Gamepad_FaceButton_Top)) { SetView(EExcavatorView((uint8(View) + 1) % 3)); }

	float X = 0.f, Y = 0.f;
	Player.GetInputMouseDelta(X, Y);
	Orbit.Yaw += X * 2.5;
	Orbit.Pitch = FMath::Clamp(Orbit.Pitch + Y * 2.5, -80.0, View == EExcavatorView::Operator ? 45.0 : 5.0);
	if (Player.WasInputKeyJustPressed(EKeys::MouseScrollUp)) { OrbitDistance = FMath::Max(250.0, OrbitDistance * 0.9); }
	if (Player.WasInputKeyJustPressed(EKeys::MouseScrollDown)) { OrbitDistance = FMath::Min(4000.0, OrbitDistance / 0.9); }
}

void AExcavator::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	OutResult.FOV = 70.f;
	const USceneComponent* House = FindPart(TEXT("House"));
	const USceneComponent* Bucket = FindPart(TEXT("Bucket"));
	if (!House || !Bucket)
	{
		Super::CalcCamera(DeltaTime, OutResult);
		return;
	}
	// The model faces its own +Y.
	const double Facing = House->GetComponentRotation().Yaw + 90.0;
	const FRotator Turned(Orbit.Pitch, Orbit.Yaw + (View == EExcavatorView::Machine ? GetActorRotation().Yaw : Facing), 0.0);
	if (View == EExcavatorView::Operator)
	{
		// Just ahead of the windscreen, because the cab glass is opaque.
		OutResult.FOV = 85.f;
		OutResult.Location = House->GetComponentTransform().TransformPosition(FVector(0, -30, 45) - HousePivot);
		OutResult.Rotation = Turned;
		return;
	}
	const FVector Target = View == EExcavatorView::Machine
		? GetActorTransform().TransformPosition(FVector(420, 60, 130))
		: Bucket->GetComponentTransform().TransformPosition(FVector(0, 40, -90));
	OutResult.Location = Target - Turned.Vector() * OrbitDistance;
	OutResult.Location.Z = FMath::Max(OutResult.Location.Z, GetActorLocation().Z + 30.0);
	OutResult.Rotation = (Target - OutResult.Location).Rotation();
}

void AExcavatorHUD::DrawHUD()
{
	Super::DrawHUD();
	const FString Hint = TEXT("W/S stick out/in    A/D swing    Up/Down boom    Left/Right curl/dump    1 2 3 views    Mouse look, wheel zoom    R reset");
	UFont* Font = GEngine->GetMediumFont();
	float Width = 0.f, Height = 0.f;
	const float Scale = Canvas->ClipY / 1080.f * 1.3f;
	GetTextSize(Hint, Width, Height, Font, Scale);
	const float X = 0.5f * (Canvas->ClipX - Width), Y = Canvas->ClipY - Height * 2.5f;
	DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.55f), X - 14.f, Y - 6.f, Width + 28.f, Height + 12.f);
	DrawText(Hint, FLinearColor(0.92f, 0.92f, 0.9f), X, Y, Font, Scale);

	const AExcavator* Machine = Cast<AExcavator>(GetOwningPawn());
	if (Machine && Machine->GetPayloadKg() >= 0.0)
	{
		const FString Payload = FString::Printf(TEXT("Bucket  %.1f t"), Machine->GetPayloadKg() / 1000.0);
		GetTextSize(Payload, Width, Height, Font, Scale * 1.6f);
		DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.55f), 30.f, 26.f, Width + 28.f, Height + 12.f);
		DrawText(Payload, FLinearColor(1.f, 0.55f, 0.2f), 44.f, 32.f, Font, Scale * 1.6f);
	}
	if (Machine && Machine->IsAtLimit())
	{
		const FString Limit = TEXT("Arm limit: ground, pit wall or edge of work area");
		GetTextSize(Limit, Width, Height, Font, Scale);
		DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.55f), 0.5f * (Canvas->ClipX - Width) - 14.f, Y - Height * 2.f - 6.f, Width + 28.f, Height + 12.f);
		DrawText(Limit, FLinearColor(1.f, 0.55f, 0.2f), 0.5f * (Canvas->ClipX - Width), Y - Height * 2.f, Font, Scale);
	}
}
