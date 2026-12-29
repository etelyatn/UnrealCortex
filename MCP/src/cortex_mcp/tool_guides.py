"""Static on-demand workflow notes served by ``core.capabilities`` domain scope (issue #432).

The always-loaded tool descriptions stay short; full composite specs, workflow hints and
standalone-command contracts live here and are served through ``notes`` when a caller asks for a
domain.  Keeping these strings static means notes work from the live editor, the Saved cache and
the generated fallback alike.
"""

from __future__ import annotations

import textwrap


def _guide(text: str) -> str:
    return textwrap.dedent(text).strip()


TOOL_GUIDES: dict[str, str] = {
    # --- router workflow notes (moved from capabilities._COMPOSITE_HINTS) ---
    "data_cmd": _guide(
        """\
        For large raw DataTable, StringTable, or DataAsset reads, use
        export_datatable_json, export_string_table_json, export_data_assets_json,
        export_schema_json, export_bulk_json, or compare_data_json through data_cmd.
        Schema snapshots and raw exports write JSON files and return compact summaries;
        do not read exported files back into MCP responses."""
    ),
    "object_cmd": _guide(
        """\
        For long-tail reflected properties, use object_cmd instead of editor_cmd run_python:
        describe enumerates property paths with types, values, categories and editability;
        get reads one path; set writes one path with one undo step, dry_run and an explicit
        force escape for EditConst/Transient/Deprecated fields. Composites and domain setters
        remain the preferred route where they exist.
        To read or drive the running game, use find {class} (world pie by default, or editor;
        name_contains, outer, properties, limit) and call {object_path, function, args} for
        BlueprintCallable and BlueprintPure functions. call works only on play-session objects, is
        not undoable, and returns outputs.ReturnValue and out params as engine export-text strings.
        object_path and outer also accept player_controller, pawn, game_instance, game_state and
        subsystem:<Class>, so no path lookup is needed for the usual roots."""
    ),
    "sequencer_cmd": _guide(
        """\
        Pass the fingerprint object from sequencer.get as expected_fingerprint. Every frame input
        requires time_unit (tick or display); conversions are exact and never rounded, and readback
        reports both units with an exact flag. Event keys call an existing UFUNCTION on the bound
        object; pass payload with a value for every parameter. Material tracks need a component
        binding (add_binding actor + component). play/pause/set_playback_time need sequencer.open
        first and never edit the asset. Run validate before saving."""
    ),
    "metasound_cmd": _guide(
        """\
        Read with metasound_cmd get_graph and pass its fingerprint object as expected_fingerprint to
        the mutators (dry_run validates without writing; save defaults false). add_node classes are
        Namespace.Name[.Variant] (the standard sine is UE.Sine.Audio) or a unique bare name; compile
        reports diagnostics with the node and pin named; audition plays a Source for a bounded window
        and reports generator_created."""
    ),
    "mvvm_cmd": _guide(
        """\
        Author data-driven Widget Blueprints: create_viewmodel then add_property (field-notify by
        default), attach to a widget blueprint (creation_type create_instance for a self-contained
        widget), then bind_property / bind_event / add_condition / add_list_extension. A binding
        between different types is refused with CONVERSION_REQUIRED and candidate functions; pass
        conversion as ClassName:FunctionName. Mutators compile by default (compile=false skips it)
        and report the compile result; list_bindings shows source, destination, conversion, orphan
        and compile state; repair reports orphaned bindings without deleting them."""
    ),
    "niagara_cmd": _guide(
        """\
        Inspect with get_system or get_emitter and pass the fingerprint object as
        expected_fingerprint. Mutations accept dry_run and save defaults to false; run compile
        wait=true after structural edits because the engine may not request a second compile while
        one is outstanding. get_compile_state reports the last applied result plus whether a
        recompile is requested."""
    ),
    "customizable_object_cmd": _guide(
        """\
        From an empty project: create_object, list_node_types (editor-menu node types, including
        configured variants), add_node by node_type, link, compile, then create_instance. Read graphs
        with get_graph and pass its fingerprint object as expected_fingerprint to add_node, link,
        set_node_props, remove_node and move_node (dry_run validates; save defaults false).
        compile (optional options), update_instance and bake (optional options) return a job_id
        polled with get_job; pass field to page diagnostics, saved_packages, applied, ignored or
        components, and read the applied options from the job result. bake requires save:true unless
        dry_run:true. list_parameters reads a compiled object's parameters; set_parameter writes
        bool, enum, float, color, assets, transform, projector and instanced_struct values and refuses invalid
        options; set_instance_state picks a compiled state. The next update_instance reports
        recorded rejections and invalid supplied values in ignored."""
    ),
    "ai_cmd": _guide(
        """\
        ai_cmd covers Behavior Trees, Blackboards and EQS. get_tree returns node ids, decorators,
        services, key references and a fingerprint; narrow large trees with include_properties=false
        or node=<id>. get_blackboard lists own and inherited keys. Every write needs
        expected_fingerprint from a read or from a dry_run preview, and returns the next one; save
        defaults to false. parent/new_parent take a node id or "root" (one composite; also
        set_node_properties {BlackboardAsset}). Children run left to right in index order;
        SimpleParallel index 0 is the main task, 1 the background branch. class accepts a name
        (BTTask_MoveTo), /Script/ path or Blueprint path. A key selector property takes the key
        name; a value-or-key property takes a literal or {"Key": name}. remove_key and a breaking
        update_key refuse with HAS_REFERENCES unless force; names held by Blueprint graphs or C++
        are not detected. save is refused while a tree has broken key references. Existing nodes
        or options without node ids (has_graph false) are readable but must be saved in the editor
        before writes; an empty tree or query gets its graph on the first write. EQS:
        get_query lists options (generator, tests, disabled_tests, contexts) with node ids and a
        fingerprint; add_option, remove_option, add_test, remove_test and
        set_query_node_properties edit them, an option id addressing its generator. A context
        property takes a class name or path. A provider value takes a literal or
        {"DefaultValue", "DataBinding": {"_class": "AIDataProvider_QueryParams", "properties":
        {"ParamName": name}}}; nested Generators use the same _class form."""
    ),
    "nav_cmd": _guide(
        """\
        nav_cmd queries navigation without building or changing anything. Points are [x, y, z]
        arrays; world is auto (PIE when active, else editor), editor or pie; agent is a name from
        get_info supported_agents. Call get_info first: bounds null on a nav data entry means no
        navmesh is generated yet, tile_count and bounds_volumes show whether a volume covers the
        area, and is_building/needs_rebuild report a stale navmesh. Negative answers are normal
        replies with a reason: no_nav_data, no_navmesh_at_point (failed_point names start or end),
        partial_path (reachable false, partial true, points of the partial path),
        search_limit_reached, path_not_found, sampling_failed. find_path returns up to 512 path
        points (path_truncated) and the exact path_length; test_reachable adds radius to accept
        a partial path ending within radius of the goal (reason within_radius). random_point
        samples reachable points by default and any navigable point with navigable_radius true.
        Invalid arguments (bad vector, extent/radius above 100000, unknown agent or query_filter)
        are errors."""
    ),
    "gen_cmd": _guide(
        """\
        AI asset generation. Submit with start_mesh/start_image/start_texturing, then poll with
        job_status until status is 'imported' or 'failed'. Generation takes 30-180 seconds. On
        download_failed or import_failed, call retry_import."""
    ),
    "automation_cmd": _guide(
        """\
        automation_cmd lists, runs, polls and cancels Unreal automation tests. list_tests accepts
        prefix/contains plus a native limit/cursor page. run_tests requires filters (1-32 engine
        expressions: StartsWith:Name, ^Prefix, Suffix$, bare substring, + alternatives, Group:Name)
        and optional exclude; it is one-shot, returns job_id/status/test_count immediately, and
        refuses while automation or PIE is already active. Poll get_run until status is succeeded,
        failed, cancelled or timed_out; field='tests' pages per-test state/duration/errors/warnings
        (each capped at 10 messages of 512 chars with *_total/*_truncated) and
        field='dirty_packages' pages the post-run dirty package snapshot with preexisting flags.
        cancel_run waits for worker teardown and returns compact partial counts; it requires the
        direct TCP route. list_reports lists retained run summaries. Unknown/evicted ids return
        JOB_NOT_FOUND; timeouts and cancellation are cooperative while the game thread is blocked.
        The timeout clock starts before test selection; discovery is capped at 30 seconds. The
        test listing is cached until a module load/unload (restart the editor if a new test is
        missing). Active PIE is refused and KeepPIEOpen is left unchanged for engine cleanup."""
    ),
    "editor_cmd": _guide(
        """\
        capture_screenshot and capture_editor_panel return the PNG inline by default: the reply
        carries the JSON metadata text block first (path, width, height, source/includes_ui or
        panel fields, plus inline_width, inline_height, inline_bytes, inline_mime_type and
        inline_downscaled) followed by an MCP image content block (image/png). The full-resolution
        file stays at path. Pass inline: false for the previous path-only JSON text (max_width and
        max_bytes are refused with inline: false). max_width (default 1280, 16-16384) and
        max_bytes (default 1048576, 256-33554432, raw PNG bytes) bound the inline copy and
        downscale only the delivered image. Inline images are returned by editor_cmd only, not for
        core.batch steps or internal QA screenshot calls."""
    ),
    # --- composite specs ---
    "blueprint_compose": _guide(
        """\
        mode='create' (default) creates a new Blueprint in one stop-on-error batch: variables,
        functions, graph nodes, pin values and connections. A partial asset is deleted when a step
        fails; this is recovery, not an atomic transaction. Fields: name, path, type (Actor,
        Component, Interface, FunctionLibrary — Widget Blueprints use widget_compose), parent_class
        (optional C++ class path, e.g. "/Script/Engine.Character"), graph_name (default
        "EventGraph"), variables ([{name, type, default_value?, is_exposed?, category?}]),
        functions ([{name}]), nodes, connections.

        nodes: [{name, class, params?, pin_values?, pin_text_values?}]. Common classes: Event,
        CustomEvent, CallFunction, Branch, Sequence, VariableGet, VariableSet, SpawnActor, CastTo,
        Timeline (params.timeline_name), MacroInstance (params.macro_path), AddDelegate/BindEvent
        (params.delegate_name + optional params.delegate_class; RemoveDelegate/UnbindEvent and
        ClearDelegate/UnbindAllEvents take the same params), CreateDelegate/CreateEvent
        (params.function_name — bare name, not Class.Function). ForEach loops are CallFunction with
        function_name "KismetArrayLibrary.Array_ForEach". pin_text_values is a map keyed by pin
        name: {"InText": {"type": "FText", "source_kind": "string_table", "value": "Pay",
        "string_table": {"table_id": "/Game/UI/ST_UI.ST_UI", "key": "Mail.Button.Pay"}}}.

        connections: [{from: "NodeName.PinName", to: "NodeName.PinName"}] (e.g. "BeginPlay.then" ->
        "PrintString.execute"). Common pin names: Event outputs "then"; CallFunction inputs
        "execute", outputs "then"; Branch "Condition"/"True"/"False"; Sequence "then 0",
        "then 1", ...; VariableGet output is the variable name; VariableSet inputs "execute" +
        variable name, outputs "then"; AddDelegate/RemoveDelegate inputs "self" (Target) and
        "Delegate" (Event); CreateDelegate inputs "self" (Object), outputs "OutputDelegate".
        Self-context delegates (no delegate_class) require a pre-compiled Blueprint.

        Example:
          blueprint_compose(name="BP_HealthActor", path="/Game/Blueprints/",
            variables=[{"name": "Health", "type": "float", "default_value": "100.0", "is_exposed": True}],
            nodes=[{"name": "BeginPlay", "class": "Event", "params": {"function_name": "Actor.ReceiveBeginPlay"}},
                   {"name": "PrintHealth", "class": "CallFunction", "params": {"function_name": "KismetSystemLibrary.PrintString"},
                    "pin_values": {"InString": "Actor spawned!"}}],
            connections=[{"from": "BeginPlay.then", "to": "PrintHealth.execute"}])

        Safe update mode:
        blueprint_compose(mode='update', asset_path='/Game/BP_X.BP_X', patch={...})
        Updates other than `prune_island` and `retire_entries` use the normal reviewed patch flow.
        `prune_island` and `retire_entries` are complete-approval migrations: their previews must be
        complete and fit the response budget, and their applies require the validation hash from a
        reviewed preview containing the exact approved GUID set, then use a bounded preflight
        followed by one one-shot apply; an initial partition preview hash is not sufficient. If the
        apply result is ambiguous, perform readback reconciliation and re-preview before any retry.
        The MCP boundary refuses `limit`, `cursor`, `offset`, and `page` on every `graph.apply_patch` before dispatch.
        The facade adds `asset_path` and sends `patch` unchanged, so native validation remains
        authoritative for remaining patch-envelope fields:
          {'patch_id': <uuid>, 'target': {'graph_ref'|'implementation': ...},
           'expected_fingerprint': <graph.get_authoring_context fingerprint>, 'nodes': [],
           'connections': [], 'pin_updates': [], 'dry_run': true, 'compile': true, 'save': false,
           'allow_noop': false, 'expected_validation_hash': <from a matching preview>}
        Legacy update fields (nodes, connections, variables, functions, expected_fingerprint, ...)
        are refused in update mode; the legacy batch update route was removed and is never a
        fallback."""
    ),
    "material_compose": _guide(
        """\
        Create a material with expression nodes and connections in a single operation.

        Creates a new UMaterial asset, adds all specified expression nodes, sets their
        properties, and wires connections between them. All operations execute atomically
        via batch - if any step fails, execution stops and returns what completed.

        Use this instead of chaining material_cmd calls when building a material graph
        from scratch.

        Args:
            name: Material name (should start with M_)
            path: Directory path (e.g., "/Game/Materials/")
            nodes: Array of node specs, each with:
                - class: Expression class short name. Common classes:
                    TextureCoordinate, TextureSample, ScalarParameter, VectorParameter,
                    TextureParameter, Constant, Constant3Vector, Multiply, Add, Lerp,
                    Power, Clamp, OneMinus, Fresnel, Panner, Time, WorldPosition
                - name: Unique identifier for referencing in connections
                - params: Optional dict of node properties (e.g., {"UTiling": 2.0},
                          {"Texture": "/Game/T_Wood_D"}, {"ParameterName": "Roughness"}).
                          Numeric struct properties also accept Unreal text form:
                          {"Constant": "(R=0.8,G=0.2,B=0.1,A=1)"}
            connections: Array of connection specs using "NodeName.PinName" format:
                - from: Source "NodeName.OutputPin" (e.g., "MyParam.0", "Diffuse.RGBA")
                - to: Target "NodeName.InputPin" or "Material.InputName"
                Most nodes have a single output — use "0" (e.g., "Time.0", "Multiply.0");
                texture nodes have named outputs "RGBA", "RGB", "R", "G", "B", "A".
                Inputs: math ops "A"/"B"; single-input ops "Input"; Lerp "A"/"B"/"Alpha";
                Clamp "Input"/"Min"/"Max"; Power "Base"/"Exp"; TextureSample "UVs"/"Tex";
                Panner "Coordinate"/"Time"/"Speed"; Fresnel "ExponentIn"/
                "BaseReflectFractionIn"/"Normal".
                Material result inputs: BaseColor, Normal, Metallic, Roughness, Specular,
                EmissiveColor, Opacity, OpacityMask, WorldPositionOffset.
            material_properties: Optional dict of material-level properties to set.
                Keys are property names, values are the property values.
                Applied after material creation, before adding nodes.
                Example: {"BlendMode": "BLEND_Translucent", "ShadingModel": "MSM_Unlit"}
            instances: Optional array of material instances to create after the material.
                Each instance supports:
                - name: Instance name.
                - path: Optional directory path (defaults to material path).
                - parameters: Dict of overrides {ParamName: value}. Parameter types are
                  inferred from the material parameter node classes.
            dry_run: Static validation only: returns the planned create/nodes/connections
                list without editing anything or returning verification.
            compile: Compile shaders now; compile_status reports compiled/failed (default deferred).

        Returns:
            JSON with asset_path, node_count, connection_count, timing and compile_status.
            On failure: summary, asset_path, completed_steps, failed_step, total_steps.

        Example:
            material_compose(
                name="M_WoodFloor",
                path="/Game/Materials/",
                nodes=[
                    {"class": "TextureCoordinate", "name": "UV", "params": {"UTiling": 2.0, "VTiling": 2.0}},
                    {"class": "TextureSample", "name": "Diffuse", "params": {"Texture": "/Game/T_Wood_D"}},
                ],
                connections=[
                    {"from": "UV.UV", "to": "Diffuse.UVs"},
                    {"from": "Diffuse.RGBA", "to": "Material.BaseColor"},
                ]
            )"""
    ),
    "material_instance_compose": _guide(
        """\
        Create a material instance with parameter overrides in a single operation.

        Creates a new UMaterialInstanceConstant and sets all specified parameter
        overrides. All operations execute atomically via batch - if any step fails,
        the partial instance is cleaned up.

        Args:
            name: Instance name.
            path: Directory path.
            parent: Parent material or material instance asset path (UMaterial or UMaterialInstanceConstant).
            parameters: Optional array of parameter overrides with {name,type,value}.
                Names and types are validated against the parent's effective global
                parameters; unknown names are refused and the partial instance is removed.
            dry_run: Static validation only: returns the planned create/parent/parameters
                list without creating or verifying anything.
            compile: Synchronously compile the created instance's shaders for the editor's
                active platform and quality before returning. Default false keeps the fast
                authoring path; the response still says compile_status="deferred".

        Returns:
            JSON result including asset_path, parent_material, parameter_count, and
            compile_status ("deferred" unless compile=True). Verification reports verified=true
            only when every requested override is stored and resolves on the parent.
            On failure returns error summary and failed step info."""
    ),
    "widget_compose": _guide(
        """\
        Create a Widget Blueprint screen with full widget hierarchy and styling in a single operation.

        Creates a Widget Blueprint, builds the widget tree with proper nesting, applies all
        styling (text, colors, fonts, brushes, anchors, etc.), and adds animations.
        All operations execute atomically via batch.

        Use this instead of chaining umg_cmd calls when building a complete UI
        screen from scratch.

        Args:
            name: Widget Blueprint name (e.g., "WBP_MainMenu")
            path: Directory path (e.g., "/Game/UI/")
            widgets: Hierarchical widget tree. Each widget has:
                - class: Widget class name (CanvasPanel, VerticalBox, HorizontalBox,
                    Overlay, TextBlock, Button, Image, ScrollBox, etc.) or WBP asset path
                    for user widgets (e.g., "/Game/UI/WBP_HealthBar")
                - name: Unique identifier
                - children: Optional nested child widgets
                - text: Set text content (TextBlock/RichTextBlock)
                - color: Set foreground color (hex string like "#FFFFFF")
                - font: Set font (dict with size, typeface, letter_spacing, family)
                - brush: Set brush (dict with target, color, draw_as, corner_radius)
                - padding: Set padding (number for uniform, or dict {left,top,right,bottom})
                - anchor: Set anchor preset (string like "FullStretch", "Center")
                - alignment: Set alignment (dict with horizontal, vertical)
                - size: Set size (dict with width, height, size_rule)
                - visibility: Set visibility ("Visible", "Collapsed", "Hidden")
                - properties: Dict of generic property_path:value pairs for anything else.
                    Use "slot." prefix for slot properties (e.g., "slot.Padding.Left": 16)
            animations: Optional array of animation specs:
                - name: Animation name
                - length: Duration in seconds
            dry_run: Static validation only: returns the planned create/widgets/animations
                list without editing anything or returning verification.

        Returns:
            JSON with asset_path, widget_count, styling_count, animation_count, timing.

        Example:
            widget_compose(
                name="WBP_MainMenu", path="/Game/UI/",
                widgets=[{
                    "class": "CanvasPanel", "name": "Root",
                    "children": [{
                        "class": "VerticalBox", "name": "Layout", "anchor": "FullStretch",
                        "children": [
                            {"class": "TextBlock", "name": "Title", "text": "Main Menu",
                             "font": {"size": 48, "typeface": "Bold"}, "color": "#FFFFFF"},
                        ]
                    }]
                }],
                animations=[{"name": "FadeIn", "length": 0.5}]
            )"""
    ),
    "level_compose": _guide(
        """\
        Execute a batch of level operations in a single round-trip.

        Use this tool for any combination of spawning, modifying, deleting, duplicating,
        attaching, or detaching actors. Prefer this over individual tools whenever the
        request touches 2+ spawns or 3+ existing actors.

        Operations array (each item has an "op" field):

          spawn   - create a new actor
            Required: class (str)
            Optional: id, label, location, rotation, scale, mesh, material,
                      anchor (pivot|center|bottom_center|top_center), folder, tags, properties

          modify  - update an existing actor
            Required: actor (label or $ops[id].name)
            Optional: label, folder, tags, data_layer,
                      transform {location?, rotation?, scale?}, properties

          delete  - remove an actor
            Required: actor
            Optional: confirm_class (safety check, e.g. "StaticMeshActor")

          duplicate - clone an actor
            Required: actor
            Optional: id, offset [X,Y,Z]

          attach  - parent one actor to another
            Required: actor, parent
            Optional: socket

          detach  - unparent an actor
            Required: actor

        Cross-batch references: use "$ops[id].name" to reference an actor spawned
        or duplicated earlier in the same batch. Only actors with an "id" field can be
        referenced. Pre-existing actors are referenced by their label directly.

        Example (build and attach):
            operations=[
                {"op": "spawn", "id": "body", "class": "StaticMeshActor", "label": "Hull"},
                {"op": "spawn", "id": "light", "class": "PointLight",
                 "properties": {"PointLightComponent.Intensity": 5000}},
                {"op": "attach", "actor": "$ops[light].name", "parent": "$ops[body].name"},
                {"op": "modify", "actor": "OldLight", "folder": "Lighting/Deprecated"},
            ]

        Component property keys: "<component>.<property>". <component> is either a
        component instance name from level.list_components (for example LightComponent0)
        or an unambiguous component class name (PointLightComponent, optionally
        UPointLightComponent). Use level.list_components(include_properties=true) for
        each component's name, class and a bounded editable-property sample, and
        level.describe_class for the full property list of a component class. When two
        components of the same class exist, pass an instance name; a class key refuses
        with AMBIGUOUS_COMPONENT instead of guessing.

        stop_on_error: set True when operations reference each other via $ops[] refs
                       (a failed spawn will make dependent attach/modify ops fail anyway).
                       Leave False for independent bulk modifications.

        save: call save_level at end of batch (default True).

        dry_run: static validation only: returns the planned operations and save step
                 without spawning or modifying anything, and never returns verification."""
    ),
    "statetree_compose": _guide(
        """\
        Create or update a StateTree asset: states, transitions, nodes and property bindings.

        mode='create' builds a new asset and requires schema_class (root state: root_name, default
        'Root'); mode='update' requires expected_fingerprint, the initial stale-write guard,
        refreshed after each step. validate/compile/save gate the trailing steps.

        Shorthands: states / transitions (add_state / add_transition params), removals
        ({states, transitions}), node_removals ([{node_id}]), and
        nodes: [{slot, class, alias?, name?, index?, properties?, owner_ref? | state_id? |
        state_path? | transition_id?}] - owner_ref is a transition alias or id for
        transition_condition, a state path or id for state slots, absent for global_task and
        evaluator; properties become set_node_properties.
        bindings: [{to_ref, to_path, from_ref?, from_path?, kind?, completion?, to_struct_part?,
        from_struct_part?}] - to_ref is a node or transition; kind is node (default, from_ref is a
        node), state_parameter (from_ref is a state), tree_parameter (no from_ref) or context
        (from_ref is the context name, optional).
        operations: [{command, params}] for any supported command, move_node and remove_binding
        included.

        Order: operations, node_removals, removals, states, transitions, nodes, bindings,
        validate, compile. transitions[], nodes[] and add_node/add_transition operations accept
        alias; later steps use it wherever a node_id or transition_id goes, and the reply maps
        aliases to ids.
        An OnDelegate transition takes its listener from delegate (a node source, existing node)
        or from a bindings[] entry targeting its DelegateListener.

        Preflight runs before any write: selectors, references, slots, owners, node classes and
        schema slot rules (statetree.describe_node_class), and the first property name of paths on
        planned nodes. Types and accessibility are checked by the step itself. dry_run=true stops
        after preflight and returns the planned steps. Node classes and bindings need UE 5.8+.

        A failed step in create mode deletes the asset (not after a lost response). Update mode has
        no cross-step rollback: the failure lists committed_steps, failed_step.outcome and saved."""
    ),
    # --- standalone specs ---
    "editor_restart": _guide(
        """\
        Restart the connected Unreal Editor: shut the editor down, relaunch it with the same engine
        (the running editor's executable, else the .uproject EngineAssociation), and verify the
        MCP endpoint is reachable again. Returns `state` (`ready` or `starting`), `old_pid`,
        `new_pid`/`editor_pid`, `engine_path`, `launch_attempts` and the restart result.
        `state: ready` means the old editor exited, the relaunched process published its own port
        file and a probe pinned to that port reported the project. `state: starting` is a positive
        result, not an error: the relaunched editor is alive but was not verified within `timeout`
        (for example a cold boot loading shaders), and `editor_pid`/`port_file` name what to wait
        for — poll any Cortex command instead of starting another editor, and treat a port file that
        never appears as a Cortex TCP bind failure. Refuses before shutdown, leaving the editor
        open and launching nothing, when no live editor of this project can be resolved or when the
        running editor's engine cannot be resolved; relaunches once if the new editor exits before
        it is ready. The restart forgets the connection's target (including an explicit port pin):
        one MCP server instance talks to one project, so the relaunched editor is re-discovered
        from its own port file. Disruptive to unsaved editor state; `timeout` bounds the wait.
        `force` (default false) is passed to `core.shutdown`: with unsaved packages and
        force=false the restart is refused with UNSAVED_CHANGES listing `dirty_packages`;
        force=true discards them. A failure reports relaunch_attempted, launch_attempts,
        editor_pid and editor_running."""
    ),
    "editor_start": _guide(
        """\
        Start the Unreal Editor of this project when none is running, then verify the MCP endpoint.
        Project: the single .uproject in CORTEX_PROJECT_DIR; engine: its EngineAssociation. Refuses
        and launches nothing when an editor of the project is already running (use `editor_restart`
        to replace it), when there is no or more than one .uproject, or when the engine does not
        resolve. `map` is an optional startup map path such as /Game/Maps/Main. Returns the same
        `state` contract as `editor_restart`: `ready` means the launched process published its own
        port file and a probe pinned to that port reported the project (`new_pid`, `port`,
        `engine_path`, `domains`); `starting` is a positive result, not an error: the editor is
        alive but not verified within `timeout` (a cold boot, or a dialog such as "modules out of
        date, rebuild?" waiting for a person), and `editor_pid`/`port_file` name what to poll. A
        failure reports `launch_attempted`, `launch_attempts`, `editor_pid` and `editor_running`."""
    ),
    "impact_analysis": _guide(
        """\
        Use when you need a complete risk assessment before a breaking change.

        Prefer this over manually calling reflect_cmd(command="get_referencers", ...) + reflect_cmd(command="find_usages", ...): it orchestrates discovery
        and applies risk scoring. `change_type` is 'removed_function', 'removed_class',
        'changed_property', 'removed_interface' or 'changed_hierarchy'; `deep_scan=true` loads
        unloaded Blueprints for fuller coverage; `path_filter` scopes the analysis. `target_class`
        accepts a native class name or any form of a Blueprint class: the package path
        (`/Game/Dir/BP_Foo`), the object path (`/Game/Dir/BP_Foo.BP_Foo`) or the generated class
        path (`/Game/Dir/BP_Foo.BP_Foo_C`). For simple asset
        dependency checks use `reflect_cmd(command="get_referencers", params={"asset_path": ...})`.

        Returns a summary plus affected Blueprints grouped by risk with usage details, and
        not_scanned metadata when coverage is partial."""
    ),
}
