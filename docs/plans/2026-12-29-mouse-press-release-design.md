# inject_mouse press and release (#506)

`click` holds a button for at most `hold_ms` (2000 ms) and answers after the release, so a widget
could not be dragged, or held while other commands run. `editor.inject_mouse` gains `press` and
`release`, and `move` carries the held buttons. `inject_input_sequence` mouse steps take the same
actions. `hold_ms` keeps its limit.

## Contract

- One mouse, one button state per button. A command that presses or releases a held button takes it
  over, whichever connection pressed it, as for keys. A `release` while a `click` holds the button is
  that click's release. A `press` or `click` while a `click` holds it completes that click first;
  over a held `press` it lets go without a button up, then presses.
- A held button is released, button up included, when the connection that pressed it closes, or when
  a later step of its own sequence is refused.
- PIE end lets go of every held button without a button up, so nothing is clicked or dropped.
- A press or click captures the mouse while the editor is behind other applications, and does not
  take the real cursor (no cursor lock, no raw mouse mode).
- A refused press changes nothing.

## Limits

- The engine does not let a game viewport capture the mouse while the editor is in the background.
- `inject_key` `press` records no release for a closed connection. Unchanged here.
- Slate synthetic cursor moves are not suppressed: a held drag passed without that.
