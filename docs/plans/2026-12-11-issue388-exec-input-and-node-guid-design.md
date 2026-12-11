# Issue 388: exec input links and node GUID addressing

Date: 2026-12-11
Issue: https://github.com/etelyatn/UnrealCortex/issues/388
Status: Implemented, pending review/merge

## Scope

Two defects reported from one authoring session:

1. `graph.apply_patch` refuses a second link into an exec input that already has a link,
   with `Input '<guid>.execute' has competing connection/default`. Unreal execution
   inputs are many-to-one (`Cast Failed` into an already-reached `Return Node` is the
   reported case); the single-link rule applies to data inputs only.
2. `graph.connect` resolves nodes by object name only, so the node GUIDs
   `graph.apply_patch` returns in `node_mappings` fail with `NODE_NOT_FOUND`, even though
   other graph commands document `node_id or node_guid` identifiers.

## Decisions

1. **The schema stays the edge authority.** `UEdGraphSchema_K2` already models the
   difference: a second link into an exec input answers `CONNECT_RESPONSE_MAKE`, while a
   data input that already has a link answers `BREAK_OTHERS_*`. The patch normalizer
   therefore only stops applying its explicit data-input exclusivity checks to exec
   inputs; it does not add an exec-specific rule of its own. The existing
   `CanCreateConnection == MAKE` requirement remains, so a duplicate edge still refuses
   (an already-linked exec output answers `BREAK_OTHERS_A`) and conversion/promotion
   stays out of the patch.
2. **`FindNode` accepts the two documented identifiers.** The shared resolver matches
   the object name first, then the node GUID. Unknown values keep `NODE_NOT_FOUND`.
   This makes `connect`, `disconnect` and every other `FindNode` caller accept the
   `node_guid` form that `apply_patch`, `remove_nodes`, `split_getter` and `auto_layout`
   already publish and accept.
3. **Published contract text follows behavior.** The `connect`/`disconnect` parameter
   descriptions name both identifier forms, and the `apply_patch` `connections`
   description states that exec inputs keep existing links and accept several sources
   while data inputs are exclusive.
4. **The authoritative readback agrees with the fan-in.** `ComparePlannedEdges` must
   require the planned edge to exist on the target pin; the single-link requirement stays
   for data inputs only. Without this the command route would preview and apply a fan-in
   and then roll it back as `VERIFICATION_FAILED`. The implementation parent-call
   terminal is not fanned in: the normalizer keeps the competing-input refusal for an
   already-linked exec input of `UK2Node_CallParentFunction` (a splice disconnects the
   entry link first, so that path still passes), and `CompareImplementationParentCall`
   stays strict. Preview and readback therefore cannot disagree.

## Out of scope

- Changing `graph.connect`'s schema behavior for data inputs (outside a rollback batch the
  schema replaces a break-others link, as before).
- Accepting `node_guid`-only endpoint forms in `apply_patch` `connections`; that shell
  already has an explicit `node_guid` field.
- Exec-input link semantics inside rollback-enabled batches (the batch journal records
  and verifies the created link itself; no input-count assertion is added).
