#include "CortexUMGCommandHandler.h"
#include "CortexCommandRouter.h"
#include "Operations/CortexUMGWidgetTreeOps.h"
#include "Operations/CortexUMGWidgetPropertyOps.h"
#include "Operations/CortexUMGWidgetAnimationOps.h"
#include "Operations/CortexUMGAnimationAuthoringOps.h"
#include "Operations/CortexUMGPropertyBindingOps.h"
#include "Operations/CortexUMGNativeBindingOps.h"
#include "Operations/CortexUMGEmbeddedValueOps.h"
#include "Operations/CortexUMGCommonUIOps.h"
#include "Operations/CortexUMGLiveWidgetOps.h"
#include "CortexAssetMutationGuard.h"
#include "Engine/Blueprint.h"

namespace
{
/** Declared before Execute; defined with GetSupportedCommands at the end of this file. */
const TArray<FCortexCommandInfo>& UMGCommandInfos();

bool RejectBlockedUMGMutation(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
{
    FString AssetPath;
    if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath)) return false;
    FString Reason;
    if (FCortexAssetMutationGuard::IsPathBlocked(AssetPath, Reason))
    {
        OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
            FString::Printf(TEXT("Asset is blocked after failed recovery: %s"), *Reason));
        return true;
    }
    return false;
}
}

