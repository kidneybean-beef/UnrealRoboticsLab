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

#include "MuJoCo/Input/MjTwistController.h"
#include "Components/InputComponent.h"
#include "EnhancedInputComponent.h"
#include "InputAction.h"

UMjTwistController::UMjTwistController()
{
	PrimaryComponentTick.bCanEverTick = false;
	ActionKeys.SetNum(10);
}

FVector UMjTwistController::GetTwist() const
{
	FScopeLock Lock(&TwistMutex);
	return FVector(Vx, Vy, YawRate);
}

int32 UMjTwistController::GetActiveActions() const
{
	FScopeLock Lock(&TwistMutex);
	return ActionBitmask;
}

void UMjTwistController::ResetTwist()
{
	FScopeLock Lock(&TwistMutex);
	Vx = 0.f;
	Vy = 0.f;
	YawRate = 0.f;
	ActionBitmask = 0;
	bKeyboardForward = false;
	bKeyboardBackward = false;
	bKeyboardStrafeLeft = false;
	bKeyboardStrafeRight = false;
	bKeyboardTurnLeft = false;
	bKeyboardTurnRight = false;
	bKeyboardBrake = false;
	bKeyboardDash = false;
	bExternalDashDisplay = false;
	ExternalKeyState = FMjTwistKeyState();
}

void UMjTwistController::SetTwist(float InVx, float InVy, float InYawRate)
{
	FScopeLock Lock(&TwistMutex);
	Vx = InVx;
	Vy = InVy;
	YawRate = InYawRate;
}

void UMjTwistController::SetVelocityLimits(float InMaxVx, float InMaxVy, float InMaxYawRate,
	float InKeyboardDashMaxVx, float InKeyboardDashMaxVy, float InKeyboardDashMaxYawRate)
{
	FScopeLock Lock(&TwistMutex);
	MaxVx = FMath::Max(0.f, InMaxVx);
	MaxVy = FMath::Max(0.f, InMaxVy);
	MaxYawRate = FMath::Max(0.f, InMaxYawRate);
	KeyboardDashMaxVx = FMath::Max(0.f, InKeyboardDashMaxVx);
	KeyboardDashMaxVy = FMath::Max(0.f, InKeyboardDashMaxVy);
	KeyboardDashMaxYawRate = FMath::Max(0.f, InKeyboardDashMaxYawRate);
}

void UMjTwistController::SetExternalDashDisplay(bool bActive)
{
	FScopeLock Lock(&TwistMutex);
	bExternalDashDisplay = bActive;
	ExternalKeyState.bShift = bActive;
}

bool UMjTwistController::IsDashDisplayActive() const
{
	FScopeLock Lock(&TwistMutex);
	return bKeyboardDash || bExternalDashDisplay;
}

bool UMjTwistController::ShouldDisplayDashForControlSource(uint8 ControlSource) const
{
	FScopeLock Lock(&TwistMutex);
	constexpr uint8 UIControlSource = 1;
	return bExternalDashDisplay || ExternalKeyState.bShift || (ControlSource == UIControlSource && bKeyboardDash);
}

void UMjTwistController::SetExternalKeyState(const FMjTwistKeyState& InState)
{
	FScopeLock Lock(&TwistMutex);
	ExternalKeyState = InState;
	bExternalDashDisplay = InState.bShift;
}

FMjTwistKeyState UMjTwistController::GetLocalKeyState() const
{
	FScopeLock Lock(&TwistMutex);
	FMjTwistKeyState State;
	State.bW = bKeyboardForward;
	State.bS = bKeyboardBackward;
	State.bQ = bKeyboardStrafeLeft;
	State.bE = bKeyboardStrafeRight;
	State.bA = bKeyboardTurnLeft;
	State.bD = bKeyboardTurnRight;
	State.bSpace = bKeyboardBrake;
	State.bShift = bKeyboardDash;
	return State;
}

FMjTwistKeyState UMjTwistController::GetExternalKeyState() const
{
	FScopeLock Lock(&TwistMutex);
	FMjTwistKeyState State = ExternalKeyState;
	State.bShift = State.bShift || bExternalDashDisplay;
	return State;
}

FMjTwistKeyState UMjTwistController::GetDisplayKeyState(uint8 ControlSource) const
{
	FScopeLock Lock(&TwistMutex);
	constexpr uint8 UIControlSource = 1;
	if (ControlSource == UIControlSource)
	{
		FMjTwistKeyState State;
		State.bW = bKeyboardForward;
		State.bS = bKeyboardBackward;
		State.bQ = bKeyboardStrafeLeft;
		State.bE = bKeyboardStrafeRight;
		State.bA = bKeyboardTurnLeft;
		State.bD = bKeyboardTurnRight;
		State.bSpace = bKeyboardBrake;
		State.bShift = bKeyboardDash;
		return State;
	}

	FMjTwistKeyState State = ExternalKeyState;
	State.bShift = State.bShift || bExternalDashDisplay;
	return State;
}

