#include "Operations/CortexGraphTextOps.h"
#include "Operations/CortexGraphTextFormat.h"
#include "Operations/CortexGraphMigrationOps.h"
#include "Operations/CortexGraphNodeContract.h"
#include "Operations/CortexGraphNodeOps.h"
#include "Operations/CortexGraphPatchOps.h"
#include "Operations/CortexGraphPatchState.h"
#include "Operations/CortexGraphPinDefaults.h"
#include "CortexGraphTree.h"
#include "CortexAssetMutationGuard.h"
#include "CortexEngineCompat.h"
#include "CortexSafeFileContract.h"
#include "CortexSerializer.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Editor.h"
#include "HAL/FileManager.h"
#include "IO/IoHash.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_GenericCreateObject.h"
#include "Misc/App.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"

namespace CortexGraphTextOpsInternal
{
constexpr int32 MaxTextRefusals = 64;
constexpr int32 MaxPatchNodes = 64;
constexpr int32 MaxPatchEdges = 256;
constexpr int32 MaxPatchRequestBytes = 64 * 1024;

struct FTextRefusal
{
	FString Reason;
	FString Message;
	TSharedPtr<FJsonObject> Extra;
};

struct FTextTarget
{
	UBlueprint* Blueprint = nullptr;
	UEdGraph* Graph = nullptr;
	FCortexGraphTreeEntry Entry;
	bool bMutable = false;
};

struct FProbeScope
{
	UBlueprint* PlanningBlueprint = nullptr;
	UEdGraph* PlanningGraph = nullptr;
};

struct FLiveSnapshot
{
	FCortexGraphTextDocument Doc;
	TSharedPtr<FJsonObject> Fingerprint;
	FString Text;
	FString Revision;
	TMap<FGuid, UEdGraphNode*> NodesByGuid;
	/** Every structurally valid stored default, connected pins included (used for inherited-diff detection). */
	TMap<FGuid, TMap<FString, TSharedPtr<FJsonObject>>> AllStoredDefaults;
	int32 NodeCount = 0;
	int32 OpaqueCount = 0;
	int32 DefaultCount = 0;
	int32 NativeDefaultCount = 0;
	int32 EdgeCount = 0;
};

struct FTextEdge
{
	FGuid FromNode;
	FString FromPin;
	FGuid ToNode;
	FString ToPin;
};

struct FTextPinUpdate
{
	FGuid NodeGuid;
	FString PinName;
	TSharedPtr<FJsonObject> Literal;
};

struct FReconciliation
{
	FCortexGraphTextDocument NormalizedDoc;
	TArray<FTextRefusal> Refusals;
	TArray<TSharedPtr<FJsonValue>> NodesAdded;
	TArray<TSharedPtr<FJsonValue>> NodesRemoved;
	TArray<TSharedPtr<FJsonValue>> DefaultsSet;
	TArray<TSharedPtr<FJsonValue>> DefaultsInherited;
	TArray<TSharedPtr<FJsonValue>> EdgesAdded;
	TArray<TSharedPtr<FJsonValue>> EdgesRemoved;
	TArray<FGuid> AddedGuids;
	TArray<FGuid> RemovedGuids;
	TArray<FTextEdge> CanonicalEdges;
	TArray<FTextEdge> Disconnects;
	TArray<FTextEdge> Connections;
	TArray<FTextPinUpdate> PinUpdates;
	TMap<FGuid, TMap<FString, TSharedPtr<FJsonObject>>> NewNodeDefaults;
	int32 NodesAddedCount = 0;
	int32 NodesRemovedCount = 0;
	int32 DefaultsSetCount = 0;
	int32 DefaultsInheritedCount = 0;
	int32 EdgesAddedCount = 0;
	int32 EdgesRemovedCount = 0;
	int32 ExplicitDefaultCount = 0;
};

FString CanonicalObjectJson(const TSharedPtr<FJsonObject>& Object)
{
	if (!Object.IsValid())
	{
		return TEXT("{}");
	}
	return FCortexGraphPatchOps::CanonicalJson(Object);
}

bool ObjectJsonEqual(const TSharedPtr<FJsonObject>& A, const TSharedPtr<FJsonObject>& B)
{
	return CanonicalObjectJson(A) == CanonicalObjectJson(B);
}

FString CanonicalGuidText(const FGuid& Guid)
{
	return Guid.ToString();
}

FString LowerPinName(const FString& Name)
{
	return Name.ToLower();
}

FString EdgeKey(const FGuid& FromNode, const FString& FromPin, const FGuid& ToNode, const FString& ToPin)
{
	return FString::Printf(TEXT("%s|%s|%s|%s"),
		*CanonicalGuidText(FromNode), *LowerPinName(FromPin),
		*CanonicalGuidText(ToNode), *LowerPinName(ToPin));
}

FString EdgeKey(const FTextEdge& Edge)
{
	return EdgeKey(Edge.FromNode, Edge.FromPin, Edge.ToNode, Edge.ToPin);
}

FString EdgeKey(const FCortexGraphTextEdge& Edge)
{
	return EdgeKey(Edge.FromNode, Edge.FromPin, Edge.ToNode, Edge.ToPin);
}

TSharedPtr<FJsonObject> MakeDetails(const FString& Reason, const FString& Message)
{
	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetStringField(TEXT("reason"), Reason);
	if (!Message.IsEmpty())
	{
		Details->SetStringField(TEXT("message"), Message);
	}
	return Details;
}

FCortexCommandResult MakeReasonError(
	const FString& Code,
	const FString& Reason,
	const FString& Message,
	const TSharedPtr<FJsonObject>& Extra = nullptr)
{
	TSharedPtr<FJsonObject> Details = Extra.IsValid() ? Extra : MakeShared<FJsonObject>();
	Details->SetStringField(TEXT("reason"), Reason);
	if (!Details->HasField(TEXT("message")) && !Message.IsEmpty())
	{
		Details->SetStringField(TEXT("message"), Message);
	}
	return FCortexCommandRouter::Error(Code, Message, Details);
}

FCortexCommandResult MakeLimitError(
	const FString& Field,
	const double Limit,
	const double Actual,
	const FString& Message = FString())
{
	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetStringField(TEXT("reason"), TEXT("limit"));
	Details->SetStringField(TEXT("field"), Field);
	Details->SetNumberField(TEXT("limit"), Limit);
	Details->SetNumberField(TEXT("actual"), Actual);
	const FString FullMessage = Message.IsEmpty()
		? FString::Printf(TEXT("%s exceeds limit %d (actual %d)"), *Field, static_cast<int32>(Limit), static_cast<int32>(Actual))
		: Message;
	Details->SetStringField(TEXT("message"), FullMessage);
	return FCortexCommandRouter::Error(CortexErrorCodes::LimitExceeded, FullMessage, Details);
}

void AddRefusal(
	TArray<FTextRefusal>& Refusals,
	const FString& Reason,
	const FString& Message,
	const TSharedPtr<FJsonObject>& Extra = nullptr)
{
	FTextRefusal Refusal;
	Refusal.Reason = Reason;
	Refusal.Message = Message;
	Refusal.Extra = Extra;
	Refusals.Add(MoveTemp(Refusal));
}

TArray<TSharedPtr<FJsonValue>> RefusalsToJson(const TArray<FTextRefusal>& Refusals)
{
	TArray<TSharedPtr<FJsonValue>> Out;
	const int32 Count = FMath::Min(Refusals.Num(), MaxTextRefusals);
	Out.Reserve(Count + (Refusals.Num() > MaxTextRefusals ? 1 : 0));
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const FTextRefusal& Refusal = Refusals[Index];
		TSharedPtr<FJsonObject> Object = Refusal.Extra.IsValid()
			? MakeShared<FJsonObject>(*Refusal.Extra)
			: MakeShared<FJsonObject>();
		Object->SetStringField(TEXT("reason"), Refusal.Reason);
		if (!Refusal.Message.IsEmpty())
		{
			Object->SetStringField(TEXT("message"), Refusal.Message);
		}
		Out.Add(MakeShared<FJsonValueObject>(Object));
	}
	if (Refusals.Num() > MaxTextRefusals)
	{
		TSharedPtr<FJsonObject> Omitted = MakeShared<FJsonObject>();
		Omitted->SetStringField(TEXT("reason"), TEXT("omitted"));
		Omitted->SetStringField(TEXT("message"), TEXT("additional refusals omitted"));
		Out.Add(MakeShared<FJsonValueObject>(Omitted));
	}
	return Out;
}

FCortexCommandResult MakeRefusalError(
	const FString& Code,
	const TArray<FTextRefusal>& Refusals)
{
	if (Refusals.Num() == 0)
	{
		return FCortexCommandRouter::Error(Code, TEXT("Graph text request was refused"));
	}
	TSharedPtr<FJsonObject> Details = Refusals[0].Extra.IsValid()
		? MakeShared<FJsonObject>(*Refusals[0].Extra)
		: MakeShared<FJsonObject>();
	Details->SetStringField(TEXT("reason"), Refusals[0].Reason);
	if (!Refusals[0].Message.IsEmpty())
	{
		Details->SetStringField(TEXT("message"), Refusals[0].Message);
	}
	Details->SetArrayField(TEXT("refusals"), RefusalsToJson(Refusals));
	const FString Message = Refusals[0].Message.IsEmpty()
		? FString::Printf(TEXT("Graph text request refused: %s"), *Refusals[0].Reason)
		: Refusals[0].Message;
	return FCortexCommandRouter::Error(Code, Message, Details);
}

FCortexCommandResult AttachSingleRefusal(FCortexCommandResult Error, const FString& Reason, const FString& Message)
{
	if (!Error.ErrorDetails.IsValid())
	{
		Error.ErrorDetails = MakeShared<FJsonObject>();
	}
	FString ExistingReason;
	Error.ErrorDetails->TryGetStringField(TEXT("reason"), ExistingReason);
	const FString EffectiveReason = ExistingReason.IsEmpty() ? Reason : ExistingReason;
	Error.ErrorDetails->SetStringField(TEXT("reason"), EffectiveReason);
	if (!Message.IsEmpty())
	{
		Error.ErrorDetails->SetStringField(TEXT("message"), Message);
	}
	if (!Error.ErrorDetails->HasField(TEXT("refusals")))
	{
		TSharedPtr<FJsonObject> Refusal = MakeShared<FJsonObject>();
		Refusal->SetStringField(TEXT("reason"), EffectiveReason);
		Refusal->SetStringField(TEXT("message"), Message.IsEmpty() ? Error.ErrorMessage : Message);
		if (Error.ErrorDetails->HasField(TEXT("line")))
		{
			Refusal->SetField(TEXT("line"), Error.ErrorDetails->TryGetField(TEXT("line")));
		}
		TArray<TSharedPtr<FJsonValue>> List;
		List.Add(MakeShared<FJsonValueObject>(Refusal));
		Error.ErrorDetails->SetArrayField(TEXT("refusals"), List);
	}
	return Error;
}

bool ReadOptionalString(
	const TSharedPtr<FJsonObject>& Params,
	const FString& Field,
	FString& OutValue,
	bool& bOutPresent,
	FCortexCommandResult& OutError)
{
	bOutPresent = Params.IsValid() && Params->HasField(Field);
	OutValue.Reset();
	if (!bOutPresent)
	{
		return true;
	}
	if (!Params->TryGetStringField(Field, OutValue))
	{
		OutError = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("invalid_field"),
			FString::Printf(TEXT("%s must be a string"), *Field));
		return false;
	}
	return true;
}

bool ReadOptionalBool(
	const TSharedPtr<FJsonObject>& Params,
	const FString& Field,
	const bool DefaultValue,
	bool& bOutValue,
	FCortexCommandResult& OutError)
{
	bOutValue = DefaultValue;
	if (!Params.IsValid() || !Params->HasField(Field))
	{
		return true;
	}
	if (!Params->TryGetBoolField(Field, bOutValue))
	{
		OutError = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("invalid_field"),
			FString::Printf(TEXT("%s must be a boolean"), *Field));
		return false;
	}
	return true;
}

bool ValidateSelectorTypes(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
{
	for (const TCHAR* Field : { TEXT("graph_name"), TEXT("graph_guid"), TEXT("graph_path"), TEXT("subgraph_path") })
	{
		FString Value;
		bool bPresent = false;
		if (!ReadOptionalString(Params, Field, Value, bPresent, OutError))
		{
			return false;
		}
	}
	return true;
}

bool ResolveOutPath(
	const TSharedPtr<FJsonObject>& Params,
	const bool bAllowOutPath,
	FCortexResolvedFilePath& OutPath,
	bool& bOutHasPath,
	FCortexCommandResult& OutError)
{
	FString Requested;
	bool bPresent = false;
	if (!ReadOptionalString(Params, TEXT("out_path"), Requested, bPresent, OutError))
	{
		return false;
	}
	bOutHasPath = bPresent;
	if (!bPresent)
	{
		return true;
	}
	if (!bAllowOutPath)
	{
		OutError = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("invalid_field"),
			TEXT("out_path is not accepted by graph.apply_text"));
		return false;
	}
	FString PathErrorCode;
	FString PathErrorMessage;
	if (!FCortexSafeFileContract::ResolveWritePath(Requested, OutPath, PathErrorCode, PathErrorMessage))
	{
		OutError = MakeReasonError(
			PathErrorCode.IsEmpty() ? CortexErrorCodes::InvalidField : PathErrorCode,
			TEXT("invalid_out_path"),
			PathErrorMessage);
		return false;
	}
	return true;
}

bool ReadTextInput(
	const TSharedPtr<FJsonObject>& Params,
	FString& OutText,
	FCortexCommandResult& OutError)
{
	const bool bHasText = Params->HasField(TEXT("text"));
	const bool bHasPath = Params->HasField(TEXT("text_path"));
	if (bHasText == bHasPath)
	{
		OutError = MakeReasonError(CortexErrorCodes::InvalidField,
			bHasText ? TEXT("mutually_exclusive") : TEXT("missing_text"),
			bHasText ? TEXT("text and text_path are mutually exclusive") : TEXT("Either text or text_path is required"));
		return false;
	}
	if (bHasText)
	{
		if (!Params->TryGetStringField(TEXT("text"), OutText))
		{
			OutError = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("invalid_field"), TEXT("text must be a string"));
			return false;
		}
		return true;
	}
	FString RequestedPath;
	if (!Params->TryGetStringField(TEXT("text_path"), RequestedPath) || RequestedPath.IsEmpty())
	{
		OutError = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("invalid_field"), TEXT("text_path must be a non-empty string"));
		return false;
	}
	FCortexResolvedFilePath Resolved;
	FString PathErrorCode;
	FString PathErrorMessage;
	if (!FCortexSafeFileContract::ResolveReadPath(RequestedPath, Resolved, PathErrorCode, PathErrorMessage))
	{
		OutError = MakeReasonError(
			PathErrorCode.IsEmpty() ? CortexErrorCodes::InvalidField : PathErrorCode,
			TEXT("invalid_text_path"),
			PathErrorMessage);
		return false;
	}
	if (!FCortexSafeFileContract::ReadTextFile(Resolved, OutText, PathErrorCode, PathErrorMessage))
	{
		OutError = MakeReasonError(
			PathErrorCode.IsEmpty() ? CortexErrorCodes::InvalidField : PathErrorCode,
			TEXT("text_path_read_failed"),
			PathErrorMessage);
		return false;
	}
	return true;
}

UBlueprint* LoadReadyBlueprint(const FString& AssetPath, FCortexCommandResult& OutError)
{
	UBlueprint* Blueprint = FCortexGraphNodeOps::LoadBlueprint(AssetPath, OutError);
	if (!Blueprint)
	{
		return nullptr;
	}
	if (Blueprint->ParentClass == nullptr || Blueprint->GeneratedClass == nullptr || Blueprint->Status == BS_BeingCreated)
	{
		OutError = MakeReasonError(CortexErrorCodes::InvalidOperation, TEXT("unready_blueprint"),
			TEXT("Blueprint class context is unready: missing ParentClass or GeneratedClass"));
		return nullptr;
	}
	return Blueprint;
}

bool IsTargetMutable(const FCortexGraphTreeEntry& Entry)
{
	if (Entry.bRoot)
	{
		return FCortexGraphNodeOps::IsMutableGraphKind(Entry.RootKind);
	}
	return Entry.Kind == TEXT("composite")
		&& !Entry.SubgraphPath.IsEmpty()
		&& FCortexGraphNodeOps::IsMutableGraphKind(Entry.RootKind);
}

