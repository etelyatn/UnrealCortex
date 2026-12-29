#include "Operations/CortexSTNodePropertyOps.h"

#include "CortexAssetMutationGuard.h"
#include "CortexCommandRouter.h"
#include "CortexSTAssetOps.h"
#include "CortexSTCompat.h"
#include "CortexSTNodeLocator.h"
#include "CortexSTTypes.h"
#include "CortexSTValidationOps.h"
#include "CortexSerializer.h"
#include "CortexStateTreeModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"
#include "StateTree.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeState.h"
#include "StateTreeNodeBase.h"
#include "StructUtils/InstancedStruct.h"
#include "StructUtils/PropertyBag.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace
{
constexpr int32 NodePropMaxTypeDepth = 32;
const TCHAR* NodePropInstanceMember = TEXT("Instance");
const TCHAR* NodePropInstanceObjectMember = TEXT("InstanceObject");

TSet<FCortexSTNodePropertyOps::EFaultPoint>& NodePropFaultStorage()
{
	static TSet<FCortexSTNodePropertyOps::EFaultPoint> Points;
	return Points;
}

bool NodePropFault(FCortexSTNodePropertyOps::EFaultPoint Point)
{
	return NodePropFaultStorage().Contains(Point);
}

struct FCortexSTNodePropFailure
{
	FString Path;
	FString Code;
	FString Message;
	FString Reason;
	FString ExpectedType;
	FString ValueError;
};

/** One requested property: the live address, a detached pre-edit snapshot and a detached imported value. */
struct FCortexSTNodePropStaged
{
	FString Path;
	FProperty* Property = nullptr;
	void* LiveValue = nullptr;
	void* OldValue = nullptr;
	void* NewValue = nullptr;
	TArray<FProperty*> Chain;
	UObject* Parent = nullptr;
	FString OldText;
	FString NewText;
	bool bChanged = false;
	TArray<FString> Warnings;

	explicit FCortexSTNodePropStaged(const FProperty* InProperty)
		: Property(const_cast<FProperty*>(InProperty))
	{
		if (Property != nullptr)
		{
			OldValue = FMemory::Malloc(Property->GetSize(), Property->GetMinAlignment());
			Property->InitializeValue(OldValue);
			NewValue = FMemory::Malloc(Property->GetSize(), Property->GetMinAlignment());
			Property->InitializeValue(NewValue);
		}
	}

	FCortexSTNodePropStaged(const FCortexSTNodePropStaged&) = delete;
	FCortexSTNodePropStaged& operator=(const FCortexSTNodePropStaged&) = delete;

	~FCortexSTNodePropStaged()
	{
		if (Property != nullptr)
		{
			if (OldValue != nullptr)
			{
				Property->DestroyValue(OldValue);
				FMemory::Free(OldValue);
			}
			if (NewValue != nullptr)
			{
				Property->DestroyValue(NewValue);
				FMemory::Free(NewValue);
			}
		}
	}
};

TSharedPtr<FJsonObject> MakeNodePropFailureObject(const FCortexSTNodePropFailure& Failure)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetStringField(TEXT("property_path"), Failure.Path);
	Object->SetStringField(TEXT("code"), Failure.Code);
	Object->SetStringField(TEXT("message"), Failure.Message);
	if (!Failure.Reason.IsEmpty())
	{
		Object->SetStringField(TEXT("reason"), Failure.Reason);
	}
	if (!Failure.ExpectedType.IsEmpty())
	{
		Object->SetStringField(TEXT("expected_type"), Failure.ExpectedType);
	}
	if (!Failure.ValueError.IsEmpty())
	{
		Object->SetStringField(TEXT("value_error"), Failure.ValueError);
	}
	return Object;
}

TSharedPtr<FJsonObject> MakeNodePropBaseData(
	const FCortexSTAssetContext& Context,
	const FCortexSTNodeLocation& Location,
	const TCHAR* InstanceKind,
	const FString& InstanceType,
	bool bDryRun,
	int32 ChangedCount)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Context.AssetPath);
	Data->SetStringField(TEXT("node_id"), Location.Node->ID.ToString(EGuidFormats::DigitsWithHyphens));
	Data->SetStringField(TEXT("slot"), CortexST::LexNodeSlot(Location.Slot));
	if (Location.OwnerState != nullptr)
	{
		Data->SetStringField(TEXT("state_path"), CortexSTCompat::GetStatePath(Location.OwnerState));
	}
	else
	{
		Data->SetField(TEXT("state_path"), MakeShared<FJsonValueNull>());
	}
	Data->SetStringField(TEXT("name"), Location.Node->GetName().ToString());
	Data->SetStringField(TEXT("instance_kind"), InstanceKind);
	Data->SetStringField(TEXT("instance_type"), InstanceType);
	Data->SetBoolField(TEXT("dry_run"), bDryRun);
	Data->SetNumberField(TEXT("changed_count"), ChangedCount);
	Data->SetObjectField(TEXT("validation"), CortexST::BuildValidationPayload(Context.StateTree));
	Data->SetObjectField(TEXT("fingerprint"), CortexST::MakeFingerprint(Context.StateTree));
	return Data;
}

