# Vulkan Depth Camera Readback

## Context

Adding a depth camera alongside an RGB camera crashed UE 5.7 on Vulkan while
URLab was streaming the depth render target. Multiple cameras were configured
correctly; the failure occurred during CPU readback of the depth frame.

## Root Cause

Depth cameras render to `PF_R32_FLOAT`. `UMjCamera::RequestReadback()` passed
that texture to the `FLinearColor` overload of `ReadSurfaceData`. UE's Vulkan
RHI does not implement conversion from `VK_FORMAT_R32_SFLOAT` to
`FLinearColor`, and asserts in `VulkanRenderTarget.cpp`.

## Change

Depth cameras now use `FRHIGPUTextureReadback` to preserve the render target's
native float32 format. The render thread polls the GPU fence, locks the staging
texture only when ready, and copies rows using the returned row pitch. RGB and
segmentation cameras retain the existing BGRA8 `ReadSurfaceData` path.

The dashboard depth preview now reuses the camera's completed float32 frame.
Previously it performed a second synchronous `ReadLinearColorPixels` call,
which reached the same unsupported Vulkan conversion independently of the
network-streaming path. Preview and bridge consumers receive separate snapshots
so neither consumes the other's frame.

Stopping a depth stream cancels and deletes its pending readback on the render
thread, keeping render-resource lifetime ordered with queued commands. The
cancellation path waits for the GPU copy but deliberately does not map the
staging texture: Vulkan may return a null staging pointer while PIE render
resources are being torn down, and cancelled frames do not need CPU pixels.
It uses `SubmitAndBlockUntilGPUIdle()` rather than the readback fence because an
immediate PIE stop can occur before Vulkan assigns that fence a submission sync
point.

## Compatibility

The depth transport remains a row-major array of single-channel `float32`
pixels. No ZMQ, shared-memory, camera configuration, or Blueprint API changes
are required.
