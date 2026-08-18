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

#include "MuJoCo/Components/Sensors/MjCamera.h"
#include "MuJoCo/Components/Sensors/CameraShmWriter.h"
#include "MuJoCo/Core/AMjManager.h"
#include "MuJoCo/Core/MjDebugVisualizer.h"
#include "MuJoCo/Core/MjPhysicsEngine.h"
#include "Transport/NetworkManager.h"
#include "Transport/ShmPublishTransport.h" // ResolveSessionDir
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Engine/RendererSettings.h"
#include "EngineUtils.h"
#include "MuJoCo/Utils/MjUtils.h"
#include "MuJoCo/Utils/MjXmlUtils.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/Engine.h"
#include "ContentStreaming.h"
#include "XmlNode.h"
#include "RHICommandList.h"
#include "RHIGPUReadback.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderTargetPool.h"
#include "RenderingThread.h"
#include "Utils/URLabLogging.h"
#include "MuJoCo/Core/MjArticulation.h"
#include "MuJoCo/Utils/MjOrientationUtils.h"
#include "zmq.h"

static TAutoConsoleVariable<int32> CVarURLabCameraGpuReadback(
	TEXT("urlab.Camera.GPUReadback"),
	1,
	TEXT("Controls URLab camera GPU-to-CPU readback without disabling scene capture.\n")
	TEXT(" 0: Disable readback (diagnostic; previews still render, external frames stop)\n")
	TEXT(" 1: Enable readback (default)"),
	ECVF_Default);

namespace
{
constexpr int32 MinReadbackPipelineCapacity = 1;
constexpr int32 MaxReadbackPipelineCapacity = 8;
constexpr double AutoReadbackTuneIntervalSeconds = 2.0;
constexpr double AutoReadbackShrinkStableSeconds = 10.0;
constexpr float DefaultVerticalFovDegrees = 45.0f;
constexpr float MinPerspectiveFovDegrees = 0.01f;
constexpr float MaxPerspectiveFovDegrees = 179.0f;

bool TryGetConfiguredResolution(const TArray<int32>& Resolution, FIntPoint& OutResolution)
{
	if (Resolution.Num() < 2 || Resolution[0] <= 0 || Resolution[1] <= 0)
	{
		return false;
	}
	OutResolution = FIntPoint(Resolution[0], Resolution[1]);
	return true;
}

float SanitizeVerticalFov(float VerticalFovDegrees)
{
	if (!FMath::IsFinite(VerticalFovDegrees) || VerticalFovDegrees <= 0.0f)
	{
		return DefaultVerticalFovDegrees;
	}
	return FMath::Clamp(
		VerticalFovDegrees,
		MinPerspectiveFovDegrees,
		MaxPerspectiveFovDegrees);
}

float VerticalToHorizontalFov(float VerticalFovDegrees, FIntPoint Resolution)
{
	const float SafeVerticalFov = SanitizeVerticalFov(VerticalFovDegrees);
	const float AspectRatio = static_cast<float>(Resolution.X)
		/ static_cast<float>(Resolution.Y);
	const float HalfVerticalRadians = FMath::DegreesToRadians(SafeVerticalFov) * 0.5f;
	const float HorizontalRadians = 2.0f * FMath::Atan(
		FMath::Tan(HalfVerticalRadians) * AspectRatio);
	return FMath::Clamp(
		FMath::RadiansToDegrees(HorizontalRadians),
		MinPerspectiveFovDegrees,
		MaxPerspectiveFovDegrees);
}

} // namespace

/**
 * Asynchronous raw GPU readback for BGRA8 and float32 camera targets.
 *
 * FRHIGPUTextureReadback keeps copies in GPU staging resources until they are
 * ready, avoiding the render-thread serialization imposed by ReadSurfaceData.
 */
class FMjTextureReadback
{
public:
	explicit FMjTextureReadback(bool bInFloatPixels)
		: bFloatPixels(bInFloatPixels)
	{
	}

	~FMjTextureReadback()
	{
		check(IsInRenderingThread());
	}

	void Start(FTextureRHIRef SourceTexture, FIntPoint InSize)
	{
		check(IsInGameThread());
		check(!bStartedOnRenderThread);
		Size = InSize;

		FMjTextureReadback* Readback = this;
		PendingRenderCommands++;
		ENQUEUE_RENDER_COMMAND(MjTextureReadbackStart)(
			[Readback, SourceTexture = MoveTemp(SourceTexture)](
				FRHICommandListImmediate& RHICmdList) mutable {
				Readback->GpuReadback =
					MakeUnique<FRHIGPUTextureReadback>(TEXT("MjCameraTextureReadback"));

				FRDGBuilder GraphBuilder(
					RHICmdList,
					RDG_EVENT_NAME("URLabCameraReadback"));
				FRDGTextureRef SourceTextureRef =
					GraphBuilder.RegisterExternalTexture(
						CreateRenderTarget(
							SourceTexture,
							TEXT("URLabCameraReadbackSource")));
				AddEnqueueCopyPass(
					GraphBuilder,
					Readback->GpuReadback.Get(),
					SourceTextureRef,
					FResolveRect(0, 0, Readback->Size.X, Readback->Size.Y));

				// SceneCapture and Slate both consume this texture as an SRV.
				// Match SceneCaptureRendering.cpp, which returns capture
				// outputs to SRVMask after rendering.
				GraphBuilder.SetTextureAccessFinal(
					SourceTextureRef,
					ERHIAccess::SRVMask);
				GraphBuilder.Execute();

				Readback->bStartedOnRenderThread = true;
				Readback->PendingRenderCommands--;
			});
	}

	bool CheckAndUpdate()
	{
		check(IsInGameThread());
		if (bFinishedOnRenderThread)
		{
			return true;
		}
		if (bFinishQueued)
		{
			return false;
		}

		// FRHIGPUMemoryReadback::IsReady is designed for asynchronous polling
		// (Pixel Capture also calls it off the render thread). Poll the atomic
		// fence state directly instead of enqueueing one render command per
		// pending slot on every camera tick.
		if (!bStartedOnRenderThread || !GpuReadback || !GpuReadback->IsReady())
		{
			return false;
		}

		if (bFinishQueued.exchange(true))
		{
			return false;
		}

		FMjTextureReadback* Readback = this;
		PendingRenderCommands++;
		ENQUEUE_RENDER_COMMAND(MjTextureReadbackFinish)(
			[Readback](FRHICommandListImmediate& RHICmdList) {
				if (!Readback->bFinishedOnRenderThread)
				{
					Readback->Finish_RenderThread();
				}
				Readback->PendingRenderCommands--;
			});
		return false;
	}

	TArray<FColor> TakeColorResults()
	{
		check(IsInGameThread());
		check(bFinishedOnRenderThread);
		check(!bFloatPixels);
		return MoveTemp(ColorResults);
	}

	TArray<float> TakeFloatResults()
	{
		check(IsInGameThread());
		check(bFinishedOnRenderThread);
		check(bFloatPixels);
		return MoveTemp(FloatResults);
	}

	bool HasFloatPixels() const
	{
		return bFloatPixels;
	}

	void QueueDeletion()
	{
		check(IsInGameThread());
		check(bFinishedOnRenderThread);
		QueueDeletion_RenderThread();
	}

	void Cancel()
	{
		check(IsInGameThread());
		bCancelled = true;
	}

	bool IsCancelled() const
	{
		return bCancelled;
	}

