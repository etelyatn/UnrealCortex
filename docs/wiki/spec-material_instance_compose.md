---
domains: material
---
# material_instance_compose

```text
Create a material instance with parameter overrides in a single operation.

Creates a new UMaterialInstanceConstant and sets all specified parameter
overrides. One stop-on-error batch. A failed step deletes the partial instance;
`recovery_action` says if that failed.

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
    On failure returns error summary and failed step info.
```
