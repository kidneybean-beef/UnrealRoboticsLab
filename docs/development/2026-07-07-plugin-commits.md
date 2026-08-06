# Development Log: Plugin Commits on 2026-07-07

This note records the intent and maintenance implications of three URLab plugin
commits made on branch `dev`. It is written for future developers who need to
modify the same areas without re-learning the original debugging path.

## Commit Stack

```text
6565156 feat(outliner): add batched QuickConvert RPC
b49f7ab feat(go2): add standup controller
1dc576a fix(editor): skip SHM RPC in commandlets
```

The commits are independent enough to review separately:

- `1dc576a` is an editor commandlet stability fix.
- `b49f7ab` adds a Go2-specific controller component.
- `6565156` adds a new outliner RPC while preserving the old QuickConvert RPC.

## 1dc576a: Commandlet SHM Guard

### Why It Exists

Editor commandlets and unattended automation should not open the live shared
memory RPC transport. Those processes only need the ZMQ bridge path used by test
and client RPCs. Opening SHM from commandlets can create stale live transport
state and make automation noisier than necessary.

### What Changed

`Source/URLabEditor/Private/MjBridgeServerSubsystem.cpp`

- Includes `Misc/App.h`.
- Starts the bridge server as before.
- Skips `Server->EnsureShmBound()` when `FApp::IsUnattended()` or
  `IsRunningCommandlet()` is true.
- Logs the skip so commandlet startup behavior is visible in UE logs.

### When Editing This Area

Keep the startup split explicit:

- Normal editor sessions should still bind SHM.
- Unattended editor commandlets should not bind SHM.
- ZMQ startup should remain unaffected for both paths.

If later tests require SHM in a commandlet, prefer adding a clear config switch
instead of removing this guard.

## b49f7ab: Go2 Standup Controller

### Why It Exists

The imported Go2 can settle on the ground first, then transition to a stable
standing pose. A raw PD enable at BeginPlay is abrupt and can make the robot
jump, flip, or fight the initial drop. The controller gives the level a simple
component-level way to perform this rest-then-stand sequence.

### What Changed

`Source/URLab/Public/MuJoCo/Components/Controllers/MjGo2StandupController.h`

`Source/URLab/Private/MuJoCo/Components/Controllers/MjGo2StandupController.cpp`

`Source/URLabEditor/Private/Tests/MjGo2StandupControllerTests.cpp`

- Adds a Go2-oriented controller component.
- Supports a rest interval before standing.
- Ramps from the current pose toward a configured stand pose instead of snapping.
- Exposes configuration intended for Blueprint use in startup/reset flows.
- Adds an editor test file for the controller behavior surface.

### When Editing This Area

This controller is intentionally robot-specific. If another quadruped needs the
same behavior, do not silently generalize the Go2 defaults. Prefer one of these:

- Add a new robot-specific controller with explicit defaults.
- Extract only genuinely shared timing/ramp helpers.
- Keep stand pose and joint ordering visible in component configuration.

Be careful with three details:

- Joint ordering must match the imported articulation's actuator order.
- Startup delay should be based on simulation flow, not only UE BeginPlay timing,
  when possible.
- Any policy handoff should avoid a sudden target-position discontinuity.

## 6565156: Batched QuickConvert RPC

### Why It Exists

The MJCF scene importer may create hundreds of static mesh actors. Calling
`add_quick_convert` once per actor made scene import slow and left a visible
window where meshes existed but MuJoCo collision was not yet attached. Starting
simulation during that window could produce apparently random missing-collision
behavior.

The new RPC adds a batch path while keeping the existing single-actor API intact.

### What Changed

`Source/URLabEditor/Private/MjEditorOpHandlers.cpp`

- Adds `HandleAddQuickConvertMany`.
- Registers `add_quick_convert_many` in the editor-only `outliner` namespace.
- Unregisters the new handler during shutdown.
- Reuses `URLabLevelOps::AddQuickConvertSync` for each item so single and batch
  conversion behavior stay identical.

`Source/URLabEditor/Private/Tests/MjLevelOpsTests.cpp`

- Adds `URLab.LevelOps.AddQuickConvertMany`.
- Creates two temporary static mesh actors.
- Includes one missing actor in the batch to verify partial-result behavior.
- Asserts successful actors receive `UMjQuickConvertComponent`.

`Source/URLabEditor/Private/Tests/MjStepServerTests.cpp`

- Extends the `meta` registry test to assert `add_quick_convert_many` is exposed
  as `editor_only / outliner`.

`docs/python/api.md`

`docs/reference/protocol.md`

- Documents the new client/protocol surface and response shape.

### Request Shape

```json
{
  "op": "add_quick_convert_many",
  "items": [
    {
      "target": "race_track_qc_0001_floor",
      "target_by": "actor_id",
      "static": true,
      "complex_mesh": false,
      "coacd_threshold": 0.05,
      "driven_by_unreal": false,
      "friction": [0.5, 0.005, 0.0001]
    }
  ]
}
```

### Reply Shape

```json
{
  "op": "add_quick_convert_many_ok",
  "requested": 236,
  "converted": 236,
  "failed": 0,
  "requires_pie_restart": false,
  "results": [
    {
      "index": 0,
      "target": "race_track_qc_0001_floor",
      "ok": true,
      "actor_name": "race_track_qc_0001_floor"
    }
  ]
}
```

### Failure Semantics

The batch handler uses partial-result mode:

- It attempts every item.
- It does not roll back successful conversions.
- It increments `failed` for invalid items or missing actors.
- It records per-item errors in `results`.

The importer should treat `failed > 0` as an import error, but the RPC itself
still reports all successes and failures in one response.

### When Editing This Area

Preserve these invariants:

- `add_quick_convert` remains unchanged for compatibility.
- Batch conversion must continue to call `URLabLevelOps::AddQuickConvertSync`.
- Per-item friction and conversion options must remain item-specific.
- The `meta` registry should expose the batch op in the same namespace/category
  as the single op.
- Partial failures should be observable without stopping the rest of the batch.

If you add new QuickConvert options, update both the single and batch pathways,
then update the Python/protocol docs together.

## Verification Used

After the commits were created, the plugin repo was clean and the editor target
built successfully:

```text
/sata/app/UnrealEngine-bin-5.7.4/Engine/Build/BatchFiles/Linux/Build.sh \
  MyProject3Editor Linux Development \
  -Project=/sata/axin/UE_projects/MyProject3/MyProject3.uproject

Result: Succeeded
```

Before committing the batch RPC, focused UE automation logs also showed success
for:

- `URLab.LevelOps.AddQuickConvertMany`
- `URLab.StepServer.MetaOpReturnsRegistry`

UE commandlet invocations may exit with code `1` when `-TestExit` triggers
`RequestExit(1)`. In that case, use the saved UE log's automation result line as
the source of truth.

## Practical Follow-Up Notes

For large MJCF scenes, the intended flow is:

1. Spawn/import all static mesh actors.
2. Send one `add_quick_convert_many` RPC with every collidable actor.
3. Wait for the final import summary before starting MuJoCo/PIE.

If a scene still shows missing collisions after this change, first check whether
the importer received `failed > 0`. If not, inspect the actor names and the
QuickConvert component state before assuming MuJoCo collision generation failed.
