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

#include "CoreMinimal.h"
#include "Misc/AutomationTest.h"
#include "MuJoCo/Input/MjTwistController.h"
#include "InputCoreTypes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjTwistControllerKeyboardRemap,
	"URLab.Input.TwistController.KeyboardRemap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMjTwistControllerKeyboardRemap::RunTest(const FString&)
{
	UMjTwistController* Ctrl = NewObject<UMjTwistController>();
	auto ExpectNear = [this](const TCHAR* What, double Actual, double Expected) {
		TestNearlyEqual(FString(What), Actual, Expected, 1e-5);
	};

	ExpectNear(TEXT("Default forward speed is 1.0"), Ctrl->MaxVx, 1.0);

	Ctrl->MaxVx = 0.8f;
	Ctrl->MaxVy = 0.5f;
	Ctrl->MaxYawRate = 1.57f;

	Ctrl->SetKeyboardKeyState(EKeys::W, true);
	ExpectNear(TEXT("W gives current slider forward speed"), Ctrl->GetTwist().X, 0.8);
	ExpectNear(TEXT("W does not strafe"), Ctrl->GetTwist().Y, 0.0);
	ExpectNear(TEXT("W does not yaw"), Ctrl->GetTwist().Z, 0.0);

	Ctrl->SetKeyboardKeyState(EKeys::W, false);
	Ctrl->SetKeyboardKeyState(EKeys::Q, true);
	ExpectNear(TEXT("Q gives current slider left strafe"), Ctrl->GetTwist().Y, -0.5);
	ExpectNear(TEXT("Q does not yaw"), Ctrl->GetTwist().Z, 0.0);

	Ctrl->SetKeyboardKeyState(EKeys::Q, false);
	Ctrl->SetKeyboardKeyState(EKeys::E, true);
	ExpectNear(TEXT("E gives current slider right strafe"), Ctrl->GetTwist().Y, 0.5);

	Ctrl->SetKeyboardKeyState(EKeys::E, false);
	Ctrl->SetKeyboardKeyState(EKeys::A, true);
	ExpectNear(TEXT("A gives current slider counter-clockwise turn"), Ctrl->GetTwist().Z, -1.57);
	ExpectNear(TEXT("A does not strafe"), Ctrl->GetTwist().Y, 0.0);

	Ctrl->SetKeyboardKeyState(EKeys::A, false);
	Ctrl->SetKeyboardKeyState(EKeys::D, true);
	ExpectNear(TEXT("D gives current slider clockwise turn"), Ctrl->GetTwist().Z, 1.57);

	Ctrl->SetKeyboardKeyState(EKeys::D, false);
	Ctrl->SetKeyboardKeyState(EKeys::S, true);
	Ctrl->SetKeyboardKeyState(EKeys::LeftShift, true);
	ExpectNear(TEXT("Shift+S gives doubled current slider backward"), Ctrl->GetTwist().X, -1.6);

	Ctrl->SetKeyboardKeyState(EKeys::S, false);
	Ctrl->SetKeyboardKeyState(EKeys::Q, true);
	ExpectNear(TEXT("Shift+Q gives doubled capped left strafe"), Ctrl->GetTwist().Y, -1.0);

	Ctrl->SetKeyboardKeyState(EKeys::Q, false);
	Ctrl->SetKeyboardKeyState(EKeys::E, true);
	ExpectNear(TEXT("Shift+E gives doubled capped right strafe"), Ctrl->GetTwist().Y, 1.0);

	Ctrl->SetKeyboardKeyState(EKeys::E, false);
	Ctrl->SetKeyboardKeyState(EKeys::D, true);
	ExpectNear(TEXT("Shift+D gives doubled capped clockwise turn"), Ctrl->GetTwist().Z, 3.14);

	Ctrl->SetKeyboardKeyState(EKeys::SpaceBar, true);
	ExpectNear(TEXT("Space brakes vx"), Ctrl->GetTwist().X, 0.0);
	ExpectNear(TEXT("Space brakes vy"), Ctrl->GetTwist().Y, 0.0);
	ExpectNear(TEXT("Space brakes yaw"), Ctrl->GetTwist().Z, 0.0);

	Ctrl->SetKeyboardKeyState(EKeys::SpaceBar, false);
	ExpectNear(TEXT("Releasing Space restores held Shift+D at doubled cap"), Ctrl->GetTwist().Z, 3.14);

	Ctrl->ResetTwist();
	Ctrl->MaxVx = 1.5f;
	Ctrl->SetKeyboardKeyState(EKeys::LeftShift, true);
	Ctrl->SetKeyboardKeyState(EKeys::W, true);
	ExpectNear(TEXT("Shift+W caps doubled forward at slider max"), Ctrl->GetTwist().X, 2.0);

	TestFalse(TEXT("Keyboard dash display is ignored while external ZMQ control owns the articulation"),
		Ctrl->ShouldDisplayDashForControlSource(0));
	TestTrue(TEXT("Keyboard dash display is shown while UI control owns the articulation"),
		Ctrl->ShouldDisplayDashForControlSource(1));
	Ctrl->SetExternalDashDisplay(true);
	TestTrue(TEXT("External web dash display is shown while ZMQ control owns the articulation"),
		Ctrl->ShouldDisplayDashForControlSource(0));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjTwistControllerKeyDisplayState,
	"URLab.Input.TwistController.KeyDisplayState",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMjTwistControllerKeyDisplayState::RunTest(const FString&)
{
	UMjTwistController* Ctrl = NewObject<UMjTwistController>();

	Ctrl->SetKeyboardKeyState(EKeys::W, true);
	Ctrl->SetKeyboardKeyState(EKeys::LeftShift, true);

	FMjTwistKeyState Local = Ctrl->GetDisplayKeyState(1);
	TestTrue(TEXT("UI display shows local W"), Local.bW);
	TestTrue(TEXT("UI display shows local Shift"), Local.bShift);
	TestFalse(TEXT("UI display does not show remote Space by default"), Local.bSpace);

	FMjTwistKeyState Remote;
	Remote.bQ = true;
	Remote.bSpace = true;
	Ctrl->SetExternalKeyState(Remote);

	FMjTwistKeyState Zmq = Ctrl->GetDisplayKeyState(0);
	TestFalse(TEXT("ZMQ display ignores local W"), Zmq.bW);
	TestFalse(TEXT("ZMQ display ignores local Shift when remote Shift is false"), Zmq.bShift);
	TestTrue(TEXT("ZMQ display shows remote Q"), Zmq.bQ);
	TestTrue(TEXT("ZMQ display shows remote Space"), Zmq.bSpace);

	Ctrl->ResetTwist();
	FMjTwistKeyState ClearedLocal = Ctrl->GetDisplayKeyState(1);
	FMjTwistKeyState ClearedRemote = Ctrl->GetDisplayKeyState(0);
	TestFalse(TEXT("Reset clears local W"), ClearedLocal.bW);
	TestFalse(TEXT("Reset clears remote Q"), ClearedRemote.bQ);
	TestFalse(TEXT("Reset clears remote Space"), ClearedRemote.bSpace);

	return true;
}
