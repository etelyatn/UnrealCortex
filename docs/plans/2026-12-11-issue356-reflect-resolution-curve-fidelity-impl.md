# Issue 356 — Implementation guide

**Design:** `2026-12-11-issue356-reflect-resolution-curve-fidelity-design.md`

## Slice order and ownership

| Order | Slice | Files (exclusive owner) | TDD test first |
|---|---|---|---|
| 1 | Shared curve JSON + missing-param aggregation | `Source/CortexCore/Public/CortexRichCurveJson.h`, `Private/CortexRichCurveJson.cpp`, `Private/CortexCommandContract.cpp`, `Private/Tests/CortexRichCurveJsonTest.cpp`, `Private/Tests/CortexRouterDeclaredParamsTest.cpp` | `Cortex.Core.CurveJson.*`, `Cortex.Core.Router.DeclaredParams.AggregatesMissingRequired` |
| 2 | Reflect resolution + display names + referencer existence | `Source/CortexReflect/Private/Operations/CortexReflectOps.{h,cpp}`, `CortexReflectCommandHandler.cpp`, tests | `Cortex.Reflect.FindClass.*`, `Cortex.Reflect.Hierarchy.*`, `Cortex.Reflect.Referencers.MissingPackageRefused`, `...Dependencies...` |
| 3 | Reflect delegate usages, type counts, search | `CortexReflectNodeRefs.{h,cpp}`, `CortexReflectOps.cpp` (FindUsages block), `CortexBPSearchOps.cpp`, tests | `Cortex.Reflect.FindUsages.*`, `Cortex.Blueprint.Search.DelegateMemberName` |
| 4 | Timeline read/configure/extract | `Source/CortexBlueprint/Private/Operations/CortexBPTimelineOps.{h,cpp}`, `CortexBPCommandHandler.cpp`, tests | `Cortex.Blueprint.Timeline.*` |
| 5 | Data curve assets | `Source/CortexData/Private/Operations/CortexDataCurveAssetOps.{h,cpp}`, `CortexDataCommandHandler.cpp`, tests | `Cortex.Data.CurveAsset.*` |
| 6 | Docs, fallback, version, verification | system docs, `MCP/src/cortex_mcp/_fallback_generated.py`, `MCP/tests/fixtures/capabilities_cache_full.json`, version sites | Python drift + version tests |

Slices 2 and 3 touch `CortexReflectOps.cpp`; keep them in one work stream (main agent) to avoid
conflicting edits. Slices 1, 4, and 5 can be delegated only after the shared curve contract in
slice 1 compiles.

## Slice 1 — CortexCore

1. Add `FCortexRichCurveKey`/`FCortexRichCurveData` plain structs and `FCortexRichCurveJson`
   namespace to `CortexCore/Public/CortexRichCurveJson.h`. Public API uses only `CoreMinimal`,
   `Dom/JsonObject.h`, and `Dom/JsonValue.h`; no Engine public dependency is added. Every function
   in the namespace is marked `CORTEXCORE_API` (CortexCore is a DLL; precedent
   `CortexEngineCompat.h`).
   - `SerializeCurve(const FCortexRichCurveData&, const FString& ChannelName)`
   - `SerializeKeys(const FCortexRichCurveData&)`
   - `ParseCurve(const TSharedPtr<FJsonObject>&, FCortexRichCurveData&, FString& OutError)`
   - `ParseKeys(const TArray<TSharedPtr<FJsonValue>>&, TArray<FCortexRichCurveKey>&, int32 DefaultInterpMode, bool bRequireSorted, FString& OutError)`
   - Name/parse helpers for the four enums, each with its own display-name alias table.
   - A `KeysEqual`/`CurveEqual` helper used by `data.set_curve_keys` for `changed`.
2. Validation: key object required; `time`/`value` finite and finite after `float` cast; optional
   tangents/weights finite; enum strings known; time unique (sorted requirement opt-in). Errors name
   the key index and field.