	void ForceFinishAndSelfDestruct()
	{
		check(IsInGameThread());
		bCancelled = true;
		FMjTextureReadback* Readback = this;
		PendingRenderCommands++;
		ENQUEUE_RENDER_COMMAND(MjTextureReadbackForceFinish)(
			[Readback](FRHICommandListImmediate& RHICmdList) {
				check(Readback->PendingRenderCommands == 1);
				if (Readback->bStartedOnRenderThread
					&& !Readback->bFinishedOnRenderThread)
				{
					Readback->Finish_RenderThread();
				}
				delete Readback;
			});
	}

private:
	void Finish_RenderThread()
	{
		check(IsInRenderingThread());
		check(GpuReadback);

		int32 RowPitchInPixels = 0;
		int32 BufferHeight = 0;
		const void* SourceData =
			GpuReadback->Lock(RowPitchInPixels, &BufferHeight);
		check(SourceData);
		check(RowPitchInPixels >= Size.X);
		check(BufferHeight >= Size.Y);

		if (!bCancelled)
		{
			if (bFloatPixels)
			{
				FloatResults.SetNumUninitialized(Size.X * Size.Y);
				const float* Source = static_cast<const float*>(SourceData);
				float* Destination = FloatResults.GetData();
				for (int32 Y = 0; Y < Size.Y; ++Y)
				{
					FMemory::Memcpy(
						Destination + Y * Size.X,
						Source + Y * RowPitchInPixels,
						Size.X * sizeof(float));
				}
			}
			else
			{
				ColorResults.SetNumUninitialized(Size.X * Size.Y);
				const FColor* Source = static_cast<const FColor*>(SourceData);
				FColor* Destination = ColorResults.GetData();
				for (int32 Y = 0; Y < Size.Y; ++Y)
				{
					FMemory::Memcpy(
						Destination + Y * Size.X,
						Source + Y * RowPitchInPixels,
						Size.X * sizeof(FColor));
				}
			}
		}

		GpuReadback->Unlock();
		GpuReadback.Reset();
		bFinishedOnRenderThread = true;
	}

	void QueueDeletion_RenderThread()
	{
		FMjTextureReadback* Readback = this;
		PendingRenderCommands++;
		ENQUEUE_RENDER_COMMAND(MjTextureReadbackDelete)(
			[Readback](FRHICommandListImmediate& RHICmdList) {
				check(Readback->PendingRenderCommands == 1);
				delete Readback;
			});
	}

	std::atomic_int PendingRenderCommands{0};
	std::atomic_bool bCancelled{false};
	std::atomic_bool bStartedOnRenderThread{false};
	std::atomic_bool bFinishedOnRenderThread{false};
	std::atomic_bool bFinishQueued{false};
	const bool bFloatPixels;
	TUniquePtr<FRHIGPUTextureReadback> GpuReadback;
	FIntPoint Size = FIntPoint::ZeroValue;
	TArray<FColor> ColorResults;
	TArray<float> FloatResults;
};

// ---------------------------------------------------------------------------
// FCameraZmqWorker
// ---------------------------------------------------------------------------

std::atomic<bool> FCameraZmqWorker::bPublishersPaused{false};

FCameraZmqWorker::FCameraZmqWorker(const FString& InEndpoint, const FString& InTopic, FIntPoint InRes)
	: RequestedEndpoint(InEndpoint), Topic(InTopic),
	  FrameWidth(InRes.X), FrameHeight(InRes.Y), bStopThread(false)
{
	BoundEndpoint = RequestedEndpoint;
	WorkEvent = FPlatformProcess::GetSynchEventFromPool(/*bIsManualReset=*/false);
}

FCameraZmqWorker::~FCameraZmqWorker()
{
	Stop();
	if (WorkEvent)
	{
		FPlatformProcess::ReturnSynchEventToPool(WorkEvent);
		WorkEvent = nullptr;
	}
}

void FCameraZmqWorker::SetFrameResolution(FIntPoint InResolution)
{
	if (InResolution.X <= 0 || InResolution.Y <= 0)
	{
		return;
	}

	FrameWidth.store(InResolution.X, std::memory_order_release);
	FrameHeight.store(InResolution.Y, std::memory_order_release);
	if (WorkEvent)
	{
		WorkEvent->Trigger();
	}
}

FIntPoint FCameraZmqWorker::GetFrameResolution() const
{
	return FIntPoint(
		FrameWidth.load(std::memory_order_acquire),
		FrameHeight.load(std::memory_order_acquire));
}

bool FCameraZmqWorker::Init()
{
	ZmqContext = zmq_ctx_new();
	ZmqPublisher = zmq_socket(ZmqContext, ZMQ_PUB);

	// Optimize for High Bandwidth (large HWM)
	int hwm = 10;
	zmq_setsockopt(ZmqPublisher, ZMQ_SNDHWM, &hwm, sizeof(hwm));

	// Simple port increment logic if port is busy
	FString TryEndpoint = RequestedEndpoint;
	int32 Port = 5558;
	FString BaseAddr = TEXT("tcp://0.0.0.0:");

	// Extract port from requested if it's not the default format
	if (RequestedEndpoint.Contains(TEXT(":")))
	{
		FString Left, Right;
		RequestedEndpoint.Split(TEXT(":"), &Left, &Right, ESearchCase::IgnoreCase, ESearchDir::FromEnd);
		if (Right.IsNumeric())
		{
			Port = FCString::Atoi(*Right);
			BaseAddr = Left + TEXT(":");
		}
	}

	auto IsReservedURLabPort = [](int32 CandidatePort) {
		return CandidatePort == 5555
			|| CandidatePort == 5556
			|| CandidatePort == 5557
			|| CandidatePort == 5559;
	};

	int rc = -1;
	int32 CandidatePort = Port;
	for (int32 Attempt = 0; Attempt < 10;)
	{
		if (IsReservedURLabPort(CandidatePort))
		{
			++CandidatePort;
			continue;
		}

		TryEndpoint = FString::Printf(TEXT("%s%d"), *BaseAddr, CandidatePort);
		++CandidatePort;
		++Attempt;
		rc = zmq_bind(ZmqPublisher, TCHAR_TO_UTF8(*TryEndpoint));
		if (rc == 0)
		{
			BoundEndpoint = TryEndpoint;
			break;
		}
	}

	if (rc != 0)
	{
		UE_LOG(LogURLabNet, Error, TEXT("CameraZmqWorker Failed to bind ZMQ after 10 retries. Starting at %s"), *RequestedEndpoint);
		return false;
	}

	UE_LOG(LogURLabNet, Log, TEXT("CameraZmqWorker Bound at %s [Topic: %s]"), *BoundEndpoint, *Topic);
	return true;
}

uint32 FCameraZmqWorker::Run()
{
	auto SendBinary = [this](const void* Data, size_t Size) {
		if (bPublishersPaused.load(std::memory_order_acquire))
			return;
		const FString TopicSpace = Topic + TEXT(" ");
		const FTCHARToUTF8 TopicUtf8(*TopicSpace);
		zmq_send(ZmqPublisher, TopicUtf8.Get(), TopicUtf8.Length(), ZMQ_SNDMORE);
		zmq_send(ZmqPublisher, Data, Size, 0);
	};

	while (!bStopThread)
	{
		const FIntPoint FrameResolution = GetFrameResolution();
		const int64 ExpectedPixels = static_cast<int64>(FrameResolution.X)
			* static_cast<int64>(FrameResolution.Y);
		bool bSent = false;

		TArray<FColor> ColorFrame;
		if (FrameQueue.Dequeue(ColorFrame))
		{
			if (ExpectedPixels > 0 && ColorFrame.Num() == ExpectedPixels)
			{
				SendBinary(ColorFrame.GetData(), ColorFrame.Num() * sizeof(FColor));
			}
			bSent = true;
		}

		TArray<float> FloatFrame;
		if (FloatFrameQueue.Dequeue(FloatFrame))
		{
			if (ExpectedPixels > 0 && FloatFrame.Num() == ExpectedPixels)
			{
				SendBinary(FloatFrame.GetData(), FloatFrame.Num() * sizeof(float));
			}
			bSent = true;
		}

		if (!bSent)
		{
			WorkEvent->Wait();
		}
	}
	return 0;
}

void FCameraZmqWorker::Stop()
{
	bStopThread = true;
	if (WorkEvent)
	{
		WorkEvent->Trigger();
	}
}

void FCameraZmqWorker::Exit()
{
	if (ZmqPublisher)
	{
		zmq_close(ZmqPublisher);
		ZmqPublisher = nullptr;
	}
	if (ZmqContext)
	{
		zmq_ctx_term(ZmqContext);
		ZmqContext = nullptr;
	}
}

