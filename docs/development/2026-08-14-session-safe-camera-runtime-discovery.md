# Session-Safe Camera Runtime Discovery

## Context

The direct ROS2 camera sidecar needs URLab camera ZMQ metadata, but using
`hello` for discovery would replace the active Python controller session. A
camera reader must not affect stepping, policy control, or camera ownership.

## Change

- Added the sessionless, PIE-only `describe_runtime` RPC.
- `describe_runtime` and `hello` now use the same articulation and camera
  metadata serializer. The former returns only runtime metadata; the latter
  retains session creation and optional model/assets behavior.
- Camera metadata includes mode, resolution, FOV, depth range, capture state,
  ZMQ configuration/activity, wire payload encoding, ROS encoding, endpoint,
  and topic.
- Runtime resolution is taken from the active ZMQ payload worker first, then
  the live render target. The authored MJCF `resolution` array is only a
  fallback because inherited cameras may leave that optional override empty.
- The dispatcher handles `describe_runtime` before normal session validation
  and exposes it through `meta` as `runtime / manager_required`.

## Maintenance Notes

`describe_runtime` must stay read-only. Do not add session IDs, model payloads,
camera enable/disable, controller configuration changes, or stepping behavior to
this endpoint. Camera power remains owned by URLab UI, Blueprint, or the active
controller session.