bool ResolveHeaderTarget(
	UBlueprint* Blueprint,
	const FCortexGraphTextDocument& Doc,
	const TSharedPtr<FJsonObject>& Params,
	FCortexGraphTreeEntry& OutEntry,
	FCortexCommandResult& OutError)
{
	TArray<FCortexGraphTreeEntry> Tree;
	FCortexGraphTree::Collect(Blueprint, Tree);
	TArray<const FCortexGraphTreeEntry*> Matches;
	for (const FCortexGraphTreeEntry& Entry : Tree)
	{
		if (Entry.Graph && Entry.Graph->GraphGuid == Doc.GraphGuid)
		{
			Matches.Add(&Entry);
		}
	}
	if (Matches.Num() != 1)
	{
		OutError = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("header_mismatch"),
			Matches.Num() == 0
				? FString::Printf(TEXT("graph header GUID %s does not name a graph of this Blueprint"), *CanonicalGuidText(Doc.GraphGuid))
				: FString::Printf(TEXT("graph header GUID %s does not identify one graph of this Blueprint"), *CanonicalGuidText(Doc.GraphGuid)));
		return false;
	}
	const FCortexGraphTreeEntry& Entry = *Matches[0];
	if (Entry.Path != Doc.GraphPath)
	{
		OutError = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("header_mismatch"),
			FString::Printf(TEXT("graph header path '%s' does not match the path '%s' of graph %s"),
				*Doc.GraphPath, *Entry.Path, *CanonicalGuidText(Doc.GraphGuid)));
		return false;
	}
	if (FCortexGraphTree::HasGraphSelector(Params))
	{
		UEdGraph* SelectorGraph = nullptr;
		FCortexGraphTreeEntry SelectorEntry;
		FCortexCommandResult SelectorError;
		if (!FCortexGraphTree::ResolveReadTarget(Blueprint, Params, SelectorGraph, &SelectorEntry, SelectorError)
			|| SelectorGraph != Entry.Graph)
		{
			OutError = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("header_mismatch"),
				TEXT("explicit graph selectors do not agree with the text document header"));
			return false;
		}
	}
	OutEntry = Entry;
	return true;
}

bool ResolveCommandTarget(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& Params,
	FCortexGraphTreeEntry& OutEntry,
	FCortexCommandResult& OutError)
{
	UEdGraph* Graph = nullptr;
	if (!FCortexGraphTree::ResolveReadTarget(Blueprint, Params, Graph, &OutEntry, OutError))
	{
		return false;
	}
	return true;
}

FProbeScope CreateProbeScope(UBlueprint* Blueprint, const FCortexGraphTreeEntry& Entry)
{
	FProbeScope Scope;
	FCortexGraphPatchOps::CreatePlanningScope(
		Blueprint,
		Entry.RootKind == ECortexGraphKind::Ubergraph,
		Scope.PlanningBlueprint,
		Scope.PlanningGraph);
	return Scope;
}

UEdGraphNode* BuildProbeNode(
	UBlueprint* Blueprint,
	FProbeScope& Scope,
	const FString& Family,
	const TSharedPtr<FJsonObject>& Params,
	FString& OutError)
{
	OutError.Reset();
	FName FamilyName;
	UClass* FamilyClass = nullptr;
	if (!FCortexGraphNodeContract::ResolveFamily(Family, FamilyName, FamilyClass) || !FamilyClass)
	{
		OutError = FString::Printf(TEXT("unsupported node family '%s'"), *Family);
		return nullptr;
	}
	UClass* ConstructionClass = FCortexGraphNodeContract::ResolveConstructionClass(FamilyClass, Params);
	UEdGraphNode* Probe = NewObject<UEdGraphNode>(Scope.PlanningGraph, ConstructionClass, NAME_None, RF_Transient);
	if (!Probe)
	{
		OutError = TEXT("node probe could not be created");
		return nullptr;
	}
	Probe->NodeGuid = FGuid::NewGuid();
	if (!FCortexGraphNodeContract::ApplyNodeConstructionParams(Scope.PlanningGraph, Probe, Blueprint, Params, OutError))
	{
		return nullptr;
	}
	if (Probe->Pins.Num() == 0)
	{
		Probe->AllocateDefaultPins();
	}
	Scope.PlanningGraph->AddNode(Probe, false, false);
	return Probe;
}

FString PinShapeKey(const UEdGraphPin* Pin)
{
	return FString::Printf(TEXT("%s|%d|%d"),
		*LowerPinName(Pin->PinName.ToString()),
		static_cast<int32>(Pin->Direction),
		Pin->bHidden ? 1 : 0);
}

bool CompareProbePinsToLive(UEdGraphNode* Probe, UEdGraphNode* Live, FString& OutFailure)
{
	OutFailure.Reset();
	if (!Probe || !Live)
	{
		OutFailure = TEXT("node probe or live node is missing");
		return false;
	}
	TMap<FString, const UEdGraphPin*> ProbeByKey;
	TMap<FString, const UEdGraphPin*> LiveByKey;
	for (const UEdGraphPin* Pin : Probe->Pins)
	{
		if (!Pin) continue;
		const FString Key = PinShapeKey(Pin);
		if (ProbeByKey.Contains(Key))
		{
			OutFailure = FString::Printf(TEXT("constructed node has duplicate pin identity '%s'"), *Key);
			return false;
		}
		ProbeByKey.Add(Key, Pin);
	}
	for (const UEdGraphPin* Pin : Live->Pins)
	{
		if (!Pin) continue;
		if (Pin->bOrphanedPin || Pin->SubPins.Num() > 0 || Pin->ParentPin != nullptr)
		{
			OutFailure = FString::Printf(TEXT("live pin '%s' has sub-pins or is orphaned"), *Pin->PinName.ToString());
			return false;
		}
		const FString Key = PinShapeKey(Pin);
		if (LiveByKey.Contains(Key))
		{
			OutFailure = FString::Printf(TEXT("live node has duplicate pin identity '%s'"), *Key);
			return false;
		}
		LiveByKey.Add(Key, Pin);
	}
	if (ProbeByKey.Num() != LiveByKey.Num())
	{
		OutFailure = FString::Printf(TEXT("constructed node has %d pins, live node has %d"), ProbeByKey.Num(), LiveByKey.Num());
		return false;
	}
	for (const auto& Pair : ProbeByKey)
	{
		const UEdGraphPin* const* LivePtr = LiveByKey.Find(Pair.Key);
		if (!LivePtr || !*LivePtr)
		{
			OutFailure = FString::Printf(TEXT("constructed node pin '%s' has no matching live pin"), *Pair.Key);
			return false;
		}
		const UEdGraphPin* ProbePin = Pair.Value;
		const UEdGraphPin* LivePin = *LivePtr;
		const TSharedPtr<FJsonObject> ProbeDescriptor = FCortexGraphPatchOps::MakePinSignatureDescriptor(*ProbePin);
		const bool bProbeWildcard = ProbeDescriptor->GetStringField(TEXT("category")) == TEXT("wildcard");
		if (bProbeWildcard)
		{
			const TSharedPtr<FJsonObject> LiveDescriptor = FCortexGraphPatchOps::MakePinSignatureDescriptor(*LivePin);
			const bool bLiveWildcard = LiveDescriptor->GetStringField(TEXT("category")) == TEXT("wildcard");
			if (!bLiveWildcard && LivePin->LinkedTo.Num() == 0)
			{
				OutFailure = FString::Printf(TEXT("probe pin '%s' is wildcard while the unlinked live pin is concrete"), *ProbePin->PinName.ToString());
				return false;
			}
			continue;
		}
		const TSharedPtr<FJsonObject> LiveDescriptor = FCortexGraphPatchOps::MakePinSignatureDescriptor(*LivePin);
		if (FCortexGraphPatchOps::CanonicalPinSignature(ProbeDescriptor) != FCortexGraphPatchOps::CanonicalPinSignature(LiveDescriptor))
		{
			OutFailure = FString::Printf(TEXT("pin '%s' signature mismatch: probe '%s', live '%s'"),
				*ProbePin->PinName.ToString(),
				*FCortexGraphPatchOps::CanonicalPinSignature(ProbeDescriptor),
				*FCortexGraphPatchOps::CanonicalPinSignature(LiveDescriptor));
			return false;
		}
	}
	return true;
}

bool ProveLiveNode(
	UBlueprint* Blueprint,
	FProbeScope& Scope,
	UEdGraphNode* Live,
	const FString& Family,
	const TSharedPtr<FJsonObject>& Params,
	FString& OutFailure)
{
	OutFailure.Reset();
	FName FamilyName;
	UClass* FamilyClass = nullptr;
	if (!FCortexGraphNodeContract::ResolveFamily(Family, FamilyName, FamilyClass) || !FamilyClass)
	{
		OutFailure = FString::Printf(TEXT("unsupported node family '%s'"), *Family);
		return false;
	}
	FCortexCommandResult ValidateError;
	if (!FCortexGraphNodeContract::Validate(Family, Blueprint, Params, ValidateError))
	{
		OutFailure = ValidateError.ErrorMessage;
		return false;
	}
	TSharedPtr<FJsonObject> NodeJson = MakeShared<FJsonObject>();
	NodeJson->SetStringField(TEXT("node_class"), Family);
	NodeJson->SetObjectField(TEXT("params"), Params.IsValid() ? Params : MakeShared<FJsonObject>());
	FString Expected;
	FString Actual;
	if (!FCortexGraphPatchOps::ComparePlannedNodeSymbol(Blueprint, NodeJson, Live, FamilyName, Expected, Actual, OutFailure))
	{
		return false;
	}
	if (Expected != Actual)
	{
		OutFailure = FString::Printf(TEXT("node symbol mismatch: expected '%s', found '%s'"), *Expected, *Actual);
		return false;
	}
	UEdGraphNode* Probe = BuildProbeNode(Blueprint, Scope, Family, NodeJson->GetObjectField(TEXT("params")), OutFailure);
	if (!Probe)
	{
		return false;
	}
	FString ProbeFamily;
	TSharedPtr<FJsonObject> ProbeParams;
	FString ProbeReason;
	if (!FCortexGraphNodeContract::DescribeLiveNode(Blueprint, Probe, ProbeFamily, ProbeParams, ProbeReason))
	{
		OutFailure = FString::Printf(TEXT("constructed node cannot be re-described: %s"), *ProbeReason);
		return false;
	}
	if (ProbeFamily != Family || !ObjectJsonEqual(ProbeParams, Params))
	{
		OutFailure = FString::Printf(TEXT("constructed node re-describes as family '%s' params %s, not family '%s' params %s"),
			*ProbeFamily, *CanonicalObjectJson(ProbeParams), *Family, *CanonicalObjectJson(Params));
		return false;
	}
	return CompareProbePinsToLive(Probe, Live, OutFailure);
}

bool BuildPlannedProbeNode(
	UBlueprint* Blueprint,
	FProbeScope& Scope,
	const FString& Family,
	const TSharedPtr<FJsonObject>& Params,
	UEdGraphNode*& OutProbe,
	FString& OutFailure)
{
	OutProbe = nullptr;
	OutFailure.Reset();
	FCortexCommandResult ValidateError;
	if (!FCortexGraphNodeContract::Validate(Family, Blueprint, Params, ValidateError))
	{
		OutFailure = ValidateError.ErrorMessage;
		return false;
	}
	UEdGraphNode* Probe = BuildProbeNode(Blueprint, Scope, Family, Params, OutFailure);
	if (!Probe)
	{
		return false;
	}
	FName FamilyName;
	UClass* FamilyClass = nullptr;
	if (!FCortexGraphNodeContract::ResolveFamily(Family, FamilyName, FamilyClass) || !FamilyClass)
	{
		OutFailure = FString::Printf(TEXT("unsupported node family '%s'"), *Family);
		return false;
	}
	TSharedPtr<FJsonObject> NodeJson = MakeShared<FJsonObject>();
	NodeJson->SetStringField(TEXT("node_class"), Family);
	NodeJson->SetObjectField(TEXT("params"), Params.IsValid() ? Params : MakeShared<FJsonObject>());
	FString Expected;
	FString Actual;
	if (!FCortexGraphPatchOps::ComparePlannedNodeSymbol(Blueprint, NodeJson, Probe, FamilyName, Expected, Actual, OutFailure))
	{
		return false;
	}
	if (Expected != Actual)
	{
		OutFailure = FString::Printf(TEXT("planned node symbol mismatch: expected '%s', found '%s'"), *Expected, *Actual);
		return false;
	}
	FString ProbeFamily;
	TSharedPtr<FJsonObject> ProbeParams;
	FString ProbeReason;
	if (!FCortexGraphNodeContract::DescribeLiveNode(Blueprint, Probe, ProbeFamily, ProbeParams, ProbeReason))
	{
		OutFailure = FString::Printf(TEXT("planned node cannot be re-described: %s"), *ProbeReason);
		return false;
	}
	if (ProbeFamily != Family || !ObjectJsonEqual(ProbeParams, Params))
	{
		OutFailure = FString::Printf(TEXT("planned node re-describes as family '%s' params %s, not family '%s' params %s"),
			*ProbeFamily, *CanonicalObjectJson(ProbeParams), *Family, *CanonicalObjectJson(Params));
		return false;
	}
	OutProbe = Probe;
	return true;
}

bool NormalizeFamilyForDoc(
	const FString& InputFamily,
	const TSharedPtr<FJsonObject>& InputParams,
	FString& OutFamily,
	TSharedPtr<FJsonObject>& OutParams,
	FString& OutReason)
{
	OutFamily.Reset();
	OutParams = InputParams.IsValid() ? MakeShared<FJsonObject>(*InputParams) : MakeShared<FJsonObject>();
	OutReason.Reset();
	FName FamilyName;
	UClass* FamilyClass = nullptr;
	if (!FCortexGraphNodeContract::ResolveFamily(InputFamily, FamilyName, FamilyClass) || !FamilyClass)
	{
		OutReason = FString::Printf(TEXT("unsupported node family '%s'"), *InputFamily);
		return false;
	}
	static const TSet<FName> TextAuthorableFamilies = {
		FName(TEXT("CallFunction")),
		FName(TEXT("VariableGet")),
		FName(TEXT("VariableSet")),
		FName(TEXT("Event")),
		FName(TEXT("ComponentBoundEvent")),
		FName(TEXT("DynamicCast")),
		FName(TEXT("MacroInstance")),
		FName(TEXT("SwitchEnum")),
		FName(TEXT("ConstructObject")),
		FName(TEXT("IfThenElse")),
		FName(TEXT("ExecutionSequence")),
		FName(TEXT("Self")),
		FName(TEXT("Knot")),
		FName(TEXT("MakeArray")),
		FName(TEXT("SwitchInteger")),
		FName(TEXT("SwitchString")),
	};
	if (FamilyName == FName(TEXT("Message")))
	{
		OutFamily = TEXT("CallFunction");
		if (!OutParams->HasField(TEXT("call_kind")))
		{
			OutParams->SetStringField(TEXT("call_kind"), TEXT("interface_message"));
		}
		return true;
	}
	if (!TextAuthorableFamilies.Contains(FamilyName))
	{
		OutReason = FString::Printf(TEXT("node family '%s' is not text-authorable"), *FamilyName.ToString());
		return false;
	}
	OutFamily = FamilyName.ToString();
	return true;
}

bool IsConstructionClassPin(const UEdGraphNode* Node, const UEdGraphPin* Pin)
{
	if (!Node || !Pin)
	{
		return false;
	}
	if (const UK2Node_GenericCreateObject* Create = Cast<UK2Node_GenericCreateObject>(Node))
	{
		return Create->GetClassPin() == Pin;
	}
	return false;
}

