# Issue 356 — Reflect resolution, usage fidelity, and curve authoring

**Date:** 2026-12-11
**Issue:** https://github.com/etelyatn/UnrealCortex/issues/356
**Status:** Implemented (design reviewed before implementation)

## Problem

Five defects were reported against plugin 0.4.63 (UE 5.8), each reproduced in a live Editor:

1. The reflect class resolver strips a leading `A`/`U` from every bare name and tries the stripped
   name first, so `AFoo_C` silently resolves to `Foo_C`. The hierarchy display name also fabricates
   an `A`/`U` prefix on Blueprint generated classes (`Foo_C` displayed as `AFoo_C`).
2. `reflect.get_referencers` returns success with zero referencers for a package that does not
   exist.
3. `reflect.find_usages` misses `UK2Node_AddDelegate` bind nodes on another class's multicast
   delegate, counts cast nodes as member usages for every query, and `blueprint.search` cannot match
   a bind node by the exact member name. `UK2Node_BaseMCDelegate` subclasses are not recognized.
4. Timeline/curve authoring drops key data: `configure_timeline` writes only time/value, forces
   cubic interpolation with automatic tangents, and exposes neither a full timeline read nor writes
   to standalone curve assets. No command extracts a Timeline track's curve into a curve asset.
5. `reflect.find_usages` reports one missing required parameter per call.

## Accepted scope

| # | Criterion | Route | Owner |
|---|---|---|---|
| 1a | Exact Blueprint class name (`AFoo_C`) matches before any prefix strip; a stripped candidate is never preferred over an exact name | Implement | CortexReflect |
| 1b | Native `A`/`U` fallback applies only to native classes and the successful response reports that it was used | Implement | CortexReflect |
| 1c | An ambiguous bare name is refused with the candidate class paths | Implement | CortexReflect |
| 1d | Blueprint hierarchy/class display names are the real generated class name (`Foo_C`), not `AFoo_C` | Implement | CortexReflect |
| 2 | `reflect.get_referencers` (and the twin `get_dependencies`) returns `ASSET_NOT_FOUND` for a package that is neither loaded nor on disk | Implement | CortexReflect |
| 3a | Bind/unbind/clear/call delegate nodes are reported as member usages of the delegate property, matched by resolved owner | Implement | CortexReflect |
| 3b | `find_usages` can exclude type references and reports separate member/type counts | Implement | CortexReflect |
| 3c | `blueprint.search` matches delegate nodes by the exact delegate member name | Implement | CortexBlueprint |
| 4a | `blueprint.get_timeline` reads full key data (interp/tangent modes, tangents, weights) plus default value and extrapolation | Implement | CortexBlueprint |
| 4b | `configure_timeline` accepts and preserves every `FRichCurveKey` field plus curve default/extrapolation; time/value-only input keeps the old cubic/auto behavior | Implement | CortexBlueprint |
| 4c | `data.get_curve` / `data.set_curve_keys` read and replace keys of `UCurveFloat`, `UCurveVector`, and `UCurveLinearColor` assets, every key field included | Implement | CortexData |
| 4d | `blueprint.extract_timeline_curve` creates a curve asset from a track (`save:false` default) and optionally retargets the track to it | Implement | CortexBlueprint |
| 5 | Missing required parameters are reported together in one refusal | Implement | CortexCore + CortexReflect |

Non-goals (unchanged): curve-table key fidelity, creating empty curve assets from scratch,
Timeline track creation/removal/deletion, event-track authoring, `UCurveBase` subclasses other than
float/vector/linear-color, and any automatic save of CurveTable mutations.

## Design

### 1. Exact-first class resolution (`CortexReflectOps`)

Path forms (`/Script/...`, package/object paths, generated-class paths ending `_C`) keep their
current order and behavior. For a bare name:

1. Collect every loaded `UClass` whose `GetName()` equals the input exactly, skipping
   `CLASS_NewerVersionExists` (hot-reload) classes. `GetName()` is the real class name (`Foo_C` for
   a Blueprint, `Actor` for `AActor`).
   * Exactly one → resolve, `matched_by = exact_class_name`.
   * More than one → refuse with `AMBIGUOUS_CLASS`, the input, and `details.candidates` (sorted
     class paths). Callers disambiguate with an asset or `/Script/` path.
