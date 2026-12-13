#include "Operations/CortexEditorBlueprintDebuggerOps.h"

#include "BlueprintEditorSettings.h"
#include "CortexCommandRouter.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "Engine/Blueprint.h"
#include "Framework/Commands/UICommandInfo.h"
#include "Framework/Commands/UICommandList.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/Breakpoint.h"
#include "Kismet2/DebuggerCommands.h"
#include "Kismet2/KismetDebugUtilities.h"
#include "Misc/PackageName.h"
#include "Settings/EditorExperimentalSettings.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/UnrealType.h"

namespace
{
struct FBreakpointEntry
{
	FString BlueprintPath;
	FString NodePath;
	FBlueprintBreakpoint* Breakpoint = nullptr;
};

/**
 * The breakpoint's node as a soft path ("/Game/BP.BP:EventGraph.K2Node_Event_0"). FBlueprintBreakpoint keeps
 * it in a private reflected property, and reading it through reflection works for nodes whose Blueprint is not
 * loaded - the breakpoint a person left in an earlier session, which is the one that stalls automation.
 */
FString ReadNodePath(const FBlueprintBreakpoint& Breakpoint)
{
	const UScriptStruct* Struct = FindObject<UScriptStruct>(nullptr, TEXT("/Script/UnrealEd.BlueprintBreakpoint"));
	if (Struct == nullptr)
	{
		return FString();
	}
	const FSoftObjectProperty* NodeProperty = CastField<FSoftObjectProperty>(Struct->FindPropertyByName(TEXT("Node")));
	if (NodeProperty == nullptr)
	{
		return FString();
	}
	return NodeProperty->GetPropertyValue_InContainer(&Breakpoint).ToSoftObjectPath().ToString();
}

/** Pointers into the settings map stay valid until it is mutated; the callers only flip breakpoint flags. */
TArray<FBreakpointEntry> CollectBreakpoints()
{
	TArray<FBreakpointEntry> Entries;
	UBlueprintEditorSettings* Settings = GetMutableDefault<UBlueprintEditorSettings>();
	for (TPair<FString, FPerBlueprintSettings>& Pair : Settings->PerBlueprintSettings)
	{
		for (FBlueprintBreakpoint& Breakpoint : Pair.Value.Breakpoints)
		{
			FBreakpointEntry& Entry = Entries.AddDefaulted_GetRef();
			Entry.BlueprintPath = Pair.Key;
			Entry.NodePath = ReadNodePath(Breakpoint);
			Entry.Breakpoint = &Breakpoint;
		}
	}
	Entries.Sort([](const FBreakpointEntry& Left, const FBreakpointEntry& Right)
	{
		return Left.BlueprintPath == Right.BlueprintPath ? Left.NodePath < Right.NodePath : Left.BlueprintPath < Right.BlueprintPath;
	});
	return Entries;
}

int32 CountEnabled(const TArray<FBreakpointEntry>& Entries)
{
	int32 Enabled = 0;
	for (const FBreakpointEntry& Entry : Entries)
	{
		Enabled += Entry.Breakpoint->IsEnabledByUser() ? 1 : 0;
	}
	return Enabled;
}

TArray<TSharedPtr<FJsonValue>> ToJsonStrings(const TArray<FString>& Values)
{
	TArray<TSharedPtr<FJsonValue>> Json;
	Json.Reserve(Values.Num());
	for (const FString& Value : Values)
	{
		Json.Add(MakeShared<FJsonValueString>(Value));
	}
	return Json;
}

TSharedPtr<FJsonObject> EntryToJson(const FBreakpointEntry& Entry)
{
	TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetStringField(TEXT("blueprint_path"), Entry.BlueprintPath);
	Json->SetStringField(TEXT("blueprint_name"), FPackageName::ObjectPathToObjectName(Entry.BlueprintPath));
	Json->SetStringField(TEXT("node_path"), Entry.NodePath);

	// "EventGraph.K2Node_Event_0": the last segment is the node, the one before it the graph. A node inside a
	// collapsed or composite graph has a longer path ("EventGraph.K2Node_Composite_0.Graph.K2Node_X_1"); its
	// graph is still the segment right before the node.
	const FString SubPath = FSoftObjectPath(Entry.NodePath).GetSubPathString();
	FString GraphPath;
	FString NodeName = SubPath;
	SubPath.Split(TEXT("."), &GraphPath, &NodeName, ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	FString GraphName = GraphPath;
	GraphPath.Split(TEXT("."), nullptr, &GraphName, ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	Json->SetStringField(TEXT("graph_name"), GraphName);
	Json->SetStringField(TEXT("node_name"), NodeName);

	Json->SetBoolField(TEXT("enabled"), Entry.Breakpoint->IsEnabledByUser());

	const UEdGraphNode* Node = Entry.Breakpoint->GetLocation();
	Json->SetBoolField(TEXT("loaded"), Node != nullptr);
	if (Node != nullptr)
	{
		Json->SetStringField(TEXT("node_title"), Node->GetNodeTitle(ENodeTitleType::ListView).ToString());
		Json->SetStringField(TEXT("node_class"), Node->GetClass()->GetName());
		Json->SetStringField(TEXT("node_guid"), Node->NodeGuid.ToString());
	}
	return Json;
}

/** Adds the paused-location fields of one graph node to Json. */
void WriteNodeLocation(const TSharedPtr<FJsonObject>& Json, const UEdGraphNode* Node)
{
	if (const UBlueprint* Blueprint = FBlueprintEditorUtils::FindBlueprintForNode(Node))
	{
		Json->SetStringField(TEXT("blueprint_path"), Blueprint->GetPathName());
		Json->SetStringField(TEXT("blueprint_name"), Blueprint->GetName());
	}
	if (const UEdGraph* Graph = Node->GetGraph())
	{
		Json->SetStringField(TEXT("graph_name"), Graph->GetName());
	}
	Json->SetStringField(TEXT("node_name"), Node->GetName());
	Json->SetStringField(TEXT("node_title"), Node->GetNodeTitle(ENodeTitleType::ListView).ToString());
	Json->SetStringField(TEXT("node_class"), Node->GetClass()->GetName());
	Json->SetStringField(TEXT("node_guid"), Node->NodeGuid.ToString());
}
}

bool FCortexEditorBlueprintDebuggerOps::TryReadBoolParam(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* Name,
	bool bDefault,
	bool& OutValue,
	FCortexCommandResult& OutError)
{
	OutValue = bDefault;
	if (!Params.IsValid() || !Params->HasField(Name))
	{
		return true;
	}
	// TryGetBoolField would also turn the strings "yes"/"no" into booleans: only a JSON boolean counts.
	const TSharedPtr<FJsonValue> Field = Params->TryGetField(Name);
	if (Field.IsValid() && Field->Type == EJson::Boolean)
	{
		OutValue = Field->AsBool();
	}
	else
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("%s must be a boolean"), Name));
		return false;
	}
	return true;
}

