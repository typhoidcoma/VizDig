#include "GradeScript.h"

#include "DumpTruck.h"
#include "GradeJob.h"

namespace
{
	/** Each pass goes this much deeper, in centimeters. */
	constexpr double LayerCm = 20.0;
	constexpr int32 MaxCleanUps = 2;
	/** The solver's bucket walls are thicker than the steel you see, so it cuts this much below the teeth. */
	constexpr double WallCm = 3.5;

	/** Puts the bucket's lowest point at a height. As it curls, that is its back, not its teeth. */
	bool SolveLowest(const FVector& Line, FVector& Out)
	{
		if (!AExcavator::SolveTeeth(Line.X, Line.Y, Line.Z, Out))
		{
			return false;
		}
		return AExcavator::SolveTeeth(Line.X, 2.0 * Line.Y - AExcavator::LowestPoint(Out.X, Out.Y, Out.Z), Line.Z, Out);
	}

	const FVector Carry(347, 385, 326);
	const FVector Emptied(347, 360, 266);
	constexpr double TruckSwing = 60.0;
}

void FGradeScript::PlanBucket(const AExcavator& Machine, const AGradeJob& Job, const FVector& Lengths, double Swing)
{
	Keys.Reset();
	Next = 0;
	Time = 0.0;
	LastTarget = Lengths;
	LastSwing = Swing;
	const FVector Middle = Machine.GetActorTransform().InverseTransformPosition(Job.GetActorLocation());
	const double Near = Middle.X + Job.Center.X - Job.Size.X / 2, Far = Middle.X + Job.Center.X + Job.Size.X / 2;
	const double Deep = FMath::Min((Buckets + 1) * LayerCm, Job.Depth) - WallCm;

	const auto Bucket = [&](double Seconds, double Reach, double Height, double Pitch, bool bStraight = true)
	{
		FVector Solved;
		if (SolveLowest(FVector(Reach, Height, Pitch), Solved))
		{
			Keys.Add({ Seconds, Solved, 0.0, bStraight, FVector(Reach, Height, Pitch) });
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("Grade script can't put the bucket %.0f cm out and %.0f cm up at %.0f degrees."), Reach, Height, Pitch);
		}
	};
	const auto Pose = [&](double Seconds, const FVector& To, double ToSwing) { Keys.Add({ Seconds, To, ToSwing, false, FVector::ZeroVector }); };

	Bucket(2.0, Far + 5, 30, 25, false);
	Bucket(1.2, Far + 5, -Deep, 25);
	Bucket(1.0, Far - 5, -Deep, 14);
	Bucket(0.7, Far - 45, -Deep, 7);
	Bucket(3.3, Near - 46, -Deep, 6);
	Bucket(1.8, Near - 72, -Deep + 2, -30);
	Bucket(1.0, Near - 75, 30, -40);
	Pose(2.4, Carry, 0.0);
	Pose(3.4, Carry, TruckSwing);
	Pose(2.2, Emptied, TruckSwing);
	Pose(0.9, Emptied, TruckSwing);
	Pose(3.2, FVector(330, 350, 262), 0.0);
}

FExcavatorLevers FGradeScript::Update(double Dt, const AExcavator& Machine, AGradeJob& Job, ADumpTruck* Truck, const FVector& Lengths, double Swing)
{
	const bool bTruckAway = Truck && !Truck->IsParked();
	if (Next >= Keys.Num() && !bDone && !bTruckAway && Job.GetStage() != EJobStage::Done)
	{
		const int32 Layers = FMath::CeilToInt(Job.Depth / LayerCm);
		if (Buckets >= Layers + MaxCleanUps)
		{
			bDone = true;
			Job.Finish();
		}
		else
		{
			PlanBucket(Machine, Job, Lengths, Swing);
			++Buckets;
		}
	}
	FExcavatorLevers Out;
	if (Next >= Keys.Num())
	{
		return Out;
	}
	const FKey Start = Next > 0 ? Keys[Next - 1] : FKey{ 0.0, LastTarget, LastSwing, false, FVector::ZeroVector };
	const FKey& Key = Keys[Next];
	const auto At = [&](double Alpha, FVector& OutLengths, double& OutSwing)
	{
		// Straight moves run at a steady speed. The others ease in and out.
		const double A = Key.bStraight ? Alpha : FMath::SmoothStep(0.0, 1.0, Alpha);
		OutSwing = FMath::Lerp(Start.Swing, Key.Swing, A);
		OutLengths = FMath::Lerp(Start.Lengths, Key.Lengths, A);
		if (Key.bStraight)
		{
			SolveLowest(FMath::Lerp(Start.Line, Key.Line, A), OutLengths);
		}
	};
	FVector Target, Ahead;
	double TargetSwing = 0.0, AheadSwing = 0.0;
	At(FMath::Min(Time / Key.Seconds, 1.0), Target, TargetSwing);
	At(FMath::Min((Time + Dt) / Key.Seconds, 1.0), Ahead, AheadSwing);
	// Let the plan wait when heavy soil holds the arm back.
	const double Behind = FMath::Max((Target - Lengths).GetAbsMax() / 6.0, FMath::Abs(TargetSwing - Swing) / 14.0);
	const double Rate = FMath::Clamp(1.6 - Behind, 0.0, 1.0);

	const auto Follow = [&](double To, double Soon, double Now, double MaxSpeed) { return FMath::Clamp((Rate * (Soon - To) / Dt + 6.0 * (To - Now)) / MaxSpeed, -1.0, 1.0); };
	Out.BoomUp = Follow(Target.X, Ahead.X, Lengths.X, Machine.BoomSpeed);
	Out.StickOut = -Follow(Target.Y, Ahead.Y, Lengths.Y, Machine.StickSpeed);
	Out.BucketCurl = Follow(Target.Z, Ahead.Z, Lengths.Z, Machine.BucketSpeed);
	Out.SwingRight = Follow(TargetSwing, AheadSwing, Swing, Machine.SwingSpeed);

	Time += Dt * Rate;
	if (Time >= Key.Seconds && Behind < 1.0)
	{
		Time = 0.0;
		// Two buckets, then the truck takes them away.
		if (++Next == Keys.Num() && Buckets % 2 == 0 && Truck)
		{
			Truck->StartTrip();
		}
	}
	return Out;
}
