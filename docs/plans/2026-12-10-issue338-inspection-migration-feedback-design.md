# Issue 338: Inspection and migration feedback gaps

## Scope

Reported on UnrealCortex 0.4.54 while moving Actor Blueprint logic to a native parent class.

| # | Request | Route |
|---|---|---|
| 1 | `blueprint.search` (`search_in: nodes`) matches only the first line of a node title, so an interface message is not found by the interface name in its `Target is <Interface>` line | Match the full `ENodeTitleType::FullTitle`; publish that title as the match value |
| 2a | `reflect.find_usages` reports a variable by member name alone, so an unrelated Blueprint's same-named variable is a false read/write | Compare the resolved member owner, like call nodes already do |
| 2b | `reflect.find_usages` misses `K2Node_PropertyAccess` paths that call the queried function | Resolve the path from the skeleton class and report the matching segment |
| 3 | `blueprint.get_class_defaults` discovery omits `CPF_DisableEditOnTemplate` properties while claiming a complete population | Admit them and publish `editable_on_template` on every entry |
| 4 | `graph.apply_patch` `replace_call_output`: the first preview's `validation_hash` is refused by the apply that echoes the published edges | Hash the plan phase independently of `awaiting_approval` |
| 5 | `blueprint.adopt_native_member` leaves level/map packages dirty with no report | Add `dirty_packages` (packages newly dirtied by the command) |
| 6 | `blueprint.recompile_dependents` leaves compiled dependents dirty with no report | Add `dirty_packages` |
| 7 | `level.open_level` takes `path` while most asset commands take `asset_path` | Accept `asset_path` as an alias |

## Decisions

1. **The full title is the title.** `#305` intentionally matched only the first `FullTitle` line; that decision is superseded. The whole displayed title, including context lines, is matched, and the match value is the full title. A node still emits at most one node match (specific member before title). No class/interface filter parameter is added: the reported case is covered by matching the context line, and a second filter would duplicate existing call-node filters.
2. **Owner identity, not name text.** A variable reference resolves to its member parent in the Blueprint's own context (self-context resolves to the Blueprint class); the result is normalized to the authoritative class and accepted when either class derives from the other. A function-local variable has no class member owner and is never reported as a class variable usage.
3. **Property Access paths are real member references.** For `K2Node_PropertyAccess`, the path is read through reflection from the node's `Path` property (the class is identified by `/Script/PropertyAccessNode.K2Node_PropertyAccess`, avoiding a module dependency) and resolved segment by segment from the Blueprint skeleton class: a property advances to its struct/object type, and a zero-parameter single-return getter advances to its return type. A getter segment's own index (`GetTargets[0]`) unwraps an object/struct array return, matching the engine resolver. A matching function segment is reported as `type: call`, a matching property segment as `type: read`; both keep `kind: member`, name `UK2Node_PropertyAccess` as `node_class`, and publish the joined `path`.
4. **Instance-only is not class-default-invisible.** `CPF_DisableEditOnTemplate` controls editing on placed instances; the property is still a class default. Discovery and the inherited-delta read include it, and every discovery entry carries `editable_on_template` (`false` for these properties). `list_settable_defaults` keeps excluding them because `set_class_defaults` refuses to write them.
5. **The token binds intent, not plan phase.** `awaiting_approval` distinguishes a publish-only preview from a review-carrying request; it is not caller intent. The `replace_call_output` digest is computed with that field normalized to `false`, so the first preview's token accepts an apply that echoes exactly the published edge set. Safety is unchanged: the apply re-discovers the edge set natively, refuses any missing/extra edge, and the fingerprint guard still binds the graph state.
6. **Report, do not silently clear.** Both commands publish `dirty_packages`: package names that are dirty after the run but were clean before it, so packages already dirty are never misattributed. The snapshot reads root package dirty flags directly; it does not use `FEditorFileUtils::GetDirtyPackages`, whose world enumeration can itself mark a build-data or newly created world package dirty. Failed `adopt_native_member` applies also publish the list, because a failed persistence or recovery compile can leave packages dirty. The plugin does not clear dirty flags automatically; saving or discarding is the caller's explicit decision.
7. **One canonical parameter with an alias.** `path` stays canonical; `asset_path` is accepted when `path` is absent. Supplying both with different values refuses with `INVALID_FIELD` instead of guessing. Only `open_level` is aliased in this issue.

## Out of scope

- An interface-wide call inventory command without a function name (`graph.find_function_calls` still needs `function_name`); item 1 asks for title matching, not a new command.
- Aliasing `asset_path` into `create_level`, `duplicate_level`, `rename_level` or `delete_level`.
- Automatically clearing or saving packages the commands dirty.
- Changes to `K2Node_PropertyAccess` validation or authoring; this issue only reads paths for usage reporting.
