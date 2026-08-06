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
#include "Tests/MjTestHelpers.h"
#include "MuJoCo/Components/Sensors/MjCamera.h"
#include "MuJoCo/Core/MjDebugVisualizer.h"
#include "MuJoCo/Core/AMjManager.h"
#include "UI/MjCameraFeedEntry.h"
#include "Components/Image.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
/**
 * Spawn a UMjCamera on the test articulation with the given mode and enable streaming.
 * Returns the camera so callers can inspect state after configuration.
 */
UMjCamera* SpawnCameraAndStream(FMjUESession& Sess, EMjCameraMode Mode)
{
	UMjCamera* Cam = NewObject<UMjCamera>(Sess.Robot, TEXT("TestCamera"));
	Cam->CaptureMode = Mode;
	Cam->RegisterComponent();
	Cam->AttachToComponent(Sess.Body, FAttachmentTransformRules::KeepRelativeTransform);
	Cam->SetStreamingEnabled(true);
	return Cam;
}
} // namespace

// ============================================================================
// URLab.Camera.FeedLabel_UsesConfiguredCameraName
//   Feed labels must follow arbitrary MJCF names rather than robot-specific
//   conventions such as front_rgb or front_depth.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjCameraFeedLabelName,
	"URLab.Camera.FeedLabel_UsesConfiguredCameraName",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMjCameraFeedLabelName::RunTest(const FString& Parameters)
{
	UMjCamera* Camera = NewObject<UMjCamera>(GetTransientPackage(), TEXT("CameraComponentFallback"));
	Camera->MjName = TEXT("head_stereo_depth");
	TestEqual(
		TEXT("configured MJCF camera name"),
		UMjCameraFeedEntry::GetCameraDisplayName(Camera),
		FString(TEXT("head_stereo_depth")));

	Camera->MjName.Reset();
	TestEqual(
		TEXT("component-name fallback"),
		UMjCameraFeedEntry::GetCameraDisplayName(Camera),
		Camera->GetName());
	TestTrue(
		TEXT("null camera has no label"),
		UMjCameraFeedEntry::GetCameraDisplayName(nullptr).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjCameraFeedRebindsAfterRestart,
	"URLab.Camera.Feed_RebindsAfterRepeatedRuntimeToggle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMjCameraFeedRebindsAfterRestart::RunTest(const FString& Parameters)
{
	FMjUESession S;
	if (!S.Init())
	{
		AddError(FString::Printf(TEXT("FMjUESession::Init failed: %s"), *S.LastError));
		return false;
	}

	const EMjCameraMode Modes[] = {
		EMjCameraMode::Real,
		EMjCameraMode::Depth,
		EMjCameraMode::SemanticSegmentation,
		EMjCameraMode::InstanceSegmentation,
	};
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Modes); ++Index)
	{
		UMjCamera* Camera = NewObject<UMjCamera>(
			S.Robot, *FString::Printf(TEXT("ToggleCamera_%d"), Index));
		Camera->CaptureMode = Modes[Index];
		Camera->RegisterComponent();
		Camera->AttachToComponent(
			S.Body, FAttachmentTransformRules::KeepRelativeTransform);
		Camera->SetCameraEnabled(true);

		UMjCameraFeedEntry* Feed = NewObject<UMjCameraFeedEntry>(
			GetTransientPackage(),
			*FString::Printf(TEXT("ToggleFeed_%d"), Index));
		Feed->FeedImage = NewObject<UImage>(Feed);
		Feed->BindToCamera(Camera);
		UTextureRenderTarget2D* FirstTarget = Camera->RenderTarget;
		TestEqual(TEXT("feed tracks first render target"),
			Feed->BrushRenderTarget.Get(), FirstTarget);

		Camera->SetCameraEnabled(false);
		Feed->UpdateFeed();
		TestFalse(TEXT("disabled feed releases old render-target generation"),
			Feed->BrushRenderTarget.IsValid());

		Camera->SetCameraEnabled(true);
		UTextureRenderTarget2D* SecondTarget = Camera->RenderTarget;
		TestNotEqual(TEXT("camera creates a new render target"),
			SecondTarget, FirstTarget);
		Feed->UpdateFeed();
		TestEqual(TEXT("feed tracks recreated render target"),
			Feed->BrushRenderTarget.Get(), SecondTarget);

		Feed->UnbindCamera();
		Camera->SetCameraEnabled(false);
		Camera->DestroyComponent();
	}

	S.Cleanup();
	return true;
}