TSharedPtr<FJsonObject> FCortexEditorBlueprintDebuggerOps::DescribePauseLocation()
{
	if (!GIntraFrameDebuggingGameThread)
	{
		return nullptr;
	}

	// A breakpoint pause stops at the very node that is also the most recent breakpoint hit. Any other
	// pause (a break-on-exception stop, a step) has a current instruction but no matching breakpoint, and
	// the most recent hit may be left over from an earlier pause.
	const UEdGraphNode* Current = FKismetDebugUtilities::GetCurrentInstruction();
	const UEdGraphNode* Hit = FKismetDebugUtilities::GetMostRecentBreakpointHit();
	const UEdGraphNode* Node = Current != nullptr ? Current : Hit;

	TSharedPtr<FJsonObject> Location = MakeShared<FJsonObject>();
	Location->SetStringField(
		TEXT("reason"),
		Node != nullptr && Node == Hit ? TEXT("breakpoint") : TEXT("debugger_pause"));
	if (Node != nullptr)
	{
		WriteNodeLocation(Location, Node);
	}
	return Location;
}

void FCortexEditorBlueprintDebuggerOps::WriteBreakpointSummary(const TSharedPtr<FJsonObject>& Data)
{
	const TArray<FBreakpointEntry> Entries = CollectBreakpoints();
	TSharedPtr<FJsonObject> Summary = MakeShared<FJsonObject>();
	Summary->SetNumberField(TEXT("count"), Entries.Num());
	Summary->SetNumberField(TEXT("enabled_count"), CountEnabled(Entries));
	Data->SetObjectField(TEXT("blueprint_breakpoints"), Summary);
}

