---
domains: editor, qa
---
# Playtest in PIE

## Use it for
Start the game in the editor, act, verify, capture, stop. Replaces Python input scripts and sleeps.

## Example
```
editor_cmd(command="start_pie", params={"mode": "selected_viewport"})
core_cmd(command="run_steps", params={"steps": [
  {"wait": {"type": "delay", "timeout": 1}},
  {"command": "editor.inject_key", "params": {"key": "SpaceBar", "action": "tap"}},
  {"wait": {"type": "player_stopped", "timeout": 5}},
  {"command": "qa.get_player_state"}]})
editor_cmd(command="capture_screenshot", params={"max_width": 640})
editor_cmd(command="stop_pie")
```

Held keys and timed input:
```
editor_cmd(command="inject_input_sequence", params={"steps": [
  {"at_ms": 0, "kind": "key", "key": "W", "action": "press"},
  {"at_ms": 800, "kind": "key", "key": "W", "action": "release"}]})
```
Step `kind` is `key` (`press`, `release`, `tap`), `mouse` (`click`, `press`, `release`, `move`,
`scroll`; [drag and hold](live-ui.md)) or `action`
(`action_name`: the asset path of an Enhanced Input action, preferred over keys when you know it; a
bare name works only once the action is loaded).

Turn the view with a key held:
```
core_cmd(command="run_steps", params={"steps": [
  {"command": "editor.inject_key", "params": {"key": "E", "action": "press"}},
  {"command": "qa.look_at", "params": {"points": [[500,-200,0], [500,200,0]], "duration_ms": 2000}},
  {"command": "editor.inject_key", "params": {"key": "E", "action": "release"}}]})
```
`qa.look_at` takes `target` or `points` (actor names or `[x,y,z]`). Points share `duration_ms`
equally; repeat one to stay on it.

Read and drive game objects:
```
object_cmd(command="find", params={"class": "CharacterMovementComponent",
    "properties": ["MaxWalkSpeed"]})
object_cmd(command="call", params={"object_path": "pawn", "function": "SetActorLocation",
    "args": {"NewLocation": "(X=0,Y=0,Z=200)", "bSweep": false, "bTeleport": true}})
```
`object_path` and `outer` also take `player_controller`, `pawn`, `game_instance`, `game_state` and
`subsystem:<Class>`.

## Comes back
`start_pie` answers once PIE runs. `run_steps` returns one result per step and
stops at the first failure. Each step is `{command, params}` or `{wait: {...}}`; the budget is 60 s
(`timeout_seconds`, max 600).

`observe: {}` on `inject_key`, `inject_mouse`, `umg.act` or `qa.interact` adds
`changes`: viewport widgets added, removed or changed, and new errors and warnings. `{wait: {...}}` replaces
the 0.3 s settle.

## Waits and assertions
`qa.wait_for` types: `delay`, `log_contains`, `widget_exists`, `widget_visible`, `object_property`,
`actor_visible`, `actor_hidden`, `actor_property`, `player_near`, `player_stopped`. Default timeout
5 s. `qa.assert_state` takes the actor and player types only: it refuses `name`, `text` and
`object_path`: check those with `wait_for`.

## Traps
- Called alone, a timed-out wait still succeeds with `condition_met: false`; a failed assert has
  `passed: false`; `move_to` has `arrived: false`. `run_steps`, `qa_test_step` and
  `scenario_compose` count these, and `refused: true`, as failed steps.
- Compare with `value`. `"1"` never equals `1`.
- `log_contains` sees lines logged after the wait began: put the click and the wait in one
  `run_steps`, or pass `since_cursor`. `editor.get_recent_logs` keeps only 30 s unless
  `since_seconds: -1`.
- Waits answer while paused. Actor and player timeouts count game time plus paused time; others wall clock.
- `qa.interact` and `qa.move_to` answer while paused too, and their times count the pause. A paused pawn does
  not move: `move_to` gives `arrived: false`, `reason: "paused"`.
- `object.call` reaches BlueprintCallable and BlueprintPure functions of play-session objects.
  Only inputs with a C++ default may be left out. Vectors and structs come back as engine text; inputs take
  text or JSON. No
  undo; a batch refuses it, `run_steps` takes it.
- `$steps[N]` references reach object fields only, not list items such as `matches[0].ref`.

## Instead of
A screenshot to check state: `observe`, `qa.observe_state` or an `object_property` wait (a picture for visuals,
Canvas HUD or Slate-only UI). UI clicks: [live-ui](live-ui.md). `max_width`, `widget` or `region`
shrink a picture; `inline: false` returns only the path.
Motion: `frames` returns one contact sheet. A visual change: pass an earlier capture's `path` as
`compare_to`; a moving sky or particles count, so add `region`. The picture and both options need a
direct `editor_cmd` call, not `run_steps` or a batch.
`capture_editor_panel`: editor panels.
