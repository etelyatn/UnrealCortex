"""MCP composite tools for high-level Widget Blueprint screen creation."""

import json
import logging
from cortex_mcp.verification import VERIFICATION_TIMEOUT
from cortex_mcp.verification.umg import verify_umg
from cortex_mcp.tcp_client import UECommandError, UEConnection
from cortex_mcp.tool_output import (
    CONNECTION_ERROR_CODE,
    batch_step_warnings,
    canonical_failure,
    failed_step_code,
    static_dry_run_failure,
    static_dry_run_payload,
    undo_contract,
)

logger = logging.getLogger(__name__)

# Styling shorthand keys that map to specific UMG commands
_STYLING_KEYS = {
    "text": "umg.set_text",
    "color": "umg.set_color",
    "font": "umg.set_font",
    "brush": "umg.set_brush",
    "padding": "umg.set_padding",
    "anchor": "umg.set_anchor",
    "alignment": "umg.set_alignment",
    "size": "umg.set_size",
    "visibility": "umg.set_visibility",
}

# Keys that are structural, not styling
_STRUCTURAL_KEYS = {"class", "name", "children", "properties"}

# All keys recognised on a widget dict
_VALID_WIDGET_KEYS = _STRUCTURAL_KEYS | set(_STYLING_KEYS.keys())

# Native enumerations these shorthand keys forward to.
_ANCHOR_PRESETS = {
    "TopLeft",
    "TopCenter",
    "TopRight",
    "CenterLeft",
    "Center",
    "CenterRight",
    "BottomLeft",
    "BottomCenter",
    "BottomRight",
    "TopStretch",
    "CenterStretch",
    "BottomStretch",
    "LeftStretch",
    "RightStretch",
    "FullStretch",
}
_VISIBILITY_VALUES = {
    "Visible",
    "Collapsed",
    "Hidden",
    "HitTestInvisible",
    "SelfHitTestInvisible",
}


def _contains_ref_syntax(value):
    """Check if value or any nested element contains $steps[ syntax."""
    if isinstance(value, str):
        return "$steps[" in value
    elif isinstance(value, list):
        return any(_contains_ref_syntax(v) for v in value)
    elif isinstance(value, dict):
        return any(_contains_ref_syntax(v) for v in value.values())
    return False


def _flatten_widget_tree(widgets, parent_name=""):
    """Flatten hierarchical widget tree to depth-first list of (widget, parent_name)."""
    result = []
    for widget in widgets:
        result.append((widget, parent_name))
        result.extend(_flatten_widget_tree(widget.get("children", []), widget["name"]))
    return result


def _collect_widget_names(widgets):
    """Recursively collect all widget names for uniqueness check."""
    names = []
    for widget in widgets:
        if "name" in widget:
            names.append(widget["name"])
        names.extend(_collect_widget_names(widget.get("children", [])))
    return names


