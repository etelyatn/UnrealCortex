#include "Operations/CortexGraphPatchOps.h"
#include "Operations/CortexGraphAuthoringContext.h"
#include "Operations/CortexGraphImplementationOps.h"
#include "Operations/CortexGraphPropertyAccess.h"
#include "Operations/CortexGraphInterfaceMigration.h"
#include "Operations/CortexGraphMigrationOps.h"
#include "Operations/CortexGraphNodeContract.h"
#include "Operations/CortexGraphNodeOps.h"
#include "Operations/CortexGraphPatchPlacement.h"
#include "Operations/CortexGraphRetargetOps.h"
#include "Operations/CortexGraphPatchState.h"
#include "Operations/CortexGraphPinDefaults.h"
#include "Operations/CortexGraphSymbolResolver.h"
#include "Animation/AnimBlueprint.h"
#include "CortexEngineCompat.h"
#include "IO/IoHash.h"
#include "UObject/Class.h"
#include "UObject/UObjectGlobals.h"
#include "String/BytesToHex.h"
#include "UObject/Package.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Blueprint.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "UObject/UnrealType.h"
#include "K2Node_Composite.h"
#include "K2Node_Event.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_CallParentFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_CallFunction.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_Variable.h"
#include "K2Node_VariableSet.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_GenericCreateObject.h"
#include "K2Node_ConstructObjectFromClass.h"
#include "K2Node_SwitchEnum.h"
#include "K2Node_BaseMCDelegate.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_Timeline.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Logging/TokenizedMessage.h"
#include "Misc/Char.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/SecureHash.h"
#include "HAL/FileManager.h"
#include "UObject/SavePackage.h"
#include "Serialization/JsonSerializer.h"
#include "ScopedTransaction.h"
#include "Editor.h"
#include "Engine/World.h"
#include "CortexSerializer.h"
#include "CortexAssetMutationGuard.h"
#include "CortexEditorUtils.h"

namespace
{
/**
 * The authoring shell and the migration shell validate and canonicalize through the same class
 * statics; these forwarders keep the existing unqualified call sites inside this file.
 */
bool HasOnlyFields(const TSharedPtr<FJsonObject>& Object, const TSet<FString>& Allowed, FCortexCommandResult& OutError, const FString& Context)
{
	return FCortexGraphPatchOps::HasOnlyFields(Object, Allowed, OutError, Context);
}

bool ReadStrictBool(const TSharedPtr<FJsonObject>& Object, const FString& Field, bool DefaultValue, bool& OutValue, FCortexCommandResult& OutError)
{
	return FCortexGraphPatchOps::ReadStrictBool(Object, Field, DefaultValue, OutValue, OutError);
}

bool ReadRequiredString(const TSharedPtr<FJsonObject>& Object, const FString& Field, FString& OutValue, FCortexCommandResult& OutError)
{
	return FCortexGraphPatchOps::ReadRequiredString(Object, Field, OutValue, OutError);
}

bool ParseGuidField(const TSharedPtr<FJsonObject>& Object, const FString& Field, FGuid& OutGuid, FCortexCommandResult& OutError)
{
	return FCortexGraphPatchOps::ParseGuidField(Object, Field, OutGuid, OutError);
}

bool ResolveGraphByGuid(UBlueprint* Blueprint, const FGuid& GraphGuid, const FString& SubgraphPath, UEdGraph*& OutGraph, FCortexCommandResult& OutError)
{
	return FCortexGraphPatchOps::ResolveGraphByGuid(Blueprint, GraphGuid, SubgraphPath, OutGraph, OutError);
}

TSharedPtr<FJsonObject> MakePinSignatureDescriptor(const UEdGraphPin& Pin)
{
	return FCortexGraphPatchOps::MakePinSignatureDescriptor(Pin);
}

FString CanonicalPinSignature(const TSharedPtr<FJsonObject>& Descriptor)
{
	return FCortexGraphPatchOps::CanonicalPinSignature(Descriptor);
}

constexpr int32 MaxNodes = 64;
constexpr int32 MaxEdges = 256;
constexpr int32 MaxClientIdLength = 32;
constexpr int32 MaxRequestSize = 64 * 1024;

#if WITH_AUTOMATION_TESTS
FName ApplyFaultPointForTesting = NAME_None;
bool bSaveFaultForTesting = false;
FName PostSaveVerificationFaultForTesting = NAME_None;
FName ReadbackFaultForTesting = NAME_None;
TFunction<void(FName, UBlueprint*)> OperationObserverForTesting;
/** Test-only native-state mutator invoked after apply and before readback. */
TFunction<void(UBlueprint*)> PreReadbackMutatorForTesting;
#endif

bool ShouldInjectApplyFault(const FName Point)
{
#if WITH_AUTOMATION_TESTS
	return ApplyFaultPointForTesting == Point;
#else
	return false;
#endif
}

/** Test-only persistence fault: makes the single target save report failure. */
bool ShouldInjectSaveFault()
{
#if WITH_AUTOMATION_TESTS
	return bSaveFaultForTesting;
#else
	return false;
#endif
}

/** Test-only persistence fault: fails exactly one named post-save persistence check. */
bool ShouldInjectPostSaveFault(const FName Check)
{
#if WITH_AUTOMATION_TESTS
	return PostSaveVerificationFaultForTesting == Check;
#else
	(void)Check;
	return false;
#endif
}

void MutateNativeStateBeforeReadback(UBlueprint* Blueprint)
{
#if WITH_AUTOMATION_TESTS
	if (PreReadbackMutatorForTesting)
	{
		PreReadbackMutatorForTesting(Blueprint);
	}
#else
	(void)Blueprint;
#endif
}

bool ShouldInjectReadbackFault(const FName Field)
{
#if WITH_AUTOMATION_TESTS
	return ReadbackFaultForTesting == Field;
#else
	(void)Field;
	return false;
#endif
}

void NotifyOperation(const FName Operation, UBlueprint* Blueprint)
{
#if WITH_AUTOMATION_TESTS
	if (OperationObserverForTesting)
	{
		OperationObserverForTesting(Operation, Blueprint);
	}
#else
	(void)Operation;
	(void)Blueprint;
#endif
}

/**
 * Divergence ledger of one planned-intent comparison pass. Every canonical dimension is corrupted
 * at most once, and only when the comparison pass explicitly allows test fault injection, so a
 * single injected fault proves the comparison really runs.
 */
struct FReadbackFaultState
{
	bool bInjectionAllowed = false;
	bool bClass = false;
	bool bSymbol = false;
	bool bDefault = false;
	bool bEdge = false;

	/** True when the named divergence must corrupt this comparison pass exactly once. */
	bool Inject(const FName Field, bool& bDimension)
	{
		if (!bInjectionAllowed || bDimension || !ShouldInjectReadbackFault(Field)) return false;
		bDimension = true;
		return true;
	}

	bool InjectClass() { return Inject(TEXT("readback_class"), bClass); }
	bool InjectSymbol() { return Inject(TEXT("readback_symbol"), bSymbol); }
	bool InjectDefault() { return Inject(TEXT("readback_default"), bDefault); }
	bool InjectEdge() { return Inject(TEXT("readback_edge"), bEdge); }
};

/**
 * Deterministic node identity of one planned client id: a stable hash of the canonical patch GUID
 * and the client id. No clock, pointer or random input is involved, so the same pair derives the
 * same GUID in every asset and every process. Published as a class static below, so the authoring,
 * persistence and migration shells derive identities through exactly one scheme.
 */
FGuid DerivePlannedNodeGuid(const FString& PatchId, const FString& ClientId)
{
	const FString Seed = FString::Printf(TEXT("cortex.graph.patch:%s:%s"), *PatchId, *ClientId);
	FTCHARToUTF8 SeedUtf8(*Seed);
	FMD5 Md5;
	Md5.Update(reinterpret_cast<const uint8*>(SeedUtf8.Get()), SeedUtf8.Length());
	FMD5Hash Digest;
	Digest.Set(Md5);
	FGuid Guid = MD5HashToGuid(Digest);
	if (!Guid.IsValid())
	{
		// A valid GUID is a hard requirement for node identity, and an all-zero digest is the only
		// way this derivation could produce one; keep the repair deterministic instead of random.
		Guid.A = 1;
	}
	return Guid;
}

/**
 * Every graph that owns a node GUID anywhere in the Blueprint. A deterministic identity must be
 * unambiguous inside the asset, so the caller refuses when more than one graph owns the GUID or when
 * the only owner is not the target graph; a single match inside the target graph is the reuse case.
 */
void FindGraphsOwningNodeGuid(
	UBlueprint* Blueprint,
	const FGuid& NodeGuid,
	TArray<UEdGraph*>& OutGraphs,
	UEdGraphNode*& OutFirstNode)
{
	OutGraphs.Reset();
	OutFirstNode = nullptr;
	if (!Blueprint || !NodeGuid.IsValid()) return;
	TArray<UEdGraph*> Graphs;
	Blueprint->GetAllGraphs(Graphs);
	for (UEdGraph* Graph : Graphs)
	{
		if (!Graph) continue;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node && Node->NodeGuid == NodeGuid)
			{
				OutGraphs.Add(Graph);
				if (!OutFirstNode) OutFirstNode = Node;
				break;
			}
		}
	}
}

/** Durable locators of a prepared patch: every planned identity, known before the first mutation. */
FCortexGraphPatchLocators MakePreparedLocators(const FCortexGraphPreparedPatch& Prepared)
{
	FCortexGraphPatchLocators Locators;
	FGuid::Parse(Prepared.GraphGuid, Locators.GraphGuid);
	Locators.SubgraphPath = Prepared.SubgraphPath;
	Locators.NodeGuidByClientId = Prepared.NodeGuidByClientId;
	Locators.EntryNodeGuid = Prepared.EntryNodeGuid;
	Locators.bHasEntryNode = Prepared.bHasEntryNode;
	Locators.ResultNodeGuid = Prepared.ResultNodeGuid;
	Locators.bHasResultNode = Prepared.bHasResultNode;
	Locators.ParentCallNodeGuid = Prepared.ParentCallNodeGuid;
	Locators.bHasParentCallNode = Prepared.bHasParentCallNode;
	return Locators;
}

/**
 * Compares the whole planned intent against the live native asset. It is defined together with the
 * native comparison helpers below and is shared by readback and by the planning-time reuse
 * reconciliation, so exactly one comparator defines what "matches the planned intent" means.
 */
bool ComparePlannedIntentAgainstNative(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	const FCortexGraphPatchLocators& Locators,
	bool bCompiled,
	bool bAllowFaultInjection,
	FString& OutFailure);

/**
 * Compares one normalized planned node against a live native node on every canonical planned
 * dimension: node class, resolved symbol, planned pin signatures, planned tagged defaults and the
 * authored layout where a position was planned.
 */
bool ComparePlannedNodeAgainstNative(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& NodeJson,
	UEdGraphNode* Live,
	FReadbackFaultState& Faults,
	FString& OutFailure);

bool IsJsonType(const TSharedPtr<FJsonValue>& Value, EJson Expected)
{
	return Value.IsValid() && Value->Type == Expected;
}

bool IsAsciiClientId(const FString& Value)
{
	if (Value.IsEmpty() || Value.Len() > MaxClientIdLength) return false;
	for (const TCHAR Char : Value)
	{
		if (Char > 127 || !(FChar::IsAlnum(Char) || Char == TCHAR('_') || Char == TCHAR('-')))
		{
			return false;
		}
	}
	return true;
}

void AppendQuoted(const FString& Value, FString& Out)
{
	Out += TCHAR('"');
	for (const TCHAR Char : Value)
	{
		switch (Char)
		{
		case TCHAR('\\'): Out += TEXT("\\\\"); break;
		case TCHAR('"'): Out += TEXT("\\\""); break;
	case TCHAR('\n'): Out += TEXT("\\n"); break;
	case TCHAR('\r'): Out += TEXT("\\r"); break;
	case TCHAR('\t'): Out += TEXT("\\t"); break;
	default: Out += Char; break;
		}
	}
	Out += TCHAR('"');
}

void AppendCanonical(const TSharedPtr<FJsonValue>& Value, FString& Out);

void AppendCanonicalObject(const TSharedPtr<FJsonObject>& Object, FString& Out)
{
	Out += TCHAR('{');
	TArray<FString> Keys;
	for (const auto& Pair : Object->Values) Keys.Add(CortexEngineCompat::JsonKeyToString(Pair.Key));
	Keys.Sort();
	for (int32 Index = 0; Index < Keys.Num(); ++Index)
	{
		if (Index > 0) Out += TCHAR(',');
		AppendQuoted(Keys[Index], Out);
		Out += TCHAR(':');
		for (const auto& Pair : Object->Values)
		{
			if (CortexEngineCompat::JsonKeyToString(Pair.Key) == Keys[Index])
			{
				AppendCanonical(Pair.Value, Out);
				break;
			}
		}
	}
	Out += TCHAR('}');
}

void AppendCanonical(const TSharedPtr<FJsonValue>& Value, FString& Out)
{
	if (!Value.IsValid()) { Out += TEXT("null"); return; }
	switch (Value->Type)
	{
	case EJson::Object: AppendCanonicalObject(Value->AsObject(), Out); break;
	case EJson::Array:
		{
			Out += TCHAR('[');
			const TArray<TSharedPtr<FJsonValue>> Array = Value->AsArray();
			for (int32 Index = 0; Index < Array.Num(); ++Index)
			{
				if (Index > 0) Out += TCHAR(',');
				AppendCanonical(Array[Index], Out);
			}
			Out += TCHAR(']');
		}
		break;
	case EJson::String: AppendQuoted(Value->AsString(), Out); break;
	case EJson::Number: Out += FString::Printf(TEXT("%.17g"), Value->AsNumber()); break;
	case EJson::Boolean: Out += Value->AsBool() ? TEXT("true") : TEXT("false"); break;
	case EJson::Null: Out += TEXT("null"); break;
	default: Out += TEXT("null"); break;
	}
}

FString CanonicalObject(const TSharedPtr<FJsonObject>& Object)
{
	FString Result;
	AppendCanonicalObject(Object, Result);
	return Result;
}

/**
 * The validation hash of every apply_patch shell: the normalized edit and the live graph fingerprint,
 * never execution policy. compile, allow_noop and save change how an edit runs, not what it is, so a
 * preview taken under one policy authorizes the same edit under another.
 */
FString ComputePatchValidationHash(const TSharedPtr<FJsonObject>& Normalized, const TSharedPtr<FJsonObject>& FingerprintBefore)
{
	TSharedPtr<FJsonObject> IntentObject = MakeShared<FJsonObject>();
	for (const auto& Pair : Normalized->Values)
	{
		const FString Key = CortexEngineCompat::JsonKeyToString(Pair.Key);
		if (Key == TEXT("compile") || Key == TEXT("allow_noop") || Key == TEXT("save"))
		{
			continue;
		}
		IntentObject->SetField(Key, Pair.Value);
	}

	FString Intent = TEXT("graph_patch_v1|");
	Intent += CanonicalObject(IntentObject);
	Intent += TEXT("|fingerprint=");
	if (FingerprintBefore.IsValid())
	{
		Intent += FingerprintBefore->GetStringField(TEXT("graph_authoring_hash"));
	}
	Intent += TEXT("|engine=UE5.8|schema=K2");
	FTCHARToUTF8 Utf8(*Intent);
	const FIoHash Digest = FIoHash::HashBuffer(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
	return LexToString(Digest);
}

/**
 * An apply without the preview's exact hash is stale. The refusal names the parameter and states that
 * execution flags are outside the hash, so a retry loop is not needed to discover either fact.
 */
bool VerifyExpectedPatchValidationHash(const TSharedPtr<FJsonObject>& Params, const FString& ActualHash, FCortexCommandResult& OutError)
{
	FString ExpectedToken;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("expected_validation_hash"), ExpectedToken);
	}
	if (ExpectedToken == ActualHash)
	{
		return true;
	}
	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::StalePrecondition,
		TEXT("expected_validation_hash does not match the current graph patch intent: re-run the preview (dry_run=true) after any edit or graph change and pass its validation_hash; compile, allow_noop and save are execution flags and are not part of the hash"));
	return false;
}

/**
 * The identity a pin signature carries independently of its type: name, direction and the
 * reference/const/container flags. Used for a planned pin the engine still reports as `wildcard`,
 * where the plan has no type claim to compare and the engine's normalized type is not something the
 * plan can predict (it finalizes class-dependent pins when it compiles the applied graph).
 */
FString CanonicalPinIdentityIgnoringType(const TSharedPtr<FJsonObject>& Descriptor)
{
	if (!Descriptor.IsValid()) return FString();
	return FString::Printf(TEXT("%s|dir=%d|ref=%d|const=%d|container=%d"),
		*Descriptor->GetStringField(TEXT("name")),
		Descriptor->GetIntegerField(TEXT("direction")),
		Descriptor->GetBoolField(TEXT("reference")) ? 1 : 0,
		Descriptor->GetBoolField(TEXT("const")) ? 1 : 0,
		Descriptor->GetIntegerField(TEXT("container_type")));
}

void AddPropertyTypeIdentity(const FProperty* Property, const TSharedPtr<FJsonObject>& Out)
{
	if (!Property || !Out.IsValid()) return;
	Out->SetStringField(TEXT("cpp_type"), Property->GetCPPType());
	Out->SetStringField(TEXT("property_class"), Property->GetClass()->GetName());
	Out->SetNumberField(TEXT("array_dim"), Property->ArrayDim);
	if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
	{
		Out->SetStringField(TEXT("object_class"), ObjectProperty->PropertyClass ? ObjectProperty->PropertyClass->GetPathName() : FString());
	}
	if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
	{
		Out->SetStringField(TEXT("struct"), StructProperty->Struct ? StructProperty->Struct->GetPathName() : FString());
	}
	if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
	{
		Out->SetStringField(TEXT("enum"), EnumProperty->GetEnum() ? EnumProperty->GetEnum()->GetPathName() : FString());
		AddPropertyTypeIdentity(EnumProperty->GetUnderlyingProperty(), Out);
	}
	if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
	{
		Out->SetStringField(TEXT("enum"), ByteProperty->Enum ? ByteProperty->Enum->GetPathName() : FString());
	}
	if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
	{
		TSharedPtr<FJsonObject> Inner = MakeShared<FJsonObject>();
		AddPropertyTypeIdentity(ArrayProperty->Inner, Inner);
		Out->SetObjectField(TEXT("inner"), Inner);
	}
	if (const FSetProperty* SetProperty = CastField<FSetProperty>(Property))
	{
		TSharedPtr<FJsonObject> Element = MakeShared<FJsonObject>();
		AddPropertyTypeIdentity(SetProperty->ElementProp, Element);
		Out->SetObjectField(TEXT("element"), Element);
	}
	if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
	{
		TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
		TSharedPtr<FJsonObject> Value = MakeShared<FJsonObject>();
		AddPropertyTypeIdentity(MapProperty->KeyProp, Key);
		AddPropertyTypeIdentity(MapProperty->ValueProp, Value);
		Out->SetObjectField(TEXT("key"), Key);
		Out->SetObjectField(TEXT("value"), Value);
	}
}

void AddFunctionSignature(UFunction* Function, const TSharedPtr<FJsonObject>& Out)
{
	if (!Function || !Out.IsValid()) return;
	Out->SetStringField(TEXT("signature_owner"), Function->GetOwnerClass() ? Function->GetOwnerClass()->GetPathName() : FString());
	Out->SetNumberField(TEXT("signature_flags"), static_cast<double>(Function->FunctionFlags));
	TArray<TSharedPtr<FJsonValue>> Parameters;
	for (TFieldIterator<FProperty> It(Function); It; ++It)
	{
		const FProperty* Property = *It;
		if (!Property || !Property->HasAnyPropertyFlags(CPF_Parm)) continue;
		TSharedPtr<FJsonObject> Parameter = MakeShared<FJsonObject>();
		Parameter->SetStringField(TEXT("name"), Property->GetName());
		Parameter->SetNumberField(TEXT("flags"), static_cast<double>(Property->PropertyFlags));
		Parameter->SetNumberField(TEXT("array_dim"), Property->ArrayDim);
		AddPropertyTypeIdentity(Property, Parameter);
		Parameters.Add(MakeShared<FJsonValueObject>(Parameter));
	}
	Out->SetArrayField(TEXT("signature_parameters"), Parameters);
}


bool CountGraphNodesBounded(UEdGraph* Graph, int32& InOutCount, TSet<const UEdGraph*>& Visited)
{
	if (!Graph || Visited.Contains(Graph)) return true;
	Visited.Add(Graph);
	InOutCount += Graph->Nodes.Num();
	if (InOutCount > FCortexGraphPatchOps::MaxScannedNodes) return false;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		const UK2Node_Composite* Composite = Cast<UK2Node_Composite>(Node);
		if (Composite && !CountGraphNodesBounded(Composite->BoundGraph, InOutCount, Visited)) return false;
	}
	return true;
}

/**
 * Counts the user graphs of the asset against the published `max_scanned_nodes` bound, reporting the
 * observed count so a refusal can carry it instead of quoting the limit alone.
 */
bool CountBlueprintNodesBounded(UBlueprint* Blueprint, int32& OutScannedNodes)
{
	TArray<FCortexGraphEntry> Entries;
	FCortexGraphNodeOps::EnumerateUserGraphs(Blueprint, Entries);
	TSet<const UEdGraph*> Visited;
	int32 Count = 0;
	OutScannedNodes = 0;
	for (const FCortexGraphEntry& Entry : Entries)
	{
		if (!CountGraphNodesBounded(Entry.Graph, Count, Visited))
		{
			OutScannedNodes = Count;
			return false;
		}
	}
	OutScannedNodes = Count;
	return true;
}

/**
 * The refusal of the graph-wide node limit: the observed count, the limit and completeness, so a
 * caller never receives a bare budget refusal. The prune shell publishes the same contract as its own
 * scan under INVALID_OPERATION; every other shell keeps the published budget-refusal code.
 */
FCortexCommandResult MakeNodeScanRefusal(const FString& MigrationOp, const int32 ScannedNodes)
{
	const bool bPrune = MigrationOp == TEXT("prune_island");
	FCortexCommandResult Error = FCortexCommandRouter::Error(
		bPrune ? CortexErrorCodes::InvalidOperation : CortexErrorCodes::LimitExceeded,
		FString::Printf(TEXT("the graph-wide scan of this request exceeded max_scanned_nodes=%d after %d node(s); the request is refused instead of proceeding on an incompletely scanned asset"),
			FCortexGraphPatchOps::MaxScannedNodes, ScannedNodes));
	Error.ErrorDetails = MakeShared<FJsonObject>();
	Error.ErrorDetails->SetNumberField(TEXT("scan_limit"), FCortexGraphPatchOps::MaxScannedNodes);
	Error.ErrorDetails->SetNumberField(TEXT("scanned_nodes"), ScannedNodes);
	Error.ErrorDetails->SetBoolField(TEXT("complete"), false);
	return Error;
}

/** One graph of the asset's graph tree together with the root-relative path that names it. */
struct FCortexGraphChoice
{
	UEdGraph* Graph = nullptr;
	/** Empty for a root graph; otherwise the dot-separated composite path published by discovery. */
	FString RootRelativePath;
	ECortexGraphKind Kind = ECortexGraphKind::Function;
};

/** The composite tree depth discovery publishes, so a published path always resolves. */
constexpr int32 MaxGraphChoiceDepth = 4;

/** Collects the composite children of one graph, depth-first, with their root-relative paths. */
void CollectGraphChoices(
	UEdGraph* Graph,
	const ECortexGraphKind Kind,
	const FString& CurrentPath,
	TArray<FCortexGraphChoice>& OutChoices,
	const int32 Depth)
{
	if (!Graph || Depth >= MaxGraphChoiceDepth)
	{
		return;
	}
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (!IsValid(Node)) continue;
		UK2Node_Composite* Composite = Cast<UK2Node_Composite>(Node);
		if (!Composite || !IsValid(Composite->BoundGraph)) continue;

		UEdGraph* Sub = Composite->BoundGraph;
		const FString SubPath = CurrentPath.IsEmpty()
			? Sub->GetName()
			: FString::Printf(TEXT("%s.%s"), *CurrentPath, *Sub->GetName());

		FCortexGraphChoice Choice;
		Choice.Graph = Sub;
		Choice.RootRelativePath = SubPath;
		Choice.Kind = Kind;
		OutChoices.Add(Choice);

		CollectGraphChoices(Sub, Kind, SubPath, OutChoices, Depth + 1);
	}
}

/** Every graph the patch route may address: the user graphs followed by their composite children. */
void CollectAllGraphChoices(UBlueprint* Blueprint, TArray<FCortexGraphChoice>& OutChoices)
{
	TArray<FCortexGraphEntry> Entries;
	FCortexGraphNodeOps::EnumerateUserGraphs(Blueprint, Entries);
	for (const FCortexGraphEntry& Entry : Entries)
	{
		if (!Entry.Graph) continue;
		FCortexGraphChoice Root;
		Root.Graph = Entry.Graph;
		Root.Kind = Entry.Kind;
		OutChoices.Add(Root);
		CollectGraphChoices(Entry.Graph, Entry.Kind, FString(), OutChoices, 0);
	}
}

/**
 * Resolves the one graph a `graph_guid` names, root or nested composite child. Refuses an ambiguous
 * identity instead of silently picking one, because a GUID that names two graphs cannot be a target.
 * The resolved choice is copied out: the collected tree is local to this lookup.
 */
bool FindGraphChoiceByGuid(
	UBlueprint* Blueprint,
	const FGuid& GraphGuid,
	FCortexGraphChoice& OutChoice,
	FCortexCommandResult& OutError)
{
	TArray<FCortexGraphChoice> Choices;
	CollectAllGraphChoices(Blueprint, Choices);

	int32 MatchCount = 0;
	for (const FCortexGraphChoice& Choice : Choices)
	{
		if (Choice.Graph->GraphGuid == GraphGuid)
		{
			OutChoice = Choice;
			++MatchCount;
		}
	}
	if (MatchCount == 0)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::GraphNotFound,
			FString::Printf(TEXT("Graph with GUID %s not found"), *GraphGuid.ToString()));
		return false;
	}
	if (MatchCount > 1)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Graph GUID %s does not identify one graph of this Blueprint"), *GraphGuid.ToString()));
		return false;
	}
	return true;
}

bool ParseTarget(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& Request,
	TSharedPtr<FJsonObject>& OutTarget,
	UEdGraph*& OutGraph,
	TSharedPtr<FJsonObject>& OutSymbolJson,
	bool& OutImplementationWouldCreate,
	bool& OutImplementationIsEvent,
	bool& OutImplementationHasParentCall,
	FCortexCommandResult& OutError)
{
	OutImplementationWouldCreate = false;
	OutImplementationIsEvent = false;
	OutImplementationHasParentCall = false;
	const TSharedPtr<FJsonObject>* TargetPtr = nullptr;
	if (!Request->TryGetObjectField(TEXT("target"), TargetPtr) || !TargetPtr || !TargetPtr->IsValid())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("target must be an object"));
		return false;
	}
	OutTarget = *TargetPtr;
	if (!HasOnlyFields(OutTarget, { TEXT("graph_ref"), TEXT("implementation") }, OutError, TEXT("target"))) return false;
	const bool bGraph = OutTarget->HasField(TEXT("graph_ref"));
	const bool bImplementation = OutTarget->HasField(TEXT("implementation"));
	if (bGraph == bImplementation)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("target must specify exactly one of graph_ref or implementation"));
		return false;
	}

	if (bGraph)
	{
		const TSharedPtr<FJsonObject>* RefPtr = nullptr;
		if (!OutTarget->TryGetObjectField(TEXT("graph_ref"), RefPtr) || !RefPtr || !RefPtr->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("target.graph_ref must be an object"));
			return false;
		}
		const TSharedPtr<FJsonObject>& Ref = *RefPtr;
		if (!HasOnlyFields(Ref, { TEXT("graph_guid"), TEXT("graph_kind"), TEXT("subgraph_path") }, OutError, TEXT("target.graph_ref"))) return false;
		FGuid GraphGuid;
		if (!ParseGuidField(Ref, TEXT("graph_guid"), GraphGuid, OutError)) return false;
		FString SubgraphPath;
		if (Ref->HasField(TEXT("subgraph_path")) && !Ref->TryGetStringField(TEXT("subgraph_path"), SubgraphPath))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("target.graph_ref.subgraph_path must be a string"));
			return false;
		}
		if (!ResolveGraphByGuid(Blueprint, GraphGuid, SubgraphPath, OutGraph, OutError)) return false;
		if (Ref->HasField(TEXT("graph_kind")))
		{
			FString RequestedKind;
			if (!Ref->TryGetStringField(TEXT("graph_kind"), RequestedKind))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("target.graph_ref.graph_kind must be a string"));
				return false;
			}
			// The consistency check uses the same identity resolution as the target lookup, so a
			// nested composite child is checked against its own owning graph's kind.
			FString ResolvedKind;
			if (!FCortexGraphPatchOps::ResolveGraphKindByGuid(Blueprint, GraphGuid, ResolvedKind, OutError)) return false;
			if (ResolvedKind != RequestedKind)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("target graph_kind conflicts with graph identity"));
				return false;
			}
		}
		return true;
	}

	const TSharedPtr<FJsonObject>* ImplementationPtr = nullptr;
	if (!OutTarget->TryGetObjectField(TEXT("implementation"), ImplementationPtr) || !ImplementationPtr || !ImplementationPtr->IsValid())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("target.implementation must be an object"));
		return false;
	}
	const TSharedPtr<FJsonObject>& Selector = *ImplementationPtr;
	if (!HasOnlyFields(Selector, { TEXT("owner_class"), TEXT("function_name"), TEXT("call_kind") }, OutError, TEXT("target.implementation"))) return false;
	FCortexGraphImplementationPlan Plan;
	if (!FCortexGraphImplementationOps::ValidateEligibility(Blueprint, Selector, Plan, OutError)) return false;
	OutGraph = Plan.ExistingGraph;
	OutImplementationWouldCreate = Plan.bWouldCreate;
	OutImplementationIsEvent = Plan.bCanBePlacedAsEvent;
	OutImplementationHasParentCall = Plan.bParentCall;
	OutSymbolJson = MakeShared<FJsonObject>();
	OutSymbolJson->SetStringField(TEXT("function_name"), Plan.Function->GetName());
	OutSymbolJson->SetStringField(TEXT("owner_class"), Plan.FunctionClass ? Plan.FunctionClass->GetPathName() : FString());
	AddFunctionSignature(Plan.Function, OutSymbolJson);
	return true;
}
bool ParseEndpoint(const TSharedPtr<FJsonObject>& Endpoint, FString& OutIdentity, FString& OutPin, bool& OutEntry, FCortexCommandResult& OutError, const FString& Context)
{
	OutEntry = false;
	if (!Endpoint.IsValid() || !HasOnlyFields(Endpoint, { TEXT("client_id"), TEXT("node_guid"), TEXT("entry"), TEXT("result"), TEXT("parent_call"), TEXT("pin") }, OutError, Context)) return false;
	const bool bClient = Endpoint->HasField(TEXT("client_id"));
	const bool bGuid = Endpoint->HasField(TEXT("node_guid"));
	const bool bEntry = Endpoint->HasField(TEXT("entry"));
	const bool bResult = Endpoint->HasField(TEXT("result"));
	const bool bParentCall = Endpoint->HasField(TEXT("parent_call"));
	if (static_cast<int32>(bClient) + static_cast<int32>(bGuid) + static_cast<int32>(bEntry) + static_cast<int32>(bResult) + static_cast<int32>(bParentCall) != 1)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("%s requires exactly one endpoint identity"), *Context));
		return false;
	}
	if (bEntry)
	{
		bool EntryValue = false;
		if (!Endpoint->TryGetBoolField(TEXT("entry"), EntryValue) || !EntryValue)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("%s.entry must be true"), *Context));
			return false;
		}
		OutEntry = true;
		OutIdentity = TEXT("entry");
	}
	else if (bParentCall)
	{
		bool ParentCallValue = false;
		if (!Endpoint->TryGetBoolField(TEXT("parent_call"), ParentCallValue) || !ParentCallValue)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("%s.parent_call must be true"), *Context));
			return false;
		}
		OutIdentity = TEXT("parent_call");
	}
	else if (bResult)
	{
		bool ResultValue = false;
		if (!Endpoint->TryGetBoolField(TEXT("result"), ResultValue) || !ResultValue)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("%s.result must be true"), *Context));
			return false;
		}
		OutIdentity = TEXT("result");
	}
	else if (bClient)
	{
		if (!ReadRequiredString(Endpoint, TEXT("client_id"), OutIdentity, OutError) || !IsAsciiClientId(OutIdentity))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("%s.client_id is invalid"), *Context));
			return false;
		}
	}
	else
	{
		FGuid Guid;
		if (!ParseGuidField(Endpoint, TEXT("node_guid"), Guid, OutError)) return false;
		OutIdentity = Guid.ToString();
	}
	if (!ReadRequiredString(Endpoint, TEXT("pin"), OutPin, OutError)) return false;
	return true;
}

UEdGraphPin* FindPlannedPin(const TMap<FString, UEdGraphNode*>& Nodes, const FString& Identity, const FString& PinName, UEdGraph* ExistingGraph, FCortexCommandResult& OutError)
{
	if (UEdGraphNode* const* Planned = Nodes.Find(Identity))
	{
		UEdGraphPin* Pin = (*Planned)->FindPin(FName(*PinName));
		if (!Pin)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::PinNotFound, FString::Printf(TEXT("Pin '%s' not found on node '%s'"), *PinName, *Identity));
		}
		return Pin;
	}
	if (!ExistingGraph)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::NodeNotFound, FString::Printf(TEXT("Node '%s' not found"), *Identity));
		return nullptr;
	}
	FGuid Guid;
	const bool bGuid = FGuid::Parse(Identity, Guid);
	for (UEdGraphNode* Node : ExistingGraph->Nodes)
	{
		if (Node && ((bGuid && Node->NodeGuid == Guid) || (!bGuid && Node->GetName() == Identity)))
		{
			UEdGraphPin* Pin = Node->FindPin(FName(*PinName));
			if (!Pin) OutError = FCortexCommandRouter::Error(CortexErrorCodes::PinNotFound, FString::Printf(TEXT("Pin '%s' not found on node '%s'"), *PinName, *Identity));
			return Pin;
		}
	}
	OutError = FCortexCommandRouter::Error(CortexErrorCodes::NodeNotFound, FString::Printf(TEXT("Node '%s' not found"), *Identity));
	return nullptr;
}

void CloneExistingGraphIntoPlanningGraph(
	UEdGraph* ExistingGraph,
	UEdGraph* PlanningGraph,
	TMap<FString, UEdGraphNode*>& InOutPlannedNodes)
{
	if (!ExistingGraph || !PlanningGraph) return;

	TMap<const UEdGraphPin*, UEdGraphPin*> PinClones;
	for (UEdGraphNode* ExistingNode : ExistingGraph->Nodes)
	{
		if (!ExistingNode) continue;
		UEdGraphNode* Clone = Cast<UEdGraphNode>(StaticDuplicateObject(ExistingNode, PlanningGraph, NAME_None, RF_Transient));
		if (!Clone) continue;
		Clone->ClearFlags(RF_Transactional);
		Clone->SetFlags(RF_Transient);
		PlanningGraph->AddNode(Clone, false, false);
		InOutPlannedNodes.Add(ExistingNode->NodeGuid.ToString(), Clone);
		for (int32 PinIndex = 0; PinIndex < ExistingNode->Pins.Num() && PinIndex < Clone->Pins.Num(); ++PinIndex)
		{
			if (ExistingNode->Pins[PinIndex] && Clone->Pins[PinIndex])
			{
				Clone->Pins[PinIndex]->LinkedTo.Reset();
				PinClones.Add(ExistingNode->Pins[PinIndex], Clone->Pins[PinIndex]);
			}
		}
	}

	for (const TPair<const UEdGraphPin*, UEdGraphPin*>& Pair : PinClones)
	{
		for (UEdGraphPin* LinkedPin : Pair.Key->LinkedTo)
		{
			if (UEdGraphPin* const* LinkedClone = PinClones.Find(LinkedPin))
			{
				if (!Pair.Value->LinkedTo.Contains(*LinkedClone))
				{
					Pair.Value->MakeLinkTo(*LinkedClone);
				}
			}
		}
	}
}

bool AddNormalizedNode(
	const TSharedPtr<FJsonObject>& Node,
	const bool bAllowExplicitGuid,
	TSharedPtr<FJsonObject>& OutNode,
	FCortexCommandResult& OutError)
{
	TSet<FString> AllowedFields = { TEXT("client_id"), TEXT("node_class"), TEXT("params"), TEXT("defaults"), TEXT("position"), TEXT("placement") };
	if (bAllowExplicitGuid)
	{
		AllowedFields.Add(TEXT("node_guid"));
	}
	if (!HasOnlyFields(Node, AllowedFields, OutError, TEXT("node"))) return false;
	FString ClientId;
	FString NodeClass;
	if (!ReadRequiredString(Node, TEXT("client_id"), ClientId, OutError) || !IsAsciiClientId(ClientId))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.client_id must be 1-32 ASCII letters, digits, '_' or '-'"));
		return false;
	}
	if (!ReadRequiredString(Node, TEXT("node_class"), NodeClass, OutError)) return false;
	OutNode = MakeShared<FJsonObject>();
	OutNode->SetStringField(TEXT("client_id"), ClientId);
	OutNode->SetStringField(TEXT("node_class"), NodeClass);
	if (Node->HasField(TEXT("node_guid")))
	{
		FGuid ExplicitGuid;
		if (!ParseGuidField(Node, TEXT("node_guid"), ExplicitGuid, OutError) || !ExplicitGuid.IsValid())
		{
			if (OutError.ErrorCode.IsEmpty())
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.node_guid must be a valid non-zero GUID"));
			}
			return false;
		}
		OutNode->SetStringField(TEXT("node_guid"), ExplicitGuid.ToString());
	}
	if (Node->HasField(TEXT("params")))
	{
		const TSharedPtr<FJsonObject>* Obj = nullptr;
		if (!Node->TryGetObjectField(TEXT("params"), Obj) || !Obj || !Obj->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.params must be an object"));
			return false;
		}
		OutNode->SetObjectField(TEXT("params"), *Obj);
	}
	if (Node->HasField(TEXT("defaults")))
	{
		const TSharedPtr<FJsonObject>* Obj = nullptr;
		if (!Node->TryGetObjectField(TEXT("defaults"), Obj) || !Obj || !Obj->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.defaults must be an object"));
			return false;
		}
		OutNode->SetObjectField(TEXT("defaults"), *Obj);
	}
	if (Node->HasField(TEXT("position")))
	{
		const TSharedPtr<FJsonObject>* Obj = nullptr;
		if (!Node->TryGetObjectField(TEXT("position"), Obj) || !Obj || !Obj->IsValid() || !(*Obj)->HasField(TEXT("x")) || !(*Obj)->HasField(TEXT("y")))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.position must contain numeric x and y"));
			return false;
		}
		int32 X = 0, Y = 0;
		if (!(*Obj)->TryGetNumberField(TEXT("x"), X) || !(*Obj)->TryGetNumberField(TEXT("y"), Y))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.position x and y must be numbers"));
			return false;
		}
		if (!HasOnlyFields(*Obj, { TEXT("x"), TEXT("y") }, OutError, TEXT("node.position"))) return false;
		OutNode->SetObjectField(TEXT("position"), *Obj);
	}
	if (Node->HasField(TEXT("placement")))
	{
		if (Node->HasField(TEXT("position")))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.position and node.placement are mutually exclusive"));
			return false;
		}
		const TSharedPtr<FJsonObject>* Obj = nullptr;
		if (!Node->TryGetObjectField(TEXT("placement"), Obj) || !Obj || !Obj->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.placement must be an object"));
			return false;
		}
		TSharedPtr<FJsonObject> PlacementHolder = MakeShared<FJsonObject>();
		PlacementHolder->SetObjectField(TEXT("placement"), *Obj);
		FCortexNodePlacementRequest ParsedPlacement;
		FCortexCommandResult PlacementError;
		if (!FCortexGraphNodeOps::ParseNodePlacementRequest(PlacementHolder, ParsedPlacement, PlacementError))
		{
			OutError = PlacementError;
			return false;
		}
		OutNode->SetObjectField(TEXT("placement"), *Obj);
	}
	return true;
}
bool ValidateConstructionParamShape(const FString& NodeClass, const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
{
	if (!Params.IsValid()) return true;
	const FCortexNodeConstructionContract Contract = FCortexGraphNodeContract::Describe(NodeClass);
	TSet<FString> Allowed;
	for (const FCortexNodeConstructionParam& Param : Contract.RequiredParams) Allowed.Add(Param.Name);
	for (const FCortexNodeConstructionParam& Param : Contract.OptionalParams) Allowed.Add(Param.Name);
	for (const FString& Selector : Contract.Selectors) Allowed.Add(Selector);
	FName FamilyName;
	UClass* ResolvedClass = nullptr;
	FCortexGraphNodeContract::ResolveFamily(NodeClass, FamilyName, ResolvedClass);
	const FString Family = FamilyName.ToString();
	if (Family == TEXT("DynamicCast"))
	{
		Allowed.Add(TEXT("target_class"));
		Allowed.Add(TEXT("is_pure"));
		Allowed.Add(TEXT("pure"));
		Allowed.Add(TEXT("bIsPureCast"));
	}
	for (const auto& Pair : Params->Values)
	{
		const FString Name = CortexEngineCompat::JsonKeyToString(Pair.Key);
		if (!Allowed.Contains(Name))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Unknown construction parameter '%s' for node class '%s'"), *Name, *NodeClass));
			return false;
		}
	}
	if (Family == TEXT("CallFunction") && Params->HasField(TEXT("function_name")) && Params->HasField(TEXT("member")))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Conflicting function selector fields"));
		return false;
	}
	if (Family == TEXT("Event") && !Params->HasField(TEXT("function_name"))
		&& (Params->HasField(TEXT("owner_class")) || Params->HasField(TEXT("variable_class"))))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			TEXT("Event node requires function_name when an owner class is declared"));
		return false;
	}
	if (Family == TEXT("DynamicCast"))
	{
		if (Params->HasField(TEXT("class")) && Params->HasField(TEXT("target_class")))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Conflicting dynamic-cast class selector aliases"));
			return false;
		}
		const int32 PurityAliases = static_cast<int32>(Params->HasField(TEXT("is_pure")))
			+ static_cast<int32>(Params->HasField(TEXT("pure")))
			+ static_cast<int32>(Params->HasField(TEXT("bIsPureCast")));
		if (PurityAliases > 1)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Conflicting dynamic-cast purity aliases"));
			return false;
		}
	}
	for (const auto& Pair : Params->Values)
	{
		const FString Name = CortexEngineCompat::JsonKeyToString(Pair.Key);
		const FCortexNodeConstructionParam* Spec = nullptr;
		for (const FCortexNodeConstructionParam& Candidate : Contract.RequiredParams) if (Candidate.Name == Name) Spec = &Candidate;
		for (const FCortexNodeConstructionParam& Candidate : Contract.OptionalParams) if (Candidate.Name == Name) Spec = &Candidate;
		if (!Spec) continue;
		const FString Type = Spec->Type.ToLower();
		const EJson Actual = Pair.Value.IsValid() ? Pair.Value->Type : EJson::Null;
		const bool bTypeOk = (Type == TEXT("string") && Actual == EJson::String)
			|| ((Type == TEXT("bool") || Type == TEXT("boolean")) && Actual == EJson::Boolean)
			|| ((Type == TEXT("number") || Type == TEXT("integer")) && Actual == EJson::Number)
			|| (Type == TEXT("object") && Actual == EJson::Object)
			|| (Type == TEXT("array") && Actual == EJson::Array);
		if (!bTypeOk)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Construction parameter '%s' for node class '%s' has invalid JSON type"), *Name, *NodeClass));
			return false;
		}
	}
	if (Family == TEXT("DynamicCast"))
	{
		FString DeclaredClass;
		const bool bHasClass = (Params->TryGetStringField(TEXT("class"), DeclaredClass)
			|| Params->TryGetStringField(TEXT("target_class"), DeclaredClass)) && !DeclaredClass.IsEmpty();
		if (!bHasClass)
		{
			// The validated patch contract requires the target: a cast without one is a half-built
			// node whose identity can never be verified, so it never reaches apply.
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
				TEXT("DynamicCast requires params.class (alias target_class): a cast without a target class cannot be verified"));
			return false;
		}
		for (const TCHAR* Alias : { TEXT("class"), TEXT("target_class") })
		{
			if (Params->HasField(Alias) && Params->Values.FindRef(Alias)->Type != EJson::String)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("DynamicCast class selector aliases must be strings"));
				return false;
			}
		}
		for (const TCHAR* Alias : { TEXT("is_pure"), TEXT("pure"), TEXT("bIsPureCast") })
		{
			if (Params->HasField(Alias) && Params->Values.FindRef(Alias)->Type != EJson::Boolean)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("DynamicCast purity aliases must be booleans"));
				return false;
			}
		}
	}
	return true;
}

bool ApplyPlannedTaggedDefaults(const TSharedPtr<FJsonObject>& Defaults, UEdGraphNode* Node, TSet<FString>& OutDefaultPins, FCortexCommandResult& OutError)
{
	if (!Defaults.IsValid()) return true;
	for (const auto& Pair : Defaults->Values)
	{
		const FString PinName = CortexEngineCompat::JsonKeyToString(Pair.Key);
		const TSharedPtr<FJsonObject> Literal = Pair.Value->AsObject();
		if (!Literal.IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Node defaults must be tagged objects"));
			return false;
		}
		UEdGraphPin* Pin = Node ? Node->FindPin(FName(*PinName)) : nullptr;
		if (!Pin)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::PinNotFound, FString::Printf(TEXT("Pin '%s' not found for default"), *PinName));
			return false;
		}
		const FString CanonicalPinName = Pin->PinName.ToString();
		if (OutDefaultPins.Contains(CanonicalPinName))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Duplicate default pin"));
			return false;
		}
		OutDefaultPins.Add(CanonicalPinName);
		if (!FCortexGraphPinDefaults::ApplyDefault(Pin, Literal, OutError)) return false;
	}
	return true;
}
/** Canonical planned signature of one pin: type, flags, container kind and map terminal type. */
void AddPlannedPinSignature(UEdGraphNode* Node, const TSharedPtr<FJsonObject>& NormalizedNode)
{
	if (!Node || !NormalizedNode.IsValid()) return;
	TArray<UEdGraphPin*> Pins;
	for (UEdGraphPin* Pin : Node->Pins) if (Pin) Pins.Add(Pin);
	Pins.Sort([](const UEdGraphPin& A, const UEdGraphPin& B) { return A.PinName.LexicalLess(B.PinName); });
	TArray<TSharedPtr<FJsonValue>> Serialized;
	for (const UEdGraphPin* Pin : Pins)
	{
		Serialized.Add(MakeShared<FJsonValueObject>(MakePinSignatureDescriptor(*Pin)));
	}
	NormalizedNode->SetArrayField(TEXT("resolved_pins"), Serialized);
}
}

bool FCortexGraphPatchOps::HasOnlyFields(
	const TSharedPtr<FJsonObject>& Object,
	const TSet<FString>& Allowed,
	FCortexCommandResult& OutError,
	const FString& Context)
{
	if (!Object.IsValid())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("%s must be an object"), *Context));
		return false;
	}
	for (const auto& Pair : Object->Values)
	{
		const FString Key = CortexEngineCompat::JsonKeyToString(Pair.Key);
		if (!Allowed.Contains(Key))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Unknown field '%s' in %s"), *Key, *Context));
			return false;
		}
	}
	return true;
}

bool FCortexGraphPatchOps::ReadStrictBool(
	const TSharedPtr<FJsonObject>& Object,
	const FString& Field,
	const bool DefaultValue,
	bool& OutValue,
	FCortexCommandResult& OutError)
{
	OutValue = DefaultValue;
	if (!Object.IsValid() || !Object->HasField(Field)) return true;
	// The JSON type is checked explicitly: a boolean flag is never coerced from a string or number,
	// so a malformed flag fails instead of silently selecting the default.
	const TSharedPtr<FJsonValue> Value = Object->TryGetField(Field);
	if (!Value.IsValid() || Value->Type != EJson::Boolean)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("%s must be a boolean"), *Field));
		return false;
	}
	OutValue = Value->AsBool();
	return true;
}

bool FCortexGraphPatchOps::ReadRequiredString(
	const TSharedPtr<FJsonObject>& Object,
	const FString& Field,
	FString& OutValue,
	FCortexCommandResult& OutError)
{
	if (!Object.IsValid() || !Object->TryGetStringField(Field, OutValue) || OutValue.IsEmpty())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("%s must be a non-empty string"), *Field));
		return false;
	}
	return true;
}

bool FCortexGraphPatchOps::ParseGuidField(
	const TSharedPtr<FJsonObject>& Object,
	const FString& Field,
	FGuid& OutGuid,
	FCortexCommandResult& OutError)
{
	FString Value;
	if (!ReadRequiredString(Object, Field, Value, OutError) || !FGuid::Parse(Value, OutGuid))
	{
		if (OutError.ErrorCode.IsEmpty())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("%s must be a valid GUID"), *Field));
		}
		return false;
	}
	return true;
}

bool FCortexGraphPatchOps::ResolveGraphByGuid(
	UBlueprint* Blueprint,
	const FGuid& GraphGuid,
	const FString& SubgraphPath,
	UEdGraph*& OutGraph,
	FCortexCommandResult& OutError)
{
	OutGraph = nullptr;
	if (!Blueprint)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, TEXT("Blueprint is null"));
		return false;
	}

	// `graph_guid` names the TARGET graph, whether it is a root graph or a nested composite child.
	// The identity is the lookup; a non-empty `subgraph_path` must equal that target's own
	// root-relative path, so a pair that disagrees is refused instead of addressing another graph.
	FCortexGraphChoice Match;
	if (!FindGraphChoiceByGuid(Blueprint, GraphGuid, Match, OutError)) return false;
	if (!Match.Graph)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::GraphNotFound,
			FString::Printf(TEXT("Graph with GUID %s not found"), *GraphGuid.ToString()));
		return false;
	}
	if (!SubgraphPath.IsEmpty() && Match.RootRelativePath != SubgraphPath)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("subgraph_path '%s' does not name the graph identified by graph_guid %s; that graph's path is '%s'"),
				*SubgraphPath, *GraphGuid.ToString(), *Match.RootRelativePath));
		return false;
	}
	if (!FCortexGraphNodeOps::IsMutableGraphKind(Match.Kind))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			TEXT("Target graph is not mutable"));
		return false;
	}
	OutGraph = Match.Graph;
	return true;
}

bool FCortexGraphPatchOps::ResolveGraphKindByGuid(
	UBlueprint* Blueprint,
	const FGuid& GraphGuid,
	FString& OutKind,
	FCortexCommandResult& OutError)
{
	OutKind.Reset();
	if (!Blueprint)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, TEXT("Blueprint is null"));
		return false;
	}
	FCortexGraphChoice Match;
	if (!FindGraphChoiceByGuid(Blueprint, GraphGuid, Match, OutError)) return false;
	OutKind = FCortexGraphNodeOps::GraphKindToString(Match.Kind);
	return true;
}

void FCortexGraphPatchOps::CollectAddressableGraphs(UBlueprint* Blueprint, TArray<FCortexGraphPatchGraphRef>& OutGraphs)
{
	OutGraphs.Reset();
	if (!Blueprint)
	{
		return;
	}
	// Exhaustive: unlike the addressing helper behind `graph_ref`, which publishes composite paths only to a fixed depth, a
	// whole-asset consumer must not miss a graph. Each graph is visited once, at any nesting depth.
	TArray<FCortexGraphEntry> Entries;
	FCortexGraphNodeOps::EnumerateUserGraphs(Blueprint, Entries);
	TSet<const UEdGraph*> Visited;
	TFunction<void(UEdGraph*, const FString&, const ECortexGraphKind)> Walk;
	Walk = [&](UEdGraph* Graph, const FString& Path, const ECortexGraphKind Kind)
	{
		if (!Graph || Visited.Contains(Graph)) return;
		Visited.Add(Graph);
		FCortexGraphPatchGraphRef Ref;
		Ref.Graph = Graph;
		Ref.SubgraphPath = Path;
		Ref.Kind = FCortexGraphNodeOps::GraphKindToString(Kind);
		Ref.bMutable = FCortexGraphNodeOps::IsMutableGraphKind(Kind);
		OutGraphs.Add(MoveTemp(Ref));
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			const UK2Node_Composite* const Composite = IsValid(Node) ? Cast<UK2Node_Composite>(Node) : nullptr;
			if (Composite && IsValid(Composite->BoundGraph))
			{
				const FString ChildPath = Path.IsEmpty() ? Composite->BoundGraph->GetName() : FString::Printf(TEXT("%s.%s"), *Path, *Composite->BoundGraph->GetName());
				Walk(Composite->BoundGraph, ChildPath, Kind);
			}
		}
	};
	for (const FCortexGraphEntry& Entry : Entries)
	{
		Walk(Entry.Graph, FString(), Entry.Kind);
	}
}

TSharedPtr<FJsonObject> FCortexGraphPatchOps::MakePinSignatureDescriptor(const UEdGraphPin& Pin)
{
	TSharedPtr<FJsonObject> Descriptor = MakePinSignatureDescriptorForType(Pin.PinType);
	Descriptor->SetStringField(TEXT("name"), Pin.PinName.ToString());
	Descriptor->SetNumberField(TEXT("direction"), static_cast<int32>(Pin.Direction));
	return Descriptor;
}

TSharedPtr<FJsonObject> FCortexGraphPatchOps::MakePinSignatureDescriptorForType(const FEdGraphPinType& PinType)
{
	TSharedPtr<FJsonObject> Descriptor = MakeShared<FJsonObject>();
	Descriptor->SetStringField(TEXT("name"), FString());
	Descriptor->SetNumberField(TEXT("direction"), 0);
	Descriptor->SetStringField(TEXT("category"), PinType.PinCategory.ToString());
	Descriptor->SetStringField(TEXT("subcategory"), PinType.PinSubCategory.ToString());
	Descriptor->SetStringField(TEXT("subobject"), PinType.PinSubCategoryObject.IsValid() ? PinType.PinSubCategoryObject->GetPathName() : FString());
	Descriptor->SetBoolField(TEXT("reference"), PinType.bIsReference);
	Descriptor->SetBoolField(TEXT("const"), PinType.bIsConst);
	Descriptor->SetNumberField(TEXT("container_type"), static_cast<int32>(PinType.ContainerType));
	if (PinType.ContainerType == EPinContainerType::Map || !PinType.PinValueType.TerminalCategory.IsNone())
	{
		TSharedPtr<FJsonObject> Terminal = MakeShared<FJsonObject>();
		Terminal->SetStringField(TEXT("category"), PinType.PinValueType.TerminalCategory.ToString());
		Terminal->SetStringField(TEXT("subcategory"), PinType.PinValueType.TerminalSubCategory.ToString());
		Terminal->SetStringField(TEXT("subobject"), PinType.PinValueType.TerminalSubCategoryObject.IsValid() ? PinType.PinValueType.TerminalSubCategoryObject->GetPathName() : FString());
		Terminal->SetBoolField(TEXT("const"), PinType.PinValueType.bTerminalIsConst);
		Descriptor->SetObjectField(TEXT("map_terminal_type"), Terminal);
	}
	return Descriptor;
}

FString FCortexGraphPatchOps::CanonicalPinSignature(const TSharedPtr<FJsonObject>& Descriptor)
{
	if (!Descriptor.IsValid()) return FString();
	const TSharedPtr<FJsonObject>* TerminalPtr = nullptr;
	const bool bHasTerminal = Descriptor->TryGetObjectField(TEXT("map_terminal_type"), TerminalPtr)
		&& TerminalPtr && TerminalPtr->IsValid();
	FString Canonical = FString::Printf(TEXT("%s|dir=%d|cat=%s|sub=%s|subobj=%s|ref=%d|const=%d|container=%d"),
		*Descriptor->GetStringField(TEXT("name")),
		Descriptor->GetIntegerField(TEXT("direction")),
		*Descriptor->GetStringField(TEXT("category")),
		*Descriptor->GetStringField(TEXT("subcategory")),
		*Descriptor->GetStringField(TEXT("subobject")),
		Descriptor->GetBoolField(TEXT("reference")) ? 1 : 0,
		Descriptor->GetBoolField(TEXT("const")) ? 1 : 0,
		Descriptor->GetIntegerField(TEXT("container_type")));
	if (bHasTerminal)
	{
		Canonical += FString::Printf(TEXT("|term=%s,%s,%s,%d"),
			*(*TerminalPtr)->GetStringField(TEXT("category")),
			*(*TerminalPtr)->GetStringField(TEXT("subcategory")),
			*(*TerminalPtr)->GetStringField(TEXT("subobject")),
			(*TerminalPtr)->GetBoolField(TEXT("const")) ? 1 : 0);
	}
	return Canonical;
}

namespace
{
	TSharedPtr<FJsonObject> MakePatchPositionJson(const FIntPoint& Position)
	{
		TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetNumberField(TEXT("x"), Position.X);
		Object->SetNumberField(TEXT("y"), Position.Y);
		return Object;
	}
}

void FCortexGraphPatchOps::CreatePlanningScope(
	UBlueprint* Blueprint,
	const bool bImplementationIsEvent,
	UBlueprint*& OutPlanningBlueprint,
	UEdGraph*& OutPlanningGraph)
{
	OutPlanningBlueprint = nullptr;
	OutPlanningGraph = nullptr;
	if (!Blueprint)
	{
		return;
	}
	// The planning owner has the target's Blueprint class so an anim node's planned placement (pins it adds, extensions it
	// requests) runs exactly as on apply, against this transient owner instead of the real asset.
	OutPlanningBlueprint = NewObject<UBlueprint>(GetTransientPackage(),
		Blueprint->IsA<UAnimBlueprint>() ? UAnimBlueprint::StaticClass() : UBlueprint::StaticClass(), NAME_None, RF_Transient);
	// Guard against MarkBlueprintAsModified on this transient owner touching the real asset's GeneratedClass.
	OutPlanningBlueprint->Status = BS_BeingCreated;
	OutPlanningBlueprint->ParentClass = Blueprint->ParentClass;
	OutPlanningBlueprint->GeneratedClass = Blueprint->GeneratedClass;
	OutPlanningBlueprint->SkeletonGeneratedClass = Blueprint->SkeletonGeneratedClass;
	OutPlanningGraph = NewObject<UEdGraph>(OutPlanningBlueprint, NAME_None, RF_Transient);
	OutPlanningGraph->Schema = UEdGraphSchema_K2::StaticClass();
	if (bImplementationIsEvent)
	{
		OutPlanningBlueprint->UbergraphPages.Add(OutPlanningGraph);
	}
	else
	{
		OutPlanningBlueprint->FunctionGraphs.Add(OutPlanningGraph);
	}
}

bool FCortexGraphPatchOps::Preflight(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& Params,
	FCortexGraphPreparedPatch& OutPrepared,
	FCortexCommandResult& OutError)
{
	return Preflight(Blueprint, Params, FCortexGraphPatchInternalOptions(), OutPrepared, OutError);
}

bool FCortexGraphPatchOps::Preflight(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& Params,
	const FCortexGraphPatchInternalOptions& Options,
	FCortexGraphPreparedPatch& OutPrepared,
	FCortexCommandResult& OutError)
{
	OutPrepared = FCortexGraphPreparedPatch();
	OutError = FCortexCommandResult();
	OutPrepared.TransactionLabel = Options.TransactionLabel;
	if (!Blueprint)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, TEXT("Blueprint is null"));
		return false;
	}
	if (!Params.IsValid())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Params object is required"));
		return false;
	}
	const FString CanonicalRequest = CanonicalObject(Params);
	FTCHARToUTF8 RequestUtf8(*CanonicalRequest);
	if (RequestUtf8.Length() > MaxRequestSize)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::LimitExceeded, TEXT("normalized request exceeds max_request_size_bytes=65536"));
		return false;
	}
	TSet<FString> AllowedRequestFields = {
		TEXT("asset_path"), TEXT("target"), TEXT("patch_id"), TEXT("expected_fingerprint"), TEXT("nodes"),
		TEXT("connections"), TEXT("disconnect"), TEXT("pin_updates"), TEXT("dry_run"), TEXT("compile"),
		TEXT("save"), TEXT("allow_noop"), TEXT("expected_validation_hash"), TEXT("migration"), TEXT("layout") };
	if (Options.bAllowNodeRemoval)
	{
		AllowedRequestFields.Add(TEXT("remove_nodes"));
	}
	if (!HasOnlyFields(Params, AllowedRequestFields, OutError, TEXT("patch request"))) return false;
	FString AssetPath;
	// Both spellings every Blueprint command accepts name the asset: the package path (/Game/X/BP_A) and the object path (/Game/X/BP_A.BP_A).
	if (!ReadRequiredString(Params, TEXT("asset_path"), AssetPath, OutError)
		|| (AssetPath != Blueprint->GetPathName() && AssetPath != Blueprint->GetOutermost()->GetName()))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path does not identify the supplied Blueprint"));
		return false;
	}
	// The patch route applies the same normalized writable-content-root policy as every other graph
	// mutator, sourced from the one shared authority, before it plans anything. A resolvable target
	// under a mount the policy excludes is refused at preview and at apply, so an approval token can
	// never reach the mutation coordinator for it. The policy message names the offending root.
	{
		FString RootPolicyError;
		if (!FCortexEditorUtils::IsWritableMountedContentPath(
			FPackageName::ObjectPathToPackageName(AssetPath), RootPolicyError))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, RootPolicyError);
			return false;
		}
	}
	if (!Params->HasField(TEXT("patch_id")))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("patch_id is required"));
		return false;
	}
	FGuid PatchGuid;
	if (!ParseGuidField(Params, TEXT("patch_id"), PatchGuid, OutError)) return false;
	OutPrepared.PatchId = PatchGuid.ToString(EGuidFormats::DigitsWithHyphensInBraces);

	bool bDryRun = true, bCompile = true, bSave = false, bAllowNoop = false;
	if (!ReadStrictBool(Params, TEXT("dry_run"), true, bDryRun, OutError) || !ReadStrictBool(Params, TEXT("compile"), true, bCompile, OutError) || !ReadStrictBool(Params, TEXT("save"), false, bSave, OutError) || !ReadStrictBool(Params, TEXT("allow_noop"), false, bAllowNoop, OutError)) return false;
	bool bMakeRoom = false;
	TSharedPtr<FJsonObject> NormalizedLayout;
	if (Params->HasField(TEXT("layout")))
	{
		if (Params->HasField(TEXT("migration")))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("layout is authoring-shell only"));
			return false;
		}
		const TSharedPtr<FJsonObject>* LayoutPtr = nullptr;
		if (!Params->TryGetObjectField(TEXT("layout"), LayoutPtr) || !LayoutPtr || !LayoutPtr->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("layout must be an object {make_room?}"));
			return false;
		}
		if (!HasOnlyFields(*LayoutPtr, { TEXT("make_room") }, OutError, TEXT("layout"))) return false;
		if (!ReadStrictBool(*LayoutPtr, TEXT("make_room"), false, bMakeRoom, OutError)) return false;
		NormalizedLayout = MakeShared<FJsonObject>();
		NormalizedLayout->SetBoolField(TEXT("make_room"), bMakeRoom);
	}
	OutPrepared.bDryRun = bDryRun;
	OutPrepared.bCompile = bCompile;
	OutPrepared.bSave = bSave;
	if (bDryRun && bSave)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Preview must use save=false"));
		return false;
	}
	if (!bDryRun && bSave && !bCompile)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("save=true requires compile=true"));
		return false;
	}
	if (bSave && Blueprint->GetOutermost()->IsDirty())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::DirtyEditorState, TEXT("save=true requires a clean starting package"));
		return false;
	}
	if (bDryRun && Params->HasField(TEXT("expected_validation_hash")))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("expected_validation_hash is only valid for apply"));
		return false;
	}
	const bool bInternalOptions = Options.bAllowExplicitNodeGuids || Options.bAllowNodeRemoval || Options.bPreviewCompile;
	if (!bDryRun && !bInternalOptions)
	{
		FString ExpectedToken;
		if (!Params->TryGetStringField(TEXT("expected_validation_hash"), ExpectedToken) || ExpectedToken.IsEmpty())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::StalePrecondition, TEXT("Apply requires expected_validation_hash from a preview"));
			return false;
		}
	}

	const TSharedPtr<FJsonObject>* FingerprintPtr = nullptr;
	if (!Params->TryGetObjectField(TEXT("expected_fingerprint"), FingerprintPtr) || !FingerprintPtr || !FingerprintPtr->IsValid())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("expected_fingerprint must be an object"));
		return false;
	}
	OutPrepared.FingerprintBefore = FCortexGraphPatchState::ComputeFingerprint(Blueprint);
	if (!FCortexGraphPatchState::ValidatePrecondition(*FingerprintPtr, OutPrepared.FingerprintBefore, OutError)) return false;

	// The migration shell shares the envelope, the flags, the fingerprint guard and the validation
	// token with authoring, but never the authoring arrays: a request selects exactly one shell.
	const TSharedPtr<FJsonObject>* MigrationPtr = nullptr;
	if (Params->HasField(TEXT("migration")))
	{
		if (!Params->TryGetObjectField(TEXT("migration"), MigrationPtr) || !MigrationPtr || !MigrationPtr->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("migration must be an object"));
			return false;
		}
		for (const TCHAR* AuthoringField : { TEXT("nodes"), TEXT("connections"), TEXT("disconnect"), TEXT("pin_updates"), TEXT("remove_nodes") })
		{
			if (!Params->HasField(AuthoringField)) continue;
			const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
			if (!Params->TryGetArrayField(AuthoringField, Array) || !Array)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("%s must be an array"), AuthoringField));
				return false;
			}
			if (Array->Num() > 0)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("migration cannot be combined with a non-empty '%s' array; a migration request carries no authoring nodes, connections or pin_updates"), AuthoringField));
				return false;
			}
		}
	}
	if (MigrationPtr != nullptr)
	{
		// The graph-wide node scan refusal carries its observed count and completeness, and the prune
		// shell's refusal contract (INVALID_OPERATION) applies here as well as to its own scan.
		FString MigrationOp;
		(*MigrationPtr)->TryGetStringField(TEXT("op"), MigrationOp);
		int32 MigrationScannedNodes = 0;
		if (!CountBlueprintNodesBounded(Blueprint, MigrationScannedNodes))
		{
			OutError = MakeNodeScanRefusal(MigrationOp, MigrationScannedNodes);
			return false;
		}
		if (!MigrationOp.IsEmpty() && MigrationOp != TEXT("replace_entry"))
		{
			const bool bIsTransferOp = MigrationOp == TEXT("copy_subgraph") || MigrationOp == TEXT("move_subgraph");
			const bool bIsPruneOp = MigrationOp == TEXT("prune_island");
			const bool bIsRetireOp = MigrationOp == TEXT("retire_entries");
			const bool bIsCallOutputOp = MigrationOp == TEXT("replace_call_output");
			const bool bIsInterfaceOp = MigrationOp == TEXT("replace_interface");
			const bool bIsRetargetOp = MigrationOp == TEXT("retarget_calls");
			if (!bIsTransferOp && !bIsPruneOp && !bIsRetireOp && !bIsCallOutputOp && !bIsInterfaceOp && !bIsRetargetOp)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::UnsupportedOperation,
					FString::Printf(TEXT("Unsupported migration operation '%s'; the published migration operations are replace_entry, copy_subgraph, move_subgraph, prune_island, retire_entries, replace_call_output, replace_interface and retarget_calls"), *MigrationOp));
				return false;
			}
			if (bIsRetargetOp)
			{
				// The call retargeting addresses every graph of the Blueprint through the discovered sites, so the
				// implementation target of `replace_entry` must be absent instead of ignored.
				if (Params->HasField(TEXT("target")))
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("a retarget_calls request addresses every graph through the sites it discovers; 'target' must be absent"));
					return false;
				}
				FCortexGraphMigrationRetargetPlan RetargetPlan;
				if (!FCortexGraphRetargetOps::PlanRetarget(Blueprint, *MigrationPtr, OutPrepared.PatchId, RetargetPlan, OutError))
				{
					return false;
				}
				if (!bDryRun && RetargetPlan.bAwaitingApproval)
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("a retarget_calls apply requires the migration.sites of the preview; the preview that published the site inventory must be reviewed before anything is retargeted"));
					return false;
				}
				if (!bDryRun && RetargetPlan.HasBlockedSite())
				{
					FString FirstBlocked;
					for (const FCortexGraphRetargetSite& Site : RetargetPlan.Sites)
					{
						if (!Site.Blocked.IsEmpty())
						{
							FirstBlocked = FString::Printf(TEXT("%s (%s): %s"), *Site.NodeGuid, *Site.Kind, *Site.Blocked);
							break;
						}
					}
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
						FString::Printf(TEXT("the retarget_calls plan has blocked sites and is refused without changing the asset; first blocked site %s"), *FirstBlocked));
					return false;
				}
				OutPrepared.RetargetPlan = RetargetPlan.ToJson();
				OutPrepared.bHasEntryNode = false;
				OutPrepared.GraphGuid = RetargetPlan.Sites[0].GraphGuid;
				OutPrepared.SubgraphPath = RetargetPlan.Sites[0].SubgraphPath;
				for (const FCortexGraphRetargetSite& Site : RetargetPlan.Sites)
				{
					FGuid Replacement;
					if (!Site.ReplacementGuid.IsEmpty() && FGuid::Parse(Site.ReplacementGuid, Replacement))
					{
						OutPrepared.NodeGuidByClientId.Add(FString(TEXT("retarget:")) + Site.NodeGuid, Replacement);
						OutPrepared.PlannedNodeIds.Add(FString(TEXT("retarget:")) + Site.NodeGuid);
					}
				}
				// A preview that only publishes the site inventory has nothing to apply.
				OutPrepared.bFullyReused = RetargetPlan.bAwaitingApproval;
				OutPrepared.bChanged = !OutPrepared.bFullyReused;

				TSharedPtr<FJsonObject> Normalized = MakeShared<FJsonObject>();
				Normalized->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
				Normalized->SetStringField(TEXT("patch_id"), OutPrepared.PatchId);
				Normalized->SetObjectField(TEXT("expected_fingerprint"), OutPrepared.FingerprintBefore);
				Normalized->SetArrayField(TEXT("nodes"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetArrayField(TEXT("pin_updates"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetBoolField(TEXT("compile"), bCompile);
				Normalized->SetObjectField(TEXT("migration"), OutPrepared.RetargetPlan);
				OutPrepared.NormalizedRequest = Normalized;

				OutPrepared.ValidationHash = ComputePatchValidationHash(Normalized, OutPrepared.FingerprintBefore);
				// Whether the request carried the reviewed sites is not part of the intent the hash binds: the preview that
				// publishes the inventory and the apply that echoes it must agree on one hash.
				OutPrepared.RetargetPlan->SetBoolField(TEXT("awaiting_approval"), RetargetPlan.bAwaitingApproval);

				if (!bDryRun && !VerifyExpectedPatchValidationHash(Params, OutPrepared.ValidationHash, OutError))
				{
					return false;
				}
				return true;
			}
			if (bIsInterfaceOp)
			{
				// The interface swap addresses the whole Blueprint inside the migration object, so the
				// implementation target of `replace_entry` must be absent instead of ignored.
				if (Params->HasField(TEXT("target")))
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("a replace_interface request addresses the whole Blueprint through migration; 'target' must be absent"));
					return false;
				}
				FCortexGraphMigrationInterfacePlan InterfacePlan;
				bool bInterfaceReused = false;
				if (!FCortexGraphInterfaceMigration::PlanInterfaceReplacement(
					Blueprint, *MigrationPtr, OutPrepared.PatchId, InterfacePlan, bInterfaceReused, OutError))
				{
					return false;
				}
				OutPrepared.InterfacePlan = InterfacePlan.ToJson();
				OutPrepared.bHasEntryNode = false;
				if (InterfacePlan.Functions.Num() > 0)
				{
					OutPrepared.GraphGuid = InterfacePlan.Functions[0].SourceGraphGuid;
				}
				for (const FCortexGraphInterfaceFunctionPlan& Function : InterfacePlan.Functions)
				{
					FGuid EntryIdentity;
					FGuid ResultIdentity;
					FGuid::Parse(Function.EntryIdentity, EntryIdentity);
					FGuid::Parse(Function.ResultIdentity, ResultIdentity);
					OutPrepared.NodeGuidByClientId.Add(TEXT("entry:") + Function.To, EntryIdentity);
					OutPrepared.PlannedNodeIds.Add(TEXT("entry:") + Function.To);
					if (!Function.bToIsEvent && Function.bToHasResult)
					{
						OutPrepared.NodeGuidByClientId.Add(TEXT("result:") + Function.To, ResultIdentity);
						OutPrepared.PlannedNodeIds.Add(TEXT("result:") + Function.To);
					}
					if (bInterfaceReused)
					{
						OutPrepared.ReusedClientIds.Add(TEXT("entry:") + Function.To);
					}
				}
				OutPrepared.bFullyReused = bInterfaceReused;
				OutPrepared.bChanged = !bInterfaceReused;

				TSharedPtr<FJsonObject> Normalized = MakeShared<FJsonObject>();
				Normalized->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
				Normalized->SetStringField(TEXT("patch_id"), OutPrepared.PatchId);
				Normalized->SetObjectField(TEXT("expected_fingerprint"), OutPrepared.FingerprintBefore);
				Normalized->SetArrayField(TEXT("nodes"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetArrayField(TEXT("pin_updates"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetBoolField(TEXT("compile"), bCompile);
				Normalized->SetObjectField(TEXT("migration"), OutPrepared.InterfacePlan);
				OutPrepared.NormalizedRequest = Normalized;

				OutPrepared.ValidationHash = ComputePatchValidationHash(Normalized, OutPrepared.FingerprintBefore);

				if (!bDryRun && !VerifyExpectedPatchValidationHash(Params, OutPrepared.ValidationHash, OutError))
				{
					return false;
				}
				return true;
			}
			if (bIsCallOutputOp)
			{
				// The orphan-output repair addresses its one graph inside the migration object, so the
				// implementation target of `replace_entry` must be absent instead of ignored.
				if (Params->HasField(TEXT("target")))
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("a replace_call_output request addresses its graph through migration.source; 'target' must be absent"));
					return false;
				}
				FCortexGraphMigrationCallOutputPlan CallOutputPlan;
				bool bCallOutputReused = false;
				if (!FCortexGraphMigrationOps::PlanCallOutput(
					Blueprint, *MigrationPtr, CallOutputPlan, bCallOutputReused, OutError))
				{
					return false;
				}
				if (!bDryRun && CallOutputPlan.bAwaitingApproval)
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("a replace_call_output apply requires the migration.edges of the preview; the preview that published the consumer set must be reviewed before anything is rewired"));
					return false;
				}
				OutPrepared.RewirePlan = CallOutputPlan.ToJson();
				OutPrepared.GraphGuid = CallOutputPlan.GraphGuid;
				OutPrepared.SubgraphPath = CallOutputPlan.SubgraphPath;
				OutPrepared.bHasEntryNode = false;
				// A published-inventory preview has nothing to apply, and a reconciled replay has nothing
				// left to rewire: both are change-free without being a reuse of created identities.
				OutPrepared.bFullyReused = bCallOutputReused || CallOutputPlan.bAwaitingApproval;
				OutPrepared.bChanged = !OutPrepared.bFullyReused;
				OutPrepared.bReplayedWithAbsentSource = bCallOutputReused;

				TSharedPtr<FJsonObject> Normalized = MakeShared<FJsonObject>();
				Normalized->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
				Normalized->SetStringField(TEXT("patch_id"), OutPrepared.PatchId);
				Normalized->SetObjectField(TEXT("expected_fingerprint"), OutPrepared.FingerprintBefore);
				Normalized->SetArrayField(TEXT("nodes"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetArrayField(TEXT("pin_updates"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetObjectField(TEXT("migration"), OutPrepared.RewirePlan);
				TSharedPtr<FJsonObject> CallOutputLocator = MakeShared<FJsonObject>();
				CallOutputLocator->SetStringField(TEXT("graph_guid"), CallOutputPlan.GraphGuid);
				if (!CallOutputPlan.SubgraphPath.IsEmpty())
				{
					CallOutputLocator->SetStringField(TEXT("subgraph_path"), CallOutputPlan.SubgraphPath);
				}
				TSharedPtr<FJsonObject> NormalizedTarget = MakeShared<FJsonObject>();
				NormalizedTarget->SetObjectField(TEXT("graph_ref"), CallOutputLocator);
				Normalized->SetObjectField(TEXT("target"), NormalizedTarget);
				OutPrepared.NormalizedRequest = Normalized;

				// awaiting_approval separates the publish-only preview from the review-carrying request; it is a
				// plan phase, not the caller's intent. Normalizing it out lets the first preview's token accept the
				// apply that echoes exactly the published edge set (the apply still re-verifies that set natively).
				TSharedPtr<FJsonObject> HashPlan = MakeShared<FJsonObject>();
				HashPlan->Values = OutPrepared.RewirePlan->Values;
				HashPlan->SetBoolField(TEXT("awaiting_approval"), false);
				TSharedPtr<FJsonObject> HashNormalized = MakeShared<FJsonObject>();
				HashNormalized->Values = Normalized->Values;
				HashNormalized->SetObjectField(TEXT("migration"), HashPlan);
				OutPrepared.ValidationHash = ComputePatchValidationHash(HashNormalized, OutPrepared.FingerprintBefore);

				if (!bDryRun && !VerifyExpectedPatchValidationHash(Params, OutPrepared.ValidationHash, OutError))
				{
					return false;
				}
				return true;
			}
			if (bIsRetireOp)
			{
				if (Params->HasField(TEXT("target")))
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("a retire_entries request addresses its graph through migration.source; 'target' must be absent"));
					return false;
				}
				FCortexGraphMigrationRetirePlan RetirementPlan;
				bool bRetireReused = false;
				if (!FCortexGraphMigrationOps::PlanRetirement(
					Blueprint, *MigrationPtr, RetirementPlan, bRetireReused, OutError))
				{
					return false;
				}
				if (!bDryRun && RetirementPlan.bAwaitingApproval)
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("a retire_entries apply requires the migration.approved_node_guids of the preview; the preview that published the removable set must be approved before anything is deleted"));
					return false;
				}
				OutPrepared.RetirementPlan = RetirementPlan.ToJson();
				OutPrepared.GraphGuid = RetirementPlan.GraphGuid;
				OutPrepared.bHasEntryNode = false;
				OutPrepared.bFullyReused = bRetireReused || RetirementPlan.bAwaitingApproval;
				OutPrepared.bChanged = !OutPrepared.bFullyReused;
				OutPrepared.bReplayedWithAbsentSource = bRetireReused;

				TSharedPtr<FJsonObject> Normalized = MakeShared<FJsonObject>();
				Normalized->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
				Normalized->SetStringField(TEXT("patch_id"), OutPrepared.PatchId);
				Normalized->SetObjectField(TEXT("expected_fingerprint"), OutPrepared.FingerprintBefore);
				Normalized->SetArrayField(TEXT("nodes"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetArrayField(TEXT("pin_updates"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetObjectField(TEXT("migration"), OutPrepared.RetirementPlan);
				TSharedPtr<FJsonObject> RetirementLocator = MakeShared<FJsonObject>();
				RetirementLocator->SetStringField(TEXT("graph_guid"), RetirementPlan.GraphGuid);
				TSharedPtr<FJsonObject> NormalizedTarget = MakeShared<FJsonObject>();
				NormalizedTarget->SetObjectField(TEXT("graph_ref"), RetirementLocator);
				Normalized->SetObjectField(TEXT("target"), NormalizedTarget);
				OutPrepared.NormalizedRequest = Normalized;

				OutPrepared.ValidationHash = ComputePatchValidationHash(Normalized, OutPrepared.FingerprintBefore);

				if (!bDryRun && !VerifyExpectedPatchValidationHash(Params, OutPrepared.ValidationHash, OutError))
				{
					return false;
				}
				return true;
			}
			if (bIsPruneOp)
			{
				// The prune shell addresses its one graph inside the migration object, so the
				// implementation target of `replace_entry` must be absent instead of ignored.
				if (Params->HasField(TEXT("target")))
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("a prune_island request addresses its graph through migration.source; 'target' must be absent"));
					return false;
				}
				FCortexGraphMigrationPrunePlan PrunePlan;
				bool bPruneReused = false;
				if (!FCortexGraphMigrationOps::PlanPrune(Blueprint, *MigrationPtr, PrunePlan, bPruneReused, OutError))
				{
					return false;
				}
				if (!bDryRun && PrunePlan.bAwaitingApproval)
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("a prune_island apply requires the migration.approved_node_guids of the preview; the preview that published the removable set must be approved before anything is deleted"));
					return false;
				}
				OutPrepared.PrunePlan = PrunePlan.ToJson();
				OutPrepared.GraphGuid = PrunePlan.GraphGuid;
				OutPrepared.SubgraphPath = PrunePlan.SubgraphPath;
				FGuid PruneEntryGuid;
				FGuid::Parse(PrunePlan.EntryNodeGuid, PruneEntryGuid);
				OutPrepared.EntryNodeGuid = PruneEntryGuid;
				OutPrepared.bHasEntryNode = true;
				// A partition-only preview has nothing to apply, and a reconciled replay has nothing
				// left to remove: both are change-free without being a reuse of created identities.
				OutPrepared.bFullyReused = bPruneReused || PrunePlan.bAwaitingApproval;
				OutPrepared.bChanged = !OutPrepared.bFullyReused;

				TSharedPtr<FJsonObject> Normalized = MakeShared<FJsonObject>();
				Normalized->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
				Normalized->SetStringField(TEXT("patch_id"), OutPrepared.PatchId);
				Normalized->SetObjectField(TEXT("expected_fingerprint"), OutPrepared.FingerprintBefore);
				Normalized->SetArrayField(TEXT("nodes"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetArrayField(TEXT("pin_updates"), TArray<TSharedPtr<FJsonValue>>());
				Normalized->SetObjectField(TEXT("migration"), OutPrepared.PrunePlan);
				TSharedPtr<FJsonObject> PruneLocator = MakeShared<FJsonObject>();
				PruneLocator->SetStringField(TEXT("graph_guid"), PrunePlan.GraphGuid);
				if (!PrunePlan.SubgraphPath.IsEmpty())
				{
					PruneLocator->SetStringField(TEXT("subgraph_path"), PrunePlan.SubgraphPath);
				}
				TSharedPtr<FJsonObject> NormalizedTarget = MakeShared<FJsonObject>();
				NormalizedTarget->SetObjectField(TEXT("graph_ref"), PruneLocator);
				Normalized->SetObjectField(TEXT("target"), NormalizedTarget);
				OutPrepared.NormalizedRequest = Normalized;

				OutPrepared.ValidationHash = ComputePatchValidationHash(Normalized, OutPrepared.FingerprintBefore);

				if (!bDryRun && !VerifyExpectedPatchValidationHash(Params, OutPrepared.ValidationHash, OutError))
				{
					return false;
				}
				return true;
			}
			// The transfer shell addresses its two graphs inside the migration object, so the
			// implementation target of `replace_entry` must be absent instead of ignored.
			if (Params->HasField(TEXT("target")))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("a %s request addresses its graphs through migration.source and migration.destination; 'target' must be absent"), *MigrationOp));
				return false;
			}
			FCortexGraphMigrationTransferPlan TransferPlan;
			bool bTransferReused = false;
			if (!FCortexGraphMigrationOps::PlanTransfer(Blueprint, *MigrationPtr, OutPrepared.PatchId,
				TransferPlan, bTransferReused, OutError))
			{
				return false;
			}
			OutPrepared.TransferPlan = TransferPlan.ToJson();
			OutPrepared.GraphGuid = TransferPlan.DestinationGraphGuid;
			OutPrepared.SubgraphPath = TransferPlan.DestinationSubgraphPath;
			for (const FCortexGraphTransferNode& Node : TransferPlan.Nodes)
			{
				FGuid DestinationGuid;
				FGuid::Parse(Node.DestinationGuid, DestinationGuid);
				OutPrepared.NodeGuidByClientId.Add(Node.SourceGuid, DestinationGuid);
				OutPrepared.PlannedNodeIds.Add(Node.SourceGuid);
			}
			OutPrepared.bFullyReused = bTransferReused;
			if (bTransferReused)
			{
				for (const FCortexGraphTransferNode& Node : TransferPlan.Nodes)
				{
					OutPrepared.ReusedClientIds.Add(Node.SourceGuid);
				}
			}
			OutPrepared.bChanged = !bTransferReused;

			TSharedPtr<FJsonObject> Normalized = MakeShared<FJsonObject>();
			Normalized->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
			Normalized->SetStringField(TEXT("patch_id"), OutPrepared.PatchId);
			Normalized->SetObjectField(TEXT("expected_fingerprint"), OutPrepared.FingerprintBefore);
			Normalized->SetArrayField(TEXT("nodes"), TArray<TSharedPtr<FJsonValue>>());
			Normalized->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
			Normalized->SetArrayField(TEXT("pin_updates"), TArray<TSharedPtr<FJsonValue>>());
			Normalized->SetObjectField(TEXT("migration"), OutPrepared.TransferPlan);
			TSharedPtr<FJsonObject> DestinationLocator = MakeShared<FJsonObject>();
			DestinationLocator->SetStringField(TEXT("graph_guid"), TransferPlan.DestinationGraphGuid);
			if (!TransferPlan.DestinationSubgraphPath.IsEmpty())
			{
				DestinationLocator->SetStringField(TEXT("subgraph_path"), TransferPlan.DestinationSubgraphPath);
			}
			TSharedPtr<FJsonObject> NormalizedTarget = MakeShared<FJsonObject>();
			NormalizedTarget->SetObjectField(TEXT("graph_ref"), DestinationLocator);
			Normalized->SetObjectField(TEXT("target"), NormalizedTarget);
			OutPrepared.NormalizedRequest = Normalized;

			OutPrepared.ValidationHash = ComputePatchValidationHash(Normalized, OutPrepared.FingerprintBefore);

			if (!bDryRun && !VerifyExpectedPatchValidationHash(Params, OutPrepared.ValidationHash, OutError))
			{
				return false;
			}
			return true;
		}
		// The target shape is validated here without resolving the declaration: eligibility (and so
		// the shadowing-member policy) belongs to the migration planner, which reports a same-named
		// app member as this operation's own conflict instead of the generic implementation conflict.
		const TSharedPtr<FJsonObject>* MigrationTargetPtr = nullptr;
		if (!Params->TryGetObjectField(TEXT("target"), MigrationTargetPtr) || !MigrationTargetPtr || !MigrationTargetPtr->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("target must be an object"));
			return false;
		}
		TSharedPtr<FJsonObject> MigrationTarget = *MigrationTargetPtr;
		if (!HasOnlyFields(MigrationTarget, { TEXT("graph_ref"), TEXT("implementation") }, OutError, TEXT("target"))) return false;
		if (MigrationTarget->HasField(TEXT("graph_ref")) || !MigrationTarget->HasField(TEXT("implementation")))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
				TEXT("migration requires an implementation target declaring the inherited implementation the entry must become"));
			return false;
		}
		const TSharedPtr<FJsonObject>* ImplementationSelector = nullptr;
		if (!MigrationTarget->TryGetObjectField(TEXT("implementation"), ImplementationSelector)
			|| !ImplementationSelector || !ImplementationSelector->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("target.implementation must be an object"));
			return false;
		}
		if (!HasOnlyFields(*ImplementationSelector, { TEXT("owner_class"), TEXT("function_name"), TEXT("call_kind") }, OutError, TEXT("target.implementation"))) return false;
		FCortexGraphMigrationIdentity Identity;
		Identity.EntryGuid = FCortexGraphPatchOps::DeriveNodeGuid(OutPrepared.PatchId, TEXT("entry"));
		Identity.ResultGuid = FCortexGraphPatchOps::DeriveNodeGuid(OutPrepared.PatchId, TEXT("result"));
		FCortexGraphMigrationPlan MigrationPlan;
		bool bMigrationReused = false;
		if (!FCortexGraphMigrationOps::Plan(Blueprint, *MigrationPtr, ImplementationSelector ? *ImplementationSelector : nullptr,
			Identity, MigrationPlan, bMigrationReused, OutError))
		{
			return false;
		}
		OutPrepared.GraphGuid = MigrationPlan.GraphGuid;
		OutPrepared.SubgraphPath = MigrationPlan.SubgraphPath;
		OutPrepared.NodeGuidByClientId.Add(TEXT("entry"), MigrationPlan.Identity.EntryGuid);
		if (MigrationPlan.HasResultTerminator())
		{
			OutPrepared.NodeGuidByClientId.Add(TEXT("result"), MigrationPlan.Identity.ResultGuid);
		}
		OutPrepared.EntryNodeGuid = MigrationPlan.Identity.EntryGuid;
		OutPrepared.bHasEntryNode = true;
		OutPrepared.PlannedNodeIds.Add(TEXT("entry"));
		if (MigrationPlan.HasResultTerminator()) OutPrepared.PlannedNodeIds.Add(TEXT("result"));
		OutPrepared.MigrationPlan = MigrationPlan.ToJson();

		TSharedPtr<FJsonObject> Normalized = MakeShared<FJsonObject>();
		Normalized->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Normalized->SetStringField(TEXT("patch_id"), OutPrepared.PatchId);
		Normalized->SetObjectField(TEXT("target"), MigrationTarget);
		Normalized->SetObjectField(TEXT("expected_fingerprint"), OutPrepared.FingerprintBefore);
		TArray<TSharedPtr<FJsonValue>> NormalizedNodes;
		if (MigrationPlan.NormalizedNode.IsValid())
		{
			NormalizedNodes.Add(MakeShared<FJsonValueObject>(MigrationPlan.NormalizedNode));
		}
		Normalized->SetArrayField(TEXT("nodes"), NormalizedNodes);
		Normalized->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
		Normalized->SetArrayField(TEXT("pin_updates"), TArray<TSharedPtr<FJsonValue>>());
		Normalized->SetBoolField(TEXT("compile"), bCompile);
		Normalized->SetBoolField(TEXT("allow_noop"), bAllowNoop);
		Normalized->SetObjectField(TEXT("resolved_symbol"),
			MigrationPlan.ResolvedSymbol.IsValid() ? MigrationPlan.ResolvedSymbol : MakeShared<FJsonObject>());
		Normalized->SetObjectField(TEXT("migration"), OutPrepared.MigrationPlan);
		OutPrepared.NormalizedRequest = Normalized;

		if (bMigrationReused)
		{
			// A complete reuse is an idempotent replay: the whole planned intent and the replacement
			// must already match the live asset before this request may claim no work is needed.
			FString ReuseFailure;
			if (!ComparePlannedIntentAgainstNative(
				Blueprint, OutPrepared, MakePreparedLocators(OutPrepared), false, false, ReuseFailure))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("the existing deterministic replacement identity does not match the planned intent: %s"), *ReuseFailure));
				return false;
			}
			if (!FCortexGraphMigrationOps::VerifyReplacementAgainstNative(
				Blueprint, MigrationPlan, false, false, ReuseFailure))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("the existing deterministic replacement identity does not match the planned replace_entry: %s"), *ReuseFailure));
				return false;
			}
			OutPrepared.ReusedClientIds.Add(TEXT("entry"));
			if (MigrationPlan.HasResultTerminator()) OutPrepared.ReusedClientIds.Add(TEXT("result"));
			OutPrepared.bFullyReused = true;
		}
		OutPrepared.bChanged = !OutPrepared.bFullyReused;
		OutPrepared.bReplayedWithAbsentSource = MigrationPlan.bReplayedWithAbsentSource;

		OutPrepared.ValidationHash = ComputePatchValidationHash(Normalized, OutPrepared.FingerprintBefore);

		if (!bDryRun && !VerifyExpectedPatchValidationHash(Params, OutPrepared.ValidationHash, OutError))
		{
			return false;
		}
		return true;
	}

	TSharedPtr<FJsonObject> Target;
	UEdGraph* TargetGraph = nullptr;
	TSharedPtr<FJsonObject> SymbolJson;
	bool bImplementationWouldCreate = false;
	bool bImplementationIsEvent = false;
	bool bImplementationHasParentCall = false;
	int32 AuthoringScannedNodes = 0;
	if (!CountBlueprintNodesBounded(Blueprint, AuthoringScannedNodes))
	{
		OutError = MakeNodeScanRefusal(TEXT(""), AuthoringScannedNodes);
		return false;
	}
	if (!ParseTarget(Blueprint, Params, Target, TargetGraph, SymbolJson, bImplementationWouldCreate, bImplementationIsEvent, bImplementationHasParentCall, OutError)) return false;
	if (TargetGraph)
	{
		const TSharedPtr<FJsonObject>* RefPtr = nullptr;
		Target->TryGetObjectField(TEXT("graph_ref"), RefPtr);
		if (RefPtr && RefPtr->IsValid())
		{
			FGuid GraphGuid;
			if (!ParseGuidField(*RefPtr, TEXT("graph_guid"), GraphGuid, OutError)) return false;
			OutPrepared.GraphGuid = GraphGuid.ToString();
			(*RefPtr)->TryGetStringField(TEXT("subgraph_path"), OutPrepared.SubgraphPath);
		}
		else
		{
			// An implementation target writes into the graph that already owns the entry, so its
			// durable graph locator is known before the first mutation.
			OutPrepared.GraphGuid = TargetGraph->GraphGuid.ToString();
		}
	}

	const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
	if (!Params->TryGetArrayField(TEXT("nodes"), Nodes) || !Nodes)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("nodes must be an array"));
		return false;
	}
	if (Nodes->Num() > MaxNodes)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::LimitExceeded, TEXT("nodes exceeds max_nodes=64"));
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* Connections = nullptr;
	if (!Params->TryGetArrayField(TEXT("connections"), Connections) || !Connections)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("connections must be an array"));
		return false;
	}
	if (Connections->Num() > MaxEdges)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::LimitExceeded, TEXT("connections exceeds max_edges=256"));
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* Disconnects = nullptr;
	if (Params->HasField(TEXT("disconnect")))
	{
		if (!Params->TryGetArrayField(TEXT("disconnect"), Disconnects) || !Disconnects)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("disconnect must be an array"));
			return false;
		}
		if (Disconnects->Num() > MaxEdges)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::LimitExceeded, TEXT("disconnect exceeds max_edges=256"));
			return false;
		}
	}

	TArray<FGuid> RemoveNodeGuids;
	TArray<FString> RemoveNodeGuidStrings;
	TSet<FString> RemovedNodeGuidSet;
	if (Params->HasField(TEXT("remove_nodes")))
	{
		const TArray<TSharedPtr<FJsonValue>>* RemoveValues = nullptr;
		if (!Params->TryGetArrayField(TEXT("remove_nodes"), RemoveValues) || !RemoveValues)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("remove_nodes must be an array"));
			return false;
		}
		if (RemoveValues->Num() > MaxNodes)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::LimitExceeded, TEXT("remove_nodes exceeds max_nodes=64"));
			return false;
		}
		if (RemoveValues->Num() > 0)
		{
			if (!TargetGraph || !Target->HasField(TEXT("graph_ref")))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
					TEXT("remove_nodes requires a target.graph_ref authoring target"));
				return false;
			}
			for (const TSharedPtr<FJsonValue>& Value : *RemoveValues)
			{
				FString GuidText;
				if (!Value.IsValid() || !Value->TryGetString(GuidText) || GuidText.IsEmpty())
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("remove_nodes entries must be non-empty GUID strings"));
					return false;
				}
				FGuid Guid;
				if (!FGuid::Parse(GuidText, Guid) || !Guid.IsValid())
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Invalid remove_nodes GUID: '%s'"), *GuidText));
					return false;
				}
				const FString Canonical = Guid.ToString();
				if (RemovedNodeGuidSet.Contains(Canonical))
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Duplicate remove_nodes GUID: %s"), *Canonical));
					return false;
				}
				UEdGraphNode* TargetNode = nullptr;
				for (UEdGraphNode* Candidate : TargetGraph->Nodes)
				{
					if (Candidate && Candidate->NodeGuid == Guid)
					{
						TargetNode = Candidate;
						break;
					}
				}
				if (!TargetNode)
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::NodeNotFound,
						FString::Printf(TEXT("remove_nodes node %s was not found in the target graph"), *Canonical));
					return false;
				}
				if (!bCompile && FCortexGraphMigrationOps::RemovedNodeRequiresCompile(TargetNode))
				{
					OutPrepared.PlannedDiagnostics.Add(FString::Printf(
						TEXT("staged node removal: node %s was removed and the retained graph and authored state are verified, but the stale compiled artefact still references it until a successful compile; compile=true is required before this result is runtime-safe"),
						*Canonical));
				}
				FString BlockedReason;
				if (FCortexGraphMigrationOps::NodeRemovalBlockedReason(TargetNode, BlockedReason))
				{
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					Details->SetStringField(TEXT("reason"), TEXT("removal_blocked"));
					Details->SetStringField(TEXT("node_guid"), Canonical);
					Details->SetStringField(TEXT("blocked_reason"), BlockedReason);
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::UnsupportedOperation,
						FString::Printf(TEXT("Node %s cannot be removed: %s"), *Canonical, *BlockedReason), Details);
					return false;
				}
				RemovedNodeGuidSet.Add(Canonical);
				RemoveNodeGuidStrings.Add(Canonical);
				RemoveNodeGuids.Add(Guid);
			}
			RemoveNodeGuidStrings.Sort([](const FString& A, const FString& B) { return A.Compare(B, ESearchCase::CaseSensitive) < 0; });
			OutPrepared.RemoveNodeGuids = RemoveNodeGuids;
		}
	}

	TSharedPtr<FJsonObject> Normalized = MakeShared<FJsonObject>();
	Normalized->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Normalized->SetStringField(TEXT("patch_id"), OutPrepared.PatchId);
	Normalized->SetObjectField(TEXT("target"), Target);
	Normalized->SetObjectField(TEXT("expected_fingerprint"), OutPrepared.FingerprintBefore);
	if (RemoveNodeGuidStrings.Num() > 0)
	{
		TArray<TSharedPtr<FJsonValue>> RemovalValues;
		for (const FString& GuidText : RemoveNodeGuidStrings)
		{
			RemovalValues.Add(MakeShared<FJsonValueString>(GuidText));
		}
		Normalized->SetArrayField(TEXT("remove_nodes"), RemovalValues);
	}
	TArray<TSharedPtr<FJsonValue>> NormalizedNodes;
	TMap<FString, TSharedPtr<FJsonObject>> NormalizedNodeById;
	TArray<FCortexPatchPlacementNode> PlacementNodes;
	TArray<FCortexPatchPlacementEdge> PlacementConnections;
	TArray<FCortexPatchPlacementEdge> PlacementDisconnects;
	TSet<FString> ClientIds;
	/** Component/delegate pairs already planned in this request, so one patch cannot double-bind. */
	TSet<FString> PlannedBoundEventBindings;
	/** Owner of every derived GUID in this request, used to refuse intra-request collisions. */
	TMap<FGuid, FString> DerivedGuidOwners;
	/** Client ids whose deterministic node does not exist yet and must therefore be created. */
	TArray<FString> CreatedClientIds;
	TMap<FString, UEdGraphNode*> PlannedNodes;
	TMap<FString, TSet<FString>> DefaultPins;
	UBlueprint* PlanningBlueprint = nullptr;
	UEdGraph* PlanningGraph = nullptr;
	CreatePlanningScope(Blueprint, bImplementationIsEvent, PlanningBlueprint, PlanningGraph);
	bool bNeedsExistingModel = Params->HasField(TEXT("pin_updates")) || RemoveNodeGuids.Num() > 0;
	if (!bNeedsExistingModel)
	{
		for (const TSharedPtr<FJsonValue>& Value : *Connections)
		{
			const TSharedPtr<FJsonObject> Connection = Value->AsObject();
			const TSharedPtr<FJsonObject>* Endpoint = nullptr;
			if (Connection.IsValid()
				&& ((Connection->TryGetObjectField(TEXT("from"), Endpoint) && Endpoint && (*Endpoint)->HasField(TEXT("node_guid")))
					|| (Connection->TryGetObjectField(TEXT("to"), Endpoint) && Endpoint && (*Endpoint)->HasField(TEXT("node_guid")))))
			{
				bNeedsExistingModel = true;
				break;
			}
		}
	}
	if (!bNeedsExistingModel && Disconnects)
	{
		for (const TSharedPtr<FJsonValue>& Value : *Disconnects)
		{
			const TSharedPtr<FJsonObject> Disconnect = Value->AsObject();
			const TSharedPtr<FJsonObject>* Endpoint = nullptr;
			if (Disconnect.IsValid()
				&& ((Disconnect->TryGetObjectField(TEXT("from"), Endpoint) && Endpoint && (*Endpoint)->HasField(TEXT("node_guid")))
					|| (Disconnect->TryGetObjectField(TEXT("to"), Endpoint) && Endpoint && (*Endpoint)->HasField(TEXT("node_guid")))))
			{
				bNeedsExistingModel = true;
				break;
			}
		}
	}
	if (!bNeedsExistingModel && TargetGraph != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& Value : *Nodes)
		{
			const TSharedPtr<FJsonObject> NodeObj = Value.IsValid() ? Value->AsObject() : nullptr;
			FString NodeClassName;
			FName Family;
			UClass* ResolvedClass = nullptr;
			if (NodeObj.IsValid()
				&& NodeObj->TryGetStringField(TEXT("node_class"), NodeClassName)
				&& FCortexGraphNodeContract::ResolveFamily(NodeClassName, Family, ResolvedClass)
				&& ResolvedClass
				&& ResolvedClass->IsChildOf<UK2Node_FunctionResult>())
			{
				bNeedsExistingModel = true;
				break;
			}
		}
	}
	if (bNeedsExistingModel)
	{
		CloneExistingGraphIntoPlanningGraph(TargetGraph, PlanningGraph, PlannedNodes);
	}
	for (const FString& RemovedGuid : RemoveNodeGuidStrings)
	{
		if (UEdGraphNode* const* Clone = PlannedNodes.Find(RemovedGuid))
		{
			UEdGraphNode* RemovedClone = *Clone;
			PlannedNodes.Remove(RemovedGuid);
			if (RemovedClone)
			{
				RemovedClone->BreakAllNodeLinks();
				PlanningGraph->RemoveNode(RemovedClone);
			}
		}
	}
	const bool bImplementationTarget = Target->HasField(TEXT("implementation"));
	int32 PlannedResultCount = 0;
	int32 PlannedParentCallCount = 0;
	if (bImplementationTarget)
	{
		const TSharedPtr<FJsonObject>* SelectorPtr = nullptr;
		Target->TryGetObjectField(TEXT("implementation"), SelectorPtr);
		FCortexGraphImplementationPlan ImplementationPlan;
		if (!SelectorPtr || !SelectorPtr->IsValid() || !FCortexGraphImplementationOps::ValidateEligibility(Blueprint, *SelectorPtr, ImplementationPlan, OutError))
		{
			return false;
		}
		if (ImplementationPlan.ExistingEntryNode)
		{
			if (!PlannedNodes.Contains(ImplementationPlan.ExistingEntryNode->NodeGuid.ToString()))
			{
				CloneExistingGraphIntoPlanningGraph(TargetGraph, PlanningGraph, PlannedNodes);
			}
			UEdGraphNode* const* EntryClone = PlannedNodes.Find(ImplementationPlan.ExistingEntryNode->NodeGuid.ToString());
			if (!EntryClone)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Failed to model existing implementation entry node"));
				return false;
			}
			PlannedNodes.Add(TEXT("entry"), *EntryClone);
			OutPrepared.EntryNodeGuid = ImplementationPlan.ExistingEntryNode->NodeGuid;
			OutPrepared.bHasEntryNode = true;
		}
		else if (bImplementationIsEvent)
		{
			UK2Node_Event* EventNode = NewObject<UK2Node_Event>(PlanningGraph);
			EventNode->CreateNewGuid();
			EventNode->EventReference.SetExternalMember(ImplementationPlan.Function->GetFName(), ImplementationPlan.FunctionClass);
			EventNode->bOverrideFunction = true;
			EventNode->AllocateDefaultPins();
			PlanningGraph->AddNode(EventNode, false, false);
			PlannedNodes.Add(TEXT("entry"), EventNode);
		}
		else
		{
			// Plan through the engine path the apply uses (the class overload that EnsureForPatch reaches via
			// AddFunctionGraph(..., FunctionClass)), so a BlueprintCallable override carries its parent-call node and the
			// links the real graph will have. The terminators derive the function from the graph's name.
			PlanningGraph->Rename(*ImplementationPlan.Function->GetName(), nullptr, REN_DontCreateRedirectors | REN_NonTransactional);
			GetDefault<UEdGraphSchema_K2>()->CreateFunctionGraphTerminators(*PlanningGraph, ImplementationPlan.FunctionClass);
			for (UEdGraphNode* Node : PlanningGraph->Nodes)
			{
				if (Cast<UK2Node_FunctionEntry>(Node))
				{
					PlannedNodes.Add(TEXT("entry"), Node);
					break;
				}
			}
		}
		// Reserved locator `result`: the function result node of a function implementation. It is
		// addressable only when the graph has exactly one, so the locator never picks between several.
		UEdGraphNode* PlannedResultNode = nullptr;
		for (UEdGraphNode* Candidate : PlanningGraph->Nodes)
		{
			if (Cast<UK2Node_FunctionResult>(Candidate))
			{
				++PlannedResultCount;
				PlannedResultNode = Candidate;
			}
		}
		if (PlannedResultCount == 1)
		{
			PlannedNodes.Add(TEXT("result"), PlannedResultNode);
			if (ImplementationPlan.ExistingEntryNode)
			{
				OutPrepared.ResultNodeGuid = PlannedResultNode->NodeGuid;
				OutPrepared.bHasResultNode = true;
			}
		}
		// Reserved locator `parent_call`: the single parent-call node of a function implementation graph (the engine inserts
		// one for a BlueprintCallable override), addressable only when there is exactly one. Event implementations never
		// expose it: their ubergraph page is shared with other events.
		UEdGraphNode* PlannedParentCallNode = nullptr;
		for (UEdGraphNode* Candidate : PlanningGraph->Nodes)
		{
			if (Cast<UK2Node_CallParentFunction>(Candidate))
			{
				++PlannedParentCallCount;
				PlannedParentCallNode = Candidate;
			}
		}
		if (!bImplementationIsEvent && PlannedParentCallCount == 1)
		{
			PlannedNodes.Add(TEXT("parent_call"), PlannedParentCallNode);
			if (ImplementationPlan.ExistingEntryNode)
			{
				OutPrepared.ParentCallNodeGuid = PlannedParentCallNode->NodeGuid;
				OutPrepared.bHasParentCallNode = true;
			}
		}
	}
	UEdGraph* const CompatibilityGraph = TargetGraph ? TargetGraph : PlanningGraph;

	for (int32 Index = 0; Index < Nodes->Num(); ++Index)
	{
		const TSharedPtr<FJsonObject> Node = (*Nodes)[Index]->AsObject();
		if (!Node.IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("nodes entries must be objects"));
			return false;
		}
		TSharedPtr<FJsonObject> NormalizedNode;
		if (!AddNormalizedNode(Node, Options.bAllowExplicitNodeGuids, NormalizedNode, OutError)) return false;
		const FString ClientId = NormalizedNode->GetStringField(TEXT("client_id"));
		if (ClientIds.Contains(ClientId))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Duplicate node client_id '%s'"), *ClientId));
			return false;
		}
		if (ClientId.Equals(TEXT("entry"), ESearchCase::CaseSensitive))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.client_id 'entry' is reserved"));
			return false;
		}
		if (bImplementationTarget && ClientId.Equals(TEXT("result"), ESearchCase::CaseSensitive))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.client_id 'result' is reserved for an implementation target's function result node"));
			return false;
		}
		if (bImplementationTarget && ClientId.Equals(TEXT("parent_call"), ESearchCase::CaseSensitive))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.client_id 'parent_call' is reserved for an implementation target's parent-call node"));
			return false;
		}
		ClientIds.Add(ClientId);
		const FString NodeClass = NormalizedNode->GetStringField(TEXT("node_class"));
		FName Family;
		UClass* ResolvedNodeClass = nullptr;
		if (!FCortexGraphNodeContract::ResolveFamily(NodeClass, Family, ResolvedNodeClass) || !ResolvedNodeClass)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Unsupported node class '%s'"), *NodeClass));
			return false;
		}
		const TSharedPtr<FJsonObject>* ParamsPtr = nullptr;
		TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
		if (NormalizedNode->TryGetObjectField(TEXT("params"), ParamsPtr) && ParamsPtr && ParamsPtr->IsValid()) NodeParams = *ParamsPtr;
		if (!ValidateConstructionParamShape(NodeClass, NodeParams, OutError)) return false;
		if (!FCortexGraphNodeContract::Validate(NodeClass, Blueprint, NodeParams, OutError)) return false;
		if (Family == FName("PropertyAccess") && !FCortexGraphPropertyAccess::ValidateGraph(Blueprint, TargetGraph, OutError)) return false;
		bool bExplicitGuid = false;
		FGuid DerivedGuid;
		if (FString ExplicitGuidText; NormalizedNode->TryGetStringField(TEXT("node_guid"), ExplicitGuidText))
		{
			if (!FGuid::Parse(ExplicitGuidText, DerivedGuid) || !DerivedGuid.IsValid())
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node.node_guid must be a valid non-zero GUID"));
				return false;
			}
			bExplicitGuid = true;
			if (RemovedNodeGuidSet.Contains(DerivedGuid.ToString()))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("node.node_guid %s is also listed in remove_nodes"), *DerivedGuid.ToString()));
				return false;
			}
			if (RemovedNodeGuidSet.Contains(ExplicitGuidText))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("node.node_guid %s is also listed in remove_nodes"), *ExplicitGuidText));
				return false;
			}
		}
		else
		{
			DerivedGuid = FCortexGraphPatchOps::DeriveNodeGuid(OutPrepared.PatchId, ClientId);
		}
		if (const FString* OtherClientId = DerivedGuidOwners.Find(DerivedGuid))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("client_id '%s' and client_id '%s' derive the same deterministic node GUID %s"),
					*ClientId, **OtherClientId, *DerivedGuid.ToString()));
			return false;
		}
		DerivedGuidOwners.Add(DerivedGuid, ClientId);
		OutPrepared.NodeGuidByClientId.Add(ClientId, DerivedGuid);
		UEdGraphNode* PlannedNode = NewObject<UEdGraphNode>(PlanningGraph, FCortexGraphNodeContract::ResolveConstructionClass(ResolvedNodeClass, NodeParams), NAME_None, RF_Transient);
		PlannedNode->NodeGuid = DerivedGuid;
		FString ApplyError;
		if (!FCortexGraphNodeContract::ApplyNodeConstructionParams(PlanningGraph, PlannedNode, Blueprint, NodeParams, ApplyError))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ApplyError);
			return false;
		}
		FCortexGraphNodeOps::PlaceNewAnimNode(PlannedNode);
		if (PlannedNode->Pins.Num() == 0) PlannedNode->AllocateDefaultPins();
		if (UK2Node_Composite* Composite = Cast<UK2Node_Composite>(PlannedNode))
		{
			Composite->PostPlacedNewNode();
			Composite->AllocateDefaultPins();
		}
		if (!PlannedNode->IsCompatibleWithGraph(CompatibilityGraph))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Node class '%s' is incompatible with the selected graph"), *NodeClass));
			return false;
		}
		if (UK2Node_FunctionResult* ResultNode = Cast<UK2Node_FunctionResult>(PlannedNode))
		{
			ResultNode->PostPlacedNewNode();
		}

		// Deterministic identity reconciliation: an identity that already exists in the target graph
		// is reused when its native state matches the canonical planned intent and refused when any
		// dimension conflicts. An identity that exists in another graph of the same asset is a
		// cross-graph collision and is always refused, because existing nodes are never overwritten.
		UEdGraphNode* ExistingNode = nullptr;
		TArray<UEdGraph*> OwningGraphs;
		FindGraphsOwningNodeGuid(Blueprint, DerivedGuid, OwningGraphs, ExistingNode);
		if (bExplicitGuid && (ExistingNode != nullptr || OwningGraphs.Num() > 0))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("node_guid %s already exists in graph '%s'; explicit text-apply node identities must be new"),
					*DerivedGuid.ToString(),
					OwningGraphs.Num() > 0 && OwningGraphs[0] ? *OwningGraphs[0]->GetName() : TEXT("<unknown>")));
			return false;
		}
		if (OwningGraphs.Num() > 1)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("client_id '%s' derives node GUID %s which is owned by %d graphs of this asset; a deterministic node identity must be unique inside the asset"),
					*ClientId, *DerivedGuid.ToString(), OwningGraphs.Num()));
			return false;
		}
		if (ExistingNode && OwningGraphs[0] != TargetGraph)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("client_id '%s' derives node GUID %s which already exists in graph '%s'; a deterministic node identity must not collide with a node in another graph"),
					*ClientId, *DerivedGuid.ToString(), OwningGraphs[0] ? *OwningGraphs[0]->GetName() : TEXT("<unknown>")));
			return false;
		}
		if (!ExistingNode && PlannedNode->IsA<UK2Node_ComponentBoundEvent>())
		{
			// The engine's duplicate rule applies to a new deterministic identity; a replay of the
			// same patch reuses its existing node entirely above this check.
			FCortexCommandResult DuplicateError;
			if (!FCortexGraphNodeContract::RejectDuplicateComponentBoundEvent(Blueprint, NodeParams, DuplicateError))
			{
				OutError = DuplicateError;
				return false;
			}

			// Planned nodes live only in the transient PlanningGraph, so the live-graph search above
			// cannot see a second binding inside this same request. Refuse it here: a Blueprint may
			// hold only one event per component/delegate pair.
			const FString PlannedBinding = FString::Printf(TEXT("%s|%s"),
				*NodeParams->GetStringField(TEXT("component_name")),
				*NodeParams->GetStringField(TEXT("delegate_name")));
			if (PlannedBoundEventBindings.Contains(PlannedBinding))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("client_id '%s' binds the same component/delegate pair as another new node in this patch (%s)"),
						*ClientId, *PlannedBinding));
				return false;
			}
			PlannedBoundEventBindings.Add(PlannedBinding);
		}
		if (!ExistingNode && !PlannedNode->CanPasteHere(CompatibilityGraph))
		{
			if (const UK2Node_Event* EventNode = Cast<UK2Node_Event>(PlannedNode);
				EventNode != nullptr && !EventNode->IsA<UK2Node_CustomEvent>() && !EventNode->EventReference.GetMemberName().IsNone())
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
					FString::Printf(
						TEXT("Event '%s' cannot be placed in graph '%s' (it may already be overridden, hidden by the parent class, or declared by an unrelated class)"),
						*EventNode->EventReference.GetMemberName().ToString(),
						*CompatibilityGraph->GetName()));
				return false;
			}
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Node class '%s' is incompatible with the selected graph"), *NodeClass));
			return false;
		}

		// Register the planned node and apply its defaults on the planning graph before capturing
		// resolved_pins and reconciling reuse, so DeterminesOutputType / class-driven pin types
		// reflect their final types for same-patch link validation, readback, and replay.
		PlanningGraph->AddNode(PlannedNode, false, false);
		TSet<FString> Pins;
		const TSharedPtr<FJsonObject>* DefaultsPtr = nullptr;
		if (NormalizedNode->TryGetObjectField(TEXT("defaults"), DefaultsPtr) && DefaultsPtr && DefaultsPtr->IsValid())
		{
			if (!ApplyPlannedTaggedDefaults(*DefaultsPtr, PlannedNode, Pins, OutError)) return false;
		}
		AddPlannedPinSignature(PlannedNode, NormalizedNode);

		if (ExistingNode)
		{
			FReadbackFaultState ReuseFaults;
			FString ReuseFailure;
			if (!ComparePlannedNodeAgainstNative(Blueprint, NormalizedNode, ExistingNode, ReuseFaults, ReuseFailure))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("client_id '%s' already resolves to node GUID %s but its native state conflicts with the planned intent: %s"),
						*ClientId, *DerivedGuid.ToString(), *ReuseFailure));
				return false;
			}
			OutPrepared.ReusedClientIds.Add(ClientId);
		}
		else
		{
			CreatedClientIds.Add(ClientId);
		}
		DefaultPins.Add(ClientId, MoveTemp(Pins));
		PlannedNodes.Add(ClientId, PlannedNode);
		OutPrepared.PlannedNodeIds.Add(ClientId);
		NormalizedNodes.Add(MakeShared<FJsonValueObject>(NormalizedNode));

		FCortexPatchPlacementNode PlacementNode;
		PlacementNode.ClientId = ClientId;
		PlacementNode.PlannedNode = PlannedNode;
		PlacementNode.bCreated = ExistingNode == nullptr;
		if (ExistingNode)
		{
			PlacementNode.ReusedPosition = FIntPoint(ExistingNode->NodePosX, ExistingNode->NodePosY);
		}
		const TSharedPtr<FJsonObject>* PlacementPositionPtr = nullptr;
		if (NormalizedNode->TryGetObjectField(TEXT("position"), PlacementPositionPtr)
			&& PlacementPositionPtr && PlacementPositionPtr->IsValid())
		{
			PlacementNode.bHasExplicitPosition = true;
			PlacementNode.ExplicitPosition.X = (*PlacementPositionPtr)->GetIntegerField(TEXT("x"));
			PlacementNode.ExplicitPosition.Y = (*PlacementPositionPtr)->GetIntegerField(TEXT("y"));
		}
		const TSharedPtr<FJsonObject>* PlacementPtr = nullptr;
		if (NormalizedNode->TryGetObjectField(TEXT("placement"), PlacementPtr)
			&& PlacementPtr && PlacementPtr->IsValid())
		{
			PlacementNode.bHasPlacement = true;
			TSharedPtr<FJsonObject> PlacementHolder = MakeShared<FJsonObject>();
			PlacementHolder->SetObjectField(TEXT("placement"), *PlacementPtr);
			if (!FCortexGraphNodeOps::ParseNodePlacementRequest(PlacementHolder, PlacementNode.Placement, OutError))
			{
				return false;
			}
		}
		NormalizedNodeById.Add(ClientId, NormalizedNode);
		PlacementNodes.Add(MoveTemp(PlacementNode));
	}

	// Identity-set refusals are decided by the planned node identities alone and are reported before
	// any connection-level check could answer with a less specific reason: a partial identity set is
	// refused instead of appended to, and a complete identity set is refused when the implementation
	// entry would still have to be created next to it.
	if (OutPrepared.ReusedClientIds.Num() > 0 && CreatedClientIds.Num() > 0)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("patch identity set is partial: client_id(s) %s already exist exactly while client_id(s) %s are missing; a patch must be entirely new or a complete replay"),
				*FString::Join(OutPrepared.ReusedClientIds, TEXT(", ")), *FString::Join(CreatedClientIds, TEXT(", "))));
		return false;
	}
	if (OutPrepared.ReusedClientIds.Num() > 0 && bImplementationWouldCreate)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("client_id(s) %s already exist exactly while the implementation target still has to be created; a patch must be entirely new or a complete replay"),
				*FString::Join(OutPrepared.ReusedClientIds, TEXT(", "))));
		return false;
	}
	// Reserved locators `result` and `parent_call`: refuses an endpoint that names one when this target has no single such node.
	auto RefuseResultEndpoint = [&](const TSharedPtr<FJsonObject>& FromEndpoint, const TSharedPtr<FJsonObject>& ToEndpoint) -> bool
	{
		for (const TCHAR* Locator : { TEXT("result"), TEXT("parent_call") })
		{
			if (!FromEndpoint->HasField(Locator) && !ToEndpoint->HasField(Locator)) continue;
			if (!bImplementationTarget || bImplementationHasParentCall)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
					bImplementationHasParentCall
						? FString::Printf(TEXT("%s endpoints are not supported for explicit parent-call implementations"), Locator)
						: FString::Printf(TEXT("%s endpoints require an implementation target"), Locator));
				return true;
			}
			if (bImplementationIsEvent && FCString::Strcmp(Locator, TEXT("parent_call")) == 0)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
					TEXT("parent_call endpoints require a function implementation target: an event implementation shares its graph page with other events, whose parent calls it must not bind to"));
				return true;
			}
			if (!PlannedNodes.Contains(Locator))
			{
				const int32 Count = FCString::Strcmp(Locator, TEXT("result")) == 0 ? PlannedResultCount : PlannedParentCallCount;
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
					Count > 1
						? FString::Printf(TEXT("the implementation graph has %d '%s' nodes; address them by node_guid"), Count, Locator)
						: FString::Printf(TEXT("the implementation has no '%s' node; the endpoint needs a function whose graph has exactly one"), Locator));
				return true;
			}
		}
		return false;
	};

	// Links to remove run before pin updates and connections, so a default link can be replaced
	// and a disconnected input can take a default in the same patch.
	TArray<TSharedPtr<FJsonValue>> NormalizedDisconnects;
	if (Disconnects)
	{
		const bool bReplayDisconnect = CreatedClientIds.Num() == 0 && OutPrepared.ReusedClientIds.Num() > 0;
		for (int32 Index = 0; Index < Disconnects->Num(); ++Index)
		{
			const TSharedPtr<FJsonObject> Disconnect = (*Disconnects)[Index]->AsObject();
			if (!Disconnect.IsValid() || !HasOnlyFields(Disconnect, { TEXT("from"), TEXT("to") }, OutError, TEXT("disconnect"))) return false;
			const TSharedPtr<FJsonObject>* FromPtr = nullptr;
			const TSharedPtr<FJsonObject>* ToPtr = nullptr;
			if (!Disconnect->TryGetObjectField(TEXT("from"), FromPtr) || !FromPtr || !FromPtr->IsValid() || !Disconnect->TryGetObjectField(TEXT("to"), ToPtr) || !ToPtr || !ToPtr->IsValid())
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("disconnect requires from and to objects"));
				return false;
			}
			FString FromId, FromPinName, ToId, ToPinName;
			bool bFromEntry = false;
			bool bToEntry = false;
			if (!ParseEndpoint(*FromPtr, FromId, FromPinName, bFromEntry, OutError, TEXT("disconnect.from")) || !ParseEndpoint(*ToPtr, ToId, ToPinName, bToEntry, OutError, TEXT("disconnect.to"))) return false;
			if (FromId != FromId.TrimStartAndEnd() || ToId != ToId.TrimStartAndEnd())
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("disconnect endpoint identity cannot contain whitespace"));
				return false;
			}
			if (RemovedNodeGuidSet.Contains(FromId) || RemovedNodeGuidSet.Contains(ToId))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("disconnect references a removed node"));
				return false;
			}
			if ((bFromEntry || bToEntry) && (!bImplementationTarget || bImplementationHasParentCall))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
					bImplementationHasParentCall ? TEXT("entry endpoints are not supported for explicit parent-call implementations") : TEXT("entry endpoints require an implementation target"));
				return false;
			}
			if (RefuseResultEndpoint(*FromPtr, *ToPtr)) return false;
			if ((*FromPtr)->HasField(TEXT("client_id")) && !ClientIds.Contains(FromId))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Forward or unknown source client_id '%s'"), *FromId));
				return false;
			}
			if ((*ToPtr)->HasField(TEXT("client_id")) && !ClientIds.Contains(ToId))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Forward or unknown target client_id '%s'"), *ToId));
				return false;
			}
			UEdGraphPin* SourcePin = FindPlannedPin(PlannedNodes, FromId, FromPinName, nullptr, OutError);
			UEdGraphPin* TargetPin = FindPlannedPin(PlannedNodes, ToId, ToPinName, nullptr, OutError);
			if (!SourcePin || !TargetPin) return false;
			if (SourcePin->Direction != EGPD_Output || TargetPin->Direction != EGPD_Input)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Disconnects must be output-to-input"));
				return false;
			}
			PlacementDisconnects.Add({ FromId, FromPinName, ToId, ToPinName,
				SourcePin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec });
			if (SourcePin->LinkedTo.Contains(TargetPin))
			{
				SourcePin->BreakLinkTo(TargetPin);
			}
			else if (!bReplayDisconnect)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("disconnect %d: pin '%s' is not linked to pin '%s'"), Index, *FromPinName, *ToPinName));
				return false;
			}
			TSharedPtr<FJsonObject> NormalizedDisconnect = MakeShared<FJsonObject>();
			NormalizedDisconnect->SetObjectField(TEXT("from"), *FromPtr);
			NormalizedDisconnect->SetObjectField(TEXT("to"), *ToPtr);
			NormalizedDisconnects.Add(MakeShared<FJsonValueObject>(NormalizedDisconnect));
		}
	}
	if (NormalizedDisconnects.Num() > 0)
	{
		Normalized->SetArrayField(TEXT("disconnect"), NormalizedDisconnects);
	}

	TArray<TSharedPtr<FJsonValue>> NormalizedPinUpdates;
	TSet<FString> ExistingDefaultInputs;
	const TArray<TSharedPtr<FJsonValue>>* PinUpdates = nullptr;
	if (Params->HasField(TEXT("pin_updates")))
	{
		if (!Params->TryGetArrayField(TEXT("pin_updates"), PinUpdates) || !PinUpdates)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("pin_updates must be an array"));
			return false;
		}
		if (PinUpdates->Num() > MaxNodes)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::LimitExceeded, TEXT("pin_updates exceeds the bounded node limit"));
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *PinUpdates)
		{
			const TSharedPtr<FJsonObject> Update = Value->AsObject();
			if (!Update.IsValid() || !HasOnlyFields(Update, { TEXT("node_guid"), TEXT("pin"), TEXT("default"), TEXT("value") }, OutError, TEXT("pin_update"))) return false;
			FGuid NodeGuid;
			if (!ParseGuidField(Update, TEXT("node_guid"), NodeGuid, OutError)) return false;
			if (RemovedNodeGuidSet.Contains(NodeGuid.ToString()))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("pin_update references a removed node"));
				return false;
			}
			FString PinName;
			if (!ReadRequiredString(Update, TEXT("pin"), PinName, OutError)) return false;
			const bool bDefault = Update->HasField(TEXT("default"));
			const bool bValue = Update->HasField(TEXT("value"));
			if (bDefault == bValue)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("pin_update requires exactly one of default or value"));
				return false;
			}
			UEdGraphPin* Pin = FindPlannedPin(PlannedNodes, NodeGuid.ToString(), PinName, nullptr, OutError);
			if (!Pin) return false;
			const FString InputKey = NodeGuid.ToString() + TEXT(".") + Pin->PinName.ToString();
			if (Pin->Direction != EGPD_Input || Pin->LinkedTo.Num() > 0)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("pin_update target must be an unconnected input"));
				return false;
			}
			const TSharedPtr<FJsonObject>* LiteralPtr = nullptr;
			if (!Update->TryGetObjectField(bDefault ? TEXT("default") : TEXT("value"), LiteralPtr) || !LiteralPtr || !LiteralPtr->IsValid())
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("pin_update default/value must be a tagged object"));
				return false;
			}
			if (!FCortexGraphPinDefaults::Validate(Pin, *LiteralPtr, OutError)) return false;
			if (ExistingDefaultInputs.Contains(InputKey))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Duplicate pin_update target"));
				return false;
			}
			const FString CanonicalPinName = Pin->PinName.ToString();
			if (!FCortexGraphPinDefaults::ApplyDefault(Pin, *LiteralPtr, OutError)) return false;
			UEdGraphPin* UpdatedPin = FindPlannedPin(PlannedNodes, NodeGuid.ToString(), CanonicalPinName, nullptr, OutError);
			if (!UpdatedPin) return false;
			ExistingDefaultInputs.Add(InputKey);
			TSharedPtr<FJsonObject> NormalizedUpdate = MakeShared<FJsonObject>();
			NormalizedUpdate->SetStringField(TEXT("node_guid"), Update->GetStringField(TEXT("node_guid")));
			NormalizedUpdate->SetStringField(TEXT("pin"), CanonicalPinName);
			NormalizedUpdate->SetObjectField(bDefault ? TEXT("default") : TEXT("value"), *LiteralPtr);
			NormalizedUpdate->SetObjectField(TEXT("resolved_pin"), MakePinSignatureDescriptor(*UpdatedPin));
			NormalizedPinUpdates.Add(MakeShared<FJsonValueObject>(NormalizedUpdate));
		}
	}
	Normalized->SetArrayField(TEXT("pin_updates"), NormalizedPinUpdates);
	Normalized->SetArrayField(TEXT("nodes"), NormalizedNodes);

	TArray<TSharedPtr<FJsonValue>> NormalizedConnections;
	TSet<FString> ConnectedInputs;
	for (int32 Index = 0; Index < Connections->Num(); ++Index)
	{
		const TSharedPtr<FJsonObject> Connection = (*Connections)[Index]->AsObject();
		if (!Connection.IsValid() || !HasOnlyFields(Connection, { TEXT("from"), TEXT("to") }, OutError, TEXT("connection"))) return false;
		const TSharedPtr<FJsonObject>* FromPtr = nullptr;
		const TSharedPtr<FJsonObject>* ToPtr = nullptr;
		if (!Connection->TryGetObjectField(TEXT("from"), FromPtr) || !FromPtr || !FromPtr->IsValid() || !Connection->TryGetObjectField(TEXT("to"), ToPtr) || !ToPtr || !ToPtr->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("connection requires from and to objects"));
			return false;
		}
		FString FromId, FromPinName, ToId, ToPinName;
		bool bFromEntry = false;
		bool bToEntry = false;
		if (!ParseEndpoint(*FromPtr, FromId, FromPinName, bFromEntry, OutError, TEXT("connection.from")) || !ParseEndpoint(*ToPtr, ToId, ToPinName, bToEntry, OutError, TEXT("connection.to"))) return false;
		if (FromId != FromId.TrimStartAndEnd() || ToId != ToId.TrimStartAndEnd())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("connection endpoint identity cannot contain whitespace"));
			return false;
		}
		if (RemovedNodeGuidSet.Contains(FromId) || RemovedNodeGuidSet.Contains(ToId))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("connection references a removed node"));
			return false;
		}
		if ((bFromEntry || bToEntry) && (!bImplementationTarget || bImplementationHasParentCall))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				bImplementationHasParentCall ? TEXT("entry endpoints are not supported for explicit parent-call implementations") : TEXT("entry endpoints require an implementation target"));
			return false;
		}
		if (RefuseResultEndpoint(*FromPtr, *ToPtr)) return false;
		if ((*FromPtr)->HasField(TEXT("client_id")) && !ClientIds.Contains(FromId))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Forward or unknown source client_id '%s'"), *FromId));
			return false;
		}
		if ((*ToPtr)->HasField(TEXT("client_id")) && !ClientIds.Contains(ToId))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Forward or unknown target client_id '%s'"), *ToId));
			return false;
		}
		UEdGraphPin* SourcePin = FindPlannedPin(PlannedNodes, FromId, FromPinName, nullptr, OutError);
		UEdGraphPin* TargetPin = FindPlannedPin(PlannedNodes, ToId, ToPinName, nullptr, OutError);
		if (!SourcePin || !TargetPin) return false;
		if (SourcePin->Direction != EGPD_Output || TargetPin->Direction != EGPD_Input)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Connections must be output-to-input"));
			return false;
		}
		// Exec inputs accept any number of links (K2 models execution as many-to-one); only data
		// inputs are exclusive. The schema check below still refuses a duplicate edge because an
		// exec output that is already linked answers BREAK_OTHERS rather than MAKE. The
		// implementation parent call keeps its single-link terminal: a patch splices it in only
		// after disconnecting the entry link, so an already-linked input there stays refused.
		const bool bExecInput = UEdGraphSchema_K2::IsExecPin(*TargetPin);
		const bool bParentCallExecInput = bExecInput
			&& Cast<UK2Node_CallParentFunction>(TargetPin->GetOwningNode()) != nullptr;
		const FString InputKey = ToId + TEXT(".") + TargetPin->PinName.ToString();
		bool bHasPlannedDefault = false;
		for (const FString& DefaultPin : DefaultPins.FindRef(ToId))
		{
			if (DefaultPin.Equals(ToPinName, ESearchCase::IgnoreCase))
			{
				bHasPlannedDefault = true;
				break;
			}
		}
		if (!bExecInput && (ConnectedInputs.Contains(InputKey) || ExistingDefaultInputs.Contains(InputKey) || bHasPlannedDefault))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, FString::Printf(TEXT("Input '%s' has competing connection/default"), *InputKey));
			return false;
		}
		// Replay edges: when every planned node identity already exists exactly, the planning graph
		// may already model the native link through its cloned proxies, so re-creating the link here
		// would look like replacing a competing native link. The exact native edge is verified
		// against the live asset by the reuse comparison that decides this request is a replay.
		const TSharedPtr<FJsonObject>& FromEndpoint = *FromPtr;
		const TSharedPtr<FJsonObject>& ToEndpoint = *ToPtr;
		const bool bReplayEdge = CreatedClientIds.Num() == 0 && OutPrepared.ReusedClientIds.Num() > 0
			&& (!bFromEntry || OutPrepared.bHasEntryNode) && (!bToEntry || OutPrepared.bHasEntryNode)
			&& (!FromEndpoint->HasField(TEXT("result")) || OutPrepared.bHasResultNode)
			&& (!ToEndpoint->HasField(TEXT("result")) || OutPrepared.bHasResultNode)
			&& (!FromEndpoint->HasField(TEXT("parent_call")) || OutPrepared.bHasParentCallNode)
			&& (!ToEndpoint->HasField(TEXT("parent_call")) || OutPrepared.bHasParentCallNode);
		if (!bReplayEdge)
		{
			const UEdGraphSchema* Schema = PlanningGraph->GetSchema();
			if (Schema)
			{
				const FPinConnectionResponse Response = Schema->CanCreateConnection(SourcePin, TargetPin);
				if (Response.Response != CONNECT_RESPONSE_MAKE)
				{
					OutError = FCortexCommandRouter::Error(Response.Response == CONNECT_RESPONSE_DISALLOW ? CortexErrorCodes::PinTypeMismatch : CortexErrorCodes::InvalidOperation,
						FString::Printf(TEXT("Schema rejected connection: %s"), *Response.Message.ToString()));
					return false;
				}
			}
			if ((!bExecInput || bParentCallExecInput) && TargetPin->LinkedTo.Num() > 0)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, FString::Printf(TEXT("Input '%s' has competing connection/default"), *InputKey));
				return false;
			}
			if (Schema && !Schema->TryCreateConnection(SourcePin, TargetPin))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Transient schema connection failed"));
				return false;
			}
		}
		ConnectedInputs.Add(InputKey);
		PlacementConnections.Add({ FromId, FromPinName, ToId, ToPinName,
			SourcePin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec });
		TSharedPtr<FJsonObject> NormalizedConnection = MakeShared<FJsonObject>();
		NormalizedConnection->SetObjectField(TEXT("from"), *FromPtr);
		NormalizedConnection->SetObjectField(TEXT("to"), *ToPtr);
		NormalizedConnections.Add(MakeShared<FJsonValueObject>(NormalizedConnection));
		OutPrepared.PlannedConnectionKeys.Add(FromId + TEXT(".") + FromPinName + TEXT("->") + InputKey);
	}
	Normalized->SetArrayField(TEXT("connections"), NormalizedConnections);
	if (PlacementNodes.Num() > 0)
	{
		TMap<FString, UEdGraphNode*> ReservedNodes;
		for (const TCHAR* Locator : { TEXT("entry"), TEXT("result"), TEXT("parent_call") })
		{
			if (UEdGraphNode* const* Found = PlannedNodes.Find(Locator))
			{
				ReservedNodes.Add(Locator, *Found);
			}
		}
		if (TargetGraph != nullptr)
		{
			// A pinned function graph has exactly one entry and result in the normal case; expose them
			// as placement anchors so a patch does not need a prior graph read to find their GUIDs.
			UEdGraphNode* EntryNode = nullptr;
			int32 EntryCount = 0;
			UEdGraphNode* ResultNode = nullptr;
			int32 ResultCount = 0;
			for (UEdGraphNode* Node : TargetGraph->Nodes)
			{
				if (Node == nullptr)
				{
					continue;
				}
				if (Cast<UK2Node_FunctionEntry>(Node))
				{
					EntryNode = Node;
					++EntryCount;
				}
				else if (Cast<UK2Node_FunctionResult>(Node))
				{
					ResultNode = Node;
					++ResultCount;
				}
			}
			if (EntryCount == 1 && !ReservedNodes.Contains(TEXT("entry")))
			{
				ReservedNodes.Add(TEXT("entry"), EntryNode);
			}
			if (ResultCount == 1 && !ReservedNodes.Contains(TEXT("result")))
			{
				ReservedNodes.Add(TEXT("result"), ResultNode);
			}
		}
		FCortexPatchLayoutPlan LayoutPlan;
		UEdGraph* PlacementGraph = TargetGraph;
		if (!PlacementGraph && bImplementationTarget && bImplementationWouldCreate && bImplementationIsEvent
			&& Blueprint->UbergraphPages.Num() > 0)
		{
			// A new event implementation lands in the shared ubergraph page, so its default events
			// are established bodies the new nodes must avoid.
			PlacementGraph = Blueprint->UbergraphPages[0];
		}
		if (!FCortexGraphPatchPlacement::Plan(PlacementGraph, ReservedNodes, PlacementNodes,
			PlacementConnections, PlacementDisconnects, bMakeRoom, LayoutPlan, OutError))
		{
			return false;
		}
		for (const FCortexPatchPlacementNode& PlacementNode : PlacementNodes)
		{
			if (!PlacementNode.bCreated || PlacementNode.bHasExplicitPosition) continue;
			if (const FIntPoint* Position = LayoutPlan.Positions.Find(PlacementNode.ClientId))
			{
				if (TSharedPtr<FJsonObject>* NormalizedNode = NormalizedNodeById.Find(PlacementNode.ClientId))
				{
					(*NormalizedNode)->SetObjectField(TEXT("resolved_position"), MakePatchPositionJson(*Position));
				}
			}
		}
		if (LayoutPlan.Shifts.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> ShiftValues;
			for (const FCortexPatchPlacementShift& Shift : LayoutPlan.Shifts)
			{
				TSharedPtr<FJsonObject> ShiftJson = MakeShared<FJsonObject>();
				ShiftJson->SetStringField(TEXT("node_guid"), Shift.NodeGuid.ToString());
				ShiftJson->SetObjectField(TEXT("from"), MakePatchPositionJson(Shift.From));
				ShiftJson->SetObjectField(TEXT("to"), MakePatchPositionJson(Shift.To));
				ShiftValues.Add(MakeShared<FJsonValueObject>(ShiftJson));
			}
			Normalized->SetArrayField(TEXT("layout_shifts"), ShiftValues);
		}
		OutPrepared.PlannedPositions = LayoutPlan.Positions;
		OutPrepared.LayoutInventory = LayoutPlan.Inventory;
		for (const FString& ClientId : LayoutPlan.UnplacedClientIds)
		{
			OutPrepared.PlannedDiagnostics.Add(FString::Printf(
				TEXT("UNPLACED_NODE: '%s' created at (0,0); pass position or placement, or run auto_layout"), *ClientId));
		}
	}
	if (NormalizedLayout.IsValid())
	{
		Normalized->SetObjectField(TEXT("layout"), NormalizedLayout);
	}
	Normalized->SetBoolField(TEXT("compile"), bCompile);
	Normalized->SetBoolField(TEXT("allow_noop"), bAllowNoop);
	Normalized->SetObjectField(TEXT("resolved_symbol"), SymbolJson.IsValid() ? SymbolJson : MakeShared<FJsonObject>());
	OutPrepared.NormalizedRequest = Normalized;

	// A complete reuse match is an idempotent replay rather than an empty request: it must prove the
	// whole planned intent against the live asset before it may claim no work is needed.
	if (OutPrepared.ReusedClientIds.Num() > 0)
	{
		// The reuse match is proven without the compiled-class check: an idempotent replay never
		// compiles, so it can only claim the authoring intent, not the compiled artifact.
		FString ReuseFailure;
		if (!ComparePlannedIntentAgainstNative(
			Blueprint, OutPrepared, MakePreparedLocators(OutPrepared), false, false, ReuseFailure))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("the existing deterministic identity set does not match the planned intent: %s"), *ReuseFailure));
			return false;
		}
		OutPrepared.bFullyReused = true;
	}

	const bool bHasPlannedIntent = NormalizedNodes.Num() > 0 || NormalizedConnections.Num() > 0
		|| NormalizedDisconnects.Num() > 0 || NormalizedPinUpdates.Num() > 0 || bImplementationWouldCreate
		|| RemoveNodeGuids.Num() > 0;
	OutPrepared.bChanged = bHasPlannedIntent && !OutPrepared.bFullyReused;
	if (TargetGraph && !OutPrepared.bChanged && !bAllowNoop && !bHasPlannedIntent)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("graph patch has no prospective change; set allow_noop=true for an idempotent request"));
		return false;
	}

	OutPrepared.ValidationHash = ComputePatchValidationHash(Normalized, OutPrepared.FingerprintBefore);

	if (!bDryRun && !bInternalOptions && !VerifyExpectedPatchValidationHash(Params, OutPrepared.ValidationHash, OutError))
	{
		return false;
	}
	return true;
}


namespace
{
constexpr int32 MaxStoredDiagnostics = 16;
constexpr int32 MaxDiagnosticLength = 512;

/**
 * Journal of one prepared apply. Every entry is a durable identity (GUID, pin name, literal) so
 * recovery keeps working after a target compile has reconstructed nodes and pins.
 */
struct FGraphPatchJournal
{
	TUniquePtr<FScopedTransaction> Transaction;
	bool bPackageWasDirty = false;
	EBlueprintStatus StatusBefore = BS_Unknown;
	FString GeneratedStateBefore;
	TArray<UEdGraph*> AddedGraphs;
	TArray<FGuid> AddedNodeGuids;
	/**
	 * Per-class node state that a removal destroys *before* the node is journaled, captured before the
	 * operation mutates anything.
	 *
	 * The engine clears this state as a side effect of breaking the node's links
	 * (`UK2Node_CreateDelegate` drops its selected function once its delegate output is unlinked), so a
	 * capture taken at removal time - or after an earlier removal in the same batch broke that link -
	 * would record a degraded node. Only journaled removals are restored, so this capture is consulted
	 * when the node is really removed and is otherwise discarded.
	 */
	struct FPreRemovalNodeState
	{
		FGuid NodeGuid;
		FName DelegateFunctionName = NAME_None;
		/** True when the create node's delegate output was linked before the operation touched anything. */
		bool bHadDelegateLink = false;
	};
	TArray<FPreRemovalNodeState> PreRemovalState;

	/**
	 * Captures the volatile per-class state of one node and of every adjacent create-delegate producer
	 * whose delegate link a removal of this node would cut. A retained producer that keeps another link is
	 * repaired, and one that only had this link is refused after the removal, so the capture has to cover
	 * both the removal set and the producers pointing at it.
	 */
	void CapturePreRemovalState(UEdGraphNode* Node)
	{
		CaptureSingleNodeState(Node);
		if (!Node) return;
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			if (!Pin || Pin->Direction != EGPD_Input) continue;
			for (const UEdGraphPin* LinkedPin : Pin->LinkedTo)
			{
				UEdGraphNode* const Producer = LinkedPin ? LinkedPin->GetOwningNode() : nullptr;
				if (Producer && Cast<UK2Node_CreateDelegate>(Producer)) CaptureSingleNodeState(Producer);
			}
		}
	}

	/** Captures the volatile per-class state of one node, once per identity. */
	void CaptureSingleNodeState(UEdGraphNode* Node)
	{
		if (!Node || !Node->NodeGuid.IsValid()) return;
		for (const FPreRemovalNodeState& Existing : PreRemovalState)
		{
			if (Existing.NodeGuid == Node->NodeGuid) return;
		}
		FPreRemovalNodeState State;
		State.NodeGuid = Node->NodeGuid;
		if (const UK2Node_CreateDelegate* const CreateDelegate = Cast<UK2Node_CreateDelegate>(Node))
		{
			State.DelegateFunctionName = CreateDelegate->GetFunctionName();
			const UEdGraphPin* const DelegateOut = CreateDelegate->GetDelegateOutPin();
			State.bHadDelegateLink = DelegateOut && DelegateOut->LinkedTo.Num() > 0;
		}
		PreRemovalState.Add(MoveTemp(State));
	}

	/** The pre-removal capture of one node is consumed by the rollback invariant in `RestoreJournal`. */

	/**
	 * Created nodes of a transfer, addressed by graph as well as identity. A move registers the
	 * destination nodes before it deletes the source nodes, so for that window one identity is owned
	 * by two graphs and recovery must resolve the created node inside its own graph.
	 */
	struct FAddedNodeEntry
	{
		FGuid GraphGuid;
		FGuid NodeGuid;
	};
	TArray<FAddedNodeEntry> AddedNodeRefs;

	struct FDefaultEntry
	{
		FGuid NodeGuid;
		FName PinName;
		FString PriorDefaultValue;
		FString PriorDefaultObjectPath;
		bool bPriorDefaultObjectSet = false;
		FText PriorDefaultTextValue;
	};
	TArray<FDefaultEntry> Defaults;

	struct FLinkEntry
	{
		FGuid SourceNodeGuid;
		FName SourcePinName;
		FGuid TargetNodeGuid;
		FName TargetPinName;
	};
	TArray<FLinkEntry> Links;

	/**
	 * Links a transfer created, addressed by the graph that owns them, so recovery reverses them in
	 * the destination graph even while a move's source nodes still carry the same identities.
	 */
	struct FGraphLinkEntry
	{
		FGuid GraphGuid;
		FGuid SourceNodeGuid;
		FName SourcePinName;
		FGuid TargetNodeGuid;
		FName TargetPinName;
	};
	TArray<FGraphLinkEntry> GraphLinks;

	struct FNodeStateEntry
	{
		FGuid NodeGuid;
		FString Comment;
		ENodeEnabledState EnabledState = ENodeEnabledState::Enabled;
		bool bUserSetEnabledState = false;
		bool bForceDisplayAsDisabled = false;
		bool bCommentBubblePinned = false;
		bool bCommentBubbleVisible = false;
	};
	/** Pre-request editor state of touched existing nodes, which engine paths derive from links. */
	TArray<FNodeStateEntry> NodeStates;

	struct FNodePositionEntry
	{
		FGuid NodeGuid;
		int32 X = 0;
		int32 Y = 0;
	};
	/** Pre-request positions of established nodes a make-room shift moves. */
	TArray<FNodePositionEntry> NodePositions;

	void JournalPosition(UEdGraphNode* Node)
	{
		if (!Node || !Node->NodeGuid.IsValid()) return;
		for (const FNodePositionEntry& Existing : NodePositions)
		{
			if (Existing.NodeGuid == Node->NodeGuid) return;
		}
		NodePositions.Add({ Node->NodeGuid, Node->NodePosX, Node->NodePosY });
	}

	struct FPinLinkTarget
	{
		FGuid NodeGuid;
		FName PinName;
		/** A name can belong to an input and an output at once, so a link target needs its direction. */
		EEdGraphPinDirection Direction = EGPD_Input;
	};

	struct FPinStateEntry
	{
		FName PinName;
		EEdGraphPinDirection Direction = EGPD_Input;
		/**
		 * Pre-request pin identity. `FindPinById` and `FEdGraphPinReference` resolve a pin by it, so a
		 * recovered pin recreated from its name and direction alone would carry a fresh GUID and leave
		 * every existing pin-ID reference dangling although the name-based readback reports a restore.
		 */
		FGuid PinId;
		FEdGraphPinType PinType;
		FString DefaultValue;
		FString DefaultObjectPath;
		FText DefaultTextValue;
		bool bSplitChild = false;
		/**
		 * Orphan/connectability flags the authoring fingerprint cannot see. They are restored in a
		 * post-pass after link reconciliation: the schema refuses any new connection involving an
		 * orphaned pin, so setting them before the links are back would make every recovery fail.
		 */
		bool bOrphanedPin = false;
		bool bNotConnectable = false;
		TArray<FPinLinkTarget> LinkedTo;
	};

	/**
	 * Complete pre-request pin identity of one existing node. A class-pin default rebuilds the
	 * class-dependent pin set, so recovery has to replay that lifecycle and then restore the exact
	 * pin types, defaults and durable links instead of only the changed pin's default.
	 */
	struct FNodePinSnapshot
	{
		FGuid NodeGuid;
		TArray<FPinStateEntry> Pins;
	};
	TArray<FNodePinSnapshot> NodePins;

	struct FRemovalLinkOrder
	{
		FPinLinkTarget Pin;
		TArray<FPinLinkTarget> LinkedTo;
	};
	/** Fan-out/fan-in order before any retirement mutation, including retained neighboring pins. */
	TArray<FRemovalLinkOrder> RemovalLinkOrders;

	/**
	 * One terminator node the migration detached from its graph. The node object stays alive here so
	 * its identity (GUID and object name) survives, and the pin snapshot carries the state that the
	 * detach broke: defaults, pin types and durable links back to the preserved downstream nodes.
	 */
	struct FRemovedNodeEntry
	{
		FGuid NodeGuid;
		FGuid GraphGuid;
		/** Index immediately before removal; reverse replay restores exact graph enumeration order. */
		int32 NodeIndex = INDEX_NONE;
		int32 NodePosX = 0;
		int32 NodePosY = 0;
		FString NodeComment;
		bool bCommentBubblePinned = false;
		bool bCommentBubbleVisible = false;
		int32 EnabledState = 0;
		bool bUserSetEnabledState = false;
		bool bForceDisplayAsDisabled = false;
		bool bOverrideFunction = false;
		/**
		 * The whole event reference, not its class parent: a component-bound or delegate event's
		 * signature can be owned by a package (a file-scope delegate), which has no parent class.
		 */
		FMemberReference EventReference;
		FName MemberName = NAME_None;
		UClass* MemberParentClass = nullptr;
		/**
		 * Class-specific identity the authoring fingerprint cannot see: a component-bound event is
		 * hashed as a plain event and a custom event only by its custom name, so recovery proves the
		 * component property, delegate and generated function names field by field here.
		 */
		FName CustomFunctionName = NAME_None;
		FName ComponentPropertyName = NAME_None;
		FName DelegatePropertyName = NAME_None;
		UClass* DelegateOwnerClass = nullptr;
		bool bCallInEditor = false;
		UEdGraphNode* Node = nullptr;
		FNodePinSnapshot Snapshot;
	};
	TArray<FRemovedNodeEntry> RemovedNodes;

	/** One shadowing member removed as part of a migration, journaled with its exact description. */
	struct FMemberEntry
	{
		FName Name = NAME_None;
		int32 Index = INDEX_NONE;
		TSharedPtr<FJsonObject> Captured;
		FString Diagnostic;
	};
	bool bMemberCaptured = false;
	FMemberEntry Member;

	/**
	 * Preservation contract of a migration: the canonical capture of every node outside the replaced
	 * set, verified again after recovery so a restored body is proven, not assumed.
	 */
	bool bVerifyPreservation = false;
	FGuid PreservationGraphGuid;
	TArray<FGuid> PreservationExcludedGuids;
	FString PreservationBefore;

	/**
	 * Preservation contracts of a transfer: one per graph the transfer touches, so a failed transfer
	 * proves both graphs restored instead of only the graph it wrote to last.
	 */
	TArray<FCortexGraphTransferPreservation> PreservationContracts;

	FCortexGraphPatchLocators Locators;
	bool bCompileAttempted = false;
	/** Pre-state of the interface list of a `replace_interface` apply, restored and verified by recovery. */
	FCortexGraphInterfaceStateCapture InterfaceCapture;
	FString InterfaceDiagnostic;
	/** The per-function replace_entry plans a `replace_interface` apply computed after its interface swap, for the readback. */
	TArray<FCortexGraphMigrationPlan> InterfaceEntryPlans;
	/** True when the apply is a `retarget_calls` apply, so recovery replays the node-level reversal before the pin snapshots. */
	bool bRetargetApply = false;
	/** One call or cast node a `retarget_calls` apply re-pointed: the exact reference to put back. */
	struct FRetargetNodeState
	{
		FGuid GraphGuid;
		FGuid NodeGuid;
		bool bIsCast = false;
		FMemberReference FunctionReference;
		TWeakObjectPtr<UClass> CastTargetType;
		/** Pins that were split (struct pins shown as members) before the retarget, parents before their members; recovery splits them again. */
		TArray<TPair<FName, EEdGraphPinDirection>> SplitPins;
	};
	TArray<FRetargetNodeState> RetargetStates;
	/** The replacement nodes a `retarget_calls` apply created (message -> call), by graph and identity. */
	TArray<FAddedNodeEntry> RetargetCreated;

	bool WasNodeCreated(const FGuid& NodeGuid) const
	{
		if (AddedNodeGuids.Contains(NodeGuid)) return true;
		for (const FAddedNodeEntry& Entry : AddedNodeRefs)
		{
			if (Entry.NodeGuid == NodeGuid) return true;
		}
		return false;
	}

	bool WasPinDefaulted(const FGuid& NodeGuid, const FName PinName) const
	{
		for (const FDefaultEntry& Entry : Defaults)
		{
			if (Entry.NodeGuid == NodeGuid && Entry.PinName == PinName) return true;
		}
		return false;
	}
};

/**
 * Canonical pre-request pin identity of one node: names, directions, types, defaults and durable
 * links. One implementation serves the default-mutation journal and the removal journal.
 */
FGraphPatchJournal::FNodePinSnapshot MakeNodePinSnapshot(UEdGraphNode* Node)
{
	FGraphPatchJournal::FNodePinSnapshot Snapshot;
	if (!Node || !Node->NodeGuid.IsValid()) return Snapshot;
	Snapshot.NodeGuid = Node->NodeGuid;
	for (UEdGraphPin* Pin : Node->Pins)
	{
		if (!Pin) continue;
		FGraphPatchJournal::FPinStateEntry Entry;
		Entry.PinName = Pin->PinName;
		Entry.Direction = Pin->Direction;
		Entry.PinId = Pin->PinId;
		Entry.PinType = Pin->PinType;
		Entry.DefaultValue = Pin->DefaultValue;
		Entry.DefaultObjectPath = Pin->DefaultObject ? Pin->DefaultObject->GetPathName() : FString();
		Entry.DefaultTextValue = Pin->DefaultTextValue;
		Entry.bSplitChild = Pin->ParentPin != nullptr;
		Entry.bOrphanedPin = Pin->bOrphanedPin;
		Entry.bNotConnectable = Pin->bNotConnectable;
		for (UEdGraphPin* LinkedPin : Pin->LinkedTo)
		{
			UEdGraphNode* LinkedNode = LinkedPin ? LinkedPin->GetOwningNode() : nullptr;
			if (!LinkedNode || !LinkedNode->NodeGuid.IsValid()) continue;
			Entry.LinkedTo.Add({ LinkedNode->NodeGuid, LinkedPin->PinName, LinkedPin->Direction });
		}
		Snapshot.Pins.Add(MoveTemp(Entry));
	}
	return Snapshot;
}

/**
 * Journals the complete pin identity of an existing node the first time one of its defaults is
 * changed. Later mutations of the same node stay outside the snapshot so it stays pre-request
 * state even when the first change already rebuilt the pin set.
 */
void JournalNodePins(UEdGraphNode* Node, FGraphPatchJournal& Journal)
{
	if (!Node || !Node->NodeGuid.IsValid()) return;
	for (const FGraphPatchJournal::FNodePinSnapshot& Existing : Journal.NodePins)
	{
		if (Existing.NodeGuid == Node->NodeGuid) return;
	}
	Journal.NodePins.Add(MakeNodePinSnapshot(Node));
}

void JournalRemovalLinkOrders(UEdGraphNode* Node, FGraphPatchJournal& Journal)
{
	if (!Node) return;
	auto Capture = [&Journal](UEdGraphPin* Pin)
	{
		if (!Pin || Pin->LinkedTo.Num() < 2 || !Pin->GetOwningNode()) return;
		const FGuid Guid = Pin->GetOwningNode()->NodeGuid;
		if (Journal.RemovalLinkOrders.ContainsByPredicate(
			[&](const FGraphPatchJournal::FRemovalLinkOrder& Entry)
			{
				return Entry.Pin.NodeGuid == Guid && Entry.Pin.PinName == Pin->PinName
					&& Entry.Pin.Direction == Pin->Direction;
			})) return;
		FGraphPatchJournal::FRemovalLinkOrder Entry;
		Entry.Pin = {Guid, Pin->PinName, Pin->Direction};
		Entry.LinkedTo.Reserve(Pin->LinkedTo.Num());
		for (UEdGraphPin* Linked : Pin->LinkedTo)
			if (Linked && Linked->GetOwningNode())
				Entry.LinkedTo.Add({Linked->GetOwningNode()->NodeGuid, Linked->PinName, Linked->Direction});
		Journal.RemovalLinkOrders.Add(MoveTemp(Entry));
	};
	for (UEdGraphPin* Pin : Node->Pins)
	{
		Capture(Pin);
		if (Pin)
			for (UEdGraphPin* Linked : Pin->LinkedTo) Capture(Linked);
	}
}

bool RestoreRemovalLinkOrders(UBlueprint* Blueprint, const FGraphPatchJournal& Journal)
{
	for (const FGraphPatchJournal::FRemovalLinkOrder& Entry : Journal.RemovalLinkOrders)
	{
		UEdGraphNode* Node = FCortexGraphMigrationOps::FindNodeByGuid(Blueprint, Entry.Pin.NodeGuid);
		UEdGraphPin* Pin = Node ? Node->FindPin(Entry.Pin.PinName, Entry.Pin.Direction) : nullptr;
		if (!Pin || Pin->LinkedTo.Num() != Entry.LinkedTo.Num()) return false;
		TArray<UEdGraphPin*> Ordered;
		Ordered.Reserve(Entry.LinkedTo.Num());
		for (const FGraphPatchJournal::FPinLinkTarget& Link : Entry.LinkedTo)
		{
			UEdGraphNode* Other = FCortexGraphMigrationOps::FindNodeByGuid(Blueprint, Link.NodeGuid);
			UEdGraphPin* Linked = Other ? Other->FindPin(Link.PinName, Link.Direction) : nullptr;
			// Reorder only a completely restored reciprocal set; never manufacture or hide a link.
			if (!Linked || !Pin->LinkedTo.Contains(Linked) || !Linked->LinkedTo.Contains(Pin)
				|| Ordered.Contains(Linked)) return false;
			Ordered.Add(Linked);
		}
		Pin->LinkedTo = MoveTemp(Ordered);
	}
	return true;
}

/**
 * Journals the complete pre-removal identity of a node the migration detaches. The object itself is
 * kept alive by the journal, so recovery re-registers the same node and its identity (including the
 * object name the authoring fingerprint compares) is restored exactly.
 */
void JournalNodeRemoved(UEdGraphNode* Node, FGraphPatchJournal& Journal)
{
	if (!Node || !Node->NodeGuid.IsValid()) return;
	for (const FGraphPatchJournal::FRemovedNodeEntry& Existing : Journal.RemovedNodes)
	{
		if (Existing.NodeGuid == Node->NodeGuid) return;
	}
	FGraphPatchJournal::FRemovedNodeEntry Entry;
	Entry.NodeGuid = Node->NodeGuid;
	Entry.GraphGuid = Node->GetGraph() ? Node->GetGraph()->GraphGuid : FGuid();
	Entry.NodeIndex = Node->GetGraph() ? Node->GetGraph()->Nodes.IndexOfByKey(Node) : INDEX_NONE;
	Entry.NodePosX = Node->NodePosX;
	Entry.NodePosY = Node->NodePosY;
	Entry.NodeComment = Node->NodeComment;
	Entry.bCommentBubblePinned = Node->bCommentBubblePinned;
	Entry.bCommentBubbleVisible = Node->bCommentBubbleVisible;
	Entry.EnabledState = static_cast<int32>(Node->GetDesiredEnabledState());
	Entry.bUserSetEnabledState = Node->HasUserSetTheEnabledState();
	Entry.bForceDisplayAsDisabled = Node->IsDisplayAsDisabledForced();
	if (const UK2Node_Event* Event = Cast<UK2Node_Event>(Node))
	{
		Entry.bOverrideFunction = Event->bOverrideFunction;
		Entry.EventReference = Event->EventReference;
		Entry.CustomFunctionName = Event->CustomFunctionName;
	}
	else if (const UK2Node_FunctionEntry* FunctionEntry = Cast<UK2Node_FunctionEntry>(Node))
	{
		Entry.MemberName = FunctionEntry->FunctionReference.GetMemberName();
		Entry.MemberParentClass = FunctionEntry->FunctionReference.GetMemberParentClass();
	}
	else if (const UK2Node_FunctionResult* FunctionResult = Cast<UK2Node_FunctionResult>(Node))
	{
		Entry.MemberName = FunctionResult->FunctionReference.GetMemberName();
		Entry.MemberParentClass = FunctionResult->FunctionReference.GetMemberParentClass();
	}
	else if (const UK2Node_Variable* Variable = Cast<UK2Node_Variable>(Node))
	{
		Entry.MemberName = Variable->VariableReference.GetMemberName();
		Entry.MemberParentClass = Variable->VariableReference.GetMemberParentClass();
	}
	if (const UK2Node_CustomEvent* const CustomEvent = Cast<UK2Node_CustomEvent>(Node))
	{
		Entry.bCallInEditor = CustomEvent->bCallInEditor;
	}
	if (const UK2Node_ComponentBoundEvent* const BoundEvent = Cast<UK2Node_ComponentBoundEvent>(Node))
	{
		Entry.ComponentPropertyName = BoundEvent->ComponentPropertyName;
		Entry.DelegatePropertyName = BoundEvent->DelegatePropertyName;
		Entry.DelegateOwnerClass = BoundEvent->DelegateOwnerClass;
	}
	Entry.Node = Node;
	Entry.Snapshot = MakeNodePinSnapshot(Node);
	Journal.RemovedNodes.Add(MoveTemp(Entry));
}

bool RestoreNodePinState(
	UBlueprint* Blueprint,
	const FGraphPatchJournal& Journal,
	const FGraphPatchJournal::FNodePinSnapshot& Snapshot);

/**
 * Re-registers every detached node in its original graph and restores its complete state. Existing
 * nodes are never destroyed, so the restored node keeps its object identity and one authoring
 * fingerprint comparison proves the whole body came back.
 */
bool RestoreRemovedNodes(UBlueprint* Blueprint, const FGraphPatchJournal& Journal)
{
	TArray<UEdGraph*> Graphs;
	Blueprint->GetAllGraphs(Graphs);
	for (int32 Index = Journal.RemovedNodes.Num() - 1; Index >= 0; --Index)
	{
		const FGraphPatchJournal::FRemovedNodeEntry& Entry = Journal.RemovedNodes[Index];
		UEdGraph* Graph = nullptr;
		for (UEdGraph* Candidate : Graphs)
		{
			if (Candidate && Candidate->GraphGuid == Entry.GraphGuid)
			{
				Graph = Candidate;
				break;
			}
		}
		if (!Graph) return false;
		UEdGraphNode* Node = nullptr;
		for (UEdGraphNode* Candidate : Graph->Nodes)
		{
			if (Candidate && Candidate->NodeGuid == Entry.NodeGuid)
			{
				Node = Candidate;
				break;
			}
		}
		if (!Node)
		{
			if (!IsValid(Entry.Node)) return false;
			if (Entry.NodeIndex < 0 || Entry.NodeIndex > Graph->Nodes.Num()) return false;
			Node = Entry.Node;
			Graph->AddNode(Node, false, false);
			// Append alone changes scan work and invalidates an otherwise restored reviewed intent.
			// Removal entries replay in reverse, so each immediate pre-removal index is valid again.
			Graph->Nodes.RemoveAt(Graph->Nodes.Num() - 1);
			Graph->Nodes.Insert(Node, Entry.NodeIndex);
		}
		Node->Modify();
		Node->NodeGuid = Entry.NodeGuid;
		Node->NodePosX = Entry.NodePosX;
		Node->NodePosY = Entry.NodePosY;
		Node->NodeComment = Entry.NodeComment;
		Node->bCommentBubblePinned = Entry.bCommentBubblePinned;
		Node->bCommentBubbleVisible = Entry.bCommentBubbleVisible;
		Node->SetEnabledState(static_cast<ENodeEnabledState>(Entry.EnabledState), Entry.bUserSetEnabledState);
		Node->SetForceDisplayAsDisabled(Entry.bForceDisplayAsDisabled);
		if (UK2Node_Event* Event = Cast<UK2Node_Event>(Node))
		{
			Event->bOverrideFunction = Entry.bOverrideFunction;
			Event->EventReference = Entry.EventReference;
		}
		else if (UK2Node_FunctionEntry* FunctionEntry = Cast<UK2Node_FunctionEntry>(Node))
		{
			if (Entry.MemberParentClass) FunctionEntry->FunctionReference.SetExternalMember(Entry.MemberName, Entry.MemberParentClass);
		}
		else if (UK2Node_FunctionResult* FunctionResult = Cast<UK2Node_FunctionResult>(Node))
		{
			if (Entry.MemberParentClass) FunctionResult->FunctionReference.SetExternalMember(Entry.MemberName, Entry.MemberParentClass);
		}
		else if (UK2Node_Variable* Variable = Cast<UK2Node_Variable>(Node))
		{
			if (Entry.MemberParentClass) Variable->VariableReference.SetExternalMember(Entry.MemberName, Entry.MemberParentClass);
		}
		// The authoring fingerprint of a component-bound event sees only its class and override flag,
		// so the binding identity it must bring back is compared field by field instead of being
		// assumed restored from an equal hash.
		if (const UK2Node_ComponentBoundEvent* const BoundEvent = Cast<UK2Node_ComponentBoundEvent>(Node))
		{
			if (BoundEvent->ComponentPropertyName != Entry.ComponentPropertyName
				|| BoundEvent->DelegatePropertyName != Entry.DelegatePropertyName
				|| BoundEvent->DelegateOwnerClass.Get() != Entry.DelegateOwnerClass
				|| BoundEvent->CustomFunctionName != Entry.CustomFunctionName)
			{
				return false;
			}
		}
		if (!RestoreNodePinState(Blueprint, Journal, Entry.Snapshot)) return false;
		Graph->NotifyGraphChanged();
	}
	return true;
}

/**
 * Re-applies the captured pre-removal state after a completed removal batch or after a rollback, and
 * proves the invariant it exists for: a create node that had a delegate link before the operation must
 * still have one unless the operation removed it, because a create node without a delegate link cannot
 * resolve a signature and the compiler reports a nameless create event. `bRefuseUnlinkedProducer` is set
 * on the success path, where refusing is correct; on the rollback path the links are restored, so only
 * the repaired selection is verified there.
 */
bool ReapplyPreRemovalState(
	UBlueprint* Blueprint,
	const FGraphPatchJournal& Journal,
	const bool bRefuseUnlinkedProducer)
{
	for (const FGraphPatchJournal::FPreRemovalNodeState& State : Journal.PreRemovalState)
	{
		UEdGraphNode* const Node = FCortexGraphMigrationOps::FindNodeByGuid(Blueprint, State.NodeGuid);
		// A captured node the operation itself removed is expected to be gone; it is restored by the
		// journal on a rollback and simply absent after a success.
		if (!Node) continue;
		UK2Node_CreateDelegate* const CreateDelegate = Cast<UK2Node_CreateDelegate>(Node);
		if (!CreateDelegate) continue;
		if (!State.DelegateFunctionName.IsNone())
		{
			CreateDelegate->SetFunction(State.DelegateFunctionName);
		}
		if (CreateDelegate->GetFunctionName() != State.DelegateFunctionName) return false;
		const UEdGraphPin* const DelegateOut = CreateDelegate->GetDelegateOutPin();
		const bool bHasLink = DelegateOut && DelegateOut->LinkedTo.Num() > 0;
		if (State.bHadDelegateLink && !bHasLink && bRefuseUnlinkedProducer) return false;
		if (bHasLink && (!CreateDelegate->GetScopeClass() || !CreateDelegate->GetDelegateSignature())) return false;
	}
	return true;
}

/** Re-inserts the shadowing member a migration removed, with its exact captured description. */
bool RestoreRemovedMember(UBlueprint* Blueprint, FGraphPatchJournal& Journal)
{
	if (!Journal.bMemberCaptured) return true;
	FCortexCommandResult MemberError;
	if (!FCortexGraphMigrationOps::RestoreShadowingMember(Blueprint, Journal.Member.Captured, Journal.Member.Index, MemberError))
	{
		return false;
	}
	// The authoring fingerprint cannot see rep-notify, replication, metadata or the remaining pin-type
	// flags, so restoration is proven field by field here; a lost field is an unverified recovery.
	FString MemberFailure;
	if (!FCortexGraphMigrationOps::MemberMatchesCapture(Blueprint, Journal.Member.Name, Journal.Member.Captured, MemberFailure))
	{
		Journal.Member.Diagnostic = MemberFailure;
		return false;
	}
	return true;
}

/**
 * Journals a pin's complete native default state. A tagged literal descriptor cannot represent an
 * unset default exactly (for example an empty integer pin reads back as 0), so the raw state is
 * captured instead of a lossy round-trip.
 */
void JournalPinDefault(UEdGraphPin* Pin, FGraphPatchJournal& Journal)
{
	if (!Pin) return;
	FGraphPatchJournal::FDefaultEntry Entry;
	const UEdGraphNode* OwningNode = Pin->GetOwningNode();
	Entry.NodeGuid = OwningNode ? OwningNode->NodeGuid : FGuid();
	Entry.PinName = Pin->PinName;
	Entry.PriorDefaultValue = Pin->DefaultValue;
	Entry.PriorDefaultTextValue = Pin->DefaultTextValue;
	Entry.bPriorDefaultObjectSet = Pin->DefaultObject != nullptr;
	Entry.PriorDefaultObjectPath = Pin->DefaultObject ? Pin->DefaultObject->GetPathName() : FString();
	Journal.Defaults.Add(MoveTemp(Entry));
	if (!Journal.WasNodeCreated(Entry.NodeGuid))
	{
		JournalNodePins(Pin->GetOwningNode(), Journal);
	}
}

void JournalNodeState(UEdGraphNode* Node, FGraphPatchJournal& Journal)
{
	if (!Node || !Node->NodeGuid.IsValid()) return;
	for (const FGraphPatchJournal::FNodeStateEntry& Existing : Journal.NodeStates)
	{
		if (Existing.NodeGuid == Node->NodeGuid) return;
	}
	FGraphPatchJournal::FNodeStateEntry Entry;
	Entry.NodeGuid = Node->NodeGuid;
	Entry.Comment = Node->NodeComment;
	Entry.EnabledState = Node->GetDesiredEnabledState();
	Entry.bUserSetEnabledState = Node->HasUserSetTheEnabledState();
	Entry.bForceDisplayAsDisabled = Node->IsDisplayAsDisabledForced();
	Entry.bCommentBubblePinned = Node->bCommentBubblePinned;
	Entry.bCommentBubbleVisible = Node->bCommentBubbleVisible;
	Journal.NodeStates.Add(MoveTemp(Entry));
}

void RestorePinDefault(UEdGraphPin* Pin, const FGraphPatchJournal::FDefaultEntry& Entry)
{
	UEdGraphNode* OwningNode = Pin->GetOwningNode();
	OwningNode->Modify();
	UEdGraph* OwningGraph = OwningNode->GetGraph();
	if (OwningGraph)
	{
		OwningGraph->Modify();
	}
	UObject* PriorObject = nullptr;
	if (Entry.bPriorDefaultObjectSet)
	{
		PriorObject = FindObject<UObject>(nullptr, *Entry.PriorDefaultObjectPath);
	}
	Pin->DefaultValue = Entry.PriorDefaultValue;
	Pin->DefaultObject = PriorObject;
	Pin->DefaultTextValue = Entry.PriorDefaultTextValue;
	if (OwningGraph)
	{
		OwningGraph->NotifyGraphChanged();
	}
}

void FindNodeByGuid(UBlueprint* Blueprint, const FGuid& NodeGuid, UEdGraphNode*& OutNode)
{
	OutNode = nullptr;
	if (!Blueprint || !NodeGuid.IsValid()) return;
	TArray<UEdGraph*> Graphs;
	Blueprint->GetAllGraphs(Graphs);
	for (UEdGraph* Graph : Graphs)
	{
		if (!Graph) continue;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node && Node->NodeGuid == NodeGuid)
			{
				OutNode = Node;
				return;
			}
		}
	}
}

bool RestorePinState(UEdGraphPin* Pin, const FGraphPatchJournal::FPinStateEntry& Entry)
{
	UObject* PriorObject = nullptr;
	if (!Entry.DefaultObjectPath.IsEmpty())
	{
		PriorObject = FindObject<UObject>(nullptr, *Entry.DefaultObjectPath);
		if (!PriorObject)
		{
			// A recorded default object vanished: recovery cannot be verified, so fail closed.
			return false;
		}
	}
	Pin->PinType = Entry.PinType;
	Pin->DefaultValue = Entry.DefaultValue;
	Pin->DefaultObject = PriorObject;
	Pin->DefaultTextValue = Entry.DefaultTextValue;
	return true;
}

/**
 * Canonical identity of one journaled link endpoint. The direction is part of it because one node can
 * carry an input and an output under the same name, and a direction-blind key would resolve the link
 * to the wrong pin.
 */
FString LinkTargetKey(const FGuid& NodeGuid, const FName PinName, const EEdGraphPinDirection Direction)
{
	return FString::Printf(TEXT("%s.%s|dir=%d"), *NodeGuid.ToString(), *PinName.ToString(),
		static_cast<int32>(Direction));
}

/** Canonical identity of one journaled pin of a node: its name and its direction. */
FString SnapshotPinKey(const FName PinName, const EEdGraphPinDirection Direction)
{
	return FString::Printf(TEXT("%s|dir=%d"), *PinName.ToString(), static_cast<int32>(Direction));
}

/**
 * Restores one existing node's complete pin identity after an apply, including the class-driven
 * reconstruction a class-pin default triggers. The engine lifecycle the apply ran
 * (PinDefaultValueChanged then ReconstructNode) is replayed so class-dependent pins are rebuilt
 * from the restored class, then the journaled pin set, defaults and durable links are reconciled.
 */
bool RestoreNodePinState(
	UBlueprint* Blueprint,
	const FGraphPatchJournal& Journal,
	const FGraphPatchJournal::FNodePinSnapshot& Snapshot)
{
	UEdGraphNode* Node = nullptr;
	FindNodeByGuid(Blueprint, Snapshot.NodeGuid, Node);
	if (!Node)
	{
		return false;
	}
	Node->Modify();
	UEdGraph* Graph = Node->GetGraph();
	if (Graph)
	{
		Graph->Modify();
	}

	// Every lookup resolves a journaled pin by its name *and* its direction: a migrated native
	// signature can leave an input and a historic output under one name on the same node, and a
	// name-only lookup would adopt the wrong pin, then restore the output's state onto the input.
	auto FindJournaledPin = [Node](const FGraphPatchJournal::FPinStateEntry& Entry)
	{
		return Node->FindPin(Entry.PinName, Entry.Direction);
	};

	// 1. Put every pin the node still has back into its journaled state. The class default has to
	//    be restored before the replay, because the replay rebuilds pins from the class it reads.
	for (const FGraphPatchJournal::FPinStateEntry& Entry : Snapshot.Pins)
	{
		if (UEdGraphPin* Pin = FindJournaledPin(Entry))
		{
			if (!RestorePinState(Pin, Entry)) return false;
		}
	}

	// 2. Replay the apply lifecycle when a class-pin default rebuilt the class-dependent pins.
	if (UK2Node_ConstructObjectFromClass* Construct = Cast<UK2Node_ConstructObjectFromClass>(Node))
	{
		UEdGraphPin* ClassPin = Construct->GetClassPin();
		if (ClassPin && Journal.WasPinDefaulted(Snapshot.NodeGuid, ClassPin->PinName))
		{
			const bool bPreviousDisableOrphanSaving = Construct->bDisableOrphanPinSaving;
			Construct->bDisableOrphanPinSaving = true;
			Construct->PinDefaultValueChanged(ClassPin);
			Construct->ReconstructNode();
			Construct->bDisableOrphanPinSaving = bPreviousDisableOrphanSaving;
		}
	}

	// 3. Reconcile the pin set: drop what the reconstruction added, recreate what it removed.
	TSet<FString> SnapshotPinKeys;
	for (const FGraphPatchJournal::FPinStateEntry& Entry : Snapshot.Pins)
	{
		SnapshotPinKeys.Add(SnapshotPinKey(Entry.PinName, Entry.Direction));
	}
	TArray<UEdGraphPin*> CurrentPins = Node->Pins;
	for (UEdGraphPin* Pin : CurrentPins)
	{
		if (!Pin || Pin->ParentPin != nullptr) continue;
		if (SnapshotPinKeys.Contains(SnapshotPinKey(Pin->PinName, Pin->Direction))) continue;
		const FName RemovedPinName = Pin->PinName;
		const EEdGraphPinDirection RemovedDirection = Pin->Direction;
		Node->RemovePin(Pin);
		if (Node->FindPin(RemovedPinName, RemovedDirection))
		{
			return false;
		}
	}
	for (const FGraphPatchJournal::FPinStateEntry& Entry : Snapshot.Pins)
	{
		UEdGraphPin* Pin = FindJournaledPin(Entry);
		if (!Pin)
		{
			if (Entry.bSplitChild)
			{
				// Split children cannot be recreated faithfully; recovery must fail closed.
				return false;
			}
			Pin = Node->CreatePin(Entry.Direction, Entry.PinType, Entry.PinName);
		}
		if (!Pin || !RestorePinState(Pin, Entry))
		{
			return false;
		}
		if (Entry.PinId.IsValid())
		{
			// Reinstate the journaled identity. `FindPinById` and `FEdGraphPinReference` resolve a pin
			// by its GUID, so a recreated pin that kept only its name and direction would leave every
			// existing pin-ID reference dangling although the readback reports the pin as restored.
			Pin->PinId = Entry.PinId;
		}
	}

	// 4. Reconcile the durable link set through the schema.
	const UEdGraphSchema* Schema = Graph ? Graph->GetSchema() : nullptr;
	// 4a. Clear the orphan/connectability flags first: the K2 schema refuses any new connection that
	//     involves an orphaned pin, so a link could never be re-created while the pin still claims its
	//     pre-request orphan state. The journaled values are restored in step 5, after every link is
	//     back, which is why a rolled-back orphan pin must never be reported as restored before them.
	for (const FGraphPatchJournal::FPinStateEntry& Entry : Snapshot.Pins)
	{
		if (UEdGraphPin* Pin = FindJournaledPin(Entry))
		{
			Pin->bOrphanedPin = false;
			Pin->bNotConnectable = false;
		}
	}
	for (const FGraphPatchJournal::FPinStateEntry& Entry : Snapshot.Pins)
	{
		UEdGraphPin* Pin = FindJournaledPin(Entry);
		if (!Pin)
		{
			return false;
		}
		TSet<FString> DesiredLinks;
		for (const FGraphPatchJournal::FPinLinkTarget& Link : Entry.LinkedTo)
		{
			DesiredLinks.Add(LinkTargetKey(Link.NodeGuid, Link.PinName, Link.Direction));
		}
		TArray<UEdGraphPin*> CurrentLinks = Pin->LinkedTo;
		for (UEdGraphPin* LinkedPin : CurrentLinks)
		{
			UEdGraphNode* LinkedNode = LinkedPin ? LinkedPin->GetOwningNode() : nullptr;
			if (!LinkedNode || !DesiredLinks.Contains(
				LinkTargetKey(LinkedNode->NodeGuid, LinkedPin->PinName, LinkedPin->Direction)))
			{
				Pin->BreakLinkTo(LinkedPin);
			}
		}
		for (const FGraphPatchJournal::FPinLinkTarget& Link : Entry.LinkedTo)
		{
			UEdGraphNode* LinkedNode = nullptr;
			FindNodeByGuid(Blueprint, Link.NodeGuid, LinkedNode);
			UEdGraphPin* LinkedPin = LinkedNode ? LinkedNode->FindPin(Link.PinName, Link.Direction) : nullptr;
			if (!LinkedPin)
			{
				return false;
			}
			if (Pin->LinkedTo.Contains(LinkedPin)) continue;
			if (!Schema || !Schema->TryCreateConnection(Pin, LinkedPin))
			{
				return false;
			}
		}
	}

	// 5. Restore the orphan/connectability flags only after every link is back. The schema refuses any
	//    new connection involving an orphaned pin, so setting these during step 4 would make every
	//    recovery of an orphaned pin fail closed. The authoring fingerprint cannot see either flag,
	//    which is why recovery proves them here instead of inferring them from the hash.
	for (const FGraphPatchJournal::FPinStateEntry& Entry : Snapshot.Pins)
	{
		UEdGraphPin* Pin = FindJournaledPin(Entry);
		if (!Pin)
		{
			return false;
		}
		Pin->bOrphanedPin = Entry.bOrphanedPin;
		Pin->bNotConnectable = Entry.bNotConnectable;
	}

	if (Graph)
	{
		Graph->NotifyGraphChanged();
	}
	return true;
}

/**
 * Reverses the node-level changes of a `retarget_calls` apply that the pin snapshots cannot express: the function reference
 * or cast target of every re-pointed node returns (and the node is reconstructed from it), the replacement nodes are
 * destroyed and the replaced message nodes are registered again at their exact positions. Every link of a touched node is
 * broken first, so the reconstruction neither orphans nor re-links anything; the pin snapshots re-make the links.
 */
bool RestoreRetargetNodes(UBlueprint* Blueprint, const FGraphPatchJournal& Journal)
{
	for (int32 Index = Journal.RetargetStates.Num() - 1; Index >= 0; --Index)
	{
		const FGraphPatchJournal::FRetargetNodeState& State = Journal.RetargetStates[Index];
		UEdGraph* const Graph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, State.GraphGuid);
		UEdGraphNode* const Node = FCortexGraphMigrationOps::FindNodeByGuidInGraph(Graph, State.NodeGuid);
		if (!Node) return false;
		Node->Modify();
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin) Pin->BreakAllPinLinks();
		}
		bool bRestored = false;
		if (State.bIsCast)
		{
			if (UK2Node_DynamicCast* const CastNode = Cast<UK2Node_DynamicCast>(Node))
			{
				UClass* const Target = State.CastTargetType.Get();
				if (!Target) return false;
				CastNode->TargetType = Target;
				bRestored = true;
			}
		}
		else if (UK2Node_CallFunction* const Call = Cast<UK2Node_CallFunction>(Node))
		{
			Call->FunctionReference = State.FunctionReference;
			bRestored = true;
		}
		if (!bRestored) return false;
		const bool bPreviousOrphanSaving = Node->bDisableOrphanPinSaving;
		Node->bDisableOrphanPinSaving = true;
		Node->ReconstructNode();
		Node->bDisableOrphanPinSaving = bPreviousOrphanSaving;
		// The reconstruction allocates the unsplit pins; the member pins the snapshots name come back by splitting again.
		for (const TPair<FName, EEdGraphPinDirection>& Split : State.SplitPins)
		{
			UEdGraphPin* const Parent = Node->FindPin(Split.Key, Split.Value);
			if (!Parent) return false;
			if (Parent->SubPins.IsEmpty())
			{
				GetDefault<UEdGraphSchema_K2>()->SplitPin(Parent, false);
			}
			if (Parent->SubPins.IsEmpty()) return false;
		}
	}
	for (int32 Index = Journal.RetargetCreated.Num() - 1; Index >= 0; --Index)
	{
		UEdGraph* const Graph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, Journal.RetargetCreated[Index].GraphGuid);
		if (UEdGraphNode* const Created = FCortexGraphMigrationOps::FindNodeByGuidInGraph(Graph, Journal.RetargetCreated[Index].NodeGuid))
		{
			Created->DestroyNode();
		}
	}
	return RestoreRemovedNodes(Blueprint, Journal);
}

/** Reverses the journal in reverse order. Returns false when a recorded change cannot be undone. */
bool RestoreJournal(UBlueprint* Blueprint, FGraphPatchJournal& Journal)
{
	for (int32 Index = Journal.Links.Num() - 1; Index >= 0; --Index)
	{
		UEdGraphNode* SourceNode = nullptr;
		UEdGraphNode* TargetNode = nullptr;
		FindNodeByGuid(Blueprint, Journal.Links[Index].SourceNodeGuid, SourceNode);
		FindNodeByGuid(Blueprint, Journal.Links[Index].TargetNodeGuid, TargetNode);
		UEdGraphPin* SourcePin = SourceNode ? SourceNode->FindPin(Journal.Links[Index].SourcePinName) : nullptr;
		UEdGraphPin* TargetPin = TargetNode ? TargetNode->FindPin(Journal.Links[Index].TargetPinName) : nullptr;
		if (SourcePin && TargetPin && SourcePin->LinkedTo.Contains(TargetPin))
		{
			SourcePin->BreakLinkTo(TargetPin);
		}
	}
	// Transfer links are reversed inside the graph that owns them, for the same reason their nodes
	// are: a move's duplicate-identity window must never let recovery break a source link.
	for (int32 Index = Journal.GraphLinks.Num() - 1; Index >= 0; --Index)
	{
		UEdGraph* Graph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, Journal.GraphLinks[Index].GraphGuid);
		UEdGraphNode* SourceNode = FCortexGraphMigrationOps::FindNodeByGuidInGraph(Graph, Journal.GraphLinks[Index].SourceNodeGuid);
		UEdGraphNode* TargetNode = FCortexGraphMigrationOps::FindNodeByGuidInGraph(Graph, Journal.GraphLinks[Index].TargetNodeGuid);
		UEdGraphPin* SourcePin = SourceNode ? SourceNode->FindPin(Journal.GraphLinks[Index].SourcePinName) : nullptr;
		UEdGraphPin* TargetPin = TargetNode ? TargetNode->FindPin(Journal.GraphLinks[Index].TargetPinName) : nullptr;
		if (SourcePin && TargetPin && SourcePin->LinkedTo.Contains(TargetPin))
		{
			SourcePin->BreakLinkTo(TargetPin);
		}
	}

	// A retarget re-pointed call and cast nodes and (message -> call) replaced nodes by new ones. Before any snapshot is
	// replayed, the old references return, the replacement nodes are gone and the replaced nodes are registered again, so
	// every pin the snapshots name exists under its original name.
	if (Journal.bRetargetApply && !RestoreRetargetNodes(Blueprint, Journal)) return false;

	// Existing nodes are restored by full pin identity first: a class-pin apply rebuilds the
	// class-dependent pin set, which a default-only restore leaves diverged.
	for (const FGraphPatchJournal::FNodePinSnapshot& Snapshot : Journal.NodePins)
	{
		if (!RestoreNodePinState(Blueprint, Journal, Snapshot)) return false;
	}

	for (int32 Index = Journal.Defaults.Num() - 1; Index >= 0; --Index)
	{
		UEdGraphNode* Node = nullptr;
		FindNodeByGuid(Blueprint, Journal.Defaults[Index].NodeGuid, Node);
		UEdGraphPin* Pin = Node ? Node->FindPin(Journal.Defaults[Index].PinName) : nullptr;
		if (!Pin)
		{
			// A default recorded on a node this patch created disappears with that node.
			if (Journal.WasNodeCreated(Journal.Defaults[Index].NodeGuid)) continue;
			return false;
		}
		if (Journal.Defaults[Index].bPriorDefaultObjectSet
			&& FindObject<UObject>(nullptr, *Journal.Defaults[Index].PriorDefaultObjectPath) == nullptr)
		{
			return false;
		}
		RestorePinDefault(Pin, Journal.Defaults[Index]);
	}

	for (int32 Index = Journal.NodeStates.Num() - 1; Index >= 0; --Index)
	{
		UEdGraphNode* Node = nullptr;
		FindNodeByGuid(Blueprint, Journal.NodeStates[Index].NodeGuid, Node);
		if (!Node) continue;
		Node->Modify();
		Node->NodeComment = Journal.NodeStates[Index].Comment;
		Node->SetEnabledState(Journal.NodeStates[Index].EnabledState, Journal.NodeStates[Index].bUserSetEnabledState);
		Node->SetForceDisplayAsDisabled(Journal.NodeStates[Index].bForceDisplayAsDisabled);
		Node->bCommentBubblePinned = Journal.NodeStates[Index].bCommentBubblePinned;
		Node->bCommentBubbleVisible = Journal.NodeStates[Index].bCommentBubbleVisible;
	}

	for (int32 Index = Journal.NodePositions.Num() - 1; Index >= 0; --Index)
	{
		UEdGraphNode* Node = nullptr;
		FindNodeByGuid(Blueprint, Journal.NodePositions[Index].NodeGuid, Node);
		if (!Node) continue;
		Node->Modify();
		Node->NodePosX = Journal.NodePositions[Index].X;
		Node->NodePosY = Journal.NodePositions[Index].Y;
	}

	for (int32 Index = Journal.AddedNodeGuids.Num() - 1; Index >= 0; --Index)
	{
		UEdGraphNode* Node = nullptr;
		FindNodeByGuid(Blueprint, Journal.AddedNodeGuids[Index], Node);
		if (Node)
		{
			Node->DestroyNode();
		}
	}
	// A transfer's created nodes are reversed inside their own graph: while a move still has its
	// source nodes registered, one identity is owned by two graphs and only the graph-scoped lookup
	// is unambiguous.
	for (int32 Index = Journal.AddedNodeRefs.Num() - 1; Index >= 0; --Index)
	{
		UEdGraph* Graph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, Journal.AddedNodeRefs[Index].GraphGuid);
		UEdGraphNode* Node = FCortexGraphMigrationOps::FindNodeByGuidInGraph(Graph, Journal.AddedNodeRefs[Index].NodeGuid);
		if (Node)
		{
			Node->DestroyNode();
		}
	}

	// Detached nodes are re-registered only after everything this patch created is gone, so the
	// preserved downstream pins are free again and the journaled links can be re-created exactly.
	// The interface list returns before the detached nodes are re-registered: their graphs are found through it.
	if (!Journal.InterfaceCapture.Restore(Blueprint, Journal.InterfaceDiagnostic)) return false;
	if (!RestoreRemovedNodes(Blueprint, Journal)) return false;
	if (!RestoreRemovedMember(Blueprint, Journal)) return false;
	if (!RestoreRemovalLinkOrders(Blueprint, Journal)) return false;

	for (int32 Index = Journal.AddedGraphs.Num() - 1; Index >= 0; --Index)
	{
		if (Journal.AddedGraphs[Index])
		{
			FBlueprintEditorUtils::RemoveGraph(Blueprint, Journal.AddedGraphs[Index]);
		}
	}

	// The rollback invariant for the state that link churn clears: a removal breaks the delegate links of
	// the nodes it reaches, and the engine's own node maintenance then clears a create node's selection -
	// including on candidates and on adjacent producers that were never removed themselves. Once every
	// node, pin, link and added graph is back (or gone), the pre-removal capture is re-applied and verified
	// for every captured node that is still present.
	if (!ReapplyPreRemovalState(Blueprint, Journal, /*bRefuseUnlinkedProducer=*/false)) return false;
	return true;
}

bool RestoredAuthoringMatches(UBlueprint* Blueprint, const TSharedPtr<FJsonObject>& FingerprintBefore)
{
	const TSharedPtr<FJsonObject> Restored = FCortexGraphPatchState::ComputeFingerprint(Blueprint);
	return Restored.IsValid() && FingerprintBefore.IsValid()
		&& Restored->GetStringField(TEXT("graph_authoring_hash"))
			== FingerprintBefore->GetStringField(TEXT("graph_authoring_hash"));
}

/** Compiles the target exactly once, reporting the real operation and preserving diagnostics. */
bool CompileTargetBlueprint(UBlueprint* Blueprint, const FName Operation, TArray<FString>& OutDiagnostics)
{
	NotifyOperation(Operation, Blueprint);
#if WITH_AUTOMATION_TESTS
	// Isolate the coordinator's failed-recovery policy from compiler-side Blueprint mutations.
	// This test-only result seam preserves source/generated state while exercising both real
	// operation notifications and the same failure branch as a failed compiler invocation.
	if (ShouldInjectApplyFault(TEXT("retirement_compile_result_failure")))
	{
		Blueprint->Status = BS_Error;
		OutDiagnostics.Add(TEXT("test: compile result failure with BS_Error preserved"));
		return false;
	}
#endif
	FCompilerResultsLog Log;
	Log.bAnnotateMentionedNodes = false;
	// SkipSave: persistence is owned by the request's explicit save flag, never by the editor's Save on Compile preference.
	FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::SkipSave, &Log);
	FCortexGraphPatchOps::CollectCompilerDiagnostics(Log, OutDiagnostics);
	return Log.NumErrors == 0 && Blueprint->Status != BS_Error;
}

bool ResolveLiveNode(
	UBlueprint* Blueprint,
	const FCortexGraphPatchLocators& Locators,
	const FString& Identity,
	UEdGraphNode*& OutNode)
{
	OutNode = nullptr;
	FGuid NodeGuid;
	if (Identity == TEXT("entry"))
	{
		if (!Locators.bHasEntryNode) return false;
		NodeGuid = Locators.EntryNodeGuid;
	}
	else if (Identity == TEXT("result") && !Locators.NodeGuidByClientId.Contains(Identity))
	{
		if (!Locators.bHasResultNode) return false;
		NodeGuid = Locators.ResultNodeGuid;
	}
	else if (Identity == TEXT("parent_call") && !Locators.NodeGuidByClientId.Contains(Identity))
	{
		if (!Locators.bHasParentCallNode) return false;
		NodeGuid = Locators.ParentCallNodeGuid;
	}
	else if (const FGuid* Mapped = Locators.NodeGuidByClientId.Find(Identity))
	{
		NodeGuid = *Mapped;
	}
	else if (!FGuid::Parse(Identity, NodeGuid))
	{
		return false;
	}
	FindNodeByGuid(Blueprint, NodeGuid, OutNode);
	return OutNode != nullptr;
}

bool RequestedOwnerDeclared(const TSharedPtr<FJsonObject>& Params, const TCHAR* MemberField)
{
	if (!Params.IsValid()) return false;
	FString Member;
	if (Params->TryGetStringField(MemberField, Member) && Member.Contains(TEXT("."))) return true;
	return Params->HasField(TEXT("owner_class")) || Params->HasField(TEXT("variable_class"));
}

FString DeclaredOwnerPath(UClass* OwnerClass)
{
	if (!OwnerClass)
	{
		return FString(TEXT("none"));
	}
	// A Blueprint's skeleton class and its generated class declare the same members: the engine moves
	// a member reference between them as it compiles, so comparing the raw class path would report a
	// symbol mismatch for a node that names exactly the planned declaration on the same Blueprint.
	if (const UBlueprint* OwningBlueprint = Cast<UBlueprint>(OwnerClass->ClassGeneratedBy))
	{
		if (UClass* GeneratedClass = OwningBlueprint->GeneratedClass)
		{
			return GeneratedClass->GetPathName();
		}
	}
	return OwnerClass->GetPathName();
}

/** Compares the re-resolved request symbol of one planned node against the applied native state. */
bool CompareNodeSymbol(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& NodeJson,
	UEdGraphNode* Live,
	FName Family,
	FString& OutExpected,
	FString& OutActual,
	FString& OutFailure)
{
	OutExpected.Reset();
	OutActual.Reset();
	(void)Family;

	const TSharedPtr<FJsonObject>* ParamsPtr = nullptr;
	TSharedPtr<FJsonObject> Params;
	if (NodeJson->TryGetObjectField(TEXT("params"), ParamsPtr) && ParamsPtr && ParamsPtr->IsValid())
	{
		Params = *ParamsPtr;
	}

	if (const UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(Live))
	{
		FCortexResolvedSymbol Symbol;
		FCortexCommandResult SymbolError;
		if (!FCortexGraphSymbolResolver::ResolveFunction(Blueprint, Params, Symbol, SymbolError) || !Symbol.Function)
		{
			OutFailure = FString::Printf(TEXT("planned call symbol no longer resolves: %s"), *SymbolError.ErrorMessage);
			return false;
		}
		const bool bOwnerDeclared = RequestedOwnerDeclared(Params, TEXT("function_name"));
		UFunction* Target = Call->GetTargetFunction();
		OutExpected = bOwnerDeclared
			? FString::Printf(TEXT("%s|%s"), *Symbol.Function->GetName(), *DeclaredOwnerPath(Symbol.Function->GetOwnerClass()))
			: Symbol.Function->GetName();
		OutActual = Target
			? (bOwnerDeclared
				? FString::Printf(TEXT("%s|%s"), *Target->GetName(), *DeclaredOwnerPath(Target->GetOwnerClass()))
				: Target->GetName())
			: FString(TEXT("none"));
		return true;
	}

	if (const UK2Node_Variable* Variable = Cast<UK2Node_Variable>(Live))
	{
		const bool bWrite = Variable->IsA<UK2Node_VariableSet>();
		FCortexResolvedSymbol Symbol;
		FCortexCommandResult SymbolError;
		if (!FCortexGraphSymbolResolver::ResolveProperty(Blueprint, Params, bWrite, Symbol, SymbolError))
		{
			OutFailure = FString::Printf(TEXT("planned variable symbol no longer resolves: %s"), *SymbolError.ErrorMessage);
			return false;
		}
		const bool bOwnerDeclared = RequestedOwnerDeclared(Params, TEXT("variable_name"));
		const FString NativeName = Variable->VariableReference.GetMemberName().ToString();
		const FString NativeOwner = Variable->VariableReference.IsSelfContext()
			? FString(TEXT("self"))
			: DeclaredOwnerPath(Variable->VariableReference.GetMemberParentClass());
		// A member on the Blueprint's own hierarchy is planned as a self reference, which records no owner.
		// Without a declared owner the reference form is still part of the identity: a self getter must not
		// satisfy a request for an external one, or the reverse.
		const bool bNativeSelf = Variable->VariableReference.IsSelfContext();
		OutExpected = bOwnerDeclared
			? FString::Printf(TEXT("%s|%s"), *Symbol.MemberName.ToString(), Symbol.bSelfContext ? TEXT("self") : *Symbol.ContextClassPath)
			: (Symbol.bSelfContext ? Symbol.MemberName.ToString() : FString::Printf(TEXT("%s|external"), *Symbol.MemberName.ToString()));
		OutActual = bOwnerDeclared
			? FString::Printf(TEXT("%s|%s"), *NativeName, *NativeOwner)
			: (bNativeSelf ? NativeName : FString::Printf(TEXT("%s|external"), *NativeName));
		return true;
	}

	if (const UK2Node_ComponentBoundEvent* BoundEvent = Cast<UK2Node_ComponentBoundEvent>(Live))
	{
		FString ComponentName;
		FString DelegateName;
		if (!Params.IsValid()
			|| !Params->TryGetStringField(TEXT("component_name"), ComponentName)
			|| !Params->TryGetStringField(TEXT("delegate_name"), DelegateName))
		{
			// The family requires both selectors; a planned identity without them can never match.
			OutFailure = TEXT("planned component-bound event declares no component/delegate");
			return false;
		}
		OutExpected = FString::Printf(TEXT("%s|%s"), *ComponentName, *DelegateName);
		OutActual = FString::Printf(TEXT("%s|%s"),
			*BoundEvent->ComponentPropertyName.ToString(), *BoundEvent->DelegatePropertyName.ToString());
		return true;
	}

	if (const UK2Node_Event* Event = Cast<UK2Node_Event>(Live))
	{
		if (!Params.IsValid()) return true;
		if (!Params->HasField(TEXT("function_name")))
		{
			// An owner without a function name never identified an event: fail closed instead of
			// reporting a match for an uninitialized node.
			if (RequestedOwnerDeclared(Params, TEXT("function_name")))
			{
				OutFailure = TEXT("planned event selector declares an owner without a function name");
				return false;
			}
			return true;
		}
		FCortexResolvedSymbol Symbol;
		FCortexCommandResult SymbolError;
		if (!FCortexGraphSymbolResolver::ResolveFunction(Blueprint, Params, Symbol, SymbolError) || !Symbol.Function)
		{
			OutFailure = FString::Printf(TEXT("planned event symbol no longer resolves: %s"), *SymbolError.ErrorMessage);
			return false;
		}
		const bool bOwnerDeclared = RequestedOwnerDeclared(Params, TEXT("function_name"));
		const FString ActualOwner = Event->EventReference.GetMemberParentClass()
			? Event->EventReference.GetMemberParentClass()->GetPathName()
			: FString(TEXT("none"));
		// Apply stores the resolved request context (Symbol.ContextClass) in the event reference,
		// so readback must compare that same context owner rather than the declaring class.
		OutExpected = bOwnerDeclared
			? FString::Printf(TEXT("%s|%s"), *Symbol.Function->GetName(), *DeclaredOwnerPath(Symbol.ContextClass))
			: Symbol.Function->GetName();
		OutActual = bOwnerDeclared
			? FString::Printf(TEXT("%s|%s"), *Event->EventReference.GetMemberName().ToString(), *ActualOwner)
			: Event->EventReference.GetMemberName().ToString();
		return true;
	}

	if (const UK2Node_DynamicCast* CastNode = Cast<UK2Node_DynamicCast>(Live))
	{
		if (!Params.IsValid()) return true;
		FString ClassIdentifier;
		const bool bHasClass = Params->TryGetStringField(TEXT("class"), ClassIdentifier)
			|| Params->TryGetStringField(TEXT("target_class"), ClassIdentifier);
		bool bRequestedPure = false;
		const bool bHasPurity = Params->TryGetBoolField(TEXT("is_pure"), bRequestedPure)
			|| Params->TryGetBoolField(TEXT("pure"), bRequestedPure)
			|| Params->TryGetBoolField(TEXT("bIsPureCast"), bRequestedPure);
		if (!bHasClass && !bHasPurity) return true;

		if (!bHasClass)
		{
			// No target class was requested, so no cast identity exists to compare: fail closed
			// instead of comparing the native target against a sentinel that can never match.
			OutFailure = TEXT("planned cast selector declares no target class");
			return false;
		}

		UClass* Target = nullptr;
		{
			FCortexCommandResult ResolveError;
			if (!FCortexGraphSymbolResolver::ResolveClass(ClassIdentifier, Target, ResolveError) || !Target)
			{
				OutFailure = FString::Printf(TEXT("planned cast target no longer resolves: %s"), *ResolveError.ErrorMessage);
				return false;
			}
		}
		const FString ExpectedClass = Target->GetPathName();
		// Purity is part of the requested node identity because the contract applies SetPurity.
		const int32 ExpectedPure = bHasPurity ? (bRequestedPure ? 1 : 0) : -1;
		const FString ActualClass = CastNode->TargetType ? CastNode->TargetType->GetPathName() : FString(TEXT("none"));
		OutExpected = FString::Printf(TEXT("%s|pure=%d"), *ExpectedClass, ExpectedPure);
		OutActual = FString::Printf(TEXT("%s|pure=%d"), *ActualClass,
			ExpectedPure < 0 ? -1 : (CastNode->IsNodePure() ? 1 : 0));
		return true;
	}

	if (const UK2Node_GenericCreateObject* Create = Cast<UK2Node_GenericCreateObject>(Live))
	{
		FString ClassIdentifier;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("class"), ClassIdentifier)) return true;
		UClass* Target = nullptr;
		FCortexCommandResult ResolveError;
		if (!FCortexGraphSymbolResolver::ResolveClass(ClassIdentifier, Target, ResolveError) || !Target)
		{
			OutFailure = FString::Printf(TEXT("planned constructed class no longer resolves: %s"), *ResolveError.ErrorMessage);
			return false;
		}
		const UEdGraphPin* ClassPin = Create->GetClassPin();
		OutExpected = Target->GetPathName();
		OutActual = ClassPin && ClassPin->DefaultObject ? ClassPin->DefaultObject->GetPathName() : FString(TEXT("none"));
		return true;
	}

	if (const UK2Node_Timeline* Timeline = Cast<UK2Node_Timeline>(Live))
	{
		FString TimelineName;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("timeline_name"), TimelineName)) return true;
		OutExpected = TimelineName;
		OutActual = Timeline->TimelineName.ToString();
		return true;
	}

	if (const UK2Node_Composite* Composite = Cast<UK2Node_Composite>(Live))
	{
		OutExpected = TEXT("bound_graph");
		OutActual = Composite->BoundGraph ? TEXT("bound_graph") : TEXT("none");
		return true;
	}

	if (const UK2Node_SwitchEnum* SwitchEnum = Cast<UK2Node_SwitchEnum>(Live))
	{
		FString EnumName;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("enum_name"), EnumName) || EnumName.IsEmpty()) return true;
		UEnum* RequestedEnum = FindFirstObject<UEnum>(*EnumName);
		if (!RequestedEnum)
		{
			OutFailure = FString::Printf(TEXT("planned switch enum no longer resolves: %s"), *EnumName);
			return false;
		}
		UEnum* NativeEnum = SwitchEnum->GetEnum();
		OutExpected = RequestedEnum->GetPathName();
		OutActual = NativeEnum ? NativeEnum->GetPathName() : FString(TEXT("none"));
		return true;
	}

	if (const UK2Node_BaseMCDelegate* Delegate = Cast<UK2Node_BaseMCDelegate>(Live))
	{
		FString DelegateName;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("delegate_name"), DelegateName) || DelegateName.IsEmpty()) return true;
		FString OwnerIdentifier;
		const bool bOwnerDeclared = Params->TryGetStringField(TEXT("delegate_class"), OwnerIdentifier)
			|| Params->TryGetStringField(TEXT("owner_class"), OwnerIdentifier);
		const FString NativeName = Delegate->GetPropertyName().ToString();
		if (!bOwnerDeclared)
		{
			OutExpected = DelegateName;
			OutActual = NativeName;
			return true;
		}
		UClass* Owner = nullptr;
		FCortexCommandResult ResolveError;
		if (!FCortexGraphSymbolResolver::ResolveClass(OwnerIdentifier, Owner, ResolveError) || !Owner)
		{
			OutFailure = FString::Printf(TEXT("planned delegate owner no longer resolves: %s"), *ResolveError.ErrorMessage);
			return false;
		}
		const FString NativeOwner = Delegate->DelegateReference.IsSelfContext()
			? FString(TEXT("self"))
			: DeclaredOwnerPath(Delegate->DelegateReference.GetMemberParentClass());
		OutExpected = FString::Printf(TEXT("%s|%s"), *DelegateName, *Owner->GetPathName());
		OutActual = FString::Printf(TEXT("%s|%s"), *NativeName, *NativeOwner);
		return true;
	}

	if (const UK2Node_CreateDelegate* CreateDelegate = Cast<UK2Node_CreateDelegate>(Live))
	{
		FString FunctionName;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("function_name"), FunctionName) || FunctionName.IsEmpty()) return true;
		OutExpected = FunctionName;
		OutActual = CreateDelegate->GetFunctionName().ToString();
		return true;
	}

	if (const UK2Node_MacroInstance* Macro = Cast<UK2Node_MacroInstance>(Live))
	{
		FString MacroPath;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("macro_path"), MacroPath) || MacroPath.IsEmpty()) return true;
		// macro_path is presence-validated only, so a node without the requested macro graph is not
		// the requested node: report the mismatch instead of a false match. Apply resolves the
		// selector through ResolveMacroGraph (macro graph short name or full graph path), so the
		// expectation is canonicalized through the same resolution or a valid selector never matches.
		const UEdGraph* RequestedGraph = FCortexGraphNodeContract::ResolveMacroGraph(Blueprint, MacroPath);
		if (!RequestedGraph)
		{
			OutFailure = FString::Printf(TEXT("planned macro selector no longer resolves: %s"), *MacroPath);
			return false;
		}
		OutExpected = RequestedGraph->GetPathName();
		OutActual = Macro->GetMacroGraph() ? Macro->GetMacroGraph()->GetPathName() : FString(TEXT("none"));
		return true;
	}

	if (FCortexGraphPropertyAccess::IsPropertyAccessNode(Live))
	{
		TArray<FString> RequestedPath;
		FString ParseError;
		if (!FCortexGraphPropertyAccess::ParsePathParam(Params, RequestedPath, ParseError))
		{
			OutFailure = FString::Printf(TEXT("planned property access path is invalid: %s"), *ParseError);
			return false;
		}
		TArray<FString> NativePath;
		FCortexGraphPropertyAccess::ReadPath(Live, NativePath);
		// Cortex creates the Automatic call site (NAME_None); a reused node switched to another call site differs.
		OutExpected = FString::Printf(TEXT("%s|context=None"), *FString::Join(RequestedPath, TEXT(".")));
		OutActual = FString::Printf(TEXT("%s|context=%s"), *FString::Join(NativePath, TEXT(".")),
			*FCortexGraphPropertyAccess::ReadContextId(Live).ToString());
		return true;
	}

	// A selector this build cannot compare natively means the node identity was never verified:
	// fail closed instead of reporting success.
	if (Params.IsValid())
	{
		static const TCHAR* const UnverifiableSelectors[] = {
			TEXT("function_name"), TEXT("member"), TEXT("variable_name"), TEXT("class"), TEXT("target_class"),
			TEXT("enum_name"), TEXT("macro_path"), TEXT("delegate_name"), TEXT("timeline_name"), TEXT("path")
		};
		for (const TCHAR* Selector : UnverifiableSelectors)
		{
			if (Params->HasField(Selector))
			{
				OutFailure = FString::Printf(TEXT("planned selector '%s' has no native readback comparison for this node"), Selector);
				return false;
			}
		}
	}

	return true;
}

/** Compares every planned pin signature of a created node against its native pins. */
bool ComparePlannedPinSignatures(
	const TSharedPtr<FJsonObject>& NodeJson,
	UEdGraphNode* Live,
	FString& OutFailure)
{
	const TArray<TSharedPtr<FJsonValue>>* Signatures = nullptr;
	if (!NodeJson->TryGetArrayField(TEXT("resolved_pins"), Signatures) || !Signatures)
	{
		return true;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Signatures)
	{
		const TSharedPtr<FJsonObject> Descriptor = Value.IsValid() ? Value->AsObject() : nullptr;
		if (!Descriptor.IsValid())
		{
			OutFailure = TEXT("planned pin signature is invalid");
			return false;
		}
		const FString PinName = Descriptor->GetStringField(TEXT("name"));
		const UEdGraphPin* Pin = Live->FindPin(FName(*PinName));
		if (!Pin)
		{
			OutFailure = FString::Printf(TEXT("planned pin '%s' no longer exists on the applied node"), *PinName);
			return false;
		}
		const FString Expected = CanonicalPinSignature(Descriptor);
		const FString Actual = CanonicalPinSignature(MakePinSignatureDescriptor(*Pin));
		// A planned input pin the engine still reports as `wildcard` carries no planned type: the
		// engine types it from the edge the patch creates and normalizes it again when it compiles the
		// applied graph (a DynamicCast's Object-to-cast input is exactly that case). Comparing a
		// wildcard claim against the engine's normalized type would refuse an otherwise exact apply,
		// so only the identity that is actually planned (name, direction, reference/const/container
		// flags) is compared for such a pin; every concrete planned type is still compared in full, and
		// the planned edge itself is verified separately.
		const bool bPlannedWildcard = Descriptor->GetStringField(TEXT("category")) == TEXT("wildcard");
		const bool bMatches = bPlannedWildcard
			? CanonicalPinIdentityIgnoringType(Descriptor) == CanonicalPinIdentityIgnoringType(
				MakePinSignatureDescriptor(*Pin))
			: Expected == Actual;
		if (!bMatches)
		{
			OutFailure = FString::Printf(TEXT("planned pin '%s' signature mismatch: expected '%s', found '%s'"),
				*PinName, *Expected, *Actual);
			return false;
		}
	}

	// Every native pin must be a planned pin: an extra pin means the applied node is not the node
	// the request planned, even when all planned pins still match. The planned snapshot is taken
	// after the construction params ran, so no engine-added pin is expected here; an unexpected
	// pin therefore fails closed instead of being ignored.
	TSet<FString> PlannedPinNames;
	PlannedPinNames.Reserve(Signatures->Num());
	for (const TSharedPtr<FJsonValue>& Value : *Signatures)
	{
		const TSharedPtr<FJsonObject> Descriptor = Value.IsValid() ? Value->AsObject() : nullptr;
		if (Descriptor.IsValid())
		{
			PlannedPinNames.Add(Descriptor->GetStringField(TEXT("name")));
		}
	}
	for (const UEdGraphPin* Pin : Live->Pins)
	{
		if (!Pin) continue;
		const FString PinName = Pin->PinName.ToString();
		if (!PlannedPinNames.Contains(PinName))
		{
			OutFailure = FString::Printf(TEXT("applied node has an unexpected native pin '%s' that the request never planned"),
				*PinName);
			return false;
		}
	}
	return true;
}

bool ComparePlannedDefaults(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& NodeJson,
	UEdGraphNode* Live,
	FReadbackFaultState& Faults,
	FString& OutFailure)
{
	(void)Blueprint;
	const TSharedPtr<FJsonObject>* DefaultsPtr = nullptr;
	if (!NodeJson->TryGetObjectField(TEXT("defaults"), DefaultsPtr) || !DefaultsPtr || !DefaultsPtr->IsValid())
	{
		return true;
	}
	for (const auto& Pair : (*DefaultsPtr)->Values)
	{
		const FString PinName = CortexEngineCompat::JsonKeyToString(Pair.Key);
		const TSharedPtr<FJsonObject> Literal = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
		UEdGraphPin* Pin = Live ? Live->FindPin(FName(*PinName)) : nullptr;
		FString Expected;
		FString Actual;
		if (!FCortexGraphPinDefaults::CompareAppliedLiteral(Pin, Literal, Expected, Actual, OutFailure))
		{
			if (OutFailure.IsEmpty())
			{
				OutFailure = FString::Printf(TEXT("planned default pin '%s' no longer resolves"), *PinName);
			}
			return false;
		}
		if (Faults.InjectDefault())
		{
			Expected += TEXT("#injected");
		}
		if (Expected != Actual)
		{
			OutFailure = FString::Printf(TEXT("pin '%s' default readback mismatch: expected '%s', found '%s'"),
				*PinName, *Expected, *Actual);
			return false;
		}
	}
	return true;
}

/**
 * Compares one normalized planned node against a live native node on every canonical planned
 * dimension: node class, re-resolved symbol, planned pin signatures, planned tagged defaults and the
 * authored layout where a position was planned. Readback uses it after apply, and the planning-time
 * reuse reconciliation uses it for every identity that already exists, so exactly one comparator
 * defines what "matches the planned intent" means.
 */
bool ComparePlannedNodeAgainstNative(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& NodeJson,
	UEdGraphNode* Live,
	FReadbackFaultState& Faults,
	FString& OutFailure)
{
	if (!NodeJson.IsValid() || !Live)
	{
		OutFailure = TEXT("planned node or live node is missing");
		return false;
	}
	const FString ClientId = NodeJson->GetStringField(TEXT("client_id"));
	const FString NodeClassName = NodeJson->GetStringField(TEXT("node_class"));

	FName Family;
	UClass* ResolvedClass = nullptr;
	FCortexGraphNodeContract::ResolveFamily(NodeClassName, Family, ResolvedClass);
	const TSharedPtr<FJsonObject>* ExpectedParamsPtr = nullptr;
	TSharedPtr<FJsonObject> ExpectedParams;
	if (NodeJson->TryGetObjectField(TEXT("params"), ExpectedParamsPtr) && ExpectedParamsPtr && ExpectedParamsPtr->IsValid())
	{
		ExpectedParams = *ExpectedParamsPtr;
	}
	ResolvedClass = FCortexGraphNodeContract::ResolveConstructionClass(ResolvedClass, ExpectedParams);
	FString ExpectedClass = ResolvedClass ? ResolvedClass->GetPathName() : FString();
	if (Faults.InjectClass())
	{
		ExpectedClass += TEXT("#injected");
	}
	const FString ActualClass = Live->GetClass()->GetPathName();
	if (ExpectedClass != ActualClass)
	{
		OutFailure = FString::Printf(TEXT("planned node '%s' canonical class mismatch: expected '%s', found '%s'"),
			*ClientId, *ExpectedClass, *ActualClass);
		return false;
	}

	FString ExpectedSymbol;
	FString ActualSymbol;
	FString SymbolFailure;
	if (!CompareNodeSymbol(Blueprint, NodeJson, Live, Family, ExpectedSymbol, ActualSymbol, SymbolFailure))
	{
		OutFailure = SymbolFailure;
		return false;
	}
	if (Faults.InjectSymbol())
	{
		ExpectedSymbol += TEXT("#injected");
	}
	if (ExpectedSymbol != ActualSymbol)
	{
		OutFailure = FString::Printf(TEXT("planned node '%s' symbol mismatch: expected '%s', found '%s'"),
			*ClientId, *ExpectedSymbol, *ActualSymbol);
		return false;
	}

	if (!ComparePlannedPinSignatures(NodeJson, Live, OutFailure)) return false;
	if (!ComparePlannedDefaults(Blueprint, NodeJson, Live, Faults, OutFailure)) return false;

	// Authored layout is part of the planned intent: when a position was planned, the native layout
	// must match it exactly, otherwise the identity points at a node the request never authored.
	const TSharedPtr<FJsonObject>* PositionPtr = nullptr;
	if (NodeJson->TryGetObjectField(TEXT("position"), PositionPtr) && PositionPtr && PositionPtr->IsValid())
	{
		const int32 PlannedX = (*PositionPtr)->GetIntegerField(TEXT("x"));
		const int32 PlannedY = (*PositionPtr)->GetIntegerField(TEXT("y"));
		if (Live->NodePosX != PlannedX || Live->NodePosY != PlannedY)
		{
			OutFailure = FString::Printf(TEXT("planned node '%s' position mismatch: expected (%d,%d), found (%d,%d)"),
				*ClientId, PlannedX, PlannedY, Live->NodePosX, Live->NodePosY);
			return false;
		}
	}
	const TSharedPtr<FJsonObject>* ResolvedPositionPtr = nullptr;
	if (NodeJson->TryGetObjectField(TEXT("resolved_position"), ResolvedPositionPtr)
		&& ResolvedPositionPtr && ResolvedPositionPtr->IsValid())
	{
		const int32 PlannedX = (*ResolvedPositionPtr)->GetIntegerField(TEXT("x"));
		const int32 PlannedY = (*ResolvedPositionPtr)->GetIntegerField(TEXT("y"));
		if (Live->NodePosX != PlannedX || Live->NodePosY != PlannedY)
		{
			OutFailure = FString::Printf(TEXT("planned node '%s' resolved position mismatch: expected (%d,%d), found (%d,%d)"),
				*ClientId, PlannedX, PlannedY, Live->NodePosX, Live->NodePosY);
			return false;
		}
	}
	return true;
}

bool ComparePlannedPinUpdates(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	FReadbackFaultState& Faults,
	FString& OutFailure)
{
	const TArray<TSharedPtr<FJsonValue>>& Updates = Prepared.NormalizedRequest->GetArrayField(TEXT("pin_updates"));
	for (const TSharedPtr<FJsonValue>& Value : Updates)
	{
		const TSharedPtr<FJsonObject> Update = Value->AsObject();
		if (!Update.IsValid())
		{
			OutFailure = TEXT("normalized pin update is invalid");
			return false;
		}
		const FString NodeGuidText = Update->GetStringField(TEXT("node_guid"));
		FGuid NodeGuid;
		FGuid::Parse(NodeGuidText, NodeGuid);
		UEdGraphNode* Node = nullptr;
		FindNodeByGuid(Blueprint, NodeGuid, Node);
		const FString PinName = Update->GetStringField(TEXT("pin"));
		UEdGraphPin* Pin = Node ? Node->FindPin(FName(*PinName)) : nullptr;
		const TSharedPtr<FJsonObject>* LiteralPtr = nullptr;
		if (!Pin || !Update->TryGetObjectField(Update->HasField(TEXT("default")) ? TEXT("default") : TEXT("value"), LiteralPtr)
			|| !LiteralPtr || !LiteralPtr->IsValid())
		{
			OutFailure = FString::Printf(TEXT("planned pin update '%s.%s' no longer resolves"), *NodeGuidText, *PinName);
			return false;
		}
		FString Expected;
		FString Actual;
		if (!FCortexGraphPinDefaults::CompareAppliedLiteral(Pin, *LiteralPtr, Expected, Actual, OutFailure)) return false;
		if (Faults.InjectDefault())
		{
			Expected += TEXT("#injected");
		}
		if (Expected != Actual)
		{
			OutFailure = FString::Printf(TEXT("pin update '%s.%s' default readback mismatch: expected '%s', found '%s'"),
				*NodeGuidText, *PinName, *Expected, *Actual);
			return false;
		}
		const TSharedPtr<FJsonObject>* SignaturePtr = nullptr;
		if (Update->TryGetObjectField(TEXT("resolved_pin"), SignaturePtr) && SignaturePtr && SignaturePtr->IsValid())
		{
			const FString ExpectedSignature = CanonicalPinSignature(*SignaturePtr);
			const FString ActualSignature = CanonicalPinSignature(MakePinSignatureDescriptor(*Pin));
			if (ExpectedSignature != ActualSignature)
			{
				OutFailure = FString::Printf(TEXT("pin update '%s.%s' signature mismatch: expected '%s', found '%s'"),
					*NodeGuidText, *PinName, *ExpectedSignature, *ActualSignature);
				return false;
			}
		}
	}
	return true;
}

bool GeneratedClassDeclaresFunction(UBlueprint* Blueprint, const FName FunctionName)
{
	UClass* GeneratedClass = Blueprint ? Blueprint->GeneratedClass : nullptr;
	if (!GeneratedClass || FunctionName.IsNone()) return false;
	for (TFieldIterator<UFunction> It(GeneratedClass, EFieldIteratorFlags::ExcludeSuper); It; ++It)
	{
		if (UFunction* Function = *It)
		{
			if (Function->GetFName() == FunctionName) return true;
		}
	}
	return false;
}

/** Re-resolves the planned entry locator and compares it with the applied native entry symbol. */
bool CompareEntrySymbol(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	const FCortexGraphPatchLocators& Locators,
	bool bCompiled,
	FString& OutFailure)
{
	if (!Locators.bHasEntryNode) return true;
	const TSharedPtr<FJsonObject>* SymbolPtr = nullptr;
	if (!Prepared.NormalizedRequest->TryGetObjectField(TEXT("resolved_symbol"), SymbolPtr)
		|| !SymbolPtr || !SymbolPtr->IsValid())
	{
		return true;
	}
	FString ExpectedName;
	FString ExpectedOwner;
	(*SymbolPtr)->TryGetStringField(TEXT("function_name"), ExpectedName);
	(*SymbolPtr)->TryGetStringField(TEXT("owner_class"), ExpectedOwner);
	if (ExpectedName.IsEmpty()) return true;

	UEdGraphNode* Entry = nullptr;
	FindNodeByGuid(Blueprint, Locators.EntryNodeGuid, Entry);
	if (!Entry)
	{
		OutFailure = TEXT("implementation entry locator did not re-resolve after apply");
		return false;
	}

	if (const UK2Node_Event* Event = Cast<UK2Node_Event>(Entry))
	{
		const FString ActualName = Event->EventReference.GetMemberName().ToString();
		const FString ActualOwner = Event->EventReference.GetMemberParentClass()
			? Event->EventReference.GetMemberParentClass()->GetPathName()
			: FString(TEXT("none"));
		if (ActualName != ExpectedName || (!ExpectedOwner.IsEmpty() && ActualOwner != ExpectedOwner))
		{
			OutFailure = FString::Printf(TEXT("implementation entry symbol mismatch: expected '%s' on '%s', found '%s' on '%s'"),
				*ExpectedName, *ExpectedOwner, *ActualName, *ActualOwner);
			return false;
		}
	}
	else if (const UK2Node_FunctionEntry* FunctionEntry = Cast<UK2Node_FunctionEntry>(Entry))
	{
		const FString ActualName = FunctionEntry->GetGraph() ? FunctionEntry->GetGraph()->GetName() : FString();
		if (ActualName != ExpectedName)
		{
			OutFailure = FString::Printf(TEXT("implementation function entry mismatch: expected '%s', found '%s'"),
				*ExpectedName, *ActualName);
			return false;
		}
	}

	if (bCompiled && !GeneratedClassDeclaresFunction(Blueprint, FName(*ExpectedName)))
	{
		OutFailure = FString::Printf(TEXT("compiled generated class does not declare the requested symbol '%s'"), *ExpectedName);
		return false;
	}
	return true;
}

/** Every planned disconnect, resolved through the durable locators, must be unlinked in the native graph. */
bool ComparePlannedDisconnects(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	const FCortexGraphPatchLocators& Locators,
	FString& OutFailure)
{
	const TArray<TSharedPtr<FJsonValue>>* Disconnects = nullptr;
	if (!Prepared.NormalizedRequest->TryGetArrayField(TEXT("disconnect"), Disconnects) || !Disconnects) return true;
	for (int32 Index = 0; Index < Disconnects->Num(); ++Index)
	{
		const TSharedPtr<FJsonObject> Disconnect = (*Disconnects)[Index]->AsObject();
		const TSharedPtr<FJsonObject>* FromPtr = nullptr;
		const TSharedPtr<FJsonObject>* ToPtr = nullptr;
		if (!Disconnect.IsValid()
			|| !Disconnect->TryGetObjectField(TEXT("from"), FromPtr) || !FromPtr || !FromPtr->IsValid()
			|| !Disconnect->TryGetObjectField(TEXT("to"), ToPtr) || !ToPtr || !ToPtr->IsValid())
		{
			OutFailure = FString::Printf(TEXT("normalized planned disconnect %d is invalid"), Index);
			return false;
		}
		FString FromId, FromPinName, ToId, ToPinName;
		bool bFromEntry = false;
		bool bToEntry = false;
		FCortexCommandResult EndpointError;
		if (!ParseEndpoint(*FromPtr, FromId, FromPinName, bFromEntry, EndpointError, TEXT("disconnect.from"))
			|| !ParseEndpoint(*ToPtr, ToId, ToPinName, bToEntry, EndpointError, TEXT("disconnect.to")))
		{
			OutFailure = EndpointError.ErrorMessage;
			return false;
		}
		UEdGraphNode* SourceNode = nullptr;
		UEdGraphNode* TargetNode = nullptr;
		if (!ResolveLiveNode(Blueprint, Locators, FromId, SourceNode) || !ResolveLiveNode(Blueprint, Locators, ToId, TargetNode))
		{
			OutFailure = FString::Printf(TEXT("planned disconnect %d no longer re-resolves its endpoints"), Index);
			return false;
		}
		const UEdGraphPin* SourcePin = SourceNode->FindPin(FName(*FromPinName));
		const UEdGraphPin* TargetPin = TargetNode->FindPin(FName(*ToPinName));
		if (!SourcePin || !TargetPin)
		{
			OutFailure = FString::Printf(TEXT("planned disconnect %d no longer resolves pin '%s' -> '%s'"), Index, *FromPinName, *ToPinName);
			return false;
		}
		if (SourcePin->LinkedTo.Contains(const_cast<UEdGraphPin*>(TargetPin)))
		{
			OutFailure = FString::Printf(TEXT("planned disconnect %d is still linked in the native graph"), Index);
			return false;
		}
	}
	return true;
}

bool ComparePlannedEdges(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	const FCortexGraphPatchLocators& Locators,
	FReadbackFaultState& Faults,
	FString& OutFailure)
{
	const TArray<TSharedPtr<FJsonValue>>& Connections = Prepared.NormalizedRequest->GetArrayField(TEXT("connections"));
	for (int32 Index = 0; Index < Connections.Num(); ++Index)
	{
		const TSharedPtr<FJsonObject> Connection = Connections[Index]->AsObject();
		const TSharedPtr<FJsonObject>* FromPtr = nullptr;
		const TSharedPtr<FJsonObject>* ToPtr = nullptr;
		if (!Connection.IsValid()
			|| !Connection->TryGetObjectField(TEXT("from"), FromPtr) || !FromPtr || !FromPtr->IsValid()
			|| !Connection->TryGetObjectField(TEXT("to"), ToPtr) || !ToPtr || !ToPtr->IsValid())
		{
			OutFailure = FString::Printf(TEXT("normalized planned edge %d is invalid"), Index);
			return false;
		}
		FString FromId;
		FString FromPinName;
		FString ToId;
		FString ToPinName;
		bool bFromEntry = false;
		bool bToEntry = false;
		FCortexCommandResult EndpointError;
		if (!ParseEndpoint(*FromPtr, FromId, FromPinName, bFromEntry, EndpointError, TEXT("connection.from"))
			|| !ParseEndpoint(*ToPtr, ToId, ToPinName, bToEntry, EndpointError, TEXT("connection.to")))
		{
			OutFailure = EndpointError.ErrorMessage;
			return false;
		}
		if (Faults.InjectEdge())
		{
			ToPinName += TEXT("#injected");
		}

		UEdGraphNode* SourceNode = nullptr;
		UEdGraphNode* TargetNode = nullptr;
		if (!ResolveLiveNode(Blueprint, Locators, FromId, SourceNode)
			|| !ResolveLiveNode(Blueprint, Locators, ToId, TargetNode))
		{
			OutFailure = FString::Printf(TEXT("planned edge %d no longer re-resolves its endpoints"), Index);
			return false;
		}
		UEdGraphPin* SourcePin = SourceNode->FindPin(FName(*FromPinName));
		UEdGraphPin* TargetPin = TargetNode->FindPin(FName(*ToPinName));
		if (!SourcePin || !TargetPin)
		{
			OutFailure = FString::Printf(TEXT("planned edge %d no longer resolves pin '%s' -> '%s'"),
				Index, *FromPinName, *ToPinName);
			return false;
		}
		// An exec input fans in (K2 models execution as many-to-one): the planned edge must exist,
		// and only a data input stays its exclusive link. The implementation parent call keeps its
		// single-link terminal contract, which the normalizer refuses to fan in.
		const bool bExecInput = UEdGraphSchema_K2::IsExecPin(*TargetPin);
		if (!SourcePin->LinkedTo.Contains(TargetPin) || (!bExecInput && TargetPin->LinkedTo.Num() != 1))
		{
			OutFailure = FString::Printf(TEXT("planned edge %d is not exactly the requested native link"), Index);
			return false;
		}
	}
	return true;
}

/**
 * Verifies the implementation-owned parent call of a `call_kind="parent"` target exactly as
 * FCortexGraphImplementationOps::EnsureForPatch creates and wires it: one
 * UK2Node_CallParentFunction for the resolved symbol, fed by the entry's exec output, with every
 * entry data output mirrored to the parent parameter of the same name and, for function-graph
 * targets, the parent call's result routed into the function result node. Comparison only: nothing
 * is created, rewired or journalled here.
 */
bool CompareImplementationParentCall(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	const FCortexGraphPatchLocators& Locators,
	FString& OutFailure)
{
	const TSharedPtr<FJsonObject>* TargetPtr = nullptr;
	if (!Prepared.NormalizedRequest->TryGetObjectField(TEXT("target"), TargetPtr)
		|| !TargetPtr || !TargetPtr->IsValid())
	{
		return true;
	}
	const TSharedPtr<FJsonObject>* ImplementationPtr = nullptr;
	if (!(*TargetPtr)->TryGetObjectField(TEXT("implementation"), ImplementationPtr)
		|| !ImplementationPtr || !ImplementationPtr->IsValid())
	{
		return true;
	}
	FString CallKindText;
	if (!(*ImplementationPtr)->TryGetStringField(TEXT("call_kind"), CallKindText)) return true;
	// The accepted spelling contract lives in exactly one place: the resolver the apply path uses, so
	// the comparator cannot drift from the call kinds the implementation target really acts on.
	ECortexCallKind CallKind = ECortexCallKind::Ordinary;
	if (!FCortexGraphSymbolResolver::TryParseCallKind(CallKindText, CallKind)) return true;
	if (CallKind != ECortexCallKind::Parent) return true;
	if (!Locators.bHasEntryNode) return true;

	UEdGraphNode* Entry = nullptr;
	FindNodeByGuid(Blueprint, Locators.EntryNodeGuid, Entry);
	if (!Entry || !Entry->GetGraph())
	{
		OutFailure = TEXT("implementation parent call cannot be verified: the entry locator did not re-resolve");
		return false;
	}
	UEdGraph* const EntryGraph = Entry->GetGraph();
	UK2Node_CallParentFunction* ParentCall = nullptr;
	UK2Node_FunctionResult* ResultNode = nullptr;
	for (UEdGraphNode* Node : EntryGraph->Nodes)
	{
		if (!ParentCall)
		{
			ParentCall = Cast<UK2Node_CallParentFunction>(Node);
		}
		if (!ResultNode)
		{
			ResultNode = Cast<UK2Node_FunctionResult>(Node);
		}
	}
	if (!ParentCall)
	{
		OutFailure = FString::Printf(TEXT("implementation parent call is missing from graph '%s'"), *EntryGraph->GetName());
		return false;
	}

	FString ExpectedName;
	FString ExpectedOwner;
	const TSharedPtr<FJsonObject>* SymbolPtr = nullptr;
	if (Prepared.NormalizedRequest->TryGetObjectField(TEXT("resolved_symbol"), SymbolPtr)
		&& SymbolPtr && SymbolPtr->IsValid())
	{
		(*SymbolPtr)->TryGetStringField(TEXT("function_name"), ExpectedName);
		(*SymbolPtr)->TryGetStringField(TEXT("owner_class"), ExpectedOwner);
	}
	const UClass* const ActualOwner = ParentCall->FunctionReference.GetMemberParentClass();
	const FString ActualOwnerPath = ActualOwner ? ActualOwner->GetPathName() : FString(TEXT("none"));
	const FString ActualName = ParentCall->FunctionReference.GetMemberName().ToString();
	if (!ExpectedName.IsEmpty() && ActualName != ExpectedName)
	{
		OutFailure = FString::Printf(TEXT("implementation parent call symbol mismatch: expected '%s', found '%s'"),
			*ExpectedName, *ActualName);
		return false;
	}
	if (!ExpectedOwner.IsEmpty() && ActualOwnerPath != ExpectedOwner)
	{
		OutFailure = FString::Printf(TEXT("implementation parent call owner mismatch: expected '%s', found '%s'"),
			*ExpectedOwner, *ActualOwnerPath);
		return false;
	}

	UEdGraphPin* const EntryThen = Entry->FindPin(UEdGraphSchema_K2::PN_Then);
	UEdGraphPin* const ParentExec = ParentCall->GetExecPin();
	if (!EntryThen || !ParentExec || !EntryThen->LinkedTo.Contains(ParentExec) || ParentExec->LinkedTo.Num() != 1)
	{
		OutFailure = TEXT("implementation parent call exec wiring mismatch: the entry 'then' pin does not feed the parent call exec pin");
		return false;
	}

	for (UEdGraphPin* EntryPin : Entry->Pins)
	{
		if (!EntryPin || EntryPin->Direction != EGPD_Output
			|| EntryPin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
		{
			continue;
		}
		UEdGraphPin* const ParentParam = ParentCall->FindPin(EntryPin->PinName);
		if (!ParentParam || !EntryPin->LinkedTo.Contains(ParentParam))
		{
			OutFailure = FString::Printf(
				TEXT("implementation parent call parameter '%s' is not fed by the entry output of the same name"),
				*EntryPin->PinName.ToString());
			return false;
		}
	}

	if (ResultNode)
	{
		UEdGraphPin* const ParentThen = ParentCall->FindPin(UEdGraphSchema_K2::PN_Then);
		UEdGraphPin* const ResultExec = ResultNode->GetExecPin();
		if (!ParentThen || !ResultExec || !ParentThen->LinkedTo.Contains(ResultExec))
		{
			OutFailure = TEXT("implementation parent call result wiring mismatch: the parent call 'then' pin does not feed the function result exec pin");
			return false;
		}
		for (UEdGraphPin* ResultPin : ResultNode->Pins)
		{
			if (!ResultPin || ResultPin->Direction != EGPD_Input
				|| ResultPin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
			{
				continue;
			}
			UEdGraphPin* const ParentOutput = ParentCall->FindPin(ResultPin->PinName);
			if (!ParentOutput || !ParentOutput->LinkedTo.Contains(ResultPin))
			{
				OutFailure = FString::Printf(
					TEXT("implementation parent call output '%s' does not feed the function result input of the same name"),
					*ResultPin->PinName.ToString());
				return false;
			}
		}
	}
	return true;
}

/** Every removed node identity must be absent from the asset after apply. */
bool ComparePlannedRemovals(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	FReadbackFaultState& Faults,
	FString& OutFailure)
{
	for (const FGuid& RemovedGuid : Prepared.RemoveNodeGuids)
	{
		UEdGraphNode* Live = nullptr;
		FindNodeByGuid(Blueprint, RemovedGuid, Live);
		const bool bInjected = Faults.bInjectionAllowed
			&& ShouldInjectReadbackFault(TEXT("readback_removal"));
		if (Live || bInjected)
		{
			OutFailure = FString::Printf(TEXT("removed node %s still exists after apply"), *RemovedGuid.ToString());
			return false;
		}
	}
	return true;
}

/**
 * Compares the whole planned intent against the live native asset: every planned node's canonical
 * dimensions, every planned pin update, the implementation entry symbol and every planned edge.
 * Readback after apply and the planning-time reuse reconciliation both use this one comparator, so
 * a reuse match is proven by exactly the comparison that proves an applied patch.
 */
bool ComparePlannedIntentAgainstNative(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	const FCortexGraphPatchLocators& Locators,
	bool bCompiled,
	bool bAllowFaultInjection,
	FString& OutFailure)
{
	FReadbackFaultState Faults;
	Faults.bInjectionAllowed = bAllowFaultInjection;

	const TArray<TSharedPtr<FJsonValue>>& Nodes = Prepared.NormalizedRequest->GetArrayField(TEXT("nodes"));
	for (const TSharedPtr<FJsonValue>& Value : Nodes)
	{
		const TSharedPtr<FJsonObject> NodeJson = Value.IsValid() ? Value->AsObject() : nullptr;
		if (!NodeJson.IsValid())
		{
			OutFailure = TEXT("normalized planned node is invalid");
			return false;
		}
		const FString ClientId = NodeJson->GetStringField(TEXT("client_id"));

		UEdGraphNode* Live = nullptr;
		if (!ResolveLiveNode(Blueprint, Locators, ClientId, Live))
		{
			OutFailure = FString::Printf(TEXT("planned node '%s' did not re-resolve after apply"), *ClientId);
			return false;
		}

		if (!ComparePlannedNodeAgainstNative(Blueprint, NodeJson, Live, Faults, OutFailure)) return false;
	}

	if (!ComparePlannedPinUpdates(Blueprint, Prepared, Faults, OutFailure)) return false;
	if (!CompareEntrySymbol(Blueprint, Prepared, Locators, bCompiled, OutFailure)) return false;
	if (!CompareImplementationParentCall(Blueprint, Prepared, Locators, OutFailure)) return false;
	if (!ComparePlannedDisconnects(Blueprint, Prepared, Locators, OutFailure)) return false;
	if (!ComparePlannedEdges(Blueprint, Prepared, Locators, Faults, OutFailure)) return false;
	if (!ComparePlannedRemovals(Blueprint, Prepared, Faults, OutFailure)) return false;
	return true;
}

/** Authoritative native readback of every planned locator against the applied state. */
bool VerifyAppliedState(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	const FGraphPatchJournal& Journal,
	bool bCompiled,
	FString& OutFailure)
{
	if (!ComparePlannedIntentAgainstNative(Blueprint, Prepared, Journal.Locators, bCompiled, true, OutFailure))
	{
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* LayoutShiftValues = nullptr;
	if (Prepared.NormalizedRequest->TryGetArrayField(TEXT("layout_shifts"), LayoutShiftValues) && LayoutShiftValues)
	{
		for (const TSharedPtr<FJsonValue>& Value : *LayoutShiftValues)
		{
			const TSharedPtr<FJsonObject> ShiftJson = Value.IsValid() ? Value->AsObject() : nullptr;
			const TSharedPtr<FJsonObject>* ToPtr = nullptr;
			FString NodeGuidText;
			FGuid NodeGuid;
			if (!ShiftJson.IsValid()
				|| !ShiftJson->TryGetStringField(TEXT("node_guid"), NodeGuidText) || !FGuid::Parse(NodeGuidText, NodeGuid)
				|| !ShiftJson->TryGetObjectField(TEXT("to"), ToPtr) || !ToPtr || !ToPtr->IsValid())
			{
				OutFailure = TEXT("normalized layout shift is invalid");
				return false;
			}
			UEdGraphNode* Node = nullptr;
			FindNodeByGuid(Blueprint, NodeGuid, Node);
			if (!Node)
			{
				OutFailure = FString::Printf(TEXT("layout shift target %s did not re-resolve after apply"), *NodeGuidText);
				return false;
			}
			const int32 PlannedX = (*ToPtr)->GetIntegerField(TEXT("x"));
			const int32 PlannedY = (*ToPtr)->GetIntegerField(TEXT("y"));
			if (Node->NodePosX != PlannedX || Node->NodePosY != PlannedY)
			{
				OutFailure = FString::Printf(TEXT("layout shift target %s mismatch: expected (%d,%d), found (%d,%d)"),
					*NodeGuidText, PlannedX, PlannedY, Node->NodePosX, Node->NodePosY);
				return false;
			}
		}
	}
	// A migration additionally proves the replacement terminators, the realized boundary remap and
	// the preservation capture the authoring comparator cannot express.
	if (Prepared.TransferPlan.IsValid())
	{
		FCortexGraphMigrationTransferPlan TransferPlan;
		FCortexCommandResult PlanError;
		if (!FCortexGraphMigrationTransferPlan::FromJson(Prepared.TransferPlan, TransferPlan, PlanError))
		{
			OutFailure = PlanError.ErrorMessage;
			return false;
		}
		return FCortexGraphMigrationOps::VerifyTransferAgainstNative(Blueprint, TransferPlan, OutFailure);
	}
	if (Prepared.PrunePlan.IsValid())
	{
		FCortexGraphMigrationPrunePlan PrunePlan;
		FCortexCommandResult PlanError;
		if (!FCortexGraphMigrationPrunePlan::FromJson(Prepared.PrunePlan, PrunePlan, PlanError))
		{
			OutFailure = PlanError.ErrorMessage;
			return false;
		}
		return FCortexGraphMigrationOps::VerifyPruneAgainstNative(Blueprint, PrunePlan, OutFailure);
	}
	if (Prepared.RetirementPlan.IsValid())
	{
		FCortexGraphMigrationRetirePlan RetirePlan;
		FCortexCommandResult PlanError;
		if (!FCortexGraphMigrationRetirePlan::FromJson(Prepared.RetirementPlan, RetirePlan, PlanError))
		{
			OutFailure = PlanError.ErrorMessage;
			return false;
		}
		return FCortexGraphMigrationOps::VerifyRetirementAgainstNative(Blueprint, RetirePlan, bCompiled, OutFailure);
	}
	if (Prepared.MigrationPlan.IsValid())
	{
		FCortexGraphMigrationPlan Plan;
		FCortexCommandResult PlanError;
		if (!FCortexGraphMigrationPlan::FromJson(Prepared.MigrationPlan, Plan, PlanError))
		{
			OutFailure = PlanError.ErrorMessage;
			return false;
		}
		return FCortexGraphMigrationOps::VerifyReplacementAgainstNative(Blueprint, Plan, bCompiled, true, OutFailure);
	}
	if (Prepared.RewirePlan.IsValid())
	{
		FCortexGraphMigrationCallOutputPlan Plan;
		FCortexCommandResult PlanError;
		if (!FCortexGraphMigrationCallOutputPlan::FromJson(Prepared.RewirePlan, Plan, PlanError))
		{
			OutFailure = PlanError.ErrorMessage;
			return false;
		}
		return FCortexGraphMigrationOps::VerifyCallOutputAgainstNative(Blueprint, Plan, OutFailure);
	}
	if (Prepared.RetargetPlan.IsValid())
	{
		FCortexGraphMigrationRetargetPlan Plan;
		FCortexCommandResult PlanError;
		if (!FCortexGraphMigrationRetargetPlan::FromJson(Prepared.RetargetPlan, Plan, PlanError))
		{
			OutFailure = PlanError.ErrorMessage;
			return false;
		}
		return FCortexGraphRetargetOps::VerifyRetargetAgainstNative(Blueprint, Plan,
			[](const TCHAR* Field) { return ShouldInjectReadbackFault(FName(Field)); }, OutFailure);
	}
	if (Prepared.InterfacePlan.IsValid())
	{
		FCortexGraphMigrationInterfacePlan Plan;
		FCortexCommandResult PlanError;
		if (!FCortexGraphMigrationInterfacePlan::FromJson(Prepared.InterfacePlan, Plan, PlanError))
		{
			OutFailure = PlanError.ErrorMessage;
			return false;
		}
		UClass* OldInterface = nullptr;
		UClass* NewInterface = nullptr;
		if (!FCortexGraphInterfaceMigration::ResolveInterfaceClass(Plan.OldInterface, OldInterface, PlanError)
			|| !FCortexGraphInterfaceMigration::ResolveInterfaceClass(Plan.NewInterface, NewInterface, PlanError))
		{
			OutFailure = PlanError.ErrorMessage;
			return false;
		}
		return FCortexGraphInterfaceMigration::VerifyAgainstNative(Blueprint, Plan, OldInterface, NewInterface,
			Journal.InterfaceEntryPlans, bCompiled,
			[](const TCHAR* Field) { return ShouldInjectReadbackFault(FName(Field)); }, OutFailure);
	}
	return true;
}

bool RollbackGraphPatch(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	FGraphPatchJournal& Journal,
	FCortexGraphPatchOutcome* OutOutcome,
	FCortexCommandResult& OutError,
	const bool bApplyPhaseFailure)
{
	if (OutOutcome)
	{
		// Durable identities of what the patch applied and reverted: report them on the failure
		// path too (apply fault, compile failure, readback mismatch, blocked unverified recovery),
		// so the residual mapping of a failed patch stays inspectable.
		OutOutcome->Locators = Journal.Locators;
		// A rolled-back patch created no final positions; publishing the planned plan as
		// `node_positions` would claim state the asset no longer holds.
		OutOutcome->NodePositions.Reset();
	}
	if (Journal.Transaction)
	{
		Journal.Transaction->Cancel();
	}
	const bool bContentRestored = RestoreJournal(Blueprint, Journal);

	bool bRecoveryCompileSucceeded = true;
	bool bRecoveryCompileReachedExpectedStatus = true;
	if (bContentRestored && Journal.bCompileAttempted)
	{
		TArray<FString> RecoveryDiagnostics;
		bRecoveryCompileSucceeded =
			CompileTargetBlueprint(Blueprint, TEXT("recovery_compile"), RecoveryDiagnostics);
		bRecoveryCompileReachedExpectedStatus = Journal.StatusBefore == BS_Error
			? !bRecoveryCompileSucceeded && Blueprint->Status == BS_Error
			: bRecoveryCompileSucceeded;
		if (OutOutcome)
		{
			OutOutcome->RecoveryCompileCount += 1;
			OutOutcome->Diagnostics.Append(RecoveryDiagnostics);
		}
	}

	const bool bInjectedFailure = ShouldInjectApplyFault(TEXT("verification_failure"));
	const bool bAuthoringRestored = bContentRestored && RestoredAuthoringMatches(Blueprint, Prepared.FingerprintBefore);
	bool bGeneratedRestored = true;
	if (Journal.bCompileAttempted)
	{
		bGeneratedRestored = bRecoveryCompileReachedExpectedStatus
			&& FCortexGraphPatchState::ComputeGeneratedStateDigest(Blueprint) == Journal.GeneratedStateBefore;
	}
	bool bPreservationRestored = true;
	if (Journal.bVerifyPreservation)
	{
		UEdGraph* PreservationGraph = nullptr;
		TArray<UEdGraph*> PreservationGraphs;
		Blueprint->GetAllGraphs(PreservationGraphs);
		for (UEdGraph* Candidate : PreservationGraphs)
		{
			if (Candidate && Candidate->GraphGuid == Journal.PreservationGraphGuid)
			{
				PreservationGraph = Candidate;
				break;
			}
		}
		bPreservationRestored = PreservationGraph != nullptr
			&& FCortexGraphMigrationOps::CapturePreservation(Blueprint, PreservationGraph, Journal.PreservationExcludedGuids)
				== Journal.PreservationBefore;
	}
	// A transfer touches two graphs, so both preservation contracts are verified independently.
	FString PreservationContractFailure;
	const bool bContractsRestored = FCortexGraphMigrationOps::VerifyPreservationContracts(
		Blueprint, Journal.PreservationContracts, PreservationContractFailure);
	FString InterfaceFailure;
	const bool bInterfaceRestored = Journal.InterfaceCapture.Matches(Blueprint, InterfaceFailure);
	const bool bVerified = (bInjectedFailure == false) && bAuthoringRestored && bGeneratedRestored && bPreservationRestored && bContractsRestored && bInterfaceRestored;

	if (!bVerified)
	{
		// Unverified content must not look clean, otherwise it can be saved as if verified.
		Blueprint->GetOutermost()->SetDirtyFlag(true);
		FCortexAssetMutationGuard::Block(Blueprint, TEXT("Graph patch rollback verification failed"));
		if (OutOutcome)
		{
			if (bApplyPhaseFailure) OutOutcome->ApplyStatus = TEXT("failed");
			OutOutcome->RollbackStatus = TEXT("unverified");
			OutOutcome->bBlocked = true;
			if (!bContentRestored)
			{
				OutOutcome->Diagnostics.Add(TEXT("rollback: a recorded change could not be reversed"));
			}
			if (!bAuthoringRestored)
			{
				OutOutcome->Diagnostics.Add(TEXT("rollback: authoring fingerprint was not restored"));
			}
			if (!bGeneratedRestored)
			{
				OutOutcome->Diagnostics.Add(TEXT("rollback: generated state was not restored"));
			}
			if (!bPreservationRestored)
			{
				OutOutcome->Diagnostics.Add(TEXT("rollback: the downstream node set outside the replaced entry was not restored"));
			}
			if (!bContractsRestored)
			{
				OutOutcome->Diagnostics.Add(PreservationContractFailure.IsEmpty()
					? TEXT("rollback: a graph preservation contract was not restored")
					: FString::Printf(TEXT("rollback: %s"), *PreservationContractFailure));
			}
			if (!bInterfaceRestored)
			{
				OutOutcome->Diagnostics.Add(FString::Printf(TEXT("rollback: the interface state was not restored: %s"),
					*(InterfaceFailure.IsEmpty() ? Journal.InterfaceDiagnostic : InterfaceFailure)));
			}
			if (!Journal.Member.Diagnostic.IsEmpty())
			{
				OutOutcome->Diagnostics.Add(FString::Printf(TEXT("rollback: %s"), *Journal.Member.Diagnostic));
			}
			if (bInjectedFailure)
			{
				OutOutcome->Diagnostics.Add(TEXT("rollback: recovery verification failed by test injection"));
			}
			FCortexGraphPatchOps::TrimDiagnostics(OutOutcome->Diagnostics);
		}
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			TEXT("Graph patch recovery verification failed; asset is blocked from mutation. The unverified state stays dirty in memory and was not saved; discard it with core.reload_asset to restore the saved package and clear the block"));
		return false;
	}

	Blueprint->GetOutermost()->SetDirtyFlag(Journal.bPackageWasDirty);
	if (Journal.StatusBefore != BS_Unknown)
	{
		Blueprint->Status = Journal.StatusBefore;
	}
	if (OutOutcome)
	{
		if (bApplyPhaseFailure) OutOutcome->ApplyStatus = TEXT("failed");
		OutOutcome->RollbackStatus = TEXT("restored");
		FCortexGraphPatchOps::TrimDiagnostics(OutOutcome->Diagnostics);
	}
	return true;
}

bool HandleApplyFailure(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	FGraphPatchJournal& Journal,
	FCortexGraphPatchOutcome* OutOutcome,
	FCortexCommandResult& OutError,
	const FString& Message,
	const FString& ErrorCode,
	bool bApplyPhaseFailure)
{
	if (!RollbackGraphPatch(Blueprint, Prepared, Journal, OutOutcome, OutError, bApplyPhaseFailure))
	{
		return false;
	}
	OutError = FCortexCommandRouter::Error(ErrorCode, Message);
	return false;
}

/**
 * Detaches the stale entry (and result) terminator of one planned replace_entry, registers its replacement under the
 * deterministic identities and re-wires the preserved body through the planned boundary, journaling every change by durable
 * identity. The replace_entry shell and the replace_interface shell share this one path; an empty fault name injects nothing.
 */
bool ApplyEntryReplacement(
	UBlueprint* Blueprint,
	UEdGraph* Graph,
	const FCortexGraphMigrationPlan& Plan,
	FGraphPatchJournal& Journal,
	const FName AfterRemovalFault,
	const FName AfterRegistrationFault,
	FString& OutFailure)
{
	FGuid SourceEntryGuid;
	UEdGraphNode* SourceEntry = nullptr;
	if (FGuid::Parse(Plan.SourceEntryGuid, SourceEntryGuid))
	{
		SourceEntry = FCortexGraphMigrationOps::FindNodeByGuid(Blueprint, SourceEntryGuid);
	}
	if (!SourceEntry || SourceEntry->GetGraph() != Graph)
	{
		OutFailure = TEXT("the stale implementation entry no longer resolves in the target graph");
		return false;
	}
	JournalNodeRemoved(SourceEntry, Journal);
	Graph->Modify();
	Graph->RemoveNode(SourceEntry);
	if (!Plan.SourceResultGuid.IsEmpty())
	{
		FGuid SourceResultGuid;
		FGuid::Parse(Plan.SourceResultGuid, SourceResultGuid);
		UEdGraphNode* SourceResult = FCortexGraphMigrationOps::FindNodeByGuid(Blueprint, SourceResultGuid);
		if (!SourceResult || SourceResult->GetGraph() != Graph)
		{
			OutFailure = TEXT("the stale result terminator no longer resolves in the target graph");
			return false;
		}
		JournalNodeRemoved(SourceResult, Journal);
		Graph->RemoveNode(SourceResult);
	}
	if (!AfterRemovalFault.IsNone() && ShouldInjectApplyFault(AfterRemovalFault))
	{
		OutFailure = TEXT("Test fault injected after entry removal");
		return false;
	}
	// The replacement detaches the stale entry and the destroyed member-reference nodes, so a retained
	// create-delegate producer is repaired here and refused when only this removal linked it.
	if (!ReapplyPreRemovalState(Blueprint, Journal, /*bRefuseUnlinkedProducer=*/true))
	{
		OutFailure = TEXT("the replacement would leave a create-delegate node without a resolvable delegate link");
		return false;
	}

	UEdGraphNode* ReplacementEntry = nullptr;
	UEdGraphNode* ReplacementResult = nullptr;
	FCortexCommandResult RegisterError;
	if (!FCortexGraphMigrationOps::RegisterReplacement(Blueprint, Graph, Plan, ReplacementEntry, ReplacementResult, RegisterError))
	{
		OutFailure = RegisterError.ErrorMessage;
		return false;
	}
	if (ReplacementEntry) Journal.AddedNodeGuids.Add(ReplacementEntry->NodeGuid);
	if (ReplacementResult) Journal.AddedNodeGuids.Add(ReplacementResult->NodeGuid);
	if (!AfterRegistrationFault.IsNone() && ShouldInjectApplyFault(AfterRegistrationFault))
	{
		OutFailure = TEXT("Test fault injected after graph registration");
		return false;
	}

	TArray<FCortexGraphMigrationLink> CreatedLinks;
	FCortexCommandResult RemapError;
	if (!FCortexGraphMigrationOps::RemapBoundary(Blueprint, Graph, Plan, ReplacementEntry, ReplacementResult, CreatedLinks, RemapError))
	{
		OutFailure = RemapError.ErrorMessage;
		return false;
	}
	for (const FCortexGraphMigrationLink& Link : CreatedLinks)
	{
		Journal.Links.Add({ Link.FromNodeGuid, Link.FromPin, Link.ToNodeGuid, Link.ToPin });
	}
	Graph->NotifyGraphChanged();
	return true;
}

bool ApplyPrepared(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	FGraphPatchJournal& Journal,
	FCortexGraphPatchOutcome* OutOutcome,
	FCortexCommandResult& OutError)
{
	OutError = FCortexCommandResult();
	FString BlockReason;
	if (FCortexAssetMutationGuard::IsBlocked(Blueprint, BlockReason))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Asset is blocked after failed recovery: %s"), *BlockReason));
		return false;
	}
	if (!Blueprint || !Prepared.NormalizedRequest.IsValid() || Prepared.bDryRun)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("A non-preview prepared graph patch is required"));
		return false;
	}
	if (!FCortexGraphPatchState::ValidatePrecondition(
		Prepared.FingerprintBefore, FCortexGraphPatchState::ComputeFingerprint(Blueprint), OutError))
	{
		return false;
	}

	Journal.bPackageWasDirty = Blueprint->GetOutermost()->IsDirty();
	Journal.StatusBefore = Blueprint->Status;
	Journal.GeneratedStateBefore = FCortexGraphPatchState::ComputeGeneratedStateDigest(Blueprint);
	Journal.Transaction = MakeUnique<FScopedTransaction>(FText::FromString(
		Prepared.TransactionLabel.IsEmpty() ? FString(TEXT("Cortex: Apply Graph Patch")) : Prepared.TransactionLabel));

	auto Fail = [&](const FString& Message) -> bool
	{
		return HandleApplyFailure(Blueprint, Prepared, Journal, OutOutcome, OutError, Message,
			CortexErrorCodes::InvalidOperation, true);
	};

	if (Prepared.TransferPlan.IsValid())
	{
		// The transfer shell: both graphs of one asset, destination registration, destination
		// wiring, then source deletion for a move, all inside this one transaction. The caller
		// compiles once and the shared readback verifies both graphs.
		FCortexGraphMigrationTransferPlan TransferPlan;
		if (!FCortexGraphMigrationTransferPlan::FromJson(Prepared.TransferPlan, TransferPlan, OutError))
		{
			return false;
		}
		FGuid SourceGraphGuid;
		FGuid DestinationGraphGuid;
		FGuid::Parse(TransferPlan.SourceGraphGuid, SourceGraphGuid);
		FGuid::Parse(TransferPlan.DestinationGraphGuid, DestinationGraphGuid);
		UEdGraph* const SourceGraph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, SourceGraphGuid);
		UEdGraph* const DestinationGraph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, DestinationGraphGuid);
		if (!SourceGraph || !DestinationGraph)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				TEXT("a planned transfer graph did not re-resolve after the final guard"));
			return false;
		}
		Journal.Locators.GraphGuid = DestinationGraph->GraphGuid;
		Journal.Locators.SubgraphPath = TransferPlan.DestinationSubgraphPath;
		for (const FCortexGraphTransferNode& Node : TransferPlan.Nodes)
		{
			FGuid DestinationGuid;
			FGuid::Parse(Node.DestinationGuid, DestinationGuid);
			Journal.Locators.NodeGuidByClientId.Add(Node.SourceGuid, DestinationGuid);
		}
		// Both graphs carry a preservation contract, so recovery proves both of them restored.
		Journal.PreservationContracts = TransferPlan.Preservations;

		// R5 order: destination registration, destination wiring, source deletion. The source nodes
		// are resolved before registration so the deletion can never address an imported duplicate.
		TArray<UEdGraphNode*> SourceNodes;
		for (const FString& GuidText : TransferPlan.RemovalSet)
		{
			FGuid SourceGuid;
			UEdGraphNode* const SourceNode = FGuid::Parse(GuidText, SourceGuid)
				? FCortexGraphMigrationOps::FindNodeByGuidInGraph(SourceGraph, SourceGuid)
				: nullptr;
			if (!SourceNode)
			{
				return Fail(TEXT("a planned transfer source node no longer resolves in the source graph"));
			}
			SourceNodes.Add(SourceNode);
		}

		// The registration hands back every identity it registered, including on the failure path,
		// so a partially accepted import is always reversible.
		TArray<FGuid> CreatedGuids;
		const bool bRegistered = FCortexGraphMigrationOps::RegisterTransferNodes(Blueprint, TransferPlan, CreatedGuids, OutError);
		for (const FGuid& CreatedGuid : CreatedGuids)
		{
			Journal.AddedNodeRefs.Add({ DestinationGraph->GraphGuid, CreatedGuid });
		}
		if (!bRegistered)
		{
			return Fail(OutError.ErrorMessage);
		}
		if (ShouldInjectApplyFault(TEXT("migration_transfer_after_destination")))
		{
			return Fail(TEXT("Test fault injected after destination registration"));
		}

		TArray<FCortexGraphMigrationLink> CreatedLinks;
		FCortexCommandResult WireError;
		if (!FCortexGraphMigrationOps::WireTransfer(Blueprint, TransferPlan, CreatedLinks, WireError))
		{
			return Fail(WireError.ErrorMessage);
		}
		for (const FCortexGraphMigrationLink& Link : CreatedLinks)
		{
			Journal.GraphLinks.Add({ DestinationGraph->GraphGuid, Link.FromNodeGuid, Link.FromPin, Link.ToNodeGuid, Link.ToPin });
		}
		if (ShouldInjectApplyFault(TEXT("migration_transfer_after_wiring")))
		{
			return Fail(TEXT("Test fault injected after destination wiring"));
		}

		// Captured before the first removal, journaled only when the node is really removed.
		for (UEdGraphNode* SourceNode : SourceNodes)
		{
			Journal.CapturePreRemovalState(SourceNode);
		}
		for (UEdGraphNode* SourceNode : SourceNodes)
		{
			JournalNodeRemoved(SourceNode, Journal);
			SourceGraph->Modify();
			if (!SourceGraph->RemoveNode(SourceNode))
			{
				return Fail(TEXT("a planned transfer source node could not be removed from the source graph"));
			}
		}
		if (ShouldInjectApplyFault(TEXT("migration_transfer_after_source_removal")))
		{
			return Fail(TEXT("Test fault injected after source removal"));
		}
		// A retained create-delegate producer that fed a moved node has to keep a resolvable selection, or
		// severing its only link would refuse the move instead of leaving a node the compiler cannot use.
		if (!ReapplyPreRemovalState(Blueprint, Journal, /*bRefuseUnlinkedProducer=*/true))
		{
			return Fail(TEXT("the transfer would leave a create-delegate node without a resolvable delegate link"));
		}
		SourceGraph->NotifyGraphChanged();
		DestinationGraph->NotifyGraphChanged();
		return true;
	}

	if (Prepared.PrunePlan.IsValid())
	{
		// The prune shell: the approved uniquely owned island nodes of one entry inside one graph, all
		// inside this one transaction. Shared, blocked and out-of-island nodes are never touched: only
		// the links whose far endpoint is a deleted node go with them, and each removal is journaled by
		// durable identity so recovery re-registers the node and its exact pin state.
		FCortexGraphMigrationPrunePlan PrunePlan;
		if (!FCortexGraphMigrationPrunePlan::FromJson(Prepared.PrunePlan, PrunePlan, OutError))
		{
			return false;
		}
		FGuid PruneGraphGuid;
		FGuid::Parse(PrunePlan.GraphGuid, PruneGraphGuid);
		UEdGraph* const PruneGraph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, PruneGraphGuid);
		if (!PruneGraph)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				TEXT("the planned prune graph did not re-resolve after the final guard"));
			return false;
		}
		Journal.Locators.GraphGuid = PruneGraph->GraphGuid;
		Journal.Locators.SubgraphPath = PrunePlan.SubgraphPath;
		FGuid PruneEntryGuid;
		FGuid::Parse(PrunePlan.EntryNodeGuid, PruneEntryGuid);
		Journal.Locators.EntryNodeGuid = PruneEntryGuid;
		Journal.Locators.bHasEntryNode = true;
		// The retained body carries one preservation contract, verified by the readback and again by
		// recovery, so a restored graph is proven instead of assumed.
		Journal.PreservationContracts = { PrunePlan.Preservation };

		// As in the retirement path: capture the volatile state of every approved identity before the first
		// removal, but journal an entry only when the node is really removed.
		for (const FString& GuidText : PrunePlan.ApprovedGuids)
		{
			FGuid ApprovedGuid;
			UEdGraphNode* const ApprovedNode = FGuid::Parse(GuidText, ApprovedGuid)
				? FCortexGraphMigrationOps::FindNodeByGuidInGraph(PruneGraph, ApprovedGuid)
				: nullptr;
			if (!ApprovedNode)
			{
				return Fail(FString::Printf(TEXT("the approved island node '%s' no longer resolves in the pruned graph"), *GuidText));
			}
			Journal.CapturePreRemovalState(ApprovedNode);
		}

		for (const FString& GuidText : PrunePlan.ApprovedGuids)
		{
			FGuid ApprovedGuid;
			UEdGraphNode* const ApprovedNode = FGuid::Parse(GuidText, ApprovedGuid)
				? FCortexGraphMigrationOps::FindNodeByGuidInGraph(PruneGraph, ApprovedGuid)
				: nullptr;
			if (!ApprovedNode)
			{
				return Fail(FString::Printf(TEXT("the approved island node '%s' no longer resolves in the pruned graph"), *GuidText));
			}
			// The engine node-removal path: breakpoints and watches are cleared, the schema breaks the
			// links and DestroyNode removes the node, so a bound graph or subgraph cannot be orphaned.
			JournalNodeRemoved(ApprovedNode, Journal);
			FBlueprintEditorUtils::RemoveNode(Blueprint, ApprovedNode, /*bDontRecompile=*/true);
			if (FCortexGraphMigrationOps::FindNodeByGuidInGraph(PruneGraph, ApprovedGuid))
			{
				return Fail(FString::Printf(TEXT("the approved island node '%s' could not be removed"), *GuidText));
			}
		}
		if (ShouldInjectApplyFault(TEXT("migration_prune_removed")))
		{
			return Fail(TEXT("Test fault injected after the approved island nodes were removed"));
		}
		// The prune severs approved boundary links, so a retained create-delegate producer is repaired here
		// and refused when this removal took its only delegate link.
		if (!ReapplyPreRemovalState(Blueprint, Journal, /*bRefuseUnlinkedProducer=*/true))
		{
			return Fail(TEXT("the prune would leave a create-delegate node without a resolvable delegate link"));
		}
		PruneGraph->NotifyGraphChanged();
		return true;
	}

	if (Prepared.RetirementPlan.IsValid())
	{
		FCortexGraphMigrationRetirePlan RetirePlan;
		if (!FCortexGraphMigrationRetirePlan::FromJson(Prepared.RetirementPlan, RetirePlan, OutError))
		{
			return false;
		}
		FGuid RetirementGraphGuid;
		if (!FGuid::Parse(RetirePlan.GraphGuid, RetirementGraphGuid))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				TEXT("the prepared retirement plan carries an invalid graph identity"));
			return false;
		}
		UEdGraph* const RetirementGraph =
			FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, RetirementGraphGuid);
		if (!RetirementGraph)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				TEXT("the planned retirement graph did not re-resolve after the final guard"));
			return false;
		}
		Journal.Locators.GraphGuid = RetirementGraph->GraphGuid;
		Journal.Locators.SubgraphPath.Reset();
		Journal.PreservationContracts = { RetirePlan.Preservation };

		// The volatile per-class state of every approved identity is captured before the first mutation,
		// because a removal breaks the links of the nodes it reaches and some node classes clear their own
		// state when a link goes away. The capture is not a removal entry: `JournalNodeRemoved` records the
		// removal immediately before it happens, so only nodes that were really removed are restored.
		for (const FString& GuidText : RetirePlan.ApprovedGuids)
		{
			FGuid ApprovedGuid;
			UEdGraphNode* const ApprovedNode = FGuid::Parse(GuidText, ApprovedGuid)
				? FCortexGraphMigrationOps::FindNodeByGuidInGraph(RetirementGraph, ApprovedGuid)
				: nullptr;
			if (!ApprovedNode)
			{
				return Fail(FString::Printf(TEXT("the approved retirement node '%s' no longer resolves in the named graph"),
					*GuidText));
			}
			Journal.CapturePreRemovalState(ApprovedNode);
			JournalRemovalLinkOrders(ApprovedNode, Journal);
		}

		for (int32 Index = 0; Index < RetirePlan.ApprovedGuids.Num(); ++Index)
		{
			const FString& GuidText = RetirePlan.ApprovedGuids[Index];
			FGuid ApprovedGuid;
			UEdGraphNode* const ApprovedNode = FGuid::Parse(GuidText, ApprovedGuid)
				? FCortexGraphMigrationOps::FindNodeByGuidInGraph(RetirementGraph, ApprovedGuid)
				: nullptr;
			if (!ApprovedNode)
			{
				return Fail(FString::Printf(TEXT("the approved retirement node '%s' no longer resolves in the named graph"),
					*GuidText));
			}
			JournalNodeRemoved(ApprovedNode, Journal);
			FBlueprintEditorUtils::RemoveNode(Blueprint, ApprovedNode, /*bDontRecompile=*/true);
			if (FCortexGraphMigrationOps::FindNodeByGuidInGraph(RetirementGraph, ApprovedGuid))
			{
				return Fail(FString::Printf(TEXT("the approved retirement node '%s' could not be removed"), *GuidText));
			}
			if (Index == 0 && ShouldInjectApplyFault(TEXT("migration_retire_after_first_removal")))
			{
				return Fail(TEXT("Test fault injected after the first approved retirement removal"));
			}
		}
		if (ShouldInjectApplyFault(TEXT("migration_retire_after_removals")))
		{
			return Fail(TEXT("Test fault injected after the approved retirement nodes were removed"));
		}
		// A retained create-delegate producer whose link this retirement cut is repaired here, and the
		// retirement is refused when it took the producer's only delegate link, so no retained node is left
		// in a state the compiler cannot resolve.
		if (!ReapplyPreRemovalState(Blueprint, Journal, /*bRefuseUnlinkedProducer=*/true))
		{
			return Fail(TEXT("the retirement would leave a create-delegate node without a resolvable delegate link"));
		}
		RetirementGraph->NotifyGraphChanged();
		return true;
	}

	if (Prepared.RewirePlan.IsValid())
	{
		// The orphan-output repair: the reviewed consumers of an in-use orphan output are reconnected
		// to the call's current output of the same canonical type, then the unlinked orphan pin is
		// removed. Nothing is created or re-authored, so the call node is never reconstructed.
		FCortexGraphMigrationCallOutputPlan Plan;
		if (!FCortexGraphMigrationCallOutputPlan::FromJson(Prepared.RewirePlan, Plan, OutError))
		{
			return false;
		}
		FGuid RewireGraphGuid;
		if (!FGuid::Parse(Plan.GraphGuid, RewireGraphGuid))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				TEXT("the prepared call-output plan carries an invalid graph identity"));
			return false;
		}
		UEdGraph* const RewireGraph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, RewireGraphGuid);
		if (!RewireGraph)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				TEXT("the planned call-output graph did not re-resolve after the final guard"));
			return false;
		}
		FGuid RewireCallGuid;
		if (!FGuid::Parse(Plan.CallNodeGuid, RewireCallGuid))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				TEXT("the prepared call-output plan carries an invalid call identity"));
			return false;
		}
		UEdGraphNode* const RewireCallNode = FCortexGraphMigrationOps::FindNodeByGuidInGraph(RewireGraph, RewireCallGuid);
		if (!RewireCallNode)
		{
			return Fail(TEXT("the planned call node no longer resolves in the named graph"));
		}
		if (RewireCallNode->GetClass()->GetPathName() != Plan.CallNodeClassPath)
		{
			return Fail(TEXT("the planned call node class changed after the final guard"));
		}
		Journal.Locators.GraphGuid = RewireGraph->GraphGuid;
		Journal.Locators.SubgraphPath = Plan.SubgraphPath;
		// The retained graph carries one preservation contract, verified by the readback and again by
		// recovery, so a restored body is proven instead of assumed. The call node is excluded because
		// the reviewed consumer links, not a capture, prove it.
		Journal.PreservationContracts = { Plan.Preservation };

		UEdGraphPin* const StalePin = RewireCallNode->FindPin(FName(*Plan.StalePinName), EGPD_Output);
		UEdGraphPin* const ReplacementPin = RewireCallNode->FindPin(FName(*Plan.ReplacementPinName), EGPD_Output);
		if (!StalePin || !StalePin->bOrphanedPin)
		{
			return Fail(FString::Printf(
				TEXT("the planned stale orphan output pin '%s' no longer resolves as an orphan"), *Plan.StalePinName));
		}
		if (!ReplacementPin || ReplacementPin->bOrphanedPin)
		{
			return Fail(FString::Printf(
				TEXT("the planned replacement output pin '%s' no longer resolves as a live output"), *Plan.ReplacementPinName));
		}
		const UEdGraphSchema* const Schema = RewireGraph->GetSchema();
		if (!Schema)
		{
			return Fail(TEXT("the target graph has no schema"));
		}
		// The rollback primitive for the broken links, captured before the first mutation: the call
		// node's complete pin identity recreates the orphan pin and its original links on recovery.
		JournalNodePins(RewireCallNode, Journal);
		RewireCallNode->Modify();
		RewireGraph->Modify();

		for (int32 EdgeIndex = 0; EdgeIndex < Plan.Edges.Num(); ++EdgeIndex)
		{
			const FCortexGraphCallOutputEdge& Edge = Plan.Edges[EdgeIndex];
			FGuid FarGuid;
			UEdGraphNode* const FarNode = FGuid::Parse(Edge.FarGuid, FarGuid)
				? FCortexGraphMigrationOps::FindNodeByGuidInGraph(RewireGraph, FarGuid)
				: nullptr;
			UEdGraphPin* const FarPin = FarNode ? FarNode->FindPin(FName(*Edge.FarPin), EGPD_Input) : nullptr;
			if (!FarPin)
			{
				return Fail(FString::Printf(TEXT("the reviewed consumer '%s.%s' no longer resolves in the named graph"),
					*Edge.FarGuid, *Edge.FarPin));
			}
			if (!FarPin->LinkedTo.Contains(StalePin))
			{
				return Fail(FString::Printf(
					TEXT("the reviewed consumer '%s.%s' is no longer linked to the stale orphan output pin"),
					*Edge.FarGuid, *Edge.FarPin));
			}
			// The consumer is journaled before its first changed link: `TryCreateConnection` notifies
			// both endpoint nodes, and a K2 consumer can retype its own pins and reset their defaults in
			// that callback. Without the snapshot a later failure could only restore the call node, so
			// the consumer-side change would survive and the rollback could not be verified.
			JournalNodePins(FarNode, Journal);
			// Only the reviewed old link is broken, and only through this explicit break: the schema's
			// BREAK_OTHERS response is never allowed to drop a link the caller did not approve.
			StalePin->BreakLinkTo(FarPin);
			const FPinConnectionResponse Response = Schema->CanCreateConnection(ReplacementPin, FarPin);
			if (Response.Response != CONNECT_RESPONSE_MAKE || !Schema->TryCreateConnection(ReplacementPin, FarPin))
			{
				return Fail(FString::Printf(
					TEXT("the reviewed replacement edge '%s.%s' is no longer a direct connection: %s"),
					*Edge.FarGuid, *Edge.FarPin, *Response.Message.ToString()));
			}
			Journal.Links.Add({ ReplacementPin->GetOwningNode()->NodeGuid, ReplacementPin->PinName,
				FarPin->GetOwningNode()->NodeGuid, FarPin->PinName });
			if (EdgeIndex == 0 && ShouldInjectApplyFault(TEXT("migration_rewire_after_first_reconnect")))
			{
				return Fail(TEXT("Test fault injected after the first rewired consumer edge"));
			}
		}
		if (!StalePin->LinkedTo.IsEmpty())
		{
			return Fail(TEXT("the orphan output pin still carries a link after the reviewed edges were rewired"));
		}
		// RemovePin deliberately does not break links, so every link was broken explicitly above. The
		// call node is never reconstructed: the surviving pin set the readback proves would not survive
		// a rebuild.
		RewireCallNode->Modify();
		// The removal is re-resolved by direction as well as name, exactly as the planner and the native
		// readback resolve the stale pin: a migrated signature can leave a surviving *input* carrying the
		// historic output's name, so a name-only lookup would find that input after a successful removal
		// and report it as a failure, rolling a correct repair back. The pin's identity is read before the
		// removal because RemovePin invalidates the pin object.
		const FName RemovedPinName = StalePin->PinName;
		const EEdGraphPinDirection RemovedPinDirection = StalePin->Direction;
		RewireCallNode->RemovePin(StalePin);
		if (RewireCallNode->FindPin(RemovedPinName, RemovedPinDirection))
		{
			return Fail(TEXT("the stale orphan output pin could not be removed from the call node"));
		}
		if (ShouldInjectApplyFault(TEXT("migration_rewire_after_removal")))
		{
			return Fail(TEXT("Test fault injected after the orphan output pin was removed"));
		}
		RewireGraph->NotifyGraphChanged();
		return true;
	}

	if (Prepared.RetargetPlan.IsValid())
	{
		// The call retargeting: every reviewed message, typed call and cast of the old endpoint is re-pointed at the new one
		// (a message -> call site is replaced by a direct typed call at a derived identity) and the reviewed links are re-made
		// through the schema - never with BREAK_OTHERS - all inside this one transaction, with one caller compile.
		FCortexGraphMigrationRetargetPlan Plan;
		if (!FCortexGraphMigrationRetargetPlan::FromJson(Prepared.RetargetPlan, Plan, OutError))
		{
			return false;
		}
		UClass* FromOwner = nullptr;
		UClass* ToOwner = nullptr;
		UFunction* ToFunction = nullptr;
		if (!FCortexGraphRetargetOps::ResolveEndpoints(Plan, FromOwner, ToOwner, ToFunction, OutError))
		{
			return false;
		}
		if (Plan.Sites.IsEmpty() || Plan.HasBlockedSite())
		{
			return Fail(TEXT("the retarget plan carries no site or a blocked site"));
		}
		const UEdGraphSchema_K2* const Schema = GetDefault<UEdGraphSchema_K2>();
		Journal.bRetargetApply = true;
		Journal.PreservationContracts = Plan.Preservations;
		FGuid::Parse(Plan.Sites[0].GraphGuid, Journal.Locators.GraphGuid);
		Journal.Locators.SubgraphPath = Plan.Sites[0].SubgraphPath;
		for (const FCortexGraphRetargetSite& Site : Plan.Sites)
		{
			FGuid Replacement;
			if (!Site.ReplacementGuid.IsEmpty() && FGuid::Parse(Site.ReplacementGuid, Replacement))
			{
				Journal.Locators.NodeGuidByClientId.Add(FString(TEXT("retarget:")) + Site.NodeGuid, Replacement);
			}
		}
		// A failed apply restores every node and rebuilds the generated class through its one recovery compile.
		Journal.bCompileAttempted = Prepared.bCompile;

		struct FRetargetStep
		{
			const FCortexGraphRetargetSite* Site = nullptr;
			UEdGraph* Graph = nullptr;
			UEdGraphNode* Node = nullptr;
			UEdGraphNode* After = nullptr;
			FGuid ReplacementGuid;
			FGuid OldGuid;
			int32 NodeIndex = INDEX_NONE;
		};
		TArray<FRetargetStep> Steps;
		for (const FCortexGraphRetargetSite& Site : Plan.Sites)
		{
			FRetargetStep Step;
			Step.Site = &Site;
			FGuid GraphGuid;
			FGuid NodeGuid;
			FGuid::Parse(Site.GraphGuid, GraphGuid);
			FGuid::Parse(Site.NodeGuid, NodeGuid);
			Step.Graph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, GraphGuid);
			Step.Node = FCortexGraphMigrationOps::FindNodeByGuidInGraph(Step.Graph, NodeGuid);
			if (!Step.Node)
			{
				return Fail(FString::Printf(TEXT("the reviewed site '%s' no longer resolves in its graph"), *Site.NodeGuid));
			}
			FString Kind;
			bool bUnsupportedClass = false;
			if (Step.Node->GetClass()->GetPathName() != Site.NodeClassPath
				|| !FCortexGraphRetargetOps::ClassifySite(Step.Node, FromOwner, Plan.FromFunction, Kind, bUnsupportedClass)
				|| Kind != Site.Kind || bUnsupportedClass)
			{
				return Fail(FString::Printf(TEXT("the reviewed site '%s' is no longer a %s site of the old endpoint"), *Site.NodeGuid, *Site.Kind));
			}
			if (!Site.ReplacementGuid.IsEmpty())
			{
				FGuid::Parse(Site.ReplacementGuid, Step.ReplacementGuid);
			}
			Step.OldGuid = NodeGuid;
			Step.NodeIndex = Step.Graph->Nodes.IndexOfByKey(Step.Node);
			Steps.Add(Step);
		}
		auto FindStep = [&Steps](const FString& NodeGuid) -> FRetargetStep*
		{
			return Steps.FindByPredicate([&NodeGuid](const FRetargetStep& Candidate) { return Candidate.Site->NodeGuid == NodeGuid; });
		};

		// Journal before the first mutation. The replaced message nodes are journaled for removal, highest index first within a
		// graph, so recovery re-inserts every one of them at its exact recorded position; the re-pointed nodes keep a full pin
		// snapshot and the reference to put back; every node a site links to keeps a pin snapshot of its own.
		TArray<int32> RemovalOrder;
		for (int32 Index = 0; Index < Steps.Num(); ++Index)
		{
			if (Steps[Index].ReplacementGuid.IsValid())
			{
				RemovalOrder.Add(Index);
			}
		}
		RemovalOrder.Sort([&Steps](const int32 A, const int32 B)
		{
			const FString GraphA = Steps[A].Graph->GraphGuid.ToString();
			const FString GraphB = Steps[B].Graph->GraphGuid.ToString();
			return GraphA != GraphB ? GraphA < GraphB : Steps[A].NodeIndex > Steps[B].NodeIndex;
		});
		for (const int32 Index : RemovalOrder)
		{
			JournalNodeRemoved(Steps[Index].Node, Journal);
		}
		for (FRetargetStep& Step : Steps)
		{
			if (!Step.ReplacementGuid.IsValid())
			{
				JournalNodePins(Step.Node, Journal);
				FGraphPatchJournal::FRetargetNodeState State;
				State.GraphGuid = Step.Graph->GraphGuid;
				State.NodeGuid = Step.Node->NodeGuid;
				if (const UK2Node_DynamicCast* const CastNode = Cast<UK2Node_DynamicCast>(Step.Node))
				{
					State.bIsCast = true;
					State.CastTargetType = CastNode->TargetType;
				}
				else if (const UK2Node_CallFunction* const Call = Cast<UK2Node_CallFunction>(Step.Node))
				{
					State.FunctionReference = Call->FunctionReference;
				}
				for (const UEdGraphPin* Pin : Step.Node->Pins)
				{
					if (Pin && !Pin->SubPins.IsEmpty())
					{
						State.SplitPins.Add({ Pin->PinName, Pin->Direction });
					}
				}
				// Parents are named as a prefix of their members, so ordering by name length splits a parent first.
				State.SplitPins.Sort([](const TPair<FName, EEdGraphPinDirection>& A, const TPair<FName, EEdGraphPinDirection>& B)
				{
					return A.Key.ToString().Len() < B.Key.ToString().Len();
				});
				Journal.RetargetStates.Add(MoveTemp(State));
			}
			JournalRemovalLinkOrders(Step.Node, Journal);
			for (const UEdGraphPin* Pin : Step.Node->Pins)
			{
				if (!Pin) continue;
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					UEdGraphNode* const Far = Linked ? Linked->GetOwningNode() : nullptr;
					if (Far && !FindStep(Far->NodeGuid.ToString()))
					{
						JournalNodePins(Far, Journal);
					}
				}
			}
		}

		// Every link of every site is broken first (never through a connection response), so the reconstruction of a
		// re-pointed node orphans nothing and the reviewed links are re-made once, against the final pins.
		for (FRetargetStep& Step : Steps)
		{
			Step.Node->Modify();
			Step.Graph->Modify();
			for (UEdGraphPin* Pin : Step.Node->Pins)
			{
				if (Pin) Pin->BreakAllPinLinks();
			}
		}
		for (int32 Index = 0; Index < Steps.Num(); ++Index)
		{
			FRetargetStep& Step = Steps[Index];
			FString StepFailure;
			if (Step.ReplacementGuid.IsValid())
			{
				UK2Node_CallFunction* const Created = FCortexGraphRetargetOps::CreateCallReplacement(
					Step.Graph, Step.Node, *Step.Site, Step.ReplacementGuid, ToOwner, Plan.ToFunction, StepFailure);
				if (!Created)
				{
					return Fail(StepFailure);
				}
				Journal.RetargetCreated.Add({ Step.Graph->GraphGuid, Step.ReplacementGuid });
				Step.After = Created;
			}
			else
			{
				if (!FCortexGraphRetargetOps::ApplyNodeRetarget(Step.Node, *Step.Site, ToOwner, Plan.ToFunction, StepFailure))
				{
					return Fail(StepFailure);
				}
				Step.After = Step.Node;
			}
			if (Index == 0 && ShouldInjectApplyFault(TEXT("migration_retarget_after_first_site")))
			{
				return Fail(TEXT("Test fault injected after the first retargeted site"));
			}
		}

		// The reviewed links, re-made through the schema between the final nodes. A link between two sites is made once.
		for (FRetargetStep& Step : Steps)
		{
			for (const FCortexGraphRetargetPin& Reviewed : Step.Site->Pins)
			{
				if (Reviewed.Links.IsEmpty()) continue;
				const EEdGraphPinDirection Direction = static_cast<EEdGraphPinDirection>(Reviewed.Direction);
				UEdGraphPin* const NewPin = Reviewed.MapsTo.IsEmpty() ? nullptr : Step.After->FindPin(FName(*Reviewed.MapsTo), Direction);
				if (!NewPin)
				{
					return Fail(FString::Printf(TEXT("the replacement pin of '%s' on %s does not exist"), *Reviewed.Name, *Step.Site->NodeGuid));
				}
				for (const FCortexGraphRetargetLink& Link : Reviewed.Links)
				{
					const EEdGraphPinDirection FarDirection = Direction == EGPD_Input ? EGPD_Output : EGPD_Input;
					UEdGraphNode* FarNode = nullptr;
					FString FarPinName = Link.Pin;
					if (FRetargetStep* const FarStep = FindStep(Link.NodeGuid))
					{
						FarNode = FarStep->After;
						for (const FCortexGraphRetargetPin& FarReviewed : FarStep->Site->Pins)
						{
							if (FarReviewed.Name == Link.Pin && FarReviewed.Direction == static_cast<int32>(FarDirection))
							{
								FarPinName = FarReviewed.MapsTo;
							}
						}
					}
					else
					{
						FGuid FarGuid;
						FGuid::Parse(Link.NodeGuid, FarGuid);
						FarNode = FCortexGraphMigrationOps::FindNodeByGuidInGraph(Step.Graph, FarGuid);
					}
					UEdGraphPin* const FarPin = FarNode && !FarPinName.IsEmpty() ? FarNode->FindPin(FName(*FarPinName), FarDirection) : nullptr;
					if (!FarPin)
					{
						return Fail(FString::Printf(TEXT("the reviewed link target %s.%s no longer resolves"), *Link.NodeGuid, *Link.Pin));
					}
					if (NewPin->LinkedTo.Contains(FarPin)) continue;
					const FPinConnectionResponse Response = Schema->CanCreateConnection(NewPin, FarPin);
					if (Response.Response != CONNECT_RESPONSE_MAKE || !Schema->TryCreateConnection(NewPin, FarPin))
					{
						return Fail(FString::Printf(TEXT("the reviewed link '%s' -> %s.%s is no longer a direct connection: %s"),
							*Reviewed.MapsTo, *FarNode->NodeGuid.ToString(), *FarPin->PinName.ToString(), *Response.Message.ToString()));
					}
					Journal.Links.Add({ NewPin->GetOwningNode()->NodeGuid, NewPin->PinName, FarPin->GetOwningNode()->NodeGuid, FarPin->PinName });
				}
			}
		}

		// The replaced message nodes leave last, highest index first, exactly as they were journaled.
		for (const int32 Index : RemovalOrder)
		{
			FRetargetStep& Step = Steps[Index];
			FBlueprintEditorUtils::RemoveNode(Blueprint, Step.Node, /*bDontRecompile=*/true);
			if (FCortexGraphMigrationOps::FindNodeByGuidInGraph(Step.Graph, Step.OldGuid))
			{
				return Fail(FString::Printf(TEXT("the replaced message node '%s' could not be removed"), *Step.Site->NodeGuid));
			}
		}
		if (ShouldInjectApplyFault(TEXT("migration_retarget_after_sites")))
		{
			return Fail(TEXT("Test fault injected after every site was retargeted"));
		}
		for (FRetargetStep& Step : Steps)
		{
			Step.Graph->NotifyGraphChanged();
		}
		return true;
	}

	if (Prepared.InterfacePlan.IsValid())
	{
		// The interface swap: the graphs of the mapped functions are adopted by a new description of the new interface (every
		// body node keeps its identity), each stale entry/terminator is replaced through the replace_entry path, then the old
		// description and the stubs it owned are removed - all inside this one transaction, with one caller compile.
		FCortexGraphMigrationInterfacePlan Plan;
		if (!FCortexGraphMigrationInterfacePlan::FromJson(Prepared.InterfacePlan, Plan, OutError))
		{
			return false;
		}
		UClass* OldInterface = nullptr;
		UClass* NewInterface = nullptr;
		if (!FCortexGraphInterfaceMigration::ResolveInterfaceClass(Plan.OldInterface, OldInterface, OutError)
			|| !FCortexGraphInterfaceMigration::ResolveInterfaceClass(Plan.NewInterface, NewInterface, OutError))
		{
			return false;
		}
		for (const FCortexGraphInterfaceFunctionPlan& Function : Plan.Functions)
		{
			FGuid EntryIdentity;
			FGuid ResultIdentity;
			FGuid::Parse(Function.EntryIdentity, EntryIdentity);
			FGuid::Parse(Function.ResultIdentity, ResultIdentity);
			Journal.Locators.NodeGuidByClientId.Add(TEXT("entry:") + Function.To, EntryIdentity);
			if (!Function.bToIsEvent && Function.bToHasResult)
			{
				Journal.Locators.NodeGuidByClientId.Add(TEXT("result:") + Function.To, ResultIdentity);
			}
		}
		if (Plan.Functions.Num() > 0)
		{
			FGuid::Parse(Plan.Functions[0].SourceGraphGuid, Journal.Locators.GraphGuid);
		}
		// Every touched graph carries a preservation contract, proven by the readback and again by recovery.
		Journal.PreservationContracts = Plan.Preservations;
		Journal.InterfaceCapture.Capture(Blueprint);
		// The swap rewrites the interface list the generated class is built from: a failed apply rebuilds the class through
		// its one recovery compile.
		Journal.bCompileAttempted = true;

		FString SwapFailure;
		if (!FCortexGraphInterfaceMigration::SwapInterfaces(Blueprint, Plan, OldInterface, NewInterface, Journal.InterfaceCapture, SwapFailure))
		{
			return Fail(SwapFailure);
		}
		if (ShouldInjectApplyFault(TEXT("migration_interface_after_swap")))
		{
			return Fail(TEXT("Test fault injected after the interface swap"));
		}

		for (const FCortexGraphInterfaceFunctionPlan& Function : Plan.Functions)
		{
			TSharedPtr<FJsonObject> EntryMigration;
			TSharedPtr<FJsonObject> Selector;
			FCortexGraphInterfaceMigration::BuildEntryMigration(Function, Plan, EntryMigration, Selector);
			FCortexGraphMigrationIdentity Identity;
			FGuid::Parse(Function.EntryIdentity, Identity.EntryGuid);
			FGuid::Parse(Function.ResultIdentity, Identity.ResultGuid);
			FCortexGraphMigrationPlanOptions Options;
			Options.bSkipLoadedPackageInventory = true;
			Options.SourceDeclarationName = FName(*Function.From);
			Options.SourceDeclarationOwner = OldInterface;
			FCortexGraphMigrationPlan EntryPlan;
			bool bEntryReused = false;
			FCortexCommandResult PlanError;
			if (!FCortexGraphMigrationOps::Plan(Blueprint, EntryMigration, Selector, Identity, EntryPlan, bEntryReused, PlanError, &Options))
			{
				return Fail(FString::Printf(TEXT("the entry replacement of '%s' no longer plans after the interface swap: %s"), *Function.To, *PlanError.ErrorMessage));
			}
			if (bEntryReused)
			{
				return Fail(FString::Printf(TEXT("the deterministic replacement of '%s' already exists before its replacement"), *Function.To));
			}
			FGuid EntryGraphGuid;
			FGuid::Parse(EntryPlan.GraphGuid, EntryGraphGuid);
			UEdGraph* const EntryGraph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, EntryGraphGuid);
			if (!EntryGraph)
			{
				return Fail(FString::Printf(TEXT("the graph of '%s' did not re-resolve after the interface swap"), *Function.To));
			}
			FString EntryFailure;
			if (!ApplyEntryReplacement(Blueprint, EntryGraph, EntryPlan, Journal, NAME_None, NAME_None, EntryFailure))
			{
				return Fail(EntryFailure);
			}
			// The replacement result is created with the declaration's plain defaults: the authored literals of the mapped result inputs
			// are applied to it here and read back by the interface readback.
			FString DefaultsFailure;
			if (!FCortexGraphInterfaceMigration::ApplyResultDefaults(Blueprint, Function, DefaultsFailure))
			{
				return Fail(DefaultsFailure);
			}
			Journal.InterfaceEntryPlans.Add(MoveTemp(EntryPlan));
		}
		if (ShouldInjectApplyFault(TEXT("migration_interface_after_entries")))
		{
			return Fail(TEXT("Test fault injected after the entry replacements"));
		}

		// Event stubs of dropped functions are removed explicitly (journaled, restored by identity on recovery).
		for (const FCortexGraphInterfaceDroppedStub& Stub : Plan.DroppedStubs)
		{
			if (Stub.Kind != TEXT("event"))
			{
				continue;
			}
			FGuid StubGraphGuid;
			FGuid StubNodeGuid;
			FGuid::Parse(Stub.GraphGuid, StubGraphGuid);
			FGuid::Parse(Stub.NodeGuid, StubNodeGuid);
			UEdGraph* const StubGraph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, StubGraphGuid);
			UEdGraphNode* const StubNode = FCortexGraphMigrationOps::FindNodeByGuidInGraph(StubGraph, StubNodeGuid);
			if (!StubNode)
			{
				return Fail(FString::Printf(TEXT("the dropped event stub '%s' no longer resolves"), *Stub.Function));
			}
			JournalNodeRemoved(StubNode, Journal);
			StubGraph->Modify();
			StubGraph->RemoveNode(StubNode);
		}
		FString RemovalFailure;
		if (!FCortexGraphInterfaceMigration::RemoveOldInterface(Blueprint, OldInterface, RemovalFailure))
		{
			return Fail(RemovalFailure);
		}
		if (ShouldInjectApplyFault(TEXT("migration_interface_after_removal")))
		{
			return Fail(TEXT("Test fault injected after the old interface removal"));
		}
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
		return true;
	}

	if (Prepared.MigrationPlan.IsValid())
	{
		// The migration shell: one journaled entry/terminator replacement (plus an optional member
		// removal) inside the same transaction, followed by the caller's single compile and the
		// shared readback.
		FCortexGraphMigrationPlan Plan;
		if (!FCortexGraphMigrationPlan::FromJson(Prepared.MigrationPlan, Plan, OutError))
		{
			return false;
		}
		FGuid GraphGuid;
		FGuid::Parse(Plan.GraphGuid, GraphGuid);
		UEdGraph* MigrationGraph = FCortexGraphMigrationOps::FindGraphByGuid(Blueprint, GraphGuid);
		if (!MigrationGraph)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				TEXT("the migration target graph did not re-resolve after the final guard"));
			return false;
		}
		Journal.Locators.GraphGuid = MigrationGraph->GraphGuid;
		Journal.Locators.SubgraphPath = Plan.SubgraphPath;
		Journal.Locators.EntryNodeGuid = Plan.Identity.EntryGuid;
		Journal.Locators.bHasEntryNode = true;
		Journal.Locators.NodeGuidByClientId.Add(TEXT("entry"), Plan.Identity.EntryGuid);
		if (Plan.HasResultTerminator())
		{
			Journal.Locators.NodeGuidByClientId.Add(TEXT("result"), Plan.Identity.ResultGuid);
		}

		// The preservation contract is captured before the first migration mutation, so recovery can
		// prove the downstream body came back instead of assuming it.
		Journal.bVerifyPreservation = true;
		Journal.PreservationGraphGuid = MigrationGraph->GraphGuid;
		Journal.PreservationExcludedGuids.Add(Plan.Identity.EntryGuid);
		Journal.PreservationExcludedGuids.Add(Plan.Identity.ResultGuid);
		FGuid SourceEntryGuid;
		if (FGuid::Parse(Plan.SourceEntryGuid, SourceEntryGuid)) Journal.PreservationExcludedGuids.Add(SourceEntryGuid);
		FGuid SourceResultGuid;
		if (FGuid::Parse(Plan.SourceResultGuid, SourceResultGuid)) Journal.PreservationExcludedGuids.Add(SourceResultGuid);
		for (const FString& GuidText : Plan.MemberReferenceNodeGuids)
		{
			FGuid ReferenceGuid;
			if (FGuid::Parse(GuidText, ReferenceGuid)) Journal.PreservationExcludedGuids.Add(ReferenceGuid);
		}
		Journal.PreservationBefore = FCortexGraphMigrationOps::CapturePreservation(
			Blueprint, MigrationGraph, Journal.PreservationExcludedGuids);

		if (Plan.bRemoveMember)
		{
			// The engine's self-only variable removal destroys the referencing nodes, so they are
			// detached and journaled first and come back with the member on recovery. Their volatile state
			// is captured before the first removal; the removal entry is recorded only when one really
			// happens.
			TArray<UEdGraphNode*> ReferenceNodes;
			for (const FString& GuidText : Plan.MemberReferenceNodeGuids)
			{
				FGuid ReferenceGuid;
				FGuid::Parse(GuidText, ReferenceGuid);
				UEdGraphNode* ReferenceNode = FCortexGraphMigrationOps::FindNodeByGuid(Blueprint, ReferenceGuid);
				if (!ReferenceNode || !ReferenceNode->GetGraph())
				{
					return Fail(TEXT("a planned shadowing-member reference no longer resolves"));
				}
				ReferenceNodes.Add(ReferenceNode);
			}
			for (UEdGraphNode* ReferenceNode : ReferenceNodes)
			{
				Journal.CapturePreRemovalState(ReferenceNode);
			}
			for (UEdGraphNode* ReferenceNode : ReferenceNodes)
			{
				JournalNodeRemoved(ReferenceNode, Journal);
				ReferenceNode->GetGraph()->RemoveNode(ReferenceNode);
			}
			Journal.Member.Name = FName(*Plan.MemberName);
			Journal.Member.Index = FBlueprintEditorUtils::FindNewVariableIndex(Blueprint, Journal.Member.Name);
			Journal.Member.Captured = FCortexGraphMigrationOps::CaptureShadowingMember(Blueprint, Journal.Member.Name);
			Journal.bMemberCaptured = Journal.Member.Captured.IsValid();
			if (!Journal.bMemberCaptured)
			{
				return Fail(TEXT("the planned shadowing member no longer resolves"));
			}
			FCortexCommandResult MemberError;
			if (!FCortexGraphMigrationOps::RemoveShadowingMember(Blueprint, Journal.Member.Name, MemberError))
			{
				return Fail(MemberError.ErrorMessage);
			}
		}

		FString EntryFailure;
		if (!ApplyEntryReplacement(Blueprint, MigrationGraph, Plan, Journal,
				TEXT("migration_entry_removed"), TEXT("migration_after_registration"), EntryFailure))
		{
			return Fail(EntryFailure);
		}
		return true;
	}

	const TSharedPtr<FJsonObject>* TargetPtr = nullptr;
	if (!Prepared.NormalizedRequest->TryGetObjectField(TEXT("target"), TargetPtr) || !TargetPtr || !TargetPtr->IsValid())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Prepared patch has no target"));
		return false;
	}
	UEdGraphNode* ImplementationEntry = nullptr;
	UEdGraphNode* ImplementationResult = nullptr;
	UEdGraphNode* ImplementationParentCall = nullptr;
	UEdGraph* Graph = nullptr;
	FCortexGraphPatchState ImplementationState;
	const TSharedPtr<FJsonObject>* GraphRefPtr = nullptr;
	if ((*TargetPtr)->TryGetObjectField(TEXT("graph_ref"), GraphRefPtr) && GraphRefPtr && GraphRefPtr->IsValid())
	{
		FString GraphGuidString;
		FString SubgraphPath;
		FGuid GraphGuid;
		if (!(*GraphRefPtr)->TryGetStringField(TEXT("graph_guid"), GraphGuidString) || !FGuid::Parse(GraphGuidString, GraphGuid)
			|| ((*GraphRefPtr)->HasField(TEXT("subgraph_path"))
				&& !(*GraphRefPtr)->TryGetStringField(TEXT("subgraph_path"), SubgraphPath)))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Prepared graph target has an invalid graph reference"));
			return false;
		}
		Journal.Locators.GraphGuid = GraphGuid;
		Journal.Locators.SubgraphPath = SubgraphPath;
		if (!ResolveGraphByGuid(Blueprint, GraphGuid, SubgraphPath, Graph, OutError))
		{
			return false;
		}
	}
	else
	{
		const TSharedPtr<FJsonObject>* ImplementationPtr = nullptr;
		if (!(*TargetPtr)->TryGetObjectField(TEXT("implementation"), ImplementationPtr) || !ImplementationPtr || !ImplementationPtr->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Prepared patch target is invalid"));
			return false;
		}
		FCortexGraphImplementationEnsureResult Ensured =
			FCortexGraphImplementationOps::EnsureForPatch(Blueprint, *ImplementationPtr, ImplementationState);
		if (!Ensured.bSuccess || !Ensured.Graph)
		{
			OutError = Ensured;
			return false;
		}
		ImplementationEntry = Ensured.EntryNode;
		Graph = Ensured.Graph;
		Journal.Locators.GraphGuid = Graph->GraphGuid;
		Journal.Locators.SubgraphPath.Reset();
		for (UEdGraphNode* CreatedNode : ImplementationState.AddedNodes)
		{
			if (CreatedNode && CreatedNode->NodeGuid.IsValid())
			{
				Journal.AddedNodeGuids.Add(CreatedNode->NodeGuid);
			}
		}
		for (UEdGraph* CreatedGraph : ImplementationState.AddedGraphs)
		{
			if (CreatedGraph)
			{
				Journal.AddedGraphs.Add(CreatedGraph);
			}
		}
		if (ImplementationEntry && ImplementationEntry->NodeGuid.IsValid())
		{
			Journal.Locators.EntryNodeGuid = ImplementationEntry->NodeGuid;
			Journal.Locators.bHasEntryNode = true;
		}
		// Reserved locator `result`: addressable only when the function graph has exactly one result node.
		int32 ResultNodeCount = 0;
		for (UEdGraphNode* Candidate : Graph->Nodes)
		{
			if (Cast<UK2Node_FunctionResult>(Candidate))
			{
				++ResultNodeCount;
				ImplementationResult = Candidate;
			}
		}
		if (ResultNodeCount != 1)
		{
			ImplementationResult = nullptr;
		}
		if (ImplementationResult && ImplementationResult->NodeGuid.IsValid())
		{
			Journal.Locators.ResultNodeGuid = ImplementationResult->NodeGuid;
			Journal.Locators.bHasResultNode = true;
		}
		// Reserved locator `parent_call`: the single parent-call node the engine inserts for a BlueprintCallable override.
		int32 ParentCallNodeCount = 0;
		for (UEdGraphNode* Candidate : Graph->Nodes)
		{
			if (Cast<UK2Node_CallParentFunction>(Candidate))
			{
				++ParentCallNodeCount;
				ImplementationParentCall = Candidate;
			}
		}
		// An event implementation lives in a shared ubergraph page: a parent call there may belong to another event.
		if (ParentCallNodeCount != 1 || !Cast<UK2Node_FunctionEntry>(ImplementationEntry))
		{
			ImplementationParentCall = nullptr;
		}
		if (ImplementationParentCall && ImplementationParentCall->NodeGuid.IsValid())
		{
			Journal.Locators.ParentCallNodeGuid = ImplementationParentCall->NodeGuid;
			Journal.Locators.bHasParentCallNode = true;
		}
	}

	if (Journal.AddedGraphs.Num() > 0 && ShouldInjectApplyFault(TEXT("implementation_graph")))
	{
		return Fail(TEXT("Test fault injected after implementation graph creation"));
	}

	// `layout.make_room` shifts are part of the approved intent: replay them before the first new
	// node is placed, and journal the pre-request position so recovery restores it.
	const TArray<TSharedPtr<FJsonValue>>* LayoutShiftValues = nullptr;
	if (Prepared.NormalizedRequest->TryGetArrayField(TEXT("layout_shifts"), LayoutShiftValues) && LayoutShiftValues)
	{
		for (const TSharedPtr<FJsonValue>& Value : *LayoutShiftValues)
		{
			const TSharedPtr<FJsonObject> ShiftJson = Value.IsValid() ? Value->AsObject() : nullptr;
			const TSharedPtr<FJsonObject>* FromPtr = nullptr;
			const TSharedPtr<FJsonObject>* ToPtr = nullptr;
			FString NodeGuidText;
			FGuid NodeGuid;
			if (!ShiftJson.IsValid()
				|| !ShiftJson->TryGetStringField(TEXT("node_guid"), NodeGuidText) || !FGuid::Parse(NodeGuidText, NodeGuid)
				|| !ShiftJson->TryGetObjectField(TEXT("from"), FromPtr) || !FromPtr || !FromPtr->IsValid()
				|| !ShiftJson->TryGetObjectField(TEXT("to"), ToPtr) || !ToPtr || !ToPtr->IsValid())
			{
				return Fail(TEXT("Prepared layout shift is invalid"));
			}
			UEdGraphNode* ShiftNode = nullptr;
			FindNodeByGuid(Blueprint, NodeGuid, ShiftNode);
			if (!ShiftNode || ShiftNode->GetGraph() != Graph)
			{
				return Fail(TEXT("a prepared layout shift target no longer resolves in the target graph"));
			}
			const int32 FromX = (*FromPtr)->GetIntegerField(TEXT("x"));
			const int32 FromY = (*FromPtr)->GetIntegerField(TEXT("y"));
			const int32 ToX = (*ToPtr)->GetIntegerField(TEXT("x"));
			const int32 ToY = (*ToPtr)->GetIntegerField(TEXT("y"));
			if (ShiftNode->NodePosX != FromX || ShiftNode->NodePosY != FromY)
			{
				return Fail(TEXT("a prepared layout shift no longer matches the live node position"));
			}
			Journal.JournalPosition(ShiftNode);
			Graph->Modify();
			ShiftNode->Modify();
			ShiftNode->NodePosX = ToX;
			ShiftNode->NodePosY = ToY;
		}
	}

	const TArray<TSharedPtr<FJsonValue>>* RemoveNodeValues = nullptr;
	if (Prepared.NormalizedRequest->TryGetArrayField(TEXT("remove_nodes"), RemoveNodeValues) && RemoveNodeValues)
	{
		TArray<UEdGraphNode*> RemovedNodes;
		for (const TSharedPtr<FJsonValue>& Value : *RemoveNodeValues)
		{
			FGuid Guid;
			FString GuidText;
			if (!Value.IsValid() || !Value->TryGetString(GuidText) || !FGuid::Parse(GuidText, Guid))
			{
				return Fail(TEXT("Prepared removal GUID is invalid"));
			}
			UEdGraphNode* Found = nullptr;
			for (UEdGraphNode* Candidate : Graph->Nodes)
			{
				if (Candidate && Candidate->NodeGuid == Guid)
				{
					Found = Candidate;
					break;
				}
			}
			if (!Found)
			{
				return Fail(TEXT("a planned removal node no longer resolves in the target graph"));
			}
			RemovedNodes.Add(Found);
		}
		for (UEdGraphNode* Node : RemovedNodes)
		{
			Journal.CapturePreRemovalState(Node);
		}
		for (UEdGraphNode* Node : RemovedNodes)
		{
			JournalRemovalLinkOrders(Node, Journal);
		}
		for (UEdGraphNode* Node : RemovedNodes)
		{
			const FGuid RemovedGuid = Node->NodeGuid;
			JournalNodeRemoved(Node, Journal);
			Graph->Modify();
			FBlueprintEditorUtils::RemoveNode(Blueprint, Node, /*bDontRecompile=*/true);
			UEdGraphNode* StillPresent = nullptr;
			FindNodeByGuid(Blueprint, RemovedGuid, StillPresent);
			if (StillPresent)
			{
				return Fail(TEXT("a planned removal node could not be removed from the target graph"));
			}
		}
		if (ShouldInjectApplyFault(TEXT("text_removal")))
		{
			return Fail(TEXT("Test fault injected after authoring node removal"));
		}
	}

	TMap<FString, UEdGraphNode*> NodesById;
	for (UEdGraphNode* Existing : Graph->Nodes)
	{
		if (Existing) NodesById.Add(Existing->NodeGuid.ToString(), Existing);
	}
	const TArray<TSharedPtr<FJsonValue>>& Nodes = Prepared.NormalizedRequest->GetArrayField(TEXT("nodes"));
	if (ImplementationEntry) NodesById.Add(TEXT("entry"), ImplementationEntry);
	if (ImplementationResult) NodesById.Add(TEXT("result"), ImplementationResult);
	if (ImplementationParentCall) NodesById.Add(TEXT("parent_call"), ImplementationParentCall);

	Graph->Modify();
	int32 CreatedByPatchNodes = 0;
	for (const TSharedPtr<FJsonValue>& Value : Nodes)
	{
		const TSharedPtr<FJsonObject> NodeJson = Value->AsObject();
		if (!NodeJson.IsValid()) return Fail(TEXT("Prepared node is invalid"));
		const FString ClientId = NodeJson->GetStringField(TEXT("client_id"));
		const FString NodeClassName = NodeJson->GetStringField(TEXT("node_class"));
		FName Family;
		UClass* NodeClass = nullptr;
		if (!FCortexGraphNodeContract::ResolveFamily(NodeClassName, Family, NodeClass) || !NodeClass)
		{
			return Fail(TEXT("Prepared node class no longer resolves"));
		}
		const FGuid* DerivedGuid = Prepared.NodeGuidByClientId.Find(ClientId);
		if (!DerivedGuid || !DerivedGuid->IsValid())
		{
			return Fail(TEXT("Prepared node has no deterministic identity"));
		}
		const TSharedPtr<FJsonObject>* ClassParamsPtr = nullptr;
		TSharedPtr<FJsonObject> ClassParams;
		if (NodeJson->TryGetObjectField(TEXT("params"), ClassParamsPtr) && ClassParamsPtr && ClassParamsPtr->IsValid())
		{
			ClassParams = *ClassParamsPtr;
		}
		UEdGraphNode* Node = NewObject<UEdGraphNode>(Graph, FCortexGraphNodeContract::ResolveConstructionClass(NodeClass, ClassParams), NAME_None, RF_Transactional);
		Node->NodeGuid = *DerivedGuid;
		const TSharedPtr<FJsonObject>* ParamsPtr = nullptr;
		FString ApplyError;
		if (NodeJson->TryGetObjectField(TEXT("params"), ParamsPtr) && ParamsPtr && ParamsPtr->IsValid()
			&& !FCortexGraphNodeContract::ApplyNodeConstructionParams(Graph, Node, Blueprint, *ParamsPtr, ApplyError))
		{
			return Fail(ApplyError);
		}
		FCortexGraphNodeOps::PlaceNewAnimNode(Node);
		if (Node->Pins.Num() == 0)
		{
			Node->AllocateDefaultPins();
		}
		Graph->AddNode(Node, true, false);
		Journal.AddedNodeGuids.Add(Node->NodeGuid);
		if (UK2Node_Composite* CompositeNode = Cast<UK2Node_Composite>(Node))
		{
			CompositeNode->PostPlacedNewNode();
			if (CompositeNode->Pins.Num() == 0)
			{
				CompositeNode->AllocateDefaultPins();
			}
		}
		else if (UK2Node_FunctionResult* ResultNode = Cast<UK2Node_FunctionResult>(Node))
		{
			ResultNode->PostPlacedNewNode();
		}
		const TSharedPtr<FJsonObject>* PositionPtr = nullptr;
		if ((!NodeJson->TryGetObjectField(TEXT("position"), PositionPtr) || !PositionPtr || !PositionPtr->IsValid())
			&& (!NodeJson->TryGetObjectField(TEXT("resolved_position"), PositionPtr) || !PositionPtr || !PositionPtr->IsValid()))
		{
			PositionPtr = nullptr;
		}
		if (PositionPtr && PositionPtr->IsValid())
		{
			Node->NodePosX = (*PositionPtr)->GetIntegerField(TEXT("x"));
			Node->NodePosY = (*PositionPtr)->GetIntegerField(TEXT("y"));
			if (ShouldInjectApplyFault(TEXT("layout")))
			{
				return Fail(TEXT("Test fault injected after layout mutation"));
			}
		}
		++CreatedByPatchNodes;
		if (CreatedByPatchNodes == 2
			&& (ShouldInjectApplyFault(TEXT("second_node")) || ShouldInjectApplyFault(TEXT("verification_failure"))))
		{
			return Fail(TEXT("Test fault injected after second node"));
		}
		NodesById.Add(ClientId, Node);
		Journal.Locators.NodeGuidByClientId.Add(ClientId, Node->NodeGuid);
		const TSharedPtr<FJsonObject>* DefaultsPtr = nullptr;
		if (NodeJson->TryGetObjectField(TEXT("defaults"), DefaultsPtr) && DefaultsPtr && DefaultsPtr->IsValid())
		{
			for (const auto& Pair : (*DefaultsPtr)->Values)
			{
				UEdGraphPin* Pin = Node->FindPin(FName(*CortexEngineCompat::JsonKeyToString(Pair.Key)));
				const TSharedPtr<FJsonObject> Literal = Pair.Value->AsObject();
				if (!Pin || !Literal.IsValid()) return Fail(TEXT("Prepared node default no longer resolves"));
				FCortexCommandResult DefaultError;
				JournalNodeState(Node, Journal);
				JournalPinDefault(Pin, Journal);
				if (!FCortexGraphPinDefaults::ApplyDefault(Pin, Literal, DefaultError)) return Fail(DefaultError.ErrorMessage);
				if (ShouldInjectApplyFault(TEXT("first_default")))
				{
					return Fail(TEXT("Test fault injected after first default"));
				}
			}
		}
	}

	// Links to remove run before pin updates and connections. Each touched node's pin identity is journaled first,
	// so a failed apply restores the removed link exactly.
	const TArray<TSharedPtr<FJsonValue>>* DisconnectValues = nullptr;
	if (Prepared.NormalizedRequest->TryGetArrayField(TEXT("disconnect"), DisconnectValues) && DisconnectValues)
	{
		for (const TSharedPtr<FJsonValue>& Value : *DisconnectValues)
		{
			const TSharedPtr<FJsonObject> Disconnect = Value->AsObject();
			const TSharedPtr<FJsonObject>* FromPtr = nullptr;
			const TSharedPtr<FJsonObject>* ToPtr = nullptr;
			if (!Disconnect.IsValid() || !Disconnect->TryGetObjectField(TEXT("from"), FromPtr) || !Disconnect->TryGetObjectField(TEXT("to"), ToPtr))
			{
				return Fail(TEXT("Prepared disconnect is invalid"));
			}
			FString FromId;
			FString FromPinName;
			FString ToId;
			FString ToPinName;
			bool bFromEntry = false;
			bool bToEntry = false;
			FCortexCommandResult EndpointError;
			if (!ParseEndpoint(*FromPtr, FromId, FromPinName, bFromEntry, EndpointError, TEXT("disconnect.from"))
				|| !ParseEndpoint(*ToPtr, ToId, ToPinName, bToEntry, EndpointError, TEXT("disconnect.to")))
			{
				return Fail(EndpointError.ErrorMessage);
			}
			UEdGraphNode* SourceNode = NodesById.FindRef(FromId);
			UEdGraphNode* TargetNode = NodesById.FindRef(ToId);
			UEdGraphPin* SourcePin = SourceNode ? SourceNode->FindPin(FName(*FromPinName)) : nullptr;
			UEdGraphPin* TargetPin = TargetNode ? TargetNode->FindPin(FName(*ToPinName)) : nullptr;
			if (!SourcePin || !TargetPin) return Fail(TEXT("Prepared disconnect endpoint no longer resolves"));
			if (!SourcePin->LinkedTo.Contains(TargetPin)) return Fail(TEXT("Prepared disconnect link no longer exists"));
			JournalNodePins(SourceNode, Journal);
			JournalNodePins(TargetNode, Journal);
			JournalNodeState(SourceNode, Journal);
			JournalNodeState(TargetNode, Journal);
			SourcePin->BreakLinkTo(TargetPin);
		}
	}

	const TArray<TSharedPtr<FJsonValue>>& PinUpdates = Prepared.NormalizedRequest->GetArrayField(TEXT("pin_updates"));
	for (const TSharedPtr<FJsonValue>& Value : PinUpdates)
	{
		const TSharedPtr<FJsonObject> Update = Value->AsObject();
		if (!Update.IsValid()) return Fail(TEXT("Prepared pin update is invalid"));
		FGuid NodeGuid;
		FString PinName;
		if (!FGuid::Parse(Update->GetStringField(TEXT("node_guid")), NodeGuid)
			|| !Update->TryGetStringField(TEXT("pin"), PinName))
		{
			return Fail(TEXT("Prepared pin update no longer identifies a pin"));
		}
		UEdGraphNode* Node = NodesById.FindRef(NodeGuid.ToString());
		UEdGraphPin* Pin = Node ? Node->FindPin(FName(*PinName)) : nullptr;
		const TSharedPtr<FJsonObject>* LiteralPtr = nullptr;
		if (!Pin || !Update->TryGetObjectField(Update->HasField(TEXT("default")) ? TEXT("default") : TEXT("value"), LiteralPtr)
			|| !LiteralPtr || !LiteralPtr->IsValid())
		{
			return Fail(TEXT("Prepared pin update no longer resolves"));
		}
		FCortexCommandResult DefaultError;
		JournalNodeState(Node, Journal);
		JournalPinDefault(Pin, Journal);
		if (!FCortexGraphPinDefaults::ApplyDefault(Pin, *LiteralPtr, DefaultError)) return Fail(DefaultError.ErrorMessage);
	}

	const TArray<TSharedPtr<FJsonValue>>& Connections = Prepared.NormalizedRequest->GetArrayField(TEXT("connections"));
	for (const TSharedPtr<FJsonValue>& Value : Connections)
	{
		const TSharedPtr<FJsonObject> Connection = Value->AsObject();
		const TSharedPtr<FJsonObject>* FromPtr = nullptr;
		const TSharedPtr<FJsonObject>* ToPtr = nullptr;
		if (!Connection.IsValid() || !Connection->TryGetObjectField(TEXT("from"), FromPtr) || !Connection->TryGetObjectField(TEXT("to"), ToPtr))
		{
			return Fail(TEXT("Prepared connection is invalid"));
		}
		FString FromId;
		FString FromPinName;
		FString ToId;
		FString ToPinName;
		bool bFromEntry = false;
		bool bToEntry = false;
		FCortexCommandResult EndpointError;
		if (!ParseEndpoint(*FromPtr, FromId, FromPinName, bFromEntry, EndpointError, TEXT("connection.from"))
			|| !ParseEndpoint(*ToPtr, ToId, ToPinName, bToEntry, EndpointError, TEXT("connection.to")))
		{
			return Fail(EndpointError.ErrorMessage);
		}
		UEdGraphNode* SourceNode = NodesById.FindRef(FromId);
		UEdGraphNode* TargetNode = NodesById.FindRef(ToId);
		UEdGraphPin* SourcePin = SourceNode ? SourceNode->FindPin(FName(*FromPinName)) : nullptr;
		UEdGraphPin* TargetPin = TargetNode ? TargetNode->FindPin(FName(*ToPinName)) : nullptr;
		if (!SourcePin || !TargetPin) return Fail(TEXT("Prepared connection endpoint no longer resolves"));
		// Capture touched node state before connecting: the engine derives a disabled event's
		// display state from its links and clears it as soon as the first link exists.
		JournalNodeState(SourceNode, Journal);
		JournalNodeState(TargetNode, Journal);
		const UEdGraphSchema* Schema = Graph->GetSchema();
		if (!Schema || Schema->CanCreateConnection(SourcePin, TargetPin).Response != CONNECT_RESPONSE_MAKE
			|| !Schema->TryCreateConnection(SourcePin, TargetPin))
		{
			return Fail(TEXT("Prepared connection is no longer directly safe"));
		}
		Journal.Links.Add({ SourceNode->NodeGuid, SourcePin->PinName, TargetNode->NodeGuid, TargetPin->PinName });
		if (ShouldInjectApplyFault(TEXT("first_link")))
		{
			return Fail(TEXT("Test fault injected after first link"));
		}
	}
	if (RemoveNodeValues && RemoveNodeValues->Num() > 0)
	{
		if (!ReapplyPreRemovalState(Blueprint, Journal, /*bRefuseUnlinkedProducer=*/true))
		{
			return Fail(TEXT("the removal would leave a create-delegate node without a resolvable delegate link"));
		}
	}
	return true;
}

/**
 * Post-save persistence verification of the committed target package, without reloading the asset:
 * the package's on-disk filename must resolve to an existing file and the package must be clean
 * again. The failing check is named so the caller never has to guess which boundary failed.
 */
bool VerifySavedTargetPackage(UPackage* Package, const FString& Filename, FName& OutFailedCheck)
{
	OutFailedCheck = NAME_None;
	if (Filename.IsEmpty() || !IFileManager::Get().FileExists(*Filename))
	{
		OutFailedCheck = TEXT("asset_file");
		return false;
	}
	if (ShouldInjectPostSaveFault(TEXT("asset_file")))
	{
		OutFailedCheck = TEXT("asset_file");
		return false;
	}
	if (Package->IsDirty())
	{
		OutFailedCheck = TEXT("clean_package");
		return false;
	}
	if (ShouldInjectPostSaveFault(TEXT("clean_package")))
	{
		OutFailedCheck = TEXT("clean_package");
		return false;
	}
	return true;
}

/**
 * Commits the verified in-memory result of a coordinated patch to disk: exactly one save of the
 * target package and then post-save persistence verification. The asset is never reloaded and a
 * committed file is never rolled back; a failure reports the persistence phases honestly instead.
 */
bool SaveVerifiedTargetPackage(
	UBlueprint* Blueprint,
	FCortexGraphPatchOutcome& OutOutcome,
	FCortexCommandResult& OutError)
{
	UPackage* const Package = Blueprint->GetOutermost();
	const FString Filename = FPackageName::LongPackageNameToFilename(
		Package->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	const bool bSaveReported = !ShouldInjectSaveFault()
		&& UPackage::SavePackage(Package, Blueprint, *Filename, SaveArgs);
	if (!bSaveReported)
	{
		// The disk commit did not happen: keep the verified in-memory result, keep the package dirty
		// and never claim that Undo reverted the file.
		OutOutcome.SaveStatus = TEXT("failed");
		OutOutcome.PostSaveStatus = TEXT("not_requested");
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, FString::Printf(
			TEXT("Graph patch applied and verified in memory, but saving '%s' failed; the verified in-memory result is preserved, the package stays dirty and nothing was rolled back"),
			*Package->GetName()));
		return false;
	}
	OutOutcome.SaveStatus = TEXT("saved");
	OutOutcome.bSaved = true;

	FName FailedCheck = NAME_None;
	if (!VerifySavedTargetPackage(Package, Filename, FailedCheck))
	{
		// The disk commit happened but post-save persistence verification failed.  The save result
		// stays honest, nothing is rolled back, and the asset is blocked so that further authoring
		// is refused until the asset is reopened and reconciled — the memory and disk states are
		// diverged in an unknown way and a subsequent patch must not build on that assumption.
		OutOutcome.PostSaveStatus = TEXT("failed");
		OutOutcome.bBlocked = true;
		const FString Message = FString::Printf(
			TEXT("Post-save verification of '%s' failed after the file was committed; the in-memory result was not rolled back and the saved asset was not reloaded. Further mutation is blocked for this Editor process; restart the Editor, reopen the saved asset and reconcile its disk state before further authoring"),
			*FailedCheck.ToString());
		OutOutcome.Diagnostics.Add(Message);
		FCortexAssetMutationGuard::Block(Blueprint, TEXT("Graph patch post-save verification failed"));
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::VerificationFailed, Message);
		return false;
	}
	OutOutcome.PostSaveStatus = TEXT("verified");
	return true;
}
}

bool FCortexGraphPatchOps::ComparePlannedNodeSymbol(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& NodeJson,
	UEdGraphNode* Live,
	FName Family,
	FString& OutExpected,
	FString& OutActual,
	FString& OutFailure)
{
	return CompareNodeSymbol(Blueprint, NodeJson, Live, Family, OutExpected, OutActual, OutFailure);
}

/** Bounded compiler diagnostics: the total entry count and each entry length respect the bound. */
void FCortexGraphPatchOps::CollectCompilerDiagnostics(const FCompilerResultsLog& Log, TArray<FString>& OutDiagnostics)
{
	static const FString OmissionMarker = TEXT("additional compiler diagnostics omitted");
	static const FString Elision = TEXT("...");
	for (const TSharedRef<FTokenizedMessage>& Message : Log.Messages)
	{
		const EMessageSeverity::Type Severity = Message->GetSeverity();
		if (Severity != EMessageSeverity::Error && Severity != EMessageSeverity::Warning) continue;
		if (OutDiagnostics.Num() >= 16 - 1)
		{
			// Keep the total at or below 16 entries by reserving the final slot for the marker.
			if (!OutDiagnostics.Contains(OmissionMarker))
			{
				OutDiagnostics.Add(OmissionMarker);
			}
			break;
		}
		FString Diagnostic = Message->ToText().ToString();
		if (Diagnostic.Len() + Elision.Len() > 512)
		{
			Diagnostic = Diagnostic.Left(512 - Elision.Len()) + Elision;
		}
		OutDiagnostics.Add(MoveTemp(Diagnostic));
	}
}

/**
 * Enforces one shared final diagnostics bound over a whole outcome: at most 16 entries, a single
 * omission marker inside that bound, and at most 512 characters per entry including the suffix.
 * Returns true if any diagnostic was truncated or omitted.
 */
bool FCortexGraphPatchOps::TrimDiagnostics(TArray<FString>& InOutDiagnostics)
{
	static const FString OmissionMarker = TEXT("additional compiler diagnostics omitted");
	static const FString Elision = TEXT("...");
	bool bModified = false;
	for (FString& Diagnostic : InOutDiagnostics)
	{
		if (Diagnostic.Len() + Elision.Len() > 512)
		{
			Diagnostic = Diagnostic.Left(512 - Elision.Len()) + Elision;
			bModified = true;
		}
	}
	// Any pre-existing marker means the set is already truncated: it must survive the trim even
	// when the aggregate then fits, otherwise a truncated set is reported as complete.
	bool bTruncated = InOutDiagnostics.Remove(OmissionMarker) > 0;
	if (bTruncated)
	{
		bModified = true;
	}
	if (InOutDiagnostics.Num() > 16 - 1)
	{
		InOutDiagnostics.SetNum(16 - 1);
		bTruncated = true;
		bModified = true;
	}
	if (bTruncated)
	{
		InOutDiagnostics.Add(OmissionMarker);
	}
	return bModified;
}

bool FCortexGraphPatchOps::ValidateEligibility(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& Params,
	FCortexCommandResult& OutError)
{
	OutError = FCortexCommandResult();
	if (!Blueprint)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, TEXT("Blueprint is null"));
		return false;
	}
	if (Blueprint->ParentClass == nullptr || Blueprint->GeneratedClass == nullptr || Blueprint->Status == BS_BeingCreated)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			TEXT("Blueprint class context is unready: missing ParentClass or GeneratedClass"));
		return false;
	}
	if (GEditor && (GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress()))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			TEXT("Typed graph patches cannot be applied while a play or simulate session is active"));
		return false;
	}

	const TSharedPtr<FJsonObject>* Migration = nullptr;
	FString Op;
	const bool bMigrationOp =
		Params.IsValid()
		&& Params->TryGetObjectField(TEXT("migration"), Migration)
		&& Migration && Migration->IsValid()
		&& (*Migration)->TryGetStringField(TEXT("op"), Op);
	// The repair operations exist to clear a compiler-invalid state, so they are the only
	// migrations a BS_Error asset accepts. prune_island is admitted because stale non-entry islands
	// left by a reparent can be the remaining compiler errors; its entry-retention contract is unchanged.
	// Everything else still refuses to touch a broken asset.
	const bool bRepairOp = bMigrationOp
		&& (Op == TEXT("retire_entries") || Op == TEXT("replace_call_output") || Op == TEXT("prune_island"));

	if (Blueprint->Status == BS_Error && !bRepairOp)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("Blueprint has pre-existing compiler errors; only retire_entries, replace_call_output and prune_island may repair this state through graph.apply_patch"));
		return false;
	}
	return true;
}

bool FCortexGraphPatchOps::Apply(
	UBlueprint* Blueprint,
	const FCortexGraphPreparedPatch& Prepared,
	FCortexCommandResult& OutError)
{
	FGraphPatchJournal Journal;
	return ApplyPrepared(Blueprint, Prepared, Journal, nullptr, OutError);
}

bool FCortexGraphPatchOps::Execute(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& Params,
	FCortexGraphPatchOutcome& OutOutcome,
	FCortexCommandResult& OutError)
{
	return Execute(Blueprint, Params, FCortexGraphPatchInternalOptions(), OutOutcome, OutError);
}

bool FCortexGraphPatchOps::Execute(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& Params,
	const FCortexGraphPatchInternalOptions& Options,
	FCortexGraphPatchOutcome& OutOutcome,
	FCortexCommandResult& OutError)
{
	OutOutcome = FCortexGraphPatchOutcome();
	OutError = FCortexCommandResult();
	if (!Blueprint)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, TEXT("Blueprint is null"));
		return false;
	}

	// Every terminal path reports the live before/after state of the asset, so a caller that never
	// learned the outcome can still reconcile by inspection, even after a refusal or a rollback.
	OutOutcome.FingerprintBefore = FCortexGraphPatchState::ComputeFingerprint(Blueprint);
	OutOutcome.bDirtyBefore = Blueprint->GetOutermost()->IsDirty();
	auto CaptureAfterState = [&]()
	{
		OutOutcome.FingerprintAfter = FCortexGraphPatchState::ComputeFingerprint(Blueprint);
		OutOutcome.bDirtyAfter = Blueprint->GetOutermost()->IsDirty();
	};
	auto Refuse = [&]() -> bool
	{
		CaptureAfterState();
		return false;
	};

	if (!ValidateEligibility(Blueprint, Params, OutError)) return Refuse();

	FCortexGraphPreparedPatch Prepared;
	if (!Preflight(Blueprint, Params, Options, Prepared, OutError))
	{
		// Validation errors never mutate, never compile and never save.
		return Refuse();
	}
	OutOutcome.PatchId = Prepared.PatchId;
	OutOutcome.TransferInventory = FCortexGraphMigrationOps::MakeTransferInventory(Prepared.TransferPlan);
	OutOutcome.PruneInventory = FCortexGraphMigrationOps::MakePruneInventory(Prepared.PrunePlan);
	OutOutcome.RetirementInventory = FCortexGraphMigrationOps::MakeRetirementInventory(Prepared.RetirementPlan);
	OutOutcome.RewireInventory = FCortexGraphMigrationOps::MakeCallOutputInventory(Prepared.RewirePlan);
	OutOutcome.InterfaceInventory = FCortexGraphInterfaceMigration::MakeInventory(Prepared.InterfacePlan);
	OutOutcome.RetargetInventory = FCortexGraphRetargetOps::MakeInventory(Prepared.RetargetPlan);
	OutOutcome.bChanged = Prepared.bChanged;
	OutOutcome.ReusedClientIds = Prepared.ReusedClientIds;
	OutOutcome.NodePositions = Prepared.PlannedPositions;
	OutOutcome.LayoutInventory = Prepared.LayoutInventory;
	OutOutcome.Diagnostics.Append(Prepared.PlannedDiagnostics);
	FCortexGraphPatchOps::TrimDiagnostics(OutOutcome.Diagnostics);
	OutOutcome.bReplayedWithAbsentSource = Prepared.bReplayedWithAbsentSource;
	if (Prepared.bReplayedWithAbsentSource)
	{
		OutOutcome.Diagnostics.Add(TEXT(
			"replay accepted with an absent source locator: the migration apply already consumed the stale entry this request names"));
	}
	OutOutcome.FingerprintBefore = Prepared.FingerprintBefore;
	if (Options.bPreviewCompile)
	{
		// Preview compile intentionally executes an apply request and rolls it back even on compile
		// failure; it is never a persistence request.
		Prepared.bDryRun = false;
		Prepared.bSave = false;
	}
	if (Prepared.bDryRun)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			TEXT("Execute requires an apply request (dry_run=false)"));
		return Refuse();
	}
	FString BlockReason;
	if (FCortexAssetMutationGuard::IsBlocked(Blueprint, BlockReason))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Asset is blocked after failed recovery: %s"), *BlockReason));
		return Refuse();
	}

	if (!Prepared.bChanged)
	{
		// An idempotent replay or an allow_noop request never mutates, never opens a transaction,
		// never compiles and never saves; it still reports the durable identities it reconciled by.
		OutOutcome.ApplyStatus = TEXT("unchanged");
		OutOutcome.Locators = MakePreparedLocators(Prepared);
		CaptureAfterState();
		return true;
	}

	FGraphPatchJournal Journal;
	if (!ApplyPrepared(Blueprint, Prepared, Journal, &OutOutcome, OutError))
	{
		// A failed apply still reports the durable identities it reached: a blocked or partially
		// applied asset must stay inspectable instead of returning empty residual identities.
		OutOutcome.Locators = Journal.Locators;
		return Refuse();
	}
	OutOutcome.ApplyStatus = TEXT("applied");
	OutOutcome.Locators = Journal.Locators;
	FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);

	if (Prepared.bCompile)
	{
		Journal.bCompileAttempted = true;
		OutOutcome.TargetCompileCount = 1;
		TArray<FString> Diagnostics;
		const bool bCompiled = CompileTargetBlueprint(Blueprint, TEXT("target_compile"), Diagnostics);
		OutOutcome.Diagnostics.Append(Diagnostics);
		if (!bCompiled)
		{
			OutOutcome.CompileStatus = TEXT("failed");
			if (Options.bPreviewCompile)
			{
				if (!RollbackGraphPatch(Blueprint, Prepared, Journal, &OutOutcome, OutError, false))
				{
					return Refuse();
				}
				FCortexGraphPatchOps::TrimDiagnostics(OutOutcome.Diagnostics);
				CaptureAfterState();
				return true;
			}
			// HandleApplyFailure always reports the failure: it completes the recovery attempt itself.
			HandleApplyFailure(Blueprint, Prepared, Journal, &OutOutcome, OutError,
				FString::Printf(TEXT("Graph patch compilation failed: %s"), *FString::Join(Diagnostics, TEXT("; "))),
				CortexErrorCodes::CompileFailed, false);
			return Refuse();
		}
		OutOutcome.CompileStatus = TEXT("compiled");
	}

	FString ReadbackFailure;
	MutateNativeStateBeforeReadback(Blueprint);
	if (!VerifyAppliedState(Blueprint, Prepared, Journal, OutOutcome.CompileStatus == TEXT("compiled"), ReadbackFailure))
	{
		OutOutcome.ReadbackStatus = TEXT("mismatched");
		// HandleApplyFailure always reports the failure: it completes the recovery attempt itself.
		HandleApplyFailure(Blueprint, Prepared, Journal, &OutOutcome, OutError, ReadbackFailure,
			CortexErrorCodes::VerificationFailed, false);
		return Refuse();
	}
	OutOutcome.ReadbackStatus = TEXT("matched");
	if (Prepared.NodeGuidByClientId.Num() > 0)
	{
		OutOutcome.NodePositions.Reset();
		for (const auto& Pair : Prepared.NodeGuidByClientId)
		{
			UEdGraphNode* Live = nullptr;
			FindNodeByGuid(Blueprint, Pair.Value, Live);
			if (Live)
			{
				OutOutcome.NodePositions.Add(Pair.Key, FIntPoint(Live->NodePosX, Live->NodePosY));
			}
		}
	}

	if (Options.AdditionalReadback)
	{
		FString AdditionalFailure;
		if (!Options.AdditionalReadback(Blueprint, Journal.Locators, AdditionalFailure))
		{
			const FString Message = AdditionalFailure.IsEmpty()
				? FString(TEXT("Graph text round-trip verification failed"))
				: AdditionalFailure;
			TArray<FString> FailureLines;
			Message.ParseIntoArrayLines(FailureLines, /*InCullEmpty=*/true);
			for (const FString& Line : FailureLines)
			{
				OutOutcome.Diagnostics.Add(Line);
			}
			FCortexGraphPatchOps::TrimDiagnostics(OutOutcome.Diagnostics);
			HandleApplyFailure(Blueprint, Prepared, Journal, &OutOutcome, OutError, Message,
				CortexErrorCodes::VerificationFailed, false);
			return Refuse();
		}
	}

	if (Options.bPreviewCompile)
	{
		if (!RollbackGraphPatch(Blueprint, Prepared, Journal, &OutOutcome, OutError, false))
		{
			return Refuse();
		}
		FCortexGraphPatchOps::TrimDiagnostics(OutOutcome.Diagnostics);
		CaptureAfterState();
		return true;
	}

	// A class-specific retirement leaves a compiled artefact behind: the removed component-bound
	// event and the removed custom event were registered in the generated class by the previous
	// compile, and only the next successful compile rebuilds those bindings from the surviving nodes.
	// A staged apply therefore says so instead of reporting a runtime-safe result it cannot prove,
	// and it can never be persisted because save=true already requires compile=true.
	bool bRetirementRequiresCompile = false;
	if (OutOutcome.RetirementInventory.IsValid())
	{
		OutOutcome.RetirementInventory->TryGetBoolField(TEXT("requires_compile"), bRetirementRequiresCompile);
	}
	if (bRetirementRequiresCompile && !Prepared.bCompile)
	{
		OutOutcome.Diagnostics.Add(TEXT(
			"staged class-specific retirement: the node removal and the retained graph are verified, but the stale generated class still carries the retired component delegate binding and generated function until a successful compile; compile=true is required before this result is runtime-safe"));
	}

	// Only a verified in-memory result is ever persisted, and only when the request asked for it.
	if (Prepared.bSave && !SaveVerifiedTargetPackage(Blueprint, OutOutcome, OutError))
	{
		FCortexGraphPatchOps::TrimDiagnostics(OutOutcome.Diagnostics);
		return Refuse();
	}
	FCortexGraphPatchOps::TrimDiagnostics(OutOutcome.Diagnostics);
	CaptureAfterState();
	return true;
}


#if WITH_AUTOMATION_TESTS
void FCortexGraphPatchOps::SetApplyFaultPointForTesting(const FName Point)
{
	ApplyFaultPointForTesting = Point;
}

void FCortexGraphPatchOps::ClearApplyFaultPointForTesting()
{
	ApplyFaultPointForTesting = NAME_None;
}

void FCortexGraphPatchOps::SetReadbackFaultForTesting(const FName Field)
{
	ReadbackFaultForTesting = Field;
}

void FCortexGraphPatchOps::SetPreReadbackMutatorForTesting(TFunction<void(UBlueprint*)> Mutator)
{
	PreReadbackMutatorForTesting = MoveTemp(Mutator);
}

void FCortexGraphPatchOps::ClearPreReadbackMutatorForTesting()
{
	PreReadbackMutatorForTesting = nullptr;
}

void FCortexGraphPatchOps::SetOperationObserverForTesting(TFunction<void(FName, UBlueprint*)> Observer)
{
	OperationObserverForTesting = MoveTemp(Observer);
}

void FCortexGraphPatchOps::ClearOperationObserverForTesting()
{
	OperationObserverForTesting = nullptr;
}

void FCortexGraphPatchOps::SetSaveFaultForTesting(const bool bFail)
{
	bSaveFaultForTesting = bFail;
}

void FCortexGraphPatchOps::SetPostSaveVerificationFaultForTesting(const FName Check)
{
	PostSaveVerificationFaultForTesting = Check;
}
#endif

FGuid FCortexGraphPatchOps::DeriveNodeGuid(const FString& PatchId, const FString& ClientId)
{
	return DerivePlannedNodeGuid(PatchId, ClientId);
}

FString FCortexGraphPatchOps::CanonicalJson(const TSharedPtr<FJsonObject>& Object)
{
	return CanonicalObject(Object);
}