bool IsStructuralDefaultPin(const UEdGraphNode* Node, const UEdGraphPin* Pin)
{
	if (!Node || !Pin)
	{
		return false;
	}
	if (Pin->Direction != EGPD_Input || Pin->bHidden || Pin->bOrphanedPin || Pin->ParentPin != nullptr || Pin->SubPins.Num() > 0)
	{
		return false;
	}
	if (Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
	{
		return false;
	}
	return !IsConstructionClassPin(Node, Pin);
}

bool HasStoredDefaultValue(const UEdGraphPin* Pin)
{
	return Pin && (Pin->DefaultObject != nullptr || !Pin->DefaultValue.IsEmpty() || !Pin->DefaultTextValue.IsEmpty());
}

/**
 * True when applying the literal would leave no stored pin default (empty value / null object).
 * Graph text v1 cannot represent clearing a stored default, so such an explicit line is refused
 * before mutation instead of passing diff and failing the post-apply round-trip verifier.
 */
bool LiteralLeavesNoStoredDefault(const TSharedPtr<FJsonObject>& Literal)
{
	if (!Literal.IsValid())
	{
		return false;
	}
	FString Kind;
	if (!Literal->TryGetStringField(TEXT("kind"), Kind) || Kind.IsEmpty())
	{
		return false;
	}
	if (Kind == TEXT("null"))
	{
		return true;
	}
	if (Kind == TEXT("string") || Kind == TEXT("name") || Kind == TEXT("enum"))
	{
		FString Value;
		Literal->TryGetStringField(TEXT("value"), Value);
		return Value.IsEmpty();
	}
	if (Kind == TEXT("class") || Kind == TEXT("soft_class") || Kind == TEXT("object") || Kind == TEXT("soft_object"))
	{
		FString Path;
		Literal->TryGetStringField(TEXT("path"), Path);
		return Path.IsEmpty() || Path.Equals(TEXT("None"), ESearchCase::IgnoreCase);
	}
	if (Kind == TEXT("text"))
	{
		FString LiteralValue;
		if (Literal->TryGetStringField(TEXT("literal"), LiteralValue))
		{
			return LiteralValue.IsEmpty();
		}
		if (Literal->HasField(TEXT("table")) || Literal->HasField(TEXT("table_id"))
			|| Literal->HasField(TEXT("string_table")) || Literal->HasField(TEXT("key")))
		{
			return false;
		}
		if (Literal->HasField(TEXT("value")))
		{
			FText ParsedText;
			TArray<FString> Errors;
			TSharedPtr<FJsonObject> Normalized;
			if (FCortexSerializer::NormalizeTextDescriptor(
				Literal->GetField<EJson::None>(TEXT("value")), Normalized, &ParsedText, Errors))
			{
				return ParsedText.IsEmpty();
			}
		}
	}
	return false;
}

bool ReadStoredDefaultLiteral(
	const UEdGraphNode* Node,
	const UEdGraphPin* Pin,
	TSharedPtr<FJsonObject>& OutLiteral,
	bool& bOutNative)
{
	OutLiteral.Reset();
	bOutNative = false;
	if (!IsStructuralDefaultPin(Node, Pin) || !HasStoredDefaultValue(Pin))
	{
		return false;
	}
	TSharedPtr<FJsonObject> Descriptor;
	FCortexCommandResult ReadError;
	if (FCortexGraphPinDefaults::ReadDefault(Pin, Descriptor, ReadError) && Descriptor.IsValid())
	{
		FString Expected;
		FString Actual;
		FString Failure;
		if (FCortexGraphPinDefaults::CompareAppliedLiteral(Pin, Descriptor, Expected, Actual, Failure)
			&& Expected == Actual)
		{
			OutLiteral = Descriptor;
			bOutNative = false;
			return true;
		}
	}
	OutLiteral = MakeShared<FJsonObject>();
	OutLiteral->SetStringField(TEXT("kind"), TEXT("native"));
	OutLiteral->SetStringField(TEXT("value"), Pin->DefaultValue);
	bOutNative = true;
	return true;
}

UEdGraphPin* FindPinByName(
	UEdGraphNode* Node,
	const FString& RequestedName,
	const bool bRequireInput,
	UEdGraphPin** OutAnyMatching = nullptr)
{
	if (OutAnyMatching)
	{
		*OutAnyMatching = nullptr;
	}
	if (!Node)
	{
		return nullptr;
	}
	for (UEdGraphPin* Pin : Node->Pins)
	{
		if (!Pin || !Pin->PinName.ToString().Equals(RequestedName, ESearchCase::IgnoreCase))
		{
			continue;
		}
		if (OutAnyMatching && *OutAnyMatching == nullptr)
		{
			*OutAnyMatching = Pin;
		}
		if ((bRequireInput && Pin->Direction == EGPD_Input) || (!bRequireInput && Pin->Direction == EGPD_Output))
		{
			return Pin;
		}
	}
	return nullptr;
}

TSharedPtr<FJsonObject> MakeNodeDiffEntry(const FGuid& Guid, const FString& Family, const bool bOpaque)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
	Object->SetStringField(TEXT("family"), Family);
	Object->SetBoolField(TEXT("opaque"), bOpaque);
	return Object;
}

TSharedPtr<FJsonObject> MakeDefaultDiffEntry(
	const FGuid& Guid,
	const FString& PinName,
	const TSharedPtr<FJsonObject>& Literal)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
	Object->SetStringField(TEXT("pin"), PinName);
	Object->SetObjectField(TEXT("literal"), Literal.IsValid() ? Literal : MakeShared<FJsonObject>());
	return Object;
}

TSharedPtr<FJsonObject> MakeEdgeDiffEntry(const FTextEdge& Edge)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetStringField(TEXT("from_node_guid"), CanonicalGuidText(Edge.FromNode));
	Object->SetStringField(TEXT("from_pin"), Edge.FromPin);
	Object->SetStringField(TEXT("to_node_guid"), CanonicalGuidText(Edge.ToNode));
	Object->SetStringField(TEXT("to_pin"), Edge.ToPin);
	return Object;
}

bool BuildLiveSnapshot(
	UBlueprint* Blueprint,
	const FCortexGraphTreeEntry& Entry,
	FLiveSnapshot& OutSnapshot,
	FCortexCommandResult& OutError)
{
	OutSnapshot = FLiveSnapshot();
	OutError = FCortexCommandResult();
	if (!Blueprint || !Entry.Graph)
	{
		OutError = MakeReasonError(CortexErrorCodes::GraphNotFound, TEXT("graph_not_found"), TEXT("Target graph is missing"));
		return false;
	}
	UEdGraph* Graph = Entry.Graph;
	TArray<UEdGraphNode*> LiveNodes;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (Node)
		{
			LiveNodes.Add(Node);
		}
	}
	if (LiveNodes.Num() > FCortexGraphTextFormat::MaxDocumentNodes)
	{
		OutError = MakeLimitError(TEXT("nodes"), FCortexGraphTextFormat::MaxDocumentNodes, LiveNodes.Num());
		return false;
	}

	TArray<FString> InvalidNodes;
	TMap<FGuid, UEdGraphNode*> SeenNodes;
	for (UEdGraphNode* Node : LiveNodes)
	{
		if (!Node->NodeGuid.IsValid())
		{
			InvalidNodes.Add(Node->GetName());
			continue;
		}
		if (SeenNodes.Contains(Node->NodeGuid))
		{
			InvalidNodes.Add(CanonicalGuidText(Node->NodeGuid));
			continue;
		}
		SeenNodes.Add(Node->NodeGuid, Node);
	}
	if (InvalidNodes.Num() > 0)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FString& Invalid : InvalidNodes)
		{
			Values.Add(MakeShared<FJsonValueString>(Invalid));
		}
		Details->SetArrayField(TEXT("nodes"), Values);
		OutError = MakeReasonError(CortexErrorCodes::InvalidOperation,
			TEXT("invalid_node_guid"),
			TEXT("Graph contains invalid or duplicate node GUIDs"), Details);
		return false;
	}

	TArray<FString> AmbiguousPins;
	for (UEdGraphNode* Node : LiveNodes)
	{
		TSet<FString> Keys;
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (!Pin)
			{
				continue;
			}
			const FString Key = FString::Printf(TEXT("%s|%d"), *LowerPinName(Pin->PinName.ToString()), static_cast<int32>(Pin->Direction));
			if (Keys.Contains(Key))
			{
				AmbiguousPins.Add(FString::Printf(TEXT("%s:%s:%d"), *CanonicalGuidText(Node->NodeGuid), *Pin->PinName.ToString(), static_cast<int32>(Pin->Direction)));
			}
			Keys.Add(Key);
		}
	}
	if (AmbiguousPins.Num() > 0)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FString& Ambiguous : AmbiguousPins)
		{
			Values.Add(MakeShared<FJsonValueString>(Ambiguous));
		}
		Details->SetArrayField(TEXT("ambiguous_pins"), Values);
		OutError = MakeReasonError(CortexErrorCodes::InvalidOperation, TEXT("ambiguous_pins"),
			TEXT("Graph contains multiple pins with the same name and direction on one node"), Details);
		return false;
	}

	FProbeScope Scope = CreateProbeScope(Blueprint, Entry);
	OutSnapshot.Doc.AssetPath = Blueprint->GetPathName();
	OutSnapshot.Doc.GraphGuid = Graph->GraphGuid;
	OutSnapshot.Doc.GraphPath = Entry.Path;
	OutSnapshot.NodesByGuid = SeenNodes;

	TSet<UEdGraphNode*> GraphNodeSet;
	for (UEdGraphNode* Node : LiveNodes)
	{
		GraphNodeSet.Add(Node);
	}

	for (UEdGraphNode* Node : LiveNodes)
	{
		FCortexGraphTextNode TextNode;
		TextNode.Guid = Node->NodeGuid;

		FString Family;
		TSharedPtr<FJsonObject> Params;
		FString DescribeReason;
		bool bAuthorable = FCortexGraphNodeContract::DescribeLiveNode(Blueprint, Node, Family, Params, DescribeReason);
		if (bAuthorable)
		{
			FString ProofFailure;
			if (!ProveLiveNode(Blueprint, Scope, Node, Family, Params, ProofFailure))
			{
				bAuthorable = false;
			}
		}
		if (bAuthorable)
		{
			TextNode.bOpaque = false;
			TextNode.Family = Family;
			TextNode.Params = Params.IsValid() ? Params : MakeShared<FJsonObject>();
		}
		else
		{
			TextNode.bOpaque = true;
			TextNode.Family = Node->GetClass()->GetPathName();
			TextNode.Params = MakeShared<FJsonObject>();
		}

		TMap<FString, TSharedPtr<FJsonObject>>& StoredDefaults = OutSnapshot.AllStoredDefaults.FindOrAdd(Node->NodeGuid);
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (!Pin) continue;
			TSharedPtr<FJsonObject> Literal;
			bool bNative = false;
			if (!ReadStoredDefaultLiteral(Node, Pin, Literal, bNative)) continue;
			StoredDefaults.Add(Pin->PinName.ToString(), Literal);
			if (Pin->LinkedTo.Num() == 0)
			{
				TextNode.Defaults.Add({ Pin->PinName.ToString(), Literal });
			}
		}

		OutSnapshot.Doc.Nodes.Add(Node->NodeGuid, MoveTemp(TextNode));
	}

	TSet<FString> EdgeKeys;
	for (UEdGraphNode* Node : LiveNodes)
	{
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (!Pin || Pin->Direction != EGPD_Output) continue;
			for (UEdGraphPin* Linked : Pin->LinkedTo)
			{
				UEdGraphNode* LinkedNode = Linked ? Linked->GetOwningNode() : nullptr;
				if (!LinkedNode || !GraphNodeSet.Contains(LinkedNode))
				{
					OutError = MakeReasonError(CortexErrorCodes::InvalidOperation, TEXT("invalid_link"),
						FString::Printf(TEXT("Graph has a link from node %s to an invalid node"), *CanonicalGuidText(Node->NodeGuid)));
					return false;
				}
				const FString Key = EdgeKey(Node->NodeGuid, Pin->PinName.ToString(), LinkedNode->NodeGuid, Linked->PinName.ToString());
				if (EdgeKeys.Contains(Key)) continue;
				EdgeKeys.Add(Key);
				FCortexGraphTextEdge Edge;
				Edge.FromNode = Node->NodeGuid;
				Edge.FromPin = Pin->PinName.ToString();
				Edge.ToNode = LinkedNode->NodeGuid;
				Edge.ToPin = Linked->PinName.ToString();
				OutSnapshot.Doc.Edges.Add(MoveTemp(Edge));
			}
		}
	}

	for (const auto& Pair : OutSnapshot.Doc.Nodes)
	{
		if (Pair.Value.bOpaque)
		{
			++OutSnapshot.OpaqueCount;
		}
		else
		{
			++OutSnapshot.NodeCount;
		}
		for (const FCortexGraphTextDefault& Default : Pair.Value.Defaults)
		{
			++OutSnapshot.DefaultCount;
			FString Kind;
			if (Default.Literal.IsValid() && Default.Literal->TryGetStringField(TEXT("kind"), Kind) && Kind == TEXT("native"))
			{
				++OutSnapshot.NativeDefaultCount;
			}
		}
	}
	OutSnapshot.EdgeCount = OutSnapshot.Doc.Edges.Num();
	OutSnapshot.Fingerprint = FCortexGraphPatchState::ComputeFingerprint(Blueprint);
	OutSnapshot.Text = FCortexGraphTextFormat::SerializeCanonical(OutSnapshot.Doc);
	OutSnapshot.Revision = FCortexGraphTextFormat::ComputeRevision(OutSnapshot.Text, OutSnapshot.Fingerprint);
	return true;
}

bool BuildLiveSnapshotForGraph(
	UBlueprint* Blueprint,
	const FGuid& GraphGuid,
	const FString& GraphPath,
	const FString& SubgraphPath,
	FLiveSnapshot& OutSnapshot,
	FCortexCommandResult& OutError)
{
	TArray<FCortexGraphTreeEntry> Tree;
	FCortexGraphTree::Collect(Blueprint, Tree);
	for (const FCortexGraphTreeEntry& Entry : Tree)
	{
		if (!Entry.Graph || Entry.Graph->GraphGuid != GraphGuid) continue;
		if (!GraphPath.IsEmpty() && Entry.Path != GraphPath) continue;
		if (!SubgraphPath.IsEmpty() && Entry.SubgraphPath != SubgraphPath && Entry.Path != GraphPath) continue;
		return BuildLiveSnapshot(Blueprint, Entry, OutSnapshot, OutError);
	}
	// Fall back to graph GUID alone if the path was not retained in a locator.
	for (const FCortexGraphTreeEntry& Entry : Tree)
	{
		if (Entry.Graph && Entry.Graph->GraphGuid == GraphGuid)
		{
			return BuildLiveSnapshot(Blueprint, Entry, OutSnapshot, OutError);
		}
	}
	OutError = MakeReasonError(CortexErrorCodes::GraphNotFound, TEXT("graph_not_found"), TEXT("Target graph was not found"));
	return false;
}

bool TryFindDefaultLiteral(
	const FCortexGraphTextNode& Node,
	const FString& PinName,
	TSharedPtr<FJsonObject>& OutLiteral)
{
	const FString Lower = LowerPinName(PinName);
	for (const FCortexGraphTextDefault& Default : Node.Defaults)
	{
		if (LowerPinName(Default.PinName) == Lower)
		{
			OutLiteral = Default.Literal;
			return true;
		}
	}
	OutLiteral.Reset();
	return false;
}

