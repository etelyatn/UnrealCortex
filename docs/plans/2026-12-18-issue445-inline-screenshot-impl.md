# Issue 445: capture_screenshot inline image content — implementation

**Design:** `docs/plans/2026-12-18-issue445-inline-screenshot-design.md`

## Files

| File | Change |
|---|---|
| `MCP/pyproject.toml`, `MCP/uv.lock` | add `pillow>=11,<13` runtime dependency |
| `MCP/src/cortex_mcp/editor_capture.py` (new) | validate/split `inline`/`max_width`/`max_bytes` into a new native-params dict, validate/load PNG through Pillow, downscale under caps, build metadata + image content; contain Pillow/OS errors as `INLINE_DELIVERY_FAILED` |
| `MCP/src/cortex_mcp/tools/routers.py` | intercept `editor.capture_screenshot` / `capture_editor_panel` in `make_router` after pagination checks; build `CallToolResult` only on inline success, keep text formatting for `inline=false` and failures |
| `MCP/src/cortex_mcp/tool_guides.py` | add `editor_cmd` on-demand note (inline options/default, bounds, path-only `inline=false`, no image from batch) |
| `MCP/README.md`, `README.md` | document the MCP-layer inline image contract (explicit CallToolResult pass-through, metrics/metadata text scope, `max_bytes` PNG-byte vs base64 wire size) and editor capture behavior |
| `MCP/tests/test_editor_capture_inline.py` (new) | TDD coverage for all acceptance rows, block order, bounds, validation, error containment, metrics/structured mode, and real stdio MCP client against a fake TCP peer |
| `UnrealCortex.uplugin`, `README.md`, `MCP/pyproject.toml`, `MCP/uv.lock` | patch version bump after verification |
| `cortex-toolkit` (separate repo/PR) | editor skill + tool reference docs, `scripts/sync-cortex-mcp-surface.py` Python-owned params for both capture commands, re-pinned `tests/fixtures/cortex-mcp-surface.json` |

## Steps

1. Red: add `tests/test_editor_capture_inline.py` using a fake connection and real
   `ToolOutputRegistrar` + `register_router_tools(..., ("editor",))` (in-process FastMCP), plus a
   real stdio MCP client against a tiny TCP peer server. Confirm it fails before the
   implementation exists.
2. Add Pillow dependency (`uv add pillow`), create `editor_capture.py`:
   - parse/validate options without mutating `params`; return a stripped copy for dispatch;
   - always `verify()` + `load()` the PNG; fast path returns exact bytes;
   - resize from the decoded source with `max(1, int(dim * 0.85))` until bytes fit or 1x1;
   - catch Pillow/OS errors and return a text-formatted canonical `INLINE_DELIVERY_FAILED` with
     native metadata.
3. Wire the editor capture branch into `make_router` after generic pagination/refusal checks and
   before the generic `send_command`/`format_response`; forward only the stripped params; let
   native errors use the existing `_format_ue_command_error` path.
4. Update router/tool-guide docs and READMEs.
5. Run the focused pytest files (new test + routers/tool_output/qa/capabilities/capability
   index/tool surface budget) and the fallback drift check
   (`uv run python scripts/sync_fallback.py --from-fixture --check`, expected unchanged).
6. Independent candidate review; fix supported findings and rerun affected tests.
7. Patch version bump commit; push, open PR, merge with expected-head protection; reconcile issue
   label/closure.
8. Cortex-toolkit sync PR pinned to merged plugin commit; run toolkit lint/taxonomy checks; merge.

## Notes

- Result block order: `TextContent` then `ImageContent` so existing `content[0].text` readers
  keep working; `ToolOutputRegistrar._build_result` passes the `CallToolResult` through untouched.
- `inline=false` returns the pre-existing text-only JSON string (no added keys).
- Full-resolution file at `path` is never rewritten.
- Failures are returned as JSON strings/dicts (not `CallToolResult`) so the registrar sets
  `isError=true`.
