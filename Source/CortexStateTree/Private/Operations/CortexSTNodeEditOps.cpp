#include "Operations/CortexSTNodeEditOps.h"

#include "Blueprint/StateTreeConditionBlueprintBase.h"
#include "Blueprint/StateTreeConsiderationBlueprintBase.h"
#include "Blueprint/StateTreeEvaluatorBlueprintBase.h"
#include "Blueprint/StateTreeTaskBlueprintBase.h"
#include "CortexCommandRouter.h"
#include "CortexSTCompat.h"
#include "CortexSTNodeLocator.h"
#include "CortexSTNodeTypes.h"
#include "CortexSTTypes.h"
#include "CortexStateTreeModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/PackageName.h"
#include "Operations/CortexSTAssetOps.h"
#include "Operations/CortexSTBindingOps.h"
#include "Operations/CortexSTEditApply.h"
#include "Operations/CortexSTTransitionOps.h"
#include "StateTree.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeNodeBase.h"
#include "StateTreeSchema.h"
#include "StateTreeState.h"
#include "UObject/Package.h"

namespace
{
FString NodeEditGuid(const FGuid& Guid)
{
	return Guid.ToString(EGuidFormats::DigitsWithHyphens);
}

FCortexCommandResult NodeEditError(const FString& Code, const FString& Message, const TSharedPtr<FJsonObject>& Details = nullptr)
{
	return FCortexCommandRouter::Error(Code, Message, Details);
}

FCortexCommandResult NodeEditInvalid(const FString& Message)
{
	return NodeEditError(CortexErrorCodes::InvalidField, Message);
}

// ---------------------------------------------------------------------------------------------------------------------
// Parameters
// ---------------------------------------------------------------------------------------------------------------------

/** Absent leaves OutIndex unset; present must be a non-negative integer. */
bool NodeEditReadIndex(const TSharedPtr<FJsonObject>& Params, TOptional<int32>& OutIndex, FCortexCommandResult& OutError)
{
	OutIndex.Reset();
	if (!Params->HasField(TEXT("index")))
	{
		return true;
	}
	double Value = 0.0;
	if (!Params->HasTypedField<EJson::Number>(TEXT("index")) || !Params->TryGetNumberField(TEXT("index"), Value)
		|| Value < 0.0 || Value > MAX_int32 || Value != FMath::FloorToDouble(Value))
	{
		OutError = NodeEditInvalid(TEXT("index must be a non-negative integer"));
		return false;
	}
	OutIndex = static_cast<int32>(Value);
	return true;
}

bool NodeEditReadSlot(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, TOptional<ECortexSTNodeSlot>& OutSlot, FCortexCommandResult& OutError)
{
	OutSlot.Reset();
	FString Text;
	if (!CortexSTEdit::ReadString(Params, Field, Text, OutError))
	{
		return false;
	}
	if (Text.IsEmpty())
	{
		return true;
	}
	TArray<TSharedPtr<FJsonValue>> Allowed;
	for (const ECortexSTNodeSlot Slot : {
		ECortexSTNodeSlot::Task, ECortexSTNodeSlot::SingleTask, ECortexSTNodeSlot::EnterCondition,
		ECortexSTNodeSlot::Consideration, ECortexSTNodeSlot::TransitionCondition, ECortexSTNodeSlot::GlobalTask,
		ECortexSTNodeSlot::Evaluator })
	{
		if (Text == CortexST::LexNodeSlot(Slot))
		{
			OutSlot = Slot;
			return true;
		}
		Allowed.Add(MakeShared<FJsonValueString>(CortexST::LexNodeSlot(Slot)));
	}
	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetArrayField(TEXT("allowed_values"), Allowed);
	OutError = NodeEditError(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Invalid %s value: %s"), Field, *Text), Details);
	return false;
}

// ---------------------------------------------------------------------------------------------------------------------
// Slots and owners
// ---------------------------------------------------------------------------------------------------------------------

enum class ENodeOwnerKind : uint8
{
	Tree,
	State,
	Transition,
};

ENodeOwnerKind NodeEditOwnerKind(const ECortexSTNodeSlot Slot)
{
	switch (Slot)
	{
	case ECortexSTNodeSlot::GlobalTask:
	case ECortexSTNodeSlot::Evaluator:
		return ENodeOwnerKind::Tree;
	case ECortexSTNodeSlot::TransitionCondition:
		return ENodeOwnerKind::Transition;
	default:
		return ENodeOwnerKind::State;
	}
}

/** One node container: an owning array, or the state's SingleTask member. */
struct FNodeContainer
{
	ECortexSTNodeSlot Slot = ECortexSTNodeSlot::Task;
	UStateTreeState* State = nullptr;
	FString TransitionId;
	TArray<FStateTreeEditorNode>* Array = nullptr;
	FStateTreeEditorNode* Single = nullptr;
	/** The outer the engine expects for node instance objects (StateTreeEditorData.cpp, FixObjectNodes). */
	UObject* Outer = nullptr;

	int32 Num() const
	{
		return Array != nullptr ? Array->Num() : (Single != nullptr && Single->Node.IsValid() ? 1 : 0);
	}

	bool IsSameAs(const FNodeContainer& Other) const
	{
		return Array == Other.Array && Single == Other.Single;
	}
};

bool NodeEditMakeContainer(
	const FCortexSTAssetContext& Context,
	const ECortexSTNodeSlot Slot,
	UStateTreeState* State,
	const int32 TransitionIndex,
	FNodeContainer& Out)
{
	Out = FNodeContainer();
	Out.Slot = Slot;
	Out.State = State;
	Out.Outer = State != nullptr ? static_cast<UObject*>(State) : static_cast<UObject*>(Context.EditorData);
	switch (Slot)
	{
	case ECortexSTNodeSlot::GlobalTask:
		Out.Array = &Context.EditorData->GlobalTasks;
		break;
	case ECortexSTNodeSlot::Evaluator:
		Out.Array = &Context.EditorData->Evaluators;
		break;
	case ECortexSTNodeSlot::Task:
		Out.Array = State != nullptr ? &State->Tasks : nullptr;
		break;
	case ECortexSTNodeSlot::SingleTask:
		Out.Single = State != nullptr ? &State->SingleTask : nullptr;
		break;
	case ECortexSTNodeSlot::EnterCondition:
		Out.Array = State != nullptr ? &State->EnterConditions : nullptr;
		break;
	case ECortexSTNodeSlot::Consideration:
		Out.Array = State != nullptr ? CortexSTCompat::GetConsiderations(*State) : nullptr;
		break;
	case ECortexSTNodeSlot::TransitionCondition:
		if (State != nullptr && State->Transitions.IsValidIndex(TransitionIndex))
		{
			FStateTreeTransition& Transition = State->Transitions[TransitionIndex];
			Out.Array = &Transition.Conditions;
			Out.TransitionId = Transition.ID.IsValid()
				? NodeEditGuid(Transition.ID)
				: FString::Printf(TEXT("transition:%s:%d"), *NodeEditGuid(State->ID), TransitionIndex);
		}
		break;
	default:
		break;
	}
	return Out.Array != nullptr || Out.Single != nullptr;
}

/** Resolves the destination container from owner selectors (StateIdField etc. name the caller's parameters). */
bool NodeEditResolveContainer(
	const FCortexSTAssetContext& Context,
	const TSharedPtr<FJsonObject>& Params,
	const ECortexSTNodeSlot Slot,
	const TCHAR* StateIdField,
	const TCHAR* StatePathField,
	const TCHAR* TransitionIdField,
	FNodeContainer& Out,
	FCortexCommandResult& OutError)
{
	FString StateId;
	FString StatePath;
	FString TransitionId;
	if (!CortexSTEdit::ReadString(Params, StateIdField, StateId, OutError)
		|| !CortexSTEdit::ReadString(Params, StatePathField, StatePath, OutError)
		|| !CortexSTEdit::ReadString(Params, TransitionIdField, TransitionId, OutError))
	{
		return false;
	}
	const bool bHasState = !StateId.IsEmpty() || !StatePath.IsEmpty();
	const TCHAR* SlotName = CortexST::LexNodeSlot(Slot);

	TSharedPtr<FJsonObject> Selector = MakeShared<FJsonObject>();
	if (!StateId.IsEmpty())
	{
		Selector->SetStringField(TEXT("state_id"), StateId);
	}
	if (!StatePath.IsEmpty())
	{
		Selector->SetStringField(TEXT("state_path"), StatePath);
	}

	UStateTreeState* State = nullptr;
	int32 TransitionIndex = INDEX_NONE;
	switch (NodeEditOwnerKind(Slot))
	{
	case ENodeOwnerKind::Tree:
		if (bHasState || !TransitionId.IsEmpty())
		{
			OutError = NodeEditInvalid(FString::Printf(TEXT("slot %s belongs to the tree and takes no state or transition"), SlotName));
			return false;
		}
		break;
	case ENodeOwnerKind::State:
	{
		if (!TransitionId.IsEmpty() || !bHasState)
		{
			OutError = NodeEditInvalid(FString::Printf(TEXT("slot %s needs %s or %s (and no %s)"),
				SlotName, StateIdField, StatePathField, TransitionIdField));
			return false;
		}
		FCortexSTStateRef StateRef;
		if (!CortexST::ResolveState(Context, Selector, StateRef, OutError))
		{
			return false;
		}
		State = StateRef.State;
		break;
	}
	case ENodeOwnerKind::Transition:
	{
		if (TransitionId.IsEmpty())
		{
			OutError = NodeEditInvalid(FString::Printf(TEXT("slot %s needs %s"), SlotName, TransitionIdField));
			return false;
		}
		Selector->SetStringField(TEXT("transition_id"), TransitionId);
		FStateTreeTransition* Transition = nullptr;
		FCortexSTStateRef SourceState;
		FString ResolvedId;
		if (!FCortexSTTransitionOps::FindTransition(Context, Selector, Transition, SourceState, ResolvedId, OutError))
		{
			return false;
		}
		State = SourceState.State;
		TransitionIndex = static_cast<int32>(Transition - State->Transitions.GetData());
		break;
	}
	}

	if (!NodeEditMakeContainer(Context, Slot, State, TransitionIndex, Out))
	{
		OutError = NodeEditError(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("slot %s is not available on this owner"), SlotName));
		return false;
	}
	return true;
}

/**
 * Every compile runs UStateTreeEditorSchema::Validate, which silently empties the arrays a schema disallows, so a node in such a
 * slot is refused before it is written.
 */
bool NodeEditCheckSchemaSlot(const UStateTreeSchema& Schema, const ECortexSTNodeSlot Slot, FCortexCommandResult& OutError)
{
	const TCHAR* Reason = nullptr;
	switch (Slot)
	{
	case ECortexSTNodeSlot::Task:
		Reason = Schema.AllowMultipleTasks() ? nullptr : TEXT("the schema allows one task per state; use slot single_task");
		break;
	case ECortexSTNodeSlot::SingleTask:
		Reason = Schema.AllowMultipleTasks() ? TEXT("the schema uses the task list; use slot task") : nullptr;
		break;
	case ECortexSTNodeSlot::Evaluator:
		Reason = Schema.AllowEvaluators() ? nullptr : TEXT("the schema does not allow evaluators");
		break;
	case ECortexSTNodeSlot::EnterCondition:
		Reason = Schema.AllowEnterConditions() ? nullptr : TEXT("the schema does not allow enter conditions");
		break;
	case ECortexSTNodeSlot::Consideration:
		Reason = CortexSTCompat::AllowsConsiderations(Schema) ? nullptr : TEXT("the schema does not allow utility considerations");
		break;
	default:
		break;
	}
	if (Reason == nullptr)
	{
		return true;
	}
	OutError = NodeEditError(CortexErrorCodes::InvalidOperation,
		FString::Printf(TEXT("Cannot use slot %s: %s"), CortexST::LexNodeSlot(Slot), Reason));
	return false;
}

/** The editor drops tasks when a state becomes a group or a link, and shows none on those types. */
bool NodeEditCheckStateType(const FNodeContainer& Container, FCortexCommandResult& OutError)
{
	if ((Container.Slot != ECortexSTNodeSlot::Task && Container.Slot != ECortexSTNodeSlot::SingleTask)
		|| Container.State->Type == EStateTreeStateType::State
		|| Container.State->Type == EStateTreeStateType::Subtree)
	{
		return true;
	}
	OutError = NodeEditError(CortexErrorCodes::InvalidOperation,
		TEXT("Only State and Subtree states run tasks; this state is a group or linked state"));
	return false;
}

// ---------------------------------------------------------------------------------------------------------------------
// Responses
// ---------------------------------------------------------------------------------------------------------------------

TSharedPtr<FJsonValue> NodeEditStringOrNull(const FString& Value)
{
	if (Value.IsEmpty())
	{
		return MakeShared<FJsonValueNull>();
	}
	return MakeShared<FJsonValueString>(Value);
}

void NodeEditSetPlacement(FJsonObject& Data, const FNodeContainer& Container, const int32 Index)
{
	Data.SetStringField(TEXT("slot"), CortexST::LexNodeSlot(Container.Slot));
	Data.SetField(TEXT("owner_state_id"),
		NodeEditStringOrNull(Container.State != nullptr ? NodeEditGuid(Container.State->ID) : FString()));
	Data.SetField(TEXT("owner_state_path"),
		NodeEditStringOrNull(Container.State != nullptr ? CortexSTCompat::GetStatePath(Container.State) : FString()));
	if (!Container.TransitionId.IsEmpty())
	{
		Data.SetStringField(TEXT("transition_id"), Container.TransitionId);
	}
	if (Container.Array != nullptr)
	{
		Data.SetNumberField(TEXT("index"), Index);
	}
	else
	{
		Data.SetField(TEXT("index"), MakeShared<FJsonValueNull>());
	}
}

TSharedPtr<FJsonObject> NodeEditTypeJson(const FStateTreeEditorNode& Node)
{
	TSharedPtr<FJsonObject> Type = MakeShared<FJsonObject>();
	if (const UClass* InstanceClass = CortexST::GetNodeInstanceClass(Node))
	{
		Type->SetStringField(TEXT("kind"), TEXT("blueprint_class"));
		Type->SetStringField(TEXT("class_path"), InstanceClass->GetPathName());
		Type->SetBoolField(TEXT("is_blueprint"), InstanceClass->HasAnyClassFlags(CLASS_CompiledFromBlueprint));
	}
	else
	{
		const UScriptStruct* Struct = Node.Node.GetScriptStruct();
		Type->SetStringField(TEXT("kind"), TEXT("struct"));
		Type->SetStringField(TEXT("struct_path"), Struct != nullptr ? Struct->GetPathName() : FString());
		Type->SetBoolField(TEXT("is_blueprint"), false);
	}
	return Type;
}

TSharedPtr<FJsonObject> NodeEditBindingSide(const UStateTreeEditorData& EditorData, const CortexSTCompat::FBindingSideInfo& Side)
{
	TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
	const CortexSTCompat::FBindableStructInfo Struct = CortexSTCompat::DescribeBindableStruct(EditorData, Side.StructID);
	Json->SetStringField(TEXT("struct_id"), NodeEditGuid(Side.StructID));
	Json->SetField(TEXT("name"), NodeEditStringOrNull(Struct.bFound ? Struct.Name.ToString() : FString()));
	Json->SetStringField(TEXT("path"), Side.Path);
	return Json;
}

// ---------------------------------------------------------------------------------------------------------------------
// Bindings touching a node
// ---------------------------------------------------------------------------------------------------------------------

/**
 * The stored bindings that read from or write into the node (its task-completion ID included), plus, transitively, the inputs of
 * the property functions owned by those bindings.
 */
TArray<CortexSTCompat::FBindingInfo> NodeEditCollectBindings(const UStateTreeEditorData& EditorData, const FStateTreeEditorNode& Node)
{
	TArray<CortexSTCompat::FBindingInfo> All;
	for (int32 Index = 0; Index < CortexSTCompat::GetEditorBindingCount(EditorData); ++Index)
	{
		CortexSTCompat::FBindingInfo Info;
		if (CortexSTCompat::ReadEditorBinding(EditorData, Index, Info))
		{
			All.Add(MoveTemp(Info));
		}
	}

	TSet<FGuid> Ids = { Node.ID, CortexSTCompat::GetNodeDefinitionId(Node) };
	Ids.Remove(FGuid());
	TSet<int32> Marked;
	bool bGrew = true;
	while (bGrew)
	{
		bGrew = false;
		for (const CortexSTCompat::FBindingInfo& Info : All)
		{
			if (!Marked.Contains(Info.Index) && (Ids.Contains(Info.Source.StructID) || Ids.Contains(Info.Target.StructID)))
			{
				Marked.Add(Info.Index);
				if (Info.FunctionNodeID.IsValid())
				{
					Ids.Add(Info.FunctionNodeID);
					Ids.Add(Info.FunctionNodeDefinitionID);
				}
				bGrew = true;
			}
		}
	}

	All.RemoveAll([&Marked](const CortexSTCompat::FBindingInfo& Info) { return !Marked.Contains(Info.Index); });
	return All;
}

bool NodeEditIsAccessible(const UStateTreeEditorData& EditorData, const CortexSTCompat::FBindingInfo& Binding)
{
	return CortexSTCompat::GetAccessibleStructIds(EditorData, Binding.Target.StructID).Contains(Binding.Source.StructID);
}

bool NodeEditFindNode(
	const FCortexSTAssetContext& Context,
	const TSharedPtr<FJsonObject>& Params,
	FCortexSTNodeLocation& OutLocation,
	FNodeContainer& OutContainer,
	FCortexCommandResult& OutError)
{
	FString NodeIdText;
	if (!CortexST::GetRequiredString(Params, TEXT("node_id"), NodeIdText, OutError))
	{
		return false;
	}
	FGuid NodeId;
	if (!FGuid::Parse(NodeIdText, NodeId) || !NodeId.IsValid())
	{
		OutError = NodeEditInvalid(TEXT("node_id must be a node GUID"));
		return false;
	}
	if (!CortexST::FindEditorNode(Context, NodeId, OutLocation)
		|| !NodeEditMakeContainer(Context, OutLocation.Slot, OutLocation.OwnerState, OutLocation.TransitionIndex, OutContainer))
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("asset_path"), Context.AssetPath);
		Details->SetStringField(TEXT("node_id"), NodeIdText);
		OutError = NodeEditError(CortexErrorCodes::NodeNotFound, TEXT("StateTree node not found"), Details);
		return false;
	}
	return true;
}