bool ComputeReconciliation(
	UBlueprint* Blueprint,
	const FCortexGraphTreeEntry& Entry,
	const FLiveSnapshot& Live,
	const FCortexGraphTextDocument& Parsed,
	FProbeScope& Scope,
	FReconciliation& OutResult,
	FCortexCommandResult& OutError)
{
	OutResult = FReconciliation();
	OutError = FCortexCommandResult();
	OutResult.NormalizedDoc.AssetPath = Parsed.AssetPath;
	OutResult.NormalizedDoc.GraphGuid = Parsed.GraphGuid;
	OutResult.NormalizedDoc.GraphPath = Parsed.GraphPath;

	TMap<FGuid, UEdGraphNode*> ResolutionNodes;
	TArray<FGuid> DocGuids;
	Parsed.Nodes.GetKeys(DocGuids);
	DocGuids.Sort([](const FGuid& A, const FGuid& B) { return CanonicalGuidText(A) < CanonicalGuidText(B); });

	for (const FGuid& Guid : DocGuids)
	{
		const FCortexGraphTextNode* DocNode = Parsed.Nodes.Find(Guid);
		if (!DocNode) continue;
		const FCortexGraphTextNode* LiveNode = Live.Doc.Nodes.Find(Guid);

		FCortexGraphTextNode Normalized;
		Normalized.Guid = Guid;
		Normalized.bOpaque = DocNode->bOpaque;
		Normalized.Family = DocNode->Family;
		Normalized.Params = DocNode->Params.IsValid() ? MakeShared<FJsonObject>(*DocNode->Params) : MakeShared<FJsonObject>();

		if (LiveNode)
		{
			ResolutionNodes.Add(Guid, Live.NodesByGuid.FindRef(Guid));
			if (LiveNode->bOpaque)
			{
				if (!DocNode->bOpaque)
				{
					TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
					Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
					AddRefusal(OutResult.Refusals, TEXT("not_text_authorable"),
						FString::Printf(TEXT("node %s is opaque (%s) and cannot be declared as a node line"),
							*CanonicalGuidText(Guid), *LiveNode->Family), Extra);
				}
				else if (DocNode->Family != LiveNode->Family)
				{
					TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
					Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
					Extra->SetStringField(TEXT("expected"), LiveNode->Family);
					Extra->SetStringField(TEXT("actual"), DocNode->Family);
					AddRefusal(OutResult.Refusals, TEXT("opaque_retyped"),
						FString::Printf(TEXT("opaque node %s class cannot change from '%s' to '%s'"),
							*CanonicalGuidText(Guid), *LiveNode->Family, *DocNode->Family), Extra);
				}
			}
			else
			{
				if (DocNode->bOpaque)
				{
					TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
					Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
					Extra->SetStringField(TEXT("expected"), LiveNode->Family);
					Extra->SetStringField(TEXT("actual"), DocNode->Family);
					AddRefusal(OutResult.Refusals, TEXT("opaque_retyped"),
						FString::Printf(TEXT("node %s is authorable as %s and cannot be replaced by an opaque line"),
							*CanonicalGuidText(Guid), *LiveNode->Family), Extra);
				}
				else
				{
					FString CanonicalFamily;
					TSharedPtr<FJsonObject> CanonicalParams;
					FString NormalizeReason;
					if (!NormalizeFamilyForDoc(DocNode->Family, DocNode->Params, CanonicalFamily, CanonicalParams, NormalizeReason))
					{
						TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
						Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
						AddRefusal(OutResult.Refusals, TEXT("not_text_authorable"),
							FString::Printf(TEXT("node %s: %s"), *CanonicalGuidText(Guid), *NormalizeReason), Extra);
					}
					else
					{
						Normalized.Family = CanonicalFamily;
						Normalized.Params = CanonicalParams;
						if (CanonicalFamily != LiveNode->Family || !ObjectJsonEqual(CanonicalParams, LiveNode->Params))
						{
							TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
							Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
							Extra->SetStringField(TEXT("expected_family"), LiveNode->Family);
							Extra->SetStringField(TEXT("actual_family"), CanonicalFamily);
							AddRefusal(OutResult.Refusals, TEXT("node_retyped"),
								FString::Printf(TEXT("node %s identity cannot change in place; remove it and add a node with a new GUID"),
									*CanonicalGuidText(Guid)), Extra);
						}
					}
				}
			}
		}
		else
		{
			if (DocNode->bOpaque)
			{
				TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
				Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
				AddRefusal(OutResult.Refusals, TEXT("opaque_create"),
					FString::Printf(TEXT("new opaque node %s cannot be created from text"), *CanonicalGuidText(Guid)), Extra);
			}
			else
			{
				FString CanonicalFamily;
				TSharedPtr<FJsonObject> CanonicalParams;
				FString NormalizeReason;
				if (!NormalizeFamilyForDoc(DocNode->Family, DocNode->Params, CanonicalFamily, CanonicalParams, NormalizeReason))
				{
					TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
					Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
					AddRefusal(OutResult.Refusals, TEXT("not_text_authorable"),
						FString::Printf(TEXT("new node %s: %s"), *CanonicalGuidText(Guid), *NormalizeReason), Extra);
				}
				else
				{
					Normalized.Family = CanonicalFamily;
					Normalized.Params = CanonicalParams;
					UEdGraphNode* Probe = nullptr;
					FString ProofFailure;
					if (!BuildPlannedProbeNode(Blueprint, Scope, CanonicalFamily, CanonicalParams, Probe, ProofFailure))
					{
						TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
						Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
						AddRefusal(OutResult.Refusals, TEXT("not_round_trippable"),
							FString::Printf(TEXT("new node %s cannot be constructed round-trippably: %s"),
								*CanonicalGuidText(Guid), *ProofFailure), Extra);
					}
					else
					{
						ResolutionNodes.Add(Guid, Probe);
						OutResult.AddedGuids.Add(Guid);
					}
				}
			}
		}

		OutResult.NormalizedDoc.Nodes.Add(Guid, Normalized);
	}

	OutResult.AddedGuids.Sort([](const FGuid& A, const FGuid& B) { return CanonicalGuidText(A) < CanonicalGuidText(B); });
	TArray<FGuid> AllAddedGuids;
	for (const FGuid& Guid : DocGuids)
	{
		if (!Live.Doc.Nodes.Contains(Guid))
		{
			AllAddedGuids.Add(Guid);
		}
	}
	for (const FGuid& Guid : AllAddedGuids)
	{
		const FCortexGraphTextNode* Node = OutResult.NormalizedDoc.Nodes.Find(Guid);
		OutResult.NodesAdded.Add(MakeShared<FJsonValueObject>(
			MakeNodeDiffEntry(Guid, Node ? Node->Family : FString(), Node ? Node->bOpaque : false)));
	}

	TArray<FGuid> LiveGuids;
	Live.Doc.Nodes.GetKeys(LiveGuids);
	LiveGuids.Sort([](const FGuid& A, const FGuid& B) { return CanonicalGuidText(A) < CanonicalGuidText(B); });
	for (const FGuid& Guid : LiveGuids)
	{
		if (Parsed.Nodes.Contains(Guid))
		{
			continue;
		}
		const FCortexGraphTextNode* LiveNode = Live.Doc.Nodes.Find(Guid);
		OutResult.RemovedGuids.Add(Guid);
		OutResult.NodesRemoved.Add(MakeShared<FJsonValueObject>(
			MakeNodeDiffEntry(Guid, LiveNode ? LiveNode->Family : FString(), LiveNode ? LiveNode->bOpaque : false)));
		UEdGraphNode* NativeNode = Live.NodesByGuid.FindRef(Guid);
		if (NativeNode)
		{
			FString BlockedReason;
			if (FCortexGraphMigrationOps::NodeRemovalBlockedReason(NativeNode, BlockedReason))
			{
				TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
				Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
				Extra->SetStringField(TEXT("blocked_reason"), BlockedReason);
				AddRefusal(OutResult.Refusals, TEXT("removal_blocked"),
					FString::Printf(TEXT("node %s cannot be removed by text: %s"), *CanonicalGuidText(Guid), *BlockedReason), Extra);
			}
		}
	}
	OutResult.NodesAddedCount = AllAddedGuids.Num();
	OutResult.NodesRemovedCount = OutResult.RemovedGuids.Num();

	TArray<FTextEdge> DesiredEdges;
	for (const FCortexGraphTextEdge& Edge : Parsed.Edges)
	{
		FTextEdge Canonical;
		Canonical.FromNode = Edge.FromNode;
		Canonical.FromPin = Edge.FromPin;
		Canonical.ToNode = Edge.ToNode;
		Canonical.ToPin = Edge.ToPin;
		UEdGraphNode* FromNode = ResolutionNodes.FindRef(Edge.FromNode);
		UEdGraphNode* ToNode = ResolutionNodes.FindRef(Edge.ToNode);
		if (FromNode)
		{
			UEdGraphPin* Pin = FindPinByName(FromNode, Edge.FromPin, /*bRequireInput=*/false);
			if (!Pin)
			{
				TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
				Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Edge.FromNode));
				Extra->SetStringField(TEXT("pin"), Edge.FromPin);
				AddRefusal(OutResult.Refusals, TEXT("not_round_trippable"),
					FString::Printf(TEXT("edge output pin '%s' does not exist on node %s"),
						*Edge.FromPin, *CanonicalGuidText(Edge.FromNode)), Extra);
			}
			else
			{
				Canonical.FromPin = Pin->PinName.ToString();
			}
		}
		if (ToNode)
		{
			UEdGraphPin* Pin = FindPinByName(ToNode, Edge.ToPin, /*bRequireInput=*/true);
			if (!Pin)
			{
				TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
				Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Edge.ToNode));
				Extra->SetStringField(TEXT("pin"), Edge.ToPin);
				AddRefusal(OutResult.Refusals, TEXT("not_round_trippable"),
					FString::Printf(TEXT("edge input pin '%s' does not exist on node %s"),
						*Edge.ToPin, *CanonicalGuidText(Edge.ToNode)), Extra);
			}
			else
			{
				Canonical.ToPin = Pin->PinName.ToString();
			}
		}
		DesiredEdges.Add(MoveTemp(Canonical));
	}
	OutResult.CanonicalEdges = DesiredEdges;
	OutResult.NormalizedDoc.Edges.Reserve(DesiredEdges.Num());
	for (const FTextEdge& Edge : DesiredEdges)
	{
		FCortexGraphTextEdge TextEdge;
		TextEdge.FromNode = Edge.FromNode;
		TextEdge.FromPin = Edge.FromPin;
		TextEdge.ToNode = Edge.ToNode;
		TextEdge.ToPin = Edge.ToPin;
		OutResult.NormalizedDoc.Edges.Add(MoveTemp(TextEdge));
	}

	TSet<FString> LiveEdgeKeys;
	for (const FCortexGraphTextEdge& Edge : Live.Doc.Edges)
	{
		LiveEdgeKeys.Add(EdgeKey(Edge));
	}
	TSet<FString> DesiredEdgeKeys;
	TSet<FString> ConnectedInputKeys;
	for (const FTextEdge& Edge : DesiredEdges)
	{
		const FString Key = EdgeKey(Edge);
		DesiredEdgeKeys.Add(Key);
		ConnectedInputKeys.Add(FString::Printf(TEXT("%s|%s"), *CanonicalGuidText(Edge.ToNode), *LowerPinName(Edge.ToPin)));
		if (!LiveEdgeKeys.Contains(Key))
		{
			OutResult.EdgesAdded.Add(MakeShared<FJsonValueObject>(MakeEdgeDiffEntry(Edge)));
			OutResult.Connections.Add(Edge);
		}
	}
	for (const FCortexGraphTextEdge& Edge : Live.Doc.Edges)
	{
		FTextEdge Canonical;
		Canonical.FromNode = Edge.FromNode;
		Canonical.FromPin = Edge.FromPin;
		Canonical.ToNode = Edge.ToNode;
		Canonical.ToPin = Edge.ToPin;
		const FString Key = EdgeKey(Edge);
		if (!DesiredEdgeKeys.Contains(Key))
		{
			OutResult.EdgesRemoved.Add(MakeShared<FJsonValueObject>(MakeEdgeDiffEntry(Canonical)));
			if (Parsed.Nodes.Contains(Edge.FromNode) && Parsed.Nodes.Contains(Edge.ToNode))
			{
				OutResult.Disconnects.Add(Canonical);
			}
		}
	}
	OutResult.EdgesAddedCount = OutResult.EdgesAdded.Num();
	OutResult.EdgesRemovedCount = OutResult.EdgesRemoved.Num();

	// Unlinked CreateDelegate producer prediction: a retained producer that pointed at a removed node
	// must keep or regain a delegate-output link in the final document.
	for (const auto& LivePair : Live.NodesByGuid)
	{
		UK2Node_CreateDelegate* CreateDelegate = Cast<UK2Node_CreateDelegate>(LivePair.Value);
		if (!CreateDelegate || !Parsed.Nodes.Contains(LivePair.Key))
		{
			continue;
		}
		const UEdGraphPin* DelegateOut = CreateDelegate->GetDelegateOutPin();
		if (!DelegateOut)
		{
			continue;
		}
		bool bPointedAtRemoved = false;
		for (const UEdGraphPin* Linked : DelegateOut->LinkedTo)
		{
			const UEdGraphNode* LinkedNode = Linked ? Linked->GetOwningNode() : nullptr;
			if (LinkedNode && OutResult.RemovedGuids.Contains(LinkedNode->NodeGuid))
			{
				bPointedAtRemoved = true;
				break;
			}
		}
		if (!bPointedAtRemoved)
		{
			continue;
		}
		bool bHasFinalLink = false;
		for (const FTextEdge& Edge : DesiredEdges)
		{
			if (Edge.FromNode == LivePair.Key
				&& Edge.FromPin.Equals(DelegateOut->PinName.ToString(), ESearchCase::IgnoreCase)
				&& !OutResult.RemovedGuids.Contains(Edge.ToNode))
			{
				bHasFinalLink = true;
				break;
			}
		}
		if (!bHasFinalLink)
		{
			TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
			Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(LivePair.Key));
			Extra->SetStringField(TEXT("pin"), DelegateOut->PinName.ToString());
			AddRefusal(OutResult.Refusals, TEXT("unlinked_create_delegate"),
				FString::Printf(TEXT("removing nodes would leave CreateDelegate node %s without a delegate link"),
					*CanonicalGuidText(LivePair.Key)), Extra);
		}
	}

	// Defaults: explicit lines first.
	TMap<FGuid, TSet<FString>> ExplicitDefaultPins;
	OutResult.ExplicitDefaultCount = 0;
	for (const FGuid& Guid : DocGuids)
	{
		const FCortexGraphTextNode* DocNode = Parsed.Nodes.Find(Guid);
		FCortexGraphTextNode* NormalizedNode = OutResult.NormalizedDoc.Nodes.Find(Guid);
		if (!DocNode || !NormalizedNode) continue;
		const FCortexGraphTextNode* LiveNode = Live.Doc.Nodes.Find(Guid);
		const bool bExisting = LiveNode != nullptr;
		UEdGraphNode* ResNode = ResolutionNodes.FindRef(Guid);
		UEdGraphNode* LiveNativeNode = Live.NodesByGuid.FindRef(Guid);
		TSet<FString>& ExplicitPins = ExplicitDefaultPins.FindOrAdd(Guid);

		TArray<FCortexGraphTextDefault> SortedDefaults = DocNode->Defaults;
		SortedDefaults.Sort([](const FCortexGraphTextDefault& A, const FCortexGraphTextDefault& B)
		{
			return A.PinName.Compare(B.PinName, ESearchCase::CaseSensitive) < 0;
		});
		for (const FCortexGraphTextDefault& Default : SortedDefaults)
		{
			++OutResult.ExplicitDefaultCount;
			FCortexGraphTextDefault NormalizedDefault;
			NormalizedDefault.PinName = Default.PinName;
			NormalizedDefault.Literal = Default.Literal;
			if (!ResNode)
			{
				NormalizedNode->Defaults.Add(NormalizedDefault);
				continue;
			}
			UEdGraphPin* AnyPin = nullptr;
			UEdGraphPin* Pin = FindPinByName(ResNode, Default.PinName, /*bRequireInput=*/true, &AnyPin);
			if (!Pin || !IsStructuralDefaultPin(ResNode, Pin))
			{
				TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
				Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
				Extra->SetStringField(TEXT("pin"), Default.PinName);
				const FString Detail = (AnyPin && AnyPin->Direction != EGPD_Input)
					? TEXT("default target is an output pin")
					: (!Pin ? TEXT("default pin does not exist") : TEXT("default target is an exec, hidden, orphaned or sub-pin"));
				AddRefusal(OutResult.Refusals, TEXT("not_default_pin"),
					FString::Printf(TEXT("node %s pin '%s': %s"), *CanonicalGuidText(Guid), *Default.PinName, *Detail), Extra);
				continue;
			}
			const FString CanonicalPin = Pin->PinName.ToString();
			NormalizedDefault.PinName = CanonicalPin;
			ExplicitPins.Add(LowerPinName(CanonicalPin));
			const FString InputKey = FString::Printf(TEXT("%s|%s"), *CanonicalGuidText(Guid), *LowerPinName(CanonicalPin));
			if (ConnectedInputKeys.Contains(InputKey))
			{
				TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
				Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
				Extra->SetStringField(TEXT("pin"), CanonicalPin);
				AddRefusal(OutResult.Refusals, TEXT("default_on_connected_input"),
					FString::Printf(TEXT("node %s input pin '%s' is connected in the final text and cannot also carry a default"),
						*CanonicalGuidText(Guid), *CanonicalPin), Extra);
				continue;
			}
			if (!Default.Literal.IsValid())
			{
				TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
				Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
				Extra->SetStringField(TEXT("pin"), CanonicalPin);
				AddRefusal(OutResult.Refusals, TEXT("not_round_trippable"), TEXT("default literal is empty"), Extra);
				continue;
			}
			FString LiteralKind;
			Default.Literal->TryGetStringField(TEXT("kind"), LiteralKind);
			if (!bExisting)
			{
				if (LiteralKind == TEXT("native"))
				{
					TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
					Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
					Extra->SetStringField(TEXT("pin"), CanonicalPin);
					AddRefusal(OutResult.Refusals, TEXT("native_default_edit"),
						FString::Printf(TEXT("native default on new node %s pin '%s' is read-only"), *CanonicalGuidText(Guid), *CanonicalPin), Extra);
					continue;
				}
				FCortexCommandResult ValidateError;
				if (!FCortexGraphPinDefaults::Validate(Pin, Default.Literal, ValidateError))
				{
					TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
					Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
					Extra->SetStringField(TEXT("pin"), CanonicalPin);
					AddRefusal(OutResult.Refusals, TEXT("not_round_trippable"),
						FString::Printf(TEXT("new node %s pin '%s' default is invalid: %s"), *CanonicalGuidText(Guid), *CanonicalPin, *ValidateError.ErrorMessage), Extra);
					continue;
				}
				if (LiteralLeavesNoStoredDefault(Default.Literal))
				{
					TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
					Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
					Extra->SetStringField(TEXT("pin"), CanonicalPin);
					AddRefusal(OutResult.Refusals, TEXT("not_round_trippable"),
						FString::Printf(TEXT("new node %s pin '%s' explicit default does not leave a stored value; clearing a stored default is not expressible in graph text v1"),
							*CanonicalGuidText(Guid), *CanonicalPin), Extra);
					continue;
				}
				OutResult.NewNodeDefaults.FindOrAdd(Guid).Add(CanonicalPin, Default.Literal);
				OutResult.DefaultsSet.Add(MakeShared<FJsonValueObject>(MakeDefaultDiffEntry(Guid, CanonicalPin, Default.Literal)));
				NormalizedNode->Defaults.Add(NormalizedDefault);
				continue;
			}

			UEdGraphPin* LivePin = LiveNativeNode ? FindPinByName(LiveNativeNode, CanonicalPin, true) : nullptr;
			TSharedPtr<FJsonObject> LiveExported;
			const bool bHasLiveExported = LiveNode && TryFindDefaultLiteral(*LiveNode, CanonicalPin, LiveExported);
			if (LiteralKind == TEXT("native"))
			{
				if (bHasLiveExported && ObjectJsonEqual(Default.Literal, LiveExported))
				{
					NormalizedNode->Defaults.Add(NormalizedDefault);
					continue;
				}
				TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
				Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
				Extra->SetStringField(TEXT("pin"), CanonicalPin);
				AddRefusal(OutResult.Refusals, TEXT("native_default_edit"),
					FString::Printf(TEXT("native default on existing node %s pin '%s' is read-only"), *CanonicalGuidText(Guid), *CanonicalPin), Extra);
				continue;
			}
			FCortexCommandResult ValidateError;
			if (!LivePin || !FCortexGraphPinDefaults::Validate(LivePin, Default.Literal, ValidateError))
			{
				TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
				Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
				Extra->SetStringField(TEXT("pin"), CanonicalPin);
				AddRefusal(OutResult.Refusals, TEXT("not_round_trippable"),
					FString::Printf(TEXT("node %s pin '%s' default is invalid: %s"),
						*CanonicalGuidText(Guid), *CanonicalPin,
						LivePin ? *ValidateError.ErrorMessage : TEXT("live pin does not exist")), Extra);
				continue;
			}
			if (bHasLiveExported && ObjectJsonEqual(Default.Literal, LiveExported))
			{
				NormalizedNode->Defaults.Add(NormalizedDefault);
				continue;
			}
			if (LiteralLeavesNoStoredDefault(Default.Literal))
			{
				TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
				Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
				Extra->SetStringField(TEXT("pin"), CanonicalPin);
				AddRefusal(OutResult.Refusals, TEXT("not_round_trippable"),
					FString::Printf(TEXT("node %s pin '%s' explicit default does not leave a stored value; clearing a stored default is not expressible in graph text v1"),
						*CanonicalGuidText(Guid), *CanonicalPin), Extra);
				continue;
			}
			if (bHasLiveExported)
			{
				FString LiveKind;
				LiveExported->TryGetStringField(TEXT("kind"), LiveKind);
				if (LiveKind == TEXT("native"))
				{
					TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
					Extra->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
					Extra->SetStringField(TEXT("pin"), CanonicalPin);
					AddRefusal(OutResult.Refusals, TEXT("native_default_edit"),
						FString::Printf(TEXT("node %s pin '%s' carries a read-only native default"), *CanonicalGuidText(Guid), *CanonicalPin), Extra);
					continue;
				}
			}
			OutResult.PinUpdates.Add({ Guid, CanonicalPin, Default.Literal });
			OutResult.DefaultsSet.Add(MakeShared<FJsonValueObject>(MakeDefaultDiffEntry(Guid, CanonicalPin, Default.Literal)));
			NormalizedNode->Defaults.Add(NormalizedDefault);
		}
	}
	OutResult.DefaultsSetCount = OutResult.DefaultsSet.Num();

	// Inherited defaults: stored live defaults (or constructor defaults on successful probes) whose pin
	// has no explicit line and is unconnected in the final text.
	for (const FGuid& Guid : DocGuids)
	{
		const FCortexGraphTextNode* NormalizedNode = OutResult.NormalizedDoc.Nodes.Find(Guid);
		if (!NormalizedNode) continue;
		const TSet<FString>& Explicit = ExplicitDefaultPins.FindRef(Guid);
		auto AddInherited = [&](const FString& PinName, const TSharedPtr<FJsonObject>& Literal)
		{
			if (Explicit.Contains(LowerPinName(PinName))) return;
			const FString InputKey = FString::Printf(TEXT("%s|%s"), *CanonicalGuidText(Guid), *LowerPinName(PinName));
			if (ConnectedInputKeys.Contains(InputKey)) return;
			OutResult.DefaultsInherited.Add(MakeShared<FJsonValueObject>(MakeDefaultDiffEntry(Guid, PinName, Literal)));
		};
		if (const TMap<FString, TSharedPtr<FJsonObject>>* Stored = Live.AllStoredDefaults.Find(Guid))
		{
			TArray<FString> Pins;
			Stored->GetKeys(Pins);
			Pins.Sort();
			for (const FString& PinName : Pins)
			{
				AddInherited(PinName, Stored->FindRef(PinName));
			}
		}
		else if (!Live.Doc.Nodes.Contains(Guid))
		{
			UEdGraphNode* Probe = ResolutionNodes.FindRef(Guid);
			if (Probe)
			{
				TArray<FString> Pins;
				TMap<FString, TSharedPtr<FJsonObject>> ProbeDefaults;
				for (UEdGraphPin* Pin : Probe->Pins)
				{
					TSharedPtr<FJsonObject> Literal;
					bool bNative = false;
					if (Pin && ReadStoredDefaultLiteral(Probe, Pin, Literal, bNative))
					{
						ProbeDefaults.Add(Pin->PinName.ToString(), Literal);
						Pins.Add(Pin->PinName.ToString());
					}
				}
				Pins.Sort();
				for (const FString& PinName : Pins)
				{
					AddInherited(PinName, ProbeDefaults.FindRef(PinName));
				}
			}
		}
	}
	OutResult.DefaultsInheritedCount = OutResult.DefaultsInherited.Num();

	// Sort diff arrays for deterministic output.
	auto SortNodes = [](TArray<TSharedPtr<FJsonValue>>& Values)
	{
		Values.Sort([](const TSharedPtr<FJsonValue>& A, const TSharedPtr<FJsonValue>& B)
		{
			return A->AsObject()->GetStringField(TEXT("node_guid")) < B->AsObject()->GetStringField(TEXT("node_guid"));
		});
	};
	SortNodes(OutResult.NodesAdded);
	SortNodes(OutResult.NodesRemoved);
	auto SortDefaults = [](TArray<TSharedPtr<FJsonValue>>& Values)
	{
		Values.Sort([](const TSharedPtr<FJsonValue>& A, const TSharedPtr<FJsonValue>& B)
		{
			const TSharedPtr<FJsonObject> OA = A->AsObject();
			const TSharedPtr<FJsonObject> OB = B->AsObject();
			const FString KeyA = OA->GetStringField(TEXT("node_guid")) + TEXT("|") + OA->GetStringField(TEXT("pin"));
			const FString KeyB = OB->GetStringField(TEXT("node_guid")) + TEXT("|") + OB->GetStringField(TEXT("pin"));
			return KeyA < KeyB;
		});
	};
	SortDefaults(OutResult.DefaultsSet);
	SortDefaults(OutResult.DefaultsInherited);
	auto SortEdges = [](TArray<TSharedPtr<FJsonValue>>& Values)
	{
		Values.Sort([](const TSharedPtr<FJsonValue>& A, const TSharedPtr<FJsonValue>& B)
		{
			const TSharedPtr<FJsonObject> OA = A->AsObject();
			const TSharedPtr<FJsonObject> OB = B->AsObject();
			const FString KeyA = OA->GetStringField(TEXT("from_node_guid")) + TEXT("|") + OA->GetStringField(TEXT("from_pin")) + TEXT("|")
				+ OA->GetStringField(TEXT("to_node_guid")) + TEXT("|") + OA->GetStringField(TEXT("to_pin"));
			const FString KeyB = OB->GetStringField(TEXT("from_node_guid")) + TEXT("|") + OB->GetStringField(TEXT("from_pin")) + TEXT("|")
				+ OB->GetStringField(TEXT("to_node_guid")) + TEXT("|") + OB->GetStringField(TEXT("to_pin"));
			return KeyA < KeyB;
		});
	};
	SortEdges(OutResult.EdgesAdded);
	SortEdges(OutResult.EdgesRemoved);

	return true;
}