// ============================================================================
// URLab.Camera.RealMode_ConfiguresFinalColorBGRA
//   Default Real mode → RT is RGBA8, CaptureSource is SCS_FinalToneCurveHDR.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjCameraRealModeConfig,
	"URLab.Camera.RealMode_ConfiguresFinalColorBGRA",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMjCameraRealModeConfig::RunTest(const FString& Parameters)
{
	FMjUESession S;
	if (!S.Init())
	{
		AddError(FString::Printf(TEXT("FMjUESession::Init failed: %s"), *S.LastError));
		return false;
	}

	UMjCamera* Cam = SpawnCameraAndStream(S, EMjCameraMode::Real);
	if (!TestNotNull(TEXT("camera"), Cam))
	{
		S.Cleanup();
		return false;
	}

	if (!TestNotNull(TEXT("RT"), Cam->RenderTarget))
	{
		S.Cleanup();
		return false;
	}
	TestEqual(TEXT("RT format"), (int32)Cam->RenderTarget->RenderTargetFormat, (int32)ETextureRenderTargetFormat::RTF_RGBA8);

	if (TestNotNull(TEXT("capture component"), Cam->CaptureComponent))
	{
		TestEqual(TEXT("capture source"),
			(int32)Cam->CaptureComponent->CaptureSource,
			(int32)ESceneCaptureSource::SCS_FinalToneCurveHDR);
		TestFalse(TEXT("streaming uses explicit rate-limited captures"),
			Cam->CaptureComponent->bCaptureEveryFrame);
	}
	TestEqual(TEXT("default capture rate"), Cam->CaptureRateHz, 30.0f);
	TestTrue(TEXT("camera starts enabled by default"), Cam->bStartEnabled);

	Cam->SetCameraEnabled(false);
	TestFalse(TEXT("runtime camera switch is off"), Cam->IsCameraEnabled());
	TestFalse(TEXT("disabled camera stops streaming"), Cam->IsStreamingActive());
	TestNull(TEXT("disabled camera releases render target"), Cam->RenderTarget);

	Cam->SetCameraEnabled(true);
	TestTrue(TEXT("runtime camera switch is on"), Cam->IsCameraEnabled());
	TestTrue(TEXT("enabled camera resumes streaming"), Cam->IsStreamingActive());
	TestNotNull(TEXT("enabled camera recreates render target"), Cam->RenderTarget);

	S.Cleanup();
	return true;
}

// ============================================================================
// URLab.Camera.DepthMode_ConfiguresSceneDepthFloat
//   Depth mode → RT is R32f, CaptureSource is SCS_SceneDepth, near clip overridden.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjCameraDepthModeConfig,
	"URLab.Camera.DepthMode_ConfiguresSceneDepthFloat",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMjCameraDepthModeConfig::RunTest(const FString& Parameters)
{
	FMjUESession S;
	if (!S.Init())
	{
		AddError(FString::Printf(TEXT("FMjUESession::Init failed: %s"), *S.LastError));
		return false;
	}

	UMjCamera* Cam = SpawnCameraAndStream(S, EMjCameraMode::Depth);
	if (!TestNotNull(TEXT("camera"), Cam))
	{
		S.Cleanup();
		return false;
	}

	if (!TestNotNull(TEXT("RT"), Cam->RenderTarget))
	{
		S.Cleanup();
		return false;
	}
	TestEqual(TEXT("RT format"), (int32)Cam->RenderTarget->RenderTargetFormat, (int32)ETextureRenderTargetFormat::RTF_R32f);

	if (TestNotNull(TEXT("capture component"), Cam->CaptureComponent))
	{
		TestEqual(TEXT("capture source"),
			(int32)Cam->CaptureComponent->CaptureSource,
			(int32)ESceneCaptureSource::SCS_SceneDepth);
		TestTrue(TEXT("near clip overridden"), Cam->CaptureComponent->bOverride_CustomNearClippingPlane);
		// Frustum near clip is fixed at 0.1 cm for every capture mode to
		// stop internal robot geometry from intruding on the view. The
		// DepthNearCm property now controls only the post-process depth
		// normalisation (see MjCameraFeedEntry.cpp).
		TestEqual(TEXT("near clip value"),
			Cam->CaptureComponent->CustomNearClippingPlane, 0.1f);
	}

	S.Cleanup();
	return true;
}

