# Issue #466: EQS query authoring - design

## Scope

Accepted: add and remove query options (generator) and tests, set generator and test properties
including `UEnvQueryContext` class references, with the guards of the other `ai` writes. A query built
through the commands reads back through `get_query`, survives save and reload, and opens in the EQS
editor with the same options and tests.

Excluded (not requested): moving existing options or tests, enabling/disabling tests, creating query
assets (`core_cmd`/editor), running queries.

## Commands

| Command | Params (`*` required) | Reply |
|---|---|---|
| `add_option` | `asset_path*`, `class*`, `index`, `properties` | `class`, `node_id`, `node` |
| `remove_option` | `asset_path*`, `option*` | `removed_node_ids` |
| `add_test` | `asset_path*`, `option*`, `class*`, `index`, `properties` | `class`, `node_id`, `node` |
| `remove_test` | `asset_path*`, `test*` | `removed_node_ids` |
| `set_query_node_properties` | `asset_path*`, `node*`, `properties*` | `node_id`, `node` |

All take `expected_fingerprint`, `dry_run`, `save` and reply with `asset_path`, `dry_run`, `saved`,
`fingerprint`. `node` is the option or test in the `get_query` shape.

`get_query` additionally returns `fingerprint`, `has_graph`, `node_id` on options and tests, and
`index` on tests. An option id addresses its generator in `set_query_node_properties`.

- Ids are graph node GUIDs, as for Behavior Trees. Instance names are not usable: the engine renames
  an instance when undo restores it.
- `index` counts linked options left to right, and tests including disabled ones, which is the order
  the graph holds.

## Graph model

The EQS editor graph (`UEnvQuery::EdGraph`) is the authoring source.
`UEnvironmentQueryGraph::UpdateAsset` regenerates `Options`; writes never edit `Options`.

- The graph classes are not exported, so the code uses `UAIGraph`/`UAIGraphNode` virtuals and finds the
  concrete classes by path. The `EnvironmentQueryEditor` plugin stays an optional dependency: writes
  refuse while it is disabled, reads work.
- A query with no graph and no options (factory fresh) gets the default graph on its first write, by
  the sequence `FEnvironmentQueryEditor::SpawnTab_UpdateGraph` uses. As for trees, it is built outside
  the undo record and recorded once complete.
- A query whose runtime options or tests have no graph node is refused: `UpdateAsset` would drop them.
  Opening it in the EQS editor and saving creates the nodes.
- `UpdateAsset` changes every option's `Tests`, every test's `TestOrder` and composite generators'
  item type without recording them. Each write therefore records the query, graph, all graph nodes and
  all node instances with their subobjects before the first change, so undo restores the whole asset.
  Instances and subobjects are flagged `RF_Transactional` first; `Modify` ignores them otherwise.
- A removed test node gets `ParentNode = nullptr`. `UAIGraphNode::PostEditUndo` runs on redo too and
  re-adds the node to a remaining parent.
- Option order is node X. An added option goes 500 units right of its predecessor (the engine's own 300
  overlaps option nodes with typical titles); following options shift only when there is no room.
- Displayed test weights are refreshed through `UAIGraphNode::InitializeInstance`, which the engine's
  test node implements as a weight recalculation.

## Properties

EQS node properties are `EditDefaultsOnly`; the EQS editor edits them on the instance. Any `CPF_Edit`
property that is not `EditConst` is writable. Values are applied to a scratch copy first; a refusal
never reaches the asset. Every changed property gets `PostEditChangeProperty`, because generators
derive state from it (`bDefineArc` from `ArcAngle`, bool/float mode from `TestMode`).

`FEnvTraceData` keeps the channel twice and `PostLoad` overwrites `TraceChannel` from
`SerializedChannel`, which only the details panel syncs. A requested `TraceChannel` resets
`VersionNum`, and every created or changed node runs `FEnvTraceData::OnPostLoad` right away, so a
reload changes neither the channel nor the content hash.

Before assignment the request is normalized through structs, arrays and instanced objects:

- A class reference takes a class name, `/Script/` path, Blueprint asset path or generated class path,
  and must derive from the property's meta class. Deprecated and skeleton classes are refused, abstract
  ones too unless the property has `AllowAbstract`. The serializer alone checks none of this.
- A data provider value (`FAIDataProvider*Value`) takes a literal, which sets the default and clears the
  binding, or an object with `DefaultValue`, `DataBinding`, `DataField`.
- An instanced object is `{"_class": ..., "properties": {...}}`; `_class` resolves as above. Nested
  generators of a composite are versioned and notified like top-level ones. A path is refused: it would
  share another node's subobject or make a composite contain itself. Non-editable fields, which readback
  includes, are ignored; a caller-set `ItemType` would crash the query at runtime.

Combinations the editor cannot produce are refused when requested or resulting from the request:

- `FilterType` other than `Match` on a bool test, or `Match` on a float test; a non-`Constant`
  `ScoringEquation` on a bool test. These two are applied last because `TestMode` switches the mode.
- A composite holding an async generator: `VerifyItemTypes` asserts on it and would crash the editor. The
  details panel can still leave one in an existing query; then every write is refused except the ones
  that remove that option or replace its generators.
- A composite whose generators produce different item types: the engine generates no items for it. The
  engine verifies only the outermost composite, so nested ones are verified here, innermost first.
- A trace channel the project does not define: the engine would store an invalid one.

## Shared code

`ResolveNodeClass` in the tree writes becomes `CortexAI::ResolveClass(Name, Base)`, used by both. It
also accepts a generated class path (`/Game/X.X_C`), which is what readback returns.

## Risks

- Undo relies on the engine restoring garbage flags of recorded subobjects when an instanced value is
  replaced. Covered by a native undo test.
- Built and tested on 5.8 only. The EQS graph sources used here are identical in 5.6 and 5.7.
