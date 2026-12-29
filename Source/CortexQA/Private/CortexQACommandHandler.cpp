#include "CortexQACommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Operations/CortexQAActionOps.h"
#include "Operations/CortexQADelegateOps.h"
#include "Operations/CortexQAAssertOps.h"
#include "Operations/CortexQASetupOps.h"
#include "Operations/CortexQACallWatchOps.h"
#include "Operations/CortexQASoundOps.h"
#include "Operations/CortexQAWorldOps.h"
#include "Operations/CortexQAWidgetOps.h"

FCortexQACommandHandler::FCortexQACommandHandler() = default;

FCortexQACommandHandler::~FCortexQACommandHandler() = default;

FCortexCommandResult FCortexQACommandHandler::Execute(
    const FString& Command,
    const TSharedPtr<FJsonObject>& Params,
    FDeferredResponseCallback DeferredCallback)
{
    if (Command == TEXT("observe_state"))
    {
        return FCortexQAWorldOps::ObserveState(Params);
    }
    if (Command == TEXT("get_actor_state"))
    {
        return FCortexQAWorldOps::GetActorState(Params);
    }
    if (Command == TEXT("get_player_state"))
    {
        return FCortexQAWorldOps::GetPlayerState(Params);
    }
    if (Command == TEXT("look_at"))
    {
        return FCortexQAActionOps::LookAt(Params, MoveTemp(DeferredCallback));
    }
    if (Command == TEXT("interact"))
    {
        return FCortexQAActionOps::Interact(Params, MoveTemp(DeferredCallback));
    }
    if (Command == TEXT("move_to"))
    {
        return FCortexQAActionOps::MoveTo(Params, MoveTemp(DeferredCallback));
    }
    if (Command == TEXT("wait_for"))
    {
        return FCortexQAActionOps::WaitFor(Params, MoveTemp(DeferredCallback));
    }
    if (Command == TEXT("teleport_player"))
    {
        return FCortexQASetupOps::TeleportPlayer(Params);
    }
    if (Command == TEXT("set_actor_property"))
    {
        return FCortexQASetupOps::SetActorProperty(Params);
    }
    if (Command == TEXT("set_random_seed"))
    {
        return FCortexQASetupOps::SetRandomSeed(Params);
    }
    if (Command == TEXT("broadcast_delegate"))
    {
        return FCortexQADelegateOps::BroadcastDelegate(Params);
    }
    if (Command == TEXT("assert_state"))
    {
        return FCortexQAAssertOps::AssertState(Params);
    }
    if (Command == TEXT("interact_widget"))
    {
        return FCortexQAWidgetOps::InteractWidget(Params);
    }
    if (Command == TEXT("start_sound_recording"))
    {
        return FCortexQASoundOps::StartSoundRecording(Params);
    }
    if (Command == TEXT("stop_sound_recording"))
    {
        return FCortexQASoundOps::StopSoundRecording(Params);
    }
    if (Command == TEXT("start_call_watch"))
    {
        return FCortexQACallWatchOps::StartCallWatch(Params);
    }
    if (Command == TEXT("stop_call_watch"))
    {
        return FCortexQACallWatchOps::StopCallWatch(Params);
    }

    return FCortexCommandRouter::Error(
        CortexErrorCodes::UnknownCommand,
        FString::Printf(TEXT("Unknown qa command: %s"), *Command)
    );
}