void UMjTwistController::SetKeyboardKeyState(const FKey& Key, bool bPressed)
{
	FScopeLock Lock(&TwistMutex);

	if (Key == EKeys::W)
		bKeyboardForward = bPressed;
	else if (Key == EKeys::S)
		bKeyboardBackward = bPressed;
	else if (Key == EKeys::Q)
		bKeyboardStrafeLeft = bPressed;
	else if (Key == EKeys::E)
		bKeyboardStrafeRight = bPressed;
	else if (Key == EKeys::A)
		bKeyboardTurnLeft = bPressed;
	else if (Key == EKeys::D)
		bKeyboardTurnRight = bPressed;
	else if (Key == EKeys::SpaceBar)
		bKeyboardBrake = bPressed;
	else if (Key == EKeys::LeftShift)
		bKeyboardDash = bPressed;
	else
		return;

	RecomputeKeyboardTwistLocked();
}

void UMjTwistController::BindInput(UEnhancedInputComponent* EIC)
{
	if (!EIC)
		return;

	if (bUseRawKeyboardBindings)
	{
		UInputComponent* RawInput = EIC;
		RawInput->BindKey(EKeys::W, IE_Pressed, this, &UMjTwistController::OnForwardPressed);
		RawInput->BindKey(EKeys::W, IE_Released, this, &UMjTwistController::OnForwardReleased);
		RawInput->BindKey(EKeys::S, IE_Pressed, this, &UMjTwistController::OnBackwardPressed);
		RawInput->BindKey(EKeys::S, IE_Released, this, &UMjTwistController::OnBackwardReleased);
		RawInput->BindKey(EKeys::Q, IE_Pressed, this, &UMjTwistController::OnStrafeLeftPressed);
		RawInput->BindKey(EKeys::Q, IE_Released, this, &UMjTwistController::OnStrafeLeftReleased);
		RawInput->BindKey(EKeys::E, IE_Pressed, this, &UMjTwistController::OnStrafeRightPressed);
		RawInput->BindKey(EKeys::E, IE_Released, this, &UMjTwistController::OnStrafeRightReleased);
		RawInput->BindKey(EKeys::A, IE_Pressed, this, &UMjTwistController::OnTurnLeftPressed);
		RawInput->BindKey(EKeys::A, IE_Released, this, &UMjTwistController::OnTurnLeftReleased);
		RawInput->BindKey(EKeys::D, IE_Pressed, this, &UMjTwistController::OnTurnRightPressed);
		RawInput->BindKey(EKeys::D, IE_Released, this, &UMjTwistController::OnTurnRightReleased);
		RawInput->BindKey(EKeys::SpaceBar, IE_Pressed, this, &UMjTwistController::OnBrakePressed);
		RawInput->BindKey(EKeys::SpaceBar, IE_Released, this, &UMjTwistController::OnBrakeReleased);
		RawInput->BindKey(EKeys::LeftShift, IE_Pressed, this, &UMjTwistController::OnDashPressed);
		RawInput->BindKey(EKeys::LeftShift, IE_Released, this, &UMjTwistController::OnDashReleased);
	}
	else
	{
		if (MoveAction)
		{
			EIC->BindAction(MoveAction, ETriggerEvent::Triggered, this, &UMjTwistController::OnMove);
			EIC->BindAction(MoveAction, ETriggerEvent::Completed, this, &UMjTwistController::OnMoveCompleted);
		}

		if (TurnAction)
		{
			EIC->BindAction(TurnAction, ETriggerEvent::Triggered, this, &UMjTwistController::OnTurn);
			EIC->BindAction(TurnAction, ETriggerEvent::Completed, this, &UMjTwistController::OnTurnCompleted);
		}
	}

	for (int32 i = 0; i < ActionKeys.Num() && i < 10; ++i)
	{
		if (ActionKeys[i])
		{
			EIC->BindAction(ActionKeys[i], ETriggerEvent::Started, this,
				&UMjTwistController::OnActionPressed, i);
			EIC->BindAction(ActionKeys[i], ETriggerEvent::Completed, this,
				&UMjTwistController::OnActionReleased, i);
		}
	}
}

void UMjTwistController::OnMove(const FInputActionValue& Value)
{
	FVector2D Axis = Value.Get<FVector2D>();
	FScopeLock Lock(&TwistMutex);
	// Y axis = forward/backward, X axis = strafe (standard WASD convention)
	Vx = FMath::Clamp(Axis.Y * MaxVx, -MaxVx, MaxVx);
	Vy = FMath::Clamp(Axis.X * MaxVy, -MaxVy, MaxVy);
}

void UMjTwistController::OnMoveCompleted(const FInputActionValue& Value)
{
	FScopeLock Lock(&TwistMutex);
	Vx = 0.f;
	Vy = 0.f;
}