FCortexCommandResult FCortexUMGCommandHandler::Execute(
    const FString& Command,
    const TSharedPtr<FJsonObject>& Params,
    FDeferredResponseCallback DeferredCallback)
{
    // This setter validates native name bounds before resolving its own mutation guard.
    if (Command == TEXT("set_property_binding"))
    {
        return FCortexUMGPropertyBindingOps::SetPropertyBinding(Params);
    }

    const bool bReadOnly = Command == TEXT("get_tree") || Command == TEXT("get_widget")
        || Command == TEXT("list_widget_classes") || Command == TEXT("get_property")
        || Command == TEXT("get_schema") || Command == TEXT("list_animations")
        || Command == TEXT("get_animation") || Command == TEXT("list_animation_bindings")
        || Command == TEXT("check_native_bindings") || Command == TEXT("get_embedded_widget_values")
        || Command == TEXT("get_embedded_widget_diff") || Command == TEXT("get_commonui_info")
        || Command == TEXT("get_live_widgets") || Command == TEXT("snapshot_live_widgets")
        || Command == TEXT("diff_live_widgets") || Command == TEXT("get_live_tree")
        || Command == TEXT("find_live") || Command == TEXT("record_live_widgets");
    if (!bReadOnly)
    {
        FCortexCommandResult GuardError;
        if (RejectBlockedUMGMutation(Params, GuardError)) return GuardError;
    }
    if (Command == TEXT("add_widget"))
    {
        return FCortexUMGWidgetTreeOps::AddWidget(Params);
    }
    if (Command == TEXT("rename_widget"))
    {
        return FCortexUMGWidgetTreeOps::RenameWidget(Params);
    }
    if (Command == TEXT("remove_widget"))
    {
        return FCortexUMGWidgetTreeOps::RemoveWidget(Params);
    }
    if (Command == TEXT("replace_widget"))
    {
        return FCortexUMGWidgetTreeOps::ReplaceWidget(Params);
    }
    if (Command == TEXT("reparent"))
    {
        return FCortexUMGWidgetTreeOps::Reparent(Params);
    }
    if (Command == TEXT("get_tree"))
    {
        return FCortexUMGWidgetTreeOps::GetTree(Params);
    }
    if (Command == TEXT("get_widget"))
    {
        return FCortexUMGWidgetTreeOps::GetWidget(Params);
    }
    if (Command == TEXT("set_widget_variable"))
    {
        return FCortexUMGWidgetTreeOps::SetWidgetVariable(Params);
    }
    if (Command == TEXT("list_widget_classes"))
    {
        return FCortexUMGWidgetTreeOps::ListWidgetClasses(Params);
    }
    if (Command == TEXT("duplicate_widget"))
    {
        return FCortexUMGWidgetTreeOps::DuplicateWidget(Params);
    }

    if (Command == TEXT("set_color"))
    {
        return FCortexUMGWidgetPropertyOps::SetColor(Params);
    }
    if (Command == TEXT("set_text"))
    {
        return FCortexUMGWidgetPropertyOps::SetText(Params);
    }
    if (Command == TEXT("set_font"))
    {
        return FCortexUMGWidgetPropertyOps::SetFont(Params);
    }
    if (Command == TEXT("set_brush"))
    {
        return FCortexUMGWidgetPropertyOps::SetBrush(Params);
    }
    if (Command == TEXT("set_padding"))
    {
        return FCortexUMGWidgetPropertyOps::SetPadding(Params);
    }
    if (Command == TEXT("set_anchor"))
    {
        return FCortexUMGWidgetPropertyOps::SetAnchor(Params);
    }
    if (Command == TEXT("set_alignment"))
    {
        return FCortexUMGWidgetPropertyOps::SetAlignment(Params);
    }
    if (Command == TEXT("set_size"))
    {
        return FCortexUMGWidgetPropertyOps::SetSize(Params);
    }
    if (Command == TEXT("set_visibility"))
    {
        return FCortexUMGWidgetPropertyOps::SetVisibility(Params);
    }
    if (Command == TEXT("set_property"))
    {
        return FCortexUMGWidgetPropertyOps::SetProperty(Params);
    }
    if (Command == TEXT("get_property"))
    {
        return FCortexUMGWidgetPropertyOps::GetProperty(Params);
    }
    if (Command == TEXT("get_schema"))
    {
        return FCortexUMGWidgetPropertyOps::GetSchema(Params);
    }
    if (Command == TEXT("create_animation"))
    {
        return FCortexUMGWidgetAnimationOps::CreateAnimation(Params);
    }
    if (Command == TEXT("list_animations"))
    {
        return FCortexUMGWidgetAnimationOps::ListAnimations(Params);
    }
    if (Command == TEXT("remove_animation"))
    {
        return FCortexUMGWidgetAnimationOps::RemoveAnimation(Params);
    }
    if (Command == TEXT("list_animation_bindings"))
    {
        return FCortexUMGWidgetAnimationOps::ListAnimationBindings(Params);
    }
    if (Command == TEXT("remove_animation_binding"))
    {
        return FCortexUMGWidgetAnimationOps::RemoveAnimationBinding(Params);
    }
    if (Command == TEXT("ensure_animation_binding"))
    {
        return FCortexUMGAnimationAuthoringOps::EnsureAnimationBinding(Params);
    }
    if (Command == TEXT("check_native_bindings"))
    {
        return FCortexUMGNativeBindingOps::CheckNativeBindings(Params);
    }
    if (Command == TEXT("get_embedded_widget_values"))
    {
        return FCortexUMGEmbeddedValueOps::GetEmbeddedWidgetValues(Params);
    }
    if (Command == TEXT("get_embedded_widget_diff"))
    {
        return FCortexUMGEmbeddedValueOps::GetEmbeddedWidgetDiff(Params);
    }
    if (Command == TEXT("get_commonui_info"))
    {
        return FCortexUMGCommonUIOps::GetCommonUIInfo(Params);
    }
    if (Command == TEXT("get_live_widgets"))
    {
        return FCortexUMGLiveWidgetOps::GetLiveWidgets(Params, MoveTemp(DeferredCallback));
    }
    if (Command == TEXT("snapshot_live_widgets"))
    {
        return FCortexUMGLiveWidgetOps::SnapshotLiveWidgets(Params, MoveTemp(DeferredCallback));
    }
    if (Command == TEXT("diff_live_widgets"))
    {
        return FCortexUMGLiveWidgetOps::DiffLiveWidgets(Params);
    }
    if (Command == TEXT("record_live_widgets"))
    {
        return FCortexUMGLiveWidgetOps::RecordLiveWidgets(Params, MoveTemp(DeferredCallback));
    }
    if (Command == TEXT("get_live_tree"))
    {
        return FCortexUMGLiveWidgetOps::GetLiveTree(Params);
    }
    if (Command == TEXT("find_live"))
    {
        return FCortexUMGLiveWidgetOps::FindLive(Params);
    }
    if (Command == TEXT("act"))
    {
        return FCortexUMGLiveWidgetOps::Act(Params, MoveTemp(DeferredCallback));
    }
    if (Command == TEXT("set_animation_property_track"))
    {
        return FCortexUMGAnimationAuthoringOps::SetAnimationPropertyTrack(Params);
    }

    return FCortexCommandRouter::Error(
        CortexErrorCodes::UnknownCommand,
        FString::Printf(TEXT("Unknown umg command: %s"), *Command)
    );
}

