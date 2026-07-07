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

#include "MuJoCo/Components/Controllers/MjGo2StandupController.h"

#include "MuJoCo/Components/Actuators/MjActuator.h"
#include "MuJoCo/Components/Controllers/MjPDController.h"
#include "MuJoCo/Core/AMjManager.h"
#include "MuJoCo/Core/MjArticulation.h"
#include "MuJoCo/Core/MjPhysicsEngine.h"

DEFINE_LOG_CATEGORY_STATIC(LogMjGo2Standup, Log, All);

namespace
{
const TArray<FString>& GetFallbackGo2ActuatorNames()
{
    static const TArray<FString> Names = {
        TEXT("FR_hip"), TEXT("FR_thigh"), TEXT("FR_calf"),
        TEXT("FL_hip"), TEXT("FL_thigh"), TEXT("FL_calf"),
        TEXT("RR_hip"), TEXT("RR_thigh"), TEXT("RR_calf"),
        TEXT("RL_hip"), TEXT("RL_thigh"), TEXT("RL_calf")
    };
    return Names;
}
}

UMjGo2StandupController::UMjGo2StandupController()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = true;
}

void UMjGo2StandupController::BeginPlay()
{
    Super::BeginPlay();

    ResolveComponents();

    if (OwnerArticulation && bArmOnSimulationReset)
    {
        OwnerArticulation->OnSimulationReset.AddDynamic(this, &UMjGo2StandupController::ArmRestThenStand);
    }

    if (bAutoArmOnBeginPlay)
    {
        ArmRestThenStand();
    }
}

void UMjGo2StandupController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    if (OwnerArticulation)
    {
        OwnerArticulation->OnSimulationReset.RemoveDynamic(this, &UMjGo2StandupController::ArmRestThenStand);
    }

    Super::EndPlay(EndPlayReason);
}

void UMjGo2StandupController::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

    if (State == EMjGo2StandupState::Idle || State == EMjGo2StandupState::HoldingStand)
    {
        return;
    }

    if (!ResolveComponents() || !IsMujocoRunning())
    {
        return;
    }

    const float SimTime = GetCurrentSimTime();

    if (State == EMjGo2StandupState::WaitingForRest)
    {
        if (SimTime < RestStartSimTime)
        {
            RestStartSimTime = SimTime;
        }

        if (SimTime - RestStartSimTime >= RestDuration)
        {
            StartStand(SimTime);
        }
        return;
    }

    if (State == EMjGo2StandupState::StandingUp)
    {
        const float Alpha = FMath::Clamp((SimTime - StandStartSimTime) / FMath::Max(StandDuration, KINDA_SMALL_NUMBER), 0.0f, 1.0f);
        ApplyPose(Alpha);

        if (Alpha >= 1.0f)
        {
            FinishStand();
        }
    }
}

void UMjGo2StandupController::ArmRestThenStand()
{
    if (!ResolveComponents())
    {
        UE_LOG(LogMjGo2Standup, Warning, TEXT("Cannot arm stand-up: owner must be an AMjArticulation with an UMjPDController."));
        return;
    }

    if (bForceInternalControlSource)
    {
        OwnerArticulation->ControlSource = static_cast<uint8>(EControlSource::UI);
    }

    CacheActuatorNames();
    SetZeroGains();
    ApplyPose(0.0f);

    RestStartSimTime = GetCurrentSimTime();
    StandStartSimTime = 0.0f;
    bWarnedNoActuators = false;
    State = EMjGo2StandupState::WaitingForRest;

    UE_LOG(LogMjGo2Standup, Log, TEXT("Armed rest-then-stand for '%s' at MuJoCo time %.3f."),
        *OwnerArticulation->GetName(), RestStartSimTime);
}

void UMjGo2StandupController::ForceStandNow()
{
    if (!ResolveComponents())
    {
        UE_LOG(LogMjGo2Standup, Warning, TEXT("Cannot force stand: owner must be an AMjArticulation with an UMjPDController."));
        return;
    }

    StartStand(GetCurrentSimTime());
}

bool UMjGo2StandupController::ResolveComponents()
{
    if (!OwnerArticulation)
    {
        OwnerArticulation = Cast<AMjArticulation>(GetOwner());
    }

    if (!OwnerArticulation)
    {
        return false;
    }

    if (!PDController)
    {
        PDController = OwnerArticulation->FindComponentByClass<UMjPDController>();
    }

    return PDController != nullptr;
}

