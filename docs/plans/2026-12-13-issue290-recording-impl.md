# Issue 290 implementation plan

**Goal:** deliver [UnrealCortex#290](https://github.com/etelyatn/UnrealCortex/issues/290) per
`2026-12-13-issue290-recording-design.md`.

## Steps

1. RED: `CortexQASoundRecordingTest.cpp` (start/stop window, dedup per play order, `max_events`/`duration`, lifecycle
   and field errors) and `CortexUMGLiveWidgetRecordingTest.cpp` (transitions with timestamps, `until`, PIE ended,
   validation, deferred-context requirement).
2. CortexQA: `Audio/CortexQASoundRecorder.{h,cpp}`, `Audio/CortexQASoundRecorderSubsystem.{h,cpp}`,
   `Operations/CortexQASoundOps.{h,cpp}`; register `start_sound_recording` / `stop_sound_recording` in
   `FCortexQACommandHandler`.
3. CortexUMG: `FCortexUMGLiveWidgetOps::RecordLiveWidgets` in `CortexUMGLiveWidgetOps.cpp` (reuses `ParseRequest`,
   `ReadLiveWidgets`, `FlattenInstance`, `LeavesEqual`); register `record_live_widgets` (read-only, deferred).
4. Verify: build, `Cortex.QA.SoundRecording+`, `Cortex.UMG.RecordLiveWidgets+`, `Cortex.UMG+`, `Cortex.QA+`; live
   smoke of a real 2D sound start and a real widget change through MCP.
5. Sync: capabilities fallback (`sync_fallback.py`) and fixture, Python tests, `docs/systems/cortex-qa.md` and
   `cortex-umg.md`, toolkit skills/resources and the pinned MCP surface fixture, plugin patch bump.

## Constraints

- Test helpers use unique prefixes (`Rec*`, `CortexQASound*`) because unity builds merge anonymous namespaces.
- Zero warnings: optional JSON fields are read with `TryGet*`.
