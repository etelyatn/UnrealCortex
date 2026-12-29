#include "CortexMaterialCommandHandler.h"
#include "CortexCommandRouter.h"
#include "Operations/CortexMaterialAssetOps.h"
#include "Operations/CortexMaterialParamOps.h"
#include "Operations/CortexMaterialGraphOps.h"
#include "Operations/CortexMaterialCollectionOps.h"
#include "Operations/CortexMaterialDynamicOps.h"
#include "Operations/CortexMaterialFunctionOps.h"
#include "Operations/CortexMaterialStatisticsOps.h"
#include "Operations/CortexMaterialCompileOps.h"

FCortexCommandResult FCortexMaterialCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	(void)DeferredCallback;

	// Asset operations
	if (Command == TEXT("list_materials"))
		return FCortexMaterialAssetOps::ListMaterials(Params);
	if (Command == TEXT("get_material"))
		return FCortexMaterialAssetOps::GetMaterial(Params);
	if (Command == TEXT("create_material"))
		return FCortexMaterialAssetOps::CreateMaterial(Params);
	if (Command == TEXT("delete_material"))
		return FCortexMaterialAssetOps::DeleteMaterial(Params);
	if (Command == TEXT("set_material_property"))
		return FCortexMaterialAssetOps::SetMaterialProperty(Params);
	if (Command == TEXT("list_instances"))
		return FCortexMaterialAssetOps::ListInstances(Params);
	if (Command == TEXT("get_instance"))
		return FCortexMaterialAssetOps::GetInstance(Params);
	if (Command == TEXT("create_instance"))
		return FCortexMaterialAssetOps::CreateInstance(Params);
	if (Command == TEXT("delete_instance"))
		return FCortexMaterialAssetOps::DeleteInstance(Params);
	if (Command == TEXT("get_statistics"))
		return FCortexMaterialStatisticsOps::GetStatistics(Params);
	if (Command == TEXT("compile"))
		return FCortexMaterialCompileOps::Compile(Params);

	// Material function asset lifecycle (graph editing uses the shared graph commands)
	if (Command == TEXT("create_material_function"))
		return FCortexMaterialFunctionOps::CreateFunction(Params);
	if (Command == TEXT("list_material_functions"))
		return FCortexMaterialFunctionOps::ListFunctions(Params);
	if (Command == TEXT("get_material_function"))
		return FCortexMaterialFunctionOps::GetFunction(Params);
	if (Command == TEXT("update_material_function"))
		return FCortexMaterialFunctionOps::UpdateFunction(Params);
	if (Command == TEXT("publish_material_function"))
		return FCortexMaterialFunctionOps::PublishFunction(Params);
	if (Command == TEXT("delete_material_function"))
		return FCortexMaterialFunctionOps::DeleteFunction(Params);

	// Parameter operations
	if (Command == TEXT("list_parameters"))
		return FCortexMaterialParamOps::ListParameters(Params);
	if (Command == TEXT("get_parameter"))
		return FCortexMaterialParamOps::GetParameter(Params);
	if (Command == TEXT("set_parameter"))
		return FCortexMaterialParamOps::SetParameter(Params);
	if (Command == TEXT("set_parameters"))
		return FCortexMaterialParamOps::SetParameters(Params);
	if (Command == TEXT("reset_parameter"))
		return FCortexMaterialParamOps::ResetParameter(Params);

	// Graph operations
	if (Command == TEXT("list_nodes"))
		return FCortexMaterialGraphOps::ListNodes(Params);
	if (Command == TEXT("get_node"))
		return FCortexMaterialGraphOps::GetNode(Params);
	if (Command == TEXT("add_node"))
		return FCortexMaterialGraphOps::AddNode(Params);
	if (Command == TEXT("remove_node"))
		return FCortexMaterialGraphOps::RemoveNode(Params);
	if (Command == TEXT("list_connections"))
		return FCortexMaterialGraphOps::ListConnections(Params);
	if (Command == TEXT("connect"))
		return FCortexMaterialGraphOps::Connect(Params);
	if (Command == TEXT("disconnect"))
		return FCortexMaterialGraphOps::Disconnect(Params);
	if (Command == TEXT("set_material_input"))
		return FCortexMaterialGraphOps::SetMaterialInput(Params);
	if (Command == TEXT("auto_layout"))
		return FCortexMaterialGraphOps::AutoLayout(Params);
	if (Command == TEXT("set_node_property"))
		return FCortexMaterialGraphOps::SetNodeProperty(Params);
	if (Command == TEXT("get_node_pins"))
		return FCortexMaterialGraphOps::GetNodePins(Params);

	// Collection operations
	if (Command == TEXT("list_collections"))
		return FCortexMaterialCollectionOps::ListCollections(Params);
	if (Command == TEXT("get_collection"))
		return FCortexMaterialCollectionOps::GetCollection(Params);
	if (Command == TEXT("create_collection"))
		return FCortexMaterialCollectionOps::CreateCollection(Params);
	if (Command == TEXT("delete_collection"))
		return FCortexMaterialCollectionOps::DeleteCollection(Params);
	if (Command == TEXT("add_collection_parameter"))
		return FCortexMaterialCollectionOps::AddCollectionParameter(Params);
	if (Command == TEXT("remove_collection_parameter"))
		return FCortexMaterialCollectionOps::RemoveCollectionParameter(Params);
	if (Command == TEXT("set_collection_parameter"))
		return FCortexMaterialCollectionOps::SetCollectionParameter(Params);

	// Dynamic material instance operations (PIE required)
	if (Command == TEXT("list_dynamic_instances"))
		return FCortexMaterialDynamicOps::ListDynamicInstances(Params);
	if (Command == TEXT("get_dynamic_instance"))
		return FCortexMaterialDynamicOps::GetDynamicInstance(Params);
	if (Command == TEXT("create_dynamic_instance"))
		return FCortexMaterialDynamicOps::CreateDynamicInstance(Params);
	if (Command == TEXT("destroy_dynamic_instance"))
		return FCortexMaterialDynamicOps::DestroyDynamicInstance(Params);
	if (Command == TEXT("set_dynamic_parameter"))
		return FCortexMaterialDynamicOps::SetDynamicParameter(Params);
	if (Command == TEXT("get_dynamic_parameter"))
		return FCortexMaterialDynamicOps::GetDynamicParameter(Params);
	if (Command == TEXT("list_dynamic_parameters"))
		return FCortexMaterialDynamicOps::ListDynamicParameters(Params);
	if (Command == TEXT("set_dynamic_parameters"))
		return FCortexMaterialDynamicOps::SetDynamicParameters(Params);
	if (Command == TEXT("reset_dynamic_parameter"))
		return FCortexMaterialDynamicOps::ResetDynamicParameter(Params);

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown material command: %s"), *Command)
	);
}

