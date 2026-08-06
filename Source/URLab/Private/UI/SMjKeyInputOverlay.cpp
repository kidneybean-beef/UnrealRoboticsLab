// Copyright (c) 2026 Jonathan Embley-Riches. All rights reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
// --- LEGAL DISCLAIMER ---
// UnrealRoboticsLab is an independent software plugin. It is NOT affiliated with,
// endorsed by, or sponsored by Epic Games, Inc. "Unreal" and "Unreal Engine" are
// trademarks or registered trademarks of Epic Games, Inc. in the US and elsewhere.
//
// This plugin incorporates third-party software: MuJoCo (Apache 2.0),
// CoACD (MIT), and libzmq (MPL 2.0). See ThirdPartyNotices.txt for details.

#include "SMjKeyInputOverlay.h"

#include "Styling/CoreStyle.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Text/STextBlock.h"

void SMjKeyInputOverlay::Construct(const FArguments& InArgs)
{
	SetVisibility(EVisibility::HitTestInvisible);

	ChildSlot
		[SNew(SBorder)
				.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor(BackgroundColor)
				.Padding(FMargin(4.f, 3.f))
					[SNew(SVerticalBox)
						+ SVerticalBox::Slot()
							  .AutoHeight()
							  .HAlign(HAlign_Center)
							  .Padding(FMargin(0.f, 1.f))
								  [MakeRow({
									  {TEXT("q"), FText::FromString(TEXT("Q")), 28.f},
									  {TEXT("w"), FText::FromString(TEXT("W")), 28.f},
									  {TEXT("e"), FText::FromString(TEXT("E")), 28.f},
								  })]
						+ SVerticalBox::Slot()
							  .AutoHeight()
							  .HAlign(HAlign_Center)
							  .Padding(FMargin(0.f, 1.f))
								  [MakeRow({
									  {TEXT("a"), FText::FromString(TEXT("A")), 28.f},
									  {TEXT("s"), FText::FromString(TEXT("S")), 28.f},
									  {TEXT("d"), FText::FromString(TEXT("D")), 28.f},
								  })]
						+ SVerticalBox::Slot()
							  .AutoHeight()
							  .HAlign(HAlign_Center)
							  .Padding(FMargin(0.f, 1.f))
								  [MakeRow({
									  {TEXT("shift"), FText::FromString(TEXT("Shift")), 52.f},
									  {TEXT("space"), FText::FromString(TEXT("Space")), 70.f},
								  })]]];
}

void SMjKeyInputOverlay::SetKeyState(const FMjTwistKeyState& InState)
{
	CurrentState = InState;
	Invalidate(EInvalidateWidgetReason::Paint);
}

TSharedRef<SWidget> SMjKeyInputOverlay::MakeRow(std::initializer_list<FKeySpec> Keys)
{
	TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
	for (const FKeySpec& Key : Keys)
	{
		Row->AddSlot()
			.AutoWidth()
			.Padding(FMargin(1.f, 0.f))
				[MakeKey(Key.Id, Key.Label, Key.Width)];
	}
	return Row;
}

TSharedRef<SWidget> SMjKeyInputOverlay::MakeKey(FName KeyId, const FText& Label, float Width)
{
	return SNew(SBox)
		.WidthOverride(Width)
		.HeightOverride(23.f)
			[SNew(SBorder)
					.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.BorderBackgroundColor(this, &SMjKeyInputOverlay::GetKeyColor, KeyId)
					.Padding(FMargin(4.f, 1.f))
						[SNew(STextBlock)
								.Text(Label)
								.Font(FCoreStyle::GetDefaultFontStyle("Bold", 9))
								.ColorAndOpacity(TextColor)
								.Justification(ETextJustify::Center)]];
}

bool SMjKeyInputOverlay::IsKeyActive(FName KeyId) const
{
	if (KeyId == TEXT("w"))
		return CurrentState.bW;
	if (KeyId == TEXT("s"))
		return CurrentState.bS;
	if (KeyId == TEXT("q"))
		return CurrentState.bQ;
	if (KeyId == TEXT("e"))
		return CurrentState.bE;
	if (KeyId == TEXT("a"))
		return CurrentState.bA;
	if (KeyId == TEXT("d"))
		return CurrentState.bD;
	if (KeyId == TEXT("space"))
		return CurrentState.bSpace;
	if (KeyId == TEXT("shift"))
		return CurrentState.bShift;
	return false;
}

FSlateColor SMjKeyInputOverlay::GetKeyColor(FName KeyId) const
{
	return FSlateColor(IsKeyActive(KeyId) ? ActiveColor : InactiveColor);
}
