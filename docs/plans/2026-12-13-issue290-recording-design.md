# Issue 290: sound-start and timed widget-state recording

[UnrealCortex#290](https://github.com/etelyatn/UnrealCortex/issues/290): parity checks of timed UI sequences need two
recordings that were previously a custom Python harness.

## Decisions

### 1. Sound starts: `qa.start_sound_recording` / `qa.stop_sound_recording`

- **Source.** `FAudioDevice::AddNewActiveSound` calls `IActiveSoundUpdateInterface::NotifyActiveSoundCreated` on every
  audio-device subsystem, from the audio thread, for every sound start including 2D one-shots (no audio component).
  A `UAudioEngineSubsystem` (`UCortexQASoundRecorderSubsystem`) implements it and forwards to the process-wide
  `FCortexQASoundRecorder`. Nothing is sampled, so short sounds cannot be missed, and no log is parsed.
- **Shape.** A start/stop pair, not one blocking command: the caller must trigger the UI sequence while recording, and
  a deferred command would hold the connection. `start` takes optional `duration` (window; later starts are not
  stored) and `max_events` (default 1000, drops are counted). `stop` returns the events: `sound` asset path,
  `time_seconds` since start, `play_order`, `world`, `world_id`, `owner`, `audio_component`; plus `count`,
  `dropped_count`, `window_ended`, `elapsed_seconds`.
- **Dedup.** A virtualized loop that becomes audible again is announced again with the same play order; one event per
  play order.
- **Threading.** One lock guards the recorder; `Start`/`Stop` run on the game thread, `OnSoundStarted` on the audio
  thread. The world is stored as a weak pointer and resolved to a name on the game thread at stop.
- **Scope.** Does not require PIE (the editor audio device also reports). One recording at a time; a second start is
  `INVALID_OPERATION`.

### 2. Timed widget states: `umg.record_live_widgets`

- Reuses the `get_live_widgets` selectors (`widget_class`, `widgets`, `include_properties`, `max_instances`) and its
  readback, so a recording covers exactly what the single readback covers (texts, colors via style, visibility,
  switcher index via properties, transitions) and gains any later readback field for free.
- A core-ticker callback samples once per frame, flattens the readback with the existing diff flattening, and records
  a transition when a leaf appears, changes or vanishes: `time` (real seconds since start), `world_time`, `frame`,
  `path`, `from`, `to`. The baseline is returned as `initial`. Two runs diff by path.
- Bounds: `duration` required, `(0, 60]`; optional `until {path, value}` stops on the sample that met it; optional
  `paths` prefix filter (geometry changes constantly otherwise); `max_transitions` (default 2000) stops the recording
  with `truncated=true`.
- Deferred answer (timeout `duration` + 5 s). PIE ending mid-recording answers `stopped_by: pie_ended` with the data
  collected so far instead of an error. Not allowed in `core.batch`.

## Non-goals

- Per-frame sampling of arbitrary actor state, audio parameter or playback-position tracking, sound stop events.
- Material parameters in the readback (#288 item 3): the recording picks them up when the readback gains them.
