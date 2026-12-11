#include "Operations/CortexBPSearchOps.h"

#include "CortexBlueprintModule.h"
#include "CortexGraphTree.h"
#include "Operations/CortexBPAssetOps.h"
#include "CortexCommandRouter.h"
#include "Engine/Blueprint.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_AddDelegate.h"
#include "K2Node_AssignDelegate.h"
#include "K2Node_BaseMCDelegate.h"
#include "K2Node_CallDelegate.h"
#include "K2Node_CallFunction.h"
#include "K2Node_ClearDelegate.h"
#include "K2Node_Composite.h"
#include "K2Node_RemoveDelegate.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Internationalization/Text.h"
#include "UObject/TextProperty.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectIterator.h"

namespace
{
	const TSet<FString> ValidSearchAreas = {TEXT("pins"), TEXT("nodes"), TEXT("cdo"), TEXT("widgets")};
}

bool FCortexBPSearchOps::MatchesQuery(const FString& Value, const FString& Query, bool bCaseSensitive)
{
	return Value.Contains(Query, bCaseSensitive ? ESearchCase::CaseSensitive : ESearchCase::IgnoreCase);
}

FCortexCommandResult FCortexBPSearchOps::Search(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FString Query;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath)
		|| !Params->TryGetStringField(TEXT("query"), Query))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: asset_path and query"));
	}

	if (Query.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("query must be non-empty"));
	}

	FString LoadError;
	UBlueprint* Blueprint = FCortexBPAssetOps::LoadBlueprint(AssetPath, LoadError);
	if (!Blueprint)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, LoadError);
	}

	bool bCaseSensitive = false;
	Params->TryGetBoolField(TEXT("case_sensitive"), bCaseSensitive);

	int32 MaxResults = 100;
	Params->TryGetNumberField(TEXT("max_results"), MaxResults);
	MaxResults = FMath::Max(1, MaxResults);

	TSet<FString> SearchIn;
	const TArray<TSharedPtr<FJsonValue>>* SearchInArray = nullptr;
	if (Params->TryGetArrayField(TEXT("search_in"), SearchInArray) && SearchInArray)
	{
		for (const TSharedPtr<FJsonValue>& Value : *SearchInArray)
		{
			if (!Value.IsValid() || Value->Type != EJson::String)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					TEXT("search_in entries must be strings: pins, nodes, cdo, widgets"));
			}

			const FString Area = Value->AsString();
			if (!ValidSearchAreas.Contains(Area))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("Invalid search_in value: '%s'. Valid: pins, nodes, cdo, widgets"), *Area));
			}

			SearchIn.Add(Area);
		}
	}

	const bool bSearchPins = SearchIn.Num() == 0 || SearchIn.Contains(TEXT("pins"));
	const bool bSearchNodes = SearchIn.Num() == 0 || SearchIn.Contains(TEXT("nodes"));
	const bool bSearchCDO = SearchIn.Num() == 0 || SearchIn.Contains(TEXT("cdo"));
	const bool bSearchWidgets = SearchIn.Num() == 0 || SearchIn.Contains(TEXT("widgets"));

	TArray<FSearchMatch> Matches;
	// GraphGuids of the graphs whose nested graphs were not catalogued (depth limit): the contents below them were not searched.
	TArray<FString> CutParentGuids;
	if (bSearchPins || bSearchNodes)
	{
		SearchGraphContents(Blueprint, Query, bCaseSensitive, MaxResults, bSearchPins, bSearchNodes, Matches, CutParentGuids);
	}
	if (bSearchCDO && Matches.Num() < MaxResults)
	{
		SearchClassDefaults(Blueprint, Query, bCaseSensitive, MaxResults, Matches);
	}
	if (bSearchWidgets && Matches.Num() < MaxResults)
	{
		SearchWidgetTree(Blueprint, Query, bCaseSensitive, MaxResults, Matches);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetStringField(TEXT("query"), Query);
	Data->SetNumberField(TEXT("match_count"), Matches.Num());
	Data->SetBoolField(TEXT("truncated"), Matches.Num() >= MaxResults);

	TArray<TSharedPtr<FJsonValue>> SearchedArray;
	if (bSearchPins)
	{
		SearchedArray.Add(MakeShared<FJsonValueString>(TEXT("pins")));
	}
	if (bSearchNodes)
	{
		SearchedArray.Add(MakeShared<FJsonValueString>(TEXT("nodes")));
	}
	if (bSearchCDO)
	{
		SearchedArray.Add(MakeShared<FJsonValueString>(TEXT("cdo")));
	}
	if (bSearchWidgets)
	{
		SearchedArray.Add(MakeShared<FJsonValueString>(TEXT("widgets")));
	}
	Data->SetArrayField(TEXT("searched"), SearchedArray);

	TArray<TSharedPtr<FJsonValue>> MatchesArray;
	MatchesArray.Reserve(Matches.Num());
	for (const FSearchMatch& Match : Matches)
	{
		TSharedPtr<FJsonObject> MatchObject = MakeShared<FJsonObject>();
		MatchObject->SetStringField(TEXT("location"), Match.Location);
		MatchObject->SetStringField(TEXT("property"), Match.Property);
		MatchObject->SetStringField(TEXT("type"), Match.Type);
		MatchObject->SetStringField(TEXT("value"), Match.Value);

		if (!Match.NodeId.IsEmpty())
		{
			MatchObject->SetStringField(TEXT("node_id"), Match.NodeId);
		}
		if (!Match.GraphName.IsEmpty())
		{
			MatchObject->SetStringField(TEXT("graph_name"), Match.GraphName);
		}
		if (!Match.GraphGuid.IsEmpty())
		{
			MatchObject->SetStringField(TEXT("graph_guid"), Match.GraphGuid);
		}
		if (!Match.TableId.IsEmpty())
		{
			TSharedPtr<FJsonObject> StringTable = MakeShared<FJsonObject>();
			StringTable->SetStringField(TEXT("table_id"), Match.TableId);
			StringTable->SetStringField(TEXT("key"), Match.Key);
			MatchObject->SetObjectField(TEXT("string_table"), StringTable);
		}

		MatchesArray.Add(MakeShared<FJsonValueObject>(MatchObject));
	}
	Data->SetArrayField(TEXT("matches"), MatchesArray);
	if (!CutParentGuids.IsEmpty())
	{
		// `truncated` already means the max_results cap was reached; a cut graph tree is reported under its own flag.
		TArray<TSharedPtr<FJsonValue>> CutGuids;
		for (const FString& CutGuid : CutParentGuids)
		{
			CutGuids.Add(MakeShared<FJsonValueString>(CutGuid));
		}
		Data->SetBoolField(TEXT("graph_tree_truncated"), true);
		Data->SetArrayField(TEXT("truncated_parent_graph_guids"), CutGuids);
	}

	return FCortexCommandRouter::Success(Data);
}

