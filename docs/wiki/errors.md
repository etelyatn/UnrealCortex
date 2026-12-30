---
domains: core
---
# Errors

## Use it for
A call failed. A failure with a code listed here carries the way out in `help`.

| Code | Cause | Way out | Page |
|---|---|---|---|
| `CONNECTION_ERROR` | No editor of this project is reachable | `editor_start`, or check `get_status` | connect |
| `EDITOR_NOT_FOUND` | No live editor matches | `get_status`, `switch_editor` | connect |
| `UNKNOWN_OUTCOME` | The reply was lost after dispatch | Read back first; never repeat a write blindly | |
| `UNKNOWN_COMMAND` | No such command in this editor | Look it up; the plugin build may be older | index |
| `INVALID_FIELD` | Wrong or unknown parameter | `core.get_operation_schema` | |
| `INVALID_INVOCATION_SHAPE` | Fields outside `params` | Use `{command, params}` | |
| `UNSAVED_CHANGES` | Shutdown or restart would lose work | Save, or `force: true` to discard | saving |
| `DIRTY_EDITOR_STATE` | A save needs a clean package, or a rollback could not be verified | Clean package: save or discard first. After a rollback do not save: read back, then `core.reload_asset` | saving |
| `SAVE_FAILED` | Package not written | Check file is writable, then retry | saving |
| `STALE_PRECONDITION` | Fingerprint no longer matches | Read again, pass the new fingerprint | |
| `HAS_REFERENCES` | Something still uses it | Check referencers, then `force` | code-analysis |
| `POTENTIAL_DATA_LOSS` | The change would drop data | Read the listed losses and acknowledge them | blueprint-migration |
| `COMPOSITE_WRITE_BLOCKED` | Composite DataTable | Write the parent table | data |
| `COMPILE_FAILED` | Compile reported errors | Read the diagnostics; the edit may remain | blueprints |
| `PIE_NOT_ACTIVE` | No play session | `editor.start_pie` | playtest |
| `PIE_ALREADY_ACTIVE` | A play session exists | `editor.stop_pie` | playtest |
| `PIE_TERMINATED` | Play ended, or the level changed during a wait | `editor.get_pie_state`: still playing, wait again; else read `editor.get_recent_logs`, start again | playtest |
| `BLUEPRINT_BREAKPOINT_HIT` | Play is paused at a breakpoint | `editor.resume_blueprint_debugger` | playtest |
| `WIDGET_REF_STALE` | The widget was destroyed | `umg.find_live` again | live-ui |
| `EDITOR_BUSY` | Compile, automation or another job runs | Wait and retry | |
| `EDITOR_NOT_READY` | Editor still loading | `editor.wait_ready` | connect |
| `ASSET_NOT_FOUND` | Wrong path | `data.search_assets` | |
| `AMBIGUOUS_ACTOR` | Several actors share the label or name, or match `actor_class` | Pass one actor's object path or name as `actor`; `details.matches` or `details.candidates` list them when present | |
| `NOT_AVAILABLE` | Needs an engine version or plugin this editor lacks | The message names what is missing | |