TSharedPtr<FJsonObject> MakeNodePropRow(const FCortexSTNodePropStaged& Staged)
{
	TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
	Row->SetStringField(TEXT("property_path"), Staged.Path);
	Row->SetStringField(TEXT("type"), Staged.Property->GetCPPType());
	Row->SetField(TEXT("old_value"), FCortexSerializer::PropertyToJson(Staged.Property, Staged.OldValue));
	Row->SetField(TEXT("new_value"), FCortexSerializer::PropertyToJson(Staged.Property, Staged.NewValue));
	Row->SetStringField(TEXT("old_text"), Staged.OldText);
	Row->SetStringField(TEXT("new_text"), Staged.NewText);
	Row->SetBoolField(TEXT("changed"), Staged.bChanged);
	if (Staged.Warnings.Num() > 0)
	{
		TArray<TSharedPtr<FJsonValue>> Warnings;
		Warnings.Reserve(Staged.Warnings.Num());
		for (const FString& Warning : Staged.Warnings)
		{
			Warnings.Add(MakeShared<FJsonValueString>(Warning));
		}
		Row->SetArrayField(TEXT("warnings"), Warnings);
	}
	return Row;
}

void AppendNodePropRows(const TArray<TUniquePtr<FCortexSTNodePropStaged>>& Staged, TSharedPtr<FJsonObject>& Data)
{
	TArray<TSharedPtr<FJsonValue>> Rows;
	Rows.Reserve(Staged.Num());
	for (const TUniquePtr<FCortexSTNodePropStaged>& Entry : Staged)
	{
		Rows.Add(MakeShared<FJsonValueObject>(MakeNodePropRow(*Entry)));
	}
	Data->SetArrayField(TEXT("properties"), Rows);
}

FString NodePropExportText(const FProperty* Property, const void* Value, UObject* Parent)
{
	FString Text;
	Property->ExportText_Direct(Text, Value, nullptr, Parent, PPF_None);
	return Text;
}

/** The first property with this name in the struct or its super structs. */
FProperty* FindNodePropProperty(const UStruct* Struct, const FString& Name)
{
	if (Struct == nullptr)
	{
		return nullptr;
	}
	const FName Wanted(*Name);
	for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
	{
		if (It->GetFName() == Wanted)
		{
			return *It;
		}
	}
	return nullptr;
}

