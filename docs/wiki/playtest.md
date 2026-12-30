---
domains: editor, qa
---
# Playtest in PIE

## Use it for
Start the game in the editor, act, verify, capture, stop.

## Example
```
editor_cmd(command="start_pie", params={"mode": "selected_viewport"})
core_cmd(command="run_steps", params={"steps": [
  {"wait": {"type": "delay", "timeout": 1}},
  {"command": "editor.inject_key", "params": {"key": "SpaceBar", "action": "tap"}},
  {"wait": {"type": "player_stopped", "timeout": 5}},
  {"command": "qa.get_player_state"}]})
editor_cmd(command="capture_screenshot", params={"source": "pie", "max_width": 640})
editor_cmd(command="stop_pie")
```

Held keys and timed input:
```
editor_cmd(command="inject_input_sequence", params={"steps": [
  {"at_ms": 0, "kind": "key", "key": "W", "action": "press"},
  {"at_ms": 800, "kind": "key", "key": "W", "action": "release"}]})
```
Step `kind` is `key` (`press`, `release`, `tap`), `mouse` (`click`, `press`, `release`, `move`,
`scroll`; [drag, real mouse](live-ui.md)) or `action`
(`action_name`: the asset path of an Enhanced Input action, preferred over keys when you know it; a
bare name works only once the action is loaded). An `action` lasts one frame: hold it with
`editor.inject_input_continuous {action_name, duration_ms}`, which answers at once.

To turn the view with a key held, put `press`, `qa.look_at` (`points`, `duration_ms`) and
`release` in one `run_steps`.
Read and drive game objects:
```
object_cmd(command="find", params={"class": "CharacterMovementComponent",
    "properties": ["MaxWalkSpeed"]})
object_cmd(command="call", params={"object_path": "pawn", "function": "SetActorLocation",
    "args": {"NewLocation": "(X=0,Y=0,Z=200)", "bSweep": false, "bTeleport": true}})
```
To leave the player's saves alone, `start_pie` with `"save_dir": "isolated"` (covers
`Saved/SaveGames` only); `restart_pie` keeps what was saved.
`save_seed` starts from a set in `.cortex/save_sets/<name>/`.

## Comes back
`start_pie` answers once PIE runs. `run_steps` returns one result per step and
stops at the first failure, also a step whose `expect` (reply path to value) is not met. The budget is 60 s (`timeout_seconds`, max 600).

`observe: {}` on `inject_key`, `inject_mouse`, `umg.act` or `qa.interact` adds
`changes`: viewport widgets added, removed or changed, and new errors and warnings.

## Waits and assertions
`qa.wait_for` types: `delay`, `log_contains`, `widget_exists`, `widget_visible`, `object_property`,
`actor_visible`, `actor_hidden`, `actor_property`, `player_near`, `player_stopped`. Default timeout
5 s. `qa.assert_state` takes only the actor and player types: check names, text and objects with
`wait_for`.

## Traps
- Called alone, a timed-out wait still succeeds with `condition_met: false`; a failed assert has
  `passed: false`; `move_to` has `arrived: false`. `run_steps`, `qa_test_step` and
  `scenario_compose` count these, and `refused: true`, as failed steps.
- Compare with `value`. `"1"` never equals `1`.
- `log_contains` sees lines logged after the wait began: put the click and the wait in one
  `run_steps`, or pass `since_cursor`.
- `editor.get_recent_logs` keeps 30 s (`since_seconds: -1`: all) and returns the oldest first. For
  one command's lines, read `latest_cursor` before it (`count_only: true`) and pass it as
  `since_cursor`. Follow `next_cursor` while `has_more`. `category` is a whole name.
- Waits, `qa.interact` and `qa.move_to` answer while paused; actor/player waits and both actions count
  the pause, other waits use wall clock. A paused `move_to` gives `reason: "paused"`.
- `object.call` returns vectors and structs as engine text. A batch refuses it, `run_steps` takes it.
- `$steps[N]` references reach object fields only, not list items such as `matches[0].ref`.
- `start_pie` compiles changed Blueprints without saving them; errors refuse it unless listed in
  `allow_errored_blueprints`.
- `capture_screenshot` without `source: "pie"` drops the UI, with no error, when the game window is
  hidden.

## Instead of
A screenshot to check state: `observe`, `qa.observe_state` or an `object_property` wait (a picture
for visuals, Canvas HUD or Slate-only UI). `observe_state` lists all widgets: narrow with `include`
(`player`, `logs`) or `max_widgets`. UI clicks: [live-ui](live-ui.md). `max_width`, `widget` or
`region` shrink a picture.
Motion: `frames` returns one contact sheet. A visual change: `compare_to` an earlier capture's
`path`, adding `region` when a moving sky or particles count. The picture and both options need a direct
`editor_cmd` call.