def _validate_widget_spec(
    name: str,
    path: str,
    widgets: list[dict],
    animations: list[dict] | None = None,
):
    """Validate widget screen spec. Raises ValueError on invalid spec."""
    if not isinstance(name, str) or not name:
        raise ValueError("Missing required field: name")
    if not isinstance(path, str) or not path:
        raise ValueError("Missing required field: path")
    if not isinstance(widgets, list):
        raise ValueError("widgets must be an array")
    if not widgets:
        raise ValueError("widgets must not be empty")
    if animations is None:
        animations = []
    elif not isinstance(animations, list):
        raise ValueError("animations must be an array")

    def _require_object(value, label):
        if not isinstance(value, dict):
            raise ValueError(f"{label} must be an object")

    def _require_number_or_object(value, label):
        if isinstance(value, bool) or not isinstance(value, (int, float, dict)):
            raise ValueError(f"{label} must be a number or an object")

    # Validate each widget has class and name
    def _validate_widgets_recursive(widget_list, depth=0):
        if not isinstance(widget_list, list):
            raise ValueError(f"Widget children at depth {depth} must be an array")
        for i, w in enumerate(widget_list):
            if not isinstance(w, dict):
                raise ValueError(f"Widget at depth {depth} index {i} must be an object")
            if not isinstance(w.get("class"), str) or not w["class"].strip():
                raise ValueError(f"Widget at depth {depth} index {i} missing 'class' field")
            if not isinstance(w.get("name"), str) or not w["name"].strip():
                raise ValueError(f"Widget at depth {depth} index {i} missing 'name' field")
            # Reject unknown keys — silent drops train LLMs that typos are acceptable
            for key in w:
                if key not in _VALID_WIDGET_KEYS:
                    raise ValueError(
                        f"Widget '{w['name']}' has unknown key '{key}'. "
                        f"Valid styling keys: {sorted(_STYLING_KEYS.keys())}. "
                        f"Use 'properties' for arbitrary widget properties."
                    )
            # Shapes the builder assumes; non-dict styling values would be dropped or crash
            if "children" in w and not isinstance(w["children"], list):
                raise ValueError(f"Widget '{w['name']}' children must be an array")
            if "properties" in w:
                _require_object(w["properties"], f"Widget '{w['name']}' properties")
            if "font" in w:
                _require_number_or_object(w["font"], f"Widget '{w['name']}' font")
            for key in ("brush", "alignment", "size"):
                if key in w:
                    _require_object(w[key], f"Widget '{w['name']}' {key}")
            if "padding" in w:
                _require_number_or_object(w["padding"], f"Widget '{w['name']}' padding")
            if "anchor" in w and (
                not isinstance(w["anchor"], str) or w["anchor"] not in _ANCHOR_PRESETS
            ):
                raise ValueError(
                    f"Widget '{w['name']}' anchor must be one of: "
                    f"{sorted(_ANCHOR_PRESETS)}"
                )
            if "visibility" in w and (
                not isinstance(w["visibility"], str)
                or w["visibility"] not in _VISIBILITY_VALUES
            ):
                raise ValueError(
                    f"Widget '{w['name']}' visibility must be one of: "
                    f"{sorted(_VISIBILITY_VALUES)}"
                )
            # Check for $steps[ in styling values
            for key, value in w.items():
                if key in _STRUCTURAL_KEYS:
                    continue
                if _contains_ref_syntax(value):
                    raise ValueError(
                        f"Widget '{w['name']}' key '{key}' contains '$steps[' "
                        f"which conflicts with batch $ref syntax"
                    )
            # Check properties dict too
            for key, value in w["properties"].items() if "properties" in w else ():
                if _contains_ref_syntax(value):
                    raise ValueError(
                        f"Widget '{w['name']}' property '{key}' contains '$steps[' "
                        f"which conflicts with batch $ref syntax"
                    )
            _validate_widgets_recursive(w.get("children", []), depth + 1)

    _validate_widgets_recursive(widgets)

    # Widget name uniqueness (recursive)
    all_names = _collect_widget_names(widgets)
    if len(all_names) != len(set(all_names)):
        raise ValueError("Duplicate widget names in spec")

    # Animation shape and name uniqueness
    animation_names = []
    for i, animation in enumerate(animations):
        if not isinstance(animation, dict):
            raise ValueError(f"Animation {i} must be an object")
        animation_name = animation.get("name")
        if not isinstance(animation_name, str) or not animation_name:
            raise ValueError(f"Animation {i} missing 'name'")
        if "length" in animation and (
            isinstance(animation["length"], bool)
            or not isinstance(animation["length"], (int, float))
        ):
            raise ValueError(f"Animation '{animation_name}' length must be a number")
        animation_names.append(animation_name)
    if len(animation_names) != len(set(animation_names)):
        raise ValueError("Duplicate animation names in spec")


def _planned_widget(name, path, widgets, animations):
    """Describe the asset, widget tree and animations a real widget_compose call would create."""
    directory = path.rstrip("/")
    return {
        "create": [f"{directory}/{name}"],
        "widgets": [
            {
                "class": widget["class"],
                "name": widget["name"],
                "parent": parent or None,
                "styling": {key: value for key, value in widget.items() if key in _STYLING_KEYS},
                "properties": widget.get("properties") or {},
            }
            for widget, parent in _flatten_widget_tree(widgets)
        ],
        "animations": [
            {
                "name": animation["name"],
                **({"length": animation["length"]} if "length" in animation else {}),
            }
            for animation in animations
        ],
    }


