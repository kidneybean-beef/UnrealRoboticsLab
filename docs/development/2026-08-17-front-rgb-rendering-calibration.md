# Front RGB Rendering and Calibration

## Context

Robot-mounted `Real` cameras must remain independent sensors, but their lighting
and anti-aliasing should follow normal Unreal rendering closely enough for
visual evaluation. MuJoCo also defines `fovy` vertically, while Unreal's
`SceneCaptureComponent2D::FOVAngle` is horizontal. Passing the value through
unchanged distorted every nonsquare camera and made downstream calibration
incorrect.

## Rendering Decisions

- Removed the `BeginPlay` copy of the first enabled `PostProcessVolume`.
  Unreal now performs its normal location-aware volume blend for each capture,
  including bounds, priority, and blend weight.
- `Real` now uses the independent `SCS_FinalColorLDR`, `RTF_RGBA8_SRGB`,
  `bgra8_srgb` path. `TargetGamma` is unset so the sRGB render target, rather
  than the editor display gamma, defines the wire contract. Main-view-family
  inheritance remains out of scope.
- Kept URLab's explicit project GI, reflection, and Lumen cache restoration,
  but only fills settings not already overridden on the camera component.
- Kept anti-aliasing under the underlying Scene Capture component's native
  **Advanced Show Flags**. An initial wrapper property and global view-extension
  override were removed after proving that they duplicated UE controls and did
  not cause the observed black-frame regression. Motion blur remains disabled.
- The black frame was traced to an authored camera-only `Manual` exposure
  override in the Go2 Blueprint. UE applies location-aware world volumes first
  and component post-process overrides afterward, so the camera override won
  over the map's unbound volume. Camera assets must leave exposure overrides
  unset when viewport-style exposure is desired.

## Projection Contract

`fovy` remains the public MuJoCo vertical FOV. URLab computes Unreal's horizontal
FOV from the active resolution:

```text
hfov = 2 * atan(tan(fovy / 2) * width / height)
```

The conversion is applied on registration, MJCF import, streaming startup, and
editor changes. Invalid resolutions prevent streaming; perspective FOV is kept
inside Unreal's safe range. Every camera mode uses the same projection helper,
so RGB, depth, semantic, and instance captures stay aligned.

## Downstream Calibration

Both URLab_Bridge ROS2 publishers now derive a centered square-pixel pinhole
model from the advertised resolution and vertical `fovy`. They publish zero
distortion, identity rectification, and populated `K`/`P` matrices. Invalid
metadata is rejected before camera publishing starts instead of emitting a
plausible but false `CameraInfo`.

The image payload contract is display-ready. Current `Real` frames are
`bgra8_srgb`; transfer-aware consumers reorder channels only. They retain the
legacy linear-to-sRGB conversion branch for older `bgra8_linear` producers.
