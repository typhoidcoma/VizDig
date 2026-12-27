#include "MachineDamage.h"

void FMachineDamage::Add(EMachinePart Part, double Amount, const TCHAR* Why)
{
	// The first part to break is what ends the job.
	if (Amount <= 0.0 || IsBroken())
	{
		return;
	}
	double& Worn = Wear[int32(Part)];
	Worn = FMath::Min(1.0, Worn + Amount);
	Recent += Amount;
	Cause = Why;
}

void FMachineDamage::Update(double Dt)
{
	Recent *= FMath::Exp(-Dt / 1.5);
}

void FMachineDamage::Overload(int32 Joint, double Share, double Dt)
{
	// A knock is over before a hose or seal gives, however hard it is. It takes a load that stays.
	const double Over = FMath::Min(MostOver, (Share - WearsAt) / (BurstsAt - WearsAt));
	if (Over <= 0.0)
	{
		return;
	}
	// The swing's valve lets the house turn, so it only wears.
	Add(EMachinePart(Joint), (Joint < 3 ? FMath::Square(Over) : 0.3 * FMath::Square(FMath::Min(1.0, Over))) * Dt, TEXT("Forced past its relief pressure"));
}

void FMachineDamage::EndOfStroke(int32 Joint, double Speed, double Load)
{
	Add(EMachinePart(Joint), 0.01 * FMath::Square(Speed) * (1.0 + 2.0 * FMath::Clamp(Load, 0.0, 1.0)), TEXT("Cylinder run hard into its end stop"));
}

void FMachineDamage::Slam(bool bSwinging, double Speed)
{
	if (Speed > SafeTouch)
	{
		Add(bSwinging ? EMachinePart::SwingDrive : EMachinePart::Frame, 0.12 * FMath::Square((Speed - SafeTouch) / 1.5), bSwinging ? TEXT("Arm swung into solid ground") : TEXT("Bucket slammed into solid ground"));
	}
}

void FMachineDamage::SwingInGround(double Share, double Dt)
{
	if (Share > 0.15)
	{
		Add(EMachinePart::SwingDrive, 0.1 * FMath::Square(FMath::Min(1.0, Share)) * Dt, TEXT("Swinging with the teeth in the ground"));
	}
}

void FMachineDamage::DigWithTracks(double Share, double Dt)
{
	if (Share > 0.1)
	{
		Add(EMachinePart::Frame, 0.1 * FMath::Square(FMath::Min(1.0, Share)) * Dt, TEXT("Digging with the tracks"));
	}
}

void FMachineDamage::Drop(double Speed)
{
	if (Speed > SafeDrop)
	{
		Add(EMachinePart::Frame, 0.2 * FMath::Square(Speed - SafeDrop), TEXT("Machine dropped back on its tracks"));
	}
}

EMachinePart FMachineDamage::GetWorst() const
{
	int32 Worst = 0;
	for (int32 I = 1; I < int32(EMachinePart::Count); ++I)
	{
		Worst = Wear[I] > Wear[Worst] ? I : Worst;
	}
	return EMachinePart(Worst);
}

const TCHAR* FMachineDamage::GetName(EMachinePart Part)
{
	static const TCHAR* Names[] = { TEXT("Boom cylinder"), TEXT("Stick cylinder"), TEXT("Bucket cylinder"), TEXT("Swing drive"), TEXT("Frame") };
	static_assert(UE_ARRAY_COUNT(Names) == int32(EMachinePart::Count));
	return Names[int32(Part)];
}

const TCHAR* FMachineDamage::GetFailure(EMachinePart Part)
{
	static const TCHAR* Names[] = { TEXT("You blew the boom cylinder"), TEXT("You blew the stick cylinder"), TEXT("You blew the bucket cylinder"), TEXT("You broke the swing drive"), TEXT("You cracked the frame") };
	static_assert(UE_ARRAY_COUNT(Names) == int32(EMachinePart::Count));
	return Names[int32(Part)];
}