bool IsNodePropSafeValueType(const FProperty* Property, int32 Depth, FString& OutReason)
{
	if (Property == nullptr)
	{
		OutReason = TEXT("no property");
		return false;
	}
	if (Depth > NodePropMaxTypeDepth)
	{
		OutReason = TEXT("maximum type depth exceeded");
		return false;
	}
	if (Property->ArrayDim != 1)
	{
		OutReason = TEXT("static array members are unsupported; set the whole container property");
		return false;
	}
	if (CastField<FBoolProperty>(Property)
		|| CastField<FIntProperty>(Property)
		|| CastField<FInt64Property>(Property)
		|| CastField<FFloatProperty>(Property)
		|| CastField<FDoubleProperty>(Property)
		|| CastField<FByteProperty>(Property)
		|| CastField<FStrProperty>(Property)
		|| CastField<FNameProperty>(Property)
		|| CastField<FTextProperty>(Property)
		|| CastField<FEnumProperty>(Property))
	{
		return true;
	}
	if (CastField<FObjectPropertyBase>(Property))
	{
		OutReason = TEXT("object references are unsupported (import can load, create or retire objects)");
		return false;
	}
	if (CastField<FInterfaceProperty>(Property)
		|| CastField<FDelegateProperty>(Property)
		|| CastField<FMulticastDelegateProperty>(Property)
		|| CastField<FFieldPathProperty>(Property))
	{
		OutReason = FString::Printf(TEXT("%s values are unsupported"), *Property->GetClass()->GetName());
		return false;
	}
	if (CastField<FSetProperty>(Property))
	{
		OutReason = TEXT("set values are not importable");
		return false;
	}
	if (const FArrayProperty* Array = CastField<FArrayProperty>(Property))
	{
		return IsNodePropSafeValueType(Array->Inner, Depth + 1, OutReason);
	}
	if (const FMapProperty* Map = CastField<FMapProperty>(Property))
	{
		if (!IsNodePropSafeValueType(Map->KeyProp, Depth + 1, OutReason))
		{
			return false;
		}
		return IsNodePropSafeValueType(Map->ValueProp, Depth + 1, OutReason);
	}
	if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
	{
		if (StructProperty->Struct == nullptr)
		{
			OutReason = TEXT("struct type is missing");
			return false;
		}
		if (StructProperty->Struct == FInstancedStruct::StaticStruct()
			|| StructProperty->Struct == FInstancedPropertyBag::StaticStruct())
		{
			OutReason = TEXT("instanced struct/property bag values are unsupported");
			return false;
		}
		for (TFieldIterator<FProperty> It(StructProperty->Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			if (!IsNodePropSafeValueType(*It, Depth + 1, OutReason))
			{
				return false;
			}
		}
		return true;
	}
	OutReason = FString::Printf(TEXT("%s values are unsupported"), *Property->GetClass()->GetName());
	return false;
}

FString NodePropNotEditableReason(const FProperty* Property)
{
	if (Property == nullptr)
	{
		return TEXT("no property");
	}
	if (!Property->HasAnyPropertyFlags(CPF_Edit))
	{
		return TEXT("not exposed for editing (no Edit flag)");
	}
	TArray<FString> Reasons;
	if (Property->HasAnyPropertyFlags(CPF_EditConst))
	{
		Reasons.Add(TEXT("EditConst"));
	}
	if (Property->HasAnyPropertyFlags(CPF_Transient))
	{
		Reasons.Add(TEXT("Transient"));
	}
	if (Property->HasAnyPropertyFlags(CPF_Deprecated))
	{
		Reasons.Add(TEXT("Deprecated"));
	}
	if (Property->HasAnyPropertyFlags(CPF_DisableEditOnInstance))
	{
		Reasons.Add(TEXT("DisableEditOnInstance"));
	}
	return FString::Join(Reasons, TEXT(", "));
}

/**
 * Resolves a dot-delimited member path inside one instance container. Only struct members are
 * traversed; object hops, indexed paths and instanced-struct hops are refused.
 */
bool ResolveNodePropPath(
	const UStruct* InstanceType,
	void* InstanceContainer,
	const FString& Path,
	TArray<FProperty*>& OutChain,
	FProperty*& OutProperty,
	void*& OutValue,
	FString& OutCode,
	FString& OutMessage,
	FString& OutReason)
{
	OutProperty = nullptr;
	OutValue = nullptr;
	if (Path.IsEmpty())
	{
		OutCode = CortexErrorCodes::InvalidField;
		OutMessage = TEXT("property path is empty");
		return false;
	}

	TArray<FString> Segments;
	Path.ParseIntoArray(Segments, TEXT("."), false);
	if (Segments.Num() == 0)
	{
		OutCode = CortexErrorCodes::InvalidField;
		OutMessage = TEXT("property path is empty");
		return false;
	}

	const UStruct* CurrentType = InstanceType;
	void* CurrentContainer = InstanceContainer;
	for (int32 Index = 0; Index < Segments.Num(); ++Index)
	{
		const FString& Segment = Segments[Index];
		if (Segment.IsEmpty()
			|| Segment.Contains(TEXT("["))
			|| Segment.Contains(TEXT("]")))
		{
			OutCode = CortexErrorCodes::InvalidField;
			OutMessage = FString::Printf(TEXT("malformed property path segment '%s'"), *Segment);
			return false;
		}
		FProperty* Property = FindNodePropProperty(CurrentType, Segment);
		if (Property == nullptr)
		{
			OutCode = CortexErrorCodes::PropertyNotFound;
			OutMessage = FString::Printf(TEXT("property '%s' was not found on '%s'"),
				*Segment, CurrentType != nullptr ? *CurrentType->GetName() : TEXT("<none>"));
			OutReason = Segment;
			return false;
		}
		OutChain.Add(Property);
		if (Index == Segments.Num() - 1)
		{
			OutProperty = Property;
			OutValue = Property->ContainerPtrToValuePtr<void>(CurrentContainer);
			return true;
		}

		const FStructProperty* StructProperty = CastField<FStructProperty>(Property);
		if (StructProperty == nullptr
			|| StructProperty->Struct == nullptr
			|| StructProperty->Struct == FInstancedStruct::StaticStruct()
			|| StructProperty->Struct == FInstancedPropertyBag::StaticStruct())
		{
			OutCode = CortexErrorCodes::UnsupportedType;
			OutMessage = FString::Printf(TEXT("'%s' is not a traversable struct member"), *Segment);
			OutReason = TEXT("only nested struct members can be traversed");
			return false;
		}
		CurrentContainer = StructProperty->ContainerPtrToValuePtr<void>(CurrentContainer);
		CurrentType = StructProperty->Struct;
	}
	return false;
}

/** Dispatches the engine's node reaction hook exactly as a Details-panel instance-value edit does. */
void DispatchNodePropInstanceEdit(
	FStateTreeEditorNode& Node,
	const TArray<FProperty*>& Chain,
	FProperty* Leaf)
{
#if WITH_EDITOR
	FStateTreeNodeBase* NodeBase = const_cast<FStateTreeNodeBase*>(Node.Node.GetPtr<FStateTreeNodeBase>());
	if (NodeBase == nullptr || Chain.Num() == 0 || Leaf == nullptr)
	{
		return;
	}
	FProperty* InstanceMember = FStateTreeEditorNode::StaticStruct()->FindPropertyByName(
		Node.InstanceObject != nullptr ? NodePropInstanceObjectMember : NodePropInstanceMember);
	if (InstanceMember == nullptr)
	{
		return;
	}

	FEditPropertyChain EditChain;
	EditChain.AddTail(InstanceMember);
	for (FProperty* Property : Chain)
	{
		EditChain.AddTail(Property);
	}
	EditChain.SetActiveMemberPropertyNode(Chain[0]);
	EditChain.SetActivePropertyNode(Leaf);

	FPropertyChangedEvent ChangedEvent(Leaf, EPropertyChangeType::ValueSet);
	ChangedEvent.SetActiveMemberProperty(Chain[0]);
	FPropertyChangedChainEvent ChainEvent(EditChain, ChangedEvent);
	ChainEvent.Property = Leaf;

	const FStateTreeDataView View = Node.InstanceObject != nullptr
		? FStateTreeDataView(Node.InstanceObject.Get())
		: FStateTreeDataView(Node.Instance);
	NodeBase->PostEditInstanceDataChangeChainProperty(ChainEvent, View);
#else
	(void)Node;
	(void)Chain;
	(void)Leaf;
#endif
}

FString JoinNodePropWarnings(const TArray<FString>& Warnings)
{
	return FString::Join(Warnings, TEXT("; "));
}

TSharedPtr<FJsonObject> MakePropertyFailures(const TArray<FCortexSTNodePropFailure>& Failures)
{
	TArray<TSharedPtr<FJsonValue>> Values;
	Values.Reserve(Failures.Num());
	for (const FCortexSTNodePropFailure& Failure : Failures)
	{
		Values.Add(MakeShared<FJsonValueObject>(MakeNodePropFailureObject(Failure)));
	}
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetArrayField(TEXT("failures"), Values);
	return Object;
}

/**
 * Restores the pre-edit values, cancels the transaction, optionally runs one recovery compile and
 * verifies the restored content. A restore that cannot be verified blocks the asset.
 */
FCortexCommandResult RecoverNodeProps(
	const FCortexSTAssetContext& Context,
	const FCortexSTNodeLocation& Location,
	const TArray<TUniquePtr<FCortexSTNodePropStaged>>& Staged,
	TUniquePtr<FScopedTransaction>& Transaction,
	bool bWasDirty,
	bool bTouchedCompile,
	const FString& FailedPhase,
	const FString& FailureCode,
	const FString& FailureMessage,
	TSharedPtr<FJsonObject> FailureData)
{
	bool bRestoreOk = !NodePropFault(FCortexSTNodePropertyOps::EFaultPoint::SkipRestore);
	if (bRestoreOk)
	{
		for (const TUniquePtr<FCortexSTNodePropStaged>& Entry : Staged)
		{
			if (Entry->Property != nullptr && Entry->bChanged)
			{
				Entry->Property->CopyCompleteValue(Entry->LiveValue, Entry->OldValue);
			}
		}
		for (const TUniquePtr<FCortexSTNodePropStaged>& Entry : Staged)
		{
			if (Entry->Property != nullptr && Entry->bChanged)
			{
				DispatchNodePropInstanceEdit(*Location.Node, Entry->Chain, Entry->Property);
			}
		}
	}

	TArray<TSharedPtr<FJsonValue>> Mismatches;
	for (const TUniquePtr<FCortexSTNodePropStaged>& Entry : Staged)
	{
		if (Entry->Property == nullptr || !Entry->bChanged)
		{
			continue;
		}
		const FString RestoredText = NodePropExportText(Entry->Property, Entry->LiveValue, Entry->Parent);
		if (RestoredText != Entry->OldText)
		{
			Mismatches.Add(MakeShared<FJsonValueString>(Entry->Path));
		}
	}
	const bool bContentRestored = bRestoreOk
		&& !NodePropFault(FCortexSTNodePropertyOps::EFaultPoint::AfterRestore)
		&& Mismatches.Num() == 0;

	FString RecoveryCompile = TEXT("not_needed");
	if (bTouchedCompile)
	{
		FStateTreeCompilerLog RecoveryLog;
		const bool bRecovered = CortexSTCompat::CompileStateTree(Context.StateTree, RecoveryLog);
		RecoveryCompile = bRecovered ? TEXT("succeeded") : TEXT("failed");
	}

	if (UPackage* Package = Context.StateTree->GetOutermost())
	{
		Package->SetDirtyFlag(bWasDirty);
	}
	Transaction->Cancel();

	if (!bContentRestored)
	{
		TArray<FString> FailedChecks;
		FailedChecks.Add(TEXT("properties"));
		FCortexAssetMutationGuard::Block(Context.StateTree,
			TEXT("Cortex set_node_properties rollback verification failed"),
			FString(),
			FailedChecks);
	}

	if (FailureData.IsValid())
	{
		FailureData->SetStringField(TEXT("failed_phase"), FailedPhase);
		FailureData->SetStringField(TEXT("rollback_status"),
			bContentRestored ? TEXT("restored") : TEXT("verification_failed"));
		FailureData->SetStringField(TEXT("recovery_compile"), RecoveryCompile);
		FailureData->SetBoolField(TEXT("content_restored"), bContentRestored);
		FailureData->SetBoolField(TEXT("asset_blocked"), !bContentRestored);
		FailureData->SetBoolField(TEXT("applied"), false);
		const TSharedPtr<FJsonObject> RestoredFingerprint = CortexST::MakeFingerprint(Context.StateTree);
		FailureData->SetObjectField(TEXT("fingerprint"), RestoredFingerprint);
		FailureData->SetObjectField(TEXT("validation"), CortexST::BuildValidationPayload(Context.StateTree));
		if (FailureData->HasTypedField<EJson::Object>(TEXT("compile")))
		{
			FailureData->GetObjectField(TEXT("compile"))->SetObjectField(TEXT("fingerprint"), RestoredFingerprint);
		}
		if (Mismatches.Num() > 0)
		{
			FailureData->SetArrayField(TEXT("mismatched_properties"), Mismatches);
		}
	}

	if (!bContentRestored)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::VerificationFailed,
			TEXT("the pre-call node property values could not be restored and verified; the asset is blocked"),
			FailureData);
	}
	return FCortexCommandRouter::Error(FailureCode, FailureMessage, FailureData);
}
}