def _build_widget_batch_commands(
    name: str,
    path: str,
    widgets: list[dict],
    animations: list[dict],
) -> list[dict]:
    """Translate widget screen spec into batch commands."""
    path = path.rstrip("/")
    commands = []

    # Step 0: create Widget Blueprint
    commands.append({
        "command": "blueprint.create",
        "params": {"name": name, "path": path, "type": "Widget"},
    })

    # Flatten widget tree (depth-first, parent before children)
    flat_widgets = _flatten_widget_tree(widgets)

    # Add widget commands (all widgets before any styling)
    for widget, parent_name in flat_widgets:
        commands.append({
            "command": "umg.add_widget",
            "params": {
                "asset_path": "$steps[0].data.asset_path",
                "widget_class": widget["class"],
                "name": widget["name"],
                "parent_name": parent_name,
            },
        })

    # Styling commands (after all widgets exist)
    for widget, _parent in flat_widgets:
        widget_name = widget["name"]

        for key, value in widget.items():
            if key in _STRUCTURAL_KEYS:
                continue

            if key in _STYLING_KEYS:
                command_name = _STYLING_KEYS[key]
                params = {"asset_path": "$steps[0].data.asset_path", "widget_name": widget_name}

                if key == "text":
                    params["text"] = value
                elif key == "color":
                    params["color"] = value
                    params["target"] = "foreground"
                elif key == "font":
                    if isinstance(value, dict):
                        params.update(value)
                    else:
                        params["size"] = value
                elif key == "brush":
                    if isinstance(value, dict):
                        params.update(value)
                elif key == "padding":
                    # umg.set_padding declares a single `padding` object/number; flattening the
                    # dict into top-level edge keys would be silently dropped by the native handler.
                    params["padding"] = value
                elif key == "anchor":
                    params["preset"] = value
                elif key == "alignment":
                    if isinstance(value, dict):
                        params.update(value)
                elif key == "size":
                    if isinstance(value, dict):
                        params.update(value)
                elif key == "visibility":
                    params["visibility"] = value

                commands.append({"command": command_name, "params": params})

        # Generic properties
        for prop_path, prop_value in (widget.get("properties") or {}).items():
            commands.append({
                "command": "umg.set_property",
                "params": {
                    "asset_path": "$steps[0].data.asset_path",
                    "widget_name": widget_name,
                    "property_path": prop_path,
                    "value": prop_value,
                },
            })

    # Animation commands
    for anim in animations:
        anim_params = {
            "asset_path": "$steps[0].data.asset_path",
            "animation_name": anim["name"],
        }
        if "length" in anim:
            anim_params["length"] = anim["length"]
        commands.append({"command": "umg.create_animation", "params": anim_params})

    return commands