TSharedPtr<FJsonObject> MakeDiffJson(const FReconciliation& Reconciliation)
{
	TSharedPtr<FJsonObject> Diff = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> Nodes = MakeShared<FJsonObject>();
	Nodes->SetArrayField(TEXT("added"), Reconciliation.NodesAdded);
	Nodes->SetArrayField(TEXT("removed"), Reconciliation.NodesRemoved);
	Diff->SetObjectField(TEXT("nodes"), Nodes);
	TSharedPtr<FJsonObject> Defaults = MakeShared<FJsonObject>();
	Defaults->SetArrayField(TEXT("set"), Reconciliation.DefaultsSet);
	Defaults->SetArrayField(TEXT("inherited"), Reconciliation.DefaultsInherited);
	Diff->SetObjectField(TEXT("defaults"), Defaults);
	TSharedPtr<FJsonObject> Edges = MakeShared<FJsonObject>();
	Edges->SetArrayField(TEXT("added"), Reconciliation.EdgesAdded);
	Edges->SetArrayField(TEXT("removed"), Reconciliation.EdgesRemoved);
	Diff->SetObjectField(TEXT("edges"), Edges);
	return Diff;
}

TSharedPtr<FJsonObject> MakeDiffCountsJson(const FReconciliation& Reconciliation)
{
	TSharedPtr<FJsonObject> Counts = MakeShared<FJsonObject>();
	Counts->SetNumberField(TEXT("nodes_added"), Reconciliation.NodesAddedCount);
	Counts->SetNumberField(TEXT("nodes_removed"), Reconciliation.NodesRemovedCount);
	Counts->SetNumberField(TEXT("defaults_set"), Reconciliation.DefaultsSetCount);
	Counts->SetNumberField(TEXT("defaults_inherited"), Reconciliation.DefaultsInheritedCount);
	Counts->SetNumberField(TEXT("edges_added"), Reconciliation.EdgesAddedCount);
	Counts->SetNumberField(TEXT("edges_removed"), Reconciliation.EdgesRemovedCount);
	return Counts;
}

bool HasDiff(const FReconciliation& Reconciliation)
{
	return Reconciliation.NodesAddedCount > 0 || Reconciliation.NodesRemovedCount > 0
		|| Reconciliation.DefaultsSetCount > 0 || Reconciliation.EdgesAddedCount > 0 || Reconciliation.EdgesRemovedCount > 0;
}

FString MakePatchId(const FString& RevisionBefore, const FString& CanonicalInput)
{
	const FString Seed = RevisionBefore + TEXT("\n") + CanonicalInput;
	const FTCHARToUTF8 Utf8(*Seed);
	const FIoHash Hash = FIoHash::HashBuffer(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
	uint32 Words[4];
	FMemory::Memcpy(Words, Hash.GetBytes(), sizeof(Words));
	FGuid Guid(Words[0], Words[1], Words[2], Words[3]);
	if (!Guid.IsValid())
	{
		Guid = FGuid(1, Words[1], Words[2], Words[3]);
	}
	return Guid.ToString();
}

bool CountAssetNodes(UBlueprint* Blueprint, int32& OutCount)
{
	OutCount = 0;
	TArray<UEdGraph*> Graphs;
	Blueprint->GetAllGraphs(Graphs);
	for (UEdGraph* Graph : Graphs)
	{
		if (!Graph) continue;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node)
			{
				++OutCount;
				if (OutCount > FCortexGraphPatchOps::MaxScannedNodes)
				{
					return false;
				}
			}
		}
	}
	return true;
}

TSharedPtr<FJsonObject> MakeEndpointJson(const FGuid& NodeGuid, const FString& PinName, const bool bIsNewNode)
{
	TSharedPtr<FJsonObject> Endpoint = MakeShared<FJsonObject>();
	if (bIsNewNode)
	{
		Endpoint->SetStringField(TEXT("client_id"), CanonicalGuidText(NodeGuid));
	}
	else
	{
		Endpoint->SetStringField(TEXT("node_guid"), CanonicalGuidText(NodeGuid));
	}
	Endpoint->SetStringField(TEXT("pin"), PinName);
	return Endpoint;
}

bool BuildPatchRequest(
	UBlueprint* Blueprint,
	const FCortexGraphTreeEntry& Entry,
	const FLiveSnapshot& Live,
	const FCortexGraphTextDocument& Parsed,
	const FReconciliation& Reconciliation,
	const bool bCompile,
	const bool bSave,
	TSharedPtr<FJsonObject>& OutRequest,
	FCortexCommandResult& OutError)
{
	OutRequest = MakeShared<FJsonObject>();
	OutRequest->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	const FString CanonicalInput = FCortexGraphTextFormat::SerializeCanonical(Parsed);
	OutRequest->SetStringField(TEXT("patch_id"), MakePatchId(Live.Revision, CanonicalInput));

	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> GraphRef = MakeShared<FJsonObject>();
	GraphRef->SetStringField(TEXT("graph_guid"), CanonicalGuidText(Entry.Graph->GraphGuid));
	if (!Entry.SubgraphPath.IsEmpty())
	{
		GraphRef->SetStringField(TEXT("subgraph_path"), Entry.SubgraphPath);
	}
	Target->SetObjectField(TEXT("graph_ref"), GraphRef);
	OutRequest->SetObjectField(TEXT("target"), Target);
	OutRequest->SetObjectField(TEXT("expected_fingerprint"), Live.Fingerprint);

	TSet<FGuid> NewNodeGuids;
	for (const FGuid& Guid : Reconciliation.AddedGuids)
	{
		NewNodeGuids.Add(Guid);
	}

	TArray<TSharedPtr<FJsonValue>> Nodes;
	for (const FGuid& Guid : Reconciliation.AddedGuids)
	{
		const FCortexGraphTextNode* Node = Reconciliation.NormalizedDoc.Nodes.Find(Guid);
		if (!Node) continue;
		TSharedPtr<FJsonObject> NodeJson = MakeShared<FJsonObject>();
		NodeJson->SetStringField(TEXT("client_id"), CanonicalGuidText(Guid));
		NodeJson->SetStringField(TEXT("node_class"), Node->Family);
		NodeJson->SetStringField(TEXT("node_guid"), CanonicalGuidText(Guid));
		NodeJson->SetObjectField(TEXT("params"), Node->Params.IsValid() ? Node->Params : MakeShared<FJsonObject>());
		if (const TMap<FString, TSharedPtr<FJsonObject>>* Defaults = Reconciliation.NewNodeDefaults.Find(Guid))
		{
			TSharedPtr<FJsonObject> DefaultsObj = MakeShared<FJsonObject>();
			for (const auto& Pair : *Defaults)
			{
				DefaultsObj->SetObjectField(Pair.Key, Pair.Value);
			}
			NodeJson->SetObjectField(TEXT("defaults"), DefaultsObj);
		}
		Nodes.Add(MakeShared<FJsonValueObject>(NodeJson));
	}
	OutRequest->SetArrayField(TEXT("nodes"), Nodes);

	TArray<FString> RemoveGuids;
	for (const FGuid& Guid : Reconciliation.RemovedGuids)
	{
		RemoveGuids.Add(CanonicalGuidText(Guid));
	}
	RemoveGuids.Sort();
	OutRequest->SetArrayField(TEXT("remove_nodes"),
		[&]()
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			for (const FString& Guid : RemoveGuids)
			{
				Values.Add(MakeShared<FJsonValueString>(Guid));
			}
			return Values;
		}());

	// Disconnect removed live edges between surviving existing nodes.
	TArray<FTextEdge> SortedDisconnects = Reconciliation.Disconnects;
	SortedDisconnects.Sort([](const FTextEdge& A, const FTextEdge& B) { return EdgeKey(A) < EdgeKey(B); });
	TArray<TSharedPtr<FJsonValue>> Disconnects;
	for (const FTextEdge& Edge : SortedDisconnects)
	{
		TSharedPtr<FJsonObject> EntryObj = MakeShared<FJsonObject>();
		EntryObj->SetObjectField(TEXT("from"), MakeEndpointJson(Edge.FromNode, Edge.FromPin, false));
		EntryObj->SetObjectField(TEXT("to"), MakeEndpointJson(Edge.ToNode, Edge.ToPin, false));
		Disconnects.Add(MakeShared<FJsonValueObject>(EntryObj));
	}
	OutRequest->SetArrayField(TEXT("disconnect"), Disconnects);

	TArray<FTextPinUpdate> SortedUpdates = Reconciliation.PinUpdates;
	SortedUpdates.Sort([](const FTextPinUpdate& A, const FTextPinUpdate& B)
	{
		const FString KA = CanonicalGuidText(A.NodeGuid) + TEXT("|") + A.PinName;
		const FString KB = CanonicalGuidText(B.NodeGuid) + TEXT("|") + B.PinName;
		return KA < KB;
	});
	TArray<TSharedPtr<FJsonValue>> PinUpdates;
	for (const FTextPinUpdate& Update : SortedUpdates)
	{
		TSharedPtr<FJsonObject> UpdateJson = MakeShared<FJsonObject>();
		UpdateJson->SetStringField(TEXT("node_guid"), CanonicalGuidText(Update.NodeGuid));
		UpdateJson->SetStringField(TEXT("pin"), Update.PinName);
		UpdateJson->SetObjectField(TEXT("default"), Update.Literal.IsValid() ? Update.Literal : MakeShared<FJsonObject>());
		PinUpdates.Add(MakeShared<FJsonValueObject>(UpdateJson));
	}
	OutRequest->SetArrayField(TEXT("pin_updates"), PinUpdates);

	TArray<FTextEdge> SortedConnections = Reconciliation.Connections;
	SortedConnections.Sort([](const FTextEdge& A, const FTextEdge& B) { return EdgeKey(A) < EdgeKey(B); });
	TArray<TSharedPtr<FJsonValue>> Connections;
	for (const FTextEdge& Edge : SortedConnections)
	{
		TSharedPtr<FJsonObject> EntryObj = MakeShared<FJsonObject>();
		EntryObj->SetObjectField(TEXT("from"), MakeEndpointJson(Edge.FromNode, Edge.FromPin, NewNodeGuids.Contains(Edge.FromNode)));
		EntryObj->SetObjectField(TEXT("to"), MakeEndpointJson(Edge.ToNode, Edge.ToPin, NewNodeGuids.Contains(Edge.ToNode)));
		Connections.Add(MakeShared<FJsonValueObject>(EntryObj));
	}
	OutRequest->SetArrayField(TEXT("connections"), Connections);
	OutRequest->SetBoolField(TEXT("compile"), bCompile);
	OutRequest->SetBoolField(TEXT("save"), bSave);
	OutRequest->SetBoolField(TEXT("allow_noop"), true);
	OutRequest->SetBoolField(TEXT("dry_run"), false);

	if (Nodes.Num() > MaxPatchNodes)
	{
		OutError = MakeLimitError(TEXT("nodes"), MaxPatchNodes, Nodes.Num());
		return false;
	}
	if (RemoveGuids.Num() > MaxPatchNodes)
	{
		OutError = MakeLimitError(TEXT("remove_nodes"), MaxPatchNodes, RemoveGuids.Num());
		return false;
	}
	if (PinUpdates.Num() > MaxPatchNodes)
	{
		OutError = MakeLimitError(TEXT("pin_updates"), MaxPatchNodes, PinUpdates.Num());
		return false;
	}
	if (Connections.Num() > MaxPatchEdges)
	{
		OutError = MakeLimitError(TEXT("connections"), MaxPatchEdges, Connections.Num());
		return false;
	}
	if (Disconnects.Num() > MaxPatchEdges)
	{
		OutError = MakeLimitError(TEXT("disconnect"), MaxPatchEdges, Disconnects.Num());
		return false;
	}
	int32 AssetNodeCount = 0;
	if (!CountAssetNodes(Blueprint, AssetNodeCount))
	{
		OutError = MakeLimitError(TEXT("nodes"), FCortexGraphPatchOps::MaxScannedNodes, AssetNodeCount);
		return false;
	}
	const FString RequestJson = FCortexGraphPatchOps::CanonicalJson(OutRequest);
	const FTCHARToUTF8 RequestUtf8(*RequestJson);
	if (RequestUtf8.Length() > MaxPatchRequestBytes)
	{
		OutError = MakeLimitError(TEXT("request_bytes"), MaxPatchRequestBytes, RequestUtf8.Length());
		return false;
	}
	return true;
}

