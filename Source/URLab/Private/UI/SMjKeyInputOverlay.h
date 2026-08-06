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

#pragma once

#include "CoreMinimal.h"
#include "MuJoCo/Input/MjTwistController.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/DeclarativeSyntaxSupport.h"

/**
 * Compact viewport HUD showing the currently active twist-control keys.
 */
class SMjKeyInputOverlay : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SMjKeyInputOverlay) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void SetKeyState(const FMjTwistKeyState& InState);

private:
	struct FKeySpec
	{
		FName Id;
		FText Label;
		float Width = 28.f;
	};

	TSharedRef<SWidget> MakeRow(std::initializer_list<FKeySpec> Keys);
	TSharedRef<SWidget> MakeKey(FName KeyId, const FText& Label, float Width);

	bool IsKeyActive(FName KeyId) const;
	FSlateColor GetKeyColor(FName KeyId) const;

	FMjTwistKeyState CurrentState;
	FLinearColor ActiveColor = FLinearColor(0.10f, 0.55f, 1.0f, 0.95f);
	FLinearColor InactiveColor = FLinearColor(0.02f, 0.025f, 0.035f, 0.86f);
	FLinearColor BackgroundColor = FLinearColor(0.0f, 0.0f, 0.0f, 0.42f);
	FLinearColor TextColor = FLinearColor(1.0f, 1.0f, 1.0f, 0.98f);
};