def register_umg_composite_tools(mcp, connection: UEConnection):
    """Register UMG widget composite MCP tools."""

    @mcp.tool()
    def create_widget_screen(
        name: str,
        path: str,
        widgets: list[dict],
        animations: list[dict] = None,
        dry_run: bool = False,
    ) -> str:
        """Create a Widget Blueprint screen with full widget hierarchy and styling in a single operation.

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
            )
        """
        animations = animations or []

        # 1. Validate spec
        try:
            _validate_widget_spec(name, path, widgets, animations)
        except ValueError as e:
            message = f"Invalid spec: {e}"
            if dry_run:
                return json.dumps(static_dry_run_failure(message))
            return json.dumps(canonical_failure("INVALID_FIELD", message))

        # 2. Build batch commands
        commands = _build_widget_batch_commands(name, path, widgets, animations)
        total_steps = len(commands)
        if dry_run:
            planned = _planned_widget(name, path, widgets, animations)
            return json.dumps(static_dry_run_payload(planned, total_steps), indent=2)

        # 3. Send batch
        label = f'Cortex: Compose Widget "{name}"'
        timeout = max(60, len(commands) * 2)
        try:
            batch_result = connection.send_command("batch", {
                "stop_on_error": True,
                "label": label,
                "commands": commands,
            }, timeout=timeout)
        except (ConnectionError, TimeoutError, OSError) as e:
            return json.dumps(canonical_failure(CONNECTION_ERROR_CODE, str(e)))

        batch_data = batch_result.get("data", {})
        results = batch_data.get("results", [])

        # 4. Check for failures
        asset_path = None
        failed_step = None
        completed_count = 0

        for entry in results:
            if entry.get("success"):
                completed_count += 1
                if entry.get("index") == 0 and "data" in entry:
                    asset_path = entry["data"].get("asset_path")
            else:
                failed_step = entry
                break

        # 5. Handle failure
        if failed_step is not None:
            recovery_action = None
            if asset_path:
                try:
                    connection.send_command("blueprint.delete", {"asset_path": asset_path, "force": True})
                    recovery_action = {"action": "deleted_partial", "path": asset_path}
                except Exception as e:
                    recovery_action = {
                        "action": "cleanup_failed",
                        "path": asset_path,
                        "error": str(e),
                        "user_action_required": f"Manually delete partial asset at {asset_path}",
                    }

            summary = (
                f"Step {failed_step['index']} of {total_steps} failed: "
                f"{failed_step.get('command', '?')} - "
                f"{failed_step.get('error_message', 'Unknown error')}"
            )
            response = canonical_failure(
                failed_step_code(failed_step),
                summary,
                {
                    "summary": summary,
                    "asset_path": asset_path,
                    "completed_steps": completed_count,
                    "failed_step": {
                        "index": failed_step["index"],
                        "command": failed_step.get("command", ""),
                        "error": failed_step.get("error_message", ""),
                    },
                    "total_steps": total_steps,
                },
            )
            if recovery_action:
                response["recovery_action"] = recovery_action
            return json.dumps(response, indent=2)

        # 6. Success — post-batch
        warnings = batch_step_warnings(results)
        if asset_path:
            try:
                connection.send_command("blueprint.compile", {"asset_path": asset_path})
            except (RuntimeError, ConnectionError, TimeoutError, OSError) as e:
                # Compile failure is a hard error — save the uncompiled asset so the
                # user can open it in the editor and diagnose the widget tree errors.
                try:
                    connection.send_command("blueprint.save", {"asset_path": asset_path})
                except Exception:
                    pass
                code = e.code if isinstance(e, UECommandError) and e.code else "INVALID_OPERATION"
                return json.dumps(canonical_failure(
                    code,
                    f"Widget Blueprint compilation failed: {e}",
                    {
                        "asset_path": asset_path,
                        "suggestion": "Asset was created but has compile errors. "
                                      "Open in Unreal Editor to inspect the widget tree, "
                                      "then fix the spec and recreate.",
                    },
                ), indent=2)

            try:
                connection.send_command("blueprint.save", {"asset_path": asset_path})
            except Exception as e:
                logger.warning(f"save failed for {asset_path}: {e}", exc_info=True)
                warnings.append({"step": "save", "error": str(e)})

        widget_count = sum(1 for c in commands if c["command"] == "umg.add_widget")
        styling_count = sum(1 for c in commands if c["command"].startswith("umg.set_"))
        anim_count = sum(1 for c in commands if c["command"] == "umg.create_animation")
        prop_count = sum(1 for c in commands if c["command"] == "umg.set_property")

        response = {
            "success": True,
            "asset_path": asset_path,
            "total_steps": total_steps,
            "widget_count": widget_count,
            "styling_count": styling_count,
            "property_count": prop_count,
            "animation_count": anim_count,
            "total_timing_ms": batch_data.get("total_timing_ms", 0),
            "undo": undo_contract(
                label,
                asset_creation_covered=False,
                note=(
                    "One undo reverts this call's widget tree and styling edits. The Widget "
                    "Blueprint asset itself is not removed by undo (asset creation is not "
                    "transactional); assets already saved to disk are not rolled back."
                ),
            ),
        }

        try:
            tree_data = connection.send_command(
                "umg.get_tree",
                {"asset_path": asset_path},
                timeout=VERIFICATION_TIMEOUT,
            )
            tree_result = tree_data.get("data", tree_data)
            verification_result = verify_umg({"widgets": widgets}, {"tree": tree_result.get("root", {})})
            response["verification"] = verification_result.to_dict()
            if verification_result.verified is False:
                failed_count = sum(1 for check in verification_result.checks.values() if not check.passed)
                response["warning"] = (
                    f"Verification failed: {failed_count} of {len(verification_result.checks)} "
                    "checks did not pass"
                )
        except Exception as exc:
            logger.warning("UMG verification readback failed: %s", exc, exc_info=True)
            response["verification"] = {
                "verified": None,
                "error_code": "READBACK_FAILED",
                "error": f"Verification readback failed: {exc}",
            }

        if warnings:
            response["warnings"] = warnings

        return json.dumps(response, indent=2)