bool IsPreviewCompileUnavailable(UBlueprint* Blueprint, FString& OutMessage)
{
	OutMessage.Reset();
	if (Blueprint->Status != BS_UpToDate && Blueprint->Status != BS_UpToDateWithWarnings)
	{
		OutMessage = FString::Printf(TEXT("preview compile is unavailable while Blueprint status is %s (requires up-to-date or up-to-date-with-warnings)"),
			*UEnum::GetValueAsString(Blueprint->Status));
		return true;
	}
	FString BlockReason;
	if (FCortexAssetMutationGuard::IsBlocked(Blueprint, BlockReason))
	{
		OutMessage = FString::Printf(TEXT("preview compile is unavailable because the asset is blocked: %s"), *BlockReason);
		return true;
	}
	if (GEditor && (GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress()))
	{
		OutMessage = TEXT("preview compile is unavailable while a play or simulate session is active");
		return true;
	}
	return false;
}

struct FRoundTripState
{
	bool bRan = false;
	bool bPassed = false;
	int32 ActualNodeCount = 0;
	int32 ActualEdgeCount = 0;
	int32 ExplicitDefaultsMatched = 0;
	int32 ExplicitDefaultsExpected = 0;
	FString FailureMessage;
};

bool VerifyRoundTripAfterApply(
	UBlueprint* Blueprint,
	const FCortexGraphPatchLocators& Locators,
	const FCortexGraphTextDocument& Desired,
	FRoundTripState& State,
	FString& OutFailure)
{
	OutFailure.Reset();
	State.bRan = true;
	State.bPassed = false;
	State.ExplicitDefaultsMatched = 0;
	State.ExplicitDefaultsExpected = 0;
	for (const auto& Pair : Desired.Nodes)
	{
		State.ExplicitDefaultsExpected += Pair.Value.Defaults.Num();
	}
	FLiveSnapshot Fresh;
	FCortexCommandResult SnapshotError;
	if (!BuildLiveSnapshotForGraph(Blueprint, Locators.GraphGuid, FString(), Locators.SubgraphPath, Fresh, SnapshotError))
	{
		OutFailure = FString::Printf(TEXT("round-trip re-export failed: %s"), *SnapshotError.ErrorMessage);
		State.FailureMessage = OutFailure;
		return false;
	}
	State.ActualNodeCount = Fresh.Doc.Nodes.Num();
	State.ActualEdgeCount = Fresh.Doc.Edges.Num();

	TArray<FString> Failures;
	TSet<FGuid> DesiredGuids;
	Desired.Nodes.GetKeys(DesiredGuids);
	TSet<FGuid> FreshGuids;
	Fresh.Doc.Nodes.GetKeys(FreshGuids);
	TArray<FGuid> DesiredSorted = DesiredGuids.Array();
	DesiredSorted.Sort([](const FGuid& A, const FGuid& B) { return CanonicalGuidText(A) < CanonicalGuidText(B); });
	for (const FGuid& Guid : DesiredSorted)
	{
		const FCortexGraphTextNode* DesiredNode = Desired.Nodes.Find(Guid);
		const FCortexGraphTextNode* FreshNode = Fresh.Doc.Nodes.Find(Guid);
		if (!FreshNode)
		{
			Failures.Add(FString::Printf(TEXT("missing node %s after apply"), *CanonicalGuidText(Guid)));
			continue;
		}
		if (!DesiredNode) continue;
		if (DesiredNode->bOpaque != FreshNode->bOpaque
			|| DesiredNode->Family != FreshNode->Family
			|| (!DesiredNode->bOpaque && !ObjectJsonEqual(DesiredNode->Params, FreshNode->Params)))
		{
			Failures.Add(FString::Printf(TEXT("node %s mismatch: desired %s %s, exported %s %s"),
				*CanonicalGuidText(Guid),
				DesiredNode->bOpaque ? TEXT("opaque") : TEXT("node"), *DesiredNode->Family,
				FreshNode->bOpaque ? TEXT("opaque") : TEXT("node"), *FreshNode->Family));
			continue;
		}
		for (const FCortexGraphTextDefault& DesiredDefault : DesiredNode->Defaults)
		{
			TSharedPtr<FJsonObject> FreshLiteral;
			if (!TryFindDefaultLiteral(*FreshNode, DesiredDefault.PinName, FreshLiteral))
			{
				Failures.Add(FString::Printf(TEXT("node %s pin '%s' explicit default missing after apply"),
					*CanonicalGuidText(Guid), *DesiredDefault.PinName));
				continue;
			}
			if (!ObjectJsonEqual(DesiredDefault.Literal, FreshLiteral))
			{
				Failures.Add(FString::Printf(TEXT("node %s pin '%s' default mismatch: desired %s, exported %s"),
					*CanonicalGuidText(Guid), *DesiredDefault.PinName,
					*CanonicalObjectJson(DesiredDefault.Literal), *CanonicalObjectJson(FreshLiteral)));
				continue;
			}
			++State.ExplicitDefaultsMatched;
		}
	}
	TArray<FGuid> FreshSorted = FreshGuids.Array();
	FreshSorted.Sort([](const FGuid& A, const FGuid& B) { return CanonicalGuidText(A) < CanonicalGuidText(B); });
	for (const FGuid& Guid : FreshSorted)
	{
		if (!DesiredGuids.Contains(Guid))
		{
			Failures.Add(FString::Printf(TEXT("unexpected node %s after apply"), *CanonicalGuidText(Guid)));
		}
	}

	TSet<FString> DesiredEdgeKeys;
	for (const FCortexGraphTextEdge& Edge : Desired.Edges)
	{
		DesiredEdgeKeys.Add(EdgeKey(Edge));
	}
	TSet<FString> FreshEdgeKeys;
	for (const FCortexGraphTextEdge& Edge : Fresh.Doc.Edges)
	{
		const FString Key = EdgeKey(Edge);
		FreshEdgeKeys.Add(Key);
		if (!DesiredEdgeKeys.Contains(Key))
		{
			Failures.Add(FString::Printf(TEXT("unexpected edge %s:%s -> %s:%s after apply"),
				*CanonicalGuidText(Edge.FromNode), *Edge.FromPin, *CanonicalGuidText(Edge.ToNode), *Edge.ToPin));
		}
	}
	for (const FCortexGraphTextEdge& Edge : Desired.Edges)
	{
		const FString Key = EdgeKey(Edge);
		if (!FreshEdgeKeys.Contains(Key))
		{
			Failures.Add(FString::Printf(TEXT("missing edge %s:%s -> %s:%s after apply"),
				*CanonicalGuidText(Edge.FromNode), *Edge.FromPin, *CanonicalGuidText(Edge.ToNode), *Edge.ToPin));
		}
	}

	FCortexGraphTextDocument ParsedFresh;
	FCortexCommandResult ParseError;
	if (!FCortexGraphTextFormat::Parse(Fresh.Text, ParsedFresh, ParseError))
	{
		Failures.Add(FString::Printf(TEXT("fresh export does not parse: %s"), *ParseError.ErrorMessage));
	}
	else if (FCortexGraphTextFormat::SerializeCanonical(ParsedFresh) != Fresh.Text)
	{
		Failures.Add(TEXT("fresh export is not canonical: canonical serialization differs from exported text"));
	}
	else
	{
		FReconciliation FreshDiff;
		FCortexCommandResult FreshDiffError;
		TArray<FCortexGraphTreeEntry> Tree;
		FCortexGraphTree::Collect(Blueprint, Tree);
		const FCortexGraphTreeEntry* FreshEntry = nullptr;
		for (const FCortexGraphTreeEntry& Candidate : Tree)
		{
			if (Candidate.Graph && Candidate.Graph->GraphGuid == Locators.GraphGuid
				&& (Locators.SubgraphPath.IsEmpty() || Candidate.SubgraphPath == Locators.SubgraphPath || Candidate.Path == Locators.SubgraphPath))
			{
				FreshEntry = &Candidate;
				break;
			}
		}
		if (!FreshEntry)
		{
			Failures.Add(TEXT("fresh export graph entry could not be resolved for empty-diff proof"));
		}
		else
		{
			FProbeScope FreshScope = CreateProbeScope(Blueprint, *FreshEntry);
			if (!ComputeReconciliation(Blueprint, *FreshEntry, Fresh, ParsedFresh, FreshScope, FreshDiff, FreshDiffError))
			{
				Failures.Add(FString::Printf(TEXT("fresh export reconciliation failed: %s"), *FreshDiffError.ErrorMessage));
			}
			else if (FreshDiff.Refusals.Num() > 0 || HasDiff(FreshDiff))
			{
				Failures.Add(TEXT("fresh export is not an unchanged re-application of the live graph"));
			}
		}
	}

	if (Failures.Num() > 0)
	{
		TArray<FString> Bounded = Failures;
		if (Bounded.Num() > 16)
		{
			Bounded.SetNum(16);
		}
		OutFailure = FString::Join(Bounded, TEXT("\n"));
		State.FailureMessage = OutFailure;
		return false;
	}
	State.bPassed = true;
	return true;
}

TSharedPtr<FJsonObject> MakeCheckJson(
	const TSharedPtr<FJsonValue>& Expected,
	const TSharedPtr<FJsonValue>& Actual)
{
	TSharedPtr<FJsonObject> Check = MakeShared<FJsonObject>();
	Check->SetField(TEXT("expected"), Expected);
	Check->SetField(TEXT("actual"), Actual);
	bool bPass = false;
	if (Expected.IsValid() && Actual.IsValid() && Expected->Type == Actual->Type)
	{
		switch (Expected->Type)
		{
		case EJson::Boolean:
			bPass = Expected->AsBool() == Actual->AsBool();
			break;
		case EJson::Number:
			bPass = Expected->AsNumber() == Actual->AsNumber();
			break;
		case EJson::String:
			bPass = Expected->AsString() == Actual->AsString();
			break;
		case EJson::Null:
			bPass = true;
			break;
		default:
			break;
		}
	}
	Check->SetBoolField(TEXT("pass"), bPass);
	return Check;
}

TSharedPtr<FJsonObject> MakeBoolCheck(const bool bValue)
{
	return MakeCheckJson(MakeShared<FJsonValueBoolean>(true), MakeShared<FJsonValueBoolean>(bValue));
}

TSharedPtr<FJsonObject> MakeIntCheck(const int32 Expected, const int32 Actual)
{
	return MakeCheckJson(MakeShared<FJsonValueNumber>(Expected), MakeShared<FJsonValueNumber>(Actual));
}

TSharedPtr<FJsonObject> MakeStringCheck(const FString& Expected, const FString& Actual)
{
	return MakeCheckJson(MakeShared<FJsonValueString>(Expected), MakeShared<FJsonValueString>(Actual));
}

TSharedPtr<FJsonObject> MakeVerificationUnavailable(const TArray<FString>& Skipped, const FString& Message, const bool bPreflight)
{
	TSharedPtr<FJsonObject> Verification = MakeShared<FJsonObject>();
	Verification->SetField(TEXT("verified"), MakeShared<FJsonValueNull>());
	TSharedPtr<FJsonObject> Checks = MakeShared<FJsonObject>();
	if (bPreflight)
	{
		Checks->SetObjectField(TEXT("preflight"), MakeStringCheck(TEXT("accepted"), TEXT("accepted")));
	}
	if (Checks->Values.Num() > 0)
	{
		Verification->SetObjectField(TEXT("checks"), Checks);
	}
	TArray<TSharedPtr<FJsonValue>> SkippedArray;
	for (const FString& Item : Skipped)
	{
		SkippedArray.Add(MakeShared<FJsonValueString>(Item));
	}
	Verification->SetArrayField(TEXT("skipped"), SkippedArray);
	if (!Message.IsEmpty())
	{
		Verification->SetStringField(TEXT("message"), Message);
	}
	return Verification;
}

TSharedPtr<FJsonObject> MakeVerificationNoChange()
{
	TSharedPtr<FJsonObject> Verification = MakeShared<FJsonObject>();
	Verification->SetBoolField(TEXT("verified"), true);
	TSharedPtr<FJsonObject> Checks = MakeShared<FJsonObject>();
	Checks->SetObjectField(TEXT("no_change"), MakeBoolCheck(true));
	Verification->SetObjectField(TEXT("checks"), Checks);
	return Verification;
}

