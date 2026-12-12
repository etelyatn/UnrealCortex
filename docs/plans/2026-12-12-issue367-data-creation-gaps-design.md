# Issue 367 — data creation gaps: StringTable creation and DataAsset class discovery

**Issue:** [etelyatn/UnrealCortex#367](https://github.com/etelyatn/UnrealCortex/issues/367)
**Date:** 2026-12-12
**Reported against:** plugin 0.4.64, UE 5.9
**Target:** plugin main after 0.4.80 (UE 5.8 sandbox)
**Status:** Design, reviewed before implementation

## Problem

The `data` domain can read, mutate, translate and export StringTables, but has no creation
command, so a `data`-only workflow cannot start localization work without leaving the domain for
`editor.run_python`.

`data.create_data_asset` correctly refuses the abstract `DataAsset` class
(`INVALID_OPERATION: Cannot instantiate abstract class 'DataAsset'. Use a concrete subclass.`),
but the same domain offers no way to learn which concrete `UDataAsset` subclasses exist.
`search_assets` is instance discovery, and `list_data_assets` needs a class name to filter by; the
caller is left with a refusal and no recovery path inside the domain.

## Accepted scope

| # | Criterion | Route | Owner |
|---|---|---|---|
| 1 | `data.create_string_table` creates and saves a StringTable asset from a path, with an optional namespace, mirroring `create_datatable` (path validation, duplicate refusal, transaction, Asset Registry notification, `SAVE_FAILED` refusal) | Implement | CortexData |
| 2 | `data.create_string_table` defaults the namespace to the asset name (the `UStringTable` constructor default) and applies an explicit `namespace`; the created table is usable by `set_translation`/`get_translations` immediately | Implement | CortexData |
| 3 | `data.list_data_asset_classes` lists the `UDataAsset` subclasses `create_data_asset` can actually resolve, concrete only by default, with an `include_abstract` mode and a class-path prefix filter; entries carry `class_name`, `class_path`, `abstract`, `is_blueprint` | Implement | CortexData |
| 4 | The abstract-class refusal names up to five concrete subclasses and points at `data.list_data_asset_classes`, without changing its `INVALID_OPERATION` code | Implement | CortexData |
| 5 | Capabilities, MCP fallback, pinned toolkit surface, system docs and toolkit data resources reflect both commands | Synchronize | Plugin + toolkit + parent docs |

## Decision

### `data.create_string_table`

| Param | Type | Required | Meaning |
|---|---|---|---|
| `string_table_path` | string | yes | Target asset path (`/Game/.../ST_Name`); same spelling as the other StringTable commands |
| `namespace` | string | no | StringTable namespace; omitted keeps the asset name |

Response: `string_table_path` (full object path), `namespace`, `created: true`.

Semantics mirror `create_datatable`:

- `FCortexEditorUtils::ValidateNewAssetPackageName` validates the mounted, writable package path
  (`INVALID_FIELD` for a bare name, relative path, double slash, or `/Engine`), before any package
  is created.
- An existing package or asset refuses `ASSET_ALREADY_EXISTS`.
- The asset is created inside `FScopedTransaction`, marked dirty, announced with
  `FAssetRegistryModule::AssetCreated`, saved with `SaveArgs.SaveFlags = SAVE_NoError`, and a
  refused save is `SAVE_FAILED` with the half-created object and package marked garbage (no
  package left on disk).
- `FCortexEditorUtils::NotifyAssetModified` runs after the save.
- `UStringTable` sets its namespace to the asset name in its constructor; an explicit non-empty
  `namespace` overrides it through `GetMutableStringTable()->SetNamespace`. An explicitly empty
  `namespace` is `INVALID_FIELD` instead of being silently accepted.

The declared contract in `DataCommandInfos()` refuses unknown params for every listed command,
strict or not; `StrictParams()` only adds required-param presence enforcement at the router.
`create_string_table` opts in so the required `string_table_path` is checked before the handler
runs; `list_data_asset_classes` declares only optional params, so its `StrictParams()` (matching
`list_data_assets`) adds no presence rule and exists for a future required field. `create_datatable`
keeps its existing non-strict declaration; this issue does not widen that change.

### `data.list_data_asset_classes`

| Param | Type | Required | Meaning |
|---|---|---|---|
| `include_abstract` | boolean | no | Include abstract base classes (default false) |
| `path_filter` | string | no | Class path prefix filter (`/Script/CortexData`, `/Game/Data`) |

Response:

```json
{
  "classes": [
    {"class_name": "CortexTestDataAsset", "class_path": "/Script/CortexData.CortexTestDataAsset",
     "abstract": false, "is_blueprint": false}
  ],
  "count": 1,
  "include_abstract": false
}
```

The source of truth is the same loaded-class reflection `create_data_asset` resolves through:
`GetDerivedClasses(UDataAsset::StaticClass(), ..., true)`. That keeps the listing honest — a class
in the list is a class the create command can resolve by `class_name` or `class_path`. Blueprint
subclasses appear once their generated class is loaded and are reported with
`is_blueprint: true` and their `/Game/..._C` generated-class path. Unloaded Blueprint assets are
deliberately absent: `ResolveDataAssetClass` cannot resolve them either, and listing a class the
create path refuses would move the dead end rather than remove it. The verification fixture
creates a Blueprint subclass of the Blueprintable `UPrimaryDataAsset` base (the native
`UCortexTestDataAsset` fixture class is not itself Blueprintable), loads it, and instantiates the
listed generated-class path.

Filtering and ordering:

- `UDataAsset::StaticClass()` itself is added only with `include_abstract=true` (the reflection
  walk returns descendants only).
- `SKEL_`/`REINST_` classes and classes carrying `CLASS_NewerVersionExists` are skipped.
- `CLASS_Abstract` classes are included only when `include_abstract=true`; the `abstract` field is
  always present so the full mode stays self-describing.
- `path_filter` matches the class path prefix; an unmatched filter returns an empty list, like the
  other `path_filter` reads in the domain.
- Entries are sorted by `class_name`, then `class_path`, for deterministic output.

The command does not load assets and does not page: DataAsset subclasses are a small population,
`path_filter` narrows a large project, and the response is one flat array. If it ever overflows
the response budget, the standard truncation progress hint applies.

### Abstract refusal

`ResolveDataAssetClass` keeps `INVALID_OPERATION` and appends recovery inside the same message,
using the shared collector:

```
Cannot instantiate abstract class 'DataAsset'. Use a concrete subclass (e.g. CortexTestDataAsset,
CortexSchemaInstancedDataAsset). data.list_data_asset_classes lists every concrete subclass.
```

At most five names are echoed; with none, the message says no concrete subclass is loaded and
still names the discovery command. No new error code and no `ErrorDetails` shape change, so
existing callers that match on the code are unaffected.

## Rejected alternatives

- **Error-message enrichment only.** It answers the single refusal but not "which classes exist",
  which the reporter needs for every class name the session has not learned yet. The listing
  command is the reusable route; the hint is the cheap bridge.
- **Asset Registry class discovery including unloaded Blueprints.** `GetDerivedClassNames` would
  name Blueprint classes that are not loaded; resolving them requires a second, loading resolution
  path in `create_data_asset`, and loading every Blueprint to read `CLASS_Abstract` is costly for a
  read. Out of scope for this gap.
- **A `data_asset_classes` section in `get_data_catalog`.** The catalog is a cached, budgeted
  overview of instances and counts; class identity with an abstract flag and a filter is a
  different read. Widening the cached catalog contract would make the cache and the class session
  state diverge.
- **A `table_path` parameter name.** The StringTable family already speaks
  `string_table_path`; a second spelling in the same domain would be a new inconsistency.

## Risks

- Discovery is editor-session state (loaded modules/classes), exactly like the create command it
  feeds. A plugin module that is not loaded is absent; that is reported honestly rather than
  guessed from the Asset Registry.
- `list_data_asset_classes` is a flat array. A project with a very large class population should
  use `path_filter`; pagination is not added without a measured need.
- `UStringTable` auto-registers in `FStringTableRegistry` on construction; the new command relies
  on the engine behavior tests already exercise, not a new registration path.

## Verification

- Red-first automation tests for both commands, including refusal and lifecycle cases (duplicate,
  invalid path, save failure, abstract listing, filter, refusal text).
- The created table is exercised through the existing `set_translation`/`get_translations` route,
  not only by loading the asset.
- A live editor smoke through the TCP/MCP route proves the routed command surface and the
  capabilities cache, then the fallback fixture and pinned toolkit surface are regenerated.
- `Cortex.Data` suite, Python unit suite, and the Clang syntax gate.
