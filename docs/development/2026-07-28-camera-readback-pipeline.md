# Camera GPU Readback Pipeline

## Context

Camera rendering and CPU delivery were serialized through one pending readback.
At approximately 28 UE frames per second, a transfer completing every second
frame limited the bridge source stream to approximately 14 frames per second.
The capture-rate setting could cap work but could not remove that serialization.

## Change

- Replaced the single pending readback with three asynchronous GPU staging slots.
- RGB and segmentation targets now use `FRHIGPUTextureReadback`, matching the
  non-converting path already required by float-depth targets on Vulkan.
- Scene capture follows `CaptureRateHz` independently of readback completion.
- Completed slots publish through the existing preview, ZMQ, SHM, and bridge
  latest-frame paths.
- When all three slots are occupied, URLab drops that CPU readback request
  instead of blocking rendering or simulation.
- Streaming teardown cancels every occupied slot before releasing the render
  target.

## Ownership

Each pending slot is one GPU readback object retained until it completes or is
cancelled. GPU resources are locked, copied, released, and deleted on the render
thread; the game thread owns only the slot pointers and completed frame arrays.

## Validation

The headless camera suite covers lifecycle and mode interactions. Actual
overlap, BGRA output, achieved frame rate, and Vulkan synchronization require a
PIE run because NullRHI does not allocate usable camera staging resources.