TSharedPtr<FJsonObject> MakeVerificationOutcomeFull(
	const bool bDryRun,
	const bool bCompile,
	const bool bPreviewCompile,
	const FCortexGraphPatchOutcome& Outcome,
	const FCortexGraphTextDocument& DesiredDoc,
	const FLiveSnapshot& Before,
	const FRoundTripState& RoundTrip,
	const bool bOutcomeSucceeded,
	const FString& OverrideErrorCode,
	const FString& OverrideMessage,
	const bool bIncludeErrorCode = true)
{
	TSharedPtr<FJsonObject> Verification = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> Checks = MakeShared<FJsonObject>();
	const int32 DesiredNodeCount = DesiredDoc.Nodes.Num();
	const int32 DesiredEdgeCount = DesiredDoc.Edges.Num();
	int32 DesiredExplicitDefaults = 0;
	for (const auto& Pair : DesiredDoc.Nodes)
	{
		DesiredExplicitDefaults += Pair.Value.Defaults.Num();
	}
	const int32 ActualNodes = RoundTrip.bRan ? RoundTrip.ActualNodeCount : Before.NodeCount + Before.OpaqueCount;
	const int32 ActualEdges = RoundTrip.bRan ? RoundTrip.ActualEdgeCount : Before.EdgeCount;
	const int32 ActualDefaults = RoundTrip.bRan ? RoundTrip.ExplicitDefaultsMatched : 0;
	Checks->SetObjectField(TEXT("node_count"), MakeIntCheck(DesiredNodeCount, ActualNodes));
	Checks->SetObjectField(TEXT("edge_count"), MakeIntCheck(DesiredEdgeCount, ActualEdges));
	Checks->SetObjectField(TEXT("explicit_default_count"), MakeIntCheck(DesiredExplicitDefaults, ActualDefaults));
	Checks->SetObjectField(TEXT("roundtrip"), MakeBoolCheck(RoundTrip.bPassed));
	Checks->SetObjectField(TEXT("readback"), MakeStringCheck(TEXT("matched"), Outcome.ReadbackStatus));
	if (bCompile)
	{
		Checks->SetObjectField(TEXT("compile"), MakeStringCheck(TEXT("compiled"), Outcome.CompileStatus));
	}
	if (bPreviewCompile)
	{
		Checks->SetObjectField(TEXT("restored"), MakeStringCheck(TEXT("restored"), Outcome.RollbackStatus));
	}
	bool bAllPass = true;
	for (const auto& Pair : Checks->Values)
	{
		const TSharedPtr<FJsonObject> Check = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
		if (!Check.IsValid() || !Check->GetBoolField(TEXT("pass")))
		{
			bAllPass = false;
			break;
		}
	}
	bool bVerified = bAllPass && bOutcomeSucceeded && OverrideErrorCode.IsEmpty();
	Verification->SetBoolField(TEXT("verified"), bVerified);
	Verification->SetObjectField(TEXT("checks"), Checks);
	if (!bVerified)
	{
		if (bIncludeErrorCode)
		{
			const FString ErrorCode = !OverrideErrorCode.IsEmpty()
				? OverrideErrorCode
				: ((Outcome.CompileStatus == TEXT("failed")) ? FString(TEXT("COMPILE_FAILED")) : FString(TEXT("VERIFICATION_FAILED")));
			Verification->SetStringField(TEXT("error_code"), ErrorCode);
		}
		FString Message = OverrideMessage;
		if (Message.IsEmpty())
		{
			if (!Outcome.Diagnostics.IsEmpty())
			{
				Message = Outcome.Diagnostics[0];
			}
			else if (RoundTrip.FailureMessage.Len() > 0)
			{
				Message = RoundTrip.FailureMessage;
			}
			else
			{
				Message = TEXT("Graph text verification did not pass");
			}
		}
		Verification->SetStringField(TEXT("message"), Message);
	}
	return Verification;
}

TSharedPtr<FJsonObject> BuildApplyResponseJson(
	UBlueprint* Blueprint,
	const FCortexGraphTreeEntry& Entry,
	const bool bDryRun,
	const bool bCompile,
	const bool bPreviewCompile,
	const bool bChanged,
	const FCortexGraphPatchOutcome& Outcome,
	const FString& RevisionBefore,
	const FString& RevisionAfter,
	const TSharedPtr<FJsonObject>& FingerprintBefore,
	const TSharedPtr<FJsonObject>& FingerprintAfter,
	const bool bDirtyBefore,
	const bool bDirtyAfter,
	const FReconciliation& Reconciliation,
	const TSharedPtr<FJsonObject>& Verification,
	const TArray<FString>& Diagnostics)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Data->SetStringField(TEXT("graph_guid"), CanonicalGuidText(Entry.Graph ? Entry.Graph->GraphGuid : Outcome.Locators.GraphGuid));
	Data->SetStringField(TEXT("graph_path"), Entry.Path);
	Data->SetBoolField(TEXT("dry_run"), bDryRun);
	Data->SetBoolField(TEXT("preview_compile"), bPreviewCompile);
	Data->SetBoolField(TEXT("changed"), bChanged);
	Data->SetStringField(TEXT("apply_status"), Outcome.ApplyStatus);
	Data->SetStringField(TEXT("compile_status"), Outcome.CompileStatus);
	Data->SetStringField(TEXT("readback_status"), Outcome.ReadbackStatus);
	Data->SetStringField(TEXT("rollback_status"), Outcome.RollbackStatus);
	Data->SetStringField(TEXT("save_status"), Outcome.SaveStatus);
	Data->SetStringField(TEXT("post_save_status"), Outcome.PostSaveStatus);
	Data->SetNumberField(TEXT("target_compile_count"), Outcome.TargetCompileCount);
	Data->SetNumberField(TEXT("recovery_compile_count"), Outcome.RecoveryCompileCount);
	Data->SetBoolField(TEXT("saved"), Outcome.bSaved);
	Data->SetBoolField(TEXT("blocked"), Outcome.bBlocked);
	Data->SetStringField(TEXT("revision_before"), RevisionBefore);
	Data->SetStringField(TEXT("revision_after"), RevisionAfter);
	if (FingerprintBefore.IsValid())
	{
		Data->SetObjectField(TEXT("fingerprint_before"), FingerprintBefore);
	}
	if (FingerprintAfter.IsValid())
	{
		Data->SetObjectField(TEXT("fingerprint_after"), FingerprintAfter);
	}
	Data->SetBoolField(TEXT("dirty_before"), bDirtyBefore);
	Data->SetBoolField(TEXT("dirty_after"), bDirtyAfter);
	Data->SetObjectField(TEXT("diff_counts"), MakeDiffCountsJson(Reconciliation));
	if (bDryRun)
	{
		Data->SetObjectField(TEXT("diff"), MakeDiffJson(Reconciliation));
	}
	if (Verification.IsValid())
	{
		Data->SetObjectField(TEXT("verification"), Verification);
	}
	TArray<FString> TrimmedDiagnostics = Diagnostics;
	FCortexGraphPatchOps::TrimDiagnostics(TrimmedDiagnostics);
	TArray<TSharedPtr<FJsonValue>> DiagnosticValues;
	for (const FString& Diagnostic : TrimmedDiagnostics)
	{
		DiagnosticValues.Add(MakeShared<FJsonValueString>(Diagnostic));
	}
	Data->SetArrayField(TEXT("diagnostics"), DiagnosticValues);
	return Data;
}

FCortexCommandResult WithCompactTextOutcome(
	const FCortexCommandResult& Error,
	const TSharedPtr<FJsonObject>& OutcomeJson)
{
	FCortexCommandResult Result = Error;
	Result.ErrorDetails = OutcomeJson;
	if (OutcomeJson.IsValid() && Error.ErrorDetails.IsValid())
	{
		OutcomeJson->SetObjectField(TEXT("error_details"), Error.ErrorDetails);
	}
	return Result;
}

bool ReadAssetPath(
	const TSharedPtr<FJsonObject>& Params,
	FString& OutAssetPath,
	FCortexCommandResult& OutError)
{
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), OutAssetPath) || OutAssetPath.IsEmpty())
	{
		OutError = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("missing_field"),
			TEXT("Missing required param: asset_path"));
		return false;
	}
	return true;
}

TArray<FString> SnapshotDiagnostics(const FCortexCommandResult& Error)
{
	TArray<FString> Lines;
	Lines.Add(Error.ErrorMessage.IsEmpty() ? Error.ErrorCode : FString::Printf(TEXT("%s: %s"), *Error.ErrorCode, *Error.ErrorMessage));
	return Lines;
}

FCortexGraphPatchOutcome MakeEmptyOutcome(
	const TSharedPtr<FJsonObject>& Fingerprint,
	const bool bDirty,
	const FString& ApplyStatus)
{
	FCortexGraphPatchOutcome Outcome;
	Outcome.FingerprintBefore = Fingerprint;
	Outcome.FingerprintAfter = Fingerprint;
	Outcome.bDirtyBefore = bDirty;
	Outcome.bDirtyAfter = bDirty;
	Outcome.ApplyStatus = ApplyStatus;
	return Outcome;
}
}

using namespace CortexGraphTextOpsInternal;

