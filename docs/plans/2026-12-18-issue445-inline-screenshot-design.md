# Issue 445: capture_screenshot inline image content — design

**Request:** [UnrealCortex#445](https://github.com/etelyatn/UnrealCortex/issues/445).
`editor.capture_screenshot` and `editor.capture_editor_panel` write a PNG and return its path in
JSON. A client that wants to inspect the viewport must fetch the file outside the MCP channel.
Return the image directly as an MCP image content block alongside the existing JSON metadata.

## Evidence (2026-12-18, `main` 5480d89d, plugin 0.4.110)

- `FCortexEditorViewportOps::CaptureScreenshot` / `CaptureEditorPanel`
  (`Plugins/UnrealCortex/Source/CortexEditor/Private/Operations/CortexEditorViewportOps.cpp`)
  write an opaque PNG at `output_path` (absolute after `ResolveCaptureOutputPath`) and return a
  JSON object: `path`, `width`, `height`, `file_size_bytes`, `capture_time_ms`, plus
  `source`/`includes_ui`/`view`/`pie_active`/`camera_provenance` (screenshot) or
  `panel`/`widget_type`/`window_title`/`match_count`/`asset_path`/`editor_name` (panel).
- The MCP `editor_cmd` router (`MCP/src/cortex_mcp/tools/routers.py`, `make_router`) forwards
  `{command, params}` to `connection.send_command` and formats the JSON data as one text block.
- `ToolOutputRegistrar._build_result` (`MCP/src/cortex_mcp/tool_output.py`) already passes an
  explicit `CallToolResult` through untouched, preserving its content blocks, and `_with_metrics`
  reads the first text block for size telemetry.
- `MCP/pyproject.toml` has no image library; Pillow resolves and installs in the MCP environment.

## Decisions

### D1 — MCP-layer interception only

The native commands keep their current JSON payload and parameters. `editor_cmd` intercepts
`capture_screenshot` and `capture_editor_panel` before `connection.send_command`, validates and
strips the MCP-only options, and builds the public result:

| Option | Type | Default | Validation |
|---|---|---|---|
| `inline` | boolean | `true` | must be a JSON boolean; `false` keeps the exact prior text-only JSON reply and rejects `max_width`/`max_bytes` |
| `max_width` | integer | `1280` | 16..16384 px; integer, not boolean |
| `max_bytes` | integer | `1048576` (1 MiB) | 256..33554432 bytes; integer, not boolean; hard ceiling on the delivered PNG bytes |

Invalid options return `INVALID_FIELD` before any native capture (no file written). Unknown other
parameters stay the native command's responsibility. `core.batch`/`batch_query` subcommands keep
returning JSON (no image block); inline mode is an `editor_cmd` tool contract.

### D2 — Result content and metadata

When `inline` is true and the PNG is delivered, the tool returns a `CallToolResult` with two
blocks, text first so existing consumers that read the first text block keep working:

1. `TextContent`: compact JSON of the native data object unchanged, plus
   `inline_width`, `inline_height`, `inline_bytes`, `inline_mime_type` (`"image/png"`) and
   `inline_downscaled` (`bool`, true when delivered dimensions differ from the captured file).
2. `ImageContent`: `type: "image"`, `mimeType: "image/png"`, base64 of the delivered PNG.

The full-resolution PNG stays untouched at `path`; `width`/`height`/`file_size_bytes` continue to
describe that file. (`path` is the existing response field; it is not renamed to `output_path`.)

### D3 — PNG validation, bounds and downscaling

- The file is always decoded and validated as PNG through Pillow (format check plus `verify()` and
  a full `load()`), even when no resize is needed; source dimensions come from the decoded image.
  Corrupt/truncated data or a non-PNG file under a `.png` name is refused, never emitted as an
  `image/png` block.
- If the decoded source fits `max_width` and the file's PNG bytes fit `max_bytes`, the exact file
  bytes are returned in the image block (`inline_downscaled=false`).
- Otherwise Pillow resizes a copy from the decoded source with LANCZOS. First re-encode at the
  width-fit dimensions (possibly unchanged from the source when only `max_bytes` is exceeded,
  without resampling); if still over `max_bytes`, compute both dimensions as
  `max(1, int(dim * 0.85))` from the previous iteration's target, re-resizing from the decoded
  source every iteration, until the encoded PNG fits or both dimensions reach 1x1 (if one
  dimension is already 1 it keeps shrinking the other). If the 1x1 PNG still exceeds
  `max_bytes`, delivery fails. The full file on disk is never modified.
- A missing/unreadable/non-PNG/corrupt file or an unmeetable `max_bytes` returns
  `INLINE_DELIVERY_FAILED` as the normal text-formatted failure JSON (so the registrar sets
  `isError=true` and returns no image block), with the native metadata merged into details; the
  file remains on disk. Pillow/OS errors are caught inside the capture helper and never escape
  the tool. A native command failure is formatted unchanged, text-only.
- Pillow is added as an MCP dependency (`pillow>=11,<13`, Python 3.10-compatible) rather than hand-writing PNG
  decode/resize filters; the decoded image is 8-bit RGB/RGBA from the editor's opaque PNG writer.

### D4 — Metrics, structured mode, docs and surface sync

- Inline results are explicit `CallToolResult` pass-throughs: in both text and structured modes
  the client gets the text metadata block plus the image block; `structuredContent` stays unset
  (the existing explicit-result contract in `tool_output.py`). Response-size telemetry
  (`_meta.cortex`, `record_response_size`) counts the compact JSON metadata text block only;
  `max_bytes`/`inline_bytes` measure raw PNG bytes, so the base64 image block is up to ~4/3 of
  `max_bytes` on the wire. Both behaviors are documented in `MCP/README.md`.
- Update `MCP/README.md`, plugin `README.md` editor section, and `TOOL_GUIDES["editor_cmd"]`
  so `core.capabilities {domain: "editor"}` advertises the MCP-layer options and default inline
  image.
- No native `GetSupportedCommands` change: capabilities cache, fallback generator/fixture and
  `mcp_tool_signature_snapshot.json` stay unchanged.
- `cortex-toolkit`: update `skills/cortex-editor/SKILL.md` and
  `resources/mcp-tool-reference.md`; add `inline`, `max_width`, `max_bytes` as Python-owned params
  for both `editor.capture_screenshot` and `editor.capture_editor_panel` in
  `scripts/sync-cortex-mcp-surface.py`, re-pin `tests/fixtures/cortex-mcp-surface.json` to the
  merged plugin ref, and run the toolkit name/surface tests.

## Excluded slices

- No native C++ changes, no new C++ command, no capabilities/fallback/fixture regeneration.
- No inline images from `qa_test_step`/`scenario_compose` internal `editor.capture_screenshot`
  calls or `core.batch` steps.
- No changes to `editor.get_viewport_info` or other commands.

## Verification

- New Python unit tests (red first) with a fake connection through the real
  `ToolOutputRegistrar`/FastMCP registration:
  - default `capture_screenshot` returns text block first then image block (lock block order);
    image base64 decodes as a valid PNG whose size matches reported
    `inline_width`/`inline_height`; native JSON fields preserved; caller params dict not mutated;
    fast path bytes are identical to the file (`inline_downscaled=false`).
  - oversized width and oversized byte PNGs are downscaled inline under both caps while the file
    at `path` stays full resolution; byte-cap-only re-encode at unchanged dimensions reports
    `inline_downscaled=false`; extreme aspect ratio converges; delivered dims/bytes/flag reported.
  - `inline=false` returns only the prior text JSON (no added keys); `capture_editor_panel` gets
    the same inline behavior; neither command forwards `inline`/`max_width`/`max_bytes` natively.
  - invalid types/ranges and bounds with `inline=false` return `INVALID_FIELD` before dispatch.
  - native failure stays text-only error; missing, non-PNG, truncated/corrupt PNG paths return
    `INLINE_DELIVERY_FAILED` with `isError=true`, no image block, native metadata retained, file
    left on disk; an unmeetable byte cap at 1x1 fails the same way.
  - structured response mode still returns text+image blocks; metrics count the metadata text.
  - real stdio MCP client session and a tiny TCP peer server receive an MCP `image` content block
    (wire-level check, not just an in-process CallToolResult).
- `uv run pytest` on the new test file and affected tests (`test_routers.py`,
  `test_tool_output.py`, `test_qa_tools.py`, `test_capabilities.py`, `test_capability_index.py`,
  `test_tool_surface_budget.py`) plus the fallback drift check. Existing
  `test_mcp_scenarios.py::test_scenario_editor_viewport` stays on the default inline path and its
  `content[0].text` reader is covered by the text-first order.
- Live smoke against a running editor if available: `editor_cmd capture_screenshot` (editor and
  PIE sources) and `capture_editor_panel`, confirming metadata `source`/`includes_ui` accuracy and
  a decodable inline PNG.
- Cortex-toolkit sync: re-pin surface fixture and run `tests/test_cortex_tool_names.py` plus the
  shell checks (`test-skill-taxonomy.sh`/manifest parity) after the plugin merge.