void FCameraZmqWorker::PushFrame(const TArray<FColor>& FrameData)
{
	// ZMQ HWM on the socket handles network-side backpressure if the
	// queue grows. TQueue lacks a cheap Count(), so don't try to drop
	// here.
	FrameQueue.Enqueue(FrameData);
	WorkEvent->Trigger();
}

void FCameraZmqWorker::PushFrame(const TArray<float>& FrameData)
{
	FloatFrameQueue.Enqueue(FrameData);
	WorkEvent->Trigger();
}

// ---------------------------------------------------------------------------
// UMjCamera
// ---------------------------------------------------------------------------

namespace
{
bool IsSegMode(EMjCameraMode mode)
{
	return mode == EMjCameraMode::SemanticSegmentation
		|| mode == EMjCameraMode::InstanceSegmentation;
}

UMjDebugVisualizer* FindDebugVisualizer(UWorld* FallbackWorld = nullptr)
{
	if (AAMjManager* Manager = AAMjManager::GetManager())
	{
		return Manager->DebugVisualizer;
	}
	// Test/editor worlds don't dispatch BeginPlay, so the singleton may be unset.
	if (FallbackWorld)
	{
		for (TActorIterator<AAMjManager> It(FallbackWorld); It; ++It)
		{
			if (AAMjManager* Manager = *It)
			{
				return Manager->DebugVisualizer;
			}
		}
	}
	return nullptr;
}

void RestoreProjectLightingForRealCapture(USceneCaptureComponent2D* CaptureComponent)
{
	if (!CaptureComponent)
	{
		return;
	}

	const URendererSettings* RendererSettings = GetDefault<URendererSettings>();
	if (!RendererSettings)
	{
		return;
	}

	FPostProcessSettings& Settings = CaptureComponent->PostProcessSettings;
	if (!Settings.bOverride_DynamicGlobalIlluminationMethod)
	{
		Settings.bOverride_DynamicGlobalIlluminationMethod = true;
		Settings.DynamicGlobalIlluminationMethod =
			RendererSettings->DynamicGlobalIllumination;
	}
	if (!Settings.bOverride_ReflectionMethod)
	{
		Settings.bOverride_ReflectionMethod = true;
		Settings.ReflectionMethod = RendererSettings->Reflections;
	}

	const bool bUsesLumen =
		Settings.DynamicGlobalIlluminationMethod
			== EDynamicGlobalIlluminationMethod::Lumen
		|| Settings.ReflectionMethod == EReflectionMethod::Lumen;
	if (bUsesLumen && !Settings.bOverride_LumenSurfaceCacheResolution)
	{
		Settings.bOverride_LumenSurfaceCacheResolution = true;
		Settings.LumenSurfaceCacheResolution = 1.0f;
	}
}
} // namespace

UMjCamera::UMjCamera()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;

	// Default resolution: codegen emits resolution as TArray<int32>{} (empty); seed [w,h].
	resolution = {640, 480};

	// Create the scene capture sub-component
	CaptureComponent = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("SceneCapture"));
	if (CaptureComponent)
	{
		CaptureComponent->SetupAttachment(this);
		CaptureComponent->SetRelativeScale3D(FVector(0.15f));

		// MuJoCo cameras look down -Z (forward), +Y (up).
		// Unreal cameras look down +X (forward), +Z (up).
		// MjToUERotation negates X/Z quat components (handedness flip),
		// which mirrors the Y axis — so "up" becomes -Y after conversion.
		const FVector MjForward = FVector(0.0f, 0.0f, -1.0f);
		const FVector MjUp = FVector(0.0f, -1.0f, 0.0f);
		const FRotator CorrectionRot = FRotationMatrix::MakeFromXZ(MjForward, MjUp).Rotator();
		CaptureComponent->SetRelativeRotation(CorrectionRot);

		// Start dormant — no capture cost until explicitly enabled
		CaptureComponent->bCaptureEveryFrame = false;
		CaptureComponent->bCaptureOnMovement = false;
		CaptureComponent->bAlwaysPersistRenderingState = true;
		CaptureComponent->MaxViewDistanceOverride = -1.0f;

		// SceneCaptureRendering blends world post-process volumes at this camera's
		// location. Component settings are reserved for URLab's explicit sensor
		// overrides, such as restoring project GI for Real cameras.
		CaptureComponent->PostProcessBlendWeight = 1.0f;
		CaptureComponent->bUseRayTracingIfEnabled = false;
		CaptureComponent->ShowFlags.SetMotionBlur(false);

		CaptureComponent->bHiddenInGame = true;
	}
}

void UMjCamera::OnRegister()
{
	Super::OnRegister();
	ApplyCaptureProjection(/*bResetTemporalHistory=*/false);
}

void UMjCamera::BeginPlay()
{
	Super::BeginPlay();

	if (AAMjManager* Manager = AAMjManager::GetManager())
	{
		if (Manager->NetworkManager)
			Manager->NetworkManager->RegisterCamera(this);
	}

	SetCameraEnabled(bStartEnabled);

	// Bind configured transports even when capture starts disabled. External
	// subscribers can then keep one stable endpoint across runtime toggles.
	EnsureBroadcastWorkers();
}

void UMjCamera::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (AAMjManager* Manager = AAMjManager::GetManager())
	{
		if (Manager->NetworkManager)
			Manager->NetworkManager->UnregisterCamera(this);
	}

	SetCameraEnabled(false);
	DrainPendingReadbacks();
	SetBroadcastEnabled(false, false);
	Super::EndPlay(EndPlayReason);
}

#if WITH_EDITOR
void UMjCamera::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);

	const FName PropertyName = PropertyChangedEvent.GetPropertyName();
	const FName MemberPropertyName = PropertyChangedEvent.GetMemberPropertyName();
	if (PropertyName == GET_MEMBER_NAME_CHECKED(UMjCamera, fovy)
		|| MemberPropertyName == GET_MEMBER_NAME_CHECKED(UMjCamera, fovy)
		|| PropertyName == GET_MEMBER_NAME_CHECKED(UMjCamera, resolution)
		|| MemberPropertyName == GET_MEMBER_NAME_CHECKED(UMjCamera, resolution))
	{
		ApplyCaptureProjection(/*bResetTemporalHistory=*/true);
	}
}
#endif

void UMjCamera::TickComponent(float DeltaTime, ELevelTick TickType,
	FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	const double NowSeconds = FPlatformTime::Seconds();
	PollReadbackCompletion(NowSeconds);
	RefreshSourceFpsTimeout(NowSeconds);
	RefreshDebugMetricTimeouts(NowSeconds);
	UpdateAutoReadbackSlots(NowSeconds);

	if (bStreamingEnabled && CaptureComponent && CaptureComponent->TextureTarget)
	{
		TryRefreshPendingSegmentationPool();

		// Register this viewpoint with the streaming manager every tick
		// (IStreamingManager uses timeout-based decay).
		RegisterWithStreamingManager();

		const bool bUncappedCaptureRate = CaptureRateHz <= 0.0f;
		const float CaptureInterval = bUncappedCaptureRate
										  ? 0.0f
										  : 1.0f / CaptureRateHz;
		CaptureAccumulatorSeconds += FMath::Max(DeltaTime, 0.0f);
		if (bUncappedCaptureRate || CaptureAccumulatorSeconds >= CaptureInterval)
		{
			// Preserve only the fractional remainder and issue at most one
			// capture per tick. RequestReadback drops the CPU copy when all
			// staging slots are occupied; rendering itself never waits.
			CaptureAccumulatorSeconds = bUncappedCaptureRate
											? 0.0f
											: FMath::Fmod(CaptureAccumulatorSeconds, CaptureInterval);

			// Non-seg cameras re-sync their hidden components at capture time so
			// late-starting segmentation cameras do not leak into RGB or depth.
			if (!IsSegMode(CaptureMode))
			{
				RefreshHiddenComponentsFromSegPools();
			}

			CaptureComponent->CaptureScene();
			RecordCaptureRequestMetric(NowSeconds);
			RequestReadback();
		}
	}
}

