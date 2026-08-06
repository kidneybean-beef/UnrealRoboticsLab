# Physics Snapshot Component Race

## Problem

Starting PIE after adding segmentation cameras could crash while the robot
Blueprint was being reconstructed. The log reported that an actor component
`TSparseArray` changed during ranged iteration. The iteration came from
`BuildStepObservations()` on the MuJoCo worker thread while the game thread was
registering camera and segmentation components.

## Change

- Cached `UMjTwistController` during `AMjArticulation::PostSetup()`, before the
  physics worker starts.
- Changed snapshot observation generation to use the cached twist controller.
- Replaced live sensor and body component scans with the immutable MuJoCo ID
  maps already built by `PostSetup()`.
- Extended observation-level coverage for the cached `twist` and `actions`
  fields.

## Constraint

Physics-thread snapshot code must not call `AActor::GetComponents()` or
`FindComponentByClass()`. Component discovery belongs on the game thread;
worker threads may only consume caches that are complete before simulation
starts and remain immutable for that run.