2. Native fallback: collect native classes (`IsNative()`, not reinstanced) whose
   `GetPrefixCPP() + GetName()` equals the input (`AActor`, `UObject`).
   * Exactly one → resolve, `matched_by = native_prefix`.
   * More than one → the same ambiguity refusal. A non-native class is never considered here.
3. Interface spelling fallback (`IRipX` → `URipX`) is unchanged and only matches
   `CLASS_Interface` classes.

The resolver returns an optional `FCortexReflectClassResolution { requested, resolved, class_path,
matched_by }`. `matched_by` is one of `script_path`, `generated_class_path`, `asset_path`,
`exact_class_name`, `native_prefix`, `interface_cpp_name`. Every reflect command that resolves a
class attaches this object as `class_resolution` (`class_hierarchy`, `class_detail`,
`blueprint_catalog`, `find_overrides`, `find_usages`, `search` with `type_filter`, and
`find_interface_implementers` through its interface resolver); the field is additive.

`GetCppClassName` returns `GetName()` for non-native classes and `GetPrefixCPP() + GetName()` for
native classes, so hierarchy nodes, class detail, search rows, interface/component fields, and
override roots show `Foo_C` rather than a fabricated `AFoo_C`. Two places build the same name
manually and must switch to the helper: the unloaded Asset-Registry hierarchy record
(`Record.Name = GeneratedName`, deleting the prefix/NativeParent block) and the interface override
root in `CortexReflectInterfaceOps`. The existing issue-335 test that pinned `ABP_..._C` and the
search test helper that renders `<prefix><name>` are updated to the real class name; this is a
behavior change accepted by this issue.

The lookup remains a single `TObjectIterator<UClass>` pass: collect exact matches and native
candidates in that pass, then decide. It must not "break when both candidates are found": the
ambiguity decision needs the full exact set.

### 2. Missing asset refusal (`CortexReflectOps`)

`get_referencers` and `get_dependencies` canonicalize the input to a package name and refuse with
`ASSET_NOT_FOUND` when neither `FindPackage(nullptr, Package)` nor
`FPackageName::DoesPackageExist(Package)` is true. The check runs before the Asset Registry query,
so a loaded unsaved package still works. The message names the requested path and says the asset
was not found; no referencers/dependencies payload is returned on refusal.

Fixing both twins is deliberate: they share the parameter, canonicalization, and Asset Registry
contract, and leaving `get_dependencies` silently successful would keep the same defect.

### 3. Usage fidelity

**Delegate nodes.** Add `CortexReflectNodeRefs::GetDelegateMemberOwner(Node, Context)` for
`UK2Node_BaseMCDelegate` (Add, Assign, Remove, Clear, Call): resolve
`DelegateReference.GetMemberParentClass(Context)` and normalize to the authoritative class. In
`find_usages`, when the queried symbol is a property, a delegate node whose `GetPropertyName()`
(or `DelegateReference.GetMemberName()`) equals the symbol and whose owner matches the queried
class is reported as `kind:"member"` with `type`:

| Node | `type` |
|---|---|
| `UK2Node_AddDelegate` / `UK2Node_AssignDelegate` | `bind` |
| `UK2Node_RemoveDelegate` | `unbind` |
| `UK2Node_ClearDelegate` | `clear` |
| `UK2Node_CallDelegate` | `call` |

`node_class` is the real node class label. Bind/assign detection checks `UK2Node_AssignDelegate`
before `UK2Node_AddDelegate`.

**Type references.** `find_usages` adds `include_type_references` (boolean, default true). When
false, cast, spawn, and SCS-component references are not scanned or reported. The success response
adds `include_type_references` and `usage_counts: {member, type}` counting the reported references
(the same set `total_usages` sums, including the existing `limit` truncation). `total_usages` and the
`usages` array keep their current shape and bounds.

**Search.** `CortexBPSearchOps::SearchGraphContents` recognizes `UK2Node_BaseMCDelegate` and matches
`GetPropertyName()` (the member name, never the spaced node title) with `type` `add_delegate`,
`assign_delegate`, `remove_delegate`, `clear_delegate`, or `call_delegate`. The existing title
fallback stays for nodes whose member does not match.

### 4. Curve fidelity

#### Shared wire contract (`CortexCore`)

CortexData and CortexBlueprint are sibling domain modules and cannot depend on each other. A new
public CortexCore helper, `FCortexRichCurveJson`, owns the one wire contract. It exchanges a plain
`FCortexRichCurveData` (no engine types in the public header) with JSON:

```json
{
  "name": "Float",
  "default_value": 0.0,
  "pre_infinity_extrap": "RCCE_Constant",
  "post_infinity_extrap": "RCCE_Constant",
  "keys": [
    {
      "time": 0.0,
      "value": 1.0,
      "interp_mode": "RCIM_Cubic",
      "tangent_mode": "RCTM_Auto",
      "tangent_weight_mode": "RCTWM_WeightedNone",
      "arrive_tangent": 0.0,
      "leave_tangent": 0.0,
      "arrive_tangent_weight": 0.0,
      "leave_tangent_weight": 0.0
    }
  ]
}
```

Enum values use the UENUM names already emitted by `get_curve_table` (`RCIM_Cubic`,
`RCCE_Constant`, ...); parsing accepts the UENUM name or its display name, case-insensitively, with
a per-field alias table (the display names `None`, `Linear`, and `Constant` exist in more than one
of these enums). Defaults for omitted key fields are `RCIM_Cubic`, `RCTM_Auto`,
`RCTWM_WeightedNone`, zero tangents/weights — the previous `configure_timeline` behavior.
`default_value`, `pre_infinity_extrap`, and `post_infinity_extrap` are optional per command: absent
means "leave the curve's current value" (`data.set_curve_keys`, `configure_timeline`); serialization
always emits them.

Key validation shared by the new writers: finite numeric values (also finite after float
conversion), unique times, and a key object must be a JSON object. `data.set_curve_keys` additionally
requires strictly increasing times (same contract as `anim.set_curve_keys`); `configure_timeline`
accepts any order for backward compatibility, sorts before applying, and refuses duplicate times.

`FRichCurve::SetKeys` calls `AutoSetTangents()`, which recomputes the tangents of every cubic key
whose `tangent_mode` is `RCTM_Auto`; tangents of `RCTM_User`, `RCTM_Break`, and `RCTM_None` keys are
copied. The engine's constant-interpolation branch zeroes a tangent shared with an `RCIM_Constant`
neighbour regardless of mode, so that is the one documented exception. The contract therefore says:
`RCTM_Auto` tangents are engine-owned and are re-derived on write (the serialized values are
informative), while authored tangents must use `RCTM_User` or `RCTM_Break`. The round-trip tests
assert exact tangents on `RCTM_User` keys and assert that `RCTM_Auto` keys remain auto.

Response-size contract: `data.get_curve` accepts an optional `curve` channel filter and both new
reads accept `max_keys` (integer, default 0 = every key). A positive `max_keys` emits the first N
keys of each curve and reports `key_count` (full), `returned_keys`, and `keys_truncated`; the reads
never silently shorten a curve. MCP registers `_COMPLETE_OR_REFUSE_POLICIES` hints for
`data.get_curve` and `blueprint.get_timeline` naming `curve`, `timeline_name`, and `max_keys`.

#### `blueprint.get_timeline`

Parameters: `asset_path` (required), `timeline_name` (optional; omitted returns every timeline),
`max_keys` (optional).

Response: `asset_path`, `timeline_count`, `timelines[]`. Each timeline: `name`, `length`,
`length_mode` (`TL_TimelineLength`/`TL_LastKeyFrame`), `auto_play`, `loop`, `replicated`,
`ignore_time_dilation`, `tracks[]`. Each track: `name`, `type` (`float`, `vector`, `linear_color`,
`event`), `property_name`, `external_curve` (`bIsExternalCurve`), `external_curve_path` (the asset
path when the track points at a package asset), `is_event_curve` (float curves), `function_name`
(event only), and `curves[]` using the shared curve object. Channel names: `Float`; `X`, `Y`, `Z`;
`R`, `G`, `B`, `A`; `Float` for event tracks. Read-only, StrictParams.

#### `configure_timeline`

Existing parameters stay. Track objects additionally accept `default_value`,
`pre_infinity_extrap`, `post_infinity_extrap` (float tracks only), and float keys additionally accept
the seven full-key fields. Applying a track builds `TArray<FRichCurveKey>` and calls `SetKeys`, then
applies the curve settings. Time/value-only keys keep the old cubic/auto result; `RCTM_Auto`
tangents are re-derived by the engine, while `RCTM_User`/`RCTM_Break` tangents are preserved (see
the wire contract). The response `track_count` counts float, vector, linear-color, and event tracks,
matching `get_timeline`. The misdeclared `length` parameter becomes optional, matching the handler
(it always was optional).