// ============================================================================
// URLab.Camera.RgbAndDepth_CanStreamTogether
//   An articulation may own independent RGB and depth captures concurrently.
//   Their render targets must remain distinct and retain their native formats.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjCameraRgbAndDepthStreamTogether,
	"URLab.Camera.RgbAndDepth_CanStreamTogether",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMjCameraRgbAndDepthStreamTogether::RunTest(const FString& Parameters)
{
	FMjUESession S;
	if (!S.Init())
	{
		AddError(FString::Printf(TEXT("FMjUESession::Init failed: %s"), *S.LastError));
		return false;
	}

	UMjCamera* RgbCamera = NewObject<UMjCamera>(S.Robot, TEXT("FrontRgb"));
	RgbCamera->CaptureMode = EMjCameraMode::Real;
	RgbCamera->RegisterComponent();
	RgbCamera->AttachToComponent(S.Body, FAttachmentTransformRules::KeepRelativeTransform);

	UMjCamera* DepthCamera = NewObject<UMjCamera>(S.Robot, TEXT("FrontDepth"));
	DepthCamera->CaptureMode = EMjCameraMode::Depth;
	DepthCamera->RegisterComponent();
	DepthCamera->AttachToComponent(S.Body, FAttachmentTransformRules::KeepRelativeTransform);

	RgbCamera->SetStreamingEnabled(true);
	DepthCamera->SetStreamingEnabled(true);

	TestTrue(TEXT("RGB camera streaming"), RgbCamera->IsStreamingActive());
	TestTrue(TEXT("depth camera streaming"), DepthCamera->IsStreamingActive());
	if (TestNotNull(TEXT("RGB render target"), RgbCamera->RenderTarget)
		&& TestNotNull(TEXT("depth render target"), DepthCamera->RenderTarget))
	{
		TestNotEqual(
			TEXT("cameras own distinct render targets"),
			RgbCamera->RenderTarget,
			DepthCamera->RenderTarget);
		TestEqual(
			TEXT("RGB target format"),
			(int32)RgbCamera->RenderTarget->RenderTargetFormat,
			(int32)ETextureRenderTargetFormat::RTF_RGBA8);
		TestEqual(
			TEXT("depth target format"),
			(int32)DepthCamera->RenderTarget->RenderTargetFormat,
			(int32)ETextureRenderTargetFormat::RTF_R32f);
	}

	// Exercise PIE-stop ordering: a depth readback may still be in flight when
	// streaming is disabled and render resources begin teardown.
	DepthCamera->RequestReadback();
	DepthCamera->SetStreamingEnabled(false);
	RgbCamera->SetStreamingEnabled(false);
	TestFalse(TEXT("RGB camera stopped"), RgbCamera->IsStreamingActive());
	TestFalse(TEXT("depth camera stopped"), DepthCamera->IsStreamingActive());

	S.Cleanup();
	return true;
}

// ============================================================================
// URLab.Camera.ModeCycle_RebuildsRenderTarget
//   Toggling streaming off then on after a mode change rebuilds the RT with
//   the new format. Real → Depth should switch RTF_RGBA8 → RTF_R32f.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjCameraModeCycleRebuildsRT,
	"URLab.Camera.ModeCycle_RebuildsRenderTarget",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMjCameraModeCycleRebuildsRT::RunTest(const FString& Parameters)
{
	FMjUESession S;
	if (!S.Init())
	{
		AddError(FString::Printf(TEXT("FMjUESession::Init failed: %s"), *S.LastError));
		return false;
	}

	UMjCamera* Cam = SpawnCameraAndStream(S, EMjCameraMode::Real);
	if (!TestNotNull(TEXT("camera"), Cam))
	{
		S.Cleanup();
		return false;
	}
	TestEqual(TEXT("initial format"), (int32)Cam->RenderTarget->RenderTargetFormat, (int32)ETextureRenderTargetFormat::RTF_RGBA8);

	Cam->SetStreamingEnabled(false);
	TestNull(TEXT("RT cleared after disable"), Cam->RenderTarget);

	Cam->CaptureMode = EMjCameraMode::Depth;
	Cam->SetStreamingEnabled(true);
	if (!TestNotNull(TEXT("RT rebuilt"), Cam->RenderTarget))
	{
		S.Cleanup();
		return false;
	}
	TestEqual(TEXT("new format"), (int32)Cam->RenderTarget->RenderTargetFormat, (int32)ETextureRenderTargetFormat::RTF_R32f);

	S.Cleanup();
	return true;
}