void FCortexBPSearchOps::SearchGraphContents(
	UBlueprint* Blueprint,
	const FString& Query,
	bool bCaseSensitive,
	int32 MaxResults,
	bool bSearchPins,
	bool bSearchNodes,
	TArray<FSearchMatch>& OutMatches,
	TArray<FString>& OutCutParentGuids)
{
	// Ubergraph, function and macro graphs (delegate signature and interface graphs were never searched), each followed by the
	// graphs nested below it: composite bodies and graphs nodes publish through GetSubGraphs().
	TArray<FCortexGraphTreeEntry> Tree;
	FCortexGraphTree::Collect(Blueprint, Tree);
	for (const FCortexGraphTreeEntry& TreeEntry : Tree)
	{
		if (TreeEntry.bChildrenTruncated && (TreeEntry.RootKind == ECortexGraphKind::Ubergraph
			|| TreeEntry.RootKind == ECortexGraphKind::Function || TreeEntry.RootKind == ECortexGraphKind::Macro))
		{
			OutCutParentGuids.Add(TreeEntry.Graph->GraphGuid.ToString());
		}
	}

	for (const FCortexGraphTreeEntry& TreeEntry : Tree)
	{
		if (TreeEntry.RootKind != ECortexGraphKind::Ubergraph
			&& TreeEntry.RootKind != ECortexGraphKind::Function
			&& TreeEntry.RootKind != ECortexGraphKind::Macro)
		{
			continue;
		}

		UEdGraph* Graph = TreeEntry.Graph;
		if (!Graph || OutMatches.Num() >= MaxResults)
		{
			break;
		}

		const FString GraphName = Graph->GetName();
		// Root graphs keep their existing result shape; a nested graph is located by its root-relative path and its GraphGuid.
		const FString GraphGuid = TreeEntry.bRoot ? FString() : Graph->GraphGuid.ToString();
		const FString LocationGraph = TreeEntry.bRoot ? GraphName : TreeEntry.Path;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (!Node || OutMatches.Num() >= MaxResults)
			{
				break;
			}

			const FString NodeId = Node->GetName();

			if (bSearchNodes)
			{
				// A node matches by the member it names (a variable, called function, macro or composite graph) or, when no
				// member matches, by its title. One node emits at most one node match, so a match_count stays meaningful.
				FString MemberName;
				FString MemberType;
				const bool bIsGet = Node->IsA<UK2Node_VariableGet>();
				if (bIsGet || Node->IsA<UK2Node_VariableSet>())
				{
					MemberName = CastChecked<UK2Node_Variable>(Node)->VariableReference.GetMemberName().ToString();
					MemberType = bIsGet ? TEXT("variable_get") : TEXT("variable_set");
				}
				else if (const UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(Node))
				{
					MemberName = Call->FunctionReference.GetMemberName().ToString();
					if (MemberName.IsEmpty())
					{
						MemberName = Call->GetFunctionName().ToString();
					}
					MemberType = TEXT("call_function");
				}
				else if (const UK2Node_MacroInstance* Macro = Cast<UK2Node_MacroInstance>(Node))
				{
					if (const UEdGraph* MacroGraph = Macro->GetMacroGraph())
					{
						MemberName = MacroGraph->GetName();
						MemberType = TEXT("macro_instance");
					}
				}
				else if (const UK2Node_Composite* Composite = Cast<UK2Node_Composite>(Node))
				{
					if (Composite->BoundGraph)
					{
						MemberName = Composite->BoundGraph->GetName();
						MemberType = TEXT("composite");
					}
				}
				else if (const UK2Node_BaseMCDelegate* Delegate = Cast<UK2Node_BaseMCDelegate>(Node))
				{
					// Match the delegate member itself, not the spaced node title ("Bind Event to On Done").
					MemberName = Delegate->GetPropertyName().ToString();
					if (Delegate->IsA<UK2Node_AssignDelegate>())
					{
						MemberType = TEXT("assign_delegate");
					}
					else if (Delegate->IsA<UK2Node_AddDelegate>())
					{
						MemberType = TEXT("add_delegate");
					}
					else if (Delegate->IsA<UK2Node_RemoveDelegate>())
					{
						MemberType = TEXT("remove_delegate");
					}
					else if (Delegate->IsA<UK2Node_ClearDelegate>())
					{
						MemberType = TEXT("clear_delegate");
					}
					else
					{
						MemberType = TEXT("call_delegate");
					}
				}

				bool bAddedNodeMatch = false;
				if (!MemberName.IsEmpty() && MatchesQuery(MemberName, Query, bCaseSensitive))
				{
					FSearchMatch Match;
					Match.Location = FString::Printf(TEXT("%s/%s"), *LocationGraph, *NodeId);
					Match.NodeId = NodeId;
					Match.GraphName = GraphName;
					Match.GraphGuid = GraphGuid;
					Match.Property = MemberName;
					Match.Type = MemberType;
					Match.Value = MemberName;
					OutMatches.Add(Match);
					bAddedNodeMatch = true;
				}

				if (!bAddedNodeMatch)
				{
					// FullTitle is what SNodeTitle displays: the friendly name followed by its context lines. The whole
					// title is matched so a message node is found by the interface named in its "Target is <Interface>"
					// context line, not only by the first line.
					const FString Title = Node->GetNodeTitle(ENodeTitleType::FullTitle).ToString();
					if (!Title.IsEmpty() && MatchesQuery(Title, Query, bCaseSensitive))
					{
						FSearchMatch Match;
						Match.Location = FString::Printf(TEXT("%s/%s"), *LocationGraph, *NodeId);
						Match.NodeId = NodeId;
						Match.GraphName = GraphName;
						Match.GraphGuid = GraphGuid;
						Match.Property = TEXT("title");
						Match.Type = TEXT("node_title");
						Match.Value = Title;
						OutMatches.Add(Match);
					}
				}
			}

			if (!bSearchPins)
			{
				continue;
			}

			for (UEdGraphPin* Pin : Node->Pins)
			{
				if (!Pin || OutMatches.Num() >= MaxResults)
				{
					break;
				}

				const bool bIsTextPin = Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Text;
				if (bIsTextPin && !Pin->DefaultTextValue.IsEmpty())
				{
					const FString ResolvedText = Pin->DefaultTextValue.ToString();
					FName TableId;
					FString Key;
					const bool bTableBacked = FTextInspector::GetTableIdAndKey(Pin->DefaultTextValue, TableId, Key);

					const bool bMatches = MatchesQuery(ResolvedText, Query, bCaseSensitive)
						|| (bTableBacked && MatchesQuery(TableId.ToString(), Query, bCaseSensitive))
						|| (bTableBacked && MatchesQuery(Key, Query, bCaseSensitive));
					if (bMatches)
					{
						FSearchMatch Match;
						Match.Location = FString::Printf(TEXT("%s/%s/%s"),
							*LocationGraph, *NodeId, *Pin->PinName.ToString());
						Match.NodeId = NodeId;
						Match.GraphName = GraphName;
						Match.GraphGuid = GraphGuid;
						Match.Property = Pin->PinName.ToString();
						Match.Type = TEXT("pin");
						Match.Value = ResolvedText;
						if (bTableBacked)
						{
							Match.TableId = TableId.ToString();
							Match.Key = Key;
						}
						OutMatches.Add(Match);
					}
				}
				else if (!bIsTextPin
					&& !Pin->DefaultValue.IsEmpty()
					&& MatchesQuery(Pin->DefaultValue, Query, bCaseSensitive))
				{
					FSearchMatch Match;
					Match.Location = FString::Printf(TEXT("%s/%s/%s"),
						*LocationGraph, *NodeId, *Pin->PinName.ToString());
					Match.NodeId = NodeId;
					Match.GraphName = GraphName;
					Match.GraphGuid = GraphGuid;
					Match.Property = Pin->PinName.ToString();
					Match.Type = TEXT("pin");
					Match.Value = Pin->DefaultValue;
					OutMatches.Add(Match);
				}

				if (Pin->DefaultObject
					&& OutMatches.Num() < MaxResults
					&& MatchesQuery(Pin->DefaultObject->GetPathName(), Query, bCaseSensitive))
				{
					FSearchMatch Match;
					Match.Location = FString::Printf(TEXT("%s/%s/%s"),
						*LocationGraph, *NodeId, *Pin->PinName.ToString());
					Match.NodeId = NodeId;
					Match.GraphName = GraphName;
					Match.GraphGuid = GraphGuid;
					Match.Property = Pin->PinName.ToString();
					Match.Type = TEXT("pin");
					Match.Value = Pin->DefaultObject->GetPathName();
					OutMatches.Add(Match);
				}
			}
		}
	}
}