FCortexCommandResult FCortexEditorBlueprintDebuggerOps::ListBreakpoints()
{
	const TArray<FBreakpointEntry> Entries = CollectBreakpoints();

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	const TSharedPtr<FJsonObject> PausedAt = DescribePauseLocation();
	Data->SetBoolField(TEXT("paused"), PausedAt.IsValid());
	if (PausedAt.IsValid())
	{
		Data->SetObjectField(TEXT("paused_at"), PausedAt);
	}
	else
	{
		Data->SetField(TEXT("paused_at"), MakeShared<FJsonValueNull>());
	}

	// Disabling breakpoints does not stop a break-on-exception pause; the caller needs to know it is armed.
	Data->SetBoolField(TEXT("break_on_exceptions"), GetDefault<UEditorExperimentalSettings>()->bBreakOnExceptions);
	Data->SetNumberField(TEXT("count"), Entries.Num());
	Data->SetNumberField(TEXT("enabled_count"), CountEnabled(Entries));

	TArray<TSharedPtr<FJsonValue>> Breakpoints;
	Breakpoints.Reserve(Entries.Num());
	for (const FBreakpointEntry& Entry : Entries)
	{
		Breakpoints.Add(MakeShared<FJsonValueObject>(EntryToJson(Entry)));
	}
	Data->SetArrayField(TEXT("breakpoints"), Breakpoints);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexEditorBlueprintDebuggerOps::SetBreakpointsEnabled(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid() || !Params->HasField(TEXT("enabled")))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: enabled"));
	}
	bool bEnabled = false;
	FCortexCommandResult Error;
	if (!TryReadBoolParam(Params, TEXT("enabled"), false, bEnabled, Error))
	{
		return Error;
	}

	const TArray<FBreakpointEntry> Entries = CollectBreakpoints();

	// Resolve the whole selection before changing anything, so a bad path leaves every breakpoint as it was.
	TSet<FString> Selected;
	bool bFiltered = false;
	if (Params->HasField(TEXT("node_paths")))
	{
		const TArray<TSharedPtr<FJsonValue>>* Paths = nullptr;
		if (!Params->TryGetArrayField(TEXT("node_paths"), Paths) || Paths == nullptr || Paths->IsEmpty())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("node_paths must be a non-empty array of strings"));
		}
		for (const TSharedPtr<FJsonValue>& Value : *Paths)
		{
			FString Path;
			if (!Value.IsValid() || !Value->TryGetString(Path) || Path.IsEmpty())
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField, TEXT("node_paths must be a non-empty array of strings"));
			}
			Selected.Add(Path);
		}

		TArray<FString> Unknown;
		for (const FString& Path : Selected)
		{
			if (!Entries.ContainsByPredicate([&Path](const FBreakpointEntry& Entry) { return Entry.NodePath == Path; }))
			{
				Unknown.Add(Path);
			}
		}
		if (!Unknown.IsEmpty())
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetArrayField(TEXT("unknown_node_paths"), ToJsonStrings(Unknown));
			return FCortexCommandRouter::Error(
				CortexErrorCodes::NodeNotFound,
				FString::Printf(TEXT("No persisted breakpoint matches node_paths entry %s (list_blueprint_breakpoints reports them)"), *Unknown[0]),
				Details);
		}
		bFiltered = true;
	}

	TArray<FString> Changed;
	for (const FBreakpointEntry& Entry : Entries)
	{
		if ((bFiltered && !Selected.Contains(Entry.NodePath)) || Entry.Breakpoint->IsEnabledByUser() == bEnabled)
		{
			continue;
		}
		FKismetDebugUtilities::SetBreakpointEnabled(*Entry.Breakpoint, bEnabled);
		Changed.Add(Entry.NodePath);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("enabled"), bEnabled);
	Data->SetNumberField(TEXT("changed"), Changed.Num());
	Data->SetArrayField(TEXT("changed_node_paths"), ToJsonStrings(Changed));
	Data->SetNumberField(TEXT("count"), Entries.Num());
	Data->SetNumberField(TEXT("enabled_count"), CountEnabled(Entries));
	return FCortexCommandRouter::Success(Data);
}

TArray<FString> FCortexEditorBlueprintDebuggerOps::DisableAllBreakpoints()
{
	TArray<FString> Changed;
	for (const FBreakpointEntry& Entry : CollectBreakpoints())
	{
		if (Entry.Breakpoint->IsEnabledByUser())
		{
			FKismetDebugUtilities::SetBreakpointEnabled(*Entry.Breakpoint, false);
			Changed.Add(Entry.NodePath);
		}
	}
	return Changed;
}

FCortexCommandResult FCortexEditorBlueprintDebuggerOps::ResumeDebugger(const TSharedPtr<FJsonObject>& Params)
{
	bool bDisableBreakpoints = true;
	FCortexCommandResult Error;
	if (!TryReadBoolParam(Params, TEXT("disable_breakpoints"), true, bDisableBreakpoints, Error))
	{
		return Error;
	}

	// LeaveDebuggingMode only raises a request flag: outside a pause it would make the next real pause
	// end immediately, so refuse unless the debugger really holds the game thread.
	if (!GIntraFrameDebuggingGameThread)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("The editor is not paused in the Blueprint debugger, so there is nothing to resume"));
	}

	// The engine's own Continue action does what the toolbar button does (leave debugging mode, resume the
	// PIE worlds, notify listeners); ask it before changing any breakpoint.
	const TSharedPtr<FUICommandList>& Actions = FPlayWorldCommands::GlobalPlayWorldActions;
	const TSharedPtr<FUICommandInfo>& Continue = FPlayWorldCommands::Get().ContinueExecution;
	if (!Actions.IsValid() || !Continue.IsValid() || !Actions->CanExecuteAction(Continue.ToSharedRef()))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("The engine's Continue action is not available in the current debugger state"));
	}

	const TArray<FString> Disabled = bDisableBreakpoints ? DisableAllBreakpoints() : TArray<FString>();
	if (!Actions->TryExecuteAction(Continue.ToSharedRef()))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("The engine's Continue action did not run; the breakpoints listed in details were already disabled"),
			[&Disabled]()
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetArrayField(TEXT("breakpoints_disabled"), ToJsonStrings(Disabled));
				return Details;
			}());
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("resumed"), true);
	Data->SetNumberField(TEXT("breakpoints_disabled_count"), Disabled.Num());
	Data->SetArrayField(TEXT("breakpoints_disabled"), ToJsonStrings(Disabled));
	Data->SetBoolField(TEXT("break_on_exceptions"), GetDefault<UEditorExperimentalSettings>()->bBreakOnExceptions);
	return FCortexCommandRouter::Success(Data);
}