TArray<FCortexCommandInfo> FCortexQACommandHandler::GetSupportedCommands() const
{
    return {
        FCortexCommandInfo{ TEXT("observe_state"), TEXT("Text snapshot of the running game, in place of most screenshots: player, nearby actors, visible UI text, what the camera aims at, and errors and warnings since the previous snapshot") }
            .Optional(TEXT("include"), TEXT("array"), TEXT("Sections to read: player, actors, ui, aim, logs, game (default all)"))
            .Optional(TEXT("compact"), TEXT("boolean"), TEXT("Short player, actor and game records (default true); false returns the full records"))
            .Optional(TEXT("since_cursor"), TEXT("number"), TEXT("Summarize errors and warnings after this log cursor (default: after the previous snapshot of this PIE run, else PIE start)"))
            .Optional(TEXT("max_widgets"), TEXT("number"), TEXT("Listed widgets per screen read (default 100)"))
            .Optional(TEXT("radius"), TEXT("number"), TEXT("Observation radius"))
            .Optional(TEXT("max_actors"), TEXT("number"), TEXT("Maximum actors to include (default 10 compact, 20 full; at most 200)"))
            .Optional(TEXT("include_los"), TEXT("boolean"), TEXT("Include line-of-sight metadata"))
            .Optional(TEXT("interaction_range"), TEXT("number"), TEXT("Interaction reach distance")),
        FCortexCommandInfo{ TEXT("get_actor_state"), TEXT("Get detailed state for a specific actor in PIE") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("Actor identifier")),
        FCortexCommandInfo{ TEXT("get_player_state"), TEXT("Get detailed player pawn/controller state in PIE") },
        FCortexCommandInfo{ TEXT("look_at"), TEXT("Rotate player control to face a target actor or world location. Aims from the camera viewpoint (PlayerCameraManager camera location, else the pawn view location), not the pawn origin; the response reports control_rotation and view_origin [x,y,z]. Takes exactly one of target or points. With duration_ms the view turns over that PIE game time and the answer is deferred (adds duration_seconds); the call owns the control rotation meanwhile and the newest look_at wins") }
            .Optional(TEXT("target"), TEXT("object"), TEXT("Target actor name or world-space [x,y,z] location"))
            .Optional(TEXT("points"), TEXT("array"), TEXT("Actor names or [x,y,z] to sweep through in order, each taking an equal share of duration_ms; repeat a point to stay on it. Requires duration_ms"))
            .Optional(TEXT("duration_ms"), TEXT("number"), TEXT("Turn at an even rate over this time (above 0, at most 30000); omit to turn at once")),
        FCortexCommandInfo{ TEXT("interact"), TEXT("Press and release a key (default E) for gameplay interaction. Does not aim: use look_at or move_to first") }
            .Optional(TEXT("key"), TEXT("string"), TEXT("Interaction key"))
            .Optional(TEXT("duration"), TEXT("number"), TEXT("Interaction hold duration"))
            .Optional(TEXT("observe"), TEXT("object"), TEXT("After the command, settle and add changes to the reply: added, removed and changed viewport widgets, new errors and warnings. {} or {settle: seconds, default 0.3} or {wait: qa.wait_for params}")),
        FCortexCommandInfo{ TEXT("move_to"), TEXT("Move player to a target actor/location using deferred response") }
            .Required(TEXT("target"), TEXT("object"), TEXT("Target actor or world-space location"))
            .Optional(TEXT("timeout"), TEXT("number"), TEXT("Movement timeout in seconds"))
            .Optional(TEXT("acceptance_radius"), TEXT("number"), TEXT("Arrival distance threshold")),
        FCortexCommandInfo{ TEXT("wait_for"), TEXT("Wait for flat-condition evaluation using deferred response") }
            .Required(TEXT("type"), TEXT("string"), TEXT("delay, actor_visible, actor_hidden, actor_property, player_near, player_stopped, log_contains, widget_exists, widget_visible or object_property"))
            .Optional(TEXT("timeout"), TEXT("number"), TEXT("Wait timeout in seconds"))
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Actor for actor-scoped conditions"))
            .Optional(TEXT("property"), TEXT("string"), TEXT("Property path to inspect"))
            .Optional(TEXT("distance"), TEXT("number"), TEXT("Distance threshold for player_near (default 200)"))
            .Optional(TEXT("value"), TEXT("object"), TEXT("Expected value"))
            .Optional(TEXT("object_path"), TEXT("string"), TEXT("Loaded object for object_property (any UObject; waits until it exists)"))
            .Optional(TEXT("text"), TEXT("string"), TEXT("log_contains: substring of a log line, case-insensitive; widget conditions: substring of the displayed text"))
            .Optional(TEXT("since_cursor"), TEXT("number"), TEXT("log_contains: read lines after this editor.get_recent_logs cursor (default: from the call)"))
            .Optional(TEXT("name"), TEXT("string"), TEXT("Widget name for widget_exists/widget_visible (as umg.find_live)"))
            .Optional(TEXT("class"), TEXT("string"), TEXT("Widget class for widget_exists/widget_visible (as umg.find_live)"))
            .Optional(TEXT("player"), TEXT("integer"), TEXT("Local player index for widget conditions (as umg.find_live)")),
        FCortexCommandInfo{ TEXT("teleport_player"), TEXT("Teleport player pawn to location/rotation in PIE") }
            .Required(TEXT("location"), TEXT("array"), TEXT("World-space teleport destination"))
            .Optional(TEXT("rotation"), TEXT("array"), TEXT("Optional player rotation")),
        FCortexCommandInfo{ TEXT("set_actor_property"), TEXT("Set actor property in PIE world using property path") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("Actor identifier"))
            .Required(TEXT("property"), TEXT("string"), TEXT("Property path"))
            .Required(TEXT("value"), TEXT("object"), TEXT("Property value")),
        FCortexCommandInfo{ TEXT("broadcast_delegate"), TEXT("Broadcast a multicast delegate (inline or sparse) on a PIE actor or one of its components, to exercise the bound handlers. Every signature parameter must be supplied in args; out/return parameters are refused. The response reports bound_count, the number of listeners before the broadcast") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("Actor identifier (label, name or path)"))
            .Optional(TEXT("component"), TEXT("string"), TEXT("Component name on the actor that owns the delegate; omit to use the actor itself"))
            .Required(TEXT("delegate"), TEXT("string"), TEXT("Multicast delegate property name"))
            .Optional(TEXT("args"), TEXT("object"), TEXT("Signature parameters by name; object parameters take an object path, e.g. {\"Target\": \"/Game/Map.Map:PersistentLevel.Actor\", \"Code\": 7}")),
        FCortexCommandInfo{ TEXT("set_random_seed"), TEXT("Set deterministic random seed in PIE world") }
            .Required(TEXT("seed"), TEXT("number"), TEXT("Random seed value")),
        FCortexCommandInfo{ TEXT("assert_state"), TEXT("Assert gameplay state using flat condition parameters") }
            .Required(TEXT("type"), TEXT("string"), TEXT("Assertion type"))
            .Optional(TEXT("actor"), TEXT("string"), TEXT("Actor for actor-scoped assertions"))
            .Optional(TEXT("property"), TEXT("string"), TEXT("Property path"))
            .Optional(TEXT("distance"), TEXT("number"), TEXT("Distance threshold for player_near (default 200)"))
            .Optional(TEXT("value"), TEXT("object"), TEXT("Value the observed state is compared with"))
            .Optional(TEXT("message"), TEXT("string"), TEXT("Assertion failure context")),
        FCortexCommandInfo{ TEXT("interact_widget"), TEXT("Send pointer press, release, click, hover, or scroll to a world-space UWidgetComponent in PIE using its own hit testing, targeted by widget-space x/y or child widget_name; reports which widget received the event") }
            .Required(TEXT("actor"), TEXT("string"), TEXT("PIE actor identifier"))
            .Required(TEXT("action"), TEXT("string"), TEXT("click, press, release, hover, or scroll"))
            .Optional(TEXT("component"), TEXT("string"), TEXT("WidgetComponent name on the actor; optional when the actor has a single WidgetComponent"))
            .Optional(TEXT("widget_name"), TEXT("string"), TEXT("Child UWidget name inside the component's UserWidget; mutually exclusive with x/y"))
            .Optional(TEXT("x"), TEXT("number"), TEXT("Widget-space X coordinate"))
            .Optional(TEXT("y"), TEXT("number"), TEXT("Widget-space Y coordinate"))
            .Optional(TEXT("button"), TEXT("string"), TEXT("left (default), right, or middle; for click/press/release"))
            .Optional(TEXT("scroll_delta"), TEXT("number"), TEXT("Finite non-zero scroll wheel delta; required for scroll"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("start_sound_recording"), TEXT("Start recording sound starts reported by the audio device, including 2D one-shot sounds that create no audio component. Not sampled: every start is announced, so short sounds are not missed. Does not require PIE. Only one recording is active at a time; end it with stop_sound_recording") }
            .Optional(TEXT("duration"), TEXT("number"), TEXT("Window in seconds (> 0, <= 600) after which starts are no longer recorded; omit to record until stopped"))
            .Optional(TEXT("max_events"), TEXT("number"), TEXT("Integer 1-10000, default 1000; starts beyond it are counted in dropped_count"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("stop_sound_recording"), TEXT("Stop the active sound recording and return its starts in order: sound (asset path), time_seconds since start_sound_recording, play_order, world (name, empty when the sound has no world), world_id, owner, audio_component. Also count, dropped_count, window_ended (a duration window had elapsed) and elapsed_seconds") }
            .StrictParams(),
        FCortexCommandInfo{ TEXT("start_call_watch"), TEXT("Start recording calls of chosen UFUNCTIONs on live objects (call watch), for parity checks of calls that leave no readable state. Recorded: calls that reach UFunction::Invoke, i.e. ProcessEvent (native code calling a UFUNCTION or a Blueprint event) and script-VM calls to native functions. Not recorded: a Blueprint function called from Blueprint script, direct C++-to-C++ calls, calls off the game thread; the response lists these limitations. Output and non-const reference parameters, interface functions and custom-thunk functions are refused. Does not require PIE. Only one watch is active at a time; end it with stop_call_watch, which restores the functions") }
            .Optional(TEXT("class"), TEXT("string"), TEXT("Class path whose instances (and subclass instances, including subclass overrides) are watched; exactly one of class or object"))
            .Optional(TEXT("object"), TEXT("string"), TEXT("Object path of the single object to watch; exactly one of class or object"))
            .Required(TEXT("functions"), TEXT("array"), TEXT("Names of UFUNCTIONs to watch"))
            .Optional(TEXT("duration"), TEXT("number"), TEXT("Window in seconds (> 0, <= 600) after which calls are no longer recorded; omit to record until stopped"))
            .Optional(TEXT("max_events"), TEXT("number"), TEXT("Integer 1-10000, default 1000; calls beyond it are counted in dropped_count"))
            .StrictParams(),
        FCortexCommandInfo{ TEXT("stop_call_watch"), TEXT("Stop the active call watch, restore the watched functions and return the calls in order: order, function, target (object path), target_class, time_seconds since start_call_watch, frame (relative to the start frame), world_time_seconds (null without a world), caller (object and function when a script caller is known, else null) and args (parameter values serialized like the readbacks). Also count, dropped_count, window_ended, elapsed_seconds and start_frame") }
            .StrictParams(),
    };
}
