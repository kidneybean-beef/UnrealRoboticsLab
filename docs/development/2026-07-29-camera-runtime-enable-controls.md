# Camera Runtime Enable Controls

## Context

Multi-robot scenes commonly attach RGB, depth, semantic, and instance cameras
to every robot. Capturing all of them continuously spends render and readback
time even when a stream is not currently needed.

## Design

`UMjCamera` now has two levels of configuration:

- `Start Enabled` is the saved per-camera default applied at `BeginPlay`.
- `SetCameraEnabled` is the runtime master switch used by Blueprint, the
  Simulate dashboard, and bridge RPC.

Turning a camera off cancels pending readbacks, releases segmentation pool
membership and the render target, and disables scene capture. Configured
broadcast transports remain bound, so subscribers retain the same endpoint
when the camera is enabled again. The ZMQ worker sleeps on an event while no
frames are queued instead of polling every 2 ms. Shared-memory state remains
idle and stable so local subscribers do not need to remap it.

`BeginPlay` starts configured broadcast transports independently of `Start
Enabled`. A camera with `Start Enabled = false` and `Broadcast to ZMQ = true`
therefore advertises a stable publisher before its first runtime enable. This
prevents an external client from subscribing to an inactive placeholder
endpoint and continuing to receive black frames after capture starts.

Camera endpoint auto-allocation skips URLab's reserved state, control, info, and
RPC ports (`5555`, `5556`, `5557`, and `5559`). Persistent camera publishers
may start before the manager in cooked or offscreen sessions, so successful
startup cannot depend on actor `BeginPlay` ordering.

## Interfaces

The Simulate dashboard adds one enable toggle for every camera on the selected
articulation. Camera lookup is component/MJCF-name based and does not assume
Go2-specific names.

The runtime bridge exposes:

```text
get_camera_enabled(articulation, camera)
set_camera_enabled(articulation, camera, enabled)
```

Both replies report the resolved articulation, camera component name, master
`enabled` state, and active `streaming` state. The camera `enabled` state is
also included in the handshake descriptor.

The existing manager-level `Enable All Cameras` control remains a global
override for debugging and bulk operation.

## Segmentation Startup Ordering

Applying `Start Enabled` from `BeginPlay` can precede articulation `PostSetup`.
At that point semantic and instance cameras can subscribe to an empty sibling
mesh pool because the MuJoCo geoms are not bound yet.

An active segmentation camera now records that early empty result and retries
the pool acquisition once its world-local manager has a compiled model. Empty
shared pools are rebuildable even when the camera is already subscribed. This
repopulates `ShowOnlyComponents` without requiring the user to toggle the
camera off and on.

## Depth Preview Metadata

The camera handshake includes `depth_near_cm` and `depth_far_cm` so browser
and external preview clients can reproduce URLab's fixed depth visualization.
The shared convention maps the configured near distance to black and the
configured far distance to white; clients should not infer a changing range
from each frame.

## Repeated Runtime Toggles

Disabling a camera releases its render target, and enabling it creates a new
one. Dashboard feed brushes previously retained the released target and only
checked whether any brush resource existed, leaving RGB, semantic, and instance
feeds frozen after a second enable.

Each feed now tracks the render-target generation it represents. It clears its
brush while the camera is disabled and rebinds to the recreated target on the
next update. Depth uses the same generation check around its separate preview
texture. Automation covers enable, disable, and re-enable for all four capture
modes.

## Vulkan Readback Retirement

Camera readback uses a three-slot `FRHIGPUTextureReadback` pipeline. Every copy
is submitted through an RDG readback pass. The scene-capture render target is
registered as an external texture, `AddEnqueueCopyPass` declares its `CopySrc`
use, and `SetTextureAccessFinal(..., ERHIAccess::SRVMask)` returns it to the
state established by `SceneCaptureRendering.cpp` and expected by Slate camera
previews.

An earlier implementation issued direct RHI transitions around
`FRHIGPUTextureReadback::EnqueueCopy`. The RDG implementation makes the copy
dependency explicit and avoids guessing the source texture's current access
state. Unreal creates `UTextureRenderTarget2D` resources in `SRVMask`, and
scene capture restores that state after rendering because materials and UI may
sample the output. The readback graph therefore also restores `SRVMask`.

Runtime cancellation now marks an in-flight slot and continues polling it. The
staging texture and fence are deleted only after the copy reports completion.
Final component teardown first flushes queued rendering/RHI work, then drains
the remaining cancelled slots. The first readback is also scheduled by the
normal capture-rate tick instead of during `BeginPlay`, when scene-capture
render state may still be initializing.

Readback completion is polled directly through
`FRHIGPUTextureReadback::IsReady()`. Once a slot is ready, the game thread
queues exactly one render command to lock and copy it. This avoids issuing a
render command for every pending slot on every camera tick, which previously
could delay the fences it was trying to observe when several cameras were
active.

## Post-Debug Cleanup

The dashboard camera feed no longer records a separate preview-enabled state;
binding and unbinding a feed only changes its brush. Camera capture lifetime
remains exclusively controlled by the runtime master switch.

Readback slots are stored directly instead of through one-field request
wrappers. The non-recovering 120-frame stall timer and public pipeline-count
inspection methods were removed. Runtime camera disable still marks in-flight
copies as cancelled, and PIE teardown still drains them before releasing render
resources.

## Device-Loss Investigation Outcome

Both the official and source-built UE 5.7.4 editors reproduced
`VK_ERROR_DEVICE_LOST`. The source build also failed with hardware ray tracing
disabled, all URLab cameras inactive, no policy step traffic, and
`urlab.Camera.GPUReadback=0`. Camera rendering, GPU-to-CPU readback, policy
stepping, ray tracing, and the choice of prebuilt versus source-built editor
are therefore not required for this reproduction.

The `urlab.Camera.GPUReadback` switch remains available as a diagnostic
boundary: value `0` leaves scene-capture previews available but suppresses
GPU-to-CPU readback and external frames; value `1` enables normal readback. It
is not a workaround for the broader Vulkan device loss. The RDG access-state
and teardown changes remain for their independent resource-lifetime
correctness.
