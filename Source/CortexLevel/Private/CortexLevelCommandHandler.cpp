#include "CortexLevelCommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Operations/CortexLevelActorOps.h"
#include "Operations/CortexLevelComponentOps.h"
#include "Operations/CortexLevelDiscoveryOps.h"
#include "Operations/CortexLevelInstanceExportOps.h"
#include "Operations/CortexLevelOrganizationOps.h"
#include "Operations/CortexLevelQueryOps.h"
#include "Operations/CortexLevelLifecycleOps.h"
#include "Operations/CortexLevelStreamingOps.h"
#include "Operations/CortexLevelTransformOps.h"

FCortexCommandResult FCortexLevelCommandHandler::Execute(
    const FString& Command,
    const TSharedPtr<FJsonObject>& Params,
    FDeferredResponseCallback DeferredCallback)
{
    (void)DeferredCallback;

    if (Command == TEXT("spawn_actor"))
    {
        return FCortexLevelActorOps::SpawnActor(Params);
    }
    if (Command == TEXT("delete_actor"))
    {
        return FCortexLevelActorOps::DeleteActor(Params);
    }
    if (Command == TEXT("duplicate_actor"))
    {
        return FCortexLevelActorOps::DuplicateActor(Params);
    }
    if (Command == TEXT("rename_actor"))
    {
        return FCortexLevelActorOps::RenameActor(Params);
    }
    if (Command == TEXT("set_pie_view"))
    {
        return FCortexLevelActorOps::SetPIEView(Params);
    }
    if (Command == TEXT("get_actor"))
    {
        return FCortexLevelTransformOps::GetActor(Params);
    }
    if (Command == TEXT("set_transform"))
    {
        return FCortexLevelTransformOps::SetTransform(Params);
    }
    if (Command == TEXT("set_actor_property"))
    {
        return FCortexLevelTransformOps::SetActorProperty(Params);
    }
    if (Command == TEXT("get_actor_property"))
    {
        return FCortexLevelTransformOps::GetActorProperty(Params);
    }
    if (Command == TEXT("list_components"))
    {
        return FCortexLevelComponentOps::ListComponents(Params);
    }
    if (Command == TEXT("add_component"))
    {
        return FCortexLevelComponentOps::AddComponent(Params);
    }
    if (Command == TEXT("remove_component"))
    {
        return FCortexLevelComponentOps::RemoveComponent(Params);
    }
    if (Command == TEXT("get_component_property"))
    {
        return FCortexLevelComponentOps::GetComponentProperty(Params);
    }
    if (Command == TEXT("set_component_property"))
    {
        return FCortexLevelComponentOps::SetComponentProperty(Params);
    }
    if (Command == TEXT("list_actor_classes"))
    {
        return FCortexLevelDiscoveryOps::ListActorClasses(Params);
    }
    if (Command == TEXT("list_component_classes"))
    {
        return FCortexLevelDiscoveryOps::ListComponentClasses(Params);
    }
    if (Command == TEXT("describe_class"))
    {
        return FCortexLevelDiscoveryOps::DescribeClass(Params);
    }
    if (Command == TEXT("get_mesh_info"))
    {
        return FCortexLevelDiscoveryOps::GetMeshInfo(Params);
    }
    if (Command == TEXT("list_actors"))
    {
        return FCortexLevelQueryOps::ListActors(Params);
    }
    if (Command == TEXT("find_actors"))
    {
        return FCortexLevelQueryOps::FindActors(Params);
    }
    if (Command == TEXT("get_bounds"))
    {
        return FCortexLevelQueryOps::GetBounds(Params);
    }
    if (Command == TEXT("select_actors"))
    {
        return FCortexLevelQueryOps::SelectActors(Params);
    }
    if (Command == TEXT("get_selection"))
    {
        return FCortexLevelQueryOps::GetSelection(Params);
    }
    if (Command == TEXT("attach_actor"))
    {
        return FCortexLevelOrganizationOps::AttachActor(Params);
    }
    if (Command == TEXT("detach_actor"))
    {
        return FCortexLevelOrganizationOps::DetachActor(Params);
    }
    if (Command == TEXT("set_tags"))
    {
        return FCortexLevelOrganizationOps::SetTags(Params);
    }
    if (Command == TEXT("set_folder"))
    {
        return FCortexLevelOrganizationOps::SetFolder(Params);
    }
    if (Command == TEXT("group_actors"))
    {
        return FCortexLevelOrganizationOps::GroupActors(Params);
    }
    if (Command == TEXT("ungroup_actors"))
    {
        return FCortexLevelOrganizationOps::UngroupActors(Params);
    }
    if (Command == TEXT("get_info"))
    {
        return FCortexLevelStreamingOps::GetInfo(Params);
    }
    if (Command == TEXT("list_sublevels"))
    {
        return FCortexLevelStreamingOps::ListSublevels(Params);
    }
    if (Command == TEXT("load_sublevel"))
    {
        return FCortexLevelStreamingOps::LoadSublevel(Params);
    }
    if (Command == TEXT("unload_sublevel"))
    {
        return FCortexLevelStreamingOps::UnloadSublevel(Params);
    }
    if (Command == TEXT("set_sublevel_visibility"))
    {
        return FCortexLevelStreamingOps::SetSublevelVisibility(Params);
    }
    if (Command == TEXT("list_data_layers"))
    {
        return FCortexLevelStreamingOps::ListDataLayers(Params);
    }
    if (Command == TEXT("set_data_layer"))
    {
        return FCortexLevelStreamingOps::SetDataLayer(Params);
    }
    if (Command == TEXT("save_level"))
    {
        return FCortexLevelStreamingOps::SaveLevel(Params);
    }
    if (Command == TEXT("save_all"))
    {
        return FCortexLevelStreamingOps::SaveAll(Params);
    }
    if (Command == TEXT("list_templates"))
    {
        return FCortexLevelLifecycleOps::ListTemplates(Params);
    }
    if (Command == TEXT("create_level"))
    {
        return FCortexLevelLifecycleOps::CreateLevel(Params);
    }
    if (Command == TEXT("open_level"))
    {
        return FCortexLevelLifecycleOps::OpenLevel(Params);
    }
    if (Command == TEXT("duplicate_level"))
    {
        return FCortexLevelLifecycleOps::DuplicateLevel(Params);
    }
    if (Command == TEXT("rename_level"))
    {
        return FCortexLevelLifecycleOps::RenameLevel(Params);
    }
    if (Command == TEXT("delete_level"))
    {
        return FCortexLevelLifecycleOps::DeleteLevel(Params);
    }
    if (Command == TEXT("export_class_instances"))
    {
        return FCortexLevelInstanceExportOps::ExportClassInstances(Params);
    }

    return FCortexCommandRouter::Error(
        CortexErrorCodes::UnknownCommand,
        FString::Printf(TEXT("Unknown level command: %s"), *Command)
    );
}

