# Concurrent Multi-Robot Camera Streaming

## Problem

The simulation dashboard treated its selected camera preview as the owner of
the camera's entire capture lifetime. When articulation selection changed,
`UMjCameraFeedEntry::UnbindCamera()` disabled the old camera, including its ZMQ
and shared-memory publishers. As a result, external clients received frames
only from the currently selected robot.

## Change

- `UMjCameraFeedEntry` binds and releases only its dashboard brush.
- `UMjNetworkManager` configures broadcast demand through
  `SetBroadcastEnabled()`.
- Camera capture lifetime is controlled independently through the camera master
  switch.
- `URLab.Camera.TransportToggle_PreservesMasterState` covers the boundary
  between transport configuration and camera lifetime.

## Maintenance Notes

- Do not call `SetStreamingEnabled(false)` merely because a UI preview closes.
- New camera consumers should not assume they own the render target or
  publisher lifetime.
- Network camera identity remains articulation-qualified through its ZMQ topic
  and shared-memory filename, so different robots may use the same local camera
  name safely.
