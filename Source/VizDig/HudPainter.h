#pragma once

#include "Algo/AnyOf.h"
#include "Brushes/SlateColorBrush.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Fonts/CompositeFont.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"

/** The look every VizDig screen shares. */
namespace Nascori
{
	inline FLinearColor Hex(const TCHAR* Code, float Alpha = 1.f)
	{
		FLinearColor Out(FColor::FromHex(Code));
		Out.A = Alpha;
		return Out;
	}

	// The Nascori palette.
	inline const FLinearColor Carbon = Hex(TEXT("161819"));
	inline const FLinearColor Graphite = Hex(TEXT("272A2D"));
	inline const FLinearColor Bone = Hex(TEXT("E8E5DC"));
	inline const FLinearColor NasaOrange = Hex(TEXT("FC6328"));
	inline const FLinearColor UtilityRed = Hex(TEXT("D74949"));
	inline const FLinearColor SignalYellow = Hex(TEXT("EBC34C"));
	inline const FLinearColor Steel = Hex(TEXT("858E96"));
	inline const FLinearColor Line = Hex(TEXT("858E96"), 0.3f);

	/** Whose work this is, on every screen that carries the name. */
	inline const TCHAR* const Author = TEXT("Tyler Esselstrom");

	/** Capitals, except for units. */
	inline FString Capitals(const FString& Text)
	{
		static const TCHAR* Units[] = { TEXT("cm"), TEXT("m\u00B3"), TEXT("s"), TEXT("t"), TEXT("t/h") };
		TArray<FString> Words;
		Text.ParseIntoArray(Words, TEXT(" "), false);
		for (FString& Word : Words)
		{
			const bool bUnit = Algo::AnyOf(Units, [&](const TCHAR* Unit) { return Word.Equals(Unit, ESearchCase::CaseSensitive); });
			Word = bUnit ? Word : Word.ToUpper();
		}
		return FString::Join(Words, TEXT(" "));
	}
}

enum class EAlign : uint8 { Left, Center, Right };

/** Draws in a space 1080 units tall, whatever the window's size. */
struct FHudPainter
{
	const FGeometry& Geometry;
	FSlateWindowElementList& Out;
	int32 Layer;
	float Scale;
	float Width;
	float Height;
	TSharedPtr<const FCompositeFont> NumberFont;
	FLinearColor Accent;
	float PanelOpacity;

	FSlateFontInfo Words(float Size, bool bBold = false) const { return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", FMath::RoundToInt(Size)); }
	FSlateFontInfo Digits(float Size) const
	{
		return NumberFont ? FSlateFontInfo(NumberFont, Size, TEXT("Bold")) : FCoreStyle::GetDefaultFontStyle("Mono", FMath::RoundToInt(Size));
	}

	FPaintGeometry At(const FVector2f& Position, const FVector2f& Size) const { return Geometry.ToPaintGeometry(Size, FSlateLayoutTransform(Scale, Position * Scale)); }

	void Box(const FVector2f& Position, const FVector2f& Size, const FLinearColor& Color, float Radius = 0.f)
	{
		static const FSlateColorBrush Square(FLinearColor::White);
		static const FSlateRoundedBoxBrush Small(FLinearColor::White, 2.f), Medium(FLinearColor::White, 4.f), Large(FLinearColor::White, 12.f);
		const FSlateBrush* Brush = &Square;
		if (Radius > 0.f)
		{
			Brush = Radius <= 2.f ? &Small : Radius <= 4.f ? &Medium : &Large;
		}
		if (Size.X > 0.f && Size.Y > 0.f)
		{
			FSlateDrawElement::MakeBox(Out, Layer + 1, At(Position, Size), Brush, ESlateDrawEffect::None, Color);
		}
	}

	void Panel(const FVector2f& Position, const FVector2f& Size, float Opacity = -1.f)
	{
		static const FSlateRoundedBoxBrush Rim(FLinearColor::White, 3.f, Nascori::Line, 1.f);
		FSlateDrawElement::MakeBox(Out, Layer, At(Position, Size), &Rim, ESlateDrawEffect::None, Nascori::Carbon.CopyWithNewOpacity(Opacity < 0.f ? PanelOpacity : Opacity));
		// Registration marks at the corners.
		constexpr float Reach = 9.f;
		for (const float X : { 0.f, 1.f })
		{
			for (const float Y : { 0.f, 1.f })
			{
				Box(Position + FVector2f(X * (Size.X - Reach), Y * (Size.Y - 2.f)), FVector2f(Reach, 2.f), Nascori::Bone);
				Box(Position + FVector2f(X * (Size.X - 2.f), Y * (Size.Y - Reach)), FVector2f(2.f, Reach), Nascori::Bone);
			}
		}
	}

	FVector2f Measure(const FString& Text, const FSlateFontInfo& Font) const
	{
		// Letters are spaced for the size they are drawn at, so measure at that size.
		const float Drawn = Scale * Geometry.Scale;
		return FVector2f(FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Text, Font, Drawn)) / Drawn;
	}