void UMjTwistController::OnTurn(const FInputActionValue& Value)
{
	float Axis = Value.Get<float>();
	FScopeLock Lock(&TwistMutex);
	YawRate = FMath::Clamp(Axis * MaxYawRate, -MaxYawRate, MaxYawRate);
}

void UMjTwistController::OnTurnCompleted(const FInputActionValue& Value)
{
	FScopeLock Lock(&TwistMutex);
	YawRate = 0.f;
}

void UMjTwistController::OnForwardPressed()
{
	SetKeyboardKeyState(EKeys::W, true);
}

void UMjTwistController::OnForwardReleased()
{
	SetKeyboardKeyState(EKeys::W, false);
}

void UMjTwistController::OnBackwardPressed()
{
	SetKeyboardKeyState(EKeys::S, true);
}

void UMjTwistController::OnBackwardReleased()
{
	SetKeyboardKeyState(EKeys::S, false);
}

void UMjTwistController::OnStrafeLeftPressed()
{
	SetKeyboardKeyState(EKeys::Q, true);
}

void UMjTwistController::OnStrafeLeftReleased()
{
	SetKeyboardKeyState(EKeys::Q, false);
}

void UMjTwistController::OnStrafeRightPressed()
{
	SetKeyboardKeyState(EKeys::E, true);
}

void UMjTwistController::OnStrafeRightReleased()
{
	SetKeyboardKeyState(EKeys::E, false);
}

void UMjTwistController::OnTurnLeftPressed()
{
	SetKeyboardKeyState(EKeys::A, true);
}

void UMjTwistController::OnTurnLeftReleased()
{
	SetKeyboardKeyState(EKeys::A, false);
}

void UMjTwistController::OnTurnRightPressed()
{
	SetKeyboardKeyState(EKeys::D, true);
}

void UMjTwistController::OnTurnRightReleased()
{
	SetKeyboardKeyState(EKeys::D, false);
}

void UMjTwistController::OnBrakePressed()
{
	SetKeyboardKeyState(EKeys::SpaceBar, true);
}

void UMjTwistController::OnBrakeReleased()
{
	SetKeyboardKeyState(EKeys::SpaceBar, false);
}

void UMjTwistController::OnDashPressed()
{
	SetKeyboardKeyState(EKeys::LeftShift, true);
}

void UMjTwistController::OnDashReleased()
{
	SetKeyboardKeyState(EKeys::LeftShift, false);
}

void UMjTwistController::OnActionPressed(const FInputActionValue& Value, int32 Index)
{
	if (Index < 0 || Index >= 10)
		return;
	FScopeLock Lock(&TwistMutex);
	ActionBitmask |= (1 << Index);
}

void UMjTwistController::OnActionReleased(const FInputActionValue& Value, int32 Index)
{
	if (Index < 0 || Index >= 10)
		return;
	FScopeLock Lock(&TwistMutex);
	ActionBitmask &= ~(1 << Index);
}

void UMjTwistController::RecomputeKeyboardTwistLocked()
{
	if (bKeyboardBrake)
	{
		Vx = 0.f;
		Vy = 0.f;
		YawRate = 0.f;
		return;
	}

	const float ForwardNormal = FMath::Max(0.f, MaxVx);
	const float StrafeNormal = FMath::Max(0.f, MaxVy);
	const float TurnNormal = FMath::Max(0.f, MaxYawRate);
	const float ForwardLimit = bKeyboardDash ? FMath::Min(ForwardNormal * 2.f, FMath::Max(0.f, KeyboardDashMaxVx)) : ForwardNormal;
	const float StrafeLimit = bKeyboardDash ? FMath::Min(StrafeNormal * 2.f, FMath::Max(0.f, KeyboardDashMaxVy)) : StrafeNormal;
	const float TurnLimit = bKeyboardDash ? FMath::Min(TurnNormal * 2.f, FMath::Max(0.f, KeyboardDashMaxYawRate)) : TurnNormal;
	const float ForwardAxis = (bKeyboardForward ? 1.f : 0.f) - (bKeyboardBackward ? 1.f : 0.f);
	const float StrafeAxis = (bKeyboardStrafeRight ? 1.f : 0.f) - (bKeyboardStrafeLeft ? 1.f : 0.f);
	const float TurnAxis = (bKeyboardTurnRight ? 1.f : 0.f) - (bKeyboardTurnLeft ? 1.f : 0.f);

	Vx = FMath::Clamp(ForwardAxis * ForwardLimit, -ForwardLimit, ForwardLimit);
	Vy = FMath::Clamp(StrafeAxis * StrafeLimit, -StrafeLimit, StrafeLimit);
	YawRate = FMath::Clamp(TurnAxis * TurnLimit, -TurnLimit, TurnLimit);
}