int32 NodeEditCountNodes(const FCortexSTAssetContext& Context)
{
	TArray<FCortexSTNodeLocation> Nodes;
	CortexST::CollectEditorNodes(Context, Nodes);
	return Nodes.Num();
}

/**
 * The node add_node creates for a class (its struct, and the wrapped Blueprint-base class), without instance data.
 * Refuses a class the slot, the compiler or the schema does not take.
 */
bool NodeEditMakeNode(
	const UStateTreeSchema& Schema,
	const ECortexSTNodeSlot Slot,
	const FString& ClassText,
	FStateTreeEditorNode& OutNode,
	const UClass*& OutInstanceClass,
	FCortexCommandResult& OutError)
{
	// The node type: a native node struct, or a Blueprint-base class behind the engine's wrapper struct.
	const UScriptStruct* BaseStruct = CortexST::GetSlotBaseStruct(Slot);
	const UClass* BaseClass = CortexST::GetSlotBaseClass(Slot);
	const UScriptStruct* NodeStruct = CortexST::FindNodeStruct(ClassText);
	if (NodeStruct != nullptr)
	{
		bool bConcrete = NodeStruct->IsChildOf(BaseStruct) && NodeStruct != BaseStruct && !CortexST::IsBlueprintWrapperStruct(NodeStruct);
		if (bConcrete)
		{
			// The compiler rejects a node without instance data ("Malformed node"), which is what the abstract-like base structs have.
			FInstancedStruct Defaults;
			Defaults.InitializeAs(NodeStruct);
			bConcrete = Defaults.Get<FStateTreeNodeBase>().GetInstanceDataType() != nullptr;
		}
		if (!bConcrete)
		{
			OutError = NodeEditInvalid(FString::Printf(TEXT("class '%s' is not a concrete %s node struct"), *ClassText, *BaseStruct->GetName()));
			return false;
		}
		if (!Schema.IsStructAllowed(NodeStruct))
		{
			OutError = NodeEditError(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("The schema %s does not allow %s"), *Schema.GetClass()->GetName(), *ClassText));
			return false;
		}
	}
	else
	{
		OutInstanceClass = CortexST::FindNodeClass(ClassText);
		if (OutInstanceClass == nullptr)
		{
			OutError = NodeEditInvalid(FString::Printf(TEXT("class '%s' is neither a node struct nor a class"), *ClassText));
			return false;
		}
		// Transient covers Blueprint skeleton classes, whose reference would not be saved.
		if (!OutInstanceClass->IsChildOf(BaseClass) || OutInstanceClass == BaseClass || OutInstanceClass->HasAnyFlags(RF_Transient)
			|| OutInstanceClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
		{
			OutError = NodeEditInvalid(FString::Printf(TEXT("class '%s' is not a concrete %s"), *ClassText, *BaseClass->GetName()));
			return false;
		}
		if (!Schema.IsClassAllowed(OutInstanceClass))
		{
			OutError = NodeEditError(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("The schema %s does not allow %s"), *Schema.GetClass()->GetName(), *ClassText));
			return false;
		}
		switch (Slot)
		{
		case ECortexSTNodeSlot::Evaluator:
			NodeStruct = FStateTreeBlueprintEvaluatorWrapper::StaticStruct();
			break;
		case ECortexSTNodeSlot::EnterCondition:
		case ECortexSTNodeSlot::TransitionCondition:
			NodeStruct = FStateTreeBlueprintConditionWrapper::StaticStruct();
			break;
		case ECortexSTNodeSlot::Consideration:
			NodeStruct = FStateTreeBlueprintConsiderationWrapper::StaticStruct();
			break;
		default:
			NodeStruct = FStateTreeBlueprintTaskWrapper::StaticStruct();
			break;
		}
	}

	OutNode.Node.InitializeAs(NodeStruct);
	if (OutInstanceClass != nullptr && !CortexST::SetWrapperClass(OutNode, OutInstanceClass))
	{
		OutError = NodeEditInvalid(FString::Printf(TEXT("class '%s' does not fit the slot's Blueprint wrapper"), *ClassText));
		return false;
	}
	return true;
}
}