// ============================================================================
// URLab.Camera.TransportToggle_PreservesMasterState
//   Network transport configuration must not override the camera master state.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjCameraTransportPreservesMasterState,
	"URLab.Camera.TransportToggle_PreservesMasterState",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMjCameraTransportPreservesMasterState::RunTest(const FString& Parameters)
{
	FMjUESession S;
	if (!S.Init())
	{
		AddError(FString::Printf(TEXT("FMjUESession::Init failed: %s"), *S.LastError));
		return false;
	}

	UMjCamera* Cam = NewObject<UMjCamera>(S.Robot, TEXT("NetworkCamera"));
	Cam->RegisterComponent();
	Cam->AttachToComponent(S.Body, FAttachmentTransformRules::KeepRelativeTransform);
	Cam->SetCameraEnabled(true);
	Cam->SetBroadcastEnabled(true, false);

	Cam->SetBroadcastEnabled(false, false);
	TestTrue(TEXT("transport toggle does not override master state"), Cam->IsStreamingActive());
	Cam->SetCameraEnabled(false);
	TestFalse(TEXT("master switch stops camera"), Cam->IsStreamingActive());
	TestNull(TEXT("master switch releases render target"), Cam->RenderTarget);

	S.Cleanup();
	return true;
}

// ============================================================================
// URLab.Camera.SegPool_AcquireReleaseRefcount
//   Pool lifecycle: two cameras acquire → shared pool is built once, survives
//   one release, is destroyed on the second release.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjCameraSegPoolRefcount,
	"URLab.Camera.SegPool_AcquireReleaseRefcount",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMjCameraSegPoolRefcount::RunTest(const FString& Parameters)
{
	FMjUESession S;
	if (!S.Init())
	{
		AddError(FString::Printf(TEXT("FMjUESession::Init failed: %s"), *S.LastError));
		return false;
	}

	UMjDebugVisualizer* Viz = S.Manager ? S.Manager->FindComponentByClass<UMjDebugVisualizer>() : nullptr;
	if (!TestNotNull(TEXT("visualizer"), Viz))
	{
		S.Cleanup();
		return false;
	}

	// The visualizer's OverlayParentMaterial is initialized in BeginPlay; test worlds
	// don't dispatch BeginPlay, so trigger initialization manually.
	Viz->InitializeOverlayMaterial();

	// FMjUESession's base UMjGeom has no visualizer mesh. Attach a static-mesh child
	// so BuildSegPool's child walk has something to mirror into a sibling.
	UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (!TestNotNull(TEXT("engine cube mesh"), CubeMesh))
	{
		S.Cleanup();
		return false;
	}

	UStaticMeshComponent* ChildMesh = NewObject<UStaticMeshComponent>(S.Robot, TEXT("GeomChildMesh"));
	ChildMesh->SetStaticMesh(CubeMesh);
	ChildMesh->RegisterComponent();
	ChildMesh->AttachToComponent(S.Geom, FAttachmentTransformRules::KeepRelativeTransform);

	UMjCamera* CamA = NewObject<UMjCamera>(S.Robot, TEXT("CamA"));
	CamA->CaptureMode = EMjCameraMode::InstanceSegmentation;
	CamA->RegisterComponent();
	CamA->AttachToComponent(S.Body, FAttachmentTransformRules::KeepRelativeTransform);

	UMjCamera* CamB = NewObject<UMjCamera>(S.Robot, TEXT("CamB"));
	CamB->CaptureMode = EMjCameraMode::InstanceSegmentation;
	CamB->RegisterComponent();
	CamB->AttachToComponent(S.Body, FAttachmentTransformRules::KeepRelativeTransform);

	TArray<UPrimitiveComponent*> PoolA;
	Viz->AcquireSegPool(EMjCameraMode::InstanceSegmentation, CamA, PoolA);
	TestTrue(TEXT("pool has entries after first acquire"), PoolA.Num() > 0);

	TArray<UPrimitiveComponent*> PoolB;
	Viz->AcquireSegPool(EMjCameraMode::InstanceSegmentation, CamB, PoolB);
	TestEqual(TEXT("second acquire sees same pool size"), PoolB.Num(), PoolA.Num());
	if (PoolA.Num() > 0 && PoolB.Num() > 0)
	{
		TestEqual(TEXT("pool entries are shared"), PoolA[0], PoolB[0]);
	}

	// First release — pool should still exist because CamB still subscribed.
	Viz->ReleaseSegPool(EMjCameraMode::InstanceSegmentation, CamA);
	TArray<UPrimitiveComponent*> Snapshot;
	Viz->GetSegPoolSiblings(EMjCameraMode::InstanceSegmentation, Snapshot);
	TestTrue(TEXT("pool still alive after one release"), Snapshot.Num() > 0);

	// Final release — pool should be destroyed.
	Viz->ReleaseSegPool(EMjCameraMode::InstanceSegmentation, CamB);
	Viz->GetSegPoolSiblings(EMjCameraMode::InstanceSegmentation, Snapshot);
	TestEqual(TEXT("pool empty after last release"), Snapshot.Num(), 0);

	S.Cleanup();
	return true;
}

