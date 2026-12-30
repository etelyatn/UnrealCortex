---
domains: qa
---
# Saved scenarios

## Use it for
A check to repeat after changes: save once, run by name.

## Example
`.cortex/scenarios/door_opens.json` in the project:
```
{"params": {"door": null},
 "steps": [
  {"command": "editor.start_pie"},
  {"wait": {"type": "delay", "timeout": 1}},
  {"command": "qa.get_player_state", "expect": {"is_falling": false}},
  {"wait": {"type": "log_contains", "text": "${door} opened"}}],
 "teardown": [{"command": "editor.stop_pie"}]}
```
```
scenario_compose(scenario_name="door_opens", params={"door": "Door_01"})
```
Steps are [run_steps](playtest.md) steps. `expect` maps reply paths (`items.0.id`) to
required values. `steps=[...]` in the call runs without a file.

## Comes back
A pass is one line. A failure gives the step, its `state`, `new_errors` from the log and a picture.

## Traps
- `teardown` runs after a pass or a fail, also ending a PIE session you started yourself.
- A `null` default makes a param required; `"${x}"` alone keeps the value's type.
- `timeout_seconds` in the file bounds the run (default 60, at most 600).