FCortexCommandResult FCortexGraphTextOps::ExportText(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	const TSet<FString> Allowed = {
		TEXT("asset_path"), TEXT("graph_name"), TEXT("graph_guid"), TEXT("graph_path"), TEXT("subgraph_path"), TEXT("out_path")
	};
	if (!FCortexGraphPatchOps::HasOnlyFields(Params, Allowed, Error, TEXT("graph.export_text")))
	{
		return AttachSingleRefusal(Error, TEXT("invalid_field"), Error.ErrorMessage);
	}
	FString AssetPath;
	if (!ReadAssetPath(Params, AssetPath, Error)) return Error;
	if (!ValidateSelectorTypes(Params, Error)) return Error;
	FCortexResolvedFilePath OutPath;
	bool bHasOutPath = false;
	if (!ResolveOutPath(Params, true, OutPath, bHasOutPath, Error)) return Error;

	UBlueprint* Blueprint = LoadReadyBlueprint(AssetPath, Error);
	if (!Blueprint) return AttachSingleRefusal(Error, TEXT("unready_blueprint"), Error.ErrorMessage);
	FCortexGraphTreeEntry Entry;
	if (!ResolveCommandTarget(Blueprint, Params, Entry, Error)) return Error;

	FLiveSnapshot Snapshot;
	if (!BuildLiveSnapshot(Blueprint, Entry, Snapshot, Error)) return Error;

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Data->SetStringField(TEXT("graph_guid"), CanonicalGuidText(Entry.Graph->GraphGuid));
	Data->SetStringField(TEXT("graph_path"), Entry.Path);
	Data->SetStringField(TEXT("graph_kind"), Entry.Kind);
	Data->SetBoolField(TEXT("mutable"), IsTargetMutable(Entry));
	TSharedPtr<FJsonObject> Counts = MakeShared<FJsonObject>();
	Counts->SetNumberField(TEXT("nodes"), Snapshot.NodeCount);
	Counts->SetNumberField(TEXT("opaque"), Snapshot.OpaqueCount);
	Counts->SetNumberField(TEXT("defaults"), Snapshot.DefaultCount);
	Counts->SetNumberField(TEXT("native_defaults"), Snapshot.NativeDefaultCount);
	Counts->SetNumberField(TEXT("edges"), Snapshot.EdgeCount);
	Data->SetObjectField(TEXT("counts"), Counts);
	Data->SetStringField(TEXT("revision"), Snapshot.Revision);
	Data->SetObjectField(TEXT("fingerprint"), Snapshot.Fingerprint);

	if (bHasOutPath)
	{
		const FCortexJsonFileWriteResult WriteResult = FCortexSafeFileContract::WriteTextReportAtomic(
			OutPath, Snapshot.Text, TEXT("graph text file"));
		if (!WriteResult.bWritten)
		{
			return FCortexCommandRouter::Error(
				WriteResult.ErrorCode.IsEmpty() ? CortexErrorCodes::SaveFailed : WriteResult.ErrorCode,
				WriteResult.ErrorMessage);
		}
		Data->SetStringField(TEXT("out_path"), OutPath.AbsolutePath);
		Data->SetNumberField(TEXT("bytes"), static_cast<double>(WriteResult.BytesWritten));
	}
	else
	{
		Data->SetStringField(TEXT("text"), Snapshot.Text);
	}
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexGraphTextOps::DiffText(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	const TSet<FString> Allowed = {
		TEXT("asset_path"), TEXT("graph_name"), TEXT("graph_guid"), TEXT("graph_path"), TEXT("subgraph_path"),
		TEXT("text"), TEXT("text_path"), TEXT("expected_revision"), TEXT("out_path")
	};
	if (!FCortexGraphPatchOps::HasOnlyFields(Params, Allowed, Error, TEXT("graph.diff_text")))
	{
		return AttachSingleRefusal(Error, TEXT("invalid_field"), Error.ErrorMessage);
	}
	FString AssetPath;
	if (!ReadAssetPath(Params, AssetPath, Error)) return Error;
	if (!ValidateSelectorTypes(Params, Error)) return Error;
	FCortexResolvedFilePath OutPath;
	bool bHasOutPath = false;
	if (!ResolveOutPath(Params, true, OutPath, bHasOutPath, Error)) return Error;
	FString Text;
	if (!ReadTextInput(Params, Text, Error)) return Error;
	FString ExpectedRevision;
	bool bHasExpectedRevision = false;
	if (!ReadOptionalString(Params, TEXT("expected_revision"), ExpectedRevision, bHasExpectedRevision, Error)) return Error;

	UBlueprint* Blueprint = LoadReadyBlueprint(AssetPath, Error);
	if (!Blueprint) return Error;
	FCortexGraphTextDocument Parsed;
	if (!FCortexGraphTextFormat::Parse(Text, Parsed, Error))
	{
		return AttachSingleRefusal(Error, TEXT("syntax"), Error.ErrorMessage);
	}
	if (Parsed.AssetPath != Blueprint->GetPathName())
	{
		Error = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("header_mismatch"),
			FString::Printf(TEXT("text asset header '%s' does not match Blueprint '%s'"),
				*Parsed.AssetPath, *Blueprint->GetPathName()));
		return AttachSingleRefusal(Error, TEXT("header_mismatch"), Error.ErrorMessage);
	}
	FCortexGraphTreeEntry Entry;
	if (!ResolveHeaderTarget(Blueprint, Parsed, Params, Entry, Error))
	{
		return AttachSingleRefusal(Error, TEXT("header_mismatch"), Error.ErrorMessage);
	}
	FLiveSnapshot Live;
	if (!BuildLiveSnapshot(Blueprint, Entry, Live, Error)) return Error;
	FProbeScope Scope = CreateProbeScope(Blueprint, Entry);
	FReconciliation Reconciliation;
	if (!ComputeReconciliation(Blueprint, Entry, Live, Parsed, Scope, Reconciliation, Error))
	{
		return Error;
	}
	const bool bCanonicalInput = Text == FCortexGraphTextFormat::SerializeCanonical(Parsed);
	const bool bMutable = IsTargetMutable(Entry);

	// Diff reports the same per-request limits apply enforces, so a document cannot claim
	// applicable and then fail apply with LIMIT_EXCEEDED before mutation.
	{
		TSharedPtr<FJsonObject> LimitRequest;
		FCortexCommandResult LimitError;
		if (!BuildPatchRequest(Blueprint, Entry, Live, Parsed, Reconciliation, false, false, LimitRequest, LimitError))
		{
			if (LimitError.ErrorCode != CortexErrorCodes::LimitExceeded)
			{
				return LimitError;
			}
			AddRefusal(Reconciliation.Refusals, TEXT("limit"), LimitError.ErrorMessage, LimitError.ErrorDetails);
		}
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Data->SetStringField(TEXT("graph_guid"), CanonicalGuidText(Entry.Graph->GraphGuid));
	Data->SetStringField(TEXT("graph_path"), Entry.Path);
	Data->SetBoolField(TEXT("mutable"), bMutable);
	Data->SetStringField(TEXT("revision"), Live.Revision);
	Data->SetObjectField(TEXT("fingerprint"), Live.Fingerprint);
	if (bHasExpectedRevision)
	{
		Data->SetBoolField(TEXT("base_matches"), ExpectedRevision == Live.Revision);
	}
	Data->SetBoolField(TEXT("canonical"), bCanonicalInput);
	Data->SetBoolField(TEXT("applicable"), Reconciliation.Refusals.Num() == 0 && bMutable);
	Data->SetObjectField(TEXT("diff"), MakeDiffJson(Reconciliation));
	Data->SetObjectField(TEXT("counts"), MakeDiffCountsJson(Reconciliation));
	Data->SetArrayField(TEXT("refusals"), RefusalsToJson(Reconciliation.Refusals));

	if (bHasOutPath)
	{
		// The file is the complete JSON diff report; the inline reply is only the bounded summary
		// so an oversized diff is not refused again after the caller follows the out_path remedy.
		Data->SetNumberField(TEXT("refusal_count"), Reconciliation.Refusals.Num());
		const FCortexJsonFileWriteResult WriteResult = FCortexSafeFileContract::WriteJsonReportAtomic(OutPath, Data.ToSharedRef());
		if (!WriteResult.bWritten)
		{
			return FCortexCommandRouter::Error(
				WriteResult.ErrorCode.IsEmpty() ? CortexErrorCodes::SaveFailed : WriteResult.ErrorCode,
				WriteResult.ErrorMessage);
		}
		Data->RemoveField(TEXT("diff"));
		Data->RemoveField(TEXT("refusals"));
		Data->SetStringField(TEXT("out_path"), OutPath.AbsolutePath);
		Data->SetNumberField(TEXT("bytes"), static_cast<double>(WriteResult.BytesWritten));
	}
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexGraphTextOps::ApplyText(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	const TSet<FString> Allowed = {
		TEXT("asset_path"), TEXT("graph_name"), TEXT("graph_guid"), TEXT("graph_path"), TEXT("subgraph_path"),
		TEXT("text"), TEXT("text_path"), TEXT("expected_revision"), TEXT("dry_run"), TEXT("compile"), TEXT("save")
	};
	if (!FCortexGraphPatchOps::HasOnlyFields(Params, Allowed, Error, TEXT("graph.apply_text")))
	{
		return AttachSingleRefusal(Error, TEXT("invalid_field"), Error.ErrorMessage);
	}
	FString AssetPath;
	if (!ReadAssetPath(Params, AssetPath, Error)) return Error;
	if (!ValidateSelectorTypes(Params, Error)) return Error;
	FString Text;
	if (!ReadTextInput(Params, Text, Error)) return Error;
	FString ExpectedRevision;
	if (!Params->TryGetStringField(TEXT("expected_revision"), ExpectedRevision) || ExpectedRevision.IsEmpty())
	{
		Error = MakeReasonError(CortexErrorCodes::StalePrecondition, TEXT("missing_expected_revision"),
			TEXT("expected_revision is required for graph.apply_text"));
		return AttachSingleRefusal(Error, TEXT("missing_expected_revision"), Error.ErrorMessage);
	}
	bool bDryRun = true;
	if (!ReadOptionalBool(Params, TEXT("dry_run"), true, bDryRun, Error)) return Error;
	bool bCompile = true;
	if (!ReadOptionalBool(Params, TEXT("compile"), true, bCompile, Error)) return Error;
	bool bSave = false;
	if (!ReadOptionalBool(Params, TEXT("save"), false, bSave, Error)) return Error;
	if (bSave && bDryRun)
	{
		Error = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("invalid_request"), TEXT("save=true requires dry_run=false"));
		return AttachSingleRefusal(Error, TEXT("invalid_request"), Error.ErrorMessage);
	}
	if (bSave && !bCompile)
	{
		Error = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("invalid_request"), TEXT("save=true requires compile=true"));
		return AttachSingleRefusal(Error, TEXT("invalid_request"), Error.ErrorMessage);
	}

	UBlueprint* Blueprint = LoadReadyBlueprint(AssetPath, Error);
	if (!Blueprint) return Error;
	FCortexGraphTextDocument Parsed;
	if (!FCortexGraphTextFormat::Parse(Text, Parsed, Error))
	{
		return AttachSingleRefusal(Error, TEXT("syntax"), Error.ErrorMessage);
	}
	if (Parsed.AssetPath != Blueprint->GetPathName())
	{
		Error = MakeReasonError(CortexErrorCodes::InvalidField, TEXT("header_mismatch"),
			FString::Printf(TEXT("text asset header '%s' does not match Blueprint '%s'"),
				*Parsed.AssetPath, *Blueprint->GetPathName()));
		return AttachSingleRefusal(Error, TEXT("header_mismatch"), Error.ErrorMessage);
	}
	FCortexGraphTreeEntry Entry;
	if (!ResolveHeaderTarget(Blueprint, Parsed, Params, Entry, Error))
	{
		return AttachSingleRefusal(Error, TEXT("header_mismatch"), Error.ErrorMessage);
	}
	const bool bMutable = IsTargetMutable(Entry);
	if (!bMutable)
	{
		Error = MakeReasonError(CortexErrorCodes::InvalidOperation, TEXT("read_only_graph"),
			TEXT("Target graph is read-only; graph.apply_text only writes mutable user or composite graphs"));
		return AttachSingleRefusal(Error, TEXT("read_only_graph"), Error.ErrorMessage);
	}

	FLiveSnapshot Live;
	if (!BuildLiveSnapshot(Blueprint, Entry, Live, Error)) return Error;
	if (ExpectedRevision != Live.Revision)
	{
		Error = MakeReasonError(CortexErrorCodes::StalePrecondition, TEXT("stale_revision"),
			TEXT("expected_revision does not match the current graph state; re-export the graph and retry"));
		if (Error.ErrorDetails.IsValid())
		{
			Error.ErrorDetails->SetStringField(TEXT("current_revision"), Live.Revision);
			Error.ErrorDetails->SetStringField(TEXT("expected_revision"), ExpectedRevision);
		}
		return AttachSingleRefusal(Error, TEXT("stale_revision"), Error.ErrorMessage);
	}

	FProbeScope Scope = CreateProbeScope(Blueprint, Entry);
	FReconciliation Reconciliation;
	if (!ComputeReconciliation(Blueprint, Entry, Live, Parsed, Scope, Reconciliation, Error))
	{
		return Error;
	}
	if (Reconciliation.Refusals.Num() > 0)
	{
		return MakeRefusalError(CortexErrorCodes::InvalidOperation, Reconciliation.Refusals);
	}

	FRoundTripState RoundTrip;
	auto AdditionalReadback = [&Desired = Reconciliation.NormalizedDoc, &RoundTrip](UBlueprint* InBlueprint, const FCortexGraphPatchLocators& Locators, FString& OutFailure) -> bool
	{
		return VerifyRoundTripAfterApply(InBlueprint, Locators, Desired, RoundTrip, OutFailure);
	};

	FCortexGraphPatchOutcome Outcome = MakeEmptyOutcome(Live.Fingerprint, Blueprint->GetOutermost()->IsDirty(), TEXT("not_requested"));
	const TSharedPtr<FJsonObject> DiffCounts = MakeDiffCountsJson(Reconciliation);
	const bool bPreflightOnly = bDryRun && !bCompile;
	const bool bPreviewCompile = bDryRun && bCompile;

	if (!HasDiff(Reconciliation))
	{
		Outcome.ApplyStatus = TEXT("unchanged");
		const TSharedPtr<FJsonObject> Verification = MakeVerificationNoChange();
		const TSharedPtr<FJsonObject> Data = BuildApplyResponseJson(
			Blueprint, Entry, bDryRun, bCompile, bPreviewCompile, false, Outcome,
			Live.Revision, Live.Revision, Live.Fingerprint, Live.Fingerprint,
			Live.Fingerprint->GetBoolField(TEXT("is_dirty")), Live.Fingerprint->GetBoolField(TEXT("is_dirty")),
			Reconciliation, Verification, TArray<FString>());
		return FCortexCommandRouter::Success(Data);
	}

	if (bPreflightOnly)
	{
		TSharedPtr<FJsonObject> PatchRequest;
		if (!BuildPatchRequest(Blueprint, Entry, Live, Parsed, Reconciliation, bCompile, bSave, PatchRequest, Error))
		{
			return Error;
		}
		FCortexGraphPatchInternalOptions Options;
		Options.bAllowExplicitNodeGuids = true;
		Options.bAllowNodeRemoval = true;
		Options.TransactionLabel = TEXT("Cortex: Apply Graph Text");
		FCortexGraphPreparedPatch Prepared;
		FCortexCommandResult PreflightError;
		if (!FCortexGraphPatchOps::Preflight(Blueprint, PatchRequest, Options, Prepared, PreflightError))
		{
			Outcome.Diagnostics = SnapshotDiagnostics(PreflightError);
			TSharedPtr<FJsonObject> Verification = MakeVerificationUnavailable(
				{ TEXT("compile"), TEXT("readback"), TEXT("roundtrip") }, PreflightError.ErrorMessage, true);
			TSharedPtr<FJsonObject> Checks = Verification->GetObjectField(TEXT("checks"));
			Checks->SetObjectField(TEXT("preflight"), MakeStringCheck(TEXT("accepted"), TEXT("refused")));
			const TSharedPtr<FJsonObject> OutcomeJson = BuildApplyResponseJson(
				Blueprint, Entry, true, bCompile, false, true, Outcome,
				Live.Revision, Live.Revision, Live.Fingerprint, Live.Fingerprint,
				Outcome.bDirtyBefore, Outcome.bDirtyAfter, Reconciliation,
				Verification, Outcome.Diagnostics);
			return WithCompactTextOutcome(PreflightError, OutcomeJson);
		}
		TArray<FString> Diagnostics = Prepared.PlannedDiagnostics;
		const TSharedPtr<FJsonObject> Verification = MakeVerificationUnavailable(
			{ TEXT("compile"), TEXT("readback"), TEXT("roundtrip") }, FString(), true);
		Outcome.Diagnostics = Diagnostics;
		const TSharedPtr<FJsonObject> Data = BuildApplyResponseJson(
			Blueprint, Entry, true, bCompile, false, true, Outcome,
			Live.Revision, Live.Revision, Live.Fingerprint, Live.Fingerprint,
			Outcome.bDirtyBefore, Outcome.bDirtyAfter, Reconciliation,
			Verification, Diagnostics);
		return FCortexCommandRouter::Success(Data);
	}

	FString UnavailableMessage;
	if (bPreviewCompile && IsPreviewCompileUnavailable(Blueprint, UnavailableMessage))
	{
		Outcome.CompileStatus = TEXT("unavailable");
		Outcome.Diagnostics = { UnavailableMessage };
		const TSharedPtr<FJsonObject> Verification = MakeVerificationUnavailable(
			{ TEXT("compile"), TEXT("readback"), TEXT("roundtrip") }, UnavailableMessage, false);
		const TSharedPtr<FJsonObject> Data = BuildApplyResponseJson(
			Blueprint, Entry, true, bCompile, true, true, Outcome,
			Live.Revision, Live.Revision, Live.Fingerprint, Live.Fingerprint,
			Outcome.bDirtyBefore, Outcome.bDirtyAfter, Reconciliation,
			Verification, Outcome.Diagnostics);
		return FCortexCommandRouter::Success(Data);
	}

	TSharedPtr<FJsonObject> PatchRequest;
	if (!BuildPatchRequest(Blueprint, Entry, Live, Parsed, Reconciliation, bCompile, bSave, PatchRequest, Error))
	{
		return Error;
	}
	FCortexGraphPatchInternalOptions Options;
	Options.bAllowExplicitNodeGuids = true;
	Options.bAllowNodeRemoval = true;
	Options.bPreviewCompile = bPreviewCompile;
	Options.TransactionLabel = TEXT("Cortex: Apply Graph Text");
	Options.AdditionalReadback = AdditionalReadback;

	FCortexGraphPatchOutcome ExecutedOutcome;
	FCortexCommandResult ExecuteError;
	const bool bExecuted = FCortexGraphPatchOps::Execute(Blueprint, PatchRequest, Options, ExecutedOutcome, ExecuteError);
	Outcome = ExecutedOutcome;
	if (Outcome.FingerprintBefore.IsValid())
	{
		Live.Fingerprint = Outcome.FingerprintBefore;
	}
	Outcome.bChanged = Outcome.bChanged || HasDiff(Reconciliation);

	// Compute the post-operation revision from the current live graph.
	FLiveSnapshot AfterSnapshot;
	FCortexCommandResult AfterError;
	FString RevisionAfter = Live.Revision;
	if (BuildLiveSnapshot(Blueprint, Entry, AfterSnapshot, AfterError))
	{
		RevisionAfter = AfterSnapshot.Revision;
	}
	const TSharedPtr<FJsonObject> FingerprintAfter = Outcome.FingerprintAfter.IsValid() ? Outcome.FingerprintAfter : Live.Fingerprint;

	if (bPreviewCompile && bExecuted && RevisionAfter != Live.Revision)
	{
		TArray<FString> Differing;
		if (Live.Fingerprint.IsValid() && FingerprintAfter.IsValid())
		{
			for (const auto& Pair : Live.Fingerprint->Values)
			{
				const FString Field = CortexEngineCompat::JsonKeyToString(Pair.Key);
				const TSharedPtr<FJsonValue> AfterValue = FingerprintAfter->TryGetField(Field);
				bool bEqual = false;
				if (AfterValue.IsValid() && Pair.Value.IsValid())
				{
					const TSharedPtr<FJsonObject> BeforeObj = MakeShared<FJsonObject>();
					BeforeObj->SetField(Field, Pair.Value);
					const TSharedPtr<FJsonObject> AfterObj = MakeShared<FJsonObject>();
					AfterObj->SetField(Field, AfterValue);
					bEqual = FCortexGraphPatchOps::CanonicalJson(BeforeObj) == FCortexGraphPatchOps::CanonicalJson(AfterObj);
				}
				if (!bEqual)
				{
					Differing.Add(Field);
				}
			}
		}
		const FString DifferingText = Differing.IsEmpty() ? FString(TEXT("unknown fields")) : FString::Join(Differing, TEXT(", "));
		TSharedPtr<FJsonObject> Verification = MakeVerificationOutcomeFull(
			bDryRun, bCompile, bPreviewCompile, Outcome, Reconciliation.NormalizedDoc, Live, RoundTrip,
			true, TEXT("VERIFICATION_FAILED"), FString::Printf(TEXT("Preview compile rollback changed ancillary fingerprint fields: %s"), *DifferingText));
		TSharedPtr<FJsonObject> OutcomeJson = BuildApplyResponseJson(
			Blueprint, Entry, bDryRun, bCompile, bPreviewCompile, true, Outcome,
			Live.Revision, RevisionAfter, Live.Fingerprint, FingerprintAfter,
			Outcome.bDirtyBefore, Outcome.bDirtyAfter, Reconciliation, Verification, Outcome.Diagnostics);
		FCortexCommandResult RevisionError = FCortexCommandRouter::Error(CortexErrorCodes::VerificationFailed,
			FString::Printf(TEXT("Preview compile rollback changed ancillary fingerprint fields: %s"), *DifferingText));
		TSharedPtr<FJsonObject> Cause = MakeShared<FJsonObject>();
		Cause->SetStringField(TEXT("reason"), TEXT("revision_mismatch"));
		TArray<TSharedPtr<FJsonValue>> FieldValues;
		for (const FString& Field : Differing)
		{
			FieldValues.Add(MakeShared<FJsonValueString>(Field));
		}
		Cause->SetArrayField(TEXT("differing_fields"), FieldValues);
		RevisionError.ErrorDetails = Cause;
		return WithCompactTextOutcome(RevisionError, OutcomeJson);
	}

	if (!bExecuted)
	{
		Outcome.Diagnostics = ExecuteError.ErrorMessage.IsEmpty()
			? Outcome.Diagnostics
			: [&]()
			{
				TArray<FString> Lines = Outcome.Diagnostics;
				Lines.Append(SnapshotDiagnostics(ExecuteError));
				return Lines;
			}();
		FString OverrideCode;
		if (ExecuteError.ErrorCode == CortexErrorCodes::CompileFailed)
		{
			OverrideCode = TEXT("COMPILE_FAILED");
		}
		else if (ExecuteError.ErrorCode == CortexErrorCodes::VerificationFailed
			|| Outcome.RollbackStatus == TEXT("unverified")
			|| Outcome.ReadbackStatus == TEXT("mismatched"))
		{
			OverrideCode = TEXT("VERIFICATION_FAILED");
		}
		const bool bIncludeErrorCode = !OverrideCode.IsEmpty();
		const TSharedPtr<FJsonObject> Verification = MakeVerificationOutcomeFull(
			bDryRun, bCompile, bPreviewCompile, Outcome, Reconciliation.NormalizedDoc, Live, RoundTrip,
			false, OverrideCode, ExecuteError.ErrorMessage, bIncludeErrorCode);
		const TSharedPtr<FJsonObject> OutcomeJson = BuildApplyResponseJson(
			Blueprint, Entry, bDryRun, bCompile, bPreviewCompile, Outcome.bChanged, Outcome,
			Live.Revision, RevisionAfter, Live.Fingerprint, FingerprintAfter,
			Outcome.bDirtyBefore, Outcome.bDirtyAfter, Reconciliation, Verification, Outcome.Diagnostics);
		return WithCompactTextOutcome(ExecuteError, OutcomeJson);
	}

	FString VerificationErrorCode;
	FString VerificationMessage;
	const bool bCompileFailed = bCompile && Outcome.CompileStatus == TEXT("failed");
	if (bCompileFailed)
	{
		VerificationErrorCode = TEXT("COMPILE_FAILED");
		VerificationMessage = Outcome.Diagnostics.IsEmpty() ? FString(TEXT("Graph text compile failed")) : Outcome.Diagnostics[0];
	}
	const TSharedPtr<FJsonObject> Verification = MakeVerificationOutcomeFull(
		bDryRun, bCompile, bPreviewCompile, Outcome, Reconciliation.NormalizedDoc, Live, RoundTrip,
		true, VerificationErrorCode, VerificationMessage);
	TArray<FString> Diagnostics = Outcome.Diagnostics;
	const TSharedPtr<FJsonObject> Data = BuildApplyResponseJson(
		Blueprint, Entry, bDryRun, bCompile, bPreviewCompile, Outcome.bChanged, Outcome,
		Live.Revision, RevisionAfter, Live.Fingerprint, FingerprintAfter,
		Outcome.bDirtyBefore, Outcome.bDirtyAfter, Reconciliation, Verification, Diagnostics);
	return FCortexCommandRouter::Success(Data);
}