// ============================================================================
// URLab.Camera.SegMode_WiresShowOnlyListFromPool
//   A seg camera at SetStreamingEnabled(true) configures its CaptureComponent:
//   PRM_UseShowOnlyList, CaptureSource = SCS_BaseColor, ShowOnlyComponents
//   populated from the pool.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjCameraSegWiresShowOnly,
	"URLab.Camera.SegMode_WiresShowOnlyListFromPool",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMjCameraSegWiresShowOnly::RunTest(const FString& Parameters)
{
	FMjUESession S;
	if (!S.Init())
	{
		AddError(FString::Printf(TEXT("FMjUESession::Init failed: %s"), *S.LastError));
		return false;
	}

	if (S.Manager && S.Manager->DebugVisualizer)
	{
		S.Manager->DebugVisualizer->InitializeOverlayMaterial();
	}

	UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	UStaticMeshComponent* ChildMesh = NewObject<UStaticMeshComponent>(S.Robot, TEXT("GeomChildMesh"));
	ChildMesh->SetStaticMesh(CubeMesh);
	ChildMesh->RegisterComponent();
	ChildMesh->AttachToComponent(S.Geom, FAttachmentTransformRules::KeepRelativeTransform);

	UMjCamera* Cam = NewObject<UMjCamera>(S.Robot, TEXT("SegCam"));
	Cam->CaptureMode = EMjCameraMode::InstanceSegmentation;
	Cam->RegisterComponent();
	Cam->AttachToComponent(S.Body, FAttachmentTransformRules::KeepRelativeTransform);
	Cam->SetStreamingEnabled(true);

	if (!TestNotNull(TEXT("capture component"), Cam->CaptureComponent))
	{
		S.Cleanup();
		return false;
	}
	TestEqual(TEXT("capture source"),
		(int32)Cam->CaptureComponent->CaptureSource,
		(int32)ESceneCaptureSource::SCS_FinalToneCurveHDR);
	TestEqual(TEXT("primitive render mode"),
		(int32)Cam->CaptureComponent->PrimitiveRenderMode,
		(int32)ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList);
	TestTrue(TEXT("ShowOnlyComponents populated"),
		Cam->CaptureComponent->ShowOnlyComponents.Num() > 0);

	Cam->SetStreamingEnabled(false);
	TestEqual(TEXT("ShowOnlyComponents cleared on disable"),
		Cam->CaptureComponent->ShowOnlyComponents.Num(), 0);

	S.Cleanup();
	return true;
}