TArray<FCortexCommandInfo> FCortexLevelCommandHandler::GetSupportedCommands() const
{
    const TCHAR* const RegionParamDescription = TEXT(
        "World-space region filter, matched against actor origins: "
        "{\"type\":\"box\",\"center\":[x,y,z],\"extent\":[x,y,z]} or "
        "{\"type\":\"sphere\",\"center\":[x,y,z],\"radius\":N}; vectors are 3-element number arrays");

    return {
        FCortexCommandInfo{ TEXT("spawn_actor"), TEXT("Spawn actor by class or Blueprint path") }
            .Required(TEXT("class_name"), TEXT("string"), TEXT("Actor class or Blueprint asset path"))
            .Required(TEXT("location"), TEXT("array"), TEXT("Spawn location"))
            .Optional(TEXT("rotation"), TEXT("array"), TEXT("Optional spawn rotation"))
            .Optional(TEXT("scale"), TEXT("array"), TEXT("Optional spawn scale"))
            .Optional(TEXT("label"), TEXT("string"), TEXT("Actor label"))
            .Optional(TEXT("folder"), TEXT("string"), TEXT("World outliner folder"))
            .Optional(TEXT("level"), TEXT("string"), TEXT("Optional sublevel to spawn into"))
            .Optional(TEXT("mesh"), TEXT("string"), TEXT("Optional mesh asset"))
            .Optional(TEXT("material"), TEXT("string"), TEXT("Optional material override"))
            .Optional(TEXT("anchor"), TEXT("string"), TEXT("Placement anchor for the spawned actor: pivot (default), center, bottom_center, top_center. Computed from the world-space component bounds after mesh/material assignment; rotated actors use their world AABB"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("delete_actor"), TEXT("Delete actor by name/label") }
            .OptionalBatchItems(
                TEXT("Batch items with target, confirm_class, expected_fingerprint"),
                TEXT("actor"),
                { {TEXT("confirm_class"), TEXT("string"), false, TEXT("Expected actor class guard")} })
            .OptionalExpectedFingerprint()
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Actor identifier; required unless items is used"))
            .Optional(TEXT("confirm_class"), TEXT("string"), TEXT("Expected actor class guard"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("duplicate_actor"), TEXT("Duplicate an existing actor") }
            .OptionalBatchItems(
                TEXT("Batch items with target, offset, expected_fingerprint"),
                TEXT("actor"),
                { {TEXT("offset"), TEXT("array"), false, TEXT("Optional world offset")} })
            .OptionalExpectedFingerprint()
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Actor identifier; required unless items is used"))
            .Optional(TEXT("offset"), TEXT("array"), TEXT("Optional world offset"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default); 'pie' is refused because runtime duplication is not equivalent to editor copy/paste")),
        FCortexCommandInfo{ TEXT("rename_actor"), TEXT("Change actor label") }
            .OptionalBatchItems(
                TEXT("Batch items with target, label, expected_fingerprint"),
                TEXT("actor"),
                { {TEXT("label"), TEXT("string"), true, TEXT("New actor label")} })
            .OptionalExpectedFingerprint()
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Actor identifier; required unless items is used"))
            .Required(TEXT("label"), TEXT("string"), TEXT("New actor label"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("get_actor"), TEXT("Get full actor details, including world-space component bounds {min,max,center,extent} and the pivot (world transform origin). The bounds center minus the pivot is the geometric offset that location alone does not report") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("Actor identifier"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("set_transform"), TEXT("Set actor location/rotation/scale") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("Actor identifier"))
            .Optional(TEXT("location"), TEXT("array"), TEXT("World location"))
            .Optional(TEXT("rotation"), TEXT("array"), TEXT("World rotation"))
            .Optional(TEXT("scale"), TEXT("array"), TEXT("World scale"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("set_actor_property"), TEXT("Set actor UPROPERTY value") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("Actor identifier"))
            .Required(TEXT("property"), TEXT("string"), TEXT("Property path; Component.Property accepts a component instance name or unambiguous component class name"))
            .Required(TEXT("value"), TEXT("object"), TEXT("Property value"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("get_actor_property"), TEXT("Read actor UPROPERTY value") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("Actor identifier"))
            .Required(TEXT("property"), TEXT("string"), TEXT("Property path; Component.Property accepts a component instance name or unambiguous component class name"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("list_components"), TEXT("List actor components") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("Actor identifier"))
            .Optional(TEXT("include_properties"), TEXT("boolean"), TEXT("Include editor-visible component property values (first 20 with total/returned counts and a completeness flag; default false)"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("add_component"), TEXT("Add component instance to actor") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("Actor identifier"))
            .Required(TEXT("class"), TEXT("string"), TEXT("Component class name"))
            .Optional(TEXT("name"), TEXT("string"), TEXT("Component instance name"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("remove_component"), TEXT("Remove actor component instance") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("Actor identifier"))
            .Required(TEXT("component"), TEXT("string"), TEXT("Component instance name"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("get_component_property"), TEXT("Read component property value") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("Actor identifier"))
            .Required(TEXT("component"), TEXT("string"), TEXT("Component instance name or unambiguous component class name"))
            .Required(TEXT("property"), TEXT("string"), TEXT("Property name on the component"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("set_component_property"), TEXT("Set component property value") }
            .OptionalBatchItems(
                TEXT("Batch items with target, component, property, value, expected_fingerprint"),
                TEXT("actor"),
                {
                    {TEXT("component"), TEXT("string"), true, TEXT("Component instance name or unambiguous component class name")},
                    {TEXT("property"), TEXT("string"), true, TEXT("Property name on the component")},
                    {TEXT("value"), TEXT("object"), true, TEXT("Property value")}
                })
            .OptionalExpectedFingerprint()
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Actor identifier; required unless items is used"))
            .Required(TEXT("component"), TEXT("string"), TEXT("Component instance name or unambiguous component class name"))
            .Required(TEXT("property"), TEXT("string"), TEXT("Property name on the component"))
            .Required(TEXT("value"), TEXT("object"), TEXT("Property value"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("list_actor_classes"), TEXT("List curated actor classes by category") }
            .Optional(TEXT("category"), TEXT("string"), TEXT("Class category filter")),
        FCortexCommandInfo{ TEXT("list_component_classes"), TEXT("List curated component classes by category") }
            .Optional(TEXT("category"), TEXT("string"), TEXT("Class category filter")),
        FCortexCommandInfo{ TEXT("describe_class"), TEXT("Describe class properties and defaults") }
            .Required(TEXT("class"), TEXT("string"), TEXT("Actor or component class name")),
        FCortexCommandInfo{ TEXT("get_mesh_info"), TEXT("Read a static mesh asset's local bounds and material slots. local_bounds are relative to the mesh pivot (local origin): a bottom-corner pivot reports min [0,0,0] while a centered pivot reports negative minima. An empty mesh reports a point box at the pivot") }
            .Required(TEXT("mesh"), TEXT("string"), TEXT("Static mesh asset path, e.g. /Engine/BasicShapes/Cube.Cube")),
        FCortexCommandInfo{ TEXT("list_actors"), TEXT("List actors with filters and pagination") }
            .Optional(TEXT("class"), TEXT("string"), TEXT("Actor class filter"))
            .Optional(TEXT("tags"), TEXT("array"), TEXT("Required actor tags"))
            .Optional(TEXT("folder"), TEXT("string"), TEXT("World outliner folder filter (case-insensitive); includes its subfolders by default"))
            .Optional(TEXT("recursive"), TEXT("boolean"), TEXT("Include subfolders of 'folder' (default true; false matches only that exact folder)"))
            .Optional(TEXT("region"), TEXT("object"), RegionParamDescription)
            .Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum actors to return"))
            .Optional(TEXT("offset"), TEXT("number"), TEXT("Pagination offset"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("find_actors"), TEXT("Find actors by label or internal name with wildcard matching (* and ?, case-insensitive; a pattern without wildcards is a substring). Returns matched_by and, on zero matches, a hint with a suggested substring pattern when one would match") }
            .Required(TEXT("pattern"), TEXT("string"), TEXT("Wildcard pattern (* and ?, case-insensitive). A pattern without * or ? is substring-matched (auto-wrapped as *pattern*); '.' and other punctuation are literal — this is not a regex"))
            .Optional(TEXT("include_components"), TEXT("boolean"), TEXT("Include component list per match"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("get_bounds"), TEXT("Compute the world-space bounds union of filtered actors. Bounds come from each actor's GetComponentsBoundingBox (non-colliding components included, per-class overrides honored; an actor without a primitive component counts as a point at its location). include_actors adds the actors array with one entry per actor. Response carries scan_truncated=true when the 10,000-actor scan cap cut the scan") }
            .Optional(TEXT("class"), TEXT("string"), TEXT("Actor class filter"))
            .Optional(TEXT("tags"), TEXT("array"), TEXT("Required actor tags"))
            .Optional(TEXT("folder"), TEXT("string"), TEXT("World outliner folder filter (case-insensitive); includes its subfolders by default"))
            .Optional(TEXT("recursive"), TEXT("boolean"), TEXT("Include subfolders of 'folder' (default true; false matches only that exact folder)"))
            .Optional(TEXT("region"), TEXT("object"), RegionParamDescription)
            .Optional(TEXT("include_actors"), TEXT("boolean"), TEXT("Include one entry per matched actor: {name, label, class, min, max, extent} (default false)"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("select_actors"), TEXT("Select actors in editor") }
            .Required(TEXT("actors"), TEXT("array"), TEXT("Actors to select"))
            .Optional(TEXT("add"), TEXT("boolean"), TEXT("Add to current selection")),
        FCortexCommandInfo{ TEXT("get_selection"), TEXT("Get current actor selection") },
        FCortexCommandInfo{ TEXT("attach_actor"), TEXT("Attach actor to parent actor") }
            .OptionalBatchItems(
                TEXT("Batch items with target, parent, socket, expected_fingerprint"),
                TEXT("actor"),
                {
                    {TEXT("parent"), TEXT("string"), true, TEXT("Parent actor")},
                    {TEXT("socket"), TEXT("string"), false, TEXT("Optional parent socket")}
                })
            .OptionalExpectedFingerprint()
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Child actor; required unless items is used"))
            .Required(TEXT("parent"), TEXT("string"), TEXT("Parent actor"))
            .Optional(TEXT("socket"), TEXT("string"), TEXT("Optional parent socket"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("detach_actor"), TEXT("Detach actor from parent") }
            .OptionalBatchItems(
                TEXT("Batch items with target, expected_fingerprint"),
                TEXT("actor"))
            .OptionalExpectedFingerprint()
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Actor to detach; required unless items is used"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("set_tags"), TEXT("Replace actor tags") }
            .OptionalBatchItems(
                TEXT("Batch items with target, tags, expected_fingerprint"),
                TEXT("actor"),
                { {TEXT("tags"), TEXT("array"), true, TEXT("Replacement actor tags")} })
            .OptionalExpectedFingerprint()
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Actor identifier; required unless items is used"))
            .Required(TEXT("tags"), TEXT("array"), TEXT("Replacement actor tags"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("set_folder"), TEXT("Set actor outliner folder") }
            .OptionalBatchItems(
                TEXT("Batch items with target, folder, expected_fingerprint"),
                TEXT("actor"),
                { {TEXT("folder"), TEXT("string"), false, TEXT("Destination folder path")} })
            .OptionalExpectedFingerprint()
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Actor identifier; required unless items is used"))
            .Optional(TEXT("folder"), TEXT("string"), TEXT("Destination folder path"))
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("group_actors"), TEXT("Group multiple actors") }
            .Required(TEXT("actors"), TEXT("array"), TEXT("Actors to group")),
        FCortexCommandInfo{ TEXT("ungroup_actors"), TEXT("Ungroup grouped actors") }
            .Required(TEXT("group"), TEXT("string"), TEXT("Group actor identifier")),
        FCortexCommandInfo{ TEXT("get_info"), TEXT("Get current level/world info") }
            .Optional(TEXT("world"), TEXT("string"), TEXT("Target world: 'editor' (default) or 'pie' (requires an active PIE session)")),
        FCortexCommandInfo{ TEXT("set_pie_view"), TEXT("Spawn or move a transient camera in the PIE world and make it the player view target") }
            .Required(TEXT("location"), TEXT("array"), TEXT("World location [x,y,z]"))
            .Required(TEXT("rotation"), TEXT("array"), TEXT("World rotation [pitch,yaw,roll]"))
            .Optional(TEXT("fov"), TEXT("number"), TEXT("Camera field of view in degrees (default 90)")),
        FCortexCommandInfo{ TEXT("list_sublevels"), TEXT("List streaming sublevels") },
        FCortexCommandInfo{ TEXT("load_sublevel"), TEXT("Mark sublevel to load") }
            .Required(TEXT("sublevel"), TEXT("string"), TEXT("Sublevel package name")),
        FCortexCommandInfo{ TEXT("unload_sublevel"), TEXT("Mark sublevel to unload") }
            .Required(TEXT("sublevel"), TEXT("string"), TEXT("Sublevel package name")),
        FCortexCommandInfo{ TEXT("set_sublevel_visibility"), TEXT("Set sublevel visibility state") }
            .Required(TEXT("sublevel"), TEXT("string"), TEXT("Sublevel package name"))
            .Required(TEXT("visible"), TEXT("boolean"), TEXT("Desired visibility state")),
        FCortexCommandInfo{ TEXT("list_data_layers"), TEXT("List data layers in current world") },
        FCortexCommandInfo{ TEXT("set_data_layer"), TEXT("Assign actor to data layer") }
            .Required(TEXT("actors"), TEXT("array"), TEXT("Actors to assign"))
            .Required(TEXT("data_layer"), TEXT("string"), TEXT("Target data layer")),
        FCortexCommandInfo{ TEXT("save_level"), TEXT("Save current level without prompt; requires an existing map file, otherwise returns LEVEL_NOT_SAVED") },
        FCortexCommandInfo{ TEXT("save_all"), TEXT("Save all dirty map/content packages without prompt") },
        FCortexCommandInfo{ TEXT("list_templates"), TEXT("List available level templates") },
        FCortexCommandInfo{ TEXT("create_level"), TEXT("Create a new level asset") }
            .Required(TEXT("path"), TEXT("string"), TEXT("Content path for the new level"))
            .Optional(TEXT("template"), TEXT("string"), TEXT("Template name or path"))
            .Optional(TEXT("open"), TEXT("boolean"), TEXT("Open the level after creation")),
        FCortexCommandInfo{ TEXT("open_level"), TEXT("Open an existing level in the editor") }
            .Optional(TEXT("path"), TEXT("string"), TEXT("Content path of the level; one of path or its alias asset_path is required"))
            .Optional(TEXT("asset_path"), TEXT("string"), TEXT("Alias for path; one of path or asset_path is required"))
            .Optional(TEXT("save_current"), TEXT("boolean"), TEXT("Save current level before switching"))
            .Optional(TEXT("force"), TEXT("boolean"), TEXT("Discard unsaved changes and open")),
        FCortexCommandInfo{ TEXT("duplicate_level"), TEXT("Duplicate an existing level asset; temporarily switches the editor world and reopens the current level from its map file, so a dirty current level returns UNSAVED_CHANGES and an Untitled one returns LEVEL_NOT_SAVED") }
            .Required(TEXT("source_path"), TEXT("string"), TEXT("Source level content path"))
            .Required(TEXT("dest_path"), TEXT("string"), TEXT("Destination content path"))
            .Optional(TEXT("save_current"), TEXT("boolean"), TEXT("Save the dirty current level before duplicating"))
            .Optional(TEXT("force"), TEXT("boolean"), TEXT("Discard unsaved changes in the current level and duplicate")),
        FCortexCommandInfo{ TEXT("rename_level"), TEXT("Rename or move a level asset") }
            .Required(TEXT("path"), TEXT("string"), TEXT("Current content path"))
            .Required(TEXT("new_path"), TEXT("string"), TEXT("New content path")),
        FCortexCommandInfo{ TEXT("delete_level"), TEXT("Delete a level asset") }
            .Required(TEXT("path"), TEXT("string"), TEXT("Content path of the level"))
            .Optional(TEXT("force"), TEXT("boolean"), TEXT("Delete even if referenced by other assets")),
        FCortexCommandInfo{ TEXT("export_class_instances"), TEXT("Export every placed instance of an actor class (subclasses included) from saved maps without opening them: per instance the editable properties that differ from the class default (changed_only, default true) or all editable properties, with the archetype value, written to a report file; read-only (VisibleAnywhere/EditConst) properties are excluded and instanced subobjects compare by content; World Partition maps are refused (their actors are not loaded with the map) while other maps with external actor packages are read; only the persistent level is read (list a streaming sublevel explicitly); packages a map pulls in stay loaded; the active editor world and the map packages are not modified") }
            .Required(TEXT("class"), TEXT("string"), TEXT("Actor class name or Blueprint asset path; instances of subclasses are included"))
            .Required(TEXT("maps"), TEXT("array"), TEXT("Map package paths to read (for example /Game/Maps/Main); they are read from disk without opening them"))
            .Required(TEXT("out_path"), TEXT("string"), TEXT("File to write the instance report JSON to (under Project Saved, Content or Config)"))
            .Optional(TEXT("changed_only"), TEXT("boolean"), TEXT("Report only properties that differ from the class default (default true); false reports all editable properties"))
            .StrictParams(),
    };
}