void FCortexBPSearchOps::SearchClassDefaults(
	UBlueprint* Blueprint,
	const FString& Query,
	bool bCaseSensitive,
	int32 MaxResults,
	TArray<FSearchMatch>& OutMatches)
{
	UClass* GeneratedClass = Blueprint->GeneratedClass;
	if (!GeneratedClass)
	{
		return;
	}

	UObject* CDO = GeneratedClass->GetDefaultObject();
	if (!CDO)
	{
		return;
	}

	for (TFieldIterator<FProperty> It(GeneratedClass); It; ++It)
	{
		if (OutMatches.Num() >= MaxResults)
		{
			break;
		}

		FProperty* Property = *It;
		const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(CDO);

		if (const FTextProperty* TextProperty = CastField<FTextProperty>(Property))
		{
			const FText& TextValue = TextProperty->GetPropertyValue(ValuePtr);
			if (TextValue.IsEmpty())
			{
				continue;
			}

			const FString ResolvedText = TextValue.ToString();
			FName TableId;
			FString Key;
			const bool bTableBacked = FTextInspector::GetTableIdAndKey(TextValue, TableId, Key);

			const bool bMatches = MatchesQuery(ResolvedText, Query, bCaseSensitive)
				|| (bTableBacked && MatchesQuery(TableId.ToString(), Query, bCaseSensitive))
				|| (bTableBacked && MatchesQuery(Key, Query, bCaseSensitive));
			if (bMatches)
			{
				FSearchMatch Match;
				Match.Location = TEXT("ClassDefaults");
				Match.Property = Property->GetName();
				Match.Type = TEXT("cdo");
				Match.Value = ResolvedText;
				if (bTableBacked)
				{
					Match.TableId = TableId.ToString();
					Match.Key = Key;
				}
				OutMatches.Add(Match);
			}
			continue;
		}

		if (const FStrProperty* StringProperty = CastField<FStrProperty>(Property))
		{
			const FString& StringValue = StringProperty->GetPropertyValue(ValuePtr);
			if (!StringValue.IsEmpty() && MatchesQuery(StringValue, Query, bCaseSensitive))
			{
				FSearchMatch Match;
				Match.Location = TEXT("ClassDefaults");
				Match.Property = Property->GetName();
				Match.Type = TEXT("cdo");
				Match.Value = StringValue;
				OutMatches.Add(Match);
			}
			continue;
		}

		if (const FNameProperty* NameProperty = CastField<FNameProperty>(Property))
		{
			const FString NameValue = NameProperty->GetPropertyValue(ValuePtr).ToString();
			if (!NameValue.IsEmpty()
				&& NameValue != TEXT("None")
				&& MatchesQuery(NameValue, Query, bCaseSensitive))
			{
				FSearchMatch Match;
				Match.Location = TEXT("ClassDefaults");
				Match.Property = Property->GetName();
				Match.Type = TEXT("cdo");
				Match.Value = NameValue;
				OutMatches.Add(Match);
			}
		}
	}
}

