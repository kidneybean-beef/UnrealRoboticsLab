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
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "MuJoCo/Components/MjComponent.h"
#include "HAL/Runnable.h"
#include "HAL/ThreadSafeBool.h"
#include "Containers/Queue.h"
#include "MuJoCo/Components/Sensors/MjCameraTypes.h"
#include "MuJoCo/Utils/MjOrientationUtils.h"
#include <atomic>
#include "MjCamera.generated.h"

class FMjTextureReadback;
class FMjCameraSegRecoversFromEarlyEmptyPool;
class FMjCameraCaptureRateStatusAndSourceFps;
class FMjCameraAutoReadbackSlots;

/**
 * @class FCameraZmqWorker
 * @brief Background thread for publishing high-bandwidth camera frames via ZeroMQ.
 */
class URLAB_API FCameraZmqWorker : public FRunnable
{
public:
	FCameraZmqWorker(const FString& InEndpoint, const FString& InTopic, FIntPoint InRes);
	virtual ~FCameraZmqWorker();

	virtual bool Init() override;
	virtual uint32 Run() override;
	virtual void Stop() override;
	virtual void Exit() override;

	void PushFrame(const TArray<FColor>& FrameData);
	void PushFrame(const TArray<float>& FrameData);
	FString GetBoundEndpoint() const { return BoundEndpoint; }
	/** Updates the expected pixel dimensions after a late camera enable creates its RT. */
	void SetFrameResolution(FIntPoint InResolution);
	FIntPoint GetFrameResolution() const;

	/** Process-wide pause gate. Workers drain without sending while set,
	 *  to bound RT memory in Direct/Puppet mode. */
	static URLAB_API std::atomic<bool> bPublishersPaused;

private:
	FString RequestedEndpoint;
	FString BoundEndpoint;
	FString Topic;
	std::atomic<int32> FrameWidth{0};
	std::atomic<int32> FrameHeight{0};

	void* ZmqContext = nullptr;
	void* ZmqPublisher = nullptr;
	FEvent* WorkEvent = nullptr;

	FThreadSafeBool bStopThread;
	// Two queues -- one per pixel format. Real / seg cameras drive the
	// FColor queue, depth cameras drive the float queue. The Run() loop
	// drains both and ships whatever it finds. Per-camera CaptureMode
	// never changes after streaming starts, so only one queue is ever
	// active per worker instance.
	TQueue<TArray<FColor>, EQueueMode::Spsc> FrameQueue;
	TQueue<TArray<float>, EQueueMode::Spsc> FloatFrameQueue;
};

/**
 * @class UMjCamera
 * @brief Represents a MuJoCo <camera> element as an Unreal sensor component.
 *
 * Placed in the Sensors group because cameras are observation devices, not geometry.
 * The component is cheap by default: no render target or GPU cost is incurred until
 * SetStreamingEnabled(true) is called.
 *
 * Key design points:
 *  - No ExportTo / RegisterToSpec — camera is UE-side only, not fed back to MuJoCo.
 *  - SetStreamingEnabled() allocates the RT and calls IStreamingManager::AddViewInformation
 *    so textures load correctly even when the player pawn is far away.
 *  - RequestReadback() enqueues a non-blocking GPU→CPU copy; check IsReadbackReady()
 *    on a subsequent tick, then consume with ConsumePixels().
 */