3. `CortexCommandContract::ValidateParams`: collect all missing `Required` names, then return one
   `INVALID_FIELD`. Keep the exact singular text for one missing field.
4. Tests: round-trip all nine `FRichCurveKey` members (use `RCTM_User` for exact tangent assertions;
   `RCTM_Auto` keys stay auto because `SetKeys` re-derives them); enum aliases per field;
   duplicate/unsorted/non-finite refusal; aggregation for two missing StrictParams fields in one
   refusal.

## Slice 2 — Reflect

1. `CortexReflectOps.h`: add `FCortexReflectClassResolution` and the optional out parameter on
   `FindClassByName`.
2. `FindClassByName`:
   - Keep path forms and their error messages.
   - Replace the stripped-candidates block with one `TObjectIterator<UClass>` pass collecting exact
     `GetName()` matches and native `GetPrefixCPP()+GetName()` matches, skipping
     `CLASS_NewerVersionExists`. Exact wins; >1 exact or >1 native is `AMBIGUOUS_CLASS` with
     `details.candidates` (sorted paths). Native fallback only when `Class->IsNative()`.
   - Keep the `I` interface fallback, report `matched_by=interface_cpp_name`.
   - Fill the resolution on every success path.
3. `GetCppClassName`: return `GetName()` for non-native, `GetPrefixCPP()+GetName()` for native.
   Also change the unloaded registry record (`CortexReflectOps.cpp:177-203`) to
   `Record.Name = GeneratedName` and delete the now-unused `NativeParent`/`Prefix` block, and
   replace the manual prefix in `CortexReflectInterfaceOps.cpp:960` with
   `FCortexReflectOps::GetCppClassName` (friend access exists). Update
   `CortexReflectIssue335Test.cpp:334` and `CortexReflectSearchTest.cpp`
   `GetGeneratedClassName` (both currently pin a fabricated prefix).
4. Add `class_resolution` to every reflect success response that resolves a class:
   `find_usages`, `class_hierarchy`, `class_detail`, `blueprint_catalog`, `find_overrides`,
   `search` (only when `type_filter` is present), and `find_interface_implementers`.
5. `GetReferencers`/`GetDependencies`: package existence gate before the registry read; return
   `ASSET_NOT_FOUND`.
6. Add `.StrictParams()` to `find_usages`; aggregate its manual missing-param message too. Declare
   `class_resolution` nowhere (response-only).
7. Add `TimelineNotFound = "TIMELINE_NOT_FOUND"` beside `TrackNotFound` in
   `CortexCore/Public/CortexTypes.h`.
8. Tests: create assets named `Foo_<guid>` and `AFoo_<guid>` in separate temp folders (generated
   classes `Foo_<guid>_C` / `AFoo_<guid>_C`; a `BP_` name would start with `B` and not exercise the
   strip). Assert `class_detail` and `class_hierarchy` with `AFoo_<guid>_C` resolve the AFoo class
   and `class_resolution.matched_by == exact_class_name`. Assert `AActor` reports `native_prefix`
   and `Actor` reports `exact_class_name`. Ambiguity via two loaded classes with one short name;
   use the simplest reliable fixture and clean up every created asset. Assert loaded and unloaded
   hierarchy child names are `<name>_C`. Add a router-path find_usages test for the aggregated
   missing-params message. Assert fake package refusals for both registry commands.

## Slice 3 — Usage fidelity and search

1. `CortexReflectNodeRefs`: add `GetDelegateMemberOwner(const UEdGraphNode*, const UClass* Context)`
   using `K2Node_BaseMCDelegate.h`; include the header in the `.cpp`.
2. `FindUsages`: parse `include_type_references` strictly (`HasField` + exact boolean, refusal on a
   present non-bool); gate the cast/spawn/SCS blocks. In the property branch add delegate nodes with
   the type mapping from the design. Build `usage_counts` while appending the reported references
   (same reported set and `limit` truncation as `total_usages`).
