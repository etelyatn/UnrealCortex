---
domains: metasound
---
# MetaSound

## Use it for
MetaSound Sources and Patches: nodes, connections, graph inputs and outputs, audition.

## Example
```
metasound_cmd(command="create_source", params={"asset_path": "/Game/Audio/MS_Beep"})
metasound_cmd(command="get_graph", params={"asset_path": "/Game/Audio/MS_Beep"})
metasound_cmd(command="add_node", params={"asset_path": "/Game/Audio/MS_Beep",
    "nodes": [{"class": "UE.Sine.Audio"}],
    "expected_fingerprint": <from get_graph>, "dry_run": true})
metasound_cmd(command="compile", params={"asset_path": "/Game/Audio/MS_Beep"})
metasound_cmd(command="audition", params={"asset_path": "/Game/Audio/MS_Beep", "seconds": 1})
```

## Comes back
`compile` reports diagnostics naming the node and pin. `audition` plays a Source for a bounded
window and reports `generator_created`.

## Traps
- A new Source does not compile or audition until its audio output is connected.
- `create_source` and `create_patch` save by default. Edits take the `fingerprint` from
  `get_graph` and default `save` to false.
- Node classes are `Namespace.Name[.Variant]` or a unique bare name.
- Nothing removes a node or an edge, and `connect` refuses an occupied input: use `dry_run` first.
- An editor without an audio system (`-nosound`, commandlet) refuses `audition`.