namespace
{
/**
 * Single source of truth for this domain's command contracts: capability publication and the
 * declared-contract validation both read the same table.
 */
const TArray<FCortexCommandInfo>& UMGCommandInfos()
{
    static const TArray<FCortexCommandInfo> Infos = {
        FCortexCommandInfo{ TEXT("add_widget"), TEXT("Add a widget to the tree; slot applies the parent slot's editable properties in the same call") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_class"), TEXT("string"), TEXT("Widget class to create"))
            .Required(TEXT("name"), TEXT("string"), TEXT("Widget name"))
            .Optional(TEXT("parent_name"), TEXT("string"), TEXT("Parent widget name (alias: parent)"))
            .Optional(TEXT("parent"), TEXT("string"), TEXT("Alias for parent_name"))
            .Optional(TEXT("slot_index"), TEXT("number"), TEXT("Insertion index within the parent"))
            .Optional(TEXT("slot"), TEXT("object"), TEXT("Slot layout properties validated before construction and applied after insertion, keyed by the parent slot's editable UPROPERTY names (Padding, HorizontalAlignment, VerticalAlignment, Size, LayoutData, ZOrder, bAutoSize, ...); enum strings accept Fill or HAlign_Fill")),
        FCortexCommandInfo{ TEXT("remove_widget"), TEXT("Remove a widget and subtree; reports parent, slot_index, slot summary and the slot_properties map add_widget.slot accepts") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to remove")),
        FCortexCommandInfo{ TEXT("replace_widget"), TEXT("Replace one leaf widget in place; the old name and the existing panel slot (index and every layout property) are preserved; rename afterwards with rename_widget") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Existing leaf widget to replace"))
            .Required(TEXT("widget_class"), TEXT("string"), TEXT("Replacement widget class"))
            .Optional(TEXT("keep_variable"), TEXT("boolean"), TEXT("Set the replacement's variable flag; defaults to the old widget's value")),
        FCortexCommandInfo{ TEXT("reparent"), TEXT("Move widget to different parent") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to move"))
            .Required(TEXT("new_parent"), TEXT("string"), TEXT("Destination parent widget"))
            .Optional(TEXT("slot_index"), TEXT("number"), TEXT("Insertion index within the new parent")),
        FCortexCommandInfo{ TEXT("get_tree"), TEXT("Get widget hierarchy (bounded depth/max_nodes, names_only projection), including compact non_default_properties (such as SizeBox overrides and TextBlock wrapping) when non-empty; pass out_path to write the complete tree to a file and get a summary instead of an inline response") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Optional(TEXT("include_property_bindings"), TEXT("boolean"), TEXT("Read complete serialized Designer bindings including orphan targets and guard fingerprint"))
            .Optional(TEXT("depth"), TEXT("number"), TEXT("Deepest retained level; root is 0. Omitted keeps full depth"))
            .Optional(TEXT("max_depth"), TEXT("number"), TEXT("Alias for depth; used only when depth is absent"))
            .Optional(TEXT("max_nodes"), TEXT("number"), TEXT("Maximum emitted widgets, root included; integer >= 1"))
            .Optional(TEXT("names_only"), TEXT("boolean"), TEXT("Keep hierarchy/name/child counts and drop class identity"))
            .Optional(TEXT("out_path"), TEXT("string"), TEXT("Write the complete tree JSON to this file (under Project Saved, Content or Config) and return only asset_path, out_path, total_widgets, returned_widgets, tree_complete and bytes; the inline response is refused at 40000 characters when it is not given")),
        FCortexCommandInfo{ TEXT("get_widget"), TEXT("Get single widget details including non_default_properties (such as SizeBox overrides and TextBlock wrapping)") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to inspect"))
            .Optional(TEXT("include_property_bindings"), TEXT("boolean"), TEXT("Read serialized Designer bindings for this widget with whole-asset guard fingerprint")),
        FCortexCommandInfo{ TEXT("set_property_binding"), TEXT("Create/replace a Designer attribute binding, or clear with explicit null; no compile or save") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Exact Designer widget name"))
            .Required(TEXT("property_name"), TEXT("string"), TEXT("Bindable attribute property"))
            .Required(TEXT("binding"), TEXT("any"), TEXT("Required object {kind:property,source_path:[names]} or {kind:function,function_name:name}; explicit null clears. Empty/omitted refuses."))
            .Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Complete serialized binding fingerprint from opted-in get_tree/get_widget")),
        FCortexCommandInfo{ TEXT("rename_widget"), TEXT("Guarded Unreal widget rename with structural/skeleton refresh; no explicit full compile or save. The engine rename also resets the widget's Designer display label to the new name; the response reports display_label_before, display_label_after and display_label_changed (a dry run reports the predicted label)") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Exact current widget name"))
            .Required(TEXT("new_name"), TEXT("string"), TEXT("Literal identifier; no silent sanitizing or case-only rename"))
            .Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Complete current UMG tree fingerprint, including compiled_signature_crc"))
            .Optional(TEXT("scope"), TEXT("string"), TEXT("asset (default, single-asset contract) or dependents (also renames the member references in child and referencing Blueprints, loading unloaded ones)"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("scope=dependents only; defaults to true and returns the plan (assets with role, fingerprint and references, plus conflicts) without mutating"))
            .Optional(TEXT("expected_dependent_fingerprints"), TEXT("object"), TEXT("scope=dependents apply: object keyed by asset_path whose key set equals the plan's modified dependents exactly, each value that dependent's plan fingerprint")),
        FCortexCommandInfo{ TEXT("set_widget_variable"), TEXT("Set whether a designer widget becomes a Blueprint variable") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to modify"))
            .Required(TEXT("is_variable"), TEXT("boolean"), TEXT("True makes the widget referenceable from graphs"))
            .Optional(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Optional stale-write guard")),
        FCortexCommandInfo{ TEXT("list_widget_classes"), TEXT("List available widget classes") }
            .Optional(TEXT("category"), TEXT("string"), TEXT("Widget class category filter")),
        FCortexCommandInfo{ TEXT("duplicate_widget"), TEXT("Duplicate widget and subtree") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to duplicate"))
            .Optional(TEXT("new_name"), TEXT("string"), TEXT("Explicit new widget name"))
            .Optional(TEXT("name_prefix"), TEXT("string"), TEXT("Prefix for generated duplicate names")),
        FCortexCommandInfo{ TEXT("set_color"), TEXT("Set foreground or background color") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to modify"))
            .Required(TEXT("color"), TEXT("object"), TEXT("Color payload"))
            .Optional(TEXT("target"), TEXT("string"), TEXT("Color target to update")),
        FCortexCommandInfo{ TEXT("set_text"), TEXT("Set text content") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to modify"))
            .Required(TEXT("text"), TEXT("string"), TEXT("Text value"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("set_font"), TEXT("Set font family, size, typeface") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to modify"))
            .Optional(TEXT("size"), TEXT("number"), TEXT("Font size"))
            .Optional(TEXT("typeface"), TEXT("string"), TEXT("Typeface name"))
            .Optional(TEXT("letter_spacing"), TEXT("number"), TEXT("Letter spacing"))
            .Optional(TEXT("family"), TEXT("string"), TEXT("Font family asset"))
            .Optional(TEXT("outline_size"), TEXT("number"), TEXT("Outline size"))
            .Optional(TEXT("outline_color"), TEXT("string"), TEXT("Outline color"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("set_brush"), TEXT("Set brush appearance") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to modify"))
            .Optional(TEXT("target"), TEXT("string"), TEXT("Brush target"))
            .Optional(TEXT("color"), TEXT("string"), TEXT("Brush tint color string"))
            .Optional(TEXT("draw_as"), TEXT("string"), TEXT("Brush draw mode"))
            .Optional(TEXT("corner_radius"), TEXT("number"), TEXT("Uniform rounded box corner radius")),
        FCortexCommandInfo{ TEXT("set_padding"), TEXT("Set padding or margin") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to modify"))
            .Required(TEXT("padding"), TEXT("object"), TEXT("Padding values: {left, top, right, bottom} or a uniform number"))
            .Optional(TEXT("target"), TEXT("string"), TEXT("padding (default): a Border's own content padding, for other widgets the slot; slot: always the slot"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("set_anchor"), TEXT("Set anchor preset or custom") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to modify"))
            .Optional(TEXT("preset"), TEXT("string"), TEXT("Anchor preset name; required unless min/max/alignment/offset is given"))
            .Optional(TEXT("min"), TEXT("object"), TEXT("Custom anchor minimum {x, y}"))
            .Optional(TEXT("max"), TEXT("object"), TEXT("Custom anchor maximum {x, y}"))
            .Optional(TEXT("alignment"), TEXT("object"), TEXT("Slot alignment {x, y}"))
            .Optional(TEXT("offset"), TEXT("object"), TEXT("Slot offsets {left, top, right, bottom}"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("set_alignment"), TEXT("Set horizontal/vertical alignment") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to modify"))
            .Optional(TEXT("horizontal"), TEXT("string"), TEXT("Horizontal alignment"))
            .Optional(TEXT("vertical"), TEXT("string"), TEXT("Vertical alignment"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("set_size"), TEXT("Set desired size or fill rules") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to modify"))
            .Optional(TEXT("width"), TEXT("number"), TEXT("Desired width"))
            .Optional(TEXT("height"), TEXT("number"), TEXT("Desired height"))
            .Optional(TEXT("size_rule"), TEXT("string"), TEXT("Sizing rule"))
            .Optional(TEXT("fill_ratio"), TEXT("number"), TEXT("Fill ratio for fill rules"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("set_visibility"), TEXT("Set widget visibility state") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to modify"))
            .Required(TEXT("visibility"), TEXT("string"), TEXT("Visibility enum value")),
        FCortexCommandInfo{ TEXT("set_property"), TEXT("Set any property via reflection") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to modify"))
            .Required(TEXT("property_path"), TEXT("string"), TEXT("Property path"))
            .Required(TEXT("value"), TEXT("object"), TEXT("Property value"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_property"), TEXT("Read any property value") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to inspect"))
            .Required(TEXT("property_path"), TEXT("string"), TEXT("Property path"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_schema"), TEXT("Get all editable properties and types") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Widget to inspect"))
            .Optional(TEXT("category"), TEXT("string"), TEXT("Property category filter")),
        FCortexCommandInfo{ TEXT("create_animation"), TEXT("Create a new UWidgetAnimation") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("animation_name"), TEXT("string"), TEXT("Animation name"))
            .Required(TEXT("length"), TEXT("number"), TEXT("Animation length in seconds")),
        FCortexCommandInfo{ TEXT("list_animations"), TEXT("List all animations") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path")),
        FCortexCommandInfo{ TEXT("remove_animation"), TEXT("Remove an animation") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("animation_name"), TEXT("string"), TEXT("Animation to remove")),
        FCortexCommandInfo{ TEXT("list_animation_bindings"), TEXT("List canonical UMG animation bindings and correlated MovieScene data for one animation, plus its master (unbound) tracks such as event tracks in master_tracks, or a compact index of every animation when animation_name is omitted") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Optional(TEXT("animation_name"), TEXT("string"), TEXT("Animation name; omit for the all-animations index (animation_count, animations with binding counts and widget names, pagination)"))
            .Optional(TEXT("offset"), TEXT("number"), TEXT("0-based pagination offset"))
            .Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum bindings to return (1-200, default: 50)"))
            .Optional(TEXT("include_track_content"), TEXT("boolean"), TEXT("Include detailed per-track property/section/channel content, and for master event tracks each key's time and bound endpoint (default: false)"))
            .Optional(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Optional content guard fingerprint")),
        FCortexCommandInfo{ TEXT("remove_animation_binding"), TEXT("Remove a single UMG animation binding record with optimistic locking and preview") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("animation_name"), TEXT("string"), TEXT("Animation name"))
            .Required(TEXT("selector"), TEXT("object"), TEXT("Exact binding selector"))
            .Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Content guard fingerprint from prior read"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("If true, previews changes without mutating (default: true)"))
            .Optional(TEXT("save"), TEXT("boolean"), TEXT("If true, persists package to disk after mutation (default: false)")),
        FCortexCommandInfo{ TEXT("ensure_animation_binding"), TEXT("Create or resolve an ordinary Designer-widget animation binding") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("animation_name"), TEXT("string"), TEXT("Animation name"))
            .Required(TEXT("widget_name"), TEXT("string"), TEXT("Exact case-sensitive Designer widget name"))
            .Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Content guard fingerprint from prior read"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("If true, previews changes without mutating (default: true)")),
        FCortexCommandInfo{ TEXT("set_animation_property_track"), TEXT("Create, replace or clear one float/linear-color/Slate-color property track on an existing binding") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Required(TEXT("animation_name"), TEXT("string"), TEXT("Animation name"))
            .Required(TEXT("selector"), TEXT("object"), TEXT("Exact binding selector"))
            .Required(TEXT("property_path"), TEXT("string"), TEXT("Exact reflected property path"))
            .Required(TEXT("track"), TEXT("object"), TEXT("Track object with optional section completion_mode 'RestoreState' (default) or 'KeepState', or explicit null to clear the one property track"))
            .Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Content guard fingerprint from prior read"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("If true, previews changes without mutating (default: true)")),
        FCortexCommandInfo{ TEXT("check_native_bindings"), TEXT("Check BindWidget/BindWidgetAnim members of a native UserWidget base against a Widget Blueprint, including graph reads of members that are not Blueprint visible (read-only)") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Optional(TEXT("native_class"), TEXT("string"), TEXT("UserWidget class path or name to check against; defaults to the Blueprint's parent class"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_embedded_widget_values"), TEXT("Read per-instance values of embedded UserWidgets with is_override against the class default; lists every editable property declared below UserWidget, including defaults-only (EditDefaultsOnly/DisableEditOnInstance) properties, each with instance_editable (read-only)") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint asset path"))
            .Optional(TEXT("widget_name"), TEXT("string"), TEXT("Exact embedded widget name; omitted reads every embedded UserWidget"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_embedded_widget_diff"), TEXT("List, per embedded UserWidget template in an outer Widget Blueprint, the editable properties declared below UserWidget whose template value differs from the embedded class default, including defaults-only (EditDefaultsOnly/DisableEditOnInstance) properties: property, declared_in, type, instance_value, class_default_value, instance_editable (read-only)") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Outer Widget Blueprint asset path"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_commonui_info"), TEXT("Read CommonUI activatable settings, implemented overrides, button/text/border styles and style_assets of a Widget Blueprint, or the style kind and referenced styles of a CommonUI style Blueprint; commonui_available is false when the CommonUI plugin is not loaded (read-only)") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Widget Blueprint or CommonUI style Blueprint asset path"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_live_widgets"), TEXT("Read live UserWidget instances of a class in the PIE world (including widgets not in the viewport), ordered by creation counter: per instance index, name, class, in_viewport, visibility, geometry, transition_active, active_transitions, reflected properties declared below UserWidget (widget references and delegates excluded) and the named child widgets (geometry, class, visibility, is_enabled, render_opacity, text with text_source slate|property, bindings, style); when a style's brush_resource is a material instance, brush_parameters lists its overridden scalar (name: number) and vector (name: {r, g, b, a}) parameters; requested names that do not exist are listed in missing. geometry: slate_built, absolute_position and absolute_size in Slate screen space (the inject_mouse x/y space), local_size in Slate units, render_scale (accumulated render-transform scale), and viewport_position in PIE viewport pixels (the set_pie_cursor x/y space; null without a PIE scene viewport). Optional wait_for_transitions=true defers until CommonUI switcher/stack transitions finish. Requires PIE (read-only)") }
            .Required(TEXT("widget_class"), TEXT("string"), TEXT("Widget Blueprint asset path, generated class path or native class name"))
            .Optional(TEXT("widgets"), TEXT("array"), TEXT("Child widget names to read (non-empty); omitted reads every named widget in the instance tree"))
            .Optional(TEXT("include_properties"), TEXT("boolean"), TEXT("Include reflected instance properties (default: true)"))
            .Optional(TEXT("max_instances"), TEXT("number"), TEXT("Maximum instances returned, integer 1-100 (default: 10); truncated reports the cut"))
            .Optional(TEXT("wait_for_transitions"), TEXT("boolean"), TEXT("Wait for active CommonUI switcher/stack transitions to complete before reading (default: false)"))
            .Optional(TEXT("transition_timeout"), TEXT("number"), TEXT("Maximum seconds to wait when wait_for_transitions=true, (0, 30] (default: 5)"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("snapshot_live_widgets"), TEXT("Write the get_live_widgets readback (geometry, render_scale, and transition_active included) to Saved/Cortex/WidgetSnapshots/<label>.json (format_version 2, capture selectors, captured_at, truncated, transition_active, instances); an existing label is overwritten. Optional wait_for_transitions=true defers until CommonUI transitions finish. Requires PIE (read-only: no asset is modified)") }
            .Required(TEXT("label"), TEXT("string"), TEXT("Snapshot label, [A-Za-z0-9_.-]{1,64}"))
            .Required(TEXT("widget_class"), TEXT("string"), TEXT("Widget Blueprint asset path, generated class path or native class name"))
            .Optional(TEXT("widgets"), TEXT("array"), TEXT("Child widget names to read (non-empty); omitted reads every named widget in the instance tree"))
            .Optional(TEXT("include_properties"), TEXT("boolean"), TEXT("Include reflected instance properties (default: true)"))
            .Optional(TEXT("max_instances"), TEXT("number"), TEXT("Maximum instances captured, integer 1-100 (default: 10)"))
            .Optional(TEXT("wait_for_transitions"), TEXT("boolean"), TEXT("Wait for active CommonUI switcher/stack transitions to complete before capturing (default: false)"))
            .Optional(TEXT("transition_timeout"), TEXT("number"), TEXT("Maximum seconds to wait when wait_for_transitions=true, (0, 30] (default: 5)"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("diff_live_widgets"), TEXT("Compare the live PIE widgets with a stored snapshot, re-reading with the snapshot's own selectors. Instances pair by order; extra instances are reported in added_instances/removed_instances and count as differing; complete/identical are false when either readback was truncated; differences are capped at 200. Requires PIE (read-only)") }
            .Required(TEXT("label"), TEXT("string"), TEXT("Label of the stored snapshot"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("record_live_widgets"), TEXT("Record how live PIE widgets change over time without per-frame client round trips: takes the get_live_widgets readback once as the baseline, then every frame for `duration` seconds (or until the `until` leaf equals its value) and answers once with stopped_by (duration, condition, max_transitions or pie_ended), elapsed_seconds, sample_count, initial (flattened path -> value, e.g. \"[0].widgets.Title.text\": instance index, then the readback fields) and transitions in time order: time (real seconds since start), world_time (PIE seconds since start), frame (frames since start), path, from (absent when the leaf appeared), to (absent when it vanished). Instances pair by order. Use `paths` to keep only leaves under the given prefixes (geometry otherwise changes often). Deferred answer: not allowed in core.batch. Requires PIE (read-only: no asset is modified)") }
            .Required(TEXT("widget_class"), TEXT("string"), TEXT("Widget Blueprint asset path, generated class path or native class name"))
            .Required(TEXT("duration"), TEXT("number"), TEXT("Recording window in seconds, > 0 and <= 60"))
            .Optional(TEXT("widgets"), TEXT("array"), TEXT("Child widget names to read (non-empty); omitted reads every named widget in the instance tree"))
            .Optional(TEXT("include_properties"), TEXT("boolean"), TEXT("Include reflected instance properties (default: true)"))
            .Optional(TEXT("max_instances"), TEXT("number"), TEXT("Maximum instances sampled, integer 1-100 (default: 10)"))
            .Optional(TEXT("paths"), TEXT("array"), TEXT("Flattened path prefixes to record, e.g. [\"[0].widgets.Title.text\"]; omitted records every leaf"))
            .Optional(TEXT("until"), TEXT("object"), TEXT("Stop early when a leaf equals a value: {path, value}; the sample that met it is included"))
            .Optional(TEXT("max_transitions"), TEXT("number"), TEXT("Integer 1-20000 (default 2000); reaching it stops the recording with truncated=true"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_live_tree"), TEXT("Read the live PIE screen tree rooted at viewport-managed UUserWidgets: per node name, class, visibility, effective enabled (a disabled ancestor disables the subtree), focusable, focused, ref, geometry (slate_built, absolute_position/absolute_size in Slate screen space, viewport_position in PIE viewport pixels), text for TextBlock/RichTextBlock/EditableText/EditableTextBox, root z_order/layer, child_count (direct children only)/children and incomplete; depth and max_nodes bound the traversal (root is level 0; omitted max_nodes uses the 5000-node safety cap), include_hidden keeps Collapsed/Hidden widgets and subtrees (default false), player selects the PIE local player (default 0). actor (and component) reads the screen of a WidgetComponent instead, without refs: click it with qa.interact_widget. tree_complete is false with reasons when a bound cut the tree. The 40k MCP response budget cannot carry a full real screen; pass out_path to write the complete tree to a JSON file and receive a summary (out_path, bytes) instead. compact=true instead returns screens, each a flat list of what a person can read or act on (controls, and widgets with text) with ref, name, class, text, enabled only when false and focused only when true; it skips collapsed, hidden, zero-opacity and inactive switcher content, includes displayed list and dynamic box entries (without refs), and reports widget_count and truncated. Refs are stable until the widget is destroyed; an expired ref returns WIDGET_REF_STALE. Requires PIE (read-only)") }
            .Optional(TEXT("player"), TEXT("number"), TEXT("PIE local player index 0-255 (default 0)"))
            .Optional(TEXT("compact"), TEXT("boolean"), TEXT("Flat list of readable and operable widgets (default false); takes max_nodes, not depth, include_hidden or out_path"))
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Read a WidgetComponent's screen on this PIE actor (label, name or path) instead of the viewport"))
            .Optional(TEXT("component"), TEXT("string"), TEXT("WidgetComponent name; needed when the actor has several"))
            .Optional(TEXT("include_hidden"), TEXT("boolean"), TEXT("Include Collapsed/Hidden widgets and subtrees (default false)"))
            .Optional(TEXT("depth"), TEXT("number"), TEXT("Deepest retained level; root is 0; integer 0-64; omitted is unlimited"))
            .Optional(TEXT("max_nodes"), TEXT("number"), TEXT("Maximum emitted widgets, root included; integer 1-5000 (default 5000, or 100 with compact)"))
            .Optional(TEXT("out_path"), TEXT("string"), TEXT("Write the complete tree to this JSON path and return a summary without the inline roots; the native 5000-node safety cap still applies"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("find_live"), TEXT("Find live PIE widgets by name/class/text/visible_only and read their stable refs and geometry. Matches are returned in tree order (roots by effective viewport layer, then depth-first) with ref, name, class, path (root-to-node names), visibility, effective enabled, focused, geometry and text when the widget has one. Only viewport widgets are searched; actor (and component) searches the screen of a WidgetComponent instead, without refs: click it with qa.interact_widget. count is the returned match count, total is every match, truncated reports the limit cut. visible_only tests effective visibility (a Collapsed/Hidden ancestor or a widget switcher page that is not shown excludes the subtree). A class filter accepts a Widget Blueprint asset path, generated class path or native class name and matches subclasses; a filter that resolves to nothing is INVALID_FIELD. Requires PIE (read-only)") }
            .Optional(TEXT("player"), TEXT("number"), TEXT("PIE local player index 0-255 (default 0)"))
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Search a WidgetComponent's screen on this PIE actor (label, name or path) instead of the viewport"))
            .Optional(TEXT("component"), TEXT("string"), TEXT("WidgetComponent name; needed when the actor has several"))
            .Optional(TEXT("name"), TEXT("string"), TEXT("Case-insensitive exact UObject name"))
            .Optional(TEXT("class"), TEXT("string"), TEXT("Widget Blueprint asset path, generated class path or native class name; subclasses match"))
            .Optional(TEXT("text"), TEXT("string"), TEXT("Case-insensitive substring of the widget's rendered text"))
            .Optional(TEXT("visible_only"), TEXT("boolean"), TEXT("Keep only effectively rendered widgets; a Collapsed/Hidden ancestor or an inactive switcher page excludes the subtree (default false)"))
            .Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum matches returned; integer 1-200 (default 100); total and truncated describe the rest"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("act"), TEXT("Hit-tested input on a live PIE widget ref. Before sending, the widget must be built, effectively visible and enabled (Collapsed/Hidden or disabled ancestors refuse the subtree), non-zero sized, inside the PIE viewport and unoccluded on the PIE window's hit-test path; otherwise the result is success with refused=true, refused_reason (hidden, not_built, not_hit_test_visible, disabled, zero_size, offscreen, not_in_viewport, occluded, not_focusable, focus_failed, not_text_entry, text_not_consumed), refused_detail and refused_by naming the hidden/disabled ancestor or the occluding widget. Actions: click, double_click, right_click (press now, release on the next tick, deferred answer; not allowed in core.batch_query; a second overlapping pointer act is INVALID_OPERATION until the first releases), type (UEditableText/UEditableTextBox only; text required; reports text_applied/text_total), scroll (amount), focus, release_held. dry_run performs the same resolution, hit test and type/focusability validation without sending; release_held with dry_run reports held_count and releases nothing. handler names the deepest UWidget on the hit path; handled is Slate's aggregate reply. hit_path is omitted by default; include_hit_path=true returns the complete Slate hit path (window root to leaf) whenever the hit test ran. A stale or unknown ref returns WIDGET_REF_STALE. Requires PIE") }
            .Required(TEXT("action"), TEXT("string"), TEXT("click, double_click, right_click, type, scroll, focus, release_held"))
            .Optional(TEXT("ref"), TEXT("string"), TEXT("Live ref from get_live_tree/find_live; required for every action except release_held"))
            .Optional(TEXT("text"), TEXT("string"), TEXT("Text to type; required non-empty for type, forbidden for other actions"))
            .Optional(TEXT("amount"), TEXT("number"), TEXT("Scroll wheel delta; finite non-zero; scroll only (default 1.0)"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Resolve and hit-test without sending input (default false)"))
            .Optional(TEXT("player"), TEXT("number"), TEXT("PIE local player index 0-255 (default 0)"))
            .Optional(TEXT("include_hit_path"), TEXT("boolean"), TEXT("Include the complete Slate hit path (hit_path, window root to leaf) when the hit test ran; omitted by default, ignored for release_held"))
            .Optional(TEXT("observe"), TEXT("object"), TEXT("After the command, settle and add changes to the reply: added, removed and changed viewport widgets, new errors and warnings. {} or {settle: seconds, default 0.3} or {wait: qa.wait_for params}"))
            .StrictParams(),
    };
    return Infos;
}
}

TArray<FCortexCommandInfo> FCortexUMGCommandHandler::GetSupportedCommands() const
{
    return UMGCommandInfos();
}
