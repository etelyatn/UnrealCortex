# Design: Keep Widget Keyboard Focus in `editor.inject_key` (Issue #475)

## Problem

`editor.inject_key` called `EnsurePIEViewportFocus()` unconditionally inside `DispatchKeyEvent` before every key press and release (including the scheduled `tap` release). That moved Slate keyboard focus off any focused PIE widget onto `SViewport`, breaking UI keyboard navigation (`Down`, `Tab`), `Enter`-activation on buttons, and bubbling into `UUserWidget::NativeOnKeyDown`.

## Decision: Option 2 (`editor.inject_key` `focus="viewport" | "keep"`)

Issue #475 proposed two options:
1. Adding a `key` action to `umg.act` using its virtual Slate user.
2. Adding an optional `focus` parameter (`"viewport"` default, `"keep"` to preserve current focus) to `editor.inject_key`, plus reporting `focused_before` and `focused_after` in the reply.

Option 2 was chosen per KISS/YAGNI:
- Real PIE menus set focus on user 0 (`UWidget::SetKeyboardFocus()` / `SetFocus()` / `SetInputMode_UIOnly` / real clicks), which `editor.inject_key` already drives (`GetUserIndexForKeyboard()`).
- `editor.inject_key` already owns `IsPlayWorldShortcut` refusal and `tap`/`press`/`release` semantics.
- Avoiding `umg.act` `key` avoids duplicating PlayWorld shortcut guards into `CortexUMG` and allows testing navigation from whichever widget currently holds focus without re-targeting a `ref` before each key.

## Contract

- **Parameter:** optional strict string `focus` on `editor.inject_key` (and `kind="key"` steps in `editor.inject_input_sequence`):
  - `"viewport"` (default): existing behavior (`EnsurePIEViewportFocus()` before press and release).
  - `"keep"`: preserves current keyboard focus on press, release, and delayed `tap` release.
  - Any other value or non-string returns `INVALID_FIELD`.
- **Safety guard (`focus="keep"`):** keyboard focus must currently reside inside an active PIE `SViewport` (walking `GetParentWidget()` from `GetUserFocusedWidget(GetUserIndexForKeyboard())`). Focus outside PIE (e.g., Content Browser, Details panel, or null focus) refuses `press` and `tap` with `INVALID_OPERATION` so `focus=keep` cannot inject keys into editor UI or trigger editor modal dialogs. A release, also the delayed one of a `tap`, goes straight to the PIE viewport in which the key is down if focus left PIE, so no key stays down in the game and no editor widget gets it.
- **PlayWorld shortcuts:** `IsPlayWorldShortcut` refusal (`INVALID_OPERATION` unless `allow_editor_shortcut=true`) applies identically in both modes.
- **Response fields:** `focused_before` (focus when the command arrived) and `focused_after` (focus after press/release; for `tap`, immediately after the press, consistent with `press_handled`). Each is `null` or `{name, class, slate_type}`, where `name` and `class` are resolved from `FReflectionMetaData` on the focused `SWidget` or its nearest ancestor with reflection metadata (avoiding any `CortexEditor` -> `UMG` module dependency).

## Excluded Scope

- `umg.act` `action="key"` (virtual user key dispatch) and `focus` on `editor.inject_input_action` (`delivery="mapped_keys"`) were deferred as YAGNI and recorded in `docs/tech-debt/cortex-editor-tech-debt.md` (`TD-EDITOR-009`).