UCLASS(ClassGroup = (Custom), meta = (BlueprintSpawnableComponent))
class URLAB_API UMjCamera : public UMjComponent
{
	GENERATED_BODY()

public:
	// --- CODEGEN_PROPERTIES_START ---
	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera|Spatial Pose", meta = (InlineEditConditionToggle))
	bool bOverride_Pos = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera|Spatial Pose", meta = (EditCondition = "false", EditConditionHides))
	FVector Pos = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera|Orientation", meta = (InlineEditConditionToggle))
	bool bOverride_Quat = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera|Orientation", meta = (EditCondition = "false", EditConditionHides))
	FQuat Quat = FQuat::Identity;

	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera", meta = (InlineEditConditionToggle))
	bool bOverride_fovy = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera", meta = (EditCondition = "bOverride_fovy", Units = "deg"))
	float fovy = 0.0f;

	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera", meta = (InlineEditConditionToggle))
	bool bOverride_ipd = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera", meta = (EditCondition = "bOverride_ipd", Units = "m"))
	float ipd = 0.0f;

	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera", meta = (InlineEditConditionToggle))
	bool bOverride_resolution = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera", meta = (EditCondition = "bOverride_resolution"))
	TArray<int32> resolution = {};

	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera", meta = (InlineEditConditionToggle))
	bool bOverride_output = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera", meta = (EditCondition = "bOverride_output"))
	float output = 0.0f;

	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera", meta = (InlineEditConditionToggle))
	bool bOverride_target = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera", meta = (EditCondition = "bOverride_target"))
	FString target = TEXT("");

	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera", meta = (InlineEditConditionToggle))
	bool bOverride_focal = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera", meta = (EditCondition = "bOverride_focal", MjUnit = "m"))
	TArray<float> focal = {};

	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera", meta = (InlineEditConditionToggle))
	bool bOverride_focalpixel = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera", meta = (EditCondition = "bOverride_focalpixel"))
	TArray<int32> focalpixel = {};

	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera", meta = (InlineEditConditionToggle))
	bool bOverride_principal = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera", meta = (EditCondition = "bOverride_principal", MjUnit = "m"))
	TArray<float> principal = {};

	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera", meta = (InlineEditConditionToggle))
	bool bOverride_principalpixel = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera", meta = (EditCondition = "bOverride_principalpixel"))
	TArray<int32> principalpixel = {};

	UPROPERTY(EditAnywhere, Category = "MuJoCo|Camera", meta = (InlineEditConditionToggle))
	bool bOverride_sensorsize = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera", meta = (EditCondition = "bOverride_sensorsize", MjUnit = "m"))
	TArray<float> sensorsize = {};
	// --- CODEGEN_PROPERTIES_END ---

