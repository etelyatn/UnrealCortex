#include "CortexDataCommandHandler.h"
#include "CortexCommandRouter.h"
#include "Operations/CortexDataTableOps.h"
#include "Operations/CortexGameplayTagOps.h"
#include "Operations/CortexDataAssetOps.h"
#include "Operations/CortexLocalizationOps.h"
#include "Operations/CortexAssetSearchOps.h"
#include "Operations/CortexCurveTableOps.h"
#include "Operations/CortexDataCurveAssetOps.h"
#include "Operations/CortexDataExportOps.h"
#include "Operations/CortexDataSchemaExportOps.h"
#include "Operations/CortexDataImportQueueOps.h"
#include "Operations/CortexDataJsonDiffOps.h"
#include "Operations/CortexDataTypeReplacementOps.h"
#include "Operations/CortexDataTypeVerificationOps.h"
#include "Operations/CortexDataUserTypeOps.h"

namespace
{
/** Declared before Execute; defined with GetSupportedCommands at the end of this file. */
const TArray<FCortexCommandInfo>& DataCommandInfos();
}

FCortexCommandResult FCortexDataCommandHandler::Execute(
    const FString& Command,
    const TSharedPtr<FJsonObject>& Params,
    FDeferredResponseCallback DeferredCallback)
{
    (void)DeferredCallback;

    // Note: no longer static - virtual override of ICortexDomainHandler
    // DataTable operations
    if (Command == TEXT("create_datatable"))
    {
        return FCortexDataTableOps::CreateDataTable(Params);
    }
    if (Command == TEXT("list_datatables"))
    {
        return FCortexDataTableOps::ListDatatables(Params);
    }
    if (Command == TEXT("get_datatable_schema"))
    {
        return FCortexDataTableOps::GetDatatableSchema(Params);
    }
    if (Command == TEXT("query_datatable"))
    {
        return FCortexDataTableOps::QueryDatatable(Params);
    }
    if (Command == TEXT("get_datatable_row"))
    {
        return FCortexDataTableOps::GetDatatableRow(Params);
    }
    if (Command == TEXT("get_struct_schema"))
    {
        return FCortexDataTableOps::GetStructSchema(Params);
    }
    if (Command == TEXT("add_datatable_row"))
    {
        return FCortexDataTableOps::AddDatatableRow(Params);
    }
    if (Command == TEXT("update_datatable_row"))
    {
        return FCortexDataTableOps::UpdateDatatableRow(Params);
    }
    if (Command == TEXT("delete_datatable_row"))
    {
        return FCortexDataTableOps::DeleteDatatableRow(Params);
    }
    if (Command == TEXT("import_datatable_json"))
    {
        return FCortexDataTableOps::ImportDatatableJson(Params);
    }
    if (Command == TEXT("search_datatable_content"))
    {
        return FCortexDataTableOps::SearchDatatableContent(Params);
    }
    if (Command == TEXT("get_data_catalog"))
    {
        return FCortexDataTableOps::GetDataCatalog(Params);
    }
    if (Command == TEXT("resolve_tags"))
    {
        return FCortexDataTableOps::ResolveTags(Params);
    }

    // GameplayTag operations
    if (Command == TEXT("list_gameplay_tags"))
    {
        return FCortexDataGameplayTagOps::ListGameplayTags(Params);
    }
    if (Command == TEXT("validate_gameplay_tag"))
    {
        return FCortexDataGameplayTagOps::ValidateGameplayTag(Params);
    }
    if (Command == TEXT("register_gameplay_tag"))
    {
        return FCortexDataGameplayTagOps::RegisterGameplayTag(Params);
    }
    if (Command == TEXT("register_gameplay_tags"))
    {
        return FCortexDataGameplayTagOps::RegisterGameplayTags(Params);
    }
    if (Command == TEXT("list_gameplay_tag_sources"))
    {
        return FCortexDataGameplayTagOps::ListGameplayTagSources(Params);
    }
    if (Command == TEXT("get_gameplay_tag"))
    {
        return FCortexDataGameplayTagOps::GetGameplayTag(Params);
    }
    if (Command == TEXT("add_gameplay_tag"))
    {
        return FCortexDataGameplayTagOps::AddGameplayTag(Params);
    }
    if (Command == TEXT("rename_gameplay_tag"))
    {
        return FCortexDataGameplayTagOps::RenameGameplayTag(Params);
    }
    if (Command == TEXT("remove_gameplay_tag"))
    {
        return FCortexDataGameplayTagOps::RemoveGameplayTag(Params);
    }
    if (Command == TEXT("set_gameplay_tag_comment"))
    {
        return FCortexDataGameplayTagOps::SetGameplayTagComment(Params);
    }

    // DataAsset operations
    if (Command == TEXT("list_data_assets"))
    {
        return FCortexDataAssetOps::ListDataAssets(Params);
    }
    if (Command == TEXT("list_data_asset_classes"))
    {
        return FCortexDataAssetOps::ListDataAssetClasses(Params);
    }
    if (Command == TEXT("get_data_asset"))
    {
        return FCortexDataAssetOps::GetDataAsset(Params);
    }
    if (Command == TEXT("update_data_asset"))
    {
        return FCortexDataAssetOps::UpdateDataAsset(Params);
    }
    if (Command == TEXT("create_data_asset"))
    {
        return FCortexDataAssetOps::CreateDataAsset(Params);
    }
    if (Command == TEXT("delete_data_asset"))
    {
        return FCortexDataAssetOps::DeleteDataAsset(Params);
    }

    // Localization operations
    if (Command == TEXT("list_string_tables"))
    {
        return FCortexDataLocalizationOps::ListStringTables(Params);
    }
    if (Command == TEXT("create_string_table"))
    {
        return FCortexDataLocalizationOps::CreateStringTable(Params);
    }
    if (Command == TEXT("get_translations"))
    {
        return FCortexDataLocalizationOps::GetTranslations(Params);
    }
    if (Command == TEXT("set_translation"))
    {
        return FCortexDataLocalizationOps::SetTranslation(Params);
    }
    if (Command == TEXT("update_string_table"))
    {
        return FCortexDataLocalizationOps::UpdateStringTable(Params);
    }

    // Asset search
    if (Command == TEXT("search_assets"))
    {
        return FCortexDataAssetSearchOps::SearchAssets(Params);
    }

    // CurveTable operations
    if (Command == TEXT("list_curve_tables"))
    {
        return FCortexDataCurveTableOps::ListCurveTables(Params);
    }
    if (Command == TEXT("get_curve_table"))
    {
        return FCortexDataCurveTableOps::GetCurveTable(Params);
    }
    if (Command == TEXT("update_curve_table_row"))
    {
        return FCortexDataCurveTableOps::UpdateCurveTableRow(Params);
    }
    if (Command == TEXT("get_curve"))
    {
        return FCortexDataCurveAssetOps::GetCurve(Params);
    }
    if (Command == TEXT("set_curve_keys"))
    {
        return FCortexDataCurveAssetOps::SetCurveKeys(Params);
    }

    // Raw JSON export operations
    if (Command == TEXT("export_datatable_json"))
    {
        return FCortexDataExportOps::ExportDatatableJson(Params);
    }
    if (Command == TEXT("export_string_table_json"))
    {
        return FCortexDataExportOps::ExportStringTableJson(Params);
    }
    if (Command == TEXT("export_data_assets_json"))
    {
        return FCortexDataExportOps::ExportDataAssetsJson(Params);
    }
    if (Command == TEXT("export_bulk_json"))
    {
        return FCortexDataExportOps::ExportBulkJson(Params);
    }
    if (Command == TEXT("export_schema_json"))
    {
        return FCortexDataSchemaExportOps::ExportSchemaJson(Params);
    }
    if (Command == TEXT("compare_data_json"))
    {
        return FCortexDataJsonDiffOps::CompareDataJson(Params);
    }

    // Native type replacement
    if (Command == TEXT("plan_type_replacement"))
    {
        return FCortexDataTypeReplacementOps::PlanTypeReplacement(Params);
    }
    if (Command == TEXT("verify_type_replacement"))
    {
        return FCortexDataTypeVerificationOps::VerifyTypeReplacement(Params);
    }

    // Import queue operations
    if (Command == TEXT("apply_import_ops_json"))
    {
        return FCortexDataImportQueueOps::ApplyImportOpsJson(Params);
    }

    // User-defined struct and enum operations
    if (Command == TEXT("list_user_types"))
    {
        return FCortexDataUserTypeOps::ListUserTypes(Params);
    }
    if (Command == TEXT("create_user_struct"))
    {
        return FCortexDataUserTypeOps::CreateUserStruct(Params);
    }
    if (Command == TEXT("get_user_struct"))
    {
        return FCortexDataUserTypeOps::GetUserStruct(Params);
    }
    if (Command == TEXT("update_user_struct"))
    {
        return FCortexDataUserTypeOps::UpdateUserStruct(Params);
    }
    if (Command == TEXT("create_user_enum"))
    {
        return FCortexDataUserTypeOps::CreateUserEnum(Params);
    }
    if (Command == TEXT("get_user_enum"))
    {
        return FCortexDataUserTypeOps::GetUserEnum(Params);
    }
    if (Command == TEXT("update_user_enum"))
    {
        return FCortexDataUserTypeOps::UpdateUserEnum(Params);
    }

    return FCortexCommandRouter::Error(
        CortexErrorCodes::UnknownCommand,
        FString::Printf(TEXT("Unknown data command: %s"), *Command)
    );
}

