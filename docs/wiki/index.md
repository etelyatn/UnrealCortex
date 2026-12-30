---
domains: core
---
# Cortex wiki

Cortex drives the Unreal Editor. Call commands as `<domain>_cmd(command="<name>", params={...})`.
Open a page: `core_cmd(command="capabilities", params={"page":"<name>"})`.
Exact parameters of one command: `core.get_operation_schema {operation:"domain.command"}`. It
needs the running Editor; the command list alone names only required parameters.

## Goal to command

| Goal | Command | Page |
|---|---|---|
| Start the editor, check the connection | `editor_start`, `core.get_status` | [connect](connect.md) |
| Script many commands (shell, Python) | `cortex-call` | [scripting](scripting.md) |
| Play the game, send input, wait, capture | `editor.start_pie`, `core.run_steps` | [playtest](playtest.md) |
| Wait until something appears or is logged | `qa.wait_for` | [playtest](playtest.md) |
| Save a check and run it again | `scenario_compose` | [scenarios](scenarios.md) |
| Read the running game as text | `qa.observe_state` | [playtest](playtest.md) |
| Measure frame time, CPU and GPU cost | `editor.get_frame_timing`, `editor.capture_stats`, `editor.capture_gpu` | |
| Find game objects and call their functions | `object.find`, `object.call` | [playtest](playtest.md) |
| Click a button in the running game | `umg.find_live`, `umg.act` | [live-ui](live-ui.md) |
| Save, or find unsaved work | `core.save_asset`, `core.list_dirty_packages` | [saving](saving.md) |
| Import or reimport FBX, image and sound files | `core.import_files`, `core.reimport` | [import](import.md) |
| Read or edit data, tags, object properties | `data.*`, `object.describe/get/set` | [data](data.md) |
| Read or edit Blueprint graphs | `graph.*`, `blueprint.*` | [blueprints](blueprints.md) |
| Move Blueprint logic to C++ | `blueprint.analyze_for_migration` | [blueprint-migration](blueprint-migration.md) |
| Author Widget Blueprints and viewmodels | `umg.*`, `mvvm.*`, `widget_compose` | [umg](umg.md) |
| Place and edit actors | `level.*`, `level_compose` | [levels](levels.md) |
| Materials, Niagara | `material.*`, `niagara.*` | [materials](materials.md) |
| Animation, Level Sequences | `anim.*`, `sequencer.*` | [animation](animation.md) |
| MetaSound | `metasound.*` | [audio](audio.md) |
| StateTree, Behavior Tree, EQS, navmesh | `statetree.*`, `ai.*`, `nav.*` | [gameplay-ai](gameplay-ai.md) |
| Mutable customization | `customizable_object.*` | [customizable-object](customizable-object.md) |
| Run automation tests, replay a recording | `automation.*`, `replay.*` | [testing](testing.md) |
| Class hierarchy, usages, refactor risk | `reflect.*`, `impact_analysis` | [code-analysis](code-analysis.md) |
| Generate meshes and textures | `gen.*` | [generation](generation.md) |
| Nothing above fits | `editor.run_python` | [run-python](run-python.md) |
| A call failed | | [errors](errors.md) |

Full command list: page `commands` (large; prefer `{domain:"<d>"}`).

## Safety

- Many edits stay in memory until saved; some commands save at once. See [saving](saving.md).
- `force: true` on shutdown or restart discards unsaved work.
- `success` can mean only that the command ran: `qa.wait_for`, `qa.assert_state`, `qa.move_to` and
  `umg.act` report failure in a field. Read it.
- A batch reports success even when steps failed. Check every entry of `results`.
- After a lost reply, read back before retrying a write.

## Cheap habits

- Verify with a state or log read, not a screenshot. `capture_screenshot` returns the image unless
  `inline: false`.

## Not supported

- Building C++ (except `editor.live_coding_compile` for function bodies).
- Making a Blueprint variable Expose On Spawn, or changing Instance Editable after `add_variable`.
- Removing MetaSound nodes or edges, or Sequencer bindings, tracks and sections.
- Creating curve assets or montages (see [run-python](run-python.md)).
- Editing StateTree parameter bags; editing composite decorator logic in Behavior Trees.
