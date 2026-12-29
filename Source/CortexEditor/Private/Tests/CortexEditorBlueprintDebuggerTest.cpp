#include "Misc/AutomationTest.h"

#include "BlueprintEditorSettings.h"
#include "CortexCommandRouter.h"
#include "CortexEditorCommandHandler.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphNode_Comment.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "Kismet2/Breakpoint.h"
#include "Kismet2/KismetDebugUtilities.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/UnrealType.h"
#include "CortexTestRetire.h"

/**
 * Issue 351: Blueprint breakpoints persist per user and can silently stop an automated PIE run.
 * These tests exercise the pre-flight listing, the enable/disable command, the resume refusal and the
 * start_pie option through the editor command handler. Every test swaps the persisted breakpoint map for an
 * empty one in memory and restores it when it ends normally, so a developer's own breakpoints are never read,
 * changed or counted by a test. The engine saves the editor settings on every breakpoint change, so the ini
 * holds the fixture entries for the duration of a test: a crash in the middle leaves them there.
 */
namespace CortexEditorBlueprintDebuggerTestSupport
{
class FScopedBreakpointSettings
{
public:
	FScopedBreakpointSettings()
		: Settings(GetMutableDefault<UBlueprintEditorSettings>())
		, SavedSettings(Settings->PerBlueprintSettings)
	{
		Settings->PerBlueprintSettings.Reset();
	}

	~FScopedBreakpointSettings()
	{
		Settings->PerBlueprintSettings = SavedSettings;
		Settings->SaveConfig();
	}

private:
	UBlueprintEditorSettings* Settings = nullptr;
	TMap<FString, FPerBlueprintSettings> SavedSettings;
};

struct FFixture
{
	UBlueprint* Blueprint = nullptr;
	UEdGraph* Graph = nullptr;
	UEdGraphNode* Node = nullptr;
	FString BlueprintPath;
	FString NodeName;
	FString NodePath;
};

/** The saved breakpoints of one Blueprint, or null when it has none (the engine's own accessor is protected). */
const TArray<FBlueprintBreakpoint>* FindBreakpoints(const FString& BlueprintPath)
{
	const FPerBlueprintSettings* Entry = GetDefault<UBlueprintEditorSettings>()->PerBlueprintSettings.Find(BlueprintPath);
	return Entry != nullptr && !Entry->Breakpoints.IsEmpty() ? &Entry->Breakpoints : nullptr;
}

bool BuildFixture(FAutomationTestBase& Test, FFixture& OutFixture)
{
	// A garbage-marked Blueprint of an earlier test still lives in its package until the next GC, and
	// CreateBlueprint asserts on a name collision, so every fixture gets its own package.
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(12);
	UPackage* Package = CreatePackage(*FString::Printf(TEXT("/Game/Temp/CortexEditorBlueprintDebuggerTest_%s"), *Suffix));
	if (Package == nullptr)
	{
		return false;
	}
	Package->SetPackageFlags(PKG_PlayInEditor);

	OutFixture.Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(),
		Package,
		TEXT("BP_CortexBreakpointProbe"),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass());
	if (OutFixture.Blueprint == nullptr)
	{
		return false;
	}

	OutFixture.Graph = NewObject<UEdGraph>(OutFixture.Blueprint, TEXT("ProbeGraph"), RF_Transactional);
	OutFixture.Graph->GraphGuid = FGuid::NewGuid();
	OutFixture.Blueprint->UbergraphPages.Add(OutFixture.Graph);

	UEdGraphNode_Comment* Comment = NewObject<UEdGraphNode_Comment>(OutFixture.Graph);
	Comment->CreateNewGuid();
	OutFixture.Graph->AddNode(Comment, false, false);
	OutFixture.Node = Comment;

	OutFixture.BlueprintPath = OutFixture.Blueprint->GetPathName();
	OutFixture.NodeName = Comment->GetName();
	OutFixture.NodePath = Comment->GetPathName();

	FKismetDebugUtilities::CreateBreakpoint(OutFixture.Blueprint, OutFixture.Node, true);
	return Test.TestNotNull(TEXT("Fixture breakpoint is installed"), FindBreakpoints(OutFixture.BlueprintPath));
}

void CleanupFixture(FFixture& Fixture)
{
	if (Fixture.Blueprint != nullptr)
	{
		CortexTest::Retire(Fixture.Blueprint);
	}
}