void UMjGo2StandupController::CacheActuatorNames()
{
    if (!OwnerArticulation)
    {
        return;
    }

    const TArray<FString> Names = OwnerArticulation->GetActuatorNames();
    if (Names.Num() > 0)
    {
        ActuatorNames = Names;
    }
}

float UMjGo2StandupController::GetCurrentSimTime() const
{
    if (const AAMjManager* Manager = AAMjManager::GetManager())
    {
        return Manager->GetSimTime();
    }
    return 0.0f;
}

bool UMjGo2StandupController::IsMujocoRunning() const
{
    if (const AAMjManager* Manager = AAMjManager::GetManager())
    {
        return Manager->IsRunning();
    }
    return false;
}

void UMjGo2StandupController::SetUniformGains(float Kp, float Kv, float TorqueLimit)
{
    if (!PDController)
    {
        return;
    }

    PDController->SetGains(MakeUniformArray(Kp), MakeUniformArray(Kv), MakeUniformArray(TorqueLimit));
}

void UMjGo2StandupController::SetZeroGains()
{
    SetUniformGains(0.0f, 0.0f, 0.0f);
}

void UMjGo2StandupController::StartStand(float SimTime)
{
    if (!ResolveComponents())
    {
        return;
    }

    ApplyPose(0.0f);
    SetUniformGains(LowKp, LowKv, LowTorqueLimit);
    StandStartSimTime = SimTime;
    State = EMjGo2StandupState::StandingUp;

    UE_LOG(LogMjGo2Standup, Log, TEXT("Starting Go2 stand-up ramp at MuJoCo time %.3f."), StandStartSimTime);
}

void UMjGo2StandupController::FinishStand()
{
    ApplyPose(1.0f);
    SetUniformGains(FinalKp, FinalKv, FinalTorqueLimit);
    State = EMjGo2StandupState::HoldingStand;

    UE_LOG(LogMjGo2Standup, Log, TEXT("Go2 stand-up complete."));
}

int32 UMjGo2StandupController::ApplyPose(float Alpha)
{
    if (!OwnerArticulation)
    {
        return 0;
    }

    CacheActuatorNames();

    int32 AppliedCount = 0;
    for (const FString& Name : ActuatorNames)
    {
        AppliedCount += ApplyPoseToActuator(Name, Alpha) ? 1 : 0;
    }

    if (AppliedCount == 0)
    {
        for (const FString& Name : GetFallbackGo2ActuatorNames())
        {
            AppliedCount += ApplyPoseToActuator(Name, Alpha) ? 1 : 0;
        }
    }

    if (AppliedCount == 0 && !bWarnedNoActuators)
    {
        bWarnedNoActuators = true;
        UE_LOG(LogMjGo2Standup, Warning,
            TEXT("No Go2 hip/thigh/calf actuators found yet. Will retry while the sequence is active."));
    }

    return AppliedCount;
}

bool UMjGo2StandupController::ApplyPoseToActuator(const FString& ActuatorName, float Alpha)
{
    if (!OwnerArticulation)
    {
        return false;
    }

    const float SmoothAlpha = FMath::InterpEaseInOut(0.0f, 1.0f, FMath::Clamp(Alpha, 0.0f, 1.0f), 2.0f);
    float Target = 0.0f;

    if (ActuatorName.EndsWith(TEXT("_hip")))
    {
        Target = FMath::Lerp(RestHip, StandHip, SmoothAlpha);
    }
    else if (ActuatorName.EndsWith(TEXT("_thigh")))
    {
        const bool bRearLeg = ActuatorName.StartsWith(TEXT("RR_")) || ActuatorName.StartsWith(TEXT("RL_"));
        Target = FMath::Lerp(RestThigh, bRearLeg ? StandRearThigh : StandThigh, SmoothAlpha);
    }
    else if (ActuatorName.EndsWith(TEXT("_calf")))
    {
        Target = FMath::Lerp(RestCalf, StandCalf, SmoothAlpha);
    }
    else
    {
        return false;
    }

    return OwnerArticulation->SetActuatorControl(ActuatorName, Target);
}

TArray<float> UMjGo2StandupController::MakeUniformArray(float Value) const
{
    int32 Count = 12;
    if (OwnerArticulation)
    {
        const int32 ActuatorCount = OwnerArticulation->GetActuators().Num();
        if (ActuatorCount > 0)
        {
            Count = ActuatorCount;
        }
    }

    TArray<float> Values;
    Values.Init(Value, Count);
    return Values;
}
