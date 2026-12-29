---
domains: blueprint
---
# blueprint_compose

```text
mode='create' (default) creates a new Blueprint in one stop-on-error batch: variables,
functions, graph nodes, pin values and connections. A partial asset is deleted when a step
fails; this is recovery, not an atomic transaction. Fields: name, path, type (Actor,
Component, Interface, FunctionLibrary — Widget Blueprints use widget_compose), parent_class
(optional C++ class path, e.g. "/Script/Engine.Character"), graph_name (default
"EventGraph"), variables ([{name, type, default_value?, category?}]),
functions ([{name}]), nodes, connections.

nodes: [{name, class, params?, pin_values?, pin_text_values?}]. Common classes: Event,
CustomEvent, CallFunction, Branch, Sequence, VariableGet, VariableSet, SpawnActor, CastTo,
Timeline (params.timeline_name; Actor-based only; created with no tracks), AddDelegate/BindEvent
(params.delegate_name + optional params.delegate_class; RemoveDelegate/UnbindEvent and
ClearDelegate/UnbindAllEvents take the same params), CreateDelegate/CreateEvent
(params.function_name — bare name, not Class.Function). ForEach is MacroInstance with params.macro_path
"/Engine/EditorBlueprintResources/StandardMacros.StandardMacros:ForEachLoop". pin_text_values is a map keyed by pin
name: {"InText": {"type": "FText", "source_kind": "string_table", "value": "Pay",
"string_table": {"table_id": "/Game/UI/ST_UI.ST_UI", "key": "Mail.Button.Pay"}}}.

connections: [{from: "NodeName.PinName", to: "NodeName.PinName"}] (e.g. "BeginPlay.then" ->
"PrintString.execute"). Common pin names: Event outputs "then"; CallFunction inputs
"execute", outputs "then"; Branch "Condition"/"True"/"False"; Sequence "then_0",
"then_1", ...; VariableGet output is the variable name; VariableSet inputs "execute" +
variable name, outputs "then"; AddDelegate/RemoveDelegate inputs "self" (Target) and
"Delegate" (Event); CreateDelegate inputs "self" (Object), outputs "OutputDelegate".
Self-context delegates (no delegate_class) require a pre-compiled Blueprint.

Example:
  blueprint_compose(name="BP_HealthActor", path="/Game/Blueprints/",
    variables=[{"name": "Health", "type": "float", "default_value": "100.0"}],
    nodes=[{"name": "BeginPlay", "class": "Event", "params": {"function_name": "Actor.ReceiveBeginPlay"}},
           {"name": "PrintHealth", "class": "CallFunction", "params": {"function_name": "KismetSystemLibrary.PrintString"},
            "pin_values": {"InString": "Actor spawned!"}}],
    connections=[{"from": "BeginPlay.then", "to": "PrintHealth.execute"}])

Safe update mode:
blueprint_compose(mode='update', asset_path='/Game/BP_X.BP_X', patch={...})
The facade adds `asset_path` and sends `patch` to `graph.apply_patch` unchanged; that command's
schema lists the envelope. `prune_island`, `retire_entries` and `replace_call_output` are
complete-approval migrations: the preview must be complete, and one apply takes its validation
hash. If the result is ambiguous, read back and preview again before any retry. `limit`, `cursor`,
`offset` and `page` are refused on every `graph.apply_patch`. Legacy update fields (nodes,
connections, variables, ...) are refused: there is no fallback.
```
