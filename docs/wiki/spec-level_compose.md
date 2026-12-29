---
domains: level
---
# level_compose

```text
Execute a batch of level operations in a single round-trip.

Use this tool for any combination of spawning, modifying, deleting, duplicating,
attaching, or detaching actors. Prefer this over individual tools whenever the
request touches 2+ spawns or 3+ existing actors.

Operations array (each item has an "op" field):

  spawn   - create a new actor
    Required: class (str)
    Optional: id, label, location, rotation, scale, mesh, material,
              anchor (pivot|center|bottom_center|top_center), level (loaded sublevel),
              folder, tags, properties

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
         without spawning or modifying anything, and never returns verification.
```