#### `blueprint.extract_timeline_curve`

Parameters: `asset_path`, `timeline_name`, `track_name`, `dest_path` (required); `retarget`
(boolean, default false), `save` (boolean, default false). Booleans are strict: a present non-bool
is refused.

Flow: validate the writable Blueprint and destination path before `CreatePackage`; refuse a missing
timeline (`TIMELINE_NOT_FOUND`) or track (`TRACK_NOT_FOUND`); refuse an existing destination
(`ASSET_ALREADY_EXISTS`); open an `FScopedTransaction`; create the package and
`UCurveFloat`/`UCurveVector`/`UCurveLinearColor` (`RF_Public | RF_Standalone`) for the track type,
copying every key plus default value and extrapolation; set `bIsEventCurve=true` when extracting an
event track so the editor still classifies the external curve as an event curve; register the asset
and mark the package dirty. With `retarget:true`, point the track at the new asset inside the same
transaction, set `bIsExternalCurve`, mark the Blueprint modified, and compile with `SkipSave`
(`COMPILE_FAILED` keeps the created asset and reports the failure; `save:true` then does not save
anything). `save:true` saves the created asset and, when retargeted, the source Blueprint; a failed
save returns `SAVE_FAILED` with the package/filename details, and the response reports
`saved_packages`.

Vector/color tracks keep their per-channel curves. Destination must be under a writable mounted
root.

#### `data.get_curve` / `data.set_curve_keys`

`data.get_curve`: `asset_path` (required), `curve` (optional channel filter), `max_keys` (optional).
Loads `UCurveFloat`, `UCurveVector`, or `UCurveLinearColor` (loaded or on disk) and returns
`asset_path`, `curve_type`, `curves[]` using the shared curve object, plus `curve_count`. Wrong
asset class → `INVALID_VALUE`; missing/wrong-object paths → `ASSET_NOT_FOUND` with no
SkipPackage/"Failed to find object" warnings. Read-only, StrictParams.

`data.set_curve_keys`: `asset_path`, `keys` (required); `curve` (channel name; required for vector
and color, optional/`Float` for float), `default_value`, `pre_infinity_extrap`,
`post_infinity_extrap` (optional). The package must be under a writable mounted root
(`IsWritableMountedContentPath`), so `/Engine` and read-only plugin content are refused. It replaces
the selected curve's keys and only the supplied curve settings. It compares the resulting
`FCortexRichCurveData` with the current one: when equal it returns `changed:false` without a
transaction, `Modify`, or dirty mark; otherwise it opens a transaction, applies, marks the package
dirty, and notifies the editor. It never saves. Response: `asset_path`, `curve`, `key_count`,
`changed`, `dirty_packages`. An unknown channel or a curve asset with no matching channel →
`INVALID_FIELD`.

### 5. Missing required parameters

`FCortexCommandContract::ValidateParams` collects every missing `Required` field of a `StrictParams`
command and refuses once: one missing keeps `Missing required param: id (string)`; several become
`Missing required params: symbol (string), class_name (string)`. `reflect.find_usages` opts into
`StrictParams` (both parameters are genuinely required), and its handler keeps the same aggregated
message for direct handler calls that bypass the router. Alias-based commands (`class_hierarchy`,
`class_detail`, `find_overrides`, `search`) keep their manual alias handling.

## Error contract

| Situation | Code |
|---|---|
| Ambiguous bare class name | `AMBIGUOUS_CLASS` (`details.candidates` sorted paths) |
| Class/asset path not found (resolver) | `CLASS_NOT_FOUND` (unchanged) |
| `get_referencers`/`get_dependencies` package missing | `ASSET_NOT_FOUND` |
| Unknown curve channel/asset class mismatch | `INVALID_VALUE` / `INVALID_FIELD` |
| Timeline missing | `TIMELINE_NOT_FOUND` (new code) |
| Track missing | `TRACK_NOT_FOUND` |
| Extraction destination exists | `ASSET_ALREADY_EXISTS` |
| Retarget compile failed | `COMPILE_FAILED` (nothing saved) |
| Extraction save failed | `SAVE_FAILED` (package/filename details) |
| Read-only asset/root for `set_curve_keys` | `INVALID_FIELD` |
| Invalid key/enum/number | `INVALID_FIELD` |
| Missing required params | `INVALID_FIELD` |