/** A breakpoint whose Blueprint is not loaded: only the saved soft node path exists, as after a restart. */
void AddUnloadedBreakpoint(const FString& BlueprintPath, const FString& NodePath, bool bEnabled)
{
	UScriptStruct* Struct = FindObject<UScriptStruct>(nullptr, TEXT("/Script/UnrealEd.BlueprintBreakpoint"));
	check(Struct != nullptr);
	FBlueprintBreakpoint Breakpoint;
	CastFieldChecked<FSoftObjectProperty>(Struct->FindPropertyByName(TEXT("Node")))
		->SetPropertyValue_InContainer(&Breakpoint, FSoftObjectPtr(FSoftObjectPath(NodePath)));
	CastFieldChecked<FBoolProperty>(Struct->FindPropertyByName(TEXT("bEnabled")))
		->SetPropertyValue_InContainer(&Breakpoint, bEnabled);
	GetMutableDefault<UBlueprintEditorSettings>()->PerBlueprintSettings.FindOrAdd(BlueprintPath).Breakpoints.Add(Breakpoint);
}

const TSharedPtr<FJsonObject> FindEntry(const FCortexCommandResult& Result, const FString& NodePath)
{
	const TArray<TSharedPtr<FJsonValue>>* Breakpoints = nullptr;
	if (Result.Data.IsValid() && Result.Data->TryGetArrayField(TEXT("breakpoints"), Breakpoints) && Breakpoints != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& Value : *Breakpoints)
		{
			const TSharedPtr<FJsonObject> Entry = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Path;
			if (Entry.IsValid() && Entry->TryGetStringField(TEXT("node_path"), Path) && Path == NodePath)
			{
				return Entry;
			}
		}
	}
	return nullptr;
}

