---
domains: data, object
---
# Data tables, strings, tags and object properties

## Use it for
DataTables, DataAssets, StringTables, CurveTables, GameplayTags, and any reflected property.

## Example
```
data_cmd(command="list_datatables", params={"path_filter": "/Game/Data"})
data_cmd(command="list_string_tables")
data_cmd(command="get_translations", params={"string_table_path": "/Game/UI/ST_UI",
    "key_pattern": "Menu.*"})
data_cmd(command="query_datatable", params={"table_path": "/Game/Data/DT_Items",
    "fields": ["Price"], "limit": 20})
data_cmd(command="update_datatable_row", params={"table_path": "/Game/Data/DT_Items",
    "row_name": "Sword", "row_data": {"Price": 40}, "dry_run": true})
data_cmd(command="import_datatable_json", params={"table_path": "/Game/Data/DT_Items",
    "rows": [{"row_name": "Bow", "row_data": {"Price": 25}}], "mode": "upsert"})
data_cmd(command="set_translation", params={"string_table_path": "/Game/UI/ST_UI",
    "key": "Menu.Start", "text": "Start"})
object_cmd(command="describe", params={"object_path": "/Game/Data/DA_Config.DA_Config", "depth": 1})
object_cmd(command="set", params={"object_path": "/Game/Data/DA_Config.DA_Config",
    "property_path": "MaxCount", "value": 8, "dry_run": true})
```
Then save: [saving](saving.md).

## Traps
- `add_datatable_row` and `create_data_asset` accept unknown fields: the property keeps its default
  and only `warnings` says so. Read it.
- `import_datatable_json` mode `create` (default) skips existing rows; `upsert` merges fields;
  `replace` empties the table first.
- Composite tables refuse add and import; update and delete write the parent table, which is the
  one to save.
- `update_curve_table_row` replaces all keys of the row; a bad entry is skipped with a warning.
- String table keys are case sensitive. `set_translation` and the `set` operation of
  `update_string_table` create a missing key, so a misspelled key is no error: read the keys first.
- `update_datatable_row` merges nested structs; an array takes the new length (elements merge by
  index) and a map is replaced whole.
- `update_datatable_row` and `update_data_asset` dry runs return the whole old and new value of
  each field you pass, which can be very large.
- A tag added with `register_gameplay_tag` may not resolve until a restart; use `add_gameplay_tag`.

## Instead of
For large raw DataTable, StringTable, or DataAsset reads use `export_datatable_json`,
`export_string_table_json`, `export_data_assets_json`, `export_schema_json`, `export_bulk_json` or
`compare_data_json`: they write files and return compact summaries. Do not read the files back
into the reply. Export paths must lie under `Saved`, `Content` or `Config`.