// ============================================================================
// URLab.Camera.SegMode_RecoversFromEarlyEmptyPool
//   BeginPlay may enable cameras before articulation geometry is bound. An
//   active segmentation camera must repopulate its ShowOnly list once the
//   geometry becomes available.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjCameraSegRecoversFromEarlyEmptyPool,
	"URLab.Camera.SegMode_RecoversFromEarlyEmptyPool",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMjCameraSegRecoversFromEarlyEmptyPool::RunTest(const FString& Parameters)
{
	FMjUESession S;
	if (!S.Init())
	{
		AddError(FString::Printf(TEXT("FMjUESession::Init failed: %s"), *S.LastError));
		return false;
	}

	if (S.Manager && S.Manager->DebugVisualizer)
	{
		S.Manager->DebugVisualizer->InitializeOverlayMaterial();
	}

	UMjCamera* Cam = NewObject<UMjCamera>(S.Robot, TEXT("EarlySegCam"));
	Cam->CaptureMode = EMjCameraMode::SemanticSegmentation;
	Cam->RegisterComponent();
	Cam->AttachToComponent(S.Body, FAttachmentTransformRules::KeepRelativeTransform);
	Cam->SetCameraEnabled(true);
	TestEqual(TEXT("initial ShowOnly list is empty"),
		Cam->CaptureComponent->ShowOnlyComponents.Num(), 0);

	UStaticMesh* CubeMesh =
		LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (!TestNotNull(TEXT("engine cube mesh"), CubeMesh))
	{
		S.Cleanup();
		return false;
	}
	UStaticMeshComponent* ChildMesh =
		NewObject<UStaticMeshComponent>(S.Robot, TEXT("LateGeomChildMesh"));
	ChildMesh->SetStaticMesh(CubeMesh);
	ChildMesh->RegisterComponent();
	ChildMesh->AttachToComponent(
		S.Geom, FAttachmentTransformRules::KeepRelativeTransform);

	Cam->TryRefreshPendingSegmentationPool();
	TestTrue(TEXT("active seg camera repopulates ShowOnly list"),
		Cam->CaptureComponent->ShowOnlyComponents.Num() > 0);

	Cam->SetCameraEnabled(false);
	S.Cleanup();
	return true;
}

// ============================================================================
// URLab.Camera.NonSegMode_HidesSiblingPool
//   A Real-mode camera and an InstanceSeg camera coexist: the Real camera's
//   HiddenComponents list includes the seg pool siblings.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMjCameraNonSegHidesSiblings,
	"URLab.Camera.NonSegMode_HidesSiblingPool",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMjCameraNonSegHidesSiblings::RunTest(const FString& Parameters)
{
	FMjUESession S;
	if (!S.Init())
	{
		AddError(FString::Printf(TEXT("FMjUESession::Init failed: %s"), *S.LastError));
		return false;
	}

	if (S.Manager && S.Manager->DebugVisualizer)
	{
		S.Manager->DebugVisualizer->InitializeOverlayMaterial();
	}

	UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	UStaticMeshComponent* ChildMesh = NewObject<UStaticMeshComponent>(S.Robot, TEXT("GeomChildMesh"));
	ChildMesh->SetStaticMesh(CubeMesh);
	ChildMesh->RegisterComponent();
	ChildMesh->AttachToComponent(S.Geom, FAttachmentTransformRules::KeepRelativeTransform);

	// Start the seg camera first so the pool exists when the Real camera subscribes.
	UMjCamera* Seg = NewObject<UMjCamera>(S.Robot, TEXT("SegCam"));
	Seg->CaptureMode = EMjCameraMode::InstanceSegmentation;
	Seg->RegisterComponent();
	Seg->AttachToComponent(S.Body, FAttachmentTransformRules::KeepRelativeTransform);
	Seg->SetStreamingEnabled(true);

	UMjCamera* Real = NewObject<UMjCamera>(S.Robot, TEXT("RealCam"));
	Real->CaptureMode = EMjCameraMode::Real;
	Real->RegisterComponent();
	Real->AttachToComponent(S.Body, FAttachmentTransformRules::KeepRelativeTransform);
	Real->SetStreamingEnabled(true);

	if (!TestNotNull(TEXT("real capture component"), Real->CaptureComponent))
	{
		S.Cleanup();
		return false;
	}
	const int32 ExpectedHidden = Seg->CaptureComponent->ShowOnlyComponents.Num();
	TestEqual(TEXT("real cam hides seg siblings"),
		Real->CaptureComponent->HiddenComponents.Num(), ExpectedHidden);

	S.Cleanup();
	return true;
}
