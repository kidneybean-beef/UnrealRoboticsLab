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
#include "Components/ActorComponent.h"
#include "InputActionValue.h"
#include "InputCoreTypes.h"
#include "MjTwistController.generated.h"

class UInputAction;
class UInputMappingContext;
class UEnhancedInputComponent;

USTRUCT(BlueprintType)
struct URLAB_API FMjTwistKeyState
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "MuJoCo|Input")
	bool bW = false;

	UPROPERTY(BlueprintReadOnly, Category = "MuJoCo|Input")
	bool bS = false;

	UPROPERTY(BlueprintReadOnly, Category = "MuJoCo|Input")
	bool bQ = false;

	UPROPERTY(BlueprintReadOnly, Category = "MuJoCo|Input")
	bool bE = false;

	UPROPERTY(BlueprintReadOnly, Category = "MuJoCo|Input")
	bool bA = false;

	UPROPERTY(BlueprintReadOnly, Category = "MuJoCo|Input")
	bool bD = false;

	UPROPERTY(BlueprintReadOnly, Category = "MuJoCo|Input")
	bool bSpace = false;

	UPROPERTY(BlueprintReadOnly, Category = "MuJoCo|Input")
	bool bShift = false;

	bool AnyPressed() const
	{
		return bW || bS || bQ || bE || bA || bD || bSpace || bShift;
	}
};

/**
 * Captures keyboard/gamepad input and stores twist commands (vx, vy, yaw_rate)
 * for broadcasting over ZMQ. Add to an AMjArticulation to enable possession-based control.
 *
 * Thread-safe: game thread writes twist state via input callbacks,
 * physics thread reads via GetTwist() for ZMQ broadcast.
 */
UCLASS(ClassGroup = (Custom), meta = (BlueprintSpawnableComponent))
class URLAB_API UMjTwistController : public UActorComponent
{
	GENERATED_BODY()

public:
	UMjTwistController();

	// ─── Input Assets ───

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Input")
	UInputMappingContext* TwistMappingContext = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Input")
	UInputAction* MoveAction = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Input")
	UInputAction* TurnAction = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Input")
	TArray<UInputAction*> ActionKeys;

	/** Use code-side keyboard bindings (W/S forward, Q/E strafe, A/D turn,
	 *  Space brake, Left Shift dash). Disable only for custom projects that
	 *  want the legacy MoveAction/TurnAction mappings to drive twist directly. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Input")
	bool bUseRawKeyboardBindings = true;

	// ─── Velocity Limits ───

	/** Forward/backward speed limit (m/s) for legacy actions and normal keyboard input. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Twist")
	float MaxVx = 1.0f;

	/** Strafe speed limit (m/s) for legacy actions and normal keyboard input. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Twist")
	float MaxVy = 0.5f;

	/** Yaw-rate limit (rad/s) for legacy actions and normal keyboard input. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Twist")
	float MaxYawRate = 1.57f;

	/** Forward/backward speed cap while Left Shift is held. Matches the UI slider right edge. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Twist", meta = (ClampMin = "0.0"))
	float KeyboardDashMaxVx = 2.0f;

	/** Strafe speed cap while Left Shift is held. Matches the UI slider right edge. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Twist", meta = (ClampMin = "0.0"))
	float KeyboardDashMaxVy = 1.0f;

	/** Yaw-rate cap while Left Shift is held. Matches the UI slider right edge. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Twist", meta = (ClampMin = "0.0"))
	float KeyboardDashMaxYawRate = 3.14f;

	// ─── Thread-Safe Accessors ───

	/** Returns current twist as FVector(Vx, Vy, YawRate) in m/s and rad/s. Thread-safe. */
	FVector GetTwist() const;

	/** Returns bitmask of currently pressed action keys (bits 0-9). Thread-safe. */
	int32 GetActiveActions() const;

	/** Bind input actions to an EnhancedInputComponent. Called from AMjArticulation::SetupPlayerInputComponent. */
	void BindInput(UEnhancedInputComponent* EIC);

	/** Zero all twist state. Called when unpossessed. */
	void ResetTwist();

	/** Inject twist directly (m/s, m/s, rad/s). Bypasses input mapping; used by
	 *  the bridge's `set_twist` RPC for headless / Python-driven runs. Thread-safe. */
	void SetTwist(float InVx, float InVy, float InYawRate);

	/** Update speed/rate limits from an external control source. Thread-safe. */
	void SetVelocityLimits(float InMaxVx, float InMaxVy, float InMaxYawRate,
		float InKeyboardDashMaxVx, float InKeyboardDashMaxVy, float InKeyboardDashMaxYawRate);

	/** Mirrors remote dash state for UI display when control comes from the web. */
	void SetExternalDashDisplay(bool bActive);

	/** True when either local keyboard dash or remote web dash display is active. */
	bool IsDashDisplayActive() const;

	/** True when dash should affect the UI display for the given articulation control source. */
	bool ShouldDisplayDashForControlSource(uint8 ControlSource) const;

	/** Inject raw keyboard state. Used by code-side key bindings and tests. */
	void SetKeyboardKeyState(const FKey& Key, bool bPressed);

	/** Mirrors remote/web key state for viewport key displays. */
	void SetExternalKeyState(const FMjTwistKeyState& InState);

	/** Returns local UE keyboard state. */
	FMjTwistKeyState GetLocalKeyState() const;

	/** Returns remote/web key state. */
	FMjTwistKeyState GetExternalKeyState() const;

	/** Returns the key state that should be displayed for the active control source. */
	FMjTwistKeyState GetDisplayKeyState(uint8 ControlSource) const;

private:
	// Input handlers
	void OnMove(const FInputActionValue& Value);
	void OnMoveCompleted(const FInputActionValue& Value);
	void OnTurn(const FInputActionValue& Value);
	void OnTurnCompleted(const FInputActionValue& Value);
	void OnForwardPressed();
	void OnForwardReleased();
	void OnBackwardPressed();
	void OnBackwardReleased();
	void OnStrafeLeftPressed();
	void OnStrafeLeftReleased();
	void OnStrafeRightPressed();
	void OnStrafeRightReleased();
	void OnTurnLeftPressed();
	void OnTurnLeftReleased();
	void OnTurnRightPressed();
	void OnTurnRightReleased();
	void OnBrakePressed();
	void OnBrakeReleased();
	void OnDashPressed();
	void OnDashReleased();
	void OnActionPressed(const FInputActionValue& Value, int32 Index);
	void OnActionReleased(const FInputActionValue& Value, int32 Index);
	void RecomputeKeyboardTwistLocked();

	mutable FCriticalSection TwistMutex;
	float Vx = 0.f;
	float Vy = 0.f;
	float YawRate = 0.f;
	int32 ActionBitmask = 0;
	bool bKeyboardForward = false;
	bool bKeyboardBackward = false;
	bool bKeyboardStrafeLeft = false;
	bool bKeyboardStrafeRight = false;
	bool bKeyboardTurnLeft = false;
	bool bKeyboardTurnRight = false;
	bool bKeyboardBrake = false;
	bool bKeyboardDash = false;
	bool bExternalDashDisplay = false;
	FMjTwistKeyState ExternalKeyState;
};
