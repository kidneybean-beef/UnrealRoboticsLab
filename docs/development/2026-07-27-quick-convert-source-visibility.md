# QuickConvert Source Mesh Visibility

## Problem

Physics-only scene geometry should participate in MuJoCo collision and
segmentation without appearing over the visual environment in RGB, depth, or
the player viewport. Hiding the actor is unsuitable because URLab's generated
segmentation components share that actor.

## Change

The interactive **MuJoCo Quick Convert** context-menu action now asks whether
the selected static mesh components should be hidden in game. Choosing **Yes**
sets `Hidden in Game` on every `UStaticMeshComponent` belonging to actors that
are successfully converted. It does not set the actor's `Hidden In Game`
property, and the source meshes remain visible while editing the level.

The prompt is intentionally limited to the editor context-menu action. The
`add_quick_convert` and `add_quick_convert_many` RPC operations remain
non-interactive so Python scene imports can run unattended.

The visibility edits and component creation share the existing QuickConvert
transaction, so Undo restores both changes together.

## Collision Removal

When the current selection contains one or more QuickConvert actors, the actor
context menu also exposes **Remove MuJoCo Collision**. The command removes each
selected actor's `UMjQuickConvertComponent` in one Undo transaction. It does
not delete actors, static meshes, or change component visibility.

This complements the existing `remove_quick_convert` outliner RPC with an
interactive multi-selection workflow.
