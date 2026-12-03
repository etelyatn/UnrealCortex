# Issue 319 design: `DeterminesOutputType` retyping in `graph.apply_patch`

**Request:** [UnrealCortex#319](https://github.com/etelyatn/UnrealCortex/issues/319). When `graph.apply_patch` sets a pin default (via `nodes[].defaults` or `pin_updates[]`) on a pin referenced by a `UFunction`'s `DeterminesOutputType` metadata (e.g. `UCommonUILibrary::FindParentWidgetOfType` or `UGameplayStatics::GetActorOfClass`), the dynamic output pin retains its base type (`UUserWidget` / `AActor`) instead of retyping to the chosen class, causing downstream links in the same patch to fail with `PIN_TYPE_MISMATCH`.

Both `defaults` and `pin_updates` reproduce on `main` (`f23bc81c`, 0.4.49): the red tests in `CortexGraphPatchDeterminesOutputTypeTest.cpp` fail at preview with `Schema rejected connection` (`PIN_TYPE_MISMATCH`).

## Decisions

### 1. Notify `Node->PinDefaultValueChanged(Pin)` on all default writes (`FCortexGraphPinDefaults`)

In Unreal Engine (`UEdGraphSchema_K2::TrySetDefaultObject`, `TrySetDefaultValue`), writing a non-text pin default notifies `Node->PinDefaultValueChanged(Pin)`. For `UK2Node_CallFunction`, `PinDefaultValueChanged` runs `FDynamicOutputHelper(Pin).ConformOutputType()`, which retypes output pins driven by `DeterminesOutputType` / `DynamicOutputParam`.

- Extract `NotifyPinDefaultChanged(UEdGraphNode* Node, UEdGraphPin* Pin, bool bAlreadyNotified)` in `CortexGraphPinDefaults.cpp`:
  - Preserves the `UK2Node_GenericCreateObject` `bDisableOrphanPinSaving = true` + `ReconstructNode()` lifecycle on `ClassPin`.
  - Calls `Node->PinDefaultValueChanged(Pin)` for all non-null default writes in `ApplyDefault` (hard/soft class, hard/soft object, scalar/enum).
  - Skips duplicate `PinDefaultValueChanged` when `ApplyNullReference` already notified via `Schema->TrySetDefaultObject`.

### 2. Apply defaults on `PlanningGraph` before signature capture and connection checks (`CortexGraphPatchOps`)

`Preflight` previously only called `Validate` without writing defaults onto the transient `PlanningGraph` nodes, and captured `resolved_pins` before `defaults` were even validated.

- **Transient safety:** Mark `PlanningBlueprint->Status = BS_BeingCreated` (matching `MarkBlueprintAsModified`'s guard) and clear `RF_Transactional` / set `RF_Transient` on cloned planning nodes in `CloneExistingGraphIntoPlanningGraph`.
- **`nodes[].defaults`:** Register `PlannedNode` on `PlanningGraph` after compatibility and cross-graph checks, run `ApplyPlannedTaggedDefaults` (which validates and calls `FCortexGraphPinDefaults::ApplyDefault`), then capture `AddPlannedPinSignature(PlannedNode, NormalizedNode)` and run `ComparePlannedNodeAgainstNative` for reuse reconciliation.
- **`pin_updates[]`:** After `Validate` and duplicate-target checks, call `FCortexGraphPinDefaults::ApplyDefault` on the planned node in `PlanningGraph` so dynamic output pins retype before `disconnect` / `connections` validation. Re-resolve the updated pin fail-closed after `ApplyDefault` in case `ReconstructNode` replaced the pin instance.
- **Rollback (`RestoreNodePinState`):** Step 1 (`RestorePinState`) and Step 3 already restore every journaled pin's `PinType` (including `ReturnValue`), `DefaultValue`, `DefaultObject`, and `DefaultTextValue`; no extra `PinDefaultValueChanged` replay branch is needed outside `UK2Node_ConstructObjectFromClass`.

## Non-goals

- No change to `graph.set_pin_value` (`CortexGraphNodeOps::SetPinValue`) or `graph.describe_node`.
- No change to `apply_patch` request/response JSON schema or error codes.

## Acceptance

| Criterion | Proof |
|---|---|
| `nodes[].defaults` on a `DeterminesOutputType` pin retypes the output pin for preview, apply (`compile=false` and `compile=true`), readback, and idempotent replay | `Cortex.Graph.Authoring.Patch.DeterminesOutputType.DefaultsAndConnect` |
| `pin_updates[]` on an existing `DeterminesOutputType` pin retypes the output pin for same-patch connections, preserves `PIN_TYPE_MISMATCH` on incompatible classes, and reverts on `null` | `Cortex.Graph.Authoring.Patch.DeterminesOutputType.PinUpdatesAndConnect` |
| Failed apply with `pin_updates` on a `DeterminesOutputType` pin rolls back both input default and output pin type cleanly | `Cortex.Graph.Authoring.Patch.DeterminesOutputType.PinUpdatesRollback` |
