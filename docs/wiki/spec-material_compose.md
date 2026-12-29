---
domains: material
---
# material_compose

```text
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
        Inputs: math ops "A"/"B"; single-input ops "Input" (Normalize: "VectorInput"); Lerp "A"/"B"/"Alpha";
        Clamp "Input"/"Min"/"Max"; Power "Base"/"Exp"; TextureSample "Coordinates"/"TextureObject" (the editor shows "UVs"/"Tex");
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
            {"from": "UV.0", "to": "Diffuse.Coordinates"},
            {"from": "Diffuse.RGBA", "to": "Material.BaseColor"},
        ]
    )
```
