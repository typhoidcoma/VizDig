#include "Excavator.h"

#include "Camera/CameraTypes.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"

static TAutoConsoleVariable<int32> CVarMachineDemo(TEXT("VizDig.Machine.Demo"), 0, TEXT("Work the levers from a script that covers every joint's full travel."));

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

	struct FDemoKey { double Until; FExcavatorLevers Levers; };
	const FDemoKey Demo[] = {
		{ 0.8, {} },
		{ 4.8, { 0, 1, 0, -1 } },       // reach out, open the bucket
		{ 8.8, { 0, 0, -1, 0 } },       // boom to the bottom
		{ 9.3, {} },
		{ 13.3, { 0, -1, 0, 0 } },      // stick all the way in
		{ 16.3, { 0, 0, 0, 1 } },       // full curl
		{ 20.8, { 0, 0, 1, 0 } },       // boom to the top
		{ 23.3, { 1, 0, 0, 0 } },
		{ 25.3, {} },
		{ 28.5, { 0, 1, 0, -1 } },      // dump high
		{ 31.0, { -1, 0, 0, 0 } },
		{ 33.0, {} },
		{ 36.0, { 0, -0.5, -0.5, 0.6 } } };
}

const FHydraulicLinkage AExcavator::BoomLinkage{ Side(FVector(0, -174, -54)), { -99.2, -110.9 }, { 55.3, 145.1 }, 232.0, 349.0 };
const FHydraulicLinkage AExcavator::StickLinkage{ Side(FVector(0, 440, 174)), { 124.2, 194.8 }, { 478.2, 249.1 }, 250.0, 394.0 };
const FHydraulicLinkage AExcavator::BucketLinkage{ Side(FVector(0, 448, -61)), { 526.4, 209.8 }, { 515.4, -76.5 }, 218.0, 324.0 };
const double AExcavator::BarrelReach[3] = { 186.0, 219.5, 168.7 };
const double AExcavator::RodReach[3] = { 218.4, 244.4, 167.6 };

double AExcavator::LowestPoint(double Boom, double Stick, double Bucket)
{
	// Outline of the bucket and the tip of the stick, in the rest pose.
	static const FVector2D BucketOutline[] = { { 364, -224 }, { 505, -226 }, { 560, -215 }, { 580, -181 }, { 581, -163 }, { 571, -133 }, { 537, -111 } };
	static const FVector2D StickOutline[] = { { 420, -71 }, { 458, -71 }, { 478, 265 }, { 531, 212 } };
	constexpr double TrackBottom = -261.3;
	const double BoomAngle = BoomLinkage.AngleAt(Boom), StickAngle = StickLinkage.AngleAt(Stick), BucketAngle = BucketLinkage.AngleAt(Bucket);
	const auto About = [](const FVector2D& P, const FVector2D& Joint, double Angle) { return Joint + Turn(P - Joint, Angle); };
	double Lowest = UE_BIG_NUMBER;
	const auto Add = [&](const FVector2D& P)
	{
		Lowest = FMath::Min(Lowest, About(About(P, StickLinkage.Joint, StickAngle), BoomLinkage.Joint, BoomAngle).Y - TrackBottom);
	};
	for (const FVector2D& P : BucketOutline) { Add(About(P, BucketLinkage.Joint, BucketAngle)); }
	for (const FVector2D& P : StickOutline) { Add(P); }
	return Lowest;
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
	const double Dt = FMath::Min(double(DeltaSeconds), 0.05);
	FExcavatorLevers Levers;
	if (const APlayerController* Player = Cast<APlayerController>(GetController()))
	{
		if (Player->WasInputKeyJustPressed(EKeys::R))
		{
			LoadStart();
		}
		ReadView(*Player);
		Levers = ReadLevers(*Player);
	}
	if (CVarMachineDemo.GetValueOnGameThread() != 0)
	{
		DemoTime += Dt;
		const FDemoKey* Key = Demo;
		while (Key != &Demo[UE_ARRAY_COUNT(Demo) - 1] && DemoTime >= Key->Until)
		{
			++Key;
		}
		Levers = DemoTime < Demo[UE_ARRAY_COUNT(Demo) - 1].Until ? Key->Levers : FExcavatorLevers();
	}

	const auto Move = [&](FMachineAxis& Axis, double& Length, const FHydraulicLinkage& Linkage, double Lever, double MaxSpeed)
	{
		const double Before = Length;
		const double HeightBefore = LowestPoint(BoomLength, StickLength, BucketLength);
		// About 0.4 s to full speed and 0.25 s to stop.
		Length = Axis.Step(Length, Lever, MaxSpeed, MaxSpeed / 0.4, MaxSpeed / 0.25, Linkage.MinLength, Linkage.MaxLength, Dt);
		const double Height = LowestPoint(BoomLength, StickLength, BucketLength);
		if (bStopAtGround && Height < 0.0 && Height < HeightBefore)
		{
			Length = Before;
			Axis.Speed = 0.0;
		}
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
	Swing = SwingAxis.Step(Swing, Levers.SwingRight, SwingSpeed, SwingSpeed / (1.6 * Inertia), SwingSpeed / (1.1 * Inertia), -1.0e9, 1.0e9, Dt);
	ApplyPose();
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
	OrbitDistance = View == EExcavatorView::Machine ? 1500.0 : 650.0;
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
		? GetActorTransform().TransformPosition(FVector(300, 0, 200))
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
}
