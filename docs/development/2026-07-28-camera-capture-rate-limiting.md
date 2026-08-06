# Camera Capture Rate Limiting

## Context

`UMjCamera` previously enabled `USceneCaptureComponent2D::bCaptureEveryFrame`.
Camera rendering therefore followed the UE frame rate, while GPU readbacks were
requested independently on every component tick. Client-side stream limits could
reduce encoding and network traffic, but could not reduce URLab's render cost.

## Change

- Added `UMjCamera::CaptureRateHz`, exposed under
  `MuJoCo > Camera > Streaming`, with a default of 30 Hz.
- Disabled `bCaptureEveryFrame` and movement-triggered captures.
- `TickComponent` now schedules scene capture and GPU readback together at the
  configured rate.
- The capture scheduler submits at most one capture per game tick and does not
  submit catch-up bursts after a slow frame. GPU transfer overlap is handled by
  the separate camera readback pipeline.
- Streaming still produces one immediate frame when enabled.
- Non-segmentation hidden-component synchronization now runs at capture time.

## Compatibility

The preview, ZMQ, SHM, and bridge `include_cameras` paths continue to share the
same camera lifetime and latest-frame buffer. Existing cameras use the 30 Hz
default; individual camera components can select another rate in Blueprint or
actor details without changing bridge launch arguments.

## Coverage

`URLab.Camera.RealMode_ConfiguresFinalColorBGRA` now verifies that streaming uses
explicit captures and that the default capture rate is 30 Hz. The complete
`URLab.Camera` automation group covers the surrounding RGB, depth, segmentation,
mode-switching, and preview/network behavior.
