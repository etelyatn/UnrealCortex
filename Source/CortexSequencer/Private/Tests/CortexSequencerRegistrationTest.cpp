#include "Misc/AutomationTest.h"

#include "CortexSequencerCommandHandler.h"
#include "Modules/ModuleManager.h"

namespace
{
const FCortexCommandInfo* FindCommand(const TArray<FCortexCommandInfo>& Commands, const TCHAR* Name)
{
	return Commands.FindByPredicate([Name](const FCortexCommandInfo& Command)
	{
		return Command.Name == Name;
	});
}

bool HasParam(const FCortexCommandInfo& Command, const TCHAR* Name, bool bRequired)
{
	const FCortexParamInfo* Param = Command.Params.FindByPredicate([Name](const FCortexParamInfo& Candidate)
	{
		return Candidate.Name == Name;
	});
	return Param != nullptr && Param->bRequired == bRequired;
}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerModuleLoadTest,
	"Cortex.Sequencer.ModuleLoad",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerModuleLoadTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	TestTrue(TEXT("CortexSequencer module exists"), FModuleManager::Get().ModuleExists(TEXT("CortexSequencer")));
	FModuleManager::LoadModuleChecked<IModuleInterface>(TEXT("CortexSequencer"));
	TestTrue(TEXT("CortexSequencer module is loaded"), FModuleManager::Get().IsModuleLoaded(TEXT("CortexSequencer")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerCapabilitiesTest,
	"Cortex.Sequencer.Capabilities.ReadOnly",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerCapabilitiesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FCortexSequencerCommandHandler Handler;
	const TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();

	TestEqual(TEXT("the sequencer domain exposes sixteen commands"), Commands.Num(), 16);

	const FCortexCommandInfo* Create = FindCommand(Commands, TEXT("create"));
	if (TestNotNull(TEXT("create is declared"), Create))
	{
		TestTrue(TEXT("create asset_path is required"), HasParam(*Create, TEXT("asset_path"), true));
		TestTrue(TEXT("create display_rate is optional"), HasParam(*Create, TEXT("display_rate"), false));
		TestTrue(TEXT("create tick_resolution is optional"), HasParam(*Create, TEXT("tick_resolution"), false));
		TestTrue(TEXT("create save is optional"), HasParam(*Create, TEXT("save"), false));
	}

	const FCortexCommandInfo* Get = FindCommand(Commands, TEXT("get"));
	if (TestNotNull(TEXT("get is declared"), Get))
	{
		TestTrue(TEXT("get asset_path is required"), HasParam(*Get, TEXT("asset_path"), true));
		TestTrue(TEXT("get key_limit is optional"), HasParam(*Get, TEXT("key_limit"), false));
	}

	const FCortexCommandInfo* AddBinding = FindCommand(Commands, TEXT("add_binding"));
	if (TestNotNull(TEXT("add_binding is declared"), AddBinding))
	{
		TestTrue(TEXT("add_binding asset_path is required"), HasParam(*AddBinding, TEXT("asset_path"), true));
		TestTrue(TEXT("add_binding expected_fingerprint is required"), HasParam(*AddBinding, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("add_binding actor is optional"), HasParam(*AddBinding, TEXT("actor"), false));
		TestTrue(TEXT("add_binding spawnable is optional"), HasParam(*AddBinding, TEXT("spawnable"), false));
		TestTrue(TEXT("add_binding name is optional"), HasParam(*AddBinding, TEXT("name"), false));
		TestTrue(TEXT("add_binding save is optional"), HasParam(*AddBinding, TEXT("save"), false));
	}

	const FCortexCommandInfo* AddTrack = FindCommand(Commands, TEXT("add_track"));
	if (TestNotNull(TEXT("add_track is declared"), AddTrack))
	{
		TestTrue(TEXT("add_track asset_path is required"), HasParam(*AddTrack, TEXT("asset_path"), true));
		TestTrue(TEXT("add_track expected_fingerprint is required"), HasParam(*AddTrack, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("add_track track_type is required"), HasParam(*AddTrack, TEXT("track_type"), true));
		TestTrue(TEXT("add_track binding is optional"), HasParam(*AddTrack, TEXT("binding"), false));
		TestTrue(TEXT("add_track property is optional"), HasParam(*AddTrack, TEXT("property"), false));
		TestTrue(TEXT("add_track save is optional"), HasParam(*AddTrack, TEXT("save"), false));
	}

	const FCortexCommandInfo* AddSection = FindCommand(Commands, TEXT("add_section"));
	if (TestNotNull(TEXT("add_section is declared"), AddSection))
	{
		TestTrue(TEXT("add_section asset_path is required"), HasParam(*AddSection, TEXT("asset_path"), true));
		TestTrue(TEXT("add_section expected_fingerprint is required"), HasParam(*AddSection, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("add_section track is required"), HasParam(*AddSection, TEXT("track"), true));
		TestTrue(TEXT("add_section start is required"), HasParam(*AddSection, TEXT("start"), true));
		TestTrue(TEXT("add_section end is required"), HasParam(*AddSection, TEXT("end"), true));
		TestTrue(TEXT("add_section time_unit is required"), HasParam(*AddSection, TEXT("time_unit"), true));
		TestTrue(TEXT("add_section binding is optional"), HasParam(*AddSection, TEXT("binding"), false));
		TestTrue(TEXT("add_section sound_asset is optional"), HasParam(*AddSection, TEXT("sound_asset"), false));
		TestTrue(TEXT("add_section camera_binding is optional"), HasParam(*AddSection, TEXT("camera_binding"), false));
		TestTrue(TEXT("add_section save is optional"), HasParam(*AddSection, TEXT("save"), false));
	}

	const FCortexCommandInfo* SetKeys = FindCommand(Commands, TEXT("set_keys"));
	if (TestNotNull(TEXT("set_keys is declared"), SetKeys))
	{
		TestTrue(TEXT("set_keys asset_path is required"), HasParam(*SetKeys, TEXT("asset_path"), true));
		TestTrue(TEXT("set_keys expected_fingerprint is required"), HasParam(*SetKeys, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("set_keys track is required"), HasParam(*SetKeys, TEXT("track"), true));
		TestTrue(TEXT("set_keys section is required"), HasParam(*SetKeys, TEXT("section"), true));
		TestTrue(TEXT("set_keys time_unit is required"), HasParam(*SetKeys, TEXT("time_unit"), true));
		TestTrue(TEXT("set_keys keys is required"), HasParam(*SetKeys, TEXT("keys"), true));
		TestTrue(TEXT("set_keys binding is optional"), HasParam(*SetKeys, TEXT("binding"), false));
		TestTrue(TEXT("set_keys save is optional"), HasParam(*SetKeys, TEXT("save"), false));
	}

	const FCortexCommandInfo* AddEventKey = FindCommand(Commands, TEXT("add_event_key"));
	if (TestNotNull(TEXT("add_event_key is declared"), AddEventKey))
	{
		TestTrue(TEXT("add_event_key asset_path is required"), HasParam(*AddEventKey, TEXT("asset_path"), true));
		TestTrue(TEXT("add_event_key expected_fingerprint is required"), HasParam(*AddEventKey, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("add_event_key track is required"), HasParam(*AddEventKey, TEXT("track"), true));
		TestTrue(TEXT("add_event_key section is required"), HasParam(*AddEventKey, TEXT("section"), true));
		TestTrue(TEXT("add_event_key time is required"), HasParam(*AddEventKey, TEXT("time"), true));
		TestTrue(TEXT("add_event_key time_unit is required"), HasParam(*AddEventKey, TEXT("time_unit"), true));
		TestTrue(TEXT("add_event_key function is required"), HasParam(*AddEventKey, TEXT("function"), true));
		TestTrue(TEXT("add_event_key binding is optional"), HasParam(*AddEventKey, TEXT("binding"), false));
		TestTrue(TEXT("add_event_key save is optional"), HasParam(*AddEventKey, TEXT("save"), false));
	}

	const FCortexCommandInfo* SetRange = FindCommand(Commands, TEXT("set_range"));
	if (TestNotNull(TEXT("set_range is declared"), SetRange))
	{
		TestTrue(TEXT("set_range asset_path is required"), HasParam(*SetRange, TEXT("asset_path"), true));
		TestTrue(TEXT("set_range expected_fingerprint is required"), HasParam(*SetRange, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("set_range start is required"), HasParam(*SetRange, TEXT("start"), true));
		TestTrue(TEXT("set_range end is required"), HasParam(*SetRange, TEXT("end"), true));
		TestTrue(TEXT("set_range time_unit is required"), HasParam(*SetRange, TEXT("time_unit"), true));
		TestTrue(TEXT("set_range save is optional"), HasParam(*SetRange, TEXT("save"), false));
	}

	const FCortexCommandInfo* Validate = FindCommand(Commands, TEXT("validate"));
	if (TestNotNull(TEXT("validate is declared"), Validate))
	{
		TestTrue(TEXT("validate asset_path is required"), HasParam(*Validate, TEXT("asset_path"), true));
	}

	const TSet<FString> ExpectedNames = {
		TEXT("create"),
		TEXT("get"),
		TEXT("add_binding"),
		TEXT("add_track"),
		TEXT("add_section"),
		TEXT("set_keys"),
		TEXT("add_event_key"),
		TEXT("set_range"),
		TEXT("validate"),
		TEXT("add_marked_frame"),
		TEXT("remove_marked_frame"),
		TEXT("open"),
		TEXT("play"),
		TEXT("pause"),
		TEXT("set_playback_time"),
		TEXT("get_playback_state"),
	};
	for (const FCortexCommandInfo& Command : Commands)
	{
		TestTrue(*FString::Printf(TEXT("unexpected command %s"), *Command.Name), ExpectedNames.Contains(Command.Name));
	}

	return true;
}
