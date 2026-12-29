# LLM wiki in the plugin: design (issue #528)

## Goal

A small linked wiki that ships with the plugin and tells an LLM agent what Cortex can do and how,
at the lowest token cost that still lets it act. It replaces Cortex Toolkit.

## Accepted scope

Everything in the issue body and its follow-up comment:

1. `docs/wiki/`: index, task pages, errors page, explicit "not supported" list.
2. No copied parameter lists. One tried example per command with the common parameters.
3. One layout per page: when to use, copy-ready example, what comes back, traps, what to use instead.
4. Served through `core.capabilities`, so a client that cannot read files gets every page.
5. `core.capabilities` default reply becomes the short index.
6. The MCP server instructions and the core tool description point to the wiki.
7. Errors name the page that fixes them.
8. `tool_guides.py` text moves into the wiki; the module no longer holds prose.
9. Tests run in CI: commands exist, example parameters exist, links resolve, size limits hold.
10. The served page states the plugin version it ships with.
11. Reply-size costs are stated on commands that can return a lot, with the narrowing parameter.
12. Toolkit pitfalls that still hold move over; the Toolkit leaves the README and this workspace.
13. Stop tracking `MCP/.pytest-merge/`.
14. Before/after measurement of one playtest task: tokens, calls, elapsed time.

Excluded: the C++ chat panel's skill and agent discovery from a `cortex-toolkit/` folder. It finds
nothing when the folder is absent, so it stays until a separate change removes it.

## Pages

`docs/wiki/<name>.md`, flat, short stable names.

| Page | Content | Command domains whose notes it carries |
|---|---|---|
| `index` | goal to command table, safety rules, page list, not supported | (default reply) |
| `connect` | start, connect, restart, several editors, client setup | core |
| `playtest` | start PIE, wait, send input, capture, stop as one recipe | editor, qa |
| `live-ui` | find, read, click and wait on live widgets | umg (live) |
| `saving` | what saves by itself, what discards work, unsaved packages | |
| `data` | data tables, string tables, data assets, curves, tags, object properties | data, object |
| `blueprints` | read and edit Blueprints and graphs, Blueprint to C++ | blueprint, graph, reflect |
| `materials` | materials and Niagara | material, niagara |
| `umg` | Widget Blueprint authoring and MVVM | umg, mvvm |
| `levels` | actors and sublevels | level |
| `animation` | animation and Level Sequences | anim, sequencer |
| `audio` | MetaSound | metasound |
| `gameplay-ai` | StateTree, Behavior Tree, EQS, navigation | statetree, ai, nav |
| `customizable-object` | Mutable | customizable_object |
| `testing` | automation tests and recorded replay | automation, replay |
| `run-python` | when it is still needed, with recipes | |
| `errors` | code, cause, way out, page | |
| `spec-<tool>` | contract of each composite and of `gen_cmd` | the tool's domain |

A domain with more text than one page allows is split; the size test enforces that.

## Serving

New module `cortex_mcp/wiki.py`, the only reader of the pages:

- Reads `<plugin>/docs/wiki`. The server runs from the plugin's source tree, the only documented
  install, so no packaged copy is made.
- Page metadata is front matter (`domains:`), stripped before serving. No registry to keep in step.
- Reads the plugin version from `UnrealCortex.uplugin` and prefixes it to served pages.

`core.capabilities`:

| Params | Reply |
|---|---|
| none | the index, as plain Markdown text |
| `{page: "playtest"}` | that page, as plain Markdown text |
| `{page: "commands"}` | the full command map (today's default reply; `format` applies) |
| `{domain: "umg"}` | today's command list plus the names of the domain's pages (page text is not repeated; animation notes stay, they are computed from live commands) |

Tool descriptions that said `Specs: core_cmd capabilities {domain}` now name the spec page.

Pages need no editor. Plain text avoids JSON escaping of every line break. An unknown page is
refused with `INVALID_FIELD` listing the page names. The `cortex://capabilities` resource returns
the index.

Behaviour change: a caller that relied on the no-parameter reply listing every command now asks
for `page: "commands"`. No compatibility shim (project rule).

## Errors that name their page

`errors.md` holds one table. Its rows are also the map from error code to page. The output adapter
adds `help: "core_cmd capabilities {page: \"saving\"}"` to a failure whose code is in the table.
One place (`ToolOutputRegistrar`), so every tool gets it and no handler changes.

## Size limits

No tokenizer dependency. Limits are in characters at 3.5 per token: index 5,250 (1,500 tokens),
page 4,500, whole wiki 60,000. The page and total budgets are close to the current size on purpose:
adding text means cutting or redesigning, not appending. Rules: `docs/wiki-rules.md`.

## Checks

`MCP/scripts/check_wiki.py`, editor-free; `tests/test_wiki.py` runs it and proves each check on a bad
page:

- every `domain.command` and every example `{"command": ..}` exists (fallback metadata, capability
  fixtures for optional domains, Python-side core commands);
- example `params` keys exist for that command;
- links between pages resolve and every page is reachable from the index;
- links point only at pages; task pages start with `Use it for`; sections and bullets are capped;
- no prose line written on two pages, no issue numbers, versions or change notes;
- everything that saves by default is named on the saving page;
- size budgets, per page and total;
- no drive letters or user folders (neutral content);
- every error code in the table exists.

The repository has no workflow yet; `.github/workflows/mcp-checks.yml` runs this file and the
fallback-drift check on pull requests.

## Toolkit retirement

- Plugin README: remove setup option A and "Project Memory"; client setup lives in `connect`.
- Workspace repository: remove the `cortex-toolkit` submodule, its OpenCode entry, the toolkit
  routing in `CLAUDE.md`/`AGENTS.md`, and the sync skill and agent. Build commands use `UE_58_PATH`
  instead of the toolkit's config reader. The UE C++ recipe file moves to `docs/`.
- `etelyatn/cortex-toolkit` is not archived (owner's decision). It is marked legacy: a note at the top
  of its README and in the repository description, pointing to the wiki. Its open issue is closed
  with the same pointer.

## Risks

- Agents that never call `core.capabilities`: mitigated by the server instructions, the core tool
  description and the error `help` field.
- Stale examples: the parameter-name test catches renames; behaviour changes rely on the
  "update the wiki page" rule in the workspace instructions.
- Public repository: pages are written from plugin source and a sandbox editor only.

## Measurement

A headless agent with only the MCP tools ran "start a play session, confirm it, press jump, take a
screenshot, stop" three times before and six times after. Before: 7 tool calls, 119k to 140k input
tokens, 0.029 to 0.055 USD, 11 to 12 s. After: 7 to 9 calls, 114k to 167k input tokens, 0.027 to
0.056 USD, 11 to 14 s. Three of the after runs opened the `playtest` page and finished from it.
For a task this small the wiki saves nothing measurable; it is aimed at failed calls and at tasks
where the agent would otherwise search for the command.