	// Hand-declared because the UPROPERTY type is a URLab enum. Codegen
	// owns the XML "mode" attr <-> enum mapping + mjsCamera.mode write
	// via xml_enum_attrs in codegen_rules.json. Default = Fixed (camera
	// moves with its body's transform; matches MuJoCo's default).
	UPROPERTY(EditAnywhere, Category = "MuJoCo|MjCamera", meta = (InlineEditConditionToggle))
	bool bOverride_TrackingMode = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|MjCamera",
		meta = (EditCondition = "bOverride_TrackingMode",
			ToolTip = "MJCF tracking mode (separate from CaptureMode which is the URLab render-mode selector)."))
	EMjCameraTrackingMode TrackingMode = EMjCameraTrackingMode::Fixed;

	// Hand-declared because the UPROPERTY type is a URLab enum. Codegen
	// owns the XML "projection" attr <-> enum mapping + mjsCamera.proj
	// write via xml_enum_attrs in codegen_rules.json. Default =
	// Perspective (matches MuJoCo's mjPROJECTION_PERSPECTIVE).
	UPROPERTY(EditAnywhere, Category = "MuJoCo|MjCamera", meta = (InlineEditConditionToggle))
	bool bOverride_Projection = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|MjCamera",
		meta = (EditCondition = "bOverride_Projection"))
	EMjCameraProjection Projection = EMjCameraProjection::Perspective;

	UMjCamera();

	/** What this camera captures. Read at SetStreamingEnabled(true) time —
	 *  toggle streaming off/on after changing. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera")
	EMjCameraMode CaptureMode = EMjCameraMode::Real;

	/** @brief Near clip plane for Depth capture, centimetres. Values below this read as 0. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera",
		meta = (EditCondition = "CaptureMode == EMjCameraMode::Depth", ClampMin = "0.1"))
	float DepthNearCm = 10.0f;

	/** @brief Far clip plane for Depth capture, centimetres. Values beyond read as the maximum. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera",
		meta = (EditCondition = "CaptureMode == EMjCameraMode::Depth", ClampMin = "1.0"))
	float DepthFarCm = 10000.0f;

	// ---- Streaming ----

	/** @brief Boost factor passed to IStreamingManager::AddViewInformation.
	 *  Increase to force higher-quality texture mips near this camera. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera|Streaming")
	float StreamingBoost = 1.0f;

	/** @brief Maximum scene capture and GPU readback rate while streaming.
	 *  Set to 0 to capture every game tick. The actual rate may be lower
	 *  when the game or GPU cannot keep up. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera|Streaming",
		meta = (ClampMin = "0.0", UIMin = "0.0", UIMax = "120.0"))
	float CaptureRateHz = 30.0f;

	/** @brief Number of overlapping GPU readback slots.
	 *  Increase when captures are requested faster than GPU readbacks complete. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera|Streaming",
		meta = (ClampMin = "1", UIMin = "1", UIMax = "8"))
	int32 ReadbackPipelineCapacity = 5;

	/** @brief Conservatively adjusts readback slots per camera based on drops and pending queue depth. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera|Streaming")
	bool bAutoReadbackSlots = true;

	/** Whether this camera starts capturing when simulation begins. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera|Streaming")
	bool bStartEnabled = true;

	// ---- Capture Components ----

	/** @brief The underlying SceneCaptureComponent2D. Capture is disabled by default. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MuJoCo|Camera")
	USceneCaptureComponent2D* CaptureComponent;

	/** @brief The render target. Null until SetStreamingEnabled(true) is first called. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MuJoCo|Camera")
	UTextureRenderTarget2D* RenderTarget = nullptr;

	// ---- ZeroMQ Streaming ----

	/** @brief If true, the camera will automatically broadcast its frames over ZeroMQ when streaming is enabled. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera|Network")
	bool bEnableZmqBroadcast = false;

	/** @brief The ZMQ Endpoint for this specific camera (e.g., tcp://0.0.0.0:5558). Must be unique per camera. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera|Network")
	FString ZmqEndpoint = TEXT("tcp://0.0.0.0:5558");

	// ---- Shared-memory streaming ----

	/** @brief If true, the camera also writes each frame into a per-camera
	 *  SHM region (`<Saved>/URLabShm/<session>/cam_<owner>_<name>.shm`). The
	 *  ZMQ broadcast is unaffected -- both transports can run in parallel. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MuJoCo|Camera|Network")
	bool bEnableShmBroadcast = false;

	// ---- Public API ----

	/**
	 * @brief Allocates the render target and begins streaming / scene capture.
	 *        Call with bEnable=false to stop rendering and free the capture budget.
	 */
	UFUNCTION(BlueprintCallable, Category = "MuJoCo|Camera")
	void SetStreamingEnabled(bool bEnable);

	/** Master runtime switch. Disabling releases rendering and readback resources. */
	UFUNCTION(BlueprintCallable, Category = "MuJoCo|Camera")
	void SetCameraEnabled(bool bEnable);

	UFUNCTION(BlueprintPure, Category = "MuJoCo|Camera")
	bool IsCameraEnabled() const { return bCameraEnabled; }

	/** Runtime update for the camera capture/readback rate limit. */
	UFUNCTION(BlueprintCallable, Category = "MuJoCo|Camera")
	void SetCaptureRateHz(float NewCaptureRateHz);

	/** Runtime update for the number of overlapping GPU readback slots. */
	UFUNCTION(BlueprintCallable, Category = "MuJoCo|Camera")
	void SetReadbackPipelineCapacity(int32 NewCapacity);

	/** Runtime switch for conservative per-camera readback slot tuning. */
	UFUNCTION(BlueprintCallable, Category = "MuJoCo|Camera")
	void SetAutoReadbackSlotsEnabled(bool bEnable);

	UFUNCTION(BlueprintPure, Category = "MuJoCo|Camera")
	bool IsAutoReadbackSlotsEnabled() const { return bAutoReadbackSlots; }

	/** Completed GPU readback rate. This is the source FPS available to ZMQ/SHM/web clients. */
	UFUNCTION(BlueprintPure, Category = "MuJoCo|Camera")
	float GetActualSourceFps() const { return ActualSourceFps; }

	/** Rate at which this camera asks SceneCapture to render. */
	UFUNCTION(BlueprintPure, Category = "MuJoCo|Camera")
	float GetActualCaptureRequestFps() const { return CaptureRequestFpsCounter.Rate; }

	/** Rate at which GPU readback requests are accepted into the staging pipeline. */
	UFUNCTION(BlueprintPure, Category = "MuJoCo|Camera")
	float GetActualReadbackAcceptedFps() const { return ReadbackAcceptedFpsCounter.Rate; }

	/** Rate at which GPU readback requests are skipped because the staging pipeline is full. */
	UFUNCTION(BlueprintPure, Category = "MuJoCo|Camera")
	float GetActualReadbackDroppedFps() const { return ReadbackDroppedFpsCounter.Rate; }

	/** Number of currently pending GPU readbacks. */
	UFUNCTION(BlueprintPure, Category = "MuJoCo|Camera")
	int32 GetPendingReadbackCount() const { return PendingReadbacks.Num(); }

	/** Maximum number of concurrent GPU readbacks allowed for this camera. */
	UFUNCTION(BlueprintPure, Category = "MuJoCo|Camera")
	int32 GetReadbackPipelineCapacity() const { return ReadbackPipelineCapacity; }

	/** Whether a ZMQ publisher worker is currently bound for this camera. */
	UFUNCTION(BlueprintPure, Category = "MuJoCo|Camera")
	bool IsZmqBroadcastActive() const { return bEnableZmqBroadcast && ZmqWorker != nullptr; }

	/** Whether a shared-memory writer is currently open for this camera. */
	UFUNCTION(BlueprintPure, Category = "MuJoCo|Camera")
	bool IsShmBroadcastActive() const { return bEnableShmBroadcast && ShmWriter != nullptr; }

	/** Human-readable runtime status used by the simulate panel. */
	UFUNCTION(BlueprintPure, Category = "MuJoCo|Camera")
	FString GetRuntimeStatusText(bool bIncludeDebugMetrics = false) const;

	/** @brief Configures network publisher transports without changing the
	 *  camera master switch. */
	void SetBroadcastEnabled(bool bEnableZmq, bool bEnableShm);

	/** @brief Returns true once capture resources are active. */
	bool IsStreamingActive() const { return bStreamingEnabled; }

	/**
	 * @brief Returns the live render-target dimensions when available, then the
	 *        active ZMQ payload dimensions, then the authored MJCF resolution.
	 */
	FIntPoint GetRuntimeResolution() const;

	/**
	 * @brief Enqueues a non-blocking asynchronous GPU→CPU pixel readback.
	 *        No-op if streaming is not enabled or all pipeline slots are occupied.
	 */
	UFUNCTION(BlueprintCallable, Category = "MuJoCo|Camera")
	void RequestReadback();

	/**
	 * @brief Returns true when the GPU→CPU copy started by RequestReadback() is complete.
	 */
	UFUNCTION(BlueprintCallable, Category = "MuJoCo|Camera")
	bool IsReadbackReady() const;

	/**
	 * @brief Consumes and returns the pixel array from the last completed readback.
	 *        Returns an empty array if not ready. Clears the pending state.
	 */
	UFUNCTION(BlueprintCallable, Category = "MuJoCo|Camera")
	TArray<FColor> ConsumePixels();

	/** Depth-mode counterpart to ConsumePixels. Returns single-channel
	 *  float32 pixels in row-major (h, w) order. Empty if Depth readback
	 *  isn't ready or the camera isn't in Depth mode. */
	TArray<float> ConsumeFloatPixels();

	/** Copies the latest completed depth frame without consuming the bridge-facing
	 *  frame. Returns false when no newer frame is available. */
	bool CopyLatestFloatPixels(TArray<float>& OutPixels, uint64& InOutSequence);

	/**
	 * @brief Returns the ZMQ endpoint actually bound (may differ from ZmqEndpoint if auto-incremented).
	 */
	UFUNCTION(BlueprintCallable, Category = "MuJoCo|Camera")
	FString GetActualZmqEndpoint() const;

	/**
	 * @brief Returns the bound camera component pointer (for UI wiring).
	 */
	UFUNCTION(BlueprintCallable, Category = "MuJoCo|Camera")
	UMjCamera* GetSelf() { return this; }

	/**
	 * @brief Exports camera properties to a MuJoCo spec camera structure.
	 * @param cam Pointer to the target mjsCamera structure.
	 * @param def Optional default structure (unused, kept for API consistency).
	 */
	void ExportTo(mjsCamera* Element, mjsDefault* def = nullptr);

	/**
	 * @brief Imports properties from a MuJoCo XML <camera> node.
	 *        Reads: name, fovy, pos, quat, euler, xyaxes, zaxis,
	 *               width/height (MuJoCo 3.x resolution hints).
	 */
	void ImportFromXml(const class FXmlNode* Node, const struct FMjCompilerSettings& CompilerSettings);

