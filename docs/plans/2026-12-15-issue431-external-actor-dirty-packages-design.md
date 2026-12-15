# Issue 431: deleting actors in a World Partition map leaves external packages dirty — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/431
Owner: UnrealCortex — `CortexLevel`

## Problem

In an OFPA/World Partition level, `level.spawn_actor` creates an external actor package for the
new actor. `level.delete_actor` destroys the actor, but the never-saved external package stays
loaded and dirty with only its garbage actor. `level.save_all` returns `{"saved": true}` without
clearing it, `core.list_dirty_packages` lists it, and `editor_restart` / `core.shutdown` with
`force` omitted refuses with `UNSAVED_CHANGES`. The same happens for newly-created actor folders
when the last actor in them is deleted.

## Root cause (source-confirmed, UE 5.8)

- `ULevel::CreateActorPackageInternal` (`Level.cpp:4693-4703`) and
  `FExternalPackageHelper::GetDefaultExternalPackageFlags` (`ExternalPackageHelper.cpp:16-19`)
  create external actor/folder packages with `PKG_EditorOnly | PKG_ContainsMapData |
  PKG_NewlyCreated`. External packages are saved by the one-file-per-actor scheme.
- `UWorld::DestroyActor` (`LevelActor.cpp:1055-1056`) marks the destroyed actor garbage and its
  package dirty. `UPackage::IsEmptyPackage` (`SavePackageUtilities.cpp:1577-1612`) ignores
  garbage/transient objects, so the package is empty once the actor is destroyed.
- `FEditorFileUtils::EnumerateDirtyWorldPackages` (`FileHelpers.cpp:5666-5675`) deliberately skips
  dirty external packages that have `PKG_NewlyCreated && UPackage::IsEmptyPackage`. The fast path
  in `InternalSavePackagesFast` (`FileHelpers.cpp:4090-4135`) also only saves packages whose file
  already exists. `level.save_all` calls `FEditorFileUtils::SaveDirtyPackages(..., bFastSave=true)`,
  so it returns success while leaving those packages dirty.
- `FCortexDirtyPackageOps::CollectDirtyPackages` lists every loaded dirty package (apart from
  transient/script/PIE/memory exclusions); both `core.list_dirty_packages` and the non-forced
  `core.shutdown` guard use it.
- `spawn_actor(folder=...)` / `set_folder` also creates `UActorFolder` external packages when the
  level uses actor folders (World Partition always does). Destroying an actor does not remove its
  now-empty, session-created folder; its package also stays dirty.

## Decisions

1. **Clean the transient actor package on delete.** In `level.delete_actor` (editor world only,
   inside the delete transaction), clear the dirty flag on the actor's external package when it is
   a never-saved external package (`PKG_NewlyCreated | PKG_ContainsMapData`, not PIE) and
   `UPackage::IsEmptyPackage` is true after `DestroyActor`. Saved packages (`PKG_NewlyCreated`
   cleared) stay dirty so the deletion itself remains pending user save. Clearing the dirty flag
   inside the transaction records the package state in the undo buffer; undo restores the actor
   and dirty package.
2. **Remove empty actor folders created by Cortex folder assignment.** `spawn_actor(folder=...)`
   and `set_folder` remember which external actor folders their folder assignment newly created
   (packages present before the call are excluded). After `delete_actor` destroys the actor, walk
   its folder and empty parents and delete only tracked folders whose external package is still
   newly created and that no loaded actor, World Partition actor descriptor, or child folder still
   references; clear the folder package's dirty flag once the folder is garbage/empty.
   `set_folder` applies the same cleanup to the folder the actor left. User-created or saved
   folders are never deleted.
3. **Make `level.save_all` clean skipped empty external packages.** Before calling
   `FEditorFileUtils::SaveDirtyPackages`, clear the dirty flag on every loaded dirty package that
   satisfies the same never-saved empty external package predicate. This covers empty external
   packages created by paths outside `level.delete_actor` (for example editor Python/UI deletion),
   while saved empty packages remain dirty for the engine fast save to delete their files.
   Never-saved external folders that still contain a live `UActorFolder` object are not empty
   packages and are not swept by `save_all` (use `delete_actor`/`set_folder` for Cortex-created
   folders).

Non-goals: changing `core.list_dirty_packages` or the shutdown guard to filter packages (cleanup
keeps the raw dirty state truthful); changing `save_all`'s existing fast-save behavior for
never-saved **non-empty** packages; removing user-created empty folders; changing
`core.save_asset`.

## Compatibility

Response shapes and command parameters are unchanged. PIE deletion is untouched. Only public
engine editor APIs are used. The cleanup remains inside the existing delete transaction so
undo/redo preserves the actor and folder, and the saved-actor deletion path still leaves the
package dirty for `save_all` to persist.
