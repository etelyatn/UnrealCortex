---
domains: automation, replay
---
# Automation tests and recorded replay

## Use it for
Run Unreal automation tests from a session; replay input a person recorded.

## Automation
```
automation_cmd(command="list_tests", params={"prefix": "Project.", "limit": 50})
automation_cmd(command="run_tests", params={"filters": ["StartsWith:Project."]})
automation_cmd(command="get_run", params={"job_id": "<id>"})
automation_cmd(command="get_run", params={"job_id": "<id>", "field": "tests"})
```
`run_tests` returns at once; poll until `succeeded`, `failed`, `cancelled` or `timed_out`.
- Filters: `StartsWith:Name`, `^Prefix`, `Suffix$`, bare substring, `+` alternatives,
  `Group:Name`, 1 to 32. `exclude` takes the same; `list_tests` also filters by `contains`.
- Refused while automation or PIE is active.
- `field: "tests"` pages state, duration, errors and warnings (10 messages of 512 characters each
  at most). `field: "dirty_packages"` lists unsaved packages, marking `preexisting` ones.
- `cancel_run` returns partial counts and needs the direct connection; `list_reports` lists
  retained runs.
- Unknown ids give `JOB_NOT_FOUND`. Timeouts are cooperative.
- A new test missing from the list needs an editor restart.

## Replay
```
replay_cmd(command="list_recordings")
replay_cmd(command="start_replay", params={"recording_id": 1})
replay_cmd(command="get_run", params={"run_id": "<id>"})
```
- Only recordings a person enabled for AI in the Cortex Replay window are listed. Empty means ask.
- `start_replay` starts its own PIE and refuses while one exists: `editor.stop_pie` first.
- The person's mouse or keyboard stops a run; warn them.
- `Completed` means the input was played, not that the game behaved: assert the outcome yourself.