void FCortexBPSearchOps::SearchWidgetTree(
	UBlueprint* Blueprint,
	const FString& Query,
	bool bCaseSensitive,
	int32 MaxResults,
	TArray<FSearchMatch>& OutMatches)
{
	UClass* WidgetBlueprintClass = FindObject<UClass>(nullptr, TEXT("/Script/UMGEditor.WidgetBlueprint"));
	if (!WidgetBlueprintClass || !Blueprint->IsA(WidgetBlueprintClass))
	{
		return;
	}

	const FObjectProperty* WidgetTreeProperty = CastField<FObjectProperty>(
		Blueprint->GetClass()->FindPropertyByName(TEXT("WidgetTree")));
	UObject* WidgetTreeObject = WidgetTreeProperty
		? WidgetTreeProperty->GetObjectPropertyValue_InContainer(Blueprint)
		: nullptr;
	if (!WidgetTreeObject)
	{
		return;
	}

	ForEachObjectWithOuter(WidgetTreeObject, [&](UObject* Widget)
	{
		if (!Widget || OutMatches.Num() >= MaxResults)
		{
			return;
		}

		const FString WidgetName = Widget->GetName();

		for (TFieldIterator<FTextProperty> TextIt(Widget->GetClass()); TextIt; ++TextIt)
		{
			if (OutMatches.Num() >= MaxResults)
			{
				break;
			}

			const FTextProperty* TextProperty = *TextIt;
			const FText& TextValue = TextProperty->GetPropertyValue(
				TextProperty->ContainerPtrToValuePtr<void>(Widget));
			if (TextValue.IsEmpty())
			{
				continue;
			}

			const FString ResolvedText = TextValue.ToString();
			FName TableId;
			FString Key;
			const bool bTableBacked = FTextInspector::GetTableIdAndKey(TextValue, TableId, Key);

			const bool bMatches = MatchesQuery(ResolvedText, Query, bCaseSensitive)
				|| (bTableBacked && MatchesQuery(TableId.ToString(), Query, bCaseSensitive))
				|| (bTableBacked && MatchesQuery(Key, Query, bCaseSensitive));
			if (bMatches)
			{
				FSearchMatch Match;
				Match.Location = FString::Printf(TEXT("WidgetTree/%s"), *WidgetName);
				Match.Property = TextProperty->GetName();
				Match.Type = TEXT("widget");
				Match.Value = ResolvedText;
				if (bTableBacked)
				{
					Match.TableId = TableId.ToString();
					Match.Key = Key;
				}
				OutMatches.Add(Match);
			}
		}

		for (TFieldIterator<FStrProperty> StringIt(Widget->GetClass()); StringIt; ++StringIt)
		{
			if (OutMatches.Num() >= MaxResults)
			{
				break;
			}

			const FStrProperty* StringProperty = *StringIt;
			const FString& StringValue = StringProperty->GetPropertyValue(
				StringProperty->ContainerPtrToValuePtr<void>(Widget));
			if (!StringValue.IsEmpty() && MatchesQuery(StringValue, Query, bCaseSensitive))
			{
				FSearchMatch Match;
				Match.Location = FString::Printf(TEXT("WidgetTree/%s"), *WidgetName);
				Match.Property = StringProperty->GetName();
				Match.Type = TEXT("widget");
				Match.Value = StringValue;
				OutMatches.Add(Match);
			}
		}
	});
}
