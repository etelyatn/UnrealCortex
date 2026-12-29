---
domains: anim, sequencer
---
# Animation and Level Sequences

## Use it for
Inspect skeletal animation and author notifies, curves, sections and sockets; author Level
Sequences.

## Example
```
anim_cmd(command="get_sequence_info", params={"asset_path": "/Game/Anim/AS_Run"})
sequencer_cmd(command="get", params={"asset_path": "/Game/Cine/LS_Intro"})
sequencer_cmd(command="add_binding", params={"asset_path": "/Game/Cine/LS_Intro",
    "actor": "Door", "expected_fingerprint": <from get>})
sequencer_cmd(command="validate", params={"asset_path": "/Game/Cine/LS_Intro"})
```

## Traps
- `anim` authoring is per family: call only commands listed by `core.capabilities {domain:"anim"}`.
- `sequencer.create` saves by default; other animation and sequencer edits need `save: true` or
  `core.save_asset`. Run `validate` before saving.
- Every sequencer frame input needs `time_unit` (`tick` or `display`); conversion is exact, never
  rounded, and readback reports both.
- Event keys call an existing UFUNCTION on the bound object; give `payload` a value for every
  parameter. Material tracks need a component binding.
- `play`, `pause` and `set_playback_time` need `sequencer.open` and never edit the asset.
- Adding a camera cut track puts it at master index 0 and shifts the others: read again.
- Transform `rotation` is `[pitch, yaw, roll]`.
- Nothing removes bindings, tracks, sections or keys: see [run-python](run-python.md).