## TDD rows

Each row is written as a failing automation test before production code:

- `Cortex.Core.CurveJson.RoundTrip` (all nine `FRichCurveKey` members; `RCTM_User` tangents exact)
  and `.RejectsBadKeys` (non-finite, duplicate/unsorted, unknown enum alias)
- `Cortex.Core.Router.DeclaredParams.AggregatesMissingRequired` (two missing fields, one refusal;
  the existing single-missing exact text stays)
- `Cortex.Reflect.FindClass.ExactBlueprintNameBeatsPrefixStrip` (assets named `Foo_<guid>` and
  `AFoo_<guid>`; query `AFoo_<guid>_C`)
- `Cortex.Reflect.FindClass.NativePrefixReported` (`AActor` → `native_prefix`; `Actor` → exact)
- `Cortex.Reflect.FindClass.AmbiguousNameRefused` (two loaded classes with one short name;
  `AMBIGUOUS_CLASS` + `details.candidates`)
- `Cortex.Reflect.Hierarchy.BlueprintNameIsGeneratedClassName` (both a loaded and an unloaded child)
- `Cortex.Reflect.Referencers.MissingPackageRefused` and `Dependencies.MissingPackageRefused`
- `Cortex.Reflect.FindUsages.DelegateBindNode` (bind, unbind, clear, call; target saved so the Asset
  Registry can see the dependency, never compiled)
- `Cortex.Reflect.FindUsages.ExcludeTypeReferences`
- `Cortex.Reflect.Usages.MissingBothAggregated` (through `FCortexCommandRouter`)
- `Cortex.Blueprint.Search.DelegateMemberName`
- `Cortex.Blueprint.Timeline.GetFullKeyData` (float, vector, linear-color and event tracks; `max_keys` truncation flags)
- `Cortex.Blueprint.Timeline.RoundTripKeys`
- `Cortex.Blueprint.Timeline.ExtractCurve` (float/vector/color/event extraction, save:false dirty
  state, save:true persisted package, retarget pointers and external flags, existing destination)
- `Cortex.Data.CurveAsset.GetSetRoundTrip` (float and vector-channel writes; all key fields; dirty/no
  save; `changed:false` on an identical non-float-exact write; package under `/Game/Temp`, never
  `/Engine/Transient`)
- `Cortex.Data.Guards.CurveAssetMissing` / `.WrongObject` (no SkipPackage / failed-object warnings)
- Existing suites for reflect, blueprint, data, core remain green; zero warnings.

## Verification

- Build `CortexSandboxEditor Win64 Development`.
- Run `Cortex.Core+`, `Cortex.Reflect+`, `Cortex.Blueprint+`, `Cortex.Data+`.
- Run the Python MCP suite after regenerating the fallback from the live capabilities cache.
- Live Editor smoke through `reflect_cmd`, `blueprint_cmd`, `data_cmd`: resolve `AFoo_C`, refuse a
  fake referencer path, report a real bind node, read/roundtrip a timeline, extract and reload a
  curve asset, and read every key field.

## Risks and unchanged surfaces

- Changing Blueprint display names is observable in hierarchy/class detail/search; the issue
  explicitly accepts it and existing assertions are updated.
- Refusing a stripped fallback for non-native names can break callers that passed `ABP_Foo_C` for a
  Blueprint named `BP_Foo`; that input previously resolved through a wrong prefix guess and is now
  refused instead of silently wrong.
- `SetKeys` requires sorted keys; `configure_timeline` sorts. Duplicate times are refused rather
  than letting the engine collapse them.
- `FindUsages` still scans the nodes of the graphs it already visits; interior composite subgraphs
  remain outside this change. The new delegate matching applies wherever the existing node scan
  already runs.
- `MCP/src/tools/reflect/impact.py` keeps scoring cast/spawn as medium risk; the issue's count
  complaint is fixed in `reflect.find_usages`, not in the composite's risk model.
- `FCortexBPClassResolver` (blueprint parent/default commands) is not changed: it already collects
  all short-name candidates and refuses multiple matches with `AMBIGUOUS_CLASS`; only the reflect
  resolver had the strip-first silent pick. The divergence for `ABP_Foo_C` is recorded in the
  reflect system doc.
