#include "CortexSequencerCommandHandler.h"

#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Operations/CortexSequencerAuthorOps.h"
#include "Operations/CortexSequencerMarkedFrameOps.h"
#include "Operations/CortexSequencerPlaybackOps.h"
#include "Operations/CortexSequencerReadOps.h"
#include "Operations/CortexSequencerValidateOps.h"

FCortexCommandResult FCortexSequencerCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	(void)DeferredCallback;

	if (Command == TEXT("create"))
	{
		return FCortexSequencerAuthorOps::Create(Params);
	}
	if (Command == TEXT("get"))
	{
		return FCortexSequencerReadOps::Get(Params);
	}
	if (Command == TEXT("add_binding"))
	{
		return FCortexSequencerAuthorOps::AddBinding(Params);
	}
	if (Command == TEXT("add_track"))
	{
		return FCortexSequencerAuthorOps::AddTrack(Params);
	}
	if (Command == TEXT("add_section"))
	{
		return FCortexSequencerAuthorOps::AddSection(Params);
	}
	if (Command == TEXT("set_keys"))
	{
		return FCortexSequencerAuthorOps::SetKeys(Params);
	}
	if (Command == TEXT("add_event_key"))
	{
		return FCortexSequencerAuthorOps::AddEventKey(Params);
	}
	if (Command == TEXT("set_range"))
	{
		return FCortexSequencerAuthorOps::SetRange(Params);
	}
	if (Command == TEXT("validate"))
	{
		return FCortexSequencerValidateOps::Validate(Params);
	}
	if (Command == TEXT("add_marked_frame"))
	{
		return FCortexSequencerMarkedFrameOps::Add(Params);
	}
	if (Command == TEXT("remove_marked_frame"))
	{
		return FCortexSequencerMarkedFrameOps::Remove(Params);
	}
	if (Command == TEXT("open"))
	{
		return FCortexSequencerPlaybackOps::Open(Params);
	}
	if (Command == TEXT("play"))
	{
		return FCortexSequencerPlaybackOps::Play(Params);
	}
	if (Command == TEXT("pause"))
	{
		return FCortexSequencerPlaybackOps::Pause(Params);
	}
	if (Command == TEXT("set_playback_time"))
	{
		return FCortexSequencerPlaybackOps::SetPlaybackTime(Params);
	}
	if (Command == TEXT("get_playback_state"))
	{
		return FCortexSequencerPlaybackOps::GetPlaybackState(Params);
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown sequencer command: %s"), *Command));
}