#if WITH_AUTOMATION_TESTS
void FCortexSTNodePropertyOps::SetFaultPointForTesting(EFaultPoint Point)
{
	NodePropFaultStorage().Add(Point);
}

void FCortexSTNodePropertyOps::ClearFaultPointForTesting()
{
	NodePropFaultStorage().Reset();
}
#endif

FCortexCommandResult FCortexSTNodePropertyOps::SetNodeProperties(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FCortexCommandResult Error;
	if (!CortexST::GetRequiredString(Params, TEXT("asset_path"), AssetPath, Error))
	{
		return Error;
	}
	if (CortexST::CheckMutationBlocked(AssetPath, Error))
	{
		return Error;
	}

	FString NodeIdText;
	if (!CortexST::GetRequiredString(Params, TEXT("node_id"), NodeIdText, Error))
	{
		return Error;
	}
	FGuid NodeId;
	if (!FGuid::Parse(NodeIdText, NodeId) || !NodeId.IsValid())
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("node_id"), NodeIdText);
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("node_id must be a node GUID"), Details);
	}

	if (!Params.IsValid() || !Params->HasTypedField<EJson::Object>(TEXT("properties")))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("properties must be an object"));
	}
	const TSharedPtr<FJsonObject> Properties = Params->GetObjectField(TEXT("properties"));
	if (!Properties.IsValid() || Properties->Values.Num() == 0)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("properties must be a non-empty object"));
	}

	FCortexSTAssetContext Context;
	if (!CortexST::LoadWritableAssetContext(AssetPath, Context, Error))
	{
		return Error;
	}
	if (!CortexST::CheckExpectedFingerprint(Context.StateTree, Params, Error))
	{
		return Error;
	}

	FCortexSTNodeLocation Location;
	if (!CortexST::FindEditorNode(Context, NodeId, Location) || Location.Node == nullptr)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("asset_path"), Context.AssetPath);
		Details->SetStringField(TEXT("node_id"), NodeId.ToString(EGuidFormats::DigitsWithHyphens));
		return FCortexCommandRouter::Error(
			CortexErrorCodes::NodeNotFound, TEXT("StateTree node not found"), Details);
	}

	FStateTreeEditorNode& Node = *Location.Node;
	UObject* const InstanceObject = Node.InstanceObject.Get();
	const UStruct* InstanceType = nullptr;
	void* InstanceContainer = nullptr;
	const TCHAR* InstanceKind = nullptr;
	if (InstanceObject != nullptr)
	{
		InstanceType = InstanceObject->GetClass();
		InstanceContainer = InstanceObject;
		InstanceKind = TEXT("object");
	}
	else if (Node.Instance.IsValid() && Node.Instance.GetScriptStruct() != nullptr)
	{
		InstanceType = Node.Instance.GetScriptStruct();
		InstanceContainer = Node.Instance.GetMutableMemory();
		InstanceKind = TEXT("struct");
	}
	if (InstanceType == nullptr || InstanceContainer == nullptr)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("asset_path"), Context.AssetPath);
		Details->SetStringField(TEXT("node_id"), NodeId.ToString(EGuidFormats::DigitsWithHyphens));
		Details->SetStringField(TEXT("slot"), CortexST::LexNodeSlot(Location.Slot));
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation, TEXT("StateTree node has no stored instance data"), Details);
	}
	const FString InstanceTypeName = InstanceObject != nullptr
		? InstanceObject->GetClass()->GetPathName()
		: Node.Instance.GetScriptStruct()->GetPathName();

	const bool bDryRun = CortexST::GetOptionalBool(Params, TEXT("dry_run"), false);
	const bool bCompile = CortexST::GetOptionalBool(Params, TEXT("compile"), false);
	const bool bSave = CortexST::GetOptionalBool(Params, TEXT("save"), false);

	// Stage every property into detached memory before any live write: one refused path changes nothing.
	TArray<FString> Paths;
	Paths.Reserve(Properties->Values.Num());
	for (const auto& Pair : Properties->Values)
	{
		Paths.Add(FString(*Pair.Key));
	}
	Paths.Sort();
	TArray<TUniquePtr<FCortexSTNodePropStaged>> Staged;
	Staged.Reserve(Paths.Num());
	TArray<FCortexSTNodePropFailure> Failures;
	TArray<FString> StagedPaths;
	for (const FString& Path : Paths)
	{
		// A container and its nested leaf cannot both be staged: applying both makes the second
		// value overwrite the first, so the readback could never match both requested values.
		FString Overlap;
		for (const FString& Other : StagedPaths)
		{
			if (Path.StartsWith(Other + TEXT("."), ESearchCase::IgnoreCase)
				|| Other.StartsWith(Path + TEXT("."), ESearchCase::IgnoreCase))
			{
				Overlap = Other;
				break;
			}
		}
		if (!Overlap.IsEmpty())
		{
			Failures.Add({ Path, CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("property '%s' overlaps '%s'; request only one of them"), *Path, *Overlap),
				FString(), FString(), FString() });
			continue;
		}
		const TSharedPtr<FJsonValue> Value = Properties->TryGetField(Path);
		TArray<FProperty*> Chain;
		FProperty* Property = nullptr;
		void* LiveValue = nullptr;
		FString Code;
		FString Message;
		FString Reason;
		if (!ResolveNodePropPath(InstanceType, InstanceContainer, Path, Chain, Property, LiveValue, Code, Message, Reason))
		{
			Failures.Add({ Path, Code, Message, Reason, FString(), FString() });
			continue;
		}
		FString NotEditableReason = NodePropNotEditableReason(Property);
		if (!NotEditableReason.IsEmpty())
		{
			Failures.Add({ Path, CortexErrorCodes::PropertyNotEditable,
				FString::Printf(TEXT("property '%s' is not editable: %s"), *Path, *NotEditableReason),
				NotEditableReason, FString(), FString() });
			continue;
		}
		FString TypeReason;
		if (!IsNodePropSafeValueType(Property, 0, TypeReason))
		{
			Failures.Add({ Path, CortexErrorCodes::UnsupportedType,
				FString::Printf(TEXT("property '%s' is unsupported: %s"), *Path, *TypeReason),
				TypeReason, Property->GetCPPType(), FString() });
			continue;
		}

		TUniquePtr<FCortexSTNodePropStaged> Entry = MakeUnique<FCortexSTNodePropStaged>(Property);
		Entry->Path = Path;
		Entry->LiveValue = LiveValue;
		Entry->Chain = MoveTemp(Chain);
		Entry->Parent = InstanceObject;
		Entry->Property->CopyCompleteValue(Entry->OldValue, LiveValue);
		if (!FCortexSerializer::JsonToProperty(Value, Entry->Property, Entry->NewValue, nullptr, Entry->Warnings))
		{
			Failures.Add({ Path, CortexErrorCodes::InvalidPropertyValue,
				FString::Printf(TEXT("property '%s' refused the JSON value"), *Path),
				FString(), Entry->Property->GetCPPType(), JoinNodePropWarnings(Entry->Warnings) });
			continue;
		}
		Entry->OldText = NodePropExportText(Entry->Property, Entry->OldValue, InstanceObject);
		Entry->NewText = NodePropExportText(Entry->Property, Entry->NewValue, InstanceObject);
		Entry->bChanged = Entry->OldText != Entry->NewText;
		Staged.Add(MoveTemp(Entry));
		StagedPaths.Add(Path);
	}

	if (Failures.Num() > 0)
	{
		TSharedPtr<FJsonObject> Details = MakeNodePropFailureObject(Failures[0]);
		Details->SetStringField(TEXT("asset_path"), Context.AssetPath);
		Details->SetStringField(TEXT("node_id"), NodeId.ToString(EGuidFormats::DigitsWithHyphens));
		Details->SetStringField(TEXT("failed_property"), Failures[0].Path);
		TArray<TSharedPtr<FJsonValue>> FailureValues;
		FailureValues.Reserve(Failures.Num());
		for (const FCortexSTNodePropFailure& Failure : Failures)
		{
			FailureValues.Add(MakeShared<FJsonValueObject>(MakeNodePropFailureObject(Failure)));
		}
		Details->SetArrayField(TEXT("failures"), FailureValues);
		return FCortexCommandRouter::Error(
			Failures[0].Code,
			FString::Printf(TEXT("%d of %d requested StateTree node properties were refused"), Failures.Num(), Paths.Num()),
			Details);
	}

	int32 ChangedCount = 0;
	for (const TUniquePtr<FCortexSTNodePropStaged>& Entry : Staged)
	{
		ChangedCount += Entry->bChanged ? 1 : 0;
	}

	if (bDryRun)
	{
		TSharedPtr<FJsonObject> Data = MakeNodePropBaseData(Context, Location, InstanceKind, InstanceTypeName, true, ChangedCount);
		Data->SetBoolField(TEXT("applied"), false);
		AppendNodePropRows(Staged, Data);
		Data->SetBoolField(TEXT("package_dirty"), Context.StateTree->GetOutermost()->IsDirty());
		UE_LOG(LogCortexStateTree, Log, TEXT("Dry-ran StateTree node properties %s"), *Node.GetName().ToString());
		return FCortexCommandRouter::Success(Data);
	}
	if (ChangedCount == 0 && !bCompile && !bSave)
	{
		TSharedPtr<FJsonObject> Data = MakeNodePropBaseData(Context, Location, InstanceKind, InstanceTypeName, false, 0);
		Data->SetBoolField(TEXT("applied"), false);
		AppendNodePropRows(Staged, Data);
		Data->SetBoolField(TEXT("package_dirty"), Context.StateTree->GetOutermost()->IsDirty());
		UE_LOG(LogCortexStateTree, Log, TEXT("StateTree node properties already match %s"), *Node.GetName().ToString());
		return FCortexCommandRouter::Success(Data);
	}

	UPackage* Package = Context.StateTree->GetOutermost();
	const bool bWasDirty = Package != nullptr && Package->IsDirty();

	TUniquePtr<FScopedTransaction> Transaction = MakeUnique<FScopedTransaction>(FText::FromString(
		FString::Printf(TEXT("Cortex: Set StateTree node properties %s"), *Node.GetName().ToString())));
	Context.StateTree->Modify();
	Context.EditorData->Modify();
	if (Location.OwnerState != nullptr)
	{
		Location.OwnerState->Modify();
	}
	if (InstanceObject != nullptr)
	{
		InstanceObject->Modify();
	}

	for (const TUniquePtr<FCortexSTNodePropStaged>& Entry : Staged)
	{
		if (Entry->bChanged)
		{
			Entry->Property->CopyCompleteValue(Entry->LiveValue, Entry->NewValue);
		}
	}
	for (const TUniquePtr<FCortexSTNodePropStaged>& Entry : Staged)
	{
		if (Entry->bChanged)
		{
			DispatchNodePropInstanceEdit(Node, Entry->Chain, Entry->Property);
		}
	}
	Context.StateTree->MarkPackageDirty();

	TSharedPtr<FJsonObject> Data = MakeNodePropBaseData(Context, Location, InstanceKind, InstanceTypeName, false, ChangedCount);
	Data->SetBoolField(TEXT("applied"), true);
	AppendNodePropRows(Staged, Data);

	bool bReadbackOk = !NodePropFault(EFaultPoint::Readback);
	for (const TUniquePtr<FCortexSTNodePropStaged>& Entry : Staged)
	{
		if (!Entry->bChanged)
		{
			continue;
		}
		const FString LiveText = NodePropExportText(Entry->Property, Entry->LiveValue, InstanceObject);
		if (LiveText != Entry->NewText)
		{
			bReadbackOk = false;
		}
	}
	if (!bReadbackOk)
	{
		Data->SetStringField(TEXT("readback_error"), TEXT("the applied value did not read back as staged"));
		return RecoverNodeProps(Context, Location, Staged, Transaction, bWasDirty, false,
			TEXT("readback"), CortexErrorCodes::VerificationFailed,
			TEXT("the applied StateTree node property values did not read back as staged"), Data);
	}

	bool bCompileRequested = bCompile;
	if (bCompileRequested)
	{
		FStateTreeCompilerLog CompileLog;
		const bool bCompiled = !NodePropFault(EFaultPoint::Compile)
			&& CortexSTCompat::CompileStateTree(Context.StateTree, CompileLog);
		TSharedPtr<FJsonObject> CompileData = FCortexSTValidationOps::MakeCompilePayload(
			Context.AssetPath, Context.StateTree, CompileLog, bCompiled);
		Data->SetObjectField(TEXT("compile"), CompileData);
		if (!bCompiled)
		{
			return RecoverNodeProps(Context, Location, Staged, Transaction, bWasDirty, true,
				TEXT("compile"), CortexErrorCodes::CompileFailed,
				FString::Printf(TEXT("StateTree compilation failed for %s"), *Context.AssetPath), Data);
		}
	}

	if (bSave)
	{
		FCortexCommandResult SaveResult;
		if (NodePropFault(EFaultPoint::Save))
		{
			SaveResult = FCortexCommandRouter::Error(
				CortexErrorCodes::SaveFailed,
				FString::Printf(TEXT("Failed to save StateTree: %s"), *Context.AssetPath));
		}
		else
		{
			SaveResult = FCortexSTAssetOps::SaveAsset(Context.AssetPath);
		}
		if (!SaveResult.bSuccess)
		{
			Data->SetStringField(TEXT("save_error"), SaveResult.ErrorCode);
			return RecoverNodeProps(Context, Location, Staged, Transaction, bWasDirty, bCompileRequested,
				TEXT("save"), CortexErrorCodes::SaveFailed, SaveResult.ErrorMessage, Data);
		}
		if (SaveResult.Data.IsValid() && SaveResult.Data->HasTypedField<EJson::Object>(TEXT("fingerprint")))
		{
			Data->SetObjectField(TEXT("fingerprint"), SaveResult.Data->GetObjectField(TEXT("fingerprint")));
		}
		Data->SetBoolField(TEXT("saved"), true);
	}

	Data->SetObjectField(TEXT("fingerprint"), CortexST::MakeFingerprint(Context.StateTree));
	Data->SetBoolField(TEXT("package_dirty"), Package != nullptr && Package->IsDirty());
	UE_LOG(LogCortexStateTree, Log, TEXT("Updated StateTree node properties %s"), *Node.GetName().ToString());
	return FCortexCommandRouter::Success(Data);
}