protected:
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType,
		FActorComponentTickFunction* ThisTickFunction) override;
	virtual void OnRegister() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

private:
	friend class FMjCameraSegRecoversFromEarlyEmptyPool;
	friend class FMjCameraCaptureRateStatusAndSourceFps;
	friend class FMjCameraAutoReadbackSlots;
	friend class FMjCameraUsesSpatialPostProcessVolumes;

	struct FCameraRateCounter
	{
		double WindowStartSeconds = 0.0;
		double LastEventSeconds = 0.0;
		int32 WindowFrames = 0;
		float Rate = 0.0f;
	};

	// ---- Internal helpers ----
	bool SetupRenderTarget();
	void ApplyCaptureProjection(bool bResetTemporalHistory);
	void RegisterWithStreamingManager();
	void PollReadbackCompletion(double NowSeconds);
	void RecordCaptureRequestMetric(double NowSeconds);
	void RecordReadbackAcceptedMetric();
	void RecordReadbackAcceptedMetric(double NowSeconds);
	void RecordReadbackDroppedMetric();
	void RecordReadbackDroppedMetric(double NowSeconds);
	void RecordMetricFrame(FCameraRateCounter& Counter, double NowSeconds);
	void RefreshMetricTimeout(FCameraRateCounter& Counter, double NowSeconds);
	void ResetMetricCounter(FCameraRateCounter& Counter);
	void RefreshDebugMetricTimeouts(double NowSeconds);
	void ResetDebugMetricCounters();
	void UpdateAutoReadbackSlots(double NowSeconds);
	void ResetAutoReadbackSlotTuning();
	void RecordCompletedSourceFrame(double NowSeconds);
	void RefreshSourceFpsTimeout(double NowSeconds);
	void ResetSourceFpsCounter();
	void CancelPendingReadbacks();
	void DrainPendingReadbacks();
	void EnsureBroadcastWorkers();
	void StopBroadcastWorkers(bool bStopZmq, bool bStopShm);
	void RefreshSegmentationPool();
	void TryRefreshPendingSegmentationPool();

	/** Refresh HiddenComponents from live seg pools so a late-starting seg
	 *  camera doesn't contaminate an already-streaming RGB/Depth capture. */
	void RefreshHiddenComponentsFromSegPools();

	// ---- Readback state ----
	// PendingReadbacks owns stable records while their GPU staging copies
	// are active. Completed frames move into the latest-frame Ready* buffers.
	FCriticalSection FrameLock;
	TOptional<TArray<FColor>> ReadyPixels;
	TOptional<TArray<float>> ReadyFloatPixels;
	TArray<float> LatestFloatPixels;
	uint64 FloatFrameSequence = 0;
	bool bReadbackComplete = false;
	TArray<FMjTextureReadback*> PendingReadbacks;

	// ---- Streaming state ----
	bool bStreamingEnabled = false;
	bool bCameraEnabled = false;
	bool bSegPoolRefreshPending = false;
	float CaptureAccumulatorSeconds = 0.0f;
	FCameraRateCounter CaptureRequestFpsCounter;
	FCameraRateCounter ReadbackAcceptedFpsCounter;
	FCameraRateCounter ReadbackDroppedFpsCounter;
	double AutoReadbackLastTuneSeconds = 0.0;
	double AutoReadbackStableSeconds = 0.0;
	int32 AutoReadbackDropEvents = 0;
	int32 AutoReadbackBaselineCapacity = 5;
	double SourceFpsWindowStartSeconds = 0.0;
	double LastSourceFrameSeconds = 0.0;
	int32 SourceFpsWindowFrames = 0;
	float ActualSourceFps = 0.0f;

	// ---- ZMQ Worker ----
	FCameraZmqWorker* ZmqWorker = nullptr;
	FRunnableThread* WorkerThread = nullptr;

	// ---- SHM Writer ----
	// Forward-declared to keep the header light; full type pulled in by the cpp.
	class FCameraShmWriter* ShmWriter = nullptr;
};