TArray<FCortexCommandInfo> FCortexSequencerCommandHandler::GetSupportedCommands() const
{
	TArray<FCortexCommandInfo> Commands;

	Commands.Add(
		FCortexCommandInfo{
			TEXT("create"),
			TEXT("Create a Level Sequence asset with explicit display rate and tick resolution. Saves by default. Mutating.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("New LevelSequence object or package path"))
			.Optional(TEXT("display_rate"), TEXT("object"), TEXT("{numerator, denominator}; default engine display rate"))
			.Optional(TEXT("tick_resolution"), TEXT("object"), TEXT("{numerator, denominator}; default engine tick resolution"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the new package to disk; default true"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("get"),
			TEXT("Read the complete canonical sequence model: rates, playback range, bindings, tracks, sections, channels, keys and fingerprint. Read-only.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path"))
			.Optional(TEXT("key_limit"), TEXT("number"), TEXT("Maximum keys per channel; default 200, max 2000"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_binding"),
			TEXT("Add a possessable binding to a level actor, or a spawnable binding from an actor class, Blueprint or instance. Mutating; pass the current fingerprint.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from sequencer.get"))
			.Optional(TEXT("actor"), TEXT("string"), TEXT("Editor-world actor label, name or object path; exactly one of actor or spawnable"))
			.Optional(TEXT("component"), TEXT("string"), TEXT("Component name on actor; binds that component under the actor (for material, particle and animation tracks)"))
			.Optional(TEXT("spawnable"), TEXT("string"), TEXT("Actor class, Blueprint or actor instance path; exactly one of actor or spawnable"))
			.Optional(TEXT("name"), TEXT("string"), TEXT("Binding display name; defaults to the object name"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; defaults false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_track"),
			TEXT("Add or return the idempotent track for a binding or master track. A spawnable binding reserves track index 0 for the engine's spawn track, so user tracks start at 1; use the returned track_index. Mutating; pass the current fingerprint.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from sequencer.get"))
			.Required(TEXT("track_type"), TEXT("string"), TEXT("transform | float | bool | event | audio | camera_cut | subsequence | shot | material | particle | animation"))
			.Optional(TEXT("binding"), TEXT("string"), TEXT("Binding GUID or unique name; required for transform/float/bool/event/material/particle/animation, rejected for master tracks (audio/camera_cut/subsequence/shot)"))
			.Optional(TEXT("material_slot"), TEXT("number"), TEXT("material track only: material slot of the bound component; default 0"))
			.Optional(TEXT("property"), TEXT("string"), TEXT("Property name or path; required for float/bool and validated on the bound class"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; defaults false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_section"),
			TEXT("Add a half-open [start, end) section to a track created by add_track; spawn and other tracks are refused. A spawnable binding's track 0 is its spawn track, so pass the track_index returned by add_track. start/end and durations are in the required time_unit. Mutating; pass the current fingerprint.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from sequencer.get"))
			.Required(TEXT("track"), TEXT("number"), TEXT("Zero-based track index within the binding or master list, as returned by add_track"))
			.Required(TEXT("start"), TEXT("number"), TEXT("Section start frame in time_unit"))
			.Required(TEXT("end"), TEXT("number"), TEXT("Exclusive section end frame in time_unit; must be greater than start"))
			.Required(TEXT("time_unit"), TEXT("string"), TEXT("tick or display; never silently converted"))
			.Optional(TEXT("binding"), TEXT("string"), TEXT("Binding GUID or unique name; omitted for master tracks"))
			.Optional(TEXT("sound_asset"), TEXT("string"), TEXT("USoundBase asset path for an audio track section"))
			.Optional(TEXT("camera_binding"), TEXT("string"), TEXT("Existing binding GUID or name for a camera-cut section"))
			.Optional(TEXT("sub_sequence"), TEXT("string"), TEXT("LevelSequence path; required for subsequence/shot sections"))
			.Optional(TEXT("start_offset"), TEXT("number"), TEXT("subsequence/shot: offset into the INNER sequence, in time_unit of the inner sequence"))
			.Optional(TEXT("time_scale"), TEXT("number"), TEXT("subsequence/shot: positive play rate of the inner sequence"))
			.Optional(TEXT("loop"), TEXT("boolean"), TEXT("subsequence/shot: loop the inner sequence"))
			.Optional(TEXT("hierarchical_bias"), TEXT("number"), TEXT("subsequence/shot: evaluation priority"))
			.Optional(TEXT("volume"), TEXT("number"), TEXT("audio: volume multiplier, >= 0"))
			.Optional(TEXT("fade_in"), TEXT("number"), TEXT("audio: fade-in duration in time_unit"))
			.Optional(TEXT("fade_out"), TEXT("number"), TEXT("audio: fade-out duration in time_unit; fade_in + fade_out <= length"))
			.Optional(TEXT("attenuation"), TEXT("string"), TEXT("audio: SoundAttenuation asset path; enables the override"))
			.Optional(TEXT("animation"), TEXT("string"), TEXT("animation: AnimSequence path; required, skeleton must be compatible"))
			.Optional(TEXT("play_rate"), TEXT("number"), TEXT("animation: positive play rate"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; defaults false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("set_keys"),
			TEXT("Replace the touched channels' keys on a float, bool, transform, material or particle section; other tracks are refused. A spawnable binding's track 0 is its spawn track, so pass the track_index returned by add_track. Mutating; pass the current fingerprint.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from sequencer.get"))
			.Required(TEXT("track"), TEXT("number"), TEXT("Zero-based track index, as returned by add_track"))
			.Required(TEXT("section"), TEXT("number"), TEXT("Zero-based section index within the track"))
			.Required(TEXT("time_unit"), TEXT("string"), TEXT("tick or display; never silently converted"))
			.Required(TEXT("keys"), TEXT("array"), TEXT("float: {time,value,interp?}; bool: {time,value}; transform: {time,location?,rotation?,scale?,interp?}; material: {time,value: number or [r,g,b,a],interp?}; particle: {time,value: activate|deactivate|trigger}"))
			.Optional(TEXT("parameter"), TEXT("string"), TEXT("material: scalar or vector parameter name; required for material sections"))
			.Optional(TEXT("binding"), TEXT("string"), TEXT("Binding GUID or unique name; omitted for master tracks"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; defaults false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_event_key"),
			TEXT("Add an event key that calls an existing UFUNCTION on the bound object through a generated director endpoint, passing payload values for its parameters. Only event tracks are accepted; pass the track_index returned by add_track. Mutating; requires an existing event section.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from sequencer.get"))
			.Required(TEXT("track"), TEXT("number"), TEXT("Zero-based track index, as returned by add_track"))
			.Required(TEXT("section"), TEXT("number"), TEXT("Zero-based event trigger section index"))
			.Required(TEXT("time"), TEXT("number"), TEXT("Event time in time_unit"))
			.Required(TEXT("time_unit"), TEXT("string"), TEXT("tick or display; never silently converted"))
			.Required(TEXT("function"), TEXT("string"), TEXT("Existing UFUNCTION on the bound class with no return value or out parameters"))
			.Optional(TEXT("payload"), TEXT("object"), TEXT("{ParamName: value} for every parameter; bool/number/string, asset path for object refs, export text for structs (\"1,2,3\" vector/rotator)"))
			.Optional(TEXT("binding"), TEXT("string"), TEXT("Binding GUID or unique name; required for event tracks"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; defaults false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("set_range"),
			TEXT("Set the half-open [start, end) playback range in the required time_unit. Mutating; pass the current fingerprint.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from sequencer.get"))
			.Required(TEXT("start"), TEXT("number"), TEXT("Playback start frame in time_unit"))
			.Required(TEXT("end"), TEXT("number"), TEXT("Exclusive playback end frame in time_unit; must be greater than start"))
			.Required(TEXT("time_unit"), TEXT("string"), TEXT("tick or display; never silently converted"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; defaults false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_marked_frame"),
			TEXT("Add a marked frame; a duplicate time or label is refused. Read them with get (marked_frames). Mutating; pass the current fingerprint.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from sequencer.get"))
			.Required(TEXT("time"), TEXT("number"), TEXT("Frame in time_unit"))
			.Required(TEXT("time_unit"), TEXT("string"), TEXT("tick or display; never silently converted"))
			.Optional(TEXT("label"), TEXT("string"), TEXT("Unique label; the engine assigns one when omitted"))
			.Optional(TEXT("comment"), TEXT("string"), TEXT("Editor-only note"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; defaults false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("remove_marked_frame"),
			TEXT("Remove one marked frame selected by exactly one of label or time. Mutating; pass the current fingerprint.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from sequencer.get"))
			.Optional(TEXT("label"), TEXT("string"), TEXT("Label of the frame to remove"))
			.Optional(TEXT("time"), TEXT("number"), TEXT("Frame to remove, in time_unit"))
			.Optional(TEXT("time_unit"), TEXT("string"), TEXT("Required with time: tick or display"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; defaults false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("open"),
			TEXT("Open the Sequencer editor for a Level Sequence and return its playback state. Does not mutate the asset.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("play"),
			TEXT("Play the open Sequencer (SEQUENCE_NOT_OPEN otherwise). Editor preview only; never mutates the asset.")
		}
			.Optional(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path; default the current Sequencer"))
			.Optional(TEXT("speed"), TEXT("number"), TEXT("Non-zero play rate; negative plays backwards"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("pause"),
			TEXT("Pause the open Sequencer (SEQUENCE_NOT_OPEN otherwise).")
		}
			.Optional(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path; default the current Sequencer"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("set_playback_time"),
			TEXT("Move the open Sequencer's playhead and evaluate. Works while playing. Never mutates the asset.")
		}
			.Required(TEXT("time"), TEXT("number"), TEXT("Root sequence frame in time_unit"))
			.Required(TEXT("time_unit"), TEXT("string"), TEXT("tick or display; never silently converted"))
			.Optional(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path; default the current Sequencer"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("get_playback_state"),
			TEXT("Read is_open, is_playing, current time (tick, display, subframe), speed and playback range. Read-only.")
		}
			.Optional(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path; default the current Sequencer"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("validate"),
			TEXT("Validate section ranges, key placement, duplicate/sub-frame keys, event endpoints and camera-cut bindings. Read-only.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("LevelSequence asset path"))
			.Optional(TEXT("finding_limit"), TEXT("number"), TEXT("Maximum findings returned; default 200, max 1000"))
	);

	return Commands;
}
