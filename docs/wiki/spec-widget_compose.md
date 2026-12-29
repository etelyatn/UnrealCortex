---
domains: umg
---
# widget_compose

```text
Create a Widget Blueprint screen with full widget hierarchy and styling in a single operation.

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
```
