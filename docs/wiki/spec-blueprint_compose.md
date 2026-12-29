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
"EventGraph"), variables ([{name, type, default_value?, is_exposed?, category?}]),
functions ([{name}]), nodes, connections.

nodes: [{name, class, params?, pin_values?, pin_text_values?}]. Common classes: Event,
CustomEvent, CallFunction, Branch, Sequence, VariableGet, VariableSet, SpawnActor, CastTo,
Timeline (params.timeline_name), UK2Node_MacroInstance (params.macro_path), AddDelegate/BindEvent
(params.delegate_name + optional params.delegate_class; RemoveDelegate/UnbindEvent and
ClearDelegate/UnbindAllEvents take the same params), CreateDelegate/CreateEvent
(params.function_name — bare name, not Class.Function). ForEach is UK2Node_MacroInstance with params.macro_path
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
    variables=[{"name": "Health", "type": "float", "default_value": "100.0", "is_exposed": True}],
    nodes=[{"name": "BeginPlay", "class": "Event", "params": {"function_name": "Actor.ReceiveBeginPlay"}},
           {"name": "PrintHealth", "class": "CallFunction", "params": {"function_name": "KismetSystemLibrary.PrintString"},
            "pin_values": {"InString": "Actor spawned!"}}],
    connections=[{"from": "BeginPlay.then", "to": "PrintHealth.execute"}])

Safe update mode:
blueprint_compose(mode='update', asset_path='/Game/BP_X.BP_X', patch={...})
Updates other than `prune_island` and `retire_entries` use the normal reviewed patch flow.
`prune_island` and `retire_entries` are complete-approval migrations: their previews must be
complete and fit the response budget, and their applies require the validation hash from a
reviewed preview containing the exact approved GUID set, then use a bounded preflight
followed by one one-shot apply; an initial partition preview hash is not sufficient. If the
apply result is ambiguous, perform readback reconciliation and re-preview before any retry.
The MCP boundary refuses `limit`, `cursor`, `offset`, and `page` on every `graph.apply_patch` before dispatch.
The facade adds `asset_path` and sends `patch` unchanged, so native validation remains
authoritative for remaining patch-envelope fields:
  {'patch_id': <uuid>, 'target': {'graph_ref'|'implementation': ...},
   'expected_fingerprint': <graph.get_authoring_context fingerprint>, 'nodes': [],
   'connections': [], 'pin_updates': [], 'dry_run': true, 'compile': true, 'save': false,
   'allow_noop': false, 'expected_validation_hash': <from a matching preview>}
Legacy update fields (nodes, connections, variables, functions, expected_fingerprint, ...)
are refused in update mode; the legacy batch update route was removed and is never a
fallback.
```