FCortexCommandResult FCortexSTNodeEditOps::DescribeNodeClass(const TSharedPtr<FJsonObject>& Params)
{
	if (!CortexSTCompat::bNodeBindingsAvailable)
	{
		return NodeEditError(CortexErrorCodes::NotAvailable, TEXT("StateTree node and binding authoring needs Unreal Engine 5.8 or newer"));
	}
	if (!Params.IsValid())
	{
		return NodeEditInvalid(TEXT("Missing parameters"));
	}

	FCortexCommandResult Error;
	TOptional<ECortexSTNodeSlot> Slot;
	FString ClassText;
	FString SchemaClassPath;
	FString AssetPath;
	if (!NodeEditReadSlot(Params, TEXT("slot"), Slot, Error)
		|| !CortexSTEdit::ReadString(Params, TEXT("class"), ClassText, Error)
		|| !CortexSTEdit::ReadString(Params, TEXT("schema_class"), SchemaClassPath, Error)
		|| !CortexSTEdit::ReadString(Params, TEXT("asset_path"), AssetPath, Error))
	{
		return Error;
	}
	if (!Slot.IsSet())
	{
		return NodeEditInvalid(TEXT("slot is required"));
	}
	if (SchemaClassPath.IsEmpty() == AssetPath.IsEmpty())
	{
		return NodeEditInvalid(TEXT("Give exactly one of schema_class or asset_path"));
	}

	const UStateTreeSchema* Schema = nullptr;
	if (!SchemaClassPath.IsEmpty())
	{
		if (!FCortexSTAssetOps::ResolveCreatableSchema(SchemaClassPath, Schema, Error))
		{
			return Error;
		}
	}
	else
	{
		FCortexSTAssetContext Context;
		if (!CortexST::LoadAssetContext(AssetPath, Context, Error))
		{
			return Error;
		}
		Schema = Context.EditorData->Schema;
		if (Schema == nullptr)
		{
			return NodeEditError(CortexErrorCodes::InvalidOperation, TEXT("StateTree has no schema"));
		}
	}

	if (!NodeEditCheckSchemaSlot(*Schema, Slot.GetValue(), Error))
	{
		return Error;
	}
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("slot"), CortexST::LexNodeSlot(Slot.GetValue()));
	if (ClassText.IsEmpty())
	{
		// Slot only: what a move to another slot needs, where the node type does not change.
		return FCortexCommandRouter::Success(Data);
	}

	FStateTreeEditorNode Node;
	const UClass* InstanceClass = nullptr;
	if (!NodeEditMakeNode(*Schema, Slot.GetValue(), ClassText, Node, InstanceClass, Error))
	{
		return Error;
	}

	// Names a binding path or a property patch can start with.
	const auto PropertyNames = [](const UStruct* Struct)
	{
		TArray<TSharedPtr<FJsonValue>> Names;
		if (Struct != nullptr)
		{
			for (TFieldIterator<FProperty> It(Struct); It; ++It)
			{
				Names.Add(MakeShared<FJsonValueString>(It->GetName()));
			}
		}
		return Names;
	};

	Data->SetStringField(TEXT("class"), ClassText);
	Data->SetObjectField(TEXT("node_type"), NodeEditTypeJson(Node));
	Data->SetArrayField(TEXT("instance_properties"), PropertyNames(InstanceClass != nullptr
		? static_cast<const UStruct*>(InstanceClass)
		: Node.Node.Get<FStateTreeNodeBase>().GetInstanceDataType()));
	Data->SetArrayField(TEXT("node_properties"), PropertyNames(Node.Node.GetScriptStruct()));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexSTNodeEditOps::AddNode(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FCortexSTAssetContext Context;
	FCortexSTEdit Edit;
	bool bDryRun = false;
	if (!Params.IsValid())
	{
		return NodeEditInvalid(TEXT("Missing parameters"));
	}
	if (!CortexSTEdit::ReadBool(Params, TEXT("dry_run"), bDryRun, Error) || !CortexSTEdit::Open(Params, Context, Edit, Error))
	{
		return Error;
	}

	TOptional<ECortexSTNodeSlot> Slot;
	TOptional<int32> Index;
	FString ClassText;
	FString Name;
	if (!NodeEditReadSlot(Params, TEXT("slot"), Slot, Error)
		|| !NodeEditReadIndex(Params, Index, Error)
		|| !CortexST::GetRequiredString(Params, TEXT("class"), ClassText, Error)
		|| !CortexSTEdit::ReadString(Params, TEXT("name"), Name, Error))
	{
		return Error;
	}
	if (!Slot.IsSet())
	{
		return NodeEditInvalid(TEXT("slot is required"));
	}

	const UStateTreeSchema* Schema = Context.EditorData->Schema;
	if (Schema == nullptr)
	{
		return NodeEditError(CortexErrorCodes::InvalidOperation, TEXT("StateTree has no schema"));
	}
	FNodeContainer Container;
	if (!NodeEditCheckSchemaSlot(*Schema, Slot.GetValue(), Error)
		|| !NodeEditResolveContainer(Context, Params, Slot.GetValue(), TEXT("state_id"), TEXT("state_path"), TEXT("transition_id"), Container, Error)
		|| !NodeEditCheckStateType(Container, Error))
	{
		return Error;
	}

	if (Container.Single != nullptr)
	{
		if (Container.Num() > 0)
		{
			return NodeEditError(CortexErrorCodes::InvalidOperation,
				TEXT("The state already has a single task; remove it first"));
		}
		if (Index.IsSet() || !Name.IsEmpty())
		{
			return NodeEditInvalid(TEXT("single_task takes no index, and the engine names it after its state"));
		}
	}
	const int32 InsertIndex = Index.Get(Container.Num());
	if (InsertIndex > Container.Num())
	{
		return NodeEditInvalid(FString::Printf(TEXT("index %d is out of range (0..%d)"), InsertIndex, Container.Num()));
	}

	FStateTreeEditorNode NewNode;
	const UClass* InstanceClass = nullptr;
	if (!NodeEditMakeNode(*Schema, Slot.GetValue(), ClassText, NewNode, InstanceClass, Error))
	{
		return Error;
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Context.AssetPath);
	Data->SetBoolField(TEXT("dry_run"), bDryRun);
	NodeEditSetPlacement(*Data, Container, InsertIndex);
	Data->SetObjectField(TEXT("node_type"), NodeEditTypeJson(NewNode));
	if (bDryRun)
	{
		Data->SetField(TEXT("node_id"), MakeShared<FJsonValueNull>());
		Data->SetField(TEXT("name"), NodeEditStringOrNull(Name));
		return CortexSTEdit::Unapplied(Context, Data);
	}

	NewNode.ID = FGuid::NewGuid();
	Edit.NodeId = NewNode.ID;
	Edit.Label = FString::Printf(TEXT("Cortex: Add StateTree node %s"), *FPackageName::GetShortName(Context.AssetPath));
	Edit.States.Add(Container.State);
	Edit.NodeCountAfter = NodeEditCountNodes(Context) + 1;
	Edit.BindingCountAfter = CortexSTCompat::GetEditorBindingCount(*Context.EditorData);
	Edit.Mutate = [&NewNode, &Container, &Name, &Data, InsertIndex]()
	{
		// Instance data is created here, inside the transaction, outered to the owner the engine expects.
		CortexSTCompat::ReallocInstanceDataKeepingId(NewNode, Container.Outer);
		if (Container.Single != nullptr)
		{
			CortexSTCompat::SetEditorNodeName(NewNode, Container.State->Name);
		}
		else if (!Name.IsEmpty())
		{
			CortexSTCompat::SetEditorNodeName(NewNode, FName(*Name));
		}
		Data->SetStringField(TEXT("node_id"), NodeEditGuid(NewNode.ID));
		Data->SetStringField(TEXT("name"), NewNode.GetName().ToString());
		if (Container.Single != nullptr)
		{
			*Container.Single = NewNode;
		}
		else
		{
			Container.Array->Insert(NewNode, InsertIndex);
		}
	};

	const FCortexCommandResult Result = CortexSTEdit::Apply(Context, Edit, Data);
	if (Result.bSuccess)
	{
		UE_LOG(LogCortexStateTree, Log, TEXT("Added StateTree %s node to %s"),
			CortexST::LexNodeSlot(Slot.GetValue()), *Context.AssetPath);
	}
	return Result;
}