3. `CortexBPSearchOps.cpp`: recognize `UK2Node_AssignDelegate`, `AddDelegate`, `RemoveDelegate`,
   `ClearDelegate`, `CallDelegate` through `UK2Node_BaseMCDelegate`; match `GetPropertyName()` (not
   `GetDelegateName()`, which does not exist on the node class) and set the member type. Keep the
   template/title fallback.
4. Tests: source Blueprint with a dispatcher (`AddDispatcher` equivalent built through
   `FBlueprintEditorUtils`); target Blueprint with bind/unbind/clear/call nodes created through
   engine `FGraphNodeCreator` (`DelegateReference.SetExternalMember(..., SourceClass)`). Save the
   target package so the Asset Registry sees the dependency (an unsaved in-memory Blueprint is not a
   `find_usages` candidate); do not compile the target (unwired delegate pins would log compiler
   errors). `find_usages` reports four member references with the expected types and no `cast` when
   `include_type_references:false`. Search matches `OnDone` as `add_delegate`.

## Slice 4 — Timeline

1. Extend `CortexBPTimelineOps`:
   - Private adapters `FRichCurve <-> FCortexRichCurveData` for float/vector/color tracks.
   - `GetTimeline(Params)`: load Blueprint (read-only path), optional timeline filter and
     `max_keys`, serialize all four track arrays, `external_curve_path`, `is_event_curve`.
   - `ConfigureTimeline`: parse track-level settings and full float keys through the shared helper;
     sort keys, refuse duplicates; build `FRichCurveKey` arrays and call `SetKeys`; apply default/
     extrapolation only when supplied; keep the existing compile and `SkipSave` behavior; count all
     four track arrays in `track_count`.
   - `ExtractTimelineCurve(Params)`: as designed. Check destination existence before
     `CreatePackage`, open a transaction before creating, set `RF_Public | RF_Standalone`,
     `bIsEventCurve=true` for event tracks, and use `ValidateNewAssetPackageName`,
     `FAssetRegistryModule::AssetCreated`, `MarkPackageDirty`,
     `FCortexEditorUtils::NotifyAssetModified`, `UPackage::SavePackage`. A failed save returns
     `SAVE_FAILED`; a failed retarget compile returns `COMPILE_FAILED` before any save.
2. `CortexBPCommandHandler.cpp`: dispatch the two new commands; add `get_timeline` to the read-only
   command list; declare their params with strict booleans; extend `configure_timeline`'s
   declaration (nested full-key fields only change the description) and make `length` optional.
   Update the `search` description to include delegate member types.
3. Tests: assert all fields returned; round-trip configure→get (including `RCTM_User` tangents and
   `max_keys` flags); vector/linear-color/event track serialization; extraction copies
   keys/default/extrapolation for float, vector, color and event tracks and leaves the package dirty
   when `save:false`; `save:true` writes the asset and lists it in `saved_packages`; retarget sets the
   track pointer, `bIsExternalCurve`, and `external_curve_path`; event extraction sets
   `bIsEventCurve`; existing destination refuses; cleanup marks created packages garbage and removes
   temp assets. The `COMPILE_FAILED` branch is implemented but not exercised by automation (forcing a
   deterministic uncompilable Blueprint would import unrelated compiler-error log noise); the
   handler returns it before any save.

## Slice 5 — Data curve assets

1. New `CortexDataCurveAssetOps` with `GetCurve` and `SetCurveKeys`.
   - `LoadCurveAsset`: `ObjectPathToPackageName`; guard `FindPackage`/`DoesPackageExist` before any
     load; when the path names an object, `FindObject` first and only `LoadObject` when the package
     is known, so a wrong object name returns `ASSET_NOT_FOUND` without a SkipPackage warning; then
     classify float/vector/color.
   - `GetCurve`: optional `curve` channel filter and `max_keys`; serialize through the shared helper.
   - `SetCurveKeys`: require the package under `IsWritableMountedContentPath`; resolve the channel;
     parse keys through the shared helper (strict sorted); apply optional default/extrapolation;
     compare the result with the current `FCortexRichCurveData`; if identical return
     `changed:false` without a transaction/dirty mark; otherwise transaction, `Modify`, mark dirty,
     notify.