void UMjCamera::PollReadbackCompletion(double NowSeconds)
{
	check(IsInGameThread());

	for (int32 Index = 0; Index < PendingReadbacks.Num();)
	{
		FMjTextureReadback* Readback = PendingReadbacks[Index];
		if (!Readback->CheckAndUpdate())
		{
			++Index;
			continue;
		}

		const bool bCancelled = Readback->IsCancelled();
		if (bCancelled)
		{
			// The GPU copy has completed, so its staging texture and fence can
			// now be destroyed without racing Vulkan submission.
		}
		else if (Readback->HasFloatPixels())
		{
			TArray<float> Pixels = Readback->TakeFloatResults();
			if (bEnableZmqBroadcast && ZmqWorker)
				ZmqWorker->PushFrame(Pixels);
			if (bEnableShmBroadcast && ShmWriter)
				ShmWriter->PushFrame(Pixels);
			{
				FScopeLock Lock(&FrameLock);
				LatestFloatPixels = Pixels;
				++FloatFrameSequence;
				ReadyFloatPixels.Emplace(MoveTemp(Pixels));
			}
		}
		else
		{
			TArray<FColor> Pixels = Readback->TakeColorResults();
			if (bEnableZmqBroadcast && ZmqWorker)
				ZmqWorker->PushFrame(Pixels);
			if (bEnableShmBroadcast && ShmWriter)
				ShmWriter->PushFrame(Pixels);
			{
				FScopeLock Lock(&FrameLock);
				ReadyPixels.Emplace(MoveTemp(Pixels));
			}
		}

		Readback->QueueDeletion();
		PendingReadbacks.RemoveAt(Index);
		if (!bCancelled)
		{
			RecordCompletedSourceFrame(NowSeconds);
			bReadbackComplete = true;
		}
	}
}

void UMjCamera::RecordCaptureRequestMetric(double NowSeconds)
{
	RecordMetricFrame(CaptureRequestFpsCounter, NowSeconds);
}

void UMjCamera::RecordReadbackAcceptedMetric()
{
	RecordReadbackAcceptedMetric(FPlatformTime::Seconds());
}

void UMjCamera::RecordReadbackAcceptedMetric(double NowSeconds)
{
	RecordMetricFrame(ReadbackAcceptedFpsCounter, NowSeconds);
}

void UMjCamera::RecordReadbackDroppedMetric()
{
	RecordReadbackDroppedMetric(FPlatformTime::Seconds());
}

void UMjCamera::RecordReadbackDroppedMetric(double NowSeconds)
{
	RecordMetricFrame(ReadbackDroppedFpsCounter, NowSeconds);
	++AutoReadbackDropEvents;
}

void UMjCamera::RecordMetricFrame(FCameraRateCounter& Counter, double NowSeconds)
{
	if (Counter.WindowStartSeconds <= 0.0)
	{
		Counter.WindowStartSeconds = NowSeconds;
	}
	Counter.LastEventSeconds = NowSeconds;

	++Counter.WindowFrames;
	const double WindowSeconds = NowSeconds - Counter.WindowStartSeconds;
	if (WindowSeconds >= 0.5)
	{
		const double SafeWindowSeconds =
			FMath::Max(WindowSeconds, static_cast<double>(KINDA_SMALL_NUMBER));
		Counter.Rate = static_cast<float>(
			Counter.WindowFrames / SafeWindowSeconds);
		Counter.WindowFrames = 0;
		Counter.WindowStartSeconds = NowSeconds;
	}
}

void UMjCamera::RefreshMetricTimeout(FCameraRateCounter& Counter, double NowSeconds)
{
	if (Counter.LastEventSeconds > 0.0 && NowSeconds - Counter.LastEventSeconds > 1.0)
	{
		ResetMetricCounter(Counter);
	}
}

void UMjCamera::ResetMetricCounter(FCameraRateCounter& Counter)
{
	Counter.WindowStartSeconds = 0.0;
	Counter.LastEventSeconds = 0.0;
	Counter.WindowFrames = 0;
	Counter.Rate = 0.0f;
}

void UMjCamera::RefreshDebugMetricTimeouts(double NowSeconds)
{
	RefreshMetricTimeout(CaptureRequestFpsCounter, NowSeconds);
	RefreshMetricTimeout(ReadbackAcceptedFpsCounter, NowSeconds);
	RefreshMetricTimeout(ReadbackDroppedFpsCounter, NowSeconds);
}

void UMjCamera::ResetDebugMetricCounters()
{
	ResetMetricCounter(CaptureRequestFpsCounter);
	ResetMetricCounter(ReadbackAcceptedFpsCounter);
	ResetMetricCounter(ReadbackDroppedFpsCounter);
}

void UMjCamera::UpdateAutoReadbackSlots(double NowSeconds)
{
	if (!bAutoReadbackSlots || !bStreamingEnabled)
	{
		ResetAutoReadbackSlotTuning();
		return;
	}

	if (AutoReadbackLastTuneSeconds <= 0.0)
	{
		AutoReadbackLastTuneSeconds = NowSeconds;
		AutoReadbackDropEvents = 0;
		return;
	}

	const double WindowSeconds = NowSeconds - AutoReadbackLastTuneSeconds;
	if (WindowSeconds < AutoReadbackTuneIntervalSeconds)
	{
		return;
	}

	const int32 PendingCount = PendingReadbacks.Num();
	const int32 BaselineCapacity = FMath::Clamp(
		AutoReadbackBaselineCapacity,
		MinReadbackPipelineCapacity,
		MaxReadbackPipelineCapacity);
	const bool bPipelineFull = PendingCount >= ReadbackPipelineCapacity;
	const bool bHadDrops = AutoReadbackDropEvents > 0;

	if ((bHadDrops || bPipelineFull)
		&& ReadbackPipelineCapacity < MaxReadbackPipelineCapacity)
	{
		++ReadbackPipelineCapacity;
		AutoReadbackStableSeconds = 0.0;
	}
	else if (!bHadDrops
		&& !bPipelineFull
		&& PendingCount <= FMath::Max(0, ReadbackPipelineCapacity - 2))
	{
		AutoReadbackStableSeconds += WindowSeconds;
		if (AutoReadbackStableSeconds >= AutoReadbackShrinkStableSeconds
			&& ReadbackPipelineCapacity > BaselineCapacity
			&& ReadbackPipelineCapacity > PendingCount + 1)
		{
			--ReadbackPipelineCapacity;
			AutoReadbackStableSeconds = 0.0;
		}
	}
	else
	{
		AutoReadbackStableSeconds = 0.0;
	}

	AutoReadbackDropEvents = 0;
	AutoReadbackLastTuneSeconds = NowSeconds;
}

void UMjCamera::ResetAutoReadbackSlotTuning()
{
	AutoReadbackLastTuneSeconds = 0.0;
	AutoReadbackStableSeconds = 0.0;
	AutoReadbackDropEvents = 0;
}

void UMjCamera::RecordCompletedSourceFrame(double NowSeconds)
{
	if (SourceFpsWindowStartSeconds <= 0.0)
	{
		SourceFpsWindowStartSeconds = NowSeconds;
	}
	LastSourceFrameSeconds = NowSeconds;

	++SourceFpsWindowFrames;
	const double WindowSeconds = NowSeconds - SourceFpsWindowStartSeconds;
	if (WindowSeconds >= 0.5)
	{
		const double SafeWindowSeconds =
			FMath::Max(WindowSeconds, static_cast<double>(KINDA_SMALL_NUMBER));
		ActualSourceFps = static_cast<float>(
			SourceFpsWindowFrames / SafeWindowSeconds);
		SourceFpsWindowFrames = 0;
		SourceFpsWindowStartSeconds = NowSeconds;
	}
}

void UMjCamera::RefreshSourceFpsTimeout(double NowSeconds)
{
	if (LastSourceFrameSeconds > 0.0 && NowSeconds - LastSourceFrameSeconds > 1.0)
	{
		ResetSourceFpsCounter();
	}
}

void UMjCamera::ResetSourceFpsCounter()
{
	SourceFpsWindowStartSeconds = 0.0;
	LastSourceFrameSeconds = 0.0;
	SourceFpsWindowFrames = 0;
	ActualSourceFps = 0.0f;
}