FCortexCommandResult FCortexSTNodeEditOps::RemoveNode(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FCortexSTAssetContext Context;
	FCortexSTEdit Edit;
	bool bDryRun = false;
	if (!Params.IsValid())
	{
		return NodeEditInvalid(TEXT("Missing parameters"));
	}
	FCortexSTNodeLocation Location;
	FNodeContainer Container;
	if (!CortexSTEdit::ReadBool(Params, TEXT("dry_run"), bDryRun, Error)
		|| !CortexSTEdit::Open(Params, Context, Edit, Error)
		|| !NodeEditFindNode(Context, Params, Location, Container, Error))
	{
		return Error;
	}

	const FGuid NodeId = Location.Node->ID;
	const FGuid DefinitionId = CortexSTCompat::GetNodeDefinitionId(*Location.Node);
	const TArray<CortexSTCompat::FBindingInfo> Bindings = NodeEditCollectBindings(*Context.EditorData, *Location.Node);

	TArray<TSharedPtr<FJsonValue>> Removed;
	TSet<int32> RemovedIndices;
	for (const CortexSTCompat::FBindingInfo& Binding : Bindings)
	{
		const auto IsNode = [&NodeId, &DefinitionId](const FGuid& Id) { return Id == NodeId || (DefinitionId.IsValid() && Id == DefinitionId); };
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetNumberField(TEXT("binding_index"), Binding.Index);
		// "function_input": an input of a property function that goes away with one of the other removed bindings.
		Entry->SetStringField(TEXT("side"), IsNode(Binding.Target.StructID) ? TEXT("target")
			: (IsNode(Binding.Source.StructID) ? TEXT("source") : TEXT("function_input")));
		Entry->SetBoolField(TEXT("is_function"), Binding.bFunction);
		Entry->SetBoolField(TEXT("is_completion"), Binding.bCompletion);
		Entry->SetObjectField(TEXT("source"), NodeEditBindingSide(*Context.EditorData, Binding.Source));
		Entry->SetObjectField(TEXT("target"), NodeEditBindingSide(*Context.EditorData, Binding.Target));
		Removed.Add(MakeShared<FJsonValueObject>(Entry));
		RemovedIndices.Add(Binding.Index);
	}

	const int32 NodeIndex = Container.Array != nullptr ? Location.NodeIndex : INDEX_NONE;
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Context.AssetPath);
	Data->SetBoolField(TEXT("dry_run"), bDryRun);
	Data->SetStringField(TEXT("node_id"), NodeEditGuid(NodeId));
	Data->SetStringField(TEXT("name"), Location.Node->GetName().ToString());
	Data->SetObjectField(TEXT("node_type"), NodeEditTypeJson(*Location.Node));
	NodeEditSetPlacement(*Data, Container, NodeIndex);
	Data->SetArrayField(TEXT("removed_bindings"), Removed);
	if (bDryRun)
	{
		return CortexSTEdit::Unapplied(Context, Data);
	}

	Edit.NodeId = NodeId;
	Edit.bNodeExistsAfter = false;
	Edit.Label = FString::Printf(TEXT("Cortex: Remove StateTree node %s"), *Location.Node->GetName().ToString());
	Edit.States.Add(Container.State);
	Edit.NodeCountAfter = NodeEditCountNodes(Context) - 1;
	Edit.BindingCountAfter = CortexSTCompat::GetEditorBindingCount(*Context.EditorData) - RemovedIndices.Num();
	Edit.Mutate = [&Context, &Container, &RemovedIndices, NodeIndex]()
	{
		if (!RemovedIndices.IsEmpty())
		{
			CortexSTCompat::RemoveEditorBindings(*Context.EditorData, RemovedIndices);
		}
		if (Container.Single != nullptr)
		{
			*Container.Single = FStateTreeEditorNode();
		}
		else
		{
			Container.Array->RemoveAt(NodeIndex);
		}
	};

	const FCortexCommandResult Result = CortexSTEdit::Apply(Context, Edit, Data);
	if (Result.bSuccess)
	{
		UE_LOG(LogCortexStateTree, Log, TEXT("Removed StateTree node %s and %d binding(s) from %s"),
			*NodeEditGuid(NodeId), RemovedIndices.Num(), *Context.AssetPath);
	}
	return Result;
}