2. `CortexDataCommandHandler.cpp`: dispatch + declarations. `get_curve` StrictParams; `set_curve_keys`
   declares `asset_path`, `keys`, `curve`, `default_value`, `pre_infinity_extrap`,
   `post_infinity_extrap` (no save).
3. Tests: create `UCurveFloat`/`UCurveVector`/`UCurveLinearColor` in a `CreatePackage("/Game/Temp/
   CortexCurve_<guid>")` package (never saved; cleanup `MarkAsGarbage`); read back every field; set
   keys + settings on the float and on one vector channel; assert `changed`, dirty package, no save,
   an identical non-float-exact write returns `changed:false` with the dirty flag unchanged, and
   refusal paths (wrong class, unknown channel, missing channel for vector/color, duplicate time,
   read-only root). Guard tests assert `ASSET_NOT_FOUND` and zero SkipPackage/"Failed to find object"
   warnings for a missing package and a wrong object name.

## Slice 6 — Documentation, fallback, version

1. Update `docs/systems/cortex-reflect.md`, `cortex-blueprint.md`, `cortex-data.md`, and (parent
   sandbox) `docs/systems/INDEX.md` if the command table changes. Record the `ABP_Foo_C` divergence
   from `blueprint.*`.
2. Add `_COMPLETE_OR_REFUSE_POLICIES` entries for `data.get_curve` and
   `blueprint.get_timeline` in `MCP/src/cortex_mcp/response.py`, naming `curve`, `timeline_name`,
   and `max_keys`; add a Python policy test.
3. Build and run the editor so `Saved/Cortex/capabilities-cache.json` refreshes; run
   `uv run python scripts/sync_fallback.py`; copy the cache to
   `MCP/tests/fixtures/capabilities_cache_full.json`; update
   `test_capabilities.py::test_capabilities_fixture_reports_current_plugin_version` to the new
   `plugin_version`; run the Python suite. If the editor cache cannot be produced, update the
   fixture from the live capabilities response and record that in the verification report; never
   hand-edit `_fallback_generated.py`.
4. Version bump commit: `UnrealCortex.uplugin` `Version` 85→86 + `VersionName` 0.4.65, README
   status line, `MCP/pyproject.toml` 0.2.57→0.2.58, `uv lock` in `MCP/`.
5. Verification report in `docs/verification/2026-12-11-issue356.md` with exact build/test commands,
   results, live smoke outputs, and limitations.

## Verification commands

```
# build
export DOTNET_ROOT="$UE_58_PATH/Engine/Binaries/ThirdParty/DotNet/10.0/win-x64"
export DOTNET_MULTILEVEL_LOOKUP=0 DOTNET_ROLL_FORWARD=LatestMajor
"$UE_58_PATH/Engine/Binaries/DotNET/UnrealBuildTool/UnrealBuildTool.exe" CortexSandboxEditor Win64 Development -Project="$(pwd)/CortexSandbox.uproject" -WaitMutex -FromMsBuild

# Unreal tests
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Core+' }"
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Reflect+' }"
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Blueprint+' }"
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Data+' }"

# Python
cd Plugins/UnrealCortex/MCP && uv run pytest tests/ -v
```

## Rollback/cleanup

- Every test asset lives under `/Game/Temp` with a GUID suffix; cleanup marks packages garbage and
  removes saved files.
- No automatic reset/stash. The branch is `fix/356-reflect-resolution-curve-fidelity` inside the
  plugin submodule; parent gitlink updates are separate scope.
