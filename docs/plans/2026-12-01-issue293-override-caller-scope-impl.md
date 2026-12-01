# Issue 293 implementation: override-event caller scope

**Design:** `docs/plans/2026-12-01-issue293-override-caller-scope-design.md`

**Request:** [UnrealCortex#293](https://github.com/etelyatn/UnrealCortex/issues/293)

## Changes

| Area | File | Change |
|---|---|---|
| Caller scan | `Source/CortexGraph/Private/Operations/CortexGraphOverrideEvents.cpp` | Dispatch class for a normal call is its self/target scope, plus the class of the pin linked into the self pin for editor-made external calls; for `UK2Node_CallParentFunction` it is the owning Blueprint's direct parent class. A call is reported only when that class is the removed Blueprint's generated/skeleton class or a subclass. |
| Completeness | same | Candidate packages are the removed Blueprint's package, every derived Blueprint package from `IAssetRegistry::GetDerivedClassNames`, and the referencers of each. The declaring engine package and ancestor class packages are no longer scanned; the loaded-candidate cache stays. |
| Contract docs | `Source/CortexGraph/Private/Operations/CortexGraphOverrideEvents.h`, `Source/CortexGraph/Private/CortexGraphCommandHandler.cpp` | Describe direct-dispatch callers, linked self-pin scope and derived-package completeness. |
| Tests | `Source/CortexGraph/Private/Tests/CortexGraphIssue293OverrideCallerScopeTest.cpp` | Sibling parent/self/declaring-class-linked calls excluded; subclass self call, target-typed external call and editor-made owner call included; unsaved engine event has no unloaded referencers; an unloaded grandchild package blocks completeness. |
| Tests | `Source/CortexGraph/Private/Tests/CortexGraphIssue277RemoveNodesOverrideTest.cpp`, `CortexGraphIssue277ReviewTest.cpp` | Narrowed caller expectations and target-package completeness fixtures. |

## Semantics

- `blueprint_callers` is a direct-dispatch set: a call node qualifies when its dispatch class is
  `Normalize(Blueprint->GeneratedClass)` or a child of it. For a normal `UK2Node_CallFunction` whose self pin is
  linked, the class of the linked pin is the dispatch class (self-context or external); a linked `PSC_Self` pin
  resolves to the owning Blueprint's class. Otherwise the node's own self/target reference scope is used. For
  `UK2Node_CallParentFunction` the dispatch class is the owning Blueprint's `ParentClass` (the implementation the
  node invokes).
- Sibling and unrelated Blueprint calls no longer qualify, even when the function is declared on a common ancestor.
- `blueprint_callers_complete` requires the declaration resolved, the asset registry ready, and every candidate
  package loaded. Candidates are the Blueprint's own package, its derived Blueprint packages, and their
  asset-registry referencers. `unloaded_referencers` stores the unloaded candidates (sorted, capped at 50).
- An unresolved declaration still publishes empty callers, an empty unloaded list and `complete: false`.
- Removal behavior, cascade expansion, response envelope and native-caller reporting are unchanged.

## Verification commands

```bash
# Build
ENGINE_PATH=$(python cortex-toolkit/lib/cortex_config.py --project-dir . --get engine.path | tr -d "\r")
export DOTNET_ROOT="$ENGINE_PATH/Engine/Binaries/ThirdParty/DotNet/10.0/win-x64"
"$ENGINE_PATH/Engine/Binaries/DOTNET/UnrealBuildTool/UnrealBuildTool.exe" CortexSandboxEditor Win64 Development \
  -Project="$(pwd)/CortexSandbox.uproject" -WaitMutex -FromMsBuild

# Focused native tests
rtk proxy powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \
  "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Graph.Issue293+' }"
rtk proxy powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \
  "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Graph.Issue277.RemoveNodes+' }"
rtk proxy powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \
  "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Graph.Issue277.Review.OverrideEvents+' }"
```
