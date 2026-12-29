# LLM wiki in the plugin: implementation (issue #528)

Design: `2026-12-29-llm-wiki-design.md`. Plugin paths are relative to the plugin root.

## Order

1. **Start.** After issue #520 is merged and the tree is clean: pull, branch
   `feat/528-llm-wiki` in the plugin, add both documents under `docs/plans/`.
2. **Baseline.** Run the playtest task headless on unchanged `main` (see Measurement).
3. **Loader** `MCP/src/cortex_mcp/wiki.py`. Tests first in `MCP/tests/test_wiki.py`: page list,
   front matter stripped, domain lookup, version header, unknown page, packaged fallback path.
4. **Routing** in `capability_index.py` and `tools/routers.py`: `page` added to the accepted
   params; default reply is the index; `page: "commands"` is the former default; domain notes come
   from pages. Update `test_capabilities.py`, `test_tool_surface_budget.py` and the resource
   description first, watch them fail, then change code.
5. **Notes move.** Split `TOOL_GUIDES` into pages, delete `tool_guides.py`. Keep the animation
   notes computed (they depend on live commands).
6. **Errors help.** Test through a public tool: a listed code gains `help`, an unlisted one does
   not. Implement in `tool_output.py`.
7. **Pointers.** `FastMCP("cortex", instructions=...)` (under 600 characters) and the core router
   description (stays under its 900 cap). Test both.
8. **Pages.** Write from plugin source plus the three toolkit harvest reports.
9. **Content checks** (design "Checks") and `.github/workflows/mcp-checks.yml`.
10. **Packaging.** `force-include` in `MCP/pyproject.toml`; verify both `uv run` (editable) and a
    built wheel serve the index.
11. **Live trial.** Run every example on a sandbox editor; fix pages from what happened.
12. **Repository tidy.** README, `MCP/README.md`, remove `MCP/.pytest-merge/` and ignore it,
    patch version bump.
13. **Measurement** after, same task and model.
14. **Review and merge** the plugin PR (full Python suite green, `/opencode-review` approved).
15. **Workspace PR**: toolkit retirement, gitlink, a "Do not get stuck" section in `CLAUDE.md` and
    `AGENTS.md` (shell and waiting rules, requested by the owner), same review gate.
16. **Toolkit repository**: PR marking it legacy (README note, description), same review gate; close
    its open issue with a pointer. Do not archive.

## Measurement

Same prompt, same model, fresh headless session in the sandbox folder, once before and once after:
"Start a play session, confirm it is running, press the jump key, take a screenshot, stop, and
report what you saw." Record from the JSON result: input and output tokens, number of turns,
elapsed time; from the transcript: number of Cortex calls. Put the table in the PR.

## Verification

- `uv run pytest tests/ -m "not e2e"` green.
- Live trial log of the examples.
- Fresh headless agent completes the playtest using the index and one page, without reading source.
- No C++ change, so no Unreal build or automation run is part of acceptance.
