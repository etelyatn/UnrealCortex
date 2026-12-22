# Issue #450: `ai` domain (Behavior Tree, Blackboard, EQS) - design

## Scope

Accepted: Behavior Tree inspection, Blackboard key read/add/remove/update, Behavior Tree node
authoring and validation, EQS query readback.

Excluded: EQS authoring (`add_option`, `add_test`, `add_generator`, `set_option_properties`). The
issue defers it until the inspector proves useful; it is tracked in a follow-up issue. Also excluded:
creating Behavior Tree / Blackboard assets, composite-decorator logic authoring, blackboard key
rename.

## Naming: one `ai` domain

The issue proposes `bt.*`, `bb.*`, `eqs.*`. Each domain is one always-loaded router tool and the
surface budget (issue #432) has 775 characters of headroom; three routers need about 1650. The three
namespaces therefore ship as one `ai` domain with the issue's verbs. Command names stay unambiguous.

## Module

`CortexAI` (Editor, PostEngineInit), depends on `CortexCore`; `AIModule`, `AIGraph`,
`BehaviorTreeEditor` privately. No dependency on the EnvironmentQueryEditor plugin: EQS graph data is
read through reflection. Log category `LogCortexAI`.

## Commands

| Command | Params (`*` required) | Writes |
|---|---|---|
| `list_trees` | `path_filter`, `limit` | no |
| `get_tree` | `asset_path*`, `node`, `include_properties` | no |
| `validate` | `asset_path*` | no |
| `get_blackboard` | `asset_path*` | no |
| `add_key` | `asset_path*`, `name*`, `key_type*`, `base_class`, `enum_type`, `description`, `category`, `instance_synced` | yes |
| `update_key` | `asset_path*`, `name*`, `key_type`, `base_class`, `enum_type`, `description`, `category`, `instance_synced`, `force` | yes |
| `remove_key` | `asset_path*`, `name*`, `force` | yes |
| `add_node` | `asset_path*`, `parent*`, `kind*`, `class*`, `index`, `properties` | yes |
| `remove_node` | `asset_path*`, `node*` | yes |
| `move_node` | `asset_path*`, `node*`, `new_parent*`, `index` | yes |
| `set_node_properties` | `asset_path*`, `node*`, `properties*` | yes |
| `list_queries` | `path_filter`, `limit` | no |
| `get_query` | `asset_path*` | no |

Every write also takes `expected_fingerprint`, `dry_run`, `save` (default false).

## Write contract

- `expected_fingerprint` is required to apply. `dry_run` accepts it optionally (checked when given)
  and returns the current one, so preview then apply needs no separate read.
- Fingerprint = `MakeObjectAssetFingerprint` plus `content_hash` (`FArchiveObjectCrc32` of the
  asset and its subobjects, skipping transient properties so runtime indices and resolved key ids do
  not change the token across a reload). The token must carry `content_hash`; the shared object
  fingerprint does not see nested node or key-type edits.
- All refusals happen before the first mutation. Property values are applied to a scratch duplicate
  of the node (or the node's class default for `add_node`) first; only a fully accepted set is applied
  to the asset.
- One `FScopedTransaction` per write. Refused while PIE is active, for non-writable content roots and
  for assets blocked by `FCortexAssetMutationGuard`.

## Behavior Tree model

The editor graph (`UBehaviorTree::BTGraph`) is the authoring source; `UBehaviorTreeGraph::UpdateAsset`
regenerates `RootNode`. Writes edit the graph and call `UpdateAsset`; they never edit the runtime tree.

- Node id = graph node `NodeGuid`. `root` names the graph's Root node (parent of the root composite,
  owner of `BlackboardAsset`).
- A tree with no graph and no root composite (factory fresh) gets the default graph on first write,
  the same sequence `FBehaviorTreeEditor::RestoreBehaviorTree` uses. A tree with a runtime root but no
  graph is readable without node ids and refuses node writes (open and save it in the editor first).
- Reads come from the graph when present (children ordered by node X, as `UpdateAsset` orders them),
  otherwise from the runtime tree. Reads never create a graph or re-resolve keys.
- Children order is node X. `add_node`/`move_node` place the inserted subtree between its new
  neighbours and shift following sibling subtrees right only when there is no room, preserving
  subtree layout elsewhere.
- `SimpleParallel`: index 0 is the main task (tasks only, `Task` pin), index 1 the background branch
  (`Out` pin); each holds one child.
- Injected (subtree) decorators are read-only. Composite decorators are read back and can be removed
  or moved; their properties and logic are not authorable.
- Legal placements, checked before any mutation (the engine dereferences a null composite otherwise):
  `root` takes exactly one composite and no decorator/service; a composite takes composites, tasks,
  decorators and services; a task takes decorators and services; sub-nodes take nothing. A tree whose
  root composite has no instance (missing class) refuses writes.
- Creating the default graph preserves `BlackboardAsset` (including none): the engine's Root node
  otherwise picks an arbitrary loaded blackboard.
- `RunBehavior` tasks use the SubtreeTask graph node; `UpdateInjectedNodes` runs before `UpdateAsset`.
- Property writes apply values, call `InitializeFromAsset`, then send `PostEditChangeProperty` for
  each changed property (selectors report `SelectedKeyName`/`SelectedKeyType`), so derived state such
  as `UBTDecorator_Blackboard::OperationType` follows. Object and class properties go first (stock
  `SetKeyValue` tasks reset their key when the value type changes), then selectors, then the rest.
  The scratch copy gets the same notifications, and a requested key the node replaces is refused.
- Composite decorators: the view lists every inner decorator node (including ones with a missing
  class) but compares only the logic-linked ones with the runtime tree. Abort-mode resets, removed
  keys and undo cover the inner instances.
- Every node instance a write changes is flagged transactional first; trees built by code or script
  hold instances without the flag and would not undo.
- Blackboard writes and blackboard rebinding refresh open Behavior Tree / Blackboard editors, whose
  key rows reference `Keys` entries directly.
- Flow abort modes are checked against the destination composite (`CanAbortSelf`,
  `CanAbortLowerPriority`): an explicitly requested disallowed mode is refused; on add/move the modes
  the engine will reset are recorded for undo and returned.
- `save` on a tree is refused when it has broken or incompatible key references, because
  `UBTNode::PreSave` silently rewrites them; this includes class-default keys of a node being added.
  A forced blackboard change states that saving an affected tree in the editor resets them.
- `kind` must match the class family; abstract, deprecated and skeleton classes are refused. Classes
  resolve by name (`BTTask_Wait`), `/Script/` path or Blueprint asset path.
- A composite cannot move under its own subtree. Removing a node removes its subtree and returns the
  removed node ids and the blackboard keys they referenced.

## Blackboard keys

References are `FBlackboardKeySelector::SelectedKeyName` and `FValueOrBlackboardKeyBase::Key`, found
by a recursive reflection walk (structs, arrays, sets, maps, instanced structs) over every node
instance of a tree, including composite-decorator instances.

Consumers of a blackboard = trees using it or any child blackboard: asset-registry referencers
(transitive through child blackboards and redirectors) plus loaded objects, so unsaved trees count.
Non-forced removal and retype are refused while the asset registry is still scanning. Injected
subtree nodes are skipped; the subtree asset is its own consumer.

- `remove_key` refuses with `HAS_REFERENCES` (listing tree, node, property) unless `force`; with
  `force` the dangling references are returned.
- `update_key` refuses the same way when the new type would not pass a referencing selector's
  `AllowedTypes` (or `IsCompatibleType` for value-or-key structs), and when it changes the test
  operation or enum under a `UBTDecorator_Blackboard`, whose stored operator would be reinterpreted.
- A retype also refuses when a non-basic `UBTDecorator_Blackboard` operator would read a different
  operand field (Int to Float), or `UBTDecorator_CompareBBEntries` would compare unlike keys.
- After a key mutation: `UpdateIfHasSynchronizedKeys`, then `PostEditChangeProperty` for `Keys`. The
  module propagates `OnBlackboardDataChanged` to derived blackboards so undo does not leave loaded
  children with stale key ids.
- Inherited keys and the persistent `SelfActor` key cannot be removed or retyped.
- `add_key` refuses a name already used by this blackboard, its parents or any child blackboard.
- `key_type` is the short name (`Object`, `Bool`, `Vector`, ...) or a `UBlackboardKeyType` class path.
  `base_class` applies to Object/Class keys, `enum_type` to Enum keys; otherwise refused.
- Name references held by Blueprint graphs or C++ literals are not detectable; documented in the guide.

## Readback

Node `properties` are the editable ones that differ from the class default, with full values, so they
can be written back through `set_node_properties`; key selectors read as the key name. EQS generators
and tests report every editable non-default property. Writes echo the changed node without its
children. An oversized `get_tree` is refused with the `node` / `include_properties` selectors.

## `validate`

Read-only. Errors: no root composite; graph node with no instance (missing class); node
`GetErrorMessage`; a key reference that does not exist or fails the selector's type filter; a key
reference in a tree with no blackboard; an invalid observer-abort setting; a `SimpleParallel` with an
empty `Task` or `Out` pin; runtime tree out of sync with the graph. Warnings: composite without
children; unconnected graph nodes. Returns
`{valid, errors[], warnings[], compiled}`, `compiled` meaning the runtime tree matches the graph.

## EQS

`get_query` reads `UEnvQuery::GetOptions()` (runtime truth): generator, tests with purpose and scoring
fields, non-default properties, context classes (any `TSubclassOf<UEnvQueryContext>`, including inside
structs). Tests disabled in the editor are compiled out of `Options`; they are read from the graph
through reflection and returned as `disabled_tests`. A missing or wrong-class asset is
`ASSET_NOT_FOUND`.

## Risks

- Behavior Tree graph classes are `MinimalAPI`; only exported or virtual members are usable. Verified
  by the build on 5.8; 5.6 is not built here.
- Visual layout after an insert can overlap cousin subtrees. Execution order is unaffected.
- `remove_key` loads every referencing tree; cost scales with referencers.
