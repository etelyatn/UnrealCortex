# Implementation: StateTree transition depth (UnrealCortex #453)

Design: `2026-12-22-issue453-statetree-transition-depth-design.md`. Branch `feat/issue453-statetree-transition-depth` in
`Plugins/UnrealCortex` and `cortex-toolkit`.

## Steps

1. Tests (red): `Source/CortexStateTree/Private/Tests/CortexStateTreeTransitionDepthTest.cpp` through
   `FCortexStateTreeCommandHandler`; a broadcasting test task in `CortexStateTreeMigrationTestTypes`.
2. `Operations/CortexSTTransitionPatch.{h,cpp}`: parse/validate/apply the params onto an `FStateTreeTransition` copy;
   serialize the readback object. `CortexSTTransitionOps` uses it for add and set; `SerializeState` uses the serializer.
3. `CortexSTBindingEditOps`: extract the listener planning (target, source, accessibility, type checks, replaced binding)
   used by `add_binding`, and reuse it for `delegate`.
4. `CortexStateTreeCommandHandler` params.
5. `MCP/src/tools/statetree/{preflight,composites}.py`, compose docstring/guide; pytest in
   `MCP/tests/test_statetree_composites.py`.
6. Toolkit: `cortex-statetree` skill/resources and surface fixture as `cortex-sync-toolkit` requires; plugin README;
   `docs/systems` StateTree page.

## Acceptance and proof

| Criterion | Proof |
|---|---|
| OnTick + condition + goto: validate, compile, dump lists condition and target | automation test |
| OnDelegate with listener fires; without listener refused | automation test running the compiled tree; live PIE once |
| OnEvent payload struct + consume read back; unknown struct refused | automation test |
| Delay readable and updatable | automation test |
| Succeeded/Failed/Parent/NextState accepted without selector; goto without target refused | automation test |
| Whitelist and `expected_fingerprint` still enforced; refusals leave asset untouched | automation test (fingerprint, dirty flag) |
| Reactivation, payloads, priority, enabled round-trip | automation test (payloads on a UE 5.9 build) |
| Compose with a same-call listener source | pytest + one live compose |

Regression: `Cortex.StateTree+`, StateTree pytest files, Clang syntax gate.
