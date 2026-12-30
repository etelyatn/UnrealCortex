# UnrealCortex

<p align="center">
  <img src="https://img.shields.io/badge/Unreal%20Engine-5.8%2B-blue?style=flat-square&logo=unrealengine" alt="UE 5.8+">
  <img src="https://img.shields.io/badge/Type-Editor%20Only-green?style=flat-square" alt="Editor Only">
  <img src="https://img.shields.io/badge/Modules-23-lightgrey?style=flat-square" alt="23 Modules">
  <img src="https://img.shields.io/badge/Python-3.10%2B-yellow?style=flat-square&logo=python" alt="Python 3.10+">
  <img src="https://img.shields.io/badge/License-MIT-lightgrey?style=flat-square" alt="MIT">
</p>

**Give your AI hands inside Unreal Engine.**

Your AI assistant can already write code. UnrealCortex lets it work *inside* the editor — querying DataTables, editing Blueprint graphs, building UMG hierarchies, placing actors, converting Blueprints to C++, analyzing Blueprints for bugs and performance issues, generating 3D assets, playing and testing your game autonomously, and replaying gameplay you recorded by hand, frame for frame. No copy-pasting, no file exports. Changes appear live with full undo support.

> **Status:** v0.4.186 Beta — All 23 modules shipped and tested.