	/** Position is the text's top left, top middle or top right. Returns the width. */
	float Text(const FString& Words, const FVector2f& Position, const FSlateFontInfo& Font, const FLinearColor& Color, EAlign Align = EAlign::Left)
	{
		const FVector2f Size = Measure(Words, Font);
		const float X = Position.X - (Align == EAlign::Left ? 0.f : Align == EAlign::Center ? 0.5f * Size.X : Size.X);
		FSlateDrawElement::MakeText(Out, Layer + 3, At(FVector2f(X, Position.Y), Size), Words, Font, ESlateDrawEffect::None, Color);
		return Size.X;
	}

	/** The same, but Position is at half the text's height. For a row of things of different sizes. */
	float Middle(const FString& Words, const FVector2f& Position, const FSlateFontInfo& Font, const FLinearColor& Color, EAlign Align = EAlign::Left)
	{
		return Text(Words, Position - FVector2f(0.f, 0.5f * Measure(Words, Font).Y), Font, Color, Align);
	}

	/** A number with its unit, sharing a baseline. Returns the width. */
	float Value(const FString& Digits_, const TCHAR* Unit, const FVector2f& Position, float Size, const FLinearColor& Color, EAlign Align = EAlign::Left)
	{
		const FSlateFontInfo Big = Digits(Size), Little = Words(FMath::Max(11.f, Size * 0.42f));
		const TSharedRef<FSlateFontMeasure> Service = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
		const float BigWidth = Measure(Digits_, Big).X, Total = BigWidth + Size * 0.16f + Measure(Unit, Little).X;
		const float X = Position.X - (Align == EAlign::Left ? 0.f : Align == EAlign::Center ? 0.5f * Total : Total);
		Text(Digits_, FVector2f(X, Position.Y), Big, Color);
		// Baseline is negative: the distance up from the bottom of the line.
		const float Down = (Service->GetMaxCharacterHeight(Big) + Service->GetBaseline(Big)) - (Service->GetMaxCharacterHeight(Little) + Service->GetBaseline(Little));
		Text(Unit, FVector2f(X + BigWidth + Size * 0.16f, Position.Y + Down), Little, Nascori::Steel);
		return Total;
	}

	/** Spaced capitals, for names of things. */
	FSlateFontInfo Caps(float Size, bool bBold = false) const
	{
		FSlateFontInfo Font = Words(Size, bBold);
		Font.LetterSpacing = 90;
		return Font;
	}

	float Label(const FString& Words_, const FVector2f& Position, EAlign Align = EAlign::Left, const FLinearColor& Color = Nascori::Steel) { return Text(Nascori::Capitals(Words_), Position, Caps(11.f), Color, Align); }

	/** A section's name, with a rule under it when Length is given. */
	void Title(const TCHAR* Words_, const FVector2f& Position, float Length = 0.f)
	{
		Box(Position + FVector2f(0, 2), FVector2f(4, 13), Accent);
		Text(Words_, Position + FVector2f(12, 0), Caps(12.f, true), Nascori::Bone);
		Box(Position + FVector2f(0, 23), FVector2f(Length, 1), Nascori::Line);
	}

	void Bar(const FVector2f& Position, float Length, float Share, const FLinearColor& Color, float Thick = 8.f)
	{
		Box(Position, FVector2f(Length, Thick), Nascori::Graphite, 2.f);
		Layer += 1;
		if (Share > 0.004f)
		{
			Box(Position, FVector2f(FMath::Max(2.f, Length * FMath::Min(Share, 1.f)), Thick), Color, 2.f);
		}
		Layer -= 1;
	}

	void Outline(const FVector2f& Low, const FVector2f& High, const FLinearColor& Color, float Thick)
	{
		TArray<FVector2f> Points = { Low, FVector2f(High.X, Low.Y), High, FVector2f(Low.X, High.Y), Low };
		FSlateDrawElement::MakeLines(Out, Layer + 2, At(FVector2f::ZeroVector, FVector2f(Width, Height)), MoveTemp(Points), ESlateDrawEffect::None, Color, true, Thick);
	}
};
