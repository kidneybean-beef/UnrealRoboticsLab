# Depth Camera Feed Switching

## Problem

RGB camera feeds followed articulation changes, but one secondary articulation's
depth camera remained black. Its initial Vulkan GPU readback was left pending
indefinitely, so the camera rejected every subsequent readback request.

## Change

- Each depth feed now owns a uniquely named transient preview texture.
- New preview textures start with initialized opaque-black pixels.
- Binding a camera resets the depth frame buffer and sequence state.
- A depth readback that remains pending for more than 120 engine frames is
  cancelled and restarted without rebuilding the render target or publishers.
  This recovers late-spawned secondary cameras whose initial Vulkan fence never
  becomes ready.
- Camera labels use each component's MJCF name and fall back to its Unreal
  component name only when the MJCF name is empty.

Readback lifecycle remains owned by `UMjCamera::TickComponent`. The dashboard
only copies completed frames; it does not submit or poll GPU readbacks.

## Maintenance Notes

Camera discovery remains dynamic through
`SelectedArticulation->GetComponents<UMjCamera>()`. Do not introduce
robot-specific names such as `front_rgb` or `front_depth`; Go2, humanoid, and
custom articulations must use the same path.

Depth preview state belongs to one `UMjCameraFeedEntry` binding. Any future
widget reuse must call `UnbindCamera()` or perform the same frame-sequence and
texture reset before changing its source camera.
