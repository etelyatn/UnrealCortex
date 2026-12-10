# Issue 343 design: Blueprint editing tools — path-form, null-value and selector consistency

**Request:** [UnrealCortex#343](https://github.com/etelyatn/UnrealCortex/issues/343). Six small inconsistencies that each cost a retry while migrating Blueprints to native parents.

## 1. `graph.apply_patch` validation hash covers the edit only

The preview hash is built from the normalized request, which carries the execution flags `compile` and `allow_noop`. A preview taken with `compile: true` therefore cannot authorize the same edit applied with `compile: false`.

**Decision:** the hash commits to the edit and the live fingerprint, never to execution policy. A new `ComputePatchValidationHash` copies the normalized request without `compile`, `allow_noop` (and never includes `save`, which is not normalized today), appends the live `graph_authoring_hash` and the engine/schema tag, and hashes that. Every shell (authoring and the six migration shells) uses it, so their duplicated digest blocks collapse into one helper. `compile`, `allow_noop` and `save` remain ordinary request fields and are echoed unchanged.

The mismatch refusal names `expected_validation_hash` and states that preview and apply must carry the same edit; it remains `STALE_PRECONDITION`, so a real edit or graph change is still refused.

## 2. `graph.add_node` accepts an agreeing `owner_class` and combined selector

`FCortexGraphSymbolResolver::ParseMemberSelector` refuses `owner_class` whenever the member field contains a dot, and compares `owner_class` / `variable_class` / `delegate_class` by raw string. Both refusals reject equivalent declarations spelled differently (short name vs path, `/Game/BP.BP` vs `/Game/BP.BP_C`) and reject the natural "inherited function" request that names the owner twice.

**Decision:**

- A supplied owner class and a combined selector are accepted when they resolve to the same `UClass`; the selector's member name is used. Different classes stay `INVALID_FIELD` with a message naming both parameters and values.
- `owner_class` vs `variable_class` / `delegate_class` conflicts use class equivalence, not string equality.
- Combined-selector parse failures name the offending field (`function_name`, `variable_name`, `delegate_name`).

This applies to `graph.add_node` params and to `apply_patch` node params, which share the resolver.

## 3. Either path form works for class resolution

- `impact_analysis` routes to `reflect.find_usages`, whose `FindClassByName` resolves a `/Game/...` path only through `LoadObject<UBlueprint>`; a generated-class path (`...BP_Foo.BP_Foo_C`) therefore fails.
- `blueprint.add_interface` / `blueprint.remove_interface` resolve `interface_path` through `ResolveInterfaceClass`, which calls `LoadObject<UBlueprint>` on the raw path. A package path without an object name (`/Game/Blueprints/BPI_Foo`, exactly what the Content Browser shows) fails, while the `_C` form works.

**Decision:** both resolvers accept every form of the same class:

| Form | Example |
|---|---|
| package path | `/Game/Blueprints/BP_Foo` |
| object path | `/Game/Blueprints/BP_Foo.BP_Foo` |
| generated class path | `/Game/Blueprints/BP_Foo.BP_Foo_C` |
| native class name | `AActor`, `/Script/Engine.Actor` |

Reflect resolves a `_C` path as a `UClass`; both resolvers find the Blueprint asset inside the package for a package path (loading the package when it is on disk), so a renamed asset whose package name no longer matches still resolves without a warning. A Blueprint object path is resolved by its exact object name and a wrong name is refused instead of falling back to another asset in the package. Failure messages name the parameter and list the accepted forms (also satisfies item 6).

**Follow-up (post-merge slow-model review, S-1):** the trailing `_C` is the generated-class convention only when the literal path does not name a Blueprint asset of its own. Both resolvers load the package and try the literal path first, then retry without `_C` only when that fails, so a Blueprint whose asset name ends in `_C` still resolves by its package or object path. The exact `_C` class lookup also loads the package first, so a path that names a Blueprint asset does not emit a `Failed to find object 'Class ...'` warning.

## 4. `"None"` is accepted as a null object/class value

`FCortexSerializer::JsonToProperty` accepts JSON `null` and `""` for object references, but the string `"None"` — the Editor's own text-export form — fails with "package not found". `blueprint.set_class_defaults` surfaces that as `TYPE_MISMATCH`.

**Decision:** in the shared serializer, the exact string `"None"` clears a hard object reference (including `FClassProperty`), a soft object/class reference, and an instanced reference. The interpreter is the one every command uses, so all consumers agree with UE's text export. Other invalid strings still fail, now naming the property and the accepted forms.

## 5. `graph.get_subgraph` summary mode

A 70-node graph exceeds the MCP response budget because every node serializes every pin, including pin defaults. The complete-or-refuse policy then returns `RESPONSE_TOO_LARGE` and names `out_path`/`node_ids`, which is heavier than the read needs.

**Decision:** add `detail: "full" | "summary"` (default `full`, current shape unchanged). `summary` serializes node identity/metadata without pin arrays and, because edges are the lean topology the request needs, includes edges unless the caller passes `include_edges: false`. Container responses echo `detail`. Any other value is refused naming `detail` and the accepted values. The MCP refusal suggestion mentions `detail='summary'`.

No native pagination: the summary form is bounded by the same node selection the caller already owns, and `out_path` remains the complete read.

## 6. Error texts name the parameter

The four refusals above name the offending parameter (`expected_validation_hash`, `owner_class`/the member field, `class_name`/`interface_path`, the property name and `"None"`), matching the issue's request instead of leaving the caller to guess.

## Non-goals

- No change to `graph.add_node` addressing (`graph_name`/`subgraph_path`); `graph_guid` stays refused.
- No pagination for `get_subgraph` and no change to `trace_exec` / `trace_dataflow` shapes.
- No new default behavior: `detail` defaults to `full`, and object/class values other than `"None"` keep their current strictness.
- No change to `impact_analysis` risk scoring or to the Python client's arguments.

## Acceptance

| Criterion | Proof |
|---|---|
| A preview hash authorizes the same edit with a different `compile`/`allow_noop` | `Cortex.Graph.Issue343.PatchHash.ExecutionFlagsIgnored` |
| A changed edit still fails `STALE_PRECONDITION`, naming the hash parameter | same test + existing patch suite |
| `owner_class` + agreeing combined selector accepted; disagreement named | `Cortex.Graph.Issue343.AddNode.SelectorForms` |
| Reflect accepts package/object/`_C` class paths | `Cortex.Reflect.Issue343.ClassPathForms` |
| Interface commands accept package and `_C` paths | `Cortex.Blueprint.Issue343.InterfacePathForms` |
| Class defaults accept `"None"` for object/class properties | `Cortex.Blueprint.Issue343.ClassDefaultsNone`, `Cortex.Core.Serializer.ObjectPropertyNone` |
| `get_subgraph detail=summary` returns nodes+links under the budget; unknown detail refused naming `detail` | `Cortex.Graph.Issue343.GetSubgraph.Summary` |
| Published schema and MCP surface | `GetSupportedCommands`, capabilities cache + fallback, toolkit reference |