FCortexCommandResult FCortexSTNodeEditOps::MoveNode(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FCortexSTAssetContext Context;
	FCortexSTEdit Edit;
	if (!Params.IsValid())
	{
		return NodeEditInvalid(TEXT("Missing parameters"));
	}
	FCortexSTNodeLocation Location;
	FNodeContainer Source;
	TOptional<ECortexSTNodeSlot> NewSlot;
	TOptional<int32> Index;
	if (!CortexSTEdit::Open(Params, Context, Edit, Error)
		|| !NodeEditFindNode(Context, Params, Location, Source, Error)
		|| !NodeEditReadSlot(Params, TEXT("new_slot"), NewSlot, Error)
		|| !NodeEditReadIndex(Params, Index, Error))
	{
		return Error;
	}

	const bool bHasNewOwner = Params->HasField(TEXT("new_state_id")) || Params->HasField(TEXT("new_state_path"))
		|| Params->HasField(TEXT("new_transition_id"));
	if (!NewSlot.IsSet() && !bHasNewOwner && !Index.IsSet())
	{
		return NodeEditInvalid(TEXT("Nothing to move: give index, new_slot, new_state_id/new_state_path or new_transition_id"));
	}

	const ECortexSTNodeSlot Slot = NewSlot.Get(Source.Slot);
	if (CortexST::GetSlotBaseStruct(Slot) != CortexST::GetSlotBaseStruct(Source.Slot))
	{
		return NodeEditInvalid(FString::Printf(TEXT("A %s node cannot move to slot %s"),
			CortexST::LexNodeSlot(Source.Slot), CortexST::LexNodeSlot(Slot)));
	}
	const UStateTreeSchema* Schema = Context.EditorData->Schema;
	if (Schema == nullptr)
	{
		return NodeEditError(CortexErrorCodes::InvalidOperation, TEXT("StateTree has no schema"));
	}
	if (Slot != Source.Slot && !NodeEditCheckSchemaSlot(*Schema, Slot, Error))
	{
		return Error;
	}

	FNodeContainer Destination;
	if (!bHasNewOwner && NodeEditOwnerKind(Slot) == NodeEditOwnerKind(Source.Slot))
	{
		const int32 TransitionIndex = Location.TransitionIndex;
		if (!NodeEditMakeContainer(Context, Slot, Location.OwnerState, TransitionIndex, Destination))
		{
			return NodeEditError(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("slot %s is not available on this owner"), CortexST::LexNodeSlot(Slot)));
		}
	}
	else if (!NodeEditResolveContainer(Context, Params, Slot, TEXT("new_state_id"), TEXT("new_state_path"), TEXT("new_transition_id"), Destination, Error))
	{
		return Error;
	}

	const bool bSameContainer = Destination.IsSameAs(Source);
	if (!bSameContainer && !NodeEditCheckStateType(Destination, Error))
	{
		return Error;
	}
	if (Destination.Single != nullptr)
	{
		if (Index.IsSet())
		{
			return NodeEditInvalid(TEXT("single_task takes no index"));
		}
		if (!bSameContainer && Destination.Num() > 0)
		{
			return NodeEditError(CortexErrorCodes::InvalidOperation, TEXT("The destination state already has a single task"));
		}
	}
	const int32 SourceIndex = Source.Array != nullptr ? Location.NodeIndex : INDEX_NONE;
	// Positions in the destination once the node has left its current place.
	const int32 DestinationCount = Destination.Num() - (bSameContainer ? 1 : 0);
	const int32 TargetIndex = Destination.Array != nullptr ? Index.Get(DestinationCount) : INDEX_NONE;
	if (Destination.Array != nullptr && TargetIndex > DestinationCount)
	{
		return NodeEditInvalid(FString::Printf(TEXT("index %d is out of range (0..%d)"), TargetIndex, DestinationCount));
	}

	const FGuid NodeId = Location.Node->ID;
	TSharedPtr<FJsonObject> Previous = MakeShared<FJsonObject>();
	NodeEditSetPlacement(*Previous, Source, SourceIndex);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Context.AssetPath);
	Data->SetBoolField(TEXT("dry_run"), false);
	Data->SetStringField(TEXT("node_id"), NodeEditGuid(NodeId));
	Data->SetObjectField(TEXT("previous"), Previous);
	NodeEditSetPlacement(*Data, Destination, TargetIndex);

	Edit.bChanges = !bSameContainer || TargetIndex != SourceIndex;
	Data->SetStringField(TEXT("name"), Location.Node->GetName().ToString());
	Data->SetObjectField(TEXT("node_type"), NodeEditTypeJson(*Location.Node));
	if (!Edit.bChanges && !Edit.bCompile && !Edit.bSave)
	{
		return CortexSTEdit::Unapplied(Context, Data);
	}

	// A move deletes no binding, but it can put a source behind its target; compare what was reachable before and after.
	const TArray<CortexSTCompat::FBindingInfo> Bindings = NodeEditCollectBindings(*Context.EditorData, *Location.Node);
	TArray<CortexSTCompat::FBindingInfo> Reachable;
	for (const CortexSTCompat::FBindingInfo& Binding : Bindings)
	{
		if (NodeEditIsAccessible(*Context.EditorData, Binding))
		{
			Reachable.Add(Binding);
		}
	}

	Edit.NodeId = NodeId;
	Edit.Label = FString::Printf(TEXT("Cortex: Move StateTree node %s"), *Location.Node->GetName().ToString());
	Edit.States.Add(Source.State);
	Edit.States.AddUnique(Destination.State);
	Edit.NodeCountAfter = NodeEditCountNodes(Context);
	Edit.BindingCountAfter = CortexSTCompat::GetEditorBindingCount(*Context.EditorData);
	Edit.Mutate = [&Source, &Destination, &Data, SourceIndex, TargetIndex, bChanges = Edit.bChanges]()
	{
		if (!bChanges)
		{
			return;
		}
		FStateTreeEditorNode Node = Source.Single != nullptr ? *Source.Single : (*Source.Array)[SourceIndex];
		if (Source.Outer != Destination.Outer)
		{
			CortexSTCompat::DuplicateNodeObjects(Node, Destination.Outer);
		}
		if (Source.Single != nullptr)
		{
			*Source.Single = FStateTreeEditorNode();
		}
		else
		{
			Source.Array->RemoveAt(SourceIndex);
		}
		if (Destination.Single != nullptr)
		{
			CortexSTCompat::SetEditorNodeName(Node, Destination.State->Name);
			Data->SetStringField(TEXT("name"), Node.GetName().ToString());
			*Destination.Single = Node;
		}
		else
		{
			Destination.Array->Insert(Node, TargetIndex);
		}
	};
	Edit.FindBrokenBindings = [&Context, &Reachable]()
	{
		TArray<TSharedPtr<FJsonValue>> Broken;
		for (const CortexSTCompat::FBindingInfo& Binding : Reachable)
		{
			if (!NodeEditIsAccessible(*Context.EditorData, Binding))
			{
				TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
				Entry->SetNumberField(TEXT("binding_index"), Binding.Index);
				Entry->SetObjectField(TEXT("source"), NodeEditBindingSide(*Context.EditorData, Binding.Source));
				Entry->SetObjectField(TEXT("target"), NodeEditBindingSide(*Context.EditorData, Binding.Target));
				Broken.Add(MakeShared<FJsonValueObject>(Entry));
			}
		}
		return Broken;
	};

	const FCortexCommandResult Result = CortexSTEdit::Apply(Context, Edit, Data);
	if (Result.bSuccess)
	{
		UE_LOG(LogCortexStateTree, Log, TEXT("Moved StateTree node %s in %s"), *NodeEditGuid(NodeId), *Context.AssetPath);
	}
	return Result;
}
