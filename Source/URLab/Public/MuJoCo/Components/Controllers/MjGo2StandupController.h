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
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "MjGo2StandupController.generated.h"

class AAMjManager;
class AMjArticulation;
class UMjPDController;

UENUM(BlueprintType)
enum class EMjGo2StandupState : uint8
{
    Idle UMETA(DisplayName = "Idle"),
    WaitingForRest UMETA(DisplayName = "Waiting For Rest"),
    StandingUp UMETA(DisplayName = "Standing Up"),
    HoldingStand UMETA(DisplayName = "Holding Stand")
};

/**
 * Rest, then smoothly stand a Unitree Go2 using MuJoCo simulation time.
 *
 * Add this component to a Go2 AMjArticulation actor that also has an
 * UMjPDController. It avoids Blueprint Delay because Delay advances with
 * Unreal time even while MuJoCo is paused.
 */
UCLASS(ClassGroup = (Custom), meta = (BlueprintSpawnableComponent), DisplayName = "MuJoCo Go2 Standup Controller")
class URLAB_API UMjGo2StandupController : public UActorComponent
{
    GENERATED_BODY()

public:
    UMjGo2StandupController();

    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;

    /** Arms the sequence: zero gains, wait RestDuration in MuJoCo time, then stand. */
    UFUNCTION(BlueprintCallable, Category = "MuJoCo|Go2 Standup")
    void ArmRestThenStand();

    /** Skips the rest wait and starts the stand-up ramp once MuJoCo is running. */
    UFUNCTION(BlueprintCallable, Category = "MuJoCo|Go2 Standup")
    void ForceStandNow();

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup")
    bool bAutoArmOnBeginPlay = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup")
    bool bArmOnSimulationReset = true;

    /** Sets AMjArticulation::ControlSource to UI so SetActuatorControl drives the PD targets. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup")
    bool bForceInternalControlSource = true;

    /** Passive rest time measured in MuJoCo simulation seconds. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup", meta = (ClampMin = "0.0"))
    float RestDuration = 1.0f;

    /** Stand-up ramp duration measured in MuJoCo simulation seconds. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup", meta = (ClampMin = "0.01"))
    float StandDuration = 3.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Pose")
    float RestHip = 0.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Pose")
    float RestThigh = 1.4f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Pose")
    float RestCalf = -2.4f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Pose")
    float StandHip = 0.0f;

    /** Genesis locomotion front-leg thigh target: FR/FL thigh. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Pose")
    float StandThigh = 0.8f;

    /** Genesis locomotion rear-leg thigh target: RR/RL thigh. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Pose")
    float StandRearThigh = 1.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Pose")
    float StandCalf = -1.5f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Gains", meta = (ClampMin = "0.0"))
    float LowKp = 20.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Gains", meta = (ClampMin = "0.0"))
    float LowKv = 1.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Gains", meta = (ClampMin = "0.0"))
    float LowTorqueLimit = 20.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Gains", meta = (ClampMin = "0.0"))
    float FinalKp = 60.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Gains", meta = (ClampMin = "0.0"))
    float FinalKv = 2.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Go2 Standup|Gains", meta = (ClampMin = "0.0"))
    float FinalTorqueLimit = 45.0f;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MuJoCo|Go2 Standup")
    EMjGo2StandupState State = EMjGo2StandupState::Idle;

private:
    UPROPERTY()
    AMjArticulation* OwnerArticulation = nullptr;

    UPROPERTY()
    UMjPDController* PDController = nullptr;

    TArray<FString> ActuatorNames;
    float RestStartSimTime = 0.0f;
    float StandStartSimTime = 0.0f;
    bool bWarnedNoActuators = false;

    bool ResolveComponents();
    void CacheActuatorNames();
    float GetCurrentSimTime() const;
    bool IsMujocoRunning() const;
    void SetUniformGains(float Kp, float Kv, float TorqueLimit);
    void SetZeroGains();
    void StartStand(float SimTime);
    void FinishStand();
    int32 ApplyPose(float Alpha);
    bool ApplyPoseToActuator(const FString& ActuatorName, float Alpha);
    TArray<float> MakeUniformArray(float Value) const;
};
