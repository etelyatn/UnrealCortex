# Issue 431: external actor package cleanup — implementation plan

- **Design:** `Plugins/UnrealCortex/docs/plans/2026-12-15-issue431-external-actor-dirty-packages-design.md`
- **Issue:** https://github.com/etelyatn/UnrealCortex/issues/431
- **Branch:** `Plugins/UnrealCortex`, `fix/issue431-empty-external-actor-packages`

## Changes

| File | Change |
|---|---|
| `Source/CortexLevel/Private/CortexLevelUtils.{h,cpp}` | `IsEmptyNewExternalPackage` / `ClearEmptyNewExternalPackageDirtyFlags`: never-saved external map-data package (`PKG_NewlyCreated | PKG_ContainsMapData`, not PIE) with `UPackage::IsEmptyPackage`; clear the dirty flag on every matching loaded dirty package. `SetActorFolderTrackingCreated` records only external actor folders newly created by a folder assignment; `CleanupTransientActorFolders` deletes tracked, newly-created, unreferenced empty folders (loaded actors, World Partition actor descriptors, child folders checked), clearing their packages. |
| `Source/CortexLevel/Private/Operations/CortexLevelActorOps.cpp` | `spawn_actor` uses `SetActorFolderTrackingCreated`; `delete_actor` editor branch captures the actor's external package, level, and folder before `DestroyActor`, then clears the empty never-saved actor package and runs `CleanupTransientActorFolders` inside the delete transaction. |
| `Source/CortexLevel/Private/Operations/CortexLevelOrganizationOps.cpp` | `set_folder` uses tracked folder assignment and cleans the tracked folder it left when the actor moved out. |
| `Source/CortexLevel/Private/Operations/CortexLevelStreamingOps.cpp` | `save_all` calls `ClearEmptyNewExternalPackageDirtyFlags()` before `FEditorFileUtils::SaveDirtyPackages`. |
| `Source/CortexLevel/Private/Tests/CortexLevelStreamingTest.cpp` | `Cortex.Level.Streaming.DeletedExternalActorSaveAll`: OFPA + actor folders fixture, spawns via router in a folder, deletes, checks actor/folder packages clean, undo restores actor/folder/dirty state, re-delete, `save_all`, `core.list_dirty_packages` has no package for the temp map. `Cortex.Level.Streaming.DeletedSavedExternalActorSaveAll`: saved actor package stays dirty after delete and is cleaned by `save_all`. `Cortex.Level.Streaming.SaveAllClearsEngineDeletedExternalActor`: engine-side delete leaves a dirty empty package and `save_all` clears it. `Cortex.Level.Streaming.TransientFolderCleanup`: sibling references, user-created parent retention, tracked child/parent removal, and `set_folder` move-out cleanup. |

## Ordered steps

1. Red: add the OFPA delete + `save_all` + `core.list_dirty_packages` test; watch it fail with the
   empty exporter package still dirty and listed after `save_all`.
2. Green: add shared predicate/cleanup helper, tracked folder assignment, delete-time
   actor/folder cleanup, and `save_all` pre-cleanup.
3. Add saved-actor, engine-delete `save_all`, folder-safety, and undo assertions.
4. Verify: build, `Cortex.Level+`, focused `Cortex.Core.DirtyPackages+`/undo sanity, Clang syntax
   gate, independent candidate review, plugin patch version bump.
5. Docs: parent `docs/systems/cortex-level.md` and `docs/verification/2026-12-15-issue431.md`.
