# inject_mouse press and release: implementation (#506)

- `FCortexEditorPIEState` keeps one `FHeldMouseButton` per button, for a `press` and for a `click`
  during its `hold_ms`: position, route, the recorded release for a closed connection (its id also
  tells one hold from a later one), how to let go, and the click's pending answer.
- `CortexEditorInputOps.cpp`: `ReleaseHeldMouseButton` is the one release for a click's ticker, a
  closed connection and a refused sequence step. `TakeOverMouseButton` runs before a new press.
- `FCortexCaptureInBackground` lets Slate grant capture for the length of the press only.
- A `target: pie_window` press focuses the PIE viewport first. Otherwise Slate focuses it after the
  press and the game viewport takes the capture from the pressed widget.

## Verification

Tests in `CortexEditorIssue506Test.cpp`, each seen failing first:

- `Cortex.Editor.Input.PIE.MousePressMoveRelease`: capture and drag-and-drop, in front and in the
  background, both routes.
- `Cortex.Editor.Input.PIE.HeldMouseButtonIsReleased`: sequence, closed connection, refused step,
  PIE end.
- `Cortex.Editor.Input.PIE.HeldMouseButtonTakeover`: click and press over each other, refused press,
  a sequence that releases only its own presses, PIE end during a click.

A live run over TCP dragged a UMG slider with `press`, `move`, `release`, released a held press on
disconnect, dragged it with a `pie_window` sequence, and ended PIE with the button held.
