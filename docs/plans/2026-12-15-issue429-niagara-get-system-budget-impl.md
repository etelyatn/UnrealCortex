# Issue 429: Niagara `get_system` default budget — implementation

Design: `docs/plans/2026-12-15-issue429-niagara-get-system-budget-design.md`.

## Files

| Area | Change |
|---|---|
| `Source/CortexNiagara/Private/Operations/CortexNiagaraReadOps.cpp` | Default `include` selects summary sections `emitters`, `user_params`, `bounds`, `compile`; `stacks` remains explicit via `include`. |
| `Source/CortexNiagara/Private/CortexNiagaraCommandHandler.cpp` | `get_system` and `include` descriptions name the default summary and `stacks` opt-in. |
| `Source/CortexNiagara/Private/Tests/CortexNiagaraReadTest.cpp` | Red tests for summary default, user parameter default, compact size under 40,000 on SimpleExplosion and a temp 3-emitter project system, and explicit `stacks`/`get_emitter` detail. |
| `MCP/src/cortex_mcp/response.py` | Add `niagara.get_system` complete-or-refuse policy naming each limit's section (`param_limit`, `emitter_limit`; `module_limit`/`input_limit` with `stacks`), `get_emitter` + `usage`, and `include` narrowing. |
| `MCP/tests/test_pagination_contract.py` / `test_niagara_domain.py` | Red tests for refusal wording/selectors and router dispatch of oversized `niagara.get_system`. |
| `MCP/tests/fixtures/capabilities_cache_full.json` | Mirror updated `get_system` descriptions. |
| `MCP/src/cortex_mcp/_fallback_generated.py` | Regenerate/check from fixture (names/types unchanged unless schema changes). |
| `README.md` | Niagara inspection summary mentions summary default + `include: ["stacks"]`. |
| `docs/plans/2026-12-13-issue379-cortex-niagara-design.md` | Update `get_system` contract to point at the new default. |
| `docs/verification/2026-12-15-issue429.md` | Record red/green evidence, build, suites, review, and limits. |
| `cortex-toolkit/` (separate branch/PR) | Update `skills/cortex-niagara/SKILL.md`, `resources/niagara-development.md`, and `templates/domains/niagara.md`; run the surface fixture `--check` (parameter names unchanged, no re-pin). |

## Ordered TDD steps

1. **RED Python refusal.** Add a test that sends oversized `niagara.get_system` data through the
   router (and/or `format_response`), asserts `RESPONSE_TOO_LARGE`, `reader_complete: false`, no
   `_truncated`/`"no truncatable array"`, and `_suggestion` names `emitter_limit`, `module_limit`,
   `input_limit`, `param_limit`, `include`, and `stacks`. Run it and observe failure.
2. **GREEN Python.** Add the `niagara.get_system` policy to `_COMPLETE_OR_REFUSE_POLICIES`; re-run
   the targeted tests.
3. **RED C++ summary.** Update the read tests:
   - default `get_system` returns `emitters` without `stacks`, `user_params`, and `bounds`;
   - explicit `include: ["stacks"]` still exposes a module input with a local value;
   - a temp copy of SimpleExplosion plus a `User.TestFloat` default (created through
     `GetExposedParameters().AddParameter` like the existing authoring test, since
     `set_user_parameter` writes only an existing parameter) returns 3 emitters and the
     parameter default, and its compact JSON is under 40,000 chars;
   - default SimpleExplosion response is also under 40,000 chars and has no emitter `stacks`;
   - live MCP verification records compact response sizes on SimpleExplosion and
     `/Game/LevelPrototyping/Interactable/JumpPad/Assets/NS_JumpPad`.
   Run `Cortex.Niagara.Read+` after building and observe the new assertions fail.
4. **GREEN C++.** Change default include selection; update command/param descriptions. Build and
   re-run `Cortex.Niagara.Read+`.
5. **Docs/schema sync.** Update capabilities fixture, regenerate/check fallback, plugin README,
   issue 379 contract note, design/impl/verification docs; create toolkit branch and update its
   Niagara skill/resource/template plus pinned surface fixture.
6. **Full verification.** Build `CortexSandboxEditor Win64 Development`; run
   `RunTests.ps1 'Cortex.Niagara+'`; run staged Python non-e2e suite; run clang syntax gate on
   changed C++ files; start a built editor and record live MCP `get_system` compact sizes on
   SimpleExplosion and `/Game/LevelPrototyping/Interactable/JumpPad/Assets/NS_JumpPad`; independent
   candidate review; fix any confirmed findings and refresh affected checks.
7. **Release/PR.** Separate patch bump commit (`UnrealCortex.uplugin` `Version` `126` -> `127` and
   `VersionName` `0.4.105` -> `0.4.106`, MCP `0.2.98` -> `0.2.99`, README status, `uv lock`), push,
   open PR linking issue #429, confirm remote head/base and checks, merge, reconcile issue labels,
   delete task branch, and handle the toolkit companion PR separately.