int32 NumberField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
{
	int32 Value = -1;
	if (Object.IsValid())
	{
		Object->TryGetNumberField(Field, Value);
	}
	return Value;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorBlueprintDebuggerListTest,
	"Cortex.Editor.BlueprintDebugger.ListBreakpoints",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorBlueprintDebuggerListTest::RunTest(const FString& Parameters)
{
	using namespace CortexEditorBlueprintDebuggerTestSupport;
	(void)Parameters;

	FScopedBreakpointSettings Scope;
	FFixture Fixture;
	if (!BuildFixture(*this, Fixture))
	{
		CleanupFixture(Fixture);
		return false;
	}

	// The breakpoint the person left in an earlier session: its Blueprint was never loaded in this editor.
	const FString UnloadedBlueprint = TEXT("/Game/Temp/CortexEditorBlueprintDebuggerNotLoaded.CortexEditorBlueprintDebuggerNotLoaded");
	const FString UnloadedNode = UnloadedBlueprint + TEXT(":EventGraph.K2Node_Event_0");
	AddUnloadedBreakpoint(UnloadedBlueprint, UnloadedNode, true);
	// A node inside a collapsed graph has a longer saved path; its graph is the segment before the node.
	const FString NestedNode = UnloadedBlueprint + TEXT(":EventGraph.K2Node_Composite_0.BoundGraph.K2Node_CallFunction_3");
	AddUnloadedBreakpoint(UnloadedBlueprint, NestedNode, false);

	FCortexEditorCommandHandler Handler;
	const FCortexCommandResult Result = Handler.Execute(TEXT("list_blueprint_breakpoints"), MakeShared<FJsonObject>());

	TestTrue(TEXT("list_blueprint_breakpoints succeeds"), Result.bSuccess);
	if (Result.Data.IsValid())
	{
		TestFalse(TEXT("The editor is not paused"), Result.Data->GetBoolField(TEXT("paused")));
		TestTrue(TEXT("paused_at is null while running"), Result.Data->HasTypedField<EJson::Null>(TEXT("paused_at")));
		TestTrue(TEXT("The break-on-exceptions arming is reported"), Result.Data->HasField(TEXT("break_on_exceptions")));
		TestEqual(TEXT("All three breakpoints are listed"), NumberField(Result.Data, TEXT("count")), 3);
		TestEqual(TEXT("Two of them are enabled"), NumberField(Result.Data, TEXT("enabled_count")), 2);

		const TSharedPtr<FJsonObject> Loaded = FindEntry(Result, Fixture.NodePath);
		if (TestTrue(TEXT("The loaded breakpoint is listed by node path"), Loaded.IsValid()))
		{
			TestEqual(TEXT("Blueprint path"), Loaded->GetStringField(TEXT("blueprint_path")), Fixture.BlueprintPath);
			TestEqual(TEXT("Blueprint name"), Loaded->GetStringField(TEXT("blueprint_name")), FString(TEXT("BP_CortexBreakpointProbe")));
			TestEqual(TEXT("Graph name"), Loaded->GetStringField(TEXT("graph_name")), FString(TEXT("ProbeGraph")));
			TestEqual(TEXT("Node name"), Loaded->GetStringField(TEXT("node_name")), Fixture.NodeName);
			TestTrue(TEXT("Enabled"), Loaded->GetBoolField(TEXT("enabled")));
			TestTrue(TEXT("Loaded"), Loaded->GetBoolField(TEXT("loaded")));
			TestEqual(TEXT("Node class"), Loaded->GetStringField(TEXT("node_class")), FString(TEXT("EdGraphNode_Comment")));
		}

		const TSharedPtr<FJsonObject> Unloaded = FindEntry(Result, UnloadedNode);
		if (TestTrue(TEXT("The breakpoint of an unloaded Blueprint is listed from its saved path"), Unloaded.IsValid()))
		{
			TestEqual(TEXT("Blueprint path"), Unloaded->GetStringField(TEXT("blueprint_path")), UnloadedBlueprint);
			TestEqual(TEXT("Graph name comes from the saved path"), Unloaded->GetStringField(TEXT("graph_name")), FString(TEXT("EventGraph")));
			TestEqual(TEXT("Node name comes from the saved path"), Unloaded->GetStringField(TEXT("node_name")), FString(TEXT("K2Node_Event_0")));
			TestTrue(TEXT("Enabled"), Unloaded->GetBoolField(TEXT("enabled")));
			TestFalse(TEXT("Not loaded"), Unloaded->GetBoolField(TEXT("loaded")));
			TestFalse(TEXT("No node title is invented for an unloaded node"), Unloaded->HasField(TEXT("node_title")));
		}

		const TSharedPtr<FJsonObject> Nested = FindEntry(Result, NestedNode);
		if (TestTrue(TEXT("The breakpoint inside a nested graph is listed"), Nested.IsValid()))
		{
			TestEqual(TEXT("The graph is the segment right before the node, not the whole path"),
				Nested->GetStringField(TEXT("graph_name")), FString(TEXT("BoundGraph")));
			TestEqual(TEXT("Node name"), Nested->GetStringField(TEXT("node_name")), FString(TEXT("K2Node_CallFunction_3")));
			TestFalse(TEXT("A disabled breakpoint is reported disabled"), Nested->GetBoolField(TEXT("enabled")));
		}
	}

	CleanupFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorBlueprintDebuggerSetEnabledTest,
	"Cortex.Editor.BlueprintDebugger.SetBreakpointsEnabled",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorBlueprintDebuggerSetEnabledTest::RunTest(const FString& Parameters)
{
	using namespace CortexEditorBlueprintDebuggerTestSupport;
	(void)Parameters;

	FScopedBreakpointSettings Scope;
	FFixture Fixture;
	if (!BuildFixture(*this, Fixture))
	{
		CleanupFixture(Fixture);
		return false;
	}

	// One breakpoint the user had already disabled: disabling everything and restoring by node_paths must
	// leave it disabled, which a plain enable-all could not do.
	const FString DisabledBlueprint = TEXT("/Game/Temp/CortexEditorBlueprintDebuggerDisabled.CortexEditorBlueprintDebuggerDisabled");
	const FString DisabledNode = DisabledBlueprint + TEXT(":EventGraph.K2Node_Event_1");
	AddUnloadedBreakpoint(DisabledBlueprint, DisabledNode, false);

	FCortexEditorCommandHandler Handler;
	const auto SetEnabled = [&Handler](bool bEnabled, const TArray<FString>* NodePaths)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetBoolField(TEXT("enabled"), bEnabled);
		if (NodePaths != nullptr)
		{
			TArray<TSharedPtr<FJsonValue>> Paths;
			for (const FString& Path : *NodePaths)
			{
				Paths.Add(MakeShared<FJsonValueString>(Path));
			}
			Params->SetArrayField(TEXT("node_paths"), Paths);
		}
		return Handler.Execute(TEXT("set_blueprint_breakpoints_enabled"), Params);
	};
	const auto Breakpoint = [&Fixture]() -> const FBlueprintBreakpoint*
	{
		const TArray<FBlueprintBreakpoint>* Breakpoints = FindBreakpoints(Fixture.BlueprintPath);
		return Breakpoints != nullptr && Breakpoints->Num() == 1 ? &(*Breakpoints)[0] : nullptr;
	};

	// Disable all: only the enabled breakpoint changes, and the reply says which.
	const FCortexCommandResult DisableAll = SetEnabled(false, nullptr);
	TestTrue(TEXT("Disabling every breakpoint succeeds"), DisableAll.bSuccess);
	if (DisableAll.Data.IsValid())
	{
		TestEqual(TEXT("Only the enabled breakpoint changed"), NumberField(DisableAll.Data, TEXT("changed")), 1);
		const TArray<TSharedPtr<FJsonValue>>* ChangedPaths = nullptr;
		if (TestTrue(TEXT("changed_node_paths is reported"), DisableAll.Data->TryGetArrayField(TEXT("changed_node_paths"), ChangedPaths)) && ChangedPaths->Num() == 1)
		{
			TestEqual(TEXT("It names the breakpoint that was enabled"), (*ChangedPaths)[0]->AsString(), Fixture.NodePath);
		}
		TestEqual(TEXT("Nothing is enabled afterwards"), NumberField(DisableAll.Data, TEXT("enabled_count")), 0);
	}
	if (const FBlueprintBreakpoint* Installed = Breakpoint())
	{
		TestFalse(TEXT("The loaded breakpoint is disabled in the engine's state"), Installed->IsEnabled());
	}
	else
	{
		AddError(TEXT("The loaded breakpoint is still known"));
	}

	const FCortexCommandResult Repeat = SetEnabled(false, nullptr);
	TestTrue(TEXT("Repeating the disable succeeds"), Repeat.bSuccess);
	TestEqual(TEXT("Nothing changes the second time"), NumberField(Repeat.Data, TEXT("changed")), 0);

	// Restore exactly what was disabled: the breakpoint the user had disabled stays disabled.
	const TArray<FString> Restore = { Fixture.NodePath };
	const FCortexCommandResult RestoreResult = SetEnabled(true, &Restore);
	TestTrue(TEXT("Restoring by node path succeeds"), RestoreResult.bSuccess);
	TestEqual(TEXT("One breakpoint was restored"), NumberField(RestoreResult.Data, TEXT("changed")), 1);
	TestEqual(TEXT("Only the restored breakpoint is enabled"), NumberField(RestoreResult.Data, TEXT("enabled_count")), 1);
	if (const FBlueprintBreakpoint* Installed = Breakpoint())
	{
		TestTrue(TEXT("The restored breakpoint is enabled again"), Installed->IsEnabled());
	}

	// An unknown node path refuses the whole call and changes nothing.
	const TArray<FString> Mixed = { Fixture.NodePath, TEXT("/Game/Temp/NoSuchBlueprint.NoSuchBlueprint:EventGraph.K2Node_Event_9") };
	const FCortexCommandResult Unknown = SetEnabled(false, &Mixed);
	TestFalse(TEXT("An unknown node path is refused"), Unknown.bSuccess);
	TestEqual(TEXT("Unknown path code"), Unknown.ErrorCode, CortexErrorCodes::NodeNotFound);
	if (const FBlueprintBreakpoint* Installed = Breakpoint())
	{
		TestTrue(TEXT("A refused call left the known breakpoint enabled"), Installed->IsEnabled());
	}

	// Parameter refusals.
	const FCortexCommandResult Missing = Handler.Execute(TEXT("set_blueprint_breakpoints_enabled"), MakeShared<FJsonObject>());
	TestFalse(TEXT("A missing enabled field is refused"), Missing.bSuccess);
	TestEqual(TEXT("Missing field code"), Missing.ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> WrongType = MakeShared<FJsonObject>();
	WrongType->SetStringField(TEXT("enabled"), TEXT("yes"));
	const FCortexCommandResult WrongTypeResult = Handler.Execute(TEXT("set_blueprint_breakpoints_enabled"), WrongType);
	TestFalse(TEXT("A non-boolean enabled field is refused"), WrongTypeResult.bSuccess);
	TestEqual(TEXT("Wrong type code"), WrongTypeResult.ErrorCode, CortexErrorCodes::InvalidField);

	const TArray<FString> Empty;
	const FCortexCommandResult EmptyPaths = SetEnabled(false, &Empty);
	TestFalse(TEXT("An empty node_paths array is refused"), EmptyPaths.bSuccess);
	TestEqual(TEXT("Empty node_paths code"), EmptyPaths.ErrorCode, CortexErrorCodes::InvalidField);

	CleanupFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorBlueprintDebuggerResumeRefusalTest,
	"Cortex.Editor.BlueprintDebugger.ResumeRefusesWhenNotPaused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorBlueprintDebuggerResumeRefusalTest::RunTest(const FString& Parameters)
{
	using namespace CortexEditorBlueprintDebuggerTestSupport;
	(void)Parameters;

	FScopedBreakpointSettings Scope;
	FFixture Fixture;
	if (!BuildFixture(*this, Fixture))
	{
		CleanupFixture(Fixture);
		return false;
	}

	FCortexEditorCommandHandler Handler;
	const FCortexCommandResult Result = Handler.Execute(TEXT("resume_blueprint_debugger"), MakeShared<FJsonObject>());

	TestFalse(TEXT("Resuming outside a pause fails"), Result.bSuccess);
	TestEqual(TEXT("Resume refusal code"), Result.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestTrue(TEXT("The refusal names the missing pause"), Result.ErrorMessage.Contains(TEXT("not paused")));
	TestFalse(TEXT("No debugging mode was entered outside the loop"), GIntraFrameDebuggingGameThread);

	// A refused resume must not disable the user's breakpoints.
	const TArray<FBlueprintBreakpoint>* Breakpoints = FindBreakpoints(Fixture.BlueprintPath);
	if (TestNotNull(TEXT("The breakpoint is still known"), Breakpoints))
	{
		TestTrue(TEXT("A refused resume left the breakpoint enabled"), Breakpoints->Num() == 1 && (*Breakpoints)[0].IsEnabled());
	}

	TSharedPtr<FJsonObject> WrongType = MakeShared<FJsonObject>();
	WrongType->SetStringField(TEXT("disable_breakpoints"), TEXT("no"));
	const FCortexCommandResult WrongTypeResult = Handler.Execute(TEXT("resume_blueprint_debugger"), WrongType);
	TestEqual(TEXT("A non-boolean disable_breakpoints is INVALID_FIELD"), WrongTypeResult.ErrorCode, CortexErrorCodes::InvalidField);

	CleanupFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorStartPIEDisableBreakpointsTest,
	"Cortex.Editor.PIE.StartPIEDisablesBlueprintBreakpoints",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorStartPIEDisableBreakpointsTest::RunTest(const FString& Parameters)
{
	using namespace CortexEditorBlueprintDebuggerTestSupport;
	(void)Parameters;

	if (GEditor == nullptr || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddError(TEXT("The start_pie breakpoint option test requires an editor with no PIE session"));
		return false;
	}

	FScopedBreakpointSettings Scope;
	FFixture Fixture;
	if (!BuildFixture(*this, Fixture))
	{
		CleanupFixture(Fixture);
		return false;
	}
	const auto BreakpointIsEnabled = [&Fixture]()
	{
		const TArray<FBlueprintBreakpoint>* Breakpoints = FindBreakpoints(Fixture.BlueprintPath);
		return Breakpoints != nullptr && Breakpoints->Num() == 1 && (*Breakpoints)[0].IsEnabled();
	};

	// Declared before the handlers: a handler that is destroyed with a queued play session completes its
	// pending callbacks, so what they capture must still be alive then.
	bool bCallbackRan = false;
	const auto Callback = [&bCallbackRan](FCortexCommandResult) { bCallbackRan = true; };
	FCortexEditorCommandHandler Handler;

	// Refusals happen before anything is disabled, deferred or queued.
	TSharedPtr<FJsonObject> WrongType = MakeShared<FJsonObject>();
	WrongType->SetStringField(TEXT("disable_blueprint_breakpoints"), TEXT("yes"));
	const FCortexCommandResult WrongTypeResult = Handler.Execute(TEXT("start_pie"), WrongType, Callback);
	TestFalse(TEXT("A non-boolean option is refused"), WrongTypeResult.bSuccess);
	TestEqual(TEXT("Wrong type code"), WrongTypeResult.ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> BadMode = MakeShared<FJsonObject>();
	BadMode->SetStringField(TEXT("mode"), TEXT("bogus"));
	BadMode->SetBoolField(TEXT("disable_blueprint_breakpoints"), true);
	const FCortexCommandResult BadModeResult = Handler.Execute(TEXT("start_pie"), BadMode, Callback);
	TestFalse(TEXT("An unknown mode is refused before breakpoints are touched"), BadModeResult.bSuccess);
	TestEqual(TEXT("Mode refusal code"), BadModeResult.ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> RestartWrongType = MakeShared<FJsonObject>();
	RestartWrongType->SetStringField(TEXT("disable_blueprint_breakpoints"), TEXT("yes"));
	const FCortexCommandResult RestartResult = Handler.Execute(TEXT("restart_pie"), RestartWrongType, Callback);
	TestFalse(TEXT("restart_pie refuses a non-boolean option before stopping anything"), RestartResult.bSuccess);
	TestEqual(TEXT("Restart wrong type code"), RestartResult.ErrorCode, CortexErrorCodes::InvalidField);

	TestFalse(TEXT("No refused request ran the deferred callback"), bCallbackRan);
	TestFalse(TEXT("No PIE session was queued"), GEditor->IsPlaySessionInProgress());
	TestTrue(TEXT("Refusals left the breakpoint enabled"), BreakpointIsEnabled());

	// Without the option nothing is disabled.
	const FCortexCommandResult Plain = Handler.Execute(TEXT("start_pie"), MakeShared<FJsonObject>(), Callback);
	TestTrue(TEXT("start_pie without the option starts deferred"), Plain.bIsDeferred);
	TestTrue(TEXT("start_pie without the option leaves the breakpoint enabled"), BreakpointIsEnabled());
	GEditor->CancelRequestPlaySession();

	FCortexEditorCommandHandler OptionHandler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetBoolField(TEXT("disable_blueprint_breakpoints"), true);
	const FCortexCommandResult Result = OptionHandler.Execute(TEXT("start_pie"), Params, Callback);
	TestTrue(TEXT("start_pie with the option starts deferred"), Result.bIsDeferred);
	TestFalse(TEXT("The option disabled the breakpoint before the play session was requested"), BreakpointIsEnabled());

	GEditor->CancelRequestPlaySession();
	if (GEditor->PlayWorld != nullptr)
	{
		GEditor->RequestEndPlayMap();
	}

	CleanupFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorBlueprintDebuggerPausedSafeCommandsTest,
	"Cortex.Editor.BlueprintDebugger.OnlyDebuggerCommandsAnswerWhilePaused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorBlueprintDebuggerPausedSafeCommandsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	// The router decides, from the declarations, which commands the TCP server may run while the game
	// thread is stopped in the debugger. Anything that reaches assets, worlds or PIE must stay refused.
	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("editor"), TEXT("Cortex Editor"), TEXT("1.0.1"), MakeShared<FCortexEditorCommandHandler>());

	for (const TCHAR* Safe : {
		TEXT("editor.list_blueprint_breakpoints"),
		TEXT("editor.set_blueprint_breakpoints_enabled"),
		TEXT("editor.resume_blueprint_debugger"),
		TEXT("ping"),
		TEXT("get_status"),
		TEXT("get_capabilities") })
	{
		TestTrue(*FString::Printf(TEXT("%s may run while paused"), Safe), Router.IsCommandSafeWhilePaused(Safe));
	}

	for (const TCHAR* Unsafe : {
		TEXT("editor.run_python"),
		TEXT("editor.start_pie"),
		TEXT("editor.stop_pie"),
		TEXT("editor.get_editor_state"),
		TEXT("editor.no_such_command"),
		TEXT("batch"),
		TEXT("batch_query"),
		TEXT("no_such_domain.list_blueprint_breakpoints") })
	{
		TestFalse(*FString::Printf(TEXT("%s must be refused while paused"), Unsafe), Router.IsCommandSafeWhilePaused(Unsafe));
	}
	return true;
}
