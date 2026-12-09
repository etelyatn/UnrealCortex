# Issue 339: Native migration feedback fixes

## Scope

Reported on UnrealCortex 0.4.54 while moving Actor Blueprint logic into a native parent.

| # | Request | Route |
|---|---|---|
| 1 | `blueprint.adopt_native_member` readback fails for class/object `mappings[].default` | Fix `ValueEquals` to compare the referenced object, not its export spelling |
| 2 | `blueprint.remove_graph` cannot target an overridden native event | Resolve `K2Node_Event` overrides by `EventReference` member name, same target/deletion shape as custom events |
| 3 | `graph.get_subgraph` reports `default_value: "None"` for class/object pins with a selected default | Publish `DefaultObject->GetPathName()` as `default_value` for object/class pins |
| 4 | `blueprint.export_snapshot` marks resolved class defaults `default_incomplete` | Treat `OBJECT_REFERENCE_IDENTITY_ONLY` as complete for snapshot values |
| 5 | `blueprint.compile` batch items need `target`, not `asset_path`; schema unclear | Declare `asset_path` optional and name the batch item shape `{target, expected_fingerprint?}` for `compile` and `save` |
| 6 | Engine conformance loses the Blueprint default before `adopt_native_member` | Document recording the default before the native build and passing `mappings[].default` (command description + toolkit guide) |
| 7 | `graph.apply_patch` placement cannot use `entry`/`result` in a function/interface graph | Resolve unique function terminators as placement anchors for `graph_ref` targets |
| 8 | Clearing a function body through `prune_island` is awkward with macros/shared pure nodes | Use the existing `graph.remove_nodes keep_node_ids` clear-body route; document it and cover the macro/shared-pure case |

## Decisions

1. **Object identity, not text.** `FObjectProperty` (including `FClassProperty`) values are compared through the object's path or name. `Snap.Text` may be the CDO export text (`BlueprintGeneratedClass'/Game/...'`) or the caller's plain path; both normalize to the same reference. Numeric and non-object comparisons stay text-based. No accepted-format change: plain paths, export text and object names all match.
2. **Override events are event terminators.** An override is `UK2Node_Event` with `bOverrideFunction`; the target name is `EventReference.GetMemberName()`. The existing custom-event target/deletion/cascade/hash path is reused. `target.kind` is `event` and `removed.type` is `Event`.
3. **The compiler's value is the reported value.** Object and class pins keep the selected reference in `DefaultObject`; serialization reports that path when present, matching `default_descriptor.path`. Soft references keep their existing `DefaultValue` path storage.
4. **Identity is a complete snapshot value.** For snapshots, `OBJECT_REFERENCE_IDENTITY_ONLY` is expected for every resolved object/class reference. It no longer marks the record `incomplete`; other serializer issues still do. `compare_snapshots` inherits the fix because it only propagates record flags.
5. **Schema matches the handler.** Batch mode already requires `items[].target`; the schema now says so and no longer marks `asset_path` required. Single-target mode is described as requiring `asset_path`; sending both `items` and `asset_path` is refused (`INVALID_FIELD`) instead of silently ignoring the single-target field.
6. **Documentation, not recovery.** The engine owns the conformance compile; the plugin cannot recover a value the engine discarded before the command ran. The existing warning and `default_unverified:` acknowledgement already protect the apply path; the missing piece was the command-level description and the migration guide.
7. **Placement aliases are read-only locators.** For a `graph_ref` target with exactly one `UK2Node_FunctionEntry`/`UK2Node_FunctionResult`, the reserved `entry`/`result` identities are available to `placement.relative_to`. Implementation targets keep their planned-node aliases. Ambiguous graphs still need GUIDs.
8. **No duplicate clear-body command.** `graph.remove_nodes` with `keep_node_ids` naming the entry and result already clears every other node in one transaction, including macro instances and pure nodes shared with other removed nodes. Add the recipe to the command description and the toolkit, and cover it with a test rather than adding a second removal convention.

## Out of scope

- Changing `prune_island` ownership rules or auto-admitting macro instances without `additional_node_guids`.
- Rewriting the engine's conformance behavior or retaining pre-conformance Blueprint defaults automatically.
- Adding rollback/validation-hash lifecycle to `graph.remove_nodes`; `blueprint.compile` remains the explicit compile step for that route.