void UMjCamera::CancelPendingReadbacks()
{
	check(IsInGameThread());
	for (FMjTextureReadback* Readback : PendingReadbacks)
	{
		Readback->Cancel();
	}
}

void UMjCamera::DrainPendingReadbacks()
{
	check(IsInGameThread());
	if (PendingReadbacks.IsEmpty())
	{
		return;
	}

	// Submit all capture/copy/check commands before forcing completion. This
	// gives Vulkan readback fences valid submission sync points before Lock()
	// waits on them during final component teardown.
	FlushRenderingCommands();
	for (FMjTextureReadback* Readback : PendingReadbacks)
	{
		Readback->ForceFinishAndSelfDestruct();
	}
	PendingReadbacks.Reset();
	FlushRenderingCommands();
}

// ---------------------------------------------------------------------------
// Streaming setup
// ---------------------------------------------------------------------------

void UMjCamera::ApplyCaptureProjection(bool bResetTemporalHistory)
{
	if (!CaptureComponent)
	{
		return;
	}

	FIntPoint ConfiguredResolution;
	if (!TryGetConfiguredResolution(resolution, ConfiguredResolution))
	{
		UE_LOG(LogURLabImport, Error,
			TEXT("[MjCamera] '%s' has invalid resolution; expected two positive values."),
			*MjName);
		return;
	}

	const float SafeVerticalFov = SanitizeVerticalFov(fovy);
	CaptureComponent->FOVAngle = VerticalToHorizontalFov(
		SafeVerticalFov, ConfiguredResolution);
	if (bResetTemporalHistory)
	{
		CaptureComponent->bCameraCutThisFrame = true;
	}
}

bool UMjCamera::SetupRenderTarget()
{
	FIntPoint ConfiguredResolution;
	if (!CaptureComponent
		|| !TryGetConfiguredResolution(resolution, ConfiguredResolution))
	{
		UE_LOG(LogURLabImport, Error,
			TEXT("[MjCamera] '%s' cannot start: resolution must contain two positive values."),
			*MjName);
		return false;
	}

	ApplyCaptureProjection(/*bResetTemporalHistory=*/true);

	UTextureRenderTarget2D* RT = NewObject<UTextureRenderTarget2D>(this);

	const bool bDepthMode = (CaptureMode == EMjCameraMode::Depth);
	const bool bRealMode = (CaptureMode == EMjCameraMode::Real);
	if (bDepthMode)
	{
		RT->RenderTargetFormat = ETextureRenderTargetFormat::RTF_R32f;
		RT->InitCustomFormat(
			ConfiguredResolution.X, ConfiguredResolution.Y,
			PF_R32_FLOAT, /*bForceLinearGamma=*/true);
	}
	else if (bRealMode)
	{
		// FinalColorLDR is the display-referred sensor product. Keep the target
		// sRGB too: this makes the FColor readback a declared BGRA8 sRGB payload,
		// rather than a linear image that downstream consumers must gamma-correct.
		RT->RenderTargetFormat = ETextureRenderTargetFormat::RTF_RGBA8_SRGB;
		RT->InitCustomFormat(
			ConfiguredResolution.X, ConfiguredResolution.Y,
			PF_B8G8R8A8, /*bForceLinearGamma=*/false);
		// A nonzero TargetGamma overrides the target's native sRGB behavior.
		// Leave it unset so the render target owns the display transfer contract.
		RT->TargetGamma = 0.0f;
	}
	else
	{
		RT->RenderTargetFormat = ETextureRenderTargetFormat::RTF_RGBA8;
		RT->InitCustomFormat(
			ConfiguredResolution.X, ConfiguredResolution.Y,
			PF_B8G8R8A8, /*bForceLinearGamma=*/true);
	}

	RT->bGPUSharedFlag = true;
	if (!bRealMode && GEngine)
	{
		RT->TargetGamma = GEngine->GetDisplayGamma();
	}

	CaptureComponent->TextureTarget = RT;
	CaptureComponent->bAlwaysPersistRenderingState = true;
	CaptureComponent->MaxViewDistanceOverride = -1.0f;
	// 1mm near clip on every capture mode — without this, robot-internal
	// geometry can intrude on the frustum and produce black-on-black frames
	// when the camera is mounted inside a body shell.
	CaptureComponent->bOverride_CustomNearClippingPlane = true;
	CaptureComponent->CustomNearClippingPlane = 0.1f;

	switch (CaptureMode)
	{
		case EMjCameraMode::Depth:
			CaptureComponent->CaptureSource = ESceneCaptureSource::SCS_SceneDepth;
			break;

		case EMjCameraMode::SemanticSegmentation:
		case EMjCameraMode::InstanceSegmentation:
			// FinalToneCurveHDR (not SCS_BaseColor): BasicShapeMaterial's `Color` param
			// isn't wired to the BaseColor G-buffer, so SCS_BaseColor renders empty.
			// Tints end up lit (not pure flat masks) until a dedicated unlit material lands.
			CaptureComponent->CaptureSource = ESceneCaptureSource::SCS_FinalToneCurveHDR;
			CaptureComponent->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
			break;

		case EMjCameraMode::Real:
		default:
			// UE disables dynamic GI and reflections for independent scene
			// captures unless the component explicitly overrides them. Restore
			// the project's active methods so shadow fill matches gameplay.
			RestoreProjectLightingForRealCapture(CaptureComponent);
			CaptureComponent->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
			CaptureComponent->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_LegacySceneCapture;
			break;
	}

	RenderTarget = RT;
	UE_LOG(LogURLabImport, Log,
		TEXT("[MjCamera] '%s' RT created mode=%s (%dx%d) fovy=%.3f hfov=%.3f"),
		*MjName,
		*UEnum::GetValueAsString(CaptureMode),
		ConfiguredResolution.X, ConfiguredResolution.Y,
		SanitizeVerticalFov(fovy), CaptureComponent->FOVAngle);
	return true;
}

void UMjCamera::RefreshHiddenComponentsFromSegPools()
{
	if (!CaptureComponent)
		return;

	UMjDebugVisualizer* Viz = FindDebugVisualizer(GetWorld());
	if (!Viz)
		return;

	CaptureComponent->HiddenComponents.Reset();

	TArray<UPrimitiveComponent*> Pool;
	Viz->GetSegPoolSiblings(EMjCameraMode::InstanceSegmentation, Pool);
	for (UPrimitiveComponent* P : Pool)
		CaptureComponent->HiddenComponents.Add(P);

	Pool.Reset();
	Viz->GetSegPoolSiblings(EMjCameraMode::SemanticSegmentation, Pool);
	for (UPrimitiveComponent* P : Pool)
		CaptureComponent->HiddenComponents.Add(P);
}

void UMjCamera::RefreshSegmentationPool()
{
	if (!CaptureComponent || !IsSegMode(CaptureMode))
		return;

	if (UMjDebugVisualizer* Viz = FindDebugVisualizer(GetWorld()))
	{
		TArray<UPrimitiveComponent*> Siblings;
		Viz->AcquireSegPool(CaptureMode, this, Siblings);

		CaptureComponent->ShowOnlyComponents.Reset();
		CaptureComponent->ShowOnlyComponents.Reserve(Siblings.Num());
		for (UPrimitiveComponent* Sibling : Siblings)
		{
			CaptureComponent->ShowOnlyComponents.Add(Sibling);
		}
		UE_LOG(LogURLabImport, Log,
			TEXT("[MjCamera] '%s' seg mode: acquired %d sibling(s) into ShowOnlyComponents."),
			*MjName, Siblings.Num());
	}
	else
	{
		UE_LOG(LogURLabImport, Warning,
			TEXT("[MjCamera] '%s' seg mode requested but no DebugVisualizer found — seg cam will show nothing."),
			*MjName);
	}
}