**Using an AI agent?** It should read the [wiki](docs/wiki/index.md) before it works: [set that up](#step-4--tell-your-agent-to-read-the-wiki). Coming from Cortex Toolkit? [Move to the wiki](#moving-from-cortex-toolkit).

---

## What AI Can Do

<details>
<summary><strong>Data — CortexData</strong> &nbsp;·&nbsp; 43 commands &nbsp;·&nbsp; DataTables, GameplayTags, DataAssets, CurveTables, StringTables</summary>

<br>

| Subsystem | Capabilities |
|-----------|-------------|
| **DataTables** | Query rows with wildcard filters, inspect schemas, add/update/delete rows, bulk import with dry-run, search across all tables, full CompositeDataTable awareness |
| **GameplayTags** | Browse tag hierarchies, validate tags, register new tags with auto `.ini` routing |
| **DataAssets** | List by class, inspect any property via reflection, partial field updates |
| **CurveTables** | Read time/value curves, modify keys |
| **StringTables** | Browse entries, update translations |
| **Asset Search** | Find any asset by name, class, or path |

Every mutation wrapped in `FScopedTransaction`. Large responses auto-truncate with metadata so the AI knows what it's working with.

**Example tasks:** *"Create a QuestRewards DataTable with columns for XP, Gold, and ItemID"* · *"Analyze all loot tables and flag rows where drop rate exceeds 15%"* · *"Add a new GameplayTag Quest.MainStory.Act2 and register it"* · *"Bulk-import 50 weapon definitions from this JSON into DT_Weapons"*

</details>

<details>
<summary><strong>Blueprint — CortexBlueprint + CortexGraph</strong> &nbsp;·&nbsp; Create, modify, compile, and migrate Blueprints</summary>

<br>

**Asset management:** Create, duplicate, delete, list Blueprints. Add variables with types, defaults, and categories. Add functions and events. Compile with error feedback via `FKismetCompilerContext`.

**Graph editing:** Traverse EventGraphs, function graphs, and macros via `UEdGraph`. Add and remove nodes. Connect pins with type-safe validation — mismatches return clear errors, not silent failures.

**Graph text authoring:** `graph.export_text` writes one graph as deterministic canonical text (sorted node/opaque/default/edge lines plus a `revision` bound to the stale-relevant fingerprint), `graph.diff_text` reports structured node/default/edge changes and refusal reasons without mutating, and `graph.apply_text` writes edited text back through the same guarded patch coordinator (one transaction, compile, readback, fatal round-trip re-export verification, journaled rollback and explicit save). A default `apply_text` call is a dry run that compiles and restores the asset (`dry_run=true`, `compile=true`), so `compile=false` is the pure preflight diff. Node families are limited to a round-trip-proven allowlist; every other node is preserved as `opaque`, omitted live nodes are removal requests subject to the reviewed removal predicate, explicit defaults override/inherited defaults are diffed, and stale revisions fail with `STALE_PRECONDITION` before mutation. Limits: 4 MiB text, 64 added/removed nodes and pin updates, 256 connections/disconnects, 64 KiB normalized patch request, 2048 nodes. See `graph.export_text`/`graph.diff_text`/`graph.apply_text` live schemas for fields and preview side effects.

**Blueprint-to-C++ migration:** The AI reads the full Blueprint structure — variables, functions, graph nodes, pin connections — and generates equivalent C++ code. Combined with CortexReflect's class hierarchy awareness, it understands inheritance, overrides, and dependencies before writing a single line.

**Guarded retirement:** `graph.apply_patch` with `migration.op="retire_entries"` previews and removes explicitly reviewed obsolete entries and closed disconnected components. Closed orphan inventories additionally admit only exact `UK2Node_VariableGet`, `UK2Node_VariableSet`, `UK2Node_ExecutionSequence`, `UK2Node_Select` and `UK2Node_BreakStruct` classes, with class-owned resolved variables or a valid reflected struct. `source.entry_node_guids` may be omitted only for a nonempty explicit `source.orphan_component_node_guids`; a provided empty entry array and entryless additional-node selection refuse. External execution/data/delegate links, unresolved references and bound-graph owners refuse. Fingerprint/approval guards and compile/readback remain required; rollback preserves node indices and reciprocal pin-link enumeration, not just connectivity. The primary EventGraph is never deleted.

**Migration inspection and cleanup:** Byte-backed enum pin defaults retain their symbolic enum names rather than becoming integer zero. `blueprint.cleanup_migration` supports same-family native-parent migration for ordinary normal `UBlueprint`/`UBlueprintGeneratedClass` Object Blueprints as well as Actor, Component and Widget families; interfaces, specialized Blueprint families and cross-family targets refuse before mutation.

**Example tasks:** *"Convert BP_EnemyBase to a C++ class preserving all variables and function signatures"* · *"Create a BP_DoorInteractable with a boolean IsLocked variable and an Interact event"* · *"Wire up the OnOverlap event to toggle visibility and play a sound cue"*

</details>

<details>
<summary><strong>UI — CortexUMG</strong> &nbsp;·&nbsp; Build and modify UMG widget hierarchies</summary>

<br>

**Widget tree:** Traverse hierarchies, add/remove widgets, reparent within the tree. `umg.get_tree` returns a top-level whole-Widget-Blueprint `fingerprint` for tree operations; property-binding inspection retains its separate scoped fingerprint. Do not interchange the two guards.

**Properties:** Read and write any widget property — text, colors, visibility, padding, alignment. Schema introspection returns available properties for any widget class.

**Animations:** Create animations with stable Designer variable identities; inspect bindings and guardedly author float, `FLinearColor`, and `FSlateColor` tracks. Widget addition registers the actual UObject name through `OnVariableAdded`. Animation creation refuses widget/animation identity collisions and, only for a legacy empty GUID map, initializes all source-widget and existing-animation identities deterministically before registering the new animation; populated identities remain unchanged. Sections default to `RestoreState`; explicit `completion_mode: "KeepState"` preserves one-shot state effects. Completion mode accepts only those exact strings, not null, booleans or other names. Binding/track writes require fresh content fingerprints and separate preview/apply; compile and save explicitly.

**Live widgets in PIE:** `umg.get_live_widgets` reads the `UUserWidget` instances of a class (`widget_class`: Widget Blueprint asset path, generated class path or native class name) in the PIE world, including widgets that are not in the viewport. Instances are ordered by creation counter. For each named child widget it reports `visibility`, `is_enabled`, `render_opacity`, `geometry` (including `render_scale` excluding layout DPI scale), `text` (with `text_source`: `slate` for the effective value, `property` otherwise), stored `style` values (text color and font, image brush resource, image size and tint, button state brushes, border brush) and `bindings` (the names of bound property delegates). Active CommonUI switcher/container transitions are flagged via `transition_active` and `active_transitions`, and `wait_for_transitions` (with optional `transition_timeout`) waits for active transitions to settle before reading or snapshotting. Children are found by name, so bound widgets that Blueprint cannot see are reported too. Requested names that do not exist are listed in `missing`. Reflected properties declared below `UUserWidget` are included as `properties`. `umg.snapshot_live_widgets` saves the readback under a `label` (`Saved/Cortex/WidgetSnapshots/<label>.json`). `umg.diff_live_widgets` takes only `label`: it re-reads with the stored selectors and reports `"<d> of <n> entries differ"` with the differing keys (for example `[0].widgets.Title.text`), unmatched instances, and `complete: false` when either side was truncated.
- **Non-default properties:** `umg.get_widget` and `umg.get_tree` surface editable non-default widget properties (`non_default_properties`, including `USizeBox` overrides gated by `bOverride_*`).

- **Inspect and drive the live screen:** `umg.get_live_tree` returns the viewport-managed PIE screen as a bounded tree (`children` are direct children; geometry in Slate screen space and viewport pixels; effective `enabled`, where a disabled ancestor disables the subtree; `focusable`/`focused`; text; and a stable `ref` per widget). `umg.find_live` filters the same population by `name`/`class`/`text`/`visible_only` (effective visibility). `out_path` writes the complete tree to a JSON file (reported as `bytes`) when the 40k MCP response budget would otherwise refuse it. `umg.act` hit-tests a ref before sending click/double_click/right_click/type/scroll/focus (or `release_held`): a widget under an overlay, hidden/disabled (including an ancestor), zero-sized, off-screen or otherwise unreachable returns `refused: true` with `refused_reason` and a `refused_by` identity naming the blocker. Pointer actions release on the next tick and answer deferred; a second overlapping pointer act is `INVALID_OPERATION` until the first releases, and `release_held` is the escape. `target`, `handler` and (for hidden/disabled/occluded refusals) `refused_by` identify the actionable widgets; the diagnostic `hit_path` is omitted by default, and `include_hit_path: true` returns the complete Slate hit path (window root to leaf) whenever the hit test ran. Expired refs return `WIDGET_REF_STALE`. Popups in separate Slate windows (combo dropdowns, menus, tooltips) are not part of this viewport surface. Requires PIE.

**Example tasks:** *"Build a main menu with Play, Settings, and Quit buttons in a vertical box"* · *"Change the health bar color to red when below 25%"* · *"Add a fade-in animation to the game over screen"*

</details>

<details>
<summary><strong>Materials — CortexMaterial</strong> &nbsp;·&nbsp; Inspect and modify materials, instances, and parameter collections</summary>

<br>

**Asset management:** List, create, and delete materials and material instances. Duplicate existing materials as starting points.

**Parameters:** Read and write scalar, vector, and texture parameters on instances. Bulk-set multiple parameters in one call. Reset to parent defaults.

**Material graphs:** List expression nodes, inspect connections, add/remove nodes, wire them together.

**Parameter collections:** Create and manage material parameter collections — add, remove, and set collection parameters.

**Example tasks:** *"Create a glass material with adjustable opacity and refraction"* · *"Set all M_Wall instances to use the brick texture and tint them warm beige"* · *"Add a global TimeOfDay parameter collection and wire it to all outdoor materials"*

</details>

<details>
<summary><strong>Animation — CortexAnimation</strong> &nbsp;·&nbsp; Inspect skeletal assets and author guarded animation metadata</summary>

<br>

**Inspection:** List and inspect animation sequences, montages, skeletons, and Animation Blueprints without opening their editors. `anim.get_animbp_info` reports state machines, states, conduits and transitions with the `graph_guid` of each (read any nested graph with `graph.get_subgraph`), and opt-in `include` sections for anim-node bindings, function slots, property-access nodes, update-lifecycle thread safety and `AnimNotify_*` handler readiness.

**Guarded authoring:** Add, update, and remove sequence skeleton named notifies, editable float curves, montage sections, skeleton sockets, object notifies, and notify states. Every mutation requires a fresh `expected_fingerprint`, supports `dry_run`, and defaults `save` to `false`.

**Boundary:** Object notifies and notify states are sequence-only and use canonical selectors. The only Animation Blueprint mutation is `anim.rebind_function` (guarded function retarget, `dry_run` default `true`); variables move through `blueprint.adopt_native_member`. Blendspaces, retargeting, runtime preview, Sequencer, and Control Rig are not supported. There is no `anim.save_asset` command; use a mutation's `save=true` option, or `core.save_asset` where appropriate.

**Example tasks:** *"Inspect a montage's sections and slots"* · *"Dry-run a curve-key update using the current fingerprint"* · *"Add a socket to the hand bone, then save only after the preview is correct"*

</details>


<details>
<summary><strong>Niagara — CortexNiagara</strong> &nbsp;·&nbsp; Inspect and author Niagara systems, emitters, modules and runtime parameters</summary>

<br>

**Inspection:** List system assets; read emitters with their version, sim target and per-script compile status; read each emitter's four script stacks with module inputs, value modes and resolved values; read user parameters and their defaults; read the last compile result with events attributed to the calling module and pin. `get_system` defaults to a budget-safe summary (emitters, user parameters, bounds, compile) and returns module/input stacks only with `include: ["stacks"]`; `get_emitter` reads one emitter's stacks. Read paths never construct a Niagara view model, so they never request a compile or restart a live instance.

**Guarded authoring:** Create a system (empty or from a template), add an emitter from a template, add a module to a stack with optional inputs, set one local module input value, and set a user parameter default. Mutations require `expected_fingerprint` (a Niagara content CRC over graph change IDs, rapid-iteration stores and exposed parameters), support `dry_run`, and default `save` to `false`. Structural edits run through Niagara's own external edit utilities, which request one compile and reinitialize that system's live instances exactly as the editor does.

**Runtime:** List a component's user parameters, declared defaults and authored overrides; set a user parameter on a live component without recompiling; and request a compile with `compile wait=true` (deferred, non-blocking) that returns per-script diagnostics. Structural edits ask for a compile; the engine can coalesce it while another compile is outstanding, so run `compile wait=true` after a structural batch.

**Boundary:** Stateless emitter stacks, renderer authoring, emitter version merge, simulation-stage/event stack authoring, and data-interface/object/dynamic module input values are not exposed. Spawning stays in `level`/`editor`.

**Example tasks:** *"What modules run in this emitter's particle update stack and with what values?"* · *"Add a spawn-rate module to the emitter update stack at 25/s and compile"* · *"Set the effect's User.Color to red and show me the result in PIE"*

</details>

<details>
<summary><strong>MetaSound — CortexMetaSound</strong> &nbsp;·&nbsp; Build procedural, parameter-driven Sources and Patches with the engine Builder API</summary>

<br>

**Creation:** `create_source` builds a source with an output `format` (`mono`, `stereo`, `quad`, `5.1`, `7.1`) and `one_shot` (false for a loop); `create_patch` builds a callable patch. Both save by default and refuse an existing package.

**Graph authoring:** `get_graph` returns one page's canonical document — nodes with their class and per-pin literals, edges, graph inputs/outputs and a write fingerprint. `add_node` resolves `Namespace.Name[.Variant]` classes (the standard sine is `UE.Sine.Audio`) or a unique bare name; `connect`, `set_input`, `add_graph_input` and `add_graph_output` take lists and are all-or-nothing. Multi-page documents require an explicit `page`; an already-connected input is refused rather than silently rewired.

**Guarded writes:** Every mutation requires `expected_fingerprint` from `get_graph` (a content CRC over every page), supports `dry_run`, and defaults `save` to false. A refusal leaves the document unchanged.

**Compile and audition:** `compile` reports structural diagnostics with the node and pin named (`MISSING_REQUIRED_INPUT`, `UNKNOWN_NODE_CLASS`, `BROKEN_EDGE`). `audition` plays a source for a bounded window on a real audio component and reports `generator_created`, proving the graph reached a MetaSound generator; it refuses compile-broken sources before playback.

**Boundary:** Page authoring/removal, graph variables, node/connection removal, presets and custom native node classes are not exposed. Audition needs a live audio device; a patch has no playback surface.

**Example tasks:** *"Create a looping mono engine source with a frequency graph input and a sine oscillator wired to the output"* · *"Why doesn't this MetaSound compile? Name the missing pin"* · *"Audition this source for two seconds and tell me whether a generator was created"*

</details>

<details>
<summary><strong>MVVM — CortexMVVM</strong> &nbsp;·&nbsp; Data-driven Widget Blueprints through the engine's ModelViewViewModel plugin</summary>

<br>

**Viewmodels:** `create_viewmodel` makes a viewmodel Blueprint (parent `MVVMViewModelBase`); `add_property` adds a typed variable that is Field Notify by default and verifies the compiled class registers it, so a setter broadcasts to bound widgets. `attach` adds the viewmodel to a Widget Blueprint with a `name` and a `creation_type` (`manual` is the engine default, `create_instance` makes the widget own one); names that collide with a widget or member are refused.

**Bindings:** `bind_property` binds a widget property (or one-argument function such as a list's `SetListItems`) to a viewmodel property. A type mismatch is refused with `CONVERSION_REQUIRED` and the candidate `Class:Function` names; a conversion is checked against the types before anything is written. `bind_event` calls a viewmodel function from a widget event delegate, `add_condition` drives a widget field from a viewmodel number or bool compared with a constant, and `add_list_extension` creates one entry widget per list item.

**Compile and repair:** Mutators compile by default and return the compile result, because a bound-but-uncompiled widget does nothing. `list_bindings` shows every binding's source, destination, conversion, compile messages and orphan state; `repair` recreates the wrapper graphs of healthy bindings and reports orphans (a deleted widget, a detached viewmodel, a removed field) without deleting them.

**Boundary:** Instanced viewmodels, resolvers, execution-mode overrides, pin splitting and removing bindings are not exposed.

**Example tasks:** *"Create a player viewmodel with a Health int and a Name text, attach it to the HUD and bind the health text with a conversion"* · *"Which bindings in this widget are broken after I deleted the title text?"* · *"Make this list view create one entry widget per viewmodel"*

</details>

<details>
<summary><strong>CustomizableObject — CortexCustomizableObject</strong> &nbsp;·&nbsp; Mutable character/product customization graphs and instances</summary>

<br>

**Instances:** `list_instances` inventories instance assets; `get_instance` returns compile state, states, stored and effective parameter values (with enum options, defaults and asset class), and generated components. `set_parameter` validates and writes one parameter with readback; invalid options return `INVALID_OPTION` and are reported by the next update. `update_instance` validates supplied and stored values, reports every ignored value, applies valid ones and returns a `job_id` for the forced regeneration. `bake` requires literal `save:true` (or `dry_run:true`) and reports the written packages.

**Graphs:** `get_graph` returns a native node page with canonical exposed pin names (`Node.Pin[#k]`), independently paged links, groups, parameters and a whole-graph fingerprint. `add_node`, `link` and `set_node_props` require that fingerprint, support `dry_run` and `save`, verify readback and roll back through transaction undo on a late failure. `compile` returns a `job_id` immediately; `get_job` returns a summary or a `field` page of diagnostics, saved packages, applied/ignored rows or components.

**Boundary:** Parameter writes cover bool, enum, float, color, asset, transform, projector and instanced-struct values; multidimensional writes are not exposed. Graph authoring covers adding, moving and removing nodes, links, safe reflected properties and editable pin names; static-mesh bake is not exposed. Requires UE 5.8's Mutable plugin.

**Example tasks:** *"List the parameters of this customization instance and set Outfit to Formal"* · *"Why did the update ignore my Outfit value?"* · *"Show the nodes and links in this CustomizableObject graph, then add a child with a hat"* · *"Compile this object and tell me what failed"*

</details>

<details>
<summary><strong>Level Design — CortexLevel</strong> &nbsp;·&nbsp; Actor placement, transforms, components, organization, streaming</summary>

<br>

**Actor lifecycle:** Spawn actors by class, delete, duplicate, rename. Set transforms (position, rotation, scale). Query bounding boxes.

**Discovery:** List all actors, find by class, tag, or name. Select actors programmatically.

**Components:** Add, remove, list components. Get and set any component property via reflection.

**Organization:** Assign actors to folders, set gameplay tags, group/ungroup, attach/detach hierarchies.

**Streaming:** List, load, and unload sublevels. Control sublevel visibility. Manage data layers.

**Batch:** `level_batch` composite command for multi-step scene construction in a single call.

**Example tasks:** *"Place 12 torches along the corridor with 300-unit spacing"* · *"Find all actors tagged 'Destructible' and move them into the Gameplay folder"* · *"Spawn a point light on every actor named 'Lamp*' and set intensity to 5000"*

</details>

<details>
<summary><strong>Editor Control — CortexEditor</strong> &nbsp;·&nbsp; PIE lifecycle, viewport, input injection, Python, CVars</summary>

<br>

**PIE lifecycle:** Start, stop, pause, resume, and restart Play-In-Editor sessions. `start_pie`/`restart_pie` take `mode`: `selected_viewport` (default; plays in the active level viewport) or `new_window` (a floating PIE window); any other value is refused with `INVALID_FIELD`. Deferred cancellation is correlated with its start-request generation: late cleanup from a stopped session cannot terminate a newer start or its input/callback ownership. Duplicate cancellation coalesces to one owned deferred ticker; genuine current-request cancellation still reports termination and performs cleanup.

**Viewport:** Get and set editor-client camera position/rotation, capture the active viewport with explicit source/provenance, and switch render modes (including Lit + MeshEdges wire overlay). `capture_screenshot` takes `source`: `auto` (default; the PIE viewport while PIE plays, else the active level viewport; it falls back to the scene-only readback, reported as `source: editor` and `includes_ui: false`, when the Slate capture is unavailable, for example a minimized window or an open modal dialog), `editor` (active level viewport, scene only) or `pie` (`PIE_NOT_ACTIVE` without PIE or during Simulate-In-Editor; no fallback). PIE captures read the PIE viewport through Slate, so UMG is included (`includes_ui: true`), for selected-viewport and new-window PIE alike. Possessed PIE rejects editor-camera movement by default; `allow_during_pie: true` changes only the transient editor client, not the game camera. Game captures do not invent camera poses; ejected/SIE editor views remain controllable.

**Inline captures:** Through `editor_cmd`, `capture_screenshot` and `capture_editor_panel` return the PNG inline by default as an MCP image content block after the JSON metadata text (native fields plus `inline_width`/`inline_height`/`inline_bytes`/`inline_mime_type`/`inline_downscaled`/`inline_scale`); the full-resolution file stays at `path`. Optional MCP-layer bounds `max_width` (default 800 for `capture_screenshot`, 1280 for `capture_editor_panel`) and `max_bytes` (default 1 MiB raw PNG) downscale only the inline copy. `inline: false` keeps the previous path-only JSON reply. In a direct `editor_cmd` call, `capture_screenshot` also takes `frames` (with `interval_ms`) for one labelled contact sheet, and `compare_to` (with `tolerance`) to compare with an earlier capture: `changed: false` with no image, or the changed rectangle and one before/after image.

**Input injection:** Press keys or inject typed Enhanced Input values using canonical `action_name` and a scalar or `{x,y,z}`. `action_name` accepts an object path (`/Game/Input/IA_Jump.IA_Jump`), a package path (`/Game/Input/IA_Jump`; an unloaded asset is loaded) or the name of a loaded action. A key held by `press` is released when the connection that pressed it closes, also after its sequence has completed. Single-shot and timed sequences share validation. `inject_input_continuous` supports start/update/stop. A start with a positive `duration_ms` replies at once with `injecting: true` and stops itself when the duration ends; `stop` before then reports `owned: true`, and after it `owned: false`. Ownership follows the actual subsystem/action pair; stop, PIE teardown, owner destruction, and the disconnect of the client that started a run cancel it. Any client can update, stop or replace a run, and a replacement belongs to the client that made it; game-managed injection is not stopped by an unowned Cortex stop, and already queued input may drain afterward.

**Mouse input:** `inject_mouse` requires `action: "click"`, `"press"`, `"release"`, `"move"` or `"scroll"`. Optional `x`/`y` are screen-space coordinates; omitted coordinates use the current cursor position. Click, press and release default to `button: "left"` (also `"right"`/`"middle"`); scroll requires numeric `delta`. This operation has no `duration_ms` contract. `press` holds the button until `release`, and a `move` in between carries it, so the three drag a widget; a held button is released when the connection that pressed it closes, and let go without a button up when PIE ends. A `click` reports `press_handled` and `release_handled`: whether Slate handled each half, not proof that the intended gameplay UI target did. A `click` reply also names the widget that handled each half as `press_handler` and `release_handler` (`slate_type`, plus `name`, `class` and `object_path` of the nearest UMG widget), so a click that another widget consumed can be told apart; a half that no widget handled has no entry. With `target: "pie_window"`, a `click` hovers the widgets under the point before the press and again before the release, so a button clicks without the real pointer over it. `move` places the real OS cursor and the viewport's cached cursor position at the requested point when it lies inside the PIE viewport (`cursor_moved` reports whether placement succeeded). Every reply reports `hover_possible` (`bool`) and, when `false`, `reason` (`screen_locked`, `no_pie_window`, `pie_window_not_visible`, `modal_dialog_open`, `mouse_captured`, `pie_window_not_under_cursor`).

**PIE cursor:** `set_pie_cursor` puts the cursor at `x`/`y` in PIE viewport pixels for cursor-driven gameplay. It moves the real OS cursor (as absolute Replay events do), so the position the player controller reports follows it until the real mouse moves. The reply includes `player_mouse_position`, `hover_possible` (`bool`), and `reason` when `hover_possible` is `false` (for example `screen_locked` or `pie_window_not_under_cursor`). Positions outside the viewport are refused with `INVALID_FIELD`, and a viewport that holds the mouse with a hidden cursor is refused with `INVALID_OPERATION`. The original cursor position is restored after PIE ends if the cursor was not moved meanwhile.

**Editor management:** Execute console commands (in the PIE world while PIE runs, else in the editor world; `stat` works through the engine Exec route). `capture_stats` averages the engine's hierarchical cycle stats over `frames` (1–600, default 60) and returns trees of `{name, description, inclusive_ms, exclusive_ms, calls_per_frame, children}` with `frame_count` and game-thread `frame_time_ms`. `filter` substrings select matching subtrees (for example a Blueprint function or asset name); `max_depth` and `min_ms` trim the result. The capture waits for its frames up to `timeout_seconds` (default 30, at most 300), and `editor_cmd` waits accordingly. Adjust time dilation. `core.shutdown` defaults to `force: false`: with unsaved packages it is refused with `UNSAVED_CHANGES` (listing `dirty_packages`) and the editor keeps running; the check runs again on the exit tick right before the exit, so a package that becomes dirty meanwhile cancels the shutdown with the same refusal, and the answer is deferred until that tick; a batch step or any route without a deferred response is refused with `INVALID_OPERATION`, unless unsaved changes refuse it first, and arms no exit. `force: true` discards them. A play or simulate session running in the editor process is ended first. Without force, it keeps running when packages are already unsaved, and changes that its end leaves unsaved refuse the shutdown although it has ended. `core.list_dirty_packages` lists the unsaved packages. `editor_restart` relaunches the editor with the engine of the running one (its executable, else the `.uproject` `EngineAssociation`), takes the same `force` argument, and succeeds only when the launched process publishes its own port file and reports the project.

**Diagnostics:** Query world info, viewport state (`get_viewport_info` and `get_pie_state` include `screen_locked`, `pie_window_visible`, and `pie_window_frontmost`), recent log output (`get_recent_logs` filters by `severity`, `category` and a case-insensitive `contains` message substring), and editor-wide console variables.

**Trusted Python:** `run_python` executes local Unreal Editor Python through `editor_cmd` as a high-trust escape hatch. Prefer structured Cortex commands first; Python can mutate assets/files, import content, call editor APIs, and trigger project-specific side effects. Output and error detail payloads are bounded before JSON serialization.

**CVars:** `get_cvar`, `set_cvar`, and `list_cvars` inspect or adjust editor console variables outside PIE. Listings are capped, sorted by name, and split console variables from console commands.

**Example tasks:** *"Start PIE, take a screenshot of the main menu, then stop"* · *"Move the viewport camera to the boss arena and capture a top-down shot"* · *"Set time dilation to 0.25 so I can debug the dash animation"* · *"List render CVars matching r.Nanite and temporarily set one for editor diagnostics"* · *"Run a trusted editor Python snippet to inspect an API that Cortex does not expose yet"*

</details>

<details>
<summary><strong>Gameplay QA — CortexQA</strong> &nbsp;·&nbsp; Play-test your game through structured scenarios</summary>

<br>

**World queries:** List actors with details, inspect specific actors and the player character at runtime.

**Game actions:** Move the player to locations, interact with objects, look at targets, teleport, dispatch world-space `UWidgetComponent` UI events (`click`, `press`, `release`, `hover`, `scroll`) in PIE via `qa.interact_widget` (by local `(x, y)` or child `widget_name`). `broadcast_delegate` broadcasts a dynamic multicast delegate (inline or sparse) on a PIE actor or one of its components, with `args` given by parameter name; every parameter is required, and the reply reports the `signature` and `bound_count`.

**Assertions:** Assert game state conditions, wait for conditions with timeout, record named test steps.

**Saved scenarios:** `scenario_compose` runs a check by name from `.cortex/scenarios/` — start PIE, act, wait, compare values — and answers one line on a pass, or the failed step, its state, new errors and a picture.

**Reproducibility:** Set random seed for deterministic test runs.

**Example tasks:** *"Walk to the shop NPC, interact, and verify the shop menu opens"* · *"Run a full playthrough: spawn, pick up the sword, enter the dungeon, kill the first enemy"* · *"Assert that the player's health drops after stepping on the lava tile"*

</details>

<details>
<summary><strong>Recorded Gameplay Replay — CortexReplay</strong> &nbsp;·&nbsp; Record real input in PIE, let AI replay it frame-exactly</summary>

<br>

**Record:** In the **Cortex Replay** window a human records a PIE session: real keyboard and mouse input (keys, buttons, pointer and raw mouse motion, wheel) together with every engine frame's time step, the starting map, the player pose and the viewport/input prerequisites. Stopping PIE with its own stop key ends and saves the recording. The list shows each recording's ID, name, map, length and recording date (local time; the exact UTC time is in the tooltip), and whether AI may use it.

**Replay:** Replay starts a fresh PIE on the recorded map, restores the recorded start pose, then dispatches each recorded frame on exactly one engine frame with that frame's recorded delta. Movement and look therefore integrate exactly as they did when recorded. No custom engine and no custom time step are needed, so it runs on a stock engine.

**Hands-off countdown and interruption notice:** Every replay, human- or AI-started, shows a 3·2·1 "don't touch the mouse or keyboard" countdown on the game view, then a "Replaying…" banner while it plays. Turn the countdown off per recording in the Edit dialog ("Countdown before replay") when the game needs input or events in its first seconds. If you touch the mouse or keyboard or the game window loses focus, the replay stops and an editor toast says why ("Replay stopped: you pressed W") and where (time and frame), with **Replay again**. Engine-driven cursor moves (for example a game showing its cursor) no longer count as your input.

**AI access:** AI can only replay recordings a human has enabled, through `replay_cmd` (`list_recordings`, `get_recording`, `start_replay`, `get_run`, `cancel_replay`). Every key/button press is guarded against pose drift; a drifted pose, a changed time step or a prerequisite mismatch ends the run with a structured error instead of playing on. A finished run reports frame and event counts and the recording digests, so an agent can verify that the recording still replays faithfully. Replay has no gameplay assertions; combine it with QA when you need a pass/fail.

**Example tasks:** *"Which recordings can you replay, and how long are they?"* · *"Validate that recording 3 still replays after my movement changes"* · *"Replay TestRoomAround and report any drift"*

</details>

<details>
<summary><strong>AI State Machines — CortexStateTree</strong> &nbsp;·&nbsp; StateTree assets, state hierarchy, nodes, transitions, validation, compile</summary>

<br>

**Asset lifecycle:** List, create, duplicate, delete, and save StateTree assets with referencer checks and stale-write fingerprints.

**Inspection:** Dump full StateTree structure, read individual states by GUID or path, and run read-only structure checks for missing editor data, ambiguous paths, duplicate IDs, and dangling transitions.

**Authoring:** Add, remove, rename, move, and configure states. Add and update transitions: trigger, priority, enabled, Gameplay Tag, target kind (goto, succeeded, failed, parent, next state), delay, required event payload and consume flag, `OnDelegate` listener, reactivation (UE 5.8+) and payloads (UE 5.9+). Refused input writes nothing, and a change that would break a stored binding is refused.

**Node authoring:** `statetree.add_node`, `move_node` and `remove_node` create, reorder, reparent and delete tasks, enter conditions, transition conditions, considerations, evaluators and global tasks, from native node structs or Blueprint classes. Each call is one undo step; schema restrictions are enforced; `compile:true` rolls back on failure; a removal reports every binding it deletes and a move that would break a binding is refused (UE 5.8+).

**Binding authoring:** `statetree.add_binding` and `remove_binding` bind node properties to another node's output, state or tree parameters and schema context values, and wire delegate dispatchers to listeners and `OnDelegate` transitions. Both sides are validated before anything is written; `get_node_bindings` reports the `binding_id` that `remove_binding` takes (UE 5.8+).

**Validation and compile:** Run mutating StateTree validation fixups and explicit compile with structured diagnostics.

**Composite:** `statetree_compose` builds or updates a tree in one call: states, transitions, nodes, property bindings and removals, with caller aliases for new nodes and transitions. The whole plan is checked before the first write (`dry_run` stops there; `statetree.describe_node_class` supplies the class and schema rules). A failed step deletes a newly created asset; in update mode the reply lists the committed steps.

**Node migration:** `statetree.get_node_bindings` reports every stored property binding per node (source and target, with resolved paths and property GUIDs); `statetree.replace_node` swaps a Blueprint task, condition, evaluator or consideration for a native one in place, keeping the editor node ID so every binding survives, and refuses rather than drops a binding (UE 5.8+, `NOT_AVAILABLE` below). `statetree.get_runtime_state` reports the running components of the PIE world.

**Current boundary:** Editing parameter bags and output and property-function bindings is not exposed. `statetree_compose` does not roll back committed steps in update mode. A node replacement swaps data and bindings, never logic.

**Example tasks:** *"Create ST_Guard with Patrol and Chase states and a SawTarget transition"* · *"Add BP_PatrolTask to Root/Patrol and set its radius"* · *"Add a distance condition to the Patrol → Chase transition"* · *"Review all StateTrees for dangling transitions and invalid tags"* · *"Compile ST_BossBehavior and summarize diagnostics"*

</details>

<details>
<summary><strong>Behavior Trees, Blackboard and EQS — CortexAI</strong> &nbsp;·&nbsp; inspect, author nodes, keys and queries, validate</summary>

<br>

**Inspection:** `ai.list_trees` / `ai.get_tree` return the hierarchy with decorators, services, tasks, blackboard key references and stable node ids (narrow large trees with `node` or `include_properties=false`). `ai.get_blackboard` lists own and inherited keys.

**Authoring:** `ai.add_node`, `remove_node`, `move_node` and `set_node_properties` edit the editor graph and recompile the runtime tree; native and Blueprint node classes. `ai.add_key`, `update_key` and `remove_key` edit blackboards; removing or breaking a key that nodes use is refused unless forced. `ai.validate` reports missing classes, broken key references, unusable observer-abort modes and incomplete SimpleParallel nodes.

**Guarded writes:** Every write needs `expected_fingerprint` from a read or a `dry_run` preview, is one undo step, and defaults `save` to false. Save is refused while a tree has broken key references, because the engine would silently rewrite them.

**EQS:** `ai.list_queries` / `ai.get_query` read generators, tests (including disabled ones), scoring and contexts. `ai.add_option`, `remove_option`, `add_test`, `remove_test` and `set_query_node_properties` edit the query graph and rebuild the runtime options, including context classes, query-parameter bindings and nested generators.

**Boundary:** Composite-decorator logic authoring, key rename, reordering existing EQS options or tests and asset creation are not exposed. A tree or query whose nodes have no editor graph is readable but must be saved in its editor before node writes.

**Example tasks:** *"Why does this Behavior Tree never reach the chase branch?"* · *"Add a HasLineOfSight key and guard the attack sequence with it"* · *"What tests does this environment query run, and which are disabled?"*

</details>

<details>
<summary><strong>Project Analysis — CortexReflect</strong> &nbsp;·&nbsp; Class hierarchy, properties, cross-references, migration intelligence</summary>

<br>

**Project scanning:** Build a class hierarchy cache from loaded C++ modules and Blueprint assets.

**Class queries:** Query any class for its properties, functions, metadata, and parent chain. Full context (self + parent + children) in one call.

**Hierarchy navigation:** Walk the class tree across C++ and Blueprint boundaries.

**Override detection:** Find which Blueprint classes override specific C++ base functions.

**Usage search:** Search for references to a class across all loaded Blueprint assets.

**Migration intelligence:** Before converting a Blueprint to C++, the AI uses Reflect to understand the full picture — what the class inherits, which functions it overrides, what other Blueprints reference it — so the generated C++ is correct and nothing breaks downstream.

**Example tasks:** *"Show me all Blueprint classes that inherit from ABaseEnemy"* · *"Which Blueprints override the TakeDamage function?"* · *"Analyze BP_InventorySystem dependencies before I migrate it to C++"*

</details>

<details>
<summary><strong>AI Asset Generation — CortexGen</strong> &nbsp;·&nbsp; Generate 3D meshes and textures from text or image prompts</summary>

<br>

**Mesh generation:** Submit text or image prompts to Meshy or Tripo3D via `gen.start_mesh`. Supports text-only, image-only, and combined text+image reference (Meshy). Results auto-import as `UStaticMesh` assets.

**Texturing:** Apply AI texturing to existing 3D models using a text or image prompt via `gen.start_texturing` (Meshy only).

**Async job lifecycle:** Jobs progress through `pending → processing → complete → downloading → importing → imported`. Poll with `gen.job_status` for progress (0.0–1.0) and imported asset paths. `download_failed` and `import_failed` states are retryable without re-generating.

**Job management:** List all jobs (filterable by status), cancel in-flight jobs, delete history entries. Job state persists across editor sessions in `Saved/CortexGen/Jobs.json`.

**Provider selection:** Choose provider per job or rely on the configured default. `gen.list_providers` returns registered providers and their capabilities.

**Generate tab:** `SCortexGenTab` in the CortexFrontend workbench provides a GUI for level designers — prompt input, provider selection, job queue with progress bars, and result preview.

**Configuration:** API keys and import destinations set in Project Settings > Plugins > Cortex Gen. Keys stored in `EditorPerProjectUserSettings.ini` (gitignored — never in version control).

**Example tasks:** *"Generate a moss-covered stone pillar mesh from this concept art"* · *"Create a sci-fi crate using a text description and import it to /Game/Generated/Meshes"* · *"Apply stylized cartoon texturing to SM_RockFormation using Meshy"* · *"List all in-progress generation jobs and their current progress"*

</details>

<details>
<summary><strong>In-Editor AI UI — CortexFrontend</strong> &nbsp;·&nbsp; Blueprint analysis, BP-to-C++ conversion, QA recording</summary>

<br>

**AI Chat:** Dockable panel with persistent Claude CLI session, streaming responses, tool activity display, and three access modes (ReadOnly, Guided, FullAccess).

**Blueprint Analysis:** AI-powered Blueprint review triggered from the editor toolbar. Configurable analysis depth (Quick Overview, Standard, Deep Dive) with UE safety pattern awareness that prevents false positives (validated casts, IsValid macros, multi-hop exec flow). Findings appear with severity-colored expandable detail sections, suggested fixes, and direct "Open in BP" navigation. Token budget management with per-function estimates.

**Blueprint-to-C++ Conversion:** Dual-pane workspace with chat panel and code canvas. AI generates C++ header + implementation from Blueprint structure. Follow-up modifications use search/replace diffs with visual diff rendering and one-click apply.

**QA Recording:** Session recording and replay for gameplay test automation.

**Example tasks:** *"Analyze BP_EnemyBase for bugs and performance issues"* · *"Convert BP_InventoryManager to C++"* · *"Record a playthrough of the tutorial level"*

</details>

---

## Architecture

```mermaid
flowchart TB
    AI["AI Assistant<br/>(Claude Code, Cursor, OpenCode, etc.)"]
    MCP["Python MCP Server"]
    Core["CortexCore<br/>Command Router · TCP Server"]

    subgraph Modules["Domain Modules (C++ Plugin)"]
        direction LR
        Data["CortexData<br/>DataTables · Tags<br/>DataAssets · Curves"]
        BP["CortexBlueprint<br/>Blueprint CRUD<br/>Graph Editing"]
        Mat["CortexMaterial<br/>Materials · Instances<br/>Parameter Collections"]
        Anim["CortexAnimation<br/>Skeletal Assets · Guarded<br/>Notify · Curve · Montage · Socket"]
        ST["CortexStateTree<br/>StateTrees<br/>States · Transitions"]
        UMG["CortexUMG<br/>Widget Trees<br/>Properties · Animations"]
        Level["CortexLevel<br/>Actors · Components<br/>Streaming"]
        Editor["CortexEditor<br/>PIE · Viewport<br/>Input · Python · CVars"]
        QA["CortexQA<br/>Game Actions<br/>Assertions · Scenarios"]
        Reflect["CortexReflect<br/>Class Hierarchy<br/>Cross-references"]
        Gen["CortexGen<br/>Mesh · Texture<br/>AI Generation"]
    end

    subgraph UI["In-Editor UI (C++ Plugin)"]
        Frontend["CortexFrontend<br/>AI Chat · BP Analysis<br/>BP→C++ · QA Recording"]
    end

    UE["Unreal Editor"]

    AI <-- "MCP protocol" --> MCP
    MCP <-- "JSON over TCP" --> Core
    Core --> Modules
    Modules <-- "Game Thread<br/>UObject access" --> UE
```

Commands are namespaced: `{domain}.{command}` — e.g. `data.query_datatable`, `blueprint.create`, `graph.add_node`. CortexCore routes each command to its registered domain handler and dispatches to the Game Thread. The port is auto-discovered via `Saved/CortexPort-{PID}.txt` — multiple editor instances each get their own port.

Representative command examples include `data.query_datatable`, `blueprint.create`, `graph.add_node`, `anim.get_sequence_info`, `anim.add_curve`, `statetree.dump_tree`, `statetree.add_state`, and `statetree.compile`.

---

## Quick Start

### Requirements

- Unreal Engine 5.8+ as packaged: CortexNiagara uses the 5.8+ Niagara external-edit utilities and ships as an unconditional module. The other modules still compile on 5.6+ if the `CortexNiagara` module entry is removed.
- Python 3.10+ with [uv](https://docs.astral.sh/uv/) (`pip install uv` or see [uv docs](https://docs.astral.sh/uv/getting-started/installation/))
- An MCP-compatible AI assistant ([Claude Code](https://docs.anthropic.com/en/docs/claude-code), Cursor, OpenCode, etc.)

### Step 1 — Install the Plugin

Create the `Developer` folder if it doesn't exist, then install using one of the two methods below.

#### Option A — Git Submodule *(recommended for version-controlled projects)*

```bash
mkdir -p YourProject/Plugins/Developer
cd YourProject/Plugins/Developer
git submodule add https://github.com/etelyatn/UnrealCortex.git UnrealCortex
```

#### Option B — Manual Download

1. Go to [github.com/etelyatn/UnrealCortex](https://github.com/etelyatn/UnrealCortex)
2. Click **Code → Download ZIP** (or download a tagged release from the [Releases](https://github.com/etelyatn/UnrealCortex/releases) page)
3. Extract the contents so the folder structure is:
   ```
   YourProject/
   └── Plugins/
       └── Developer/
           └── UnrealCortex/
               ├── Source/
               ├── MCP/
               └── UnrealCortex.uplugin
   ```

#### After Either Method

Add the plugin to your `.uproject`:

```json
{
  "Plugins": [
    { "Name": "UnrealCortex", "Enabled": true }
  ]
}
```

Rebuild your project. All modules load automatically at `PostEngineInit` — after `IAssetRegistry` and the Blueprint compilation system are ready. All modules are `Type: Editor` and are stripped from shipping builds.

### Step 2 — Install Python Dependencies

```bash
cd Plugins/Developer/UnrealCortex/MCP
uv sync
```

### Step 3 — Connect Your AI Assistant

Create `.mcp.json` at your project root. Both paths must be **absolute** — relative paths fail when the MCP client's working directory doesn't match your project root, which is the default for most clients.

```json
{
  "mcpServers": {
    "cortex_mcp": {
      "command": "uv",
      "args": ["run", "--directory", "D:/UnrealProjects/YourProject/Plugins/Developer/UnrealCortex/MCP", "python", "-m", "cortex_mcp"],
      "env": { "CORTEX_PROJECT_DIR": "D:/UnrealProjects/YourProject" }
    }
  }
}
```

Launch the module (`python -m cortex_mcp`), not the `cortex-mcp` script. On Windows a running server keeps that script locked, so after a plugin update `uv run` cannot replace it and no second server starts. If your config still runs `cortex-mcp`, change it and close the older sessions once.

To get the correct absolute path, run this from your project root:

```bash
uv run python -c "import os; print(os.path.abspath('.').replace(chr(92), '/'))"
```

That prints your project root. Append `/Plugins/Developer/UnrealCortex/MCP` (adjust the subfolder if your install path differs) for the `--directory` value.

Open your project in the Unreal Editor. CortexCore writes `Saved/CortexPort-{PID}.txt` on startup (one per editor instance, with `port`, `pid`, `project`, `project_path` and `started_at`) — the MCP server discovers it automatically. One MCP server instance talks to one project: discovery ignores a port file whose `project_path` is another project, a connection that would reach a different editor is refused rather than used, and a port that a recorded editor no longer answers on is never dialled blindly (the error names `CORTEX_PROJECT_DIR` and the searched `Saved/`). If the editor is not open, MCP tool calls will return an `EDITOR_NOT_RUNNING` error. If you restart the editor, the MCP server picks up the new port file automatically. Multiple editors can run simultaneously — each gets its own port. `get_status` reports `connected_editor.project_path` so you can tell which project folder a session is talking to. `editor_restart` returns `state: "ready"` once the relaunched editor was verified, or a positive `state: "starting"` with `editor_pid` and `port_file` while it is alive but still booting — poll any Cortex command instead of starting another editor, and treat a port file that never appears as a Cortex TCP bind failure. The restart forgets the connection's target, including an explicit `CORTEX_PORT` pin, so the relaunched editor is re-discovered from its own port file.

### Step 4 — Tell Your Agent to Read the Wiki

[`docs/wiki/`](docs/wiki/index.md) is the only usage documentation: which command serves which goal, one copy-ready example per task, the traps, the errors and what is not supported. The MCP server instructions point there, and a failure that has a page carries it in `help`. Not every client shows server instructions, so add this block to your project's `CLAUDE.md` or `AGENTS.md`, with `<plugin>` set to the plugin folder:

```markdown
## Unreal Editor (Cortex)

The `cortex_mcp` tools drive the Unreal Editor. The plugin wiki says how.

- Before an Unreal task, read the index: `core_cmd(command="capabilities")`. It maps goals to commands and pages.
- Before the first call for a goal, and after a failed call, open its page: `core_cmd(command="capabilities", params={"page": "<name>"})`.
- Exact parameters: `core.get_operation_schema {operation: "domain.command"}`. Never guess parameter names.
- No Cortex tools in the session? Read the same pages in `<plugin>/docs/wiki/`, starting at `index.md`.
- Project conventions go here or in `.cortex/context.md`. Do not copy command lists: they go stale.
```

### Moving From Cortex Toolkit

[Cortex Toolkit](https://github.com/etelyatn/cortex-toolkit) is legacy: the wiki replaces its skills. Paste this prompt into your agent, in the root of your Unreal project:

```text
This project uses the UnrealCortex plugin. Stop using Cortex Toolkit, which is legacy, and use the
plugin's wiki instead. Change files in this project only.

1. Find the plugin folder (it holds UnrealCortex.uplugin). If it has no docs/wiki/, the plugin is too
   old: ask me before updating it, then run `uv sync` in its MCP folder.
2. Make two lists, show me both, and wait for my yes before you change anything.
   To remove, because it belongs to the toolkit:
   - a cortex-toolkit folder or submodule;
   - cortex-toolkit entries in .claude/settings*.json, opencode.json ("plugins" or "plugin"),
     .codex/ and .cursor/;
   - the "## Cortex Toolkit" block (marked <!-- cortex-toolkit:v2 -->) in CLAUDE.md and AGENTS.md;
   - "hooks:" in .cortex/config.yaml and .cortex/config.local.yaml.
   To edit and never delete, because it is ours: each place in CLAUDE.md, AGENTS.md and our own
   skills, agents, commands, hooks and scripts that names a toolkit skill (a folder under the
   toolkit's skills/; other cortex-* names of ours are not the toolkit's).
3. After my yes, remove the first list (a submodule with `git submodule deinit` and `git rm`). In
   place of the block, put the "Unreal Editor (Cortex)" block from step 4 of the Quick Start in
   <plugin>/README.md, into CLAUDE.md and AGENTS.md, whichever we have.
4. Where a step of ours named a toolkit skill, name the wiki page for that goal instead.
5. In .cortex/domains/ and .cortex/context.md keep our project's conventions and delete copied command
   lists and parameter tables. Keep .cortex/schema/, save_sets/, scenarios/ and replay/.
6. The toolkit may also be installed for my user account. Do not remove that yourself: tell me which
   of these apply, so I can run them:
   claude plugin uninstall cortex-toolkit@cortex-toolkit
   claude plugin marketplace remove cortex-toolkit
   codex plugin remove cortex-toolkit@cortex-toolkit
   codex plugin marketplace remove cortex-toolkit
   opencode plugin remove <the cortex-toolkit entry>
   Cursor: I remove the cortex-toolkit extension myself in Settings > Extensions.
7. Check that .mcp.json (and "mcp" in opencode.json) still starts the server from <plugin>/MCP.
8. Show me the diff. After I restart the session, check that core_cmd(command="capabilities") returns
   the wiki index and that no toolkit skill is listed. Do not commit until I say.
```

---

## Architecture Deep Dive

<details>
<summary>Threading · Undo/Redo · Extensibility · Cook Safety</summary>

<br>

### Threading Model

The TCP server runs on a dedicated `FRunnable` thread and shuts down cleanly in `ShutdownModule()`. All UObject access dispatches to the Game Thread:

```cpp
AsyncTask(ENamedThreads::GameThread, [Command, Params, Callback]()
{
    FCortexCommandResult Result = Handler->Execute(Command, Params, Callback);
});
```

Domain module authors do not manage threading. CortexCore handles dispatch before invoking any `ICortexDomainHandler`.

### Undo / Redo

Every write operation is wrapped in `FScopedTransaction`:

```cpp
FScopedTransaction Transaction(
    FText::FromString(FString::Printf(TEXT("Cortex: %s"), *CommandName))
);
// ... mutation ...
```

Standard Ctrl+Z / Ctrl+Y undo works on all AI-driven changes.

### Extending with a Custom Domain

Implement `ICortexDomainHandler` and register at module startup:

```cpp
// The interface contract
virtual FCortexCommandResult Execute(
    const FString& Command,
    const TSharedPtr<FJsonObject>& Params,
    FDeferredResponseCallback DeferredCallback = nullptr  // optional: for async responses
) = 0;

virtual TArray<FCortexCommandInfo> GetSupportedCommands() const = 0;  // drives get_capabilities
```

```cpp
void FMyDomainModule::StartupModule()
{
    auto& Registry = FModuleManager::GetModuleChecked<ICortexCoreModule>("CortexCore")
        .GetCommandRegistry();

    Registry.RegisterDomain(
        TEXT("mydomain"), TEXT("My Domain"), TEXT("1.0.0"),
        MakeShared<FMyDomainCommandHandler>()
    );
}
```

`GetSupportedCommands()` feeds the `get_capabilities` built-in command — the AI can discover what your domain exposes automatically. The MCP server registers its tools explicitly: add the domain to `CORE_DOMAINS` or `_OPTIONAL_DOMAINS` in `MCP/src/cortex_mcp/capabilities.py` to get a `mydomain_cmd` router, and wire any composite or standalone tool into `_register_explicit_tools` in `MCP/src/cortex_mcp/server.py` (see `MCP/README.md`).

### Module Dependencies

| Module | Depends On | Key UE Engine Modules |
|--------|-----------|----------------------|
| **CortexCore** | — | `Sockets` · `Networking` · `Json` · `JsonUtilities` · `GameplayTags` · `UnrealEd` · `AssetRegistry` |
| **CortexGraph** | CortexCore | `BlueprintGraph` · `KismetCompiler` · `UnrealEd` |
| **CortexBlueprint** | CortexCore · CortexGraph | `BlueprintGraph` · `Kismet` · `KismetCompiler` · `AssetRegistry` · `GameplayTags` |
| **CortexMaterial** | CortexCore · CortexGraph | `MaterialEditor` · `AssetRegistry` |
| **CortexData** | CortexCore | `GameplayTags` · `AssetRegistry` · `UnrealEd` |
| **CortexEditor** | CortexCore | `LevelEditor` · `Slate` · `SlateCore` · `EnhancedInput` · `ImageWrapper` · `RenderCore` · `PythonScriptPlugin` |
| **CortexQA** | CortexCore · CortexEditor | `NavigationSystem` · `AIModule` · `GameplayTags` |
| **CortexStateTree** | CortexCore | `CoreUObject` · `Engine` · `Json` · `JsonUtilities` · `AssetRegistry` · `AssetTools` · `UnrealEd` · `GameplayTags` · `StateTreeModule` · `StateTreeEditorModule` · `AIModule` · `BlueprintGraph` · `Kismet` |
| **CortexAI** | CortexCore | `CoreUObject` · `Engine` · `Json` · `UnrealEd` · `AssetRegistry` · `AIModule` · `AIGraph` · `BehaviorTreeEditor` · `BlueprintGraph` |
| **CortexLevel** | CortexCore | `LevelEditor` · `DataLayerEditor` |
| **CortexUMG** | CortexCore | `UMG` · `UMGEditor` · `Slate` · `SlateCore` · `MovieScene` |
| **CortexReflect** | CortexCore | `AssetRegistry` · `BlueprintGraph` · `Kismet` · `UMG` |
| **CortexGen** | CortexCore | `HTTP` · `Json` · `JsonUtilities` · `AssetTools` · `DeveloperSettings` · `ImageWrapper` · `UnrealEd` |
| **CortexAnimation** | CortexCore · CortexGraph (shared infrastructure) | `CoreUObject` · `Engine` · `Json` · `JsonUtilities` · `UnrealEd` · `AssetRegistry` · `AnimGraph` · `BlueprintGraph` · `Kismet` · `SlateCore` |
| **CortexNiagara** | CortexCore · CortexEditor (shared infrastructure) | `CoreUObject` · `Engine` · `Json` · `JsonUtilities` · `AssetRegistry` · `UnrealEd` · `Niagara` · `NiagaraCore` · `NiagaraShader` · `NiagaraEditor` |
| **CortexMetaSound** | CortexCore | `CoreUObject` · `Engine` · `Json` · `JsonUtilities` · `AssetRegistry` · `UnrealEd` · `MetasoundEngine` · `MetasoundFrontend` · `MetasoundEditor` |
| **CortexMVVM** | CortexCore | `CoreUObject` · `Engine` · `Json` · `JsonUtilities` · `AssetRegistry` · `UnrealEd` · `BlueprintGraph` · `Kismet` · `KismetCompiler` · `UMG` · `UMGEditor` · `FieldNotification` · `ModelViewViewModel` · `ModelViewViewModelBlueprint` · `ModelViewViewModelEditor` · `Slate` · `SlateCore` |
| **CortexCustomizableObject** | CortexCore | `CoreUObject` · `Engine` · `Json` · `JsonUtilities` · `AssetRegistry` · `AssetTools` · `DerivedDataCache` · `UnrealEd` · `MutableRuntime` · `MutableTools` · `CustomizableObject` · `CustomizableObjectEditor` |
| **CortexAutomation** | CortexCore | `CoreUObject` · `Engine` · `Json` · `AssetRegistry` · `UnrealEd` · `AutomationController` · `AutomationTest` |
| **CortexNavigation** | CortexCore · CortexEditor | `CoreUObject` · `Engine` · `Json` · `UnrealEd` · `NavigationSystem` |
| **CortexFrontend** | CortexCore · CortexGen | `Slate` · `SlateCore` · `GraphEditor` · `BlueprintGraph` · `Kismet` · `ImageWrapper` · `EditorScriptingUtilities` · `DesktopPlatform` |
| **CortexReplay** | CortexCore · CortexEditor | `Slate` · `SlateCore` · `InputCore` · `UnrealEd` · `LevelEditor` · `ToolMenus` · `Json` |

Domain modules depend only on CortexCore (and shared infrastructure: CortexGraph, CortexEditor). Never on each other. CortexFrontend is a UI leaf module with no MCP command surface.

### Cook and Packaging Safety

All 23 modules declare `"Type": "Editor"` in `UnrealCortex.uplugin`. Because `Type: Editor` modules are not loaded in non-editor targets (cook, server, game), the `PostEngineInit` load phase is only relevant in the editor. The plugin is never included in cooked or packaged builds.

### Generic Serialization

`FCortexSerializer` uses Unreal's property system (`FProperty*`, `UStruct*`) to convert any UStruct to JSON. Domain modules focus on logic, not formatting — they never write JSON manually.

`FCortexSerializer::PropertyDifferenceToJson` serializes the recursive difference between a value and an inherited baseline. Identical values produce no value at all, structs of the same type are compared member by member so equal members are omitted, and arrays, sets, maps, object identities and scalars are compared whole and serialized atomically. A comparison that exhausts its depth budget reports a structured issue and a partial result instead of a sentinel value. The caller owns the baseline's identity, so a caller never reads one instance's fields through another instance's layout. Blueprint's `get_class_defaults` uses it for `changed_only=true` (which requires `include_values=true` and refuses `include_members`, because that describes effective members rather than deltas): the response declares `value_mode=inherited_delta` and `baseline_class`, sets `effective_values_complete=false`, lists equal-to-baseline roots under `omitted_equal_properties`, and reports subclass-owned roots (which have no inherited baseline) as their own effective values. Only a complete and truly equal comparison is ever listed as an omission: a root whose comparison could not be completed (for example a struct chain deeper than the comparison depth) is reported as an entry flagged `incomplete` that carries its own `issues` and no `value`, and the echo declares `echo_complete=false`. A value is presented only when the serialization produced a usable one, so a truncated or unsupported comparison never has its null placeholder or an effective value passed off as the delta value.

### Hot Reload

After a Live Coding recompile, the TCP server restarts automatically with the new module. If reconnection fails, restarting the editor restores the connection.

</details>

---

## Known Limitations

These are the current boundaries of the beta. They're on the roadmap but not yet resolved:

- **Widget animation track scope:** Guarded authoring supports ordinary named Designer widgets with float/linear-color/Slate-color tracks and linear/constant keys. Root user-widget, slot/dynamic bindings, object/bool/custom tracks, double and cubic interpolation remain unsupported.
- **Blueprint compile diagnostics:** `blueprint.compile` returns success/failure with structured diagnostics, but error-to-node mapping depends on compiler message format consistency
- **Concurrent input sequences:** `run_input_sequence` works correctly for single-agent use; concurrent sequences from multiple agents may route callbacks incorrectly
- **Reflect coverage:** `reflect_cmd` hierarchy and usage reads only see Blueprint classes loaded in memory; check `not_scanned` before treating an empty result as no use
- **Batch pipeline:** No transactional rollback; if a batch step fails, completed steps are not undone

---

## License

MIT

## Author

Eugene Telyatnik — [@etelyatn](https://github.com/etelyatn)
