# UE 5.8.1 Build Compatibility

## Context

Building `MyProject3Editor` with `/sata/app/UnrealEngine-bin-5.8.1` exposed
two compatibility issues before the plugin could load in the 5.8 editor.

The project targets were still pinned to UE 5.7 build settings. UE 5.8 rejects
that editor target configuration because it changes warning-level build
properties while sharing build products with `UnrealEditor`.

UE 5.8 also changes `FJsonObject::Values` key storage from direct `FString`
keys to shared string keys. Code that iterated raw JSON maps and passed
`Pair.Key` into `FString` APIs no longer compiled.

## Change

- Updated `MyProject3.Target.cs` and `MyProject3Editor.Target.cs` to
  `BuildSettingsVersion.V7` and `EngineIncludeOrderVersion.Unreal5_8`.
- Added local JSON-key conversion helpers in the bridge msgpack packer and RPC
  dispatcher before passing JSON map keys into URLab's `FString`-based data
  structures.
- Rewrote a one-iteration editor manager lookup loop as a direct iterator
  check to satisfy UE 5.8's stricter unreachable-code diagnostic.

## Maintenance Notes

Keep URLab's internal bridge structures on `FString`; only convert at the JSON
boundary. This keeps the wire protocol and existing Python bridge behavior
unchanged while allowing UE's JSON object implementation to evolve.

The target-file change belongs to the host project, not the plugin module. If
the plugin is copied into another UE 5.8 project, that project may need the same
target setting update.