void UMjCamera::TryRefreshPendingSegmentationPool()
{
	if (!bSegPoolRefreshPending || !IsSegMode(CaptureMode))
		return;

	UMjDebugVisualizer* Visualizer = FindDebugVisualizer(GetWorld());
	AAMjManager* Manager = Visualizer
		? Cast<AAMjManager>(Visualizer->GetOwner())
		: nullptr;
	if (!Manager || !Manager->PhysicsEngine
		|| !Manager->PhysicsEngine->GetModel())
	{
		return;
	}

	RefreshSegmentationPool();
	bSegPoolRefreshPending = false;
}

void UMjCamera::RegisterWithStreamingManager()
{
	// Register as an active viewpoint so textures stream for the camera's frustum
	// even when the player pawn is far away.
	const float HFov = CaptureComponent ? CaptureComponent->FOVAngle : fovy;
	const float Distance = (HFov > 0.0f)
							 ? resolution[0] / FMath::Tan(FMath::DegreesToRadians(HFov * 0.5f))
							 : 1000.0f;

	IStreamingManager::Get().AddViewInformation(
		GetComponentLocation(),
		resolution[0],
		Distance,
		StreamingBoost,
		/*bOverrideLocation=*/false,
		/*Duration=*/0.0f,
		GetOwner());
}

void UMjCamera::EnsureBroadcastWorkers()
{
	const FIntPoint RuntimeResolution = GetRuntimeResolution();
	if (bEnableZmqBroadcast && !ZmqWorker)
	{
		AMjArticulation* Articulation = Cast<AMjArticulation>(GetOwner());
		const FString Prefix = Articulation
			? Articulation->GetName()
			: (GetOwner() ? GetOwner()->GetName() : TEXT("unknown"));
		const FString Topic = FString::Printf(
			TEXT("%s/camera/%s"), *Prefix, *GetName());
		ZmqWorker = new FCameraZmqWorker(
			ZmqEndpoint, Topic, RuntimeResolution);
		WorkerThread = FRunnableThread::Create(
			ZmqWorker, TEXT("CameraZmqWorkerThread"), 0, TPri_BelowNormal);
	}
	if (ZmqWorker)
	{
		// The worker is intentionally bound even for a disabled camera. Once
		// capture creates the live RT, refresh the size it validates frames
		// against instead of retaining its initial 0x0 placeholder.
		ZmqWorker->SetFrameResolution(RuntimeResolution);
	}

	if (bEnableShmBroadcast && !ShmWriter)
	{
		if (RuntimeResolution.X <= 0 || RuntimeResolution.Y <= 0)
		{
			// SHM has a fixed-size backing region, so defer its creation until
			// the camera's render target exists.
			return;
		}
		AMjArticulation* Articulation = Cast<AMjArticulation>(GetOwner());
		const FString Prefix = Articulation
			? Articulation->GetName()
			: (GetOwner() ? GetOwner()->GetName() : TEXT("unknown"));
		const FString Dir =
			UURLabShmPublishTransport::ResolveSessionDir(TEXT("live"));
		IFileManager::Get().MakeDirectory(*Dir, /*Tree=*/true);
		const FString FullPath = FPaths::Combine(
			Dir,
			FString::Printf(TEXT("cam_%s_%s.shm"), *Prefix, *GetName()));
		ShmWriter = new FCameraShmWriter();
		if (!ShmWriter->Open(FullPath, RuntimeResolution))
		{
			delete ShmWriter;
			ShmWriter = nullptr;
		}
		else
		{
			UE_LOG(LogURLabNet, Log,
				TEXT("[MjCamera] '%s' SHM broadcast at %s"),
				*MjName, *FullPath);
		}
	}
}

void UMjCamera::StopBroadcastWorkers(bool bStopZmq, bool bStopShm)
{
	if (bStopZmq)
	{
		if (ZmqWorker)
		{
			ZmqEndpoint = ZmqWorker->GetBoundEndpoint();
		}
		if (WorkerThread)
		{
			WorkerThread->Kill(true);
			delete WorkerThread;
			WorkerThread = nullptr;
		}
		if (ZmqWorker)
		{
			delete ZmqWorker;
			ZmqWorker = nullptr;
		}
	}

	if (bStopShm && ShmWriter)
	{
		ShmWriter->Close(/*bDeleteFile=*/true);
		delete ShmWriter;
		ShmWriter = nullptr;
	}
}

void UMjCamera::SetStreamingEnabled(bool bEnable)
{
	if (bEnable)
	{
		if (!RenderTarget)
		{
			if (!SetupRenderTarget())
			{
				bStreamingEnabled = false;
				return;
			}
		}
		ApplyCaptureProjection(/*bResetTemporalHistory=*/true);

		// Seg modes: subscribe to the shared sibling-mesh pool and point
		// ShowOnlyComponents at it. Pool is built lazily on first subscriber.
		if (IsSegMode(CaptureMode))
		{
			RefreshSegmentationPool();
			bSegPoolRefreshPending =
				CaptureComponent->ShowOnlyComponents.IsEmpty();
		}
		else
		{
			// Non-seg modes (Real, Depth): siblings from other seg cameras are
			// bVisibleInSceneCaptureOnly=true, so they'd otherwise appear in RGB
			// captures. Seed HiddenComponents now; tick-time refresh keeps it in
			// sync with late-starting seg cameras.
			RefreshHiddenComponentsFromSegPools();
		}

		EnsureBroadcastWorkers();
		if (CaptureComponent)
		{
			// CRITICAL: SetVisibility(true) must be called to allow the component
			// to dispatch scene capture updates. bHiddenInGame alone is not sufficient —
			// the capture system checks IsVisible() each frame.
			CaptureComponent->SetVisibility(true);
			CaptureComponent->SetActive(true);
			CaptureComponent->bHiddenInGame = false;
			CaptureComponent->bCaptureEveryFrame = false;
			CaptureComponent->bCaptureOnMovement = false;
		}
		bStreamingEnabled = true;
		CaptureAccumulatorSeconds = 0.0f;
		AutoReadbackBaselineCapacity = ReadbackPipelineCapacity;
		ResetAutoReadbackSlotTuning();
		RegisterWithStreamingManager();

		UE_LOG(LogURLabImport, Log, TEXT("[MjCamera] '%s' streaming ENABLED."), *MjName);
	}
	else
	{
		bStreamingEnabled = false;
		bSegPoolRefreshPending = false;
		CaptureAccumulatorSeconds = 0.0f;
		ResetSourceFpsCounter();
		ResetDebugMetricCounters();
		ResetAutoReadbackSlotTuning();
		CancelPendingReadbacks();

		// Release the seg pool first, while CaptureMode still reflects what we subscribed as.
		if (IsSegMode(CaptureMode))
		{
			if (UMjDebugVisualizer* Viz = FindDebugVisualizer(GetWorld()))
			{
				Viz->ReleaseSegPool(CaptureMode, this);
			}
			if (CaptureComponent)
			{
				CaptureComponent->ShowOnlyComponents.Reset();
				CaptureComponent->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_LegacySceneCapture;
			}
		}

		if (CaptureComponent)
		{
			CaptureComponent->bCaptureEveryFrame = false;
			CaptureComponent->SetVisibility(false); // Stop the capture dispatch loop
			CaptureComponent->TextureTarget = nullptr;
		}

		// Drop the RT so the next enable rebuilds it in the current CaptureMode.
		RenderTarget = nullptr;

		UE_LOG(LogURLabImport, Log, TEXT("[MjCamera] '%s' streaming DISABLED."), *MjName);
	}
}

void UMjCamera::SetBroadcastEnabled(bool bEnableZmq, bool bEnableShm)
{
	const bool bStopZmq = bEnableZmqBroadcast && !bEnableZmq;
	const bool bStopShm = bEnableShmBroadcast && !bEnableShm;
	bEnableZmqBroadcast = bEnableZmq;
	bEnableShmBroadcast = bEnableShm;
	StopBroadcastWorkers(bStopZmq, bStopShm);
	EnsureBroadcastWorkers();
}

void UMjCamera::SetCaptureRateHz(float NewCaptureRateHz)
{
	CaptureRateHz = FMath::Max(NewCaptureRateHz, 0.0f);
	if (CaptureRateHz > 0.0f)
	{
		CaptureAccumulatorSeconds = FMath::Min(
			CaptureAccumulatorSeconds,
			1.0f / CaptureRateHz);
	}
	else
	{
		CaptureAccumulatorSeconds = 0.0f;
	}
}