TArray<FCortexCommandInfo> FCortexMaterialCommandHandler::GetSupportedCommands() const
{
	return {
		FCortexCommandInfo{ TEXT("list_materials"), TEXT("List all materials in a path") }
			.Optional(TEXT("path"), TEXT("string"), TEXT("Content path to search"))
			.Optional(TEXT("recursive"), TEXT("boolean"), TEXT("Search subdirectories recursively")),
		FCortexCommandInfo{ TEXT("get_material"), TEXT("Get material details") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material asset path"))
			.Optional(TEXT("include_input_state"), TEXT("boolean"), TEXT("Include complete typed root-input state, including disconnected inputs"))
			.Optional(TEXT("properties"), TEXT("array"), TEXT("Select owned reflected property paths, including EditorOnlyData.OpacityMask.UseConstant; omitted or empty adds no projection")),
		FCortexCommandInfo{ TEXT("create_material"), TEXT("Create a new UMaterial") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Destination content path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("Material asset name")),
		FCortexCommandInfo{ TEXT("delete_material"), TEXT("Delete a material asset") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material asset path"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Delete even when other packages reference the material")),
		FCortexCommandInfo{ TEXT("set_material_property"), TEXT("Set an owned material property path, including EditorOnlyData fields; save explicitly") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material asset path"))
			.Required(TEXT("property_name"), TEXT("string"), TEXT("Reflected owned property path, for example BlendMode or EditorOnlyData.OpacityMask.UseConstant"))
			.Required(TEXT("value"), TEXT("any"), TEXT("Property-typed JSON value; invalid conversion refuses without mutation")),
		FCortexCommandInfo{ TEXT("list_instances"), TEXT("List material instances") }
			.Optional(TEXT("path"), TEXT("string"), TEXT("Content path to search"))
			.Optional(TEXT("parent_material"), TEXT("string"), TEXT("Optional parent material filter")),
		FCortexCommandInfo{ TEXT("get_instance"), TEXT("Get instance details with overrides") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material instance asset path")),
		FCortexCommandInfo{ TEXT("create_instance"), TEXT("Create a UMaterialInstanceConstant") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Destination content path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("Material instance asset name"))
			.Required(TEXT("parent_material"), TEXT("string"), TEXT("Parent material or material instance asset path (alias: parent)"))
			.Optional(TEXT("parent"), TEXT("string"), TEXT("Alias for parent_material")),
		FCortexCommandInfo{ TEXT("delete_instance"), TEXT("Delete a material instance") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material instance asset path"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Delete even when other packages reference the instance")),
		FCortexCommandInfo{ TEXT("get_statistics"), TEXT("Read compiled shader statistics for a material or material instance from the Material Editor Stats sources") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material or material instance asset path"))
			.Optional(TEXT("platform"), TEXT("string"), TEXT("EShaderPlatform name (for example PCD3D_SM6); defaults to the current maximum platform"))
			.Optional(TEXT("quality"), TEXT("string"), TEXT("Quality level name (low, medium, high, epic) or index; defaults to high"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Synchronously compile a preview resource for the requested platform/quality before reading"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("compile"), TEXT("Synchronously compile a material or material instance for the active platform and scalability quality; reports compile_status and shader_errors") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material or material instance asset path"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("create_material_function"), TEXT("Create an empty UMaterialFunction asset") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Destination content path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("Material function asset name"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("list_material_functions"), TEXT("List material function assets") }
			.Optional(TEXT("path"), TEXT("string"), TEXT("Content path to search"))
			.Optional(TEXT("recursive"), TEXT("boolean"), TEXT("Search subdirectories recursively")),
		FCortexCommandInfo{ TEXT("get_material_function"), TEXT("Read material function metadata and input/output signature") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material function asset path"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("update_material_function"), TEXT("Update material function metadata; save explicitly") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material function asset path"))
			.Optional(TEXT("description"), TEXT("string"), TEXT("Tooltip description"))
			.Optional(TEXT("user_exposed_caption"), TEXT("string"), TEXT("Caption shown on call nodes"))
			.Optional(TEXT("expose_to_library"), TEXT("boolean"), TEXT("List the function in the material function library"))
			.Optional(TEXT("library_categories"), TEXT("array"), TEXT("Library category names"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("publish_material_function"), TEXT("Update dependents and save a material function so it is callable") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material function asset path"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("delete_material_function"), TEXT("Delete a material function asset") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material function asset path"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Delete even when other packages reference the function"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("list_parameters"), TEXT("List all parameters on a material or instance") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material or instance asset path")),
		FCortexCommandInfo{ TEXT("get_parameter"), TEXT("Get parameter value and metadata") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material instance asset path"))
			.Required(TEXT("parameter_name"), TEXT("string"), TEXT("Parameter name")),
		FCortexCommandInfo{ TEXT("set_parameter"), TEXT("Set parameter value on an instance") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material instance asset path"))
			.Required(TEXT("parameter_name"), TEXT("string"), TEXT("Parameter name (alias: name)"))
			.Optional(TEXT("name"), TEXT("string"), TEXT("Alias for parameter_name"))
			.Optional(TEXT("parameter_type"), TEXT("string"), TEXT("Parameter type (auto-detected if omitted)"))
			.Required(TEXT("value"), TEXT("object"), TEXT("Parameter value")),
		FCortexCommandInfo{ TEXT("set_parameters"), TEXT("Batch set multiple parameters") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material instance asset path"))
			.Required(TEXT("parameters"), TEXT("array"), TEXT("Parameter updates")),
		FCortexCommandInfo{ TEXT("reset_parameter"), TEXT("Reset instance override to parent value") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material instance asset path"))
			.Required(TEXT("parameter_name"), TEXT("string"), TEXT("Parameter name")),
		FCortexCommandInfo{ TEXT("list_nodes"), TEXT("List expression nodes in a material or material function graph") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material, material function, or material function instance asset path")),
		FCortexCommandInfo{ TEXT("get_node"), TEXT("Get node details by ID; optional properties selects editable node property names") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material, material function, or material function instance asset path"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Node identifier"))
			.Optional(TEXT("properties"), TEXT("array"), TEXT("Editable node property names to select (dotted struct paths allowed). Omitted or empty reads every editable property; unknown or non-editable names are refused.")),
		FCortexCommandInfo{ TEXT("add_node"), TEXT("Add an expression node to a material or material function graph") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material or material function asset path (function instances are read-only)"))
			.Required(TEXT("expression_class"), TEXT("string"), TEXT("Expression class name (short names like VectorParameter accepted; alias: node_class)"))
			.Optional(TEXT("node_class"), TEXT("string"), TEXT("Alias for expression_class"))
			.Optional(TEXT("position"), TEXT("object"), TEXT("Optional node position")),
		FCortexCommandInfo{ TEXT("remove_node"), TEXT("Remove an expression node from a material or material function graph") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material or material function asset path (function instances are read-only)"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Node identifier")),
		FCortexCommandInfo{ TEXT("list_connections"), TEXT("List all node connections in a material or material function graph") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material, material function, or material function instance asset path"))
			.Optional(TEXT("include_input_state"), TEXT("boolean"), TEXT("Include complete typed MaterialResult input state (materials only)")),
		FCortexCommandInfo{ TEXT("connect"), TEXT("Connect expression nodes in a material or material function graph") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material or material function asset path (function instances are read-only)"))
			.Required(TEXT("source_node"), TEXT("string"), TEXT("Source node identifier"))
			.Required(TEXT("source_output"), TEXT("number"), TEXT("Source output index"))
			.Required(TEXT("target_node"), TEXT("string"), TEXT("Target node identifier, or MaterialResult for a material root input"))
			.Required(TEXT("target_input"), TEXT("string"), TEXT("Target input pin name (e.g. 'BaseColor', 'A', 'Input')"))
			.Optional(TEXT("from_node"), TEXT("string"), TEXT("Alias for source_node"))
			.Optional(TEXT("to_node"), TEXT("string"), TEXT("Alias for target_node"))
			.Optional(TEXT("to_input"), TEXT("string"), TEXT("Alias for target_input")),
		FCortexCommandInfo{ TEXT("disconnect"), TEXT("Disconnect an expression input or a MaterialResult input") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material or material function asset path (function instances are read-only)"))
			.Required(TEXT("target_node"), TEXT("string"), TEXT("Target node identifier, or MaterialResult for a material root input"))
			.Required(TEXT("target_input"), TEXT("string"), TEXT("Target input pin name (e.g. 'BaseColor', 'A', 'Input')")),
		FCortexCommandInfo{ TEXT("set_material_input"), TEXT("Patch serialized MaterialResult input state on a material; omitted fields preserve state; save explicitly") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material asset path (material only)"))
			.Required(TEXT("input"), TEXT("string"), TEXT("Root input name, for example OpacityMask or CustomizedUVs0"))
			.Optional(TEXT("use_constant"), TEXT("boolean"), TEXT("Select inline constant where the Material Editor permits it"))
			.Optional(TEXT("constant"), TEXT("any"), TEXT("Finite scalar number, color {r,g,b,a}, vector {x,y,z}, or UV {x,y}; complete objects required"))
			.Optional(TEXT("output_index"), TEXT("number"), TEXT("Integer output index of the currently connected expression"))
			.Optional(TEXT("mask"), TEXT("number"), TEXT("Component mask enabled, integer 0 or 1"))
			.Optional(TEXT("mask_r"), TEXT("number"), TEXT("Red channel, integer 0 or 1"))
			.Optional(TEXT("mask_g"), TEXT("number"), TEXT("Green channel, integer 0 or 1"))
			.Optional(TEXT("mask_b"), TEXT("number"), TEXT("Blue channel, integer 0 or 1"))
			.Optional(TEXT("mask_a"), TEXT("number"), TEXT("Alpha channel, integer 0 or 1")),
		FCortexCommandInfo{ TEXT("auto_layout"), TEXT("Auto-layout material or material function graph nodes by connection topology") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material or material function asset path (function instances are read-only)"))
			.Optional(TEXT("horizontal_spacing"), TEXT("number"), TEXT("Horizontal spacing between node columns; values <= 0 are ignored"))
			.Optional(TEXT("vertical_spacing"), TEXT("number"), TEXT("Vertical spacing between nodes in a column; values <= 0 are ignored")),
		FCortexCommandInfo{ TEXT("set_node_property"), TEXT("Set a property value on a material or material function expression node") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material or material function asset path (function instances are read-only)"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Node identifier"))
			.Required(TEXT("property_name"), TEXT("string"), TEXT("Expression property name (alias: property)"))
			.Optional(TEXT("property"), TEXT("string"), TEXT("Alias for property_name"))
			.Required(TEXT("value"), TEXT("object"), TEXT("Property value")),
		FCortexCommandInfo{ TEXT("get_node_pins"), TEXT("Get input and output pin names for an expression node in a material or material function") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Material, material function, or material function instance asset path"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Node identifier")),
		FCortexCommandInfo{ TEXT("list_collections"), TEXT("List material parameter collections") }
			.Optional(TEXT("path"), TEXT("string"), TEXT("Content path to search"))
			.Optional(TEXT("recursive"), TEXT("boolean"), TEXT("Search subdirectories recursively")),
		FCortexCommandInfo{ TEXT("get_collection"), TEXT("Get collection with parameters") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Collection asset path")),
		FCortexCommandInfo{ TEXT("create_collection"), TEXT("Create a material parameter collection") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Destination content path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("Collection asset name"))
			.Optional(TEXT("parameters"), TEXT("array"), TEXT("Initial parameters: [{name, type: scalar|vector, default_value}]")),
		FCortexCommandInfo{ TEXT("delete_collection"), TEXT("Delete a material parameter collection") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Collection asset path"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Delete even when other packages reference the collection")),
		FCortexCommandInfo{ TEXT("add_collection_parameter"), TEXT("Add parameter to collection") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Collection asset path"))
			.Required(TEXT("parameter_name"), TEXT("string"), TEXT("Parameter name"))
			.Required(TEXT("parameter_type"), TEXT("string"), TEXT("Parameter type"))
			.Required(TEXT("default_value"), TEXT("object"), TEXT("Default parameter value")),
		FCortexCommandInfo{ TEXT("remove_collection_parameter"), TEXT("Remove parameter from collection") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Collection asset path"))
			.Required(TEXT("parameter_name"), TEXT("string"), TEXT("Parameter name")),
		FCortexCommandInfo{ TEXT("set_collection_parameter"), TEXT("Set collection parameter value") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Collection asset path"))
			.Required(TEXT("parameter_name"), TEXT("string"), TEXT("Parameter name"))
			.Required(TEXT("value"), TEXT("object"), TEXT("Parameter value")),
		FCortexCommandInfo{ TEXT("list_dynamic_instances"), TEXT("List material slots and DMI status on a PIE actor") }
			.Required(TEXT("actor_path"), TEXT("string"), TEXT("PIE actor path")),
		FCortexCommandInfo{ TEXT("get_dynamic_instance"), TEXT("Get DMI details with all parameters") }
			.Required(TEXT("actor_path"), TEXT("string"), TEXT("PIE actor path"))
			.Optional(TEXT("component_name"), TEXT("string"), TEXT("Target component name"))
			.Optional(TEXT("slot_index"), TEXT("number"), TEXT("Material slot index")),
		FCortexCommandInfo{ TEXT("create_dynamic_instance"), TEXT("Create a Dynamic Material Instance on a PIE actor slot") }
			.Required(TEXT("actor_path"), TEXT("string"), TEXT("PIE actor path"))
			.Optional(TEXT("component_name"), TEXT("string"), TEXT("Target component name"))
			.Optional(TEXT("slot_index"), TEXT("number"), TEXT("Material slot index"))
			.Optional(TEXT("source_material"), TEXT("string"), TEXT("Optional source material override"))
			.Optional(TEXT("parameters"), TEXT("array"), TEXT("Initial DMI parameter overrides")),
		FCortexCommandInfo{ TEXT("destroy_dynamic_instance"), TEXT("Remove a DMI and revert to parent material") }
			.Required(TEXT("actor_path"), TEXT("string"), TEXT("PIE actor path"))
			.Optional(TEXT("component_name"), TEXT("string"), TEXT("Target component name"))
			.Optional(TEXT("slot_index"), TEXT("number"), TEXT("Material slot index")),
		FCortexCommandInfo{ TEXT("set_dynamic_parameter"), TEXT("Set parameter on a DMI at runtime") }
			.Required(TEXT("actor_path"), TEXT("string"), TEXT("PIE actor path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("Parameter name"))
			.Required(TEXT("type"), TEXT("string"), TEXT("Parameter type"))
			.Required(TEXT("value"), TEXT("object"), TEXT("Parameter value"))
			.Optional(TEXT("component_name"), TEXT("string"), TEXT("Target component name"))
			.Optional(TEXT("slot_index"), TEXT("number"), TEXT("Material slot index")),
		FCortexCommandInfo{ TEXT("get_dynamic_parameter"), TEXT("Get single parameter from a DMI") }
			.Required(TEXT("actor_path"), TEXT("string"), TEXT("PIE actor path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("Parameter name"))
			.Optional(TEXT("component_name"), TEXT("string"), TEXT("Target component name"))
			.Optional(TEXT("slot_index"), TEXT("number"), TEXT("Material slot index")),
		FCortexCommandInfo{ TEXT("list_dynamic_parameters"), TEXT("List all overrideable parameters on a DMI") }
			.Required(TEXT("actor_path"), TEXT("string"), TEXT("PIE actor path"))
			.Optional(TEXT("component_name"), TEXT("string"), TEXT("Target component name"))
			.Optional(TEXT("slot_index"), TEXT("number"), TEXT("Material slot index")),
		FCortexCommandInfo{ TEXT("set_dynamic_parameters"), TEXT("Batch set multiple parameters on a DMI") }
			.Required(TEXT("actor_path"), TEXT("string"), TEXT("PIE actor path"))
			.Required(TEXT("parameters"), TEXT("array"), TEXT("Parameter updates"))
			.Optional(TEXT("component_name"), TEXT("string"), TEXT("Target component name"))
			.Optional(TEXT("slot_index"), TEXT("number"), TEXT("Material slot index")),
		FCortexCommandInfo{ TEXT("reset_dynamic_parameter"), TEXT("Reset a DMI parameter to parent default") }
			.Required(TEXT("actor_path"), TEXT("string"), TEXT("PIE actor path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("Parameter name"))
			.Optional(TEXT("component_name"), TEXT("string"), TEXT("Target component name"))
			.Optional(TEXT("slot_index"), TEXT("number"), TEXT("Material slot index")),
	};
}
