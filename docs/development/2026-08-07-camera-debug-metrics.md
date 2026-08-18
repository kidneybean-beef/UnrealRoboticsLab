# Camera Debug Metrics

## Context

`CaptureRateHz` controls how often a camera may request a capture, but the
actual delivered frame rate can still be limited by the UE game tick, scene
capture submission, or GPU readback capacity. The existing status line only
reported completed source FPS, which was not enough to identify where frames
were being lost.

## Change

- Added per-camera counters for capture request FPS, accepted readback FPS,
  full-queue readback drop FPS, pending readbacks, and completed source FPS.
- Kept the default camera status compact.
- Added a `Camera Debug Metrics` toggle in the URLab panel. When enabled, camera
  status rows show the detailed counters needed to diagnose capture/readback
  bottlenecks.
- Replaced the fixed three-slot GPU readback capacity with a per-camera
  `ReadbackPipelineCapacity` property and runtime setter. The URLab camera panel
  exposes it as `Readback Slots`.
- Changed the default readback slot count to `5`.
- Added per-camera adaptive readback slots. Auto mode is enabled by default,
  checks every two seconds, grows by one slot when drops or a full pipeline are
  observed, and shrinks by one slot only after ten seconds of stable low-pending
  operation. It shrinks back toward the configured slot count, not below it.
  Slots are clamped to `1..8`.
- Added a runtime `Auto Readback Slots` toggle beside each camera in the URLab
  camera panel.
- Made the URLab camera `Capture Hz` and `Readback Slots` sliders use integer
  values in the panel.
- Exposed the camera performance accessors on `UMjCamera` so Blueprint, UI,
  and tests can inspect the same values.
- Removed camera component tick FPS from the debug status text. UE frame timing
  remains available through `stat fps`.
- Guarded GPU readback startup against newly created render targets whose RHI
  texture is not valid yet. Those frames are skipped and retried on the next
  camera tick instead of enqueueing a render-thread copy with a null texture.

## Notes

The metrics are diagnostic only. They do not change capture scheduling,
ZMQ/SHM broadcasting, or camera enable/disable behavior. Increasing readback
slots can improve completed source FPS when `Pending` stays full and readback
drops are nonzero, but it also keeps more GPU staging resources in flight.
Auto mode keeps this bounded by increasing only under pressure and decreasing
slowly after sustained stability. The configured slot count acts as the
per-camera baseline, so a camera set to `5` can grow above `5` and later return
to `5`. The status row is the live source for the current tuned slot count; the
manual slider keeps its edited value.

The RenderCore `CreateRenderTarget` assertion seen after enabling `front_rgb`
was caused by this invalid-RHI-texture window. The adjacent `step` RPC log lines
only show normal Python policy traffic around the same frame; they are not the
root cause of that assertion.

## Coverage

`URLab.Camera.CaptureRate_StatusAndSourceFps` verifies the compact status,
debug status text, metric counters, readback pipeline capacity reporting, and
runtime readback capacity clamping.

`URLab.Camera.AutoReadbackSlots_AdjustsConservatively` verifies the default
slot count, default auto mode, drop-driven growth, slow stable shrink, and
manual-mode behavior. It also verifies that auto mode preserves the configured
baseline slot count.

`URLab.Camera.Readback_SkipsMissingRhiTexture` covers the safe skip path for a
camera whose render target exists but cannot yet provide a valid RHI texture.