void UMjCamera::SetReadbackPipelineCapacity(int32 NewCapacity)
{
	ReadbackPipelineCapacity = FMath::Clamp(
		NewCapacity,
		MinReadbackPipelineCapacity,
		MaxReadbackPipelineCapacity);
	AutoReadbackBaselineCapacity = ReadbackPipelineCapacity;
	ResetAutoReadbackSlotTuning();
}

void UMjCamera::SetAutoReadbackSlotsEnabled(bool bEnable)
{
	bAutoReadbackSlots = bEnable;
	if (bAutoReadbackSlots)
	{
		AutoReadbackBaselineCapacity = ReadbackPipelineCapacity;
	}
	ResetAutoReadbackSlotTuning();
}

FString UMjCamera::GetRuntimeStatusText(bool bIncludeDebugMetrics) const
{
	const FString CameraState = bStreamingEnabled
								 ? TEXT("Streaming")
								 : (bCameraEnabled ? TEXT("Starting") : TEXT("Stopped"));

	TArray<FString> BroadcastModes;
	if (IsZmqBroadcastActive())
	{
		BroadcastModes.Add(TEXT("ZMQ"));
	}
	else if (bEnableZmqBroadcast)
	{
		BroadcastModes.Add(TEXT("ZMQ pending"));
	}

	if (IsShmBroadcastActive())
	{
		BroadcastModes.Add(TEXT("SHM"));
	}
	else if (bEnableShmBroadcast)
	{
		BroadcastModes.Add(TEXT("SHM pending"));
	}

	const FString BroadcastStatus =
		BroadcastModes.IsEmpty()
			? FString(TEXT("none"))
			: FString::Join(BroadcastModes, TEXT("+"));

	if (!bIncludeDebugMetrics)
	{
		return FString::Printf(
			TEXT("%s | Source %.1f FPS | Broadcast %s"),
			*CameraState,
			ActualSourceFps,
			*BroadcastStatus);
	}

	return FString::Printf(
		TEXT("%s | Capture %.1f FPS | Readback %.1f ok / %.1f drop | Pending %d/%d%s | Source %.1f FPS | Broadcast %s"),
		*CameraState,
		CaptureRequestFpsCounter.Rate,
		ReadbackAcceptedFpsCounter.Rate,
		ReadbackDroppedFpsCounter.Rate,
		PendingReadbacks.Num(),
		ReadbackPipelineCapacity,
		bAutoReadbackSlots ? TEXT(" auto") : TEXT(""),
		ActualSourceFps,
		*BroadcastStatus);
}

void UMjCamera::SetCameraEnabled(bool bEnable)
{
	if (bCameraEnabled == bEnable && bStreamingEnabled == bEnable)
	{
		return;
	}
	bCameraEnabled = bEnable;
	SetStreamingEnabled(bEnable);
}

// ---------------------------------------------------------------------------
// On-demand readback
// ---------------------------------------------------------------------------

void UMjCamera::RequestReadback()
{
	if (CVarURLabCameraGpuReadback.GetValueOnGameThread() == 0
		|| !bStreamingEnabled
		|| !RenderTarget)
	{
		return;
	}

	if (PendingReadbacks.Num() >= ReadbackPipelineCapacity)
	{
		RecordReadbackDroppedMetric();
		return;
	}

	FTextureRenderTargetResource* Resource =
		RenderTarget->GameThread_GetRenderTargetResource();
	if (!Resource)
	{
		return;
	}

	const FIntRect Rect(0, 0, Resource->GetSizeXY().X, Resource->GetSizeXY().Y);
	if (Rect.Width() <= 0 || Rect.Height() <= 0)
	{
		// RT not yet sized (allocation in flight on the render thread).
		// Skip this request; the capture scheduler will retry.
		return;
	}

	FTextureRHIRef SourceTexture = Resource->GetRenderTargetTexture();
	if (!SourceTexture.IsValid())
	{
		// The render-target UObject can exist before its RHI texture is ready.
		// Skip this readback; the capture scheduler will retry on the next tick.
		return;
	}

	const bool bFloatPixels = CaptureMode == EMjCameraMode::Depth;
	FMjTextureReadback* Readback = new FMjTextureReadback(bFloatPixels);
	PendingReadbacks.Add(Readback);
	RecordReadbackAcceptedMetric();
	Readback->Start(
		MoveTemp(SourceTexture),
		FIntPoint(Rect.Width(), Rect.Height()));
}

bool UMjCamera::IsReadbackReady() const
{
	return bReadbackComplete;
}

TArray<FColor> UMjCamera::ConsumePixels()
{
	FScopeLock Lock(&FrameLock);
	if (ReadyPixels.IsSet())
	{
		TArray<FColor> Result = MoveTemp(ReadyPixels.GetValue());
		ReadyPixels.Reset();
		bReadbackComplete = ReadyFloatPixels.IsSet();
		return Result;
	}
	return TArray<FColor>();
}

TArray<float> UMjCamera::ConsumeFloatPixels()
{
	FScopeLock Lock(&FrameLock);
	if (ReadyFloatPixels.IsSet())
	{
		TArray<float> Result = MoveTemp(ReadyFloatPixels.GetValue());
		ReadyFloatPixels.Reset();
		bReadbackComplete = ReadyPixels.IsSet();
		return Result;
	}
	return TArray<float>();
}

bool UMjCamera::CopyLatestFloatPixels(
	TArray<float>& OutPixels,
	uint64& InOutSequence)
{
	FScopeLock Lock(&FrameLock);
	if (LatestFloatPixels.IsEmpty() || InOutSequence == FloatFrameSequence)
	{
		return false;
	}

	OutPixels = LatestFloatPixels;
	InOutSequence = FloatFrameSequence;
	return true;
}

FString UMjCamera::GetActualZmqEndpoint() const
{
	if (ZmqWorker)
	{
		return ZmqWorker->GetBoundEndpoint();
	}
	return ZmqEndpoint;
}

FIntPoint UMjCamera::GetRuntimeResolution() const
{
	auto IsValidResolution = [](int32 Width, int32 Height) {
		return Width > 0 && Height > 0;
	};

	if (RenderTarget && IsValidResolution(RenderTarget->SizeX, RenderTarget->SizeY))
	{
		return FIntPoint(RenderTarget->SizeX, RenderTarget->SizeY);
	}

	if (CaptureComponent && CaptureComponent->TextureTarget
		&& IsValidResolution(CaptureComponent->TextureTarget->SizeX,
			CaptureComponent->TextureTarget->SizeY))
	{
		return FIntPoint(
			CaptureComponent->TextureTarget->SizeX,
			CaptureComponent->TextureTarget->SizeY);
	}

	if (ZmqWorker)
	{
		const FIntPoint PayloadResolution = ZmqWorker->GetFrameResolution();
		if (IsValidResolution(PayloadResolution.X, PayloadResolution.Y))
		{
			return PayloadResolution;
		}
	}

	if (resolution.Num() >= 2 && IsValidResolution(resolution[0], resolution[1]))
	{
		return FIntPoint(resolution[0], resolution[1]);
	}

	return FIntPoint::ZeroValue;
}

// ---------------------------------------------------------------------------
// ExportTo
// ---------------------------------------------------------------------------