namespace
{
/**
 * Single source of truth for this domain's command contracts: capability publication and the
 * declared-contract validation both read the same table.
 */
const TArray<FCortexCommandInfo>& DataCommandInfos()
{
    static const TArray<FCortexCommandInfo> Infos = {
        FCortexCommandInfo{ TEXT("create_datatable"), TEXT("Create a new DataTable asset") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("Target DataTable asset path"))
            .Required(TEXT("row_struct"), TEXT("string"), TEXT("Row struct type name")),
        FCortexCommandInfo{ TEXT("list_datatables"), TEXT("List all DataTables") }
            .Optional(TEXT("path_filter"), TEXT("string"), TEXT("Optional asset path prefix filter"))
            .Optional(TEXT("include_row_count"), TEXT("boolean"), TEXT("Load each DataTable for row_count and parent_tables (default: false; no synchronous loads otherwise)")),
        FCortexCommandInfo{ TEXT("get_datatable_schema"), TEXT("Get row struct schema") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("DataTable asset path"))
            .Optional(TEXT("include_inherited"), TEXT("boolean"), TEXT("Include inherited struct fields")),
        FCortexCommandInfo{ TEXT("query_datatable"), TEXT("Query rows with filtering") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("DataTable asset path"))
            .Optional(TEXT("row_name_pattern"), TEXT("string"), TEXT("Wildcard row-name filter"))
            .Optional(TEXT("row_names"), TEXT("array"), TEXT("Exact row names to fetch"))
            .Optional(TEXT("fields"), TEXT("array"), TEXT("Subset of fields to serialize"))
            .Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum rows to return"))
            .Optional(TEXT("offset"), TEXT("number"), TEXT("Pagination offset")),
        FCortexCommandInfo{ TEXT("get_datatable_row"), TEXT("Get single row by name") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("DataTable asset path"))
            .Required(TEXT("row_name"), TEXT("string"), TEXT("Row identifier")),
        FCortexCommandInfo{ TEXT("get_struct_schema"), TEXT("Get schema for any UStruct") }
            .Required(TEXT("struct_name"), TEXT("string"), TEXT("Struct type name (short name, with or without the F prefix) or full object path such as /Script/Engine.HitResult or /Game/Data/S_Foo.S_Foo"))
            .Optional(TEXT("include_subtypes"), TEXT("boolean"), TEXT("Include known instanced-struct subtypes")),
        FCortexCommandInfo{ TEXT("add_datatable_row"), TEXT("Add new row") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("Target DataTable asset path"))
            .Required(TEXT("row_name"), TEXT("string"), TEXT("New row identifier"))
            .Required(TEXT("row_data"), TEXT("object"), TEXT("Row payload to insert")),
        FCortexCommandInfo{ TEXT("update_datatable_row"), TEXT("Update existing row") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("Target DataTable asset path"))
            .Required(TEXT("row_name"), TEXT("string"), TEXT("Existing row identifier"))
            .Required(TEXT("row_data"), TEXT("object"), TEXT("Partial row payload to merge"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview changes without writing")),
        FCortexCommandInfo{ TEXT("delete_datatable_row"), TEXT("Delete row") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("Target DataTable asset path"))
            .Required(TEXT("row_name"), TEXT("string"), TEXT("Row identifier to delete")),
        FCortexCommandInfo{ TEXT("import_datatable_json"), TEXT("Bulk import rows") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("Target DataTable asset path"))
            .Required(TEXT("rows"), TEXT("array"), TEXT("Rows to import"))
            .Optional(TEXT("mode"), TEXT("string"), TEXT("Import mode"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without writing")),
        FCortexCommandInfo{ TEXT("search_datatable_content"), TEXT("Full-text search in tables") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("DataTable asset path"))
            .Optional(TEXT("search_text"), TEXT("string"), TEXT("Case-insensitive search text (alias: query)"))
            .Optional(TEXT("query"), TEXT("string"), TEXT("Alias for search_text, used when search_text is absent or empty"))
            .Optional(TEXT("fields"), TEXT("array"), TEXT("Fields to search"))
            .Optional(TEXT("preview_fields"), TEXT("array"), TEXT("Fields to include in match previews"))
            .Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum matches to return"))
            .Optional(TEXT("search_mode"), TEXT("string"), TEXT("Use string_table_refs to scan recursive FText StringTable references"))
            .Optional(TEXT("string_table_path"), TEXT("string"), TEXT("StringTable path/id filter for string_table_refs mode"))
            .Optional(TEXT("key_pattern"), TEXT("string"), TEXT("Wildcard StringTable key filter for string_table_refs mode"))
            .Optional(TEXT("keys"), TEXT("array"), TEXT("Exact StringTable keys for string_table_refs mode")),
        FCortexCommandInfo{ TEXT("get_data_catalog"), TEXT("Discovery catalog of all data; build only the selected sections and opt into the full asset path inventory") }
            .Optional(TEXT("sections"), TEXT("array"), TEXT("Catalog sections to build: datatables, gameplay_tags, data_assets, string_tables, curve_tables. Omitted or empty builds every section; unknown names are refused."))
            .Optional(TEXT("include_asset_paths"), TEXT("boolean"), TEXT("Include the full per-class asset path inventory (default: false; use list_data_assets for one class)"))
            .Optional(TEXT("include_row_count"), TEXT("boolean"), TEXT("Load DataTables and StringTables for row_count, parent_tables, top_fields and entry_count (default: false; no synchronous loads otherwise)")),
        FCortexCommandInfo{ TEXT("resolve_tags"), TEXT("Look up rows by GameplayTag") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("Target DataTable asset path"))
            .Required(TEXT("tag_field"), TEXT("string"), TEXT("Field containing GameplayTags"))
            .Required(TEXT("tags"), TEXT("array"), TEXT("GameplayTags to resolve"))
            .Optional(TEXT("fields"), TEXT("array"), TEXT("Fields to include in results")),
        FCortexCommandInfo{ TEXT("list_gameplay_tags"), TEXT("List GameplayTags by prefix") }
            .Optional(TEXT("prefix"), TEXT("string"), TEXT("Optional tag prefix filter"))
            .Optional(TEXT("include_source_file"), TEXT("boolean"), TEXT("Include source file metadata")),
        FCortexCommandInfo{ TEXT("validate_gameplay_tag"), TEXT("Check if tag is registered") }
            .Required(TEXT("tag"), TEXT("string"), TEXT("GameplayTag to validate")),
        FCortexCommandInfo{ TEXT("register_gameplay_tag"), TEXT("Register single tag") }
            .Required(TEXT("tag"), TEXT("string"), TEXT("GameplayTag to register"))
            .Optional(TEXT("dev_comment"), TEXT("string"), TEXT("Optional developer comment"))
            .Optional(TEXT("ini_file"), TEXT("string"), TEXT("Target ini file (default: project DefaultGameplayTags.ini)")),
        FCortexCommandInfo{ TEXT("register_gameplay_tags"), TEXT("Batch register tags") }
            .Required(TEXT("tags"), TEXT("array"), TEXT("GameplayTags to register")),
        FCortexCommandInfo{ TEXT("list_gameplay_tag_sources"), TEXT("List active ini, data_table and native GameplayTag sources with writability and counts") }
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_gameplay_tag"), TEXT("Read a GameplayTag node: comment, explicit/restricted flags, parents, direct children and source details") }
            .Required(TEXT("tag"), TEXT("string"), TEXT("GameplayTag to inspect"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("add_gameplay_tag"), TEXT("Add a GameplayTag to a writable source (dry_run previews without writing)") }
            .Required(TEXT("tag"), TEXT("string"), TEXT("GameplayTag to add"))
            .Optional(TEXT("comment"), TEXT("string"), TEXT("Developer comment"))
            .Optional(TEXT("source"), TEXT("string"), TEXT("Target tag source name (default: prefix-map source or Config/Tags/GameplayTags.ini)"))
            .Optional(TEXT("restricted"), TEXT("boolean"), TEXT("Add to a restricted tag source (default: false)"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate and preview without writing (default: false)"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("rename_gameplay_tag"), TEXT("Rename a GameplayTag in its writable source, reporting affected assets and adding redirects where supported") }
            .Required(TEXT("from"), TEXT("string"), TEXT("Existing GameplayTag"))
            .Required(TEXT("to"), TEXT("string"), TEXT("New GameplayTag"))
            .Optional(TEXT("source"), TEXT("string"), TEXT("Source defining the tag"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate and preview without writing (default: false)"))
            .Optional(TEXT("force"), TEXT("boolean"), TEXT("Rename explicit child tags too, or rename without a redirect when the source cannot leave one (default: false)"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("remove_gameplay_tag"), TEXT("Remove a GameplayTag definition; refuses while referenced unless force=true") }
            .Required(TEXT("tag"), TEXT("string"), TEXT("GameplayTag to remove"))
            .Optional(TEXT("source"), TEXT("string"), TEXT("Source defining the tag"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate and preview without writing (default: false)"))
            .Optional(TEXT("force"), TEXT("boolean"), TEXT("Remove even while referenced or redirects would be cleaned (default: false)"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("set_gameplay_tag_comment"), TEXT("Set the developer comment on an explicit GameplayTag definition") }
            .Required(TEXT("tag"), TEXT("string"), TEXT("GameplayTag to update"))
            .Required(TEXT("comment"), TEXT("string"), TEXT("New developer comment"))
            .Optional(TEXT("source"), TEXT("string"), TEXT("Source defining the tag"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("list_data_assets"), TEXT("List DataAssets") }
            .Optional(TEXT("class_name"), TEXT("string"), TEXT("Optional class filter"))
            .Optional(TEXT("path_filter"), TEXT("string"), TEXT("Optional asset path prefix"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("list_data_asset_classes"), TEXT("List UDataAsset subclasses that create_data_asset can instantiate; concrete classes by default, loaded Blueprint subclasses included") }
            .Optional(TEXT("include_abstract"), TEXT("boolean"), TEXT("Include abstract base classes (default: false)"))
            .Optional(TEXT("path_filter"), TEXT("string"), TEXT("Optional class path prefix filter"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_data_asset"), TEXT("Get deep DataAsset properties with partial/issues diagnostics; optional fields selects property paths") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("DataAsset path"))
            .Optional(TEXT("fields"), TEXT("array"), TEXT("Property paths to select (dotted struct paths allowed). Omitted or empty reads every reflected property; unknown paths are refused.")),
        FCortexCommandInfo{ TEXT("update_data_asset"), TEXT("Update DataAsset properties") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("DataAsset path"))
            .Required(TEXT("properties"), TEXT("object"), TEXT("Properties to update"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview changes without writing")),
        FCortexCommandInfo{ TEXT("create_data_asset"), TEXT("Create new DataAsset") }
            .Required(TEXT("class_name"), TEXT("string"), TEXT("DataAsset class name"))
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Target asset path"))
            .Optional(TEXT("properties"), TEXT("object"), TEXT("Initial property values")),
        FCortexCommandInfo{ TEXT("delete_data_asset"), TEXT("Delete DataAsset") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("DataAsset path"))
            .Optional(TEXT("force"), TEXT("boolean"), TEXT("Delete even when other packages reference the DataAsset")),
        FCortexCommandInfo{ TEXT("list_string_tables"), TEXT("List StringTables") }
            .Optional(TEXT("path_filter"), TEXT("string"), TEXT("Optional asset path prefix")),
        FCortexCommandInfo{ TEXT("create_string_table"), TEXT("Create a new StringTable asset") }
            .Required(TEXT("string_table_path"), TEXT("string"), TEXT("Target StringTable asset path"))
            .Optional(TEXT("namespace"), TEXT("string"), TEXT("StringTable namespace (default: asset name)"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_translations"), TEXT("Get StringTable entries") }
            .Required(TEXT("string_table_path"), TEXT("string"), TEXT("StringTable asset path"))
            .Optional(TEXT("key_pattern"), TEXT("string"), TEXT("Optional key filter")),
        FCortexCommandInfo{ TEXT("set_translation"), TEXT("Set StringTable entry") }
            .Required(TEXT("string_table_path"), TEXT("string"), TEXT("StringTable asset path"))
            .Required(TEXT("key"), TEXT("string"), TEXT("StringTable key"))
            .Required(TEXT("text"), TEXT("string"), TEXT("Localized text value"))
            .Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the asset after setting the entry")),
        FCortexCommandInfo{ TEXT("update_string_table"), TEXT("Apply ordered StringTable batch mutations") }
            .Required(TEXT("string_table_path"), TEXT("string"), TEXT("StringTable asset path"))
            .Required(TEXT("operations"), TEXT("array"), TEXT("Ordered mutations; each entry is an object with type and its fields, all required, e.g. {\"type\": \"set\", \"key\": \"Menu.Play\", \"source_string\": \"Play\"}. {type: set, key, source_string} adds or overwrites an entry; {type: rename, old_key, new_key}; {type: copy, old_key, new_key}; {type: delete, key}; {type: replace_all, old_prefix, new_prefix} renames every key that starts with old_prefix (ignores case). Only source_string and new_prefix may be empty. A rename, copy or replace_all onto another existing key fails; without allow_partial one failed entry blocks the whole batch. A malformed entry always rejects the whole request"))
            .Required(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview without mutating; must be explicit"))
            .Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the asset after applying mutations"))
            .Optional(TEXT("verbose"), TEXT("boolean"), TEXT("Include full mutation arrays"))
            .Optional(TEXT("allow_partial"), TEXT("boolean"), TEXT("Skip invalid operations and apply valid ones")),
        FCortexCommandInfo{ TEXT("search_assets"), TEXT("Asset Registry search; count_only reports the exact filtered population in count/total_matches with no rows") }
            .Optional(TEXT("query"), TEXT("string"), TEXT("Search text"))
            .Optional(TEXT("class_names"), TEXT("array"), TEXT("Allowed asset classes (exact class names)"))
            .Optional(TEXT("path_prefixes"), TEXT("array"), TEXT("Allowed canonical package folders (recursive)"))
            .Optional(TEXT("fields"), TEXT("array"), TEXT("Projection fields: path, name, class_name, package_path"))
            .Optional(TEXT("count_only"), TEXT("boolean"), TEXT("Return only the exact filtered population: count equals total_matches and assets is empty"))
            .Optional(TEXT("offset"), TEXT("number"), TEXT("Result offset for paging"))
            .Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum assets to return"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("list_curve_tables"), TEXT("List CurveTables") }
            .Optional(TEXT("path_filter"), TEXT("string"), TEXT("Optional asset path prefix")),
        FCortexCommandInfo{ TEXT("get_curve_table"), TEXT("Get curve rows") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("CurveTable asset path"))
            .Optional(TEXT("row_name"), TEXT("string"), TEXT("Optional row filter")),
        FCortexCommandInfo{ TEXT("update_curve_table_row"), TEXT("Update curve row") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("CurveTable asset path"))
            .Required(TEXT("row_name"), TEXT("string"), TEXT("Curve row identifier"))
            .Required(TEXT("keys"), TEXT("array"), TEXT("Curve keys to apply: array of {time, value} objects")),
        FCortexCommandInfo{ TEXT("get_curve"), TEXT("Read a standalone UCurveFloat/UCurveVector/UCurveLinearColor asset with full key data (interp/tangent modes, tangents, weights), default value and extrapolation. curve filters one channel (Float; X/Y/Z; R/G/B/A); max_keys > 0 emits the first N keys per curve and reports key_count, returned_keys and keys_truncated") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Curve asset path"))
            .Optional(TEXT("curve"), TEXT("string"), TEXT("Channel filter: Float; X, Y, Z; R, G, B, A"))
            .Optional(TEXT("max_keys"), TEXT("number"), TEXT("Maximum keys emitted per curve (default 0 = every key)"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("set_curve_keys"), TEXT("Replace one standalone curve channel's keys with full rich-curve key fields. times must be finite, unique and strictly increasing; omitted modes default to RCIM_Cubic/RCTM_Auto. Optional default_value/pre_infinity_extrap/post_infinity_extrap are applied when present; the package is marked dirty and never saved") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Curve asset path"))
            .Required(TEXT("keys"), TEXT("array"), TEXT("Keys: {time, value, interp_mode, tangent_mode, tangent_weight_mode, arrive_tangent, leave_tangent, arrive_tangent_weight, leave_tangent_weight}"))
            .Optional(TEXT("curve"), TEXT("string"), TEXT("Channel to replace; required for vector/color assets"))
            .Optional(TEXT("default_value"), TEXT("number"), TEXT("Curve default value"))
            .Optional(TEXT("pre_infinity_extrap"), TEXT("string"), TEXT("Pre-infinity extrapolation"))
            .Optional(TEXT("post_infinity_extrap"), TEXT("string"), TEXT("Post-infinity extrapolation")),
        FCortexCommandInfo{ TEXT("export_datatable_json"), TEXT("Export DataTable rows to a JSON file and return a compact summary") }
            .Required(TEXT("table_path"), TEXT("string"), TEXT("DataTable or CompositeDataTable asset path"))
            .Required(TEXT("out_path"), TEXT("string"), TEXT("Output JSON file path"))
            .Optional(TEXT("fields"), TEXT("array"), TEXT("Subset of row fields to serialize"))
            .Optional(TEXT("row_names"), TEXT("array"), TEXT("Exact row names to export"))
            .Optional(TEXT("row_name_pattern"), TEXT("string"), TEXT("Wildcard row-name filter"))
            .Optional(TEXT("include_schema"), TEXT("boolean"), TEXT("Include row struct schema metadata in the file")),
        FCortexCommandInfo{ TEXT("export_string_table_json"), TEXT("Export StringTable entries to a JSON file and return a compact summary") }
            .Required(TEXT("string_table_path"), TEXT("string"), TEXT("StringTable asset path"))
            .Required(TEXT("out_path"), TEXT("string"), TEXT("Output JSON file path"))
            .Optional(TEXT("key_pattern"), TEXT("string"), TEXT("Wildcard key filter")),
        FCortexCommandInfo{ TEXT("export_data_assets_json"), TEXT("Export DataAsset catalog entries or properties to a JSON file and return a compact summary") }
            .Required(TEXT("out_path"), TEXT("string"), TEXT("Output JSON file path"))
            .Optional(TEXT("class_name"), TEXT("string"), TEXT("DataAsset class filter"))
            .Optional(TEXT("class_filter"), TEXT("string"), TEXT("Compatibility alias for class_name"))
            .Optional(TEXT("path_filter"), TEXT("string"), TEXT("Asset path prefix filter"))
            .Optional(TEXT("asset_paths"), TEXT("array"), TEXT("Explicit asset paths"))
            .Optional(TEXT("include_properties"), TEXT("boolean"), TEXT("Load assets and serialize editable/exportable properties"))
            .Optional(TEXT("allow_partial"), TEXT("boolean"), TEXT("Permit omitted assets from blocking serialization issues; warning-only issues return success with partial=true")),
        FCortexCommandInfo{ TEXT("export_bulk_json"), TEXT("Export multiple typed data resources to JSON files under one output directory") }
            .Required(TEXT("out_dir"), TEXT("string"), TEXT("Base output directory"))
            .Required(TEXT("items"), TEXT("array"), TEXT("Typed export specs. Each item requires type=datatable|string_table|data_assets, optional name, and optional relative out_path. datatable items use table_path plus optional fields/row_names/row_name_pattern/include_schema. string_table items use string_table_path plus optional key_pattern. data_assets items use class_name/path_filter/asset_paths/include_properties. Item out_path values are always relative to out_dir."))
            .Optional(TEXT("allow_partial"), TEXT("boolean"), TEXT("Continue independent item exports after failures")),
        FCortexCommandInfo{ TEXT("export_schema_json"), TEXT("Export deterministic Data-domain schema snapshots to a JSON file and return a compact summary") }
            .Required(TEXT("out_path"), TEXT("string"), TEXT("Output JSON file path"))
            .Optional(TEXT("datatable_paths"), TEXT("array"), TEXT("Explicit DataTable object paths to include"))
            .Optional(TEXT("struct_names"), TEXT("array"), TEXT("Explicit UStruct names to seed the struct closure"))
            .Optional(TEXT("data_asset_classes"), TEXT("array"), TEXT("Explicit DataAsset classes to include"))
            .Optional(TEXT("string_table_paths"), TEXT("array"), TEXT("Explicit StringTable object paths to include"))
            .Optional(TEXT("include_inherited"), TEXT("boolean"), TEXT("Include inherited struct fields and class properties; defaults to true")),
        FCortexCommandInfo{ TEXT("compare_data_json"), TEXT("Compare two structured JSON files and write a deterministic reconcile report") }
            .Required(TEXT("left_path"), TEXT("string"), TEXT("First JSON input path"))
            .Required(TEXT("right_path"), TEXT("string"), TEXT("Second JSON input path"))
            .Required(TEXT("report_path"), TEXT("string"), TEXT("Output reconcile report path"))
            .Optional(TEXT("mode"), TEXT("string"), TEXT("datatable_rows, string_table_entries, data_assets, or auto; defaults to auto"))
            .Optional(TEXT("key_field"), TEXT("string"), TEXT("Explicit identity field for external record shapes"))
            .Optional(TEXT("ignore_fields"), TEXT("array"), TEXT("Top-level normalized field names to ignore"))
            .Optional(TEXT("include_equal"), TEXT("boolean"), TEXT("Include unchanged normalized records in the report")),
        FCortexCommandInfo{ TEXT("apply_import_ops_json"), TEXT("Apply a validated CortexData import operation queue from a JSON file and write a detailed report") }
            .Required(TEXT("ops_path"), TEXT("string"), TEXT("Input operation queue JSON file path"))
            .Required(TEXT("report_path"), TEXT("string"), TEXT("Output execution report JSON file path"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview without mutating; defaults to true"))
            .Optional(TEXT("apply"), TEXT("boolean"), TEXT("Must be true with dry_run=false for mutation"))
            .Optional(TEXT("stop_on_error"), TEXT("boolean"), TEXT("Stop after first failed operation; defaults to true"))
            .Optional(TEXT("query_back"), TEXT("boolean"), TEXT("Verify affected targets after real apply; defaults to true"))
            .Optional(TEXT("allow_partial"), TEXT("boolean"), TEXT("Permit partial execution summary; defaults to false")),
        FCortexCommandInfo{ TEXT("plan_type_replacement"), TEXT("Plan replacing a user-defined struct (UDS) or enum (UDE) with a native type: returns the exact [CoreRedirects] lines (ObjectRedirects with OverrideClassName, StructRedirects and PropertyRedirects for a struct; EnumRedirects with ValueChanges for an enum), the member/value mapping, the classified hard referencers and an optional pre-redirect baseline export, and writes a plan file (default Saved/CortexTypeReplacement/<name>.plan.json). Never edits an ini: add the lines to Config/DefaultEngine.ini [CoreRedirects], restart the editor, then run verify_type_replacement. Refuses (INVALID_OPERATION, details.problems) an unmatched or type-incompatible member, a nested user-defined type, a native struct that is not an FTableRowBase while a DataTable uses the user struct, a value whose number differs, and an existing redirect for the user type.") }
            .Required(TEXT("user_type"), TEXT("string"), TEXT("User-defined struct or enum asset path (/Game/Folder/UDS_Name)"))
            .Required(TEXT("native_type"), TEXT("string"), TEXT("Native BlueprintType struct or enum: /Script/Module.Name or the type name"))
            .Optional(TEXT("member_map"), TEXT("object"), TEXT("Struct only: {\"<user member friendly name>\":\"<native property>\"} for members whose names differ (default: same name)"))
            .Optional(TEXT("value_map"), TEXT("object"), TEXT("Enum only: {\"<user value token or display name>\":\"<native enumerator>\"} (default: the user display name matches the native enumerator name)"))
            .Optional(TEXT("baseline_dir"), TEXT("string"), TEXT("Directory under Saved, Content or Config: each affected DataTable and DataAsset is exported there with the existing exporters before any redirect exists; verify_type_replacement diffs against these files"))
            .Optional(TEXT("out_path"), TEXT("string"), TEXT("Plan file path (default Saved/CortexTypeReplacement/<name>.plan.json)"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("verify_type_replacement"), TEXT("Verify a user-defined struct/enum -> native replacement against the plan written by plan_type_replacement: probes that the plan's redirects are active in this editor (REDIRECTS_NOT_ACTIVE with the missing lines and the restart instruction when not; nothing is loaded or saved then; Cortex never adds redirects at runtime), loads every affected Blueprint, DataTable and DataAsset, compiles Blueprints, diffs each baseline export (normalized through the plan's member and value maps so a real difference is never masked) against a fresh export with compare_data_json, optionally resaves (explicit save: DIRTY_EDITOR_STATE when an affected package has unsaved changes), and reports what still references the user type in still_referenced. Never deletes the user-defined type: when still_referenced is empty use core.delete_asset, then remove the redirects.") }
            .Required(TEXT("plan_path"), TEXT("string"), TEXT("Plan file written by plan_type_replacement"))
            .Required(TEXT("save"), TEXT("boolean"), TEXT("true resaves the affected assets after verifying them (explicit; requires clean packages); false verifies in memory only"))
            .Optional(TEXT("out_path"), TEXT("string"), TEXT("Write the full per-asset result to this file and keep the response bounded"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("list_user_types"), TEXT("List user-defined struct (UDS) and enum (UDE) assets from the Asset Registry. Loads each matched asset to report field_count (struct member count or enum value count excluding _MAX) and is_blueprint (usable as a Blueprint variable type). path_filter is an asset path prefix") }
            .Optional(TEXT("kind"), TEXT("string"), TEXT("Filter by kind: struct or enum; any other value is refused"))
            .Optional(TEXT("path_filter"), TEXT("string"), TEXT("Optional asset path prefix filter"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("create_user_struct"), TEXT("Create and save a user-defined struct (UDS) asset. fields entries: {name, type, default?, tooltip?}; name is a unique Blueprint-compatible identifier, type accepts bool/int/int64/float/double/string/text/name, struct or enum names/asset paths, Class* object refs, TSubclassOf<Class> class refs and TArray<T> (no nested containers). The engine default boolean member is kept when fields is omitted. dry_run validates everything in a transient package without creating or saving the asset") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Target struct asset path (package or object path under a writable mount)"))
            .Optional(TEXT("fields"), TEXT("array"), TEXT("Initial fields: array of {name, type, default?, tooltip?} objects"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate and preview without creating the asset (default: false)"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_user_struct"), TEXT("Read a user-defined struct (UDS): fields with name (editor friendly name), property_name (GUID-suffixed FProperty name used by DataTable row JSON), type (canonical round-trippable type string), guid, default, tooltip and editable") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("User-defined struct asset path"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("update_user_struct"), TEXT("Edit a user-defined struct in one transaction: add fields, remove field names, rename {old: new}, change_type {field: type}. Names in remove/rename/change_type refer to fields before the call; final field names must stay unique and the struct cannot be emptied. Reports operations, affected hard referencers (DataTables/DataAssets/Blueprints/nested structs), recompiled dependent Blueprints and stale_dependents. dry_run previews; save defaults to true") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("User-defined struct asset path"))
            .Optional(TEXT("add"), TEXT("array"), TEXT("Fields to add: array of {name, type, default?, tooltip?} objects"))
            .Optional(TEXT("remove"), TEXT("array"), TEXT("Field names to remove"))
            .Optional(TEXT("rename"), TEXT("object"), TEXT("Map of existing field name to new name"))
            .Optional(TEXT("change_type"), TEXT("object"), TEXT("Map of field name (existing or added in this call) to new type string"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate and preview without mutating (default: false)"))
            .Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the edited asset package after applying (default: true)"))
            .Optional(TEXT("out_path"), TEXT("string"), TEXT("Write the complete preview/apply result with all referencers to this file and keep the response bounded"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("create_user_enum"), TEXT("Create and save a user-defined enum (UDE) asset. values entries: {name, display_name?} with unique name tokens (stable Blueprint/DataTable identifiers) and display names; up to 254 values; values are stored 0..N-1 in order. dry_run validates in a transient package without creating or saving the asset") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("Target enum asset path (package or object path under a writable mount)"))
            .Required(TEXT("values"), TEXT("array"), TEXT("Enum values: array of {name, display_name?} objects"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate and preview without creating the asset (default: false)"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("get_user_enum"), TEXT("Read a user-defined enum (UDE): values with name (stable short token), display_name, value (integer) and hidden (per-entry Hidden metadata)") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("User-defined enum asset path"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("update_user_enum"), TEXT("Edit a user-defined enum in one transaction: add values, rename display names (stable token/value kept; map key is name or display_name), remove values (renumbers surviving values sequentially; reports renumbered old/new values; refuses HAS_REFERENCES unless force=true, then remaps DataTable row values and warns where not possible). Reports operations, affected_assets, recompiled dependents and stale_dependents. dry_run previews; save defaults to true") }
            .Required(TEXT("asset_path"), TEXT("string"), TEXT("User-defined enum asset path"))
            .Optional(TEXT("add"), TEXT("array"), TEXT("Values to append: array of {name, display_name?} objects (or plain name strings)"))
            .Optional(TEXT("rename"), TEXT("object"), TEXT("Map of enum value key (name or display_name) to new display_name"))
            .Optional(TEXT("remove"), TEXT("array"), TEXT("Enum value keys (name or display_name) to remove"))
            .Optional(TEXT("force"), TEXT("boolean"), TEXT("Allow removing values that are in use or whose removal renumbers surviving values (default: false)"))
            .Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate and preview without mutating (default: false)"))
            .Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the edited asset package after applying (default: true)"))
            .Optional(TEXT("out_path"), TEXT("string"), TEXT("Write the complete preview/apply result with all referencers to this file and keep the response bounded"))
            .StrictParams(),
    };
    return Infos;
}
}

TArray<FCortexCommandInfo> FCortexDataCommandHandler::GetSupportedCommands() const
{
    return DataCommandInfos();
}