void UMjCamera::ExportTo(mjsCamera* Element, mjsDefault* /*def*/)
{
	if (!Element)
		return;

	// --- CODEGEN_EXPORT_START ---
	if (bOverride_Pos)
	{
		double TmpPos[3];
		MjUtils::UEToMjPosition(Pos, TmpPos);
		Element->pos[0] = TmpPos[0];
		Element->pos[1] = TmpPos[1];
		Element->pos[2] = TmpPos[2];
	}
	if (bOverride_Quat)
	{
		double TmpQuat[4];
		MjUtils::UEToMjRotation(Quat, TmpQuat);
		Element->quat[0] = TmpQuat[0];
		Element->quat[1] = TmpQuat[1];
		Element->quat[2] = TmpQuat[2];
		Element->quat[3] = TmpQuat[3];
	}
	if (bOverride_TrackingMode)
	{
		switch (TrackingMode)
		{
			case EMjCameraTrackingMode::Fixed:
				Element->mode = (mjtCamLight)mjCAMLIGHT_FIXED;
				break;
			case EMjCameraTrackingMode::Track:
				Element->mode = (mjtCamLight)mjCAMLIGHT_TRACK;
				break;
			case EMjCameraTrackingMode::TrackCom:
				Element->mode = (mjtCamLight)mjCAMLIGHT_TRACKCOM;
				break;
			case EMjCameraTrackingMode::TargetBody:
				Element->mode = (mjtCamLight)mjCAMLIGHT_TARGETBODY;
				break;
			case EMjCameraTrackingMode::TargetBodyCom:
				Element->mode = (mjtCamLight)mjCAMLIGHT_TARGETBODYCOM;
				break;
			default:
				break;
		}
	}
	if (bOverride_Projection)
	{
		switch (Projection)
		{
			case EMjCameraProjection::Orthographic:
				Element->proj = (mjtProjection)mjPROJ_ORTHOGRAPHIC;
				break;
			case EMjCameraProjection::Perspective:
				Element->proj = (mjtProjection)mjPROJ_PERSPECTIVE;
				break;
			default:
				break;
		}
	}
	if (bOverride_fovy)
		Element->fovy = fovy;
	if (bOverride_ipd)
		Element->ipd = ipd;
	if (bOverride_resolution)
	{
		for (int32 i = 0; i < FMath::Min(resolution.Num(), 2); ++i)
			Element->resolution[i] = resolution[i];
	}
	if (bOverride_output)
		Element->output = output;
	if (bOverride_target)
		MjSetString(Element->targetbody, target);
	if (bOverride_focal)
	{
		for (int32 i = 0; i < FMath::Min(focal.Num(), 2); ++i)
			Element->focal_length[i] = focal[i];
	}
	if (bOverride_focalpixel)
	{
		for (int32 i = 0; i < FMath::Min(focalpixel.Num(), 2); ++i)
			Element->focal_pixel[i] = focalpixel[i];
	}
	if (bOverride_principal)
	{
		for (int32 i = 0; i < FMath::Min(principal.Num(), 2); ++i)
			Element->principal_length[i] = principal[i];
	}
	if (bOverride_principalpixel)
	{
		for (int32 i = 0; i < FMath::Min(principalpixel.Num(), 2); ++i)
			Element->principal_pixel[i] = principalpixel[i];
	}
	if (bOverride_sensorsize)
	{
		for (int32 i = 0; i < FMath::Min(sensorsize.Num(), 2); ++i)
			Element->sensor_size[i] = sensorsize[i];
	}
	// --- CODEGEN_EXPORT_END ---
}

// ---------------------------------------------------------------------------
// XML Import
// ---------------------------------------------------------------------------

void UMjCamera::ImportFromXml(const FXmlNode* Node, const FMjCompilerSettings& CompilerSettings)
{
	if (!Node)
		return;

	// --- CODEGEN_IMPORT_START ---
	MjXmlUtils::ReadAttrString(Node, TEXT("name"), MjName);
	{ // xml_enum: mode -> EMjCameraTrackingMode
		FString S = Node->GetAttribute(TEXT("mode"));
		S = S.ToLower();
		bool bMatched = false;
		if (S == TEXT("fixed"))
		{
			TrackingMode = EMjCameraTrackingMode::Fixed;
			bMatched = true;
		}
		else if (S == TEXT("track"))
		{
			TrackingMode = EMjCameraTrackingMode::Track;
			bMatched = true;
		}
		else if (S == TEXT("trackcom"))
		{
			TrackingMode = EMjCameraTrackingMode::TrackCom;
			bMatched = true;
		}
		else if (S == TEXT("targetbody"))
		{
			TrackingMode = EMjCameraTrackingMode::TargetBody;
			bMatched = true;
		}
		else if (S == TEXT("targetbodycom"))
		{
			TrackingMode = EMjCameraTrackingMode::TargetBodyCom;
			bMatched = true;
		}
		if (bMatched)
			bOverride_TrackingMode = true;
	}
	{ // xml_enum: projection -> EMjCameraProjection
		FString S = Node->GetAttribute(TEXT("projection"));
		S = S.ToLower();
		bool bMatched = false;
		if (S == TEXT("orthographic"))
		{
			Projection = EMjCameraProjection::Orthographic;
			bMatched = true;
		}
		else if (S == TEXT("perspective"))
		{
			Projection = EMjCameraProjection::Perspective;
			bMatched = true;
		}
		if (bMatched)
			bOverride_Projection = true;
	}
	MjXmlUtils::ReadAttrFloat(Node, TEXT("fovy"), fovy, bOverride_fovy);
	MjXmlUtils::ReadAttrFloat(Node, TEXT("ipd"), ipd, bOverride_ipd);
	MjXmlUtils::ReadAttrIntArray(Node, TEXT("resolution"), resolution, bOverride_resolution);
	MjXmlUtils::ReadAttrFloat(Node, TEXT("output"), output, bOverride_output);
	if (MjXmlUtils::ReadAttrString(Node, TEXT("target"), target))
		bOverride_target = true;
	MjXmlUtils::ReadAttrFloatArray(Node, TEXT("focal"), focal, bOverride_focal);
	MjXmlUtils::ReadAttrIntArray(Node, TEXT("focalpixel"), focalpixel, bOverride_focalpixel);
	MjXmlUtils::ReadAttrFloatArray(Node, TEXT("principal"), principal, bOverride_principal);
	MjXmlUtils::ReadAttrIntArray(Node, TEXT("principalpixel"), principalpixel, bOverride_principalpixel);
	MjXmlUtils::ReadAttrFloatArray(Node, TEXT("sensorsize"), sensorsize, bOverride_sensorsize);
	MjUtils::ReadVec3InMeters(Node, TEXT("pos"), Pos, bOverride_Pos);
	{ // canonicalize orientation (quat/euler/axisangle/xyaxes/zaxis)
		double TmpQuat[4] = {1.0, 0.0, 0.0, 0.0};
		if (MjOrientationUtils::OrientationToMjQuat(Node, CompilerSettings, TmpQuat))
		{
			Quat = MjUtils::MjToUERotation(TmpQuat);
			bOverride_Quat = true;
		}
	}
	if (bOverride_Pos)
		SetRelativeLocation(Pos);
	if (bOverride_Quat)
		SetRelativeRotation(Quat);
	// --- CODEGEN_IMPORT_END ---

	// Name fallback (codegen above reads MjName from the "name" attribute;
	// here we provide a sensible default if the user omitted it).
	if (MjName.IsEmpty())
		MjName = TEXT("Camera");

	// fovy — direct attribute wins; otherwise derive from MJCF intrinsics.
	// MuJoCo's compiler computes fovy from focal_pixel / focal_length when
	// present, so we mirror that here so the imported UE FOV matches what
	// mujoco itself would report.
	FString FovyStr = Node->GetAttribute(TEXT("fovy"));
	if (!FovyStr.IsEmpty())
	{
		fovy = FCString::Atof(*FovyStr);
	}
	else if (bOverride_focalpixel && focalpixel.Num() >= 2 && resolution.Num() >= 2 && focalpixel[1] > 0)
	{
		fovy = 2.0f * FMath::Atan2(static_cast<float>(resolution[1]), 2.0f * static_cast<float>(focalpixel[1])) * (180.0f / PI);
	}
	else if (bOverride_focal && focal.Num() >= 2 && sensorsize.Num() >= 2 && focal[1] > 0.0f)
	{
		fovy = 2.0f * FMath::Atan2(static_cast<float>(sensorsize[1]), 2.0f * static_cast<float>(focal[1])) * (180.0f / PI);
	}
	else if (fovy <= 0.0f)
	{
		fovy = 45.0f;
	}

	ApplyCaptureProjection(/*bResetTemporalHistory=*/true);
}
