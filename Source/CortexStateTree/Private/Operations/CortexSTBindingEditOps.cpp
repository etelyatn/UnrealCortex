#include "Operations/CortexSTBindingEditOps.h"

#include "CortexCommandRouter.h"
#include "CortexSTCompat.h"
#include "CortexSTNodeLocator.h"
#include "CortexSTTypes.h"
#include "CortexStateTreeModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Operations/CortexSTBindingOps.h"
#include "Operations/CortexSTEditApply.h"
#include "StateTree.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeSchema.h"
#include "StateTreeState.h"

#if CORTEXST_HAS_NODE_BINDINGS
#include "StateTreeAnyEnum.h"
#include "StateTreeDelegate.h"
#include "StateTreeEditorPropertyBindings.h"
#include "StateTreeNodeBase.h"
#include "StateTreePropertyRef.h"
#include "StateTreePropertyRefHelpers.h"
#include "StateTreeTypes.h"

namespace
{
FString BindEditGuid(const FGuid& Guid)
{
	return Guid.ToString(EGuidFormats::DigitsWithHyphens);
}

FCortexCommandResult BindEditInvalid(const FString& Message)
{
	return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
}

// ---------------------------------------------------------------------------------------------------------------------
// Endpoints and diagnostics
// ---------------------------------------------------------------------------------------------------------------------

/** One resolved side of a planned binding. */
struct FBindEnd
{
	FGuid StructId;
	/** Canonical path: property FNames and instance structs as the engine stores them. */
	FPropertyBindingPath Path;
	TArray<FPropertyBindingPathIndirection> Indirections;
	FPropertyBindingDataView View;
	/** The node that owns StructId, when a node does. */
	FCortexSTNodeLocation Node;
	bool bNodeStruct = false;

	const FProperty* Leaf() const { return Indirections.IsEmpty() ? nullptr : Indirections.Last().GetProperty(); }
};

/** The path text get_node_bindings reports for a stored path (property names, not display names). */
FString BindEditPathText(const FPropertyBindingPath& Path)
{
	FString Text;
	for (const FPropertyBindingPathSegment& Segment : Path.GetSegments())
	{
		if (!Text.IsEmpty())
		{
			Text += TEXT('.');
		}
		Text += Segment.GetName().ToString();
		if (Segment.GetArrayIndex() != INDEX_NONE)
		{
			Text += FString::Printf(TEXT("[%d]"), Segment.GetArrayIndex());
		}
	}
	return Text;
}

TArray<TSharedPtr<FJsonValue>> BindEditStrings(const TArray<FString>& Values)
{
	TArray<TSharedPtr<FJsonValue>> Result;
	for (const FString& Value : Values)
	{
		Result.Add(MakeShared<FJsonValueString>(Value));
	}
	return Result;
}

/** The same structured diagnostics for both sides. */
FCortexCommandResult BindEditSideError(
	const FString& Code,
	const TCHAR* Side,
	const FString& Path,
	const FGuid& StructId,
	const FString& Reason,
	const TArray<FString>& Available = TArray<FString>())
{
	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetStringField(TEXT("side"), Side);
	Details->SetStringField(TEXT("path"), Path);
	if (StructId.IsValid())
	{
		Details->SetStringField(TEXT("struct_id"), BindEditGuid(StructId));
	}
	Details->SetStringField(TEXT("reason"), Reason);
	if (!Available.IsEmpty())
	{
		Details->SetArrayField(TEXT("available"), BindEditStrings(Available));
	}
	return FCortexCommandRouter::Error(Code, FString::Printf(TEXT("Binding %s '%s': %s"), Side, *Path, *Reason), Details);
}

/** Property names at the deepest level of Path that still resolves. */
TArray<FString> BindEditAvailable(const FPropertyBindingDataView View, const FPropertyBindingPath& Path)
{
	const UStruct* Level = View.GetStruct();
	for (int32 Count = Path.NumSegments() - 1; Count > 0; --Count)
	{
		FPropertyBindingPath Prefix(Path.GetStructID());
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Prefix.AddPathSegment(Path.GetSegment(Index));
		}
		TArray<FPropertyBindingPathIndirection> Indirections;
		if (!Prefix.ResolveIndirectionsWithValue(View, Indirections) || Indirections.IsEmpty())
		{
			continue;
		}
		const FProperty* Property = Indirections.Last().GetProperty();
		if (const FStructProperty* Struct = CastField<FStructProperty>(Property))
		{
			Level = Struct->Struct;
		}
		else if (const FObjectPropertyBase* Object = CastField<FObjectPropertyBase>(Property))
		{
			Level = Object->PropertyClass;
		}
		else
		{
			Level = nullptr;
		}
		break;
	}

	TArray<FString> Names;
	if (Level != nullptr)
	{
		for (TFieldIterator<FProperty> It(Level); It; ++It)
		{
			if (It->HasAnyPropertyFlags(CPF_Edit | CPF_BlueprintVisible))
			{
				Names.Add(It->GetName());
			}
		}
	}
	return Names;
}

/**
 * Every segment is Name or Name[digits] and short enough for an FName. The engine's parser ignores trailing text in an index and
 * asserts on a name of NAME_SIZE characters.
 */
bool BindEditCheckSyntax(const TCHAR* Side, const FString& PathText, FCortexCommandResult& OutError)
{
	if (PathText.IsEmpty())
	{
		return true;
	}
	TArray<FString> Segments;
	PathText.ParseIntoArray(Segments, TEXT("."), /*InCullEmpty=*/false);
	for (const FString& Segment : Segments)
	{
		int32 Open = INDEX_NONE;
		const bool bIndexed = Segment.FindChar(TEXT('['), Open);
		const FString Name = bIndexed ? Segment.Left(Open) : Segment;
		bool bValid = !Name.IsEmpty() && Name.Len() < NAME_SIZE && !Name.Contains(TEXT("]"));
		if (bValid && bIndexed)
		{
			const FString Index = Segment.Mid(Open + 1, Segment.Len() - Open - 2);
			bValid = Segment.EndsWith(TEXT("]")) && !Index.IsEmpty() && Index.Len() < 10;
			for (const TCHAR Character : Index)
			{
				bValid &= FChar::IsDigit(Character);
			}
		}
		if (!bValid)
		{
			OutError = BindEditSideError(CortexErrorCodes::InvalidPropertyPath, Side, PathText.Left(256), FGuid(), TEXT("The path is malformed"));
			return false;
		}
	}
	return true;
}

bool BindEditIsStruct(const FProperty* Property, const UScriptStruct* Base)
{
	const FStructProperty* Struct = CastField<FStructProperty>(Property);
	return Struct != nullptr && Struct->Struct != nullptr && Struct->Struct->IsChildOf(Base);
}

/**
 * True when the path indexes or continues past an FInstancedStructContainer. The engine's resolver asserts instead of failing on
 * such a path, so it is checked level by level before the whole path is resolved.
 */
bool BindEditEntersStructContainer(const FPropertyBindingDataView View, const FPropertyBindingPath& Path)
{
	for (int32 Count = 1; Count <= Path.NumSegments(); ++Count)
	{
		FPropertyBindingPath Prefix(Path.GetStructID());
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Prefix.AddPathSegment(Path.GetSegment(Index));
		}
		const int32 ArrayIndex = Prefix.GetSegment(Count - 1).GetArrayIndex();
		Prefix.GetMutableSegments()[Count - 1].SetArrayIndex(INDEX_NONE);
		TArray<FPropertyBindingPathIndirection> Indirections;
		// Redirects as in the real resolve: an old name may lead into a container.
		if (!Prefix.ResolveIndirectionsWithValue(View, Indirections, /*OutError=*/nullptr, /*bHandleRedirects=*/true) || Indirections.IsEmpty())
		{
			return false;
		}
		const FProperty* Property = Indirections.Last().GetProperty();
		const bool bContinues = Count < Path.NumSegments();
		if (BindEditIsStruct(Property, FInstancedStructContainer::StaticStruct()) && (bContinues || ArrayIndex != INDEX_NONE))
		{
			return true;
		}
		const FArrayProperty* Array = CastField<FArrayProperty>(Property);
		if (Array != nullptr && bContinues && ArrayIndex != INDEX_NONE
			&& BindEditIsStruct(Array->Inner, FInstancedStructContainer::StaticStruct()))
		{
			return true;
		}
	}
	return false;
}

/** Fills End.Indirections and rewrites End.Path to the names the engine stores, so one property has one path. */
bool BindEditResolve(FBindEnd& End, const TCHAR* Side, const FString& PathText, FCortexCommandResult& OutError)
{
	if (BindEditEntersStructContainer(End.View, End.Path))
	{
		OutError = BindEditSideError(CortexErrorCodes::InvalidPropertyPath, Side, PathText, End.StructId,
			TEXT("Elements of an instanced struct container cannot be bound"));
		return false;
	}
	FString Error;
	if (!End.Path.ResolveIndirectionsWithValue(End.View, End.Indirections, &Error, /*bHandleRedirects=*/true))
	{
		OutError = BindEditSideError(CortexErrorCodes::InvalidPropertyPath, Side, PathText, End.StructId, Error,
			BindEditAvailable(End.View, End.Path));
		return false;
	}
	End.Path.UpdateSegmentsFromValue(End.View);
	int32 PreviousSegment = INDEX_NONE;
	for (const FPropertyBindingPathIndirection& Indirection : End.Indirections)
	{
		const int32 SegmentIndex = Indirection.GetPathSegmentIndex();
		const FProperty* Property = Indirection.GetProperty();
		if (Property != nullptr && SegmentIndex >= 0 && SegmentIndex < End.Path.NumSegments())
		{
			FPropertyBindingPathSegment& Segment = End.Path.GetMutableSegments()[SegmentIndex];
			// The engine accepts [0] on a scalar, which would give one property a second path.
			if (SegmentIndex != PreviousSegment && Segment.GetArrayIndex() != INDEX_NONE
				&& !Property->IsA<FArrayProperty>() && Property->ArrayDim == 1)
			{
				OutError = BindEditSideError(CortexErrorCodes::InvalidPropertyPath, Side, PathText, End.StructId,
					FString::Printf(TEXT("'%s' is not an array"), *Property->GetName()));
				return false;
			}
			// An unindexed static array resolves as element 0, another second path.
			if (SegmentIndex < End.Path.NumSegments() - 1 && Segment.GetArrayIndex() == INDEX_NONE && Property->ArrayDim > 1)
			{
				OutError = BindEditSideError(CortexErrorCodes::InvalidPropertyPath, Side, PathText, End.StructId,
					FString::Printf(TEXT("'%s' is a static array: name one element"), *Property->GetName()));
				return false;
			}
			Segment.SetName(Property->GetFName());
		}
		PreviousSegment = SegmentIndex;
	}
	return true;
}

/** Struct, bool, name, object and promoted copies move a single element, so a whole static array is never bound. */
bool BindEditIsWholeStaticArray(const FBindEnd& End)
{
	return End.Leaf() != nullptr && End.Leaf()->ArrayDim > 1 && End.Path.GetSegments().Last().GetArrayIndex() == INDEX_NONE;
}

/** Sets End.Path from text. An empty path is left empty. */
bool BindEditParsePath(FBindEnd& End, const TCHAR* Side, const FString& PathText, FCortexCommandResult& OutError)
{
	End.Path = FPropertyBindingPath(End.StructId);
	if (!End.Path.FromString(PathText))
	{
		OutError = BindEditSideError(CortexErrorCodes::InvalidPropertyPath, Side, PathText, End.StructId, TEXT("The path is malformed"));
		return false;
	}
	return true;
}

/** The node an editor or node-struct ID belongs to. */
bool BindEditFindOwnerNode(const FCortexSTAssetContext& Context, const FGuid& StructId, FCortexSTNodeLocation& Out)
{
	TArray<FCortexSTNodeLocation> Nodes;
	CortexST::CollectEditorNodes(Context, Nodes);
	for (const FCortexSTNodeLocation& Location : Nodes)
	{
		if (Location.Node->ID == StructId || CortexSTCompat::GetNodeDefinitionId(*Location.Node) == StructId)
		{
			Out = Location;
			return true;
		}
	}
	return false;
}

bool BindEditFindTransition(const FCortexSTAssetContext& Context, const FGuid& TransitionId, UStateTreeState*& OutState, FStateTreeTransition*& OutTransition)
{
	TArray<FCortexSTStateRef> States;
	CortexST::CollectAllStates(Context, States);
	for (const FCortexSTStateRef& Ref : States)
	{
		for (FStateTreeTransition& Transition : Ref.State->Transitions)
		{
			if (Transition.ID == TransitionId)
			{
				OutState = Ref.State;
				OutTransition = &Transition;
				return true;
			}
		}
	}
	return false;
}

/** Rejects any field of an endpoint object that does not belong to it, so a selector is never silently ignored. */
bool BindEditCheckFields(const TSharedPtr<FJsonObject>& Object, const TCHAR* What, std::initializer_list<const TCHAR*> Allowed, FCortexCommandResult& OutError)
{
	for (const auto& Field : Object->Values)
	{
		const FString Name(Field.Key);
		bool bAllowed = false;
		for (const TCHAR* Candidate : Allowed)
		{
			bAllowed |= Name == Candidate;
		}
		if (!bAllowed)
		{
			OutError = BindEditInvalid(FString::Printf(TEXT("%s does not take the field '%s'"), What, *Name));
			return false;
		}
	}
	return true;
}

bool BindEditReadGuid(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, FGuid& OutGuid, FCortexCommandResult& OutError)
{
	FString Text;
	if (!CortexSTEdit::ReadString(Object, Field, Text, OutError))
	{
		return false;
	}
	if (!FGuid::Parse(Text, OutGuid) || !OutGuid.IsValid())
	{
		OutError = BindEditInvalid(FString::Printf(TEXT("%s must be a GUID"), Field));
		return false;
	}
	return true;
}

/**
 * Resolves PathText on a node: struct_part when given, otherwise the instance data unless only the node struct has the first
 * member. Sets End.StructId to the matching binding ID of the node.
 */
bool BindEditResolveNode(
	const FCortexSTAssetContext& Context,
	const TSharedPtr<FJsonObject>& Object,
	const TCHAR* Side,
	const FString& PathText,
	FBindEnd& End,
	FCortexCommandResult& OutError)
{
	FGuid NodeId;
	if (!BindEditReadGuid(Object, TEXT("node_id"), NodeId, OutError))
	{
		return false;
	}
	if (!CortexST::FindEditorNode(Context, NodeId, End.Node))
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("side"), Side);
		Details->SetStringField(TEXT("node_id"), BindEditGuid(NodeId));
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::NodeNotFound, TEXT("StateTree node not found"), Details);
		return false;
	}

	FString Part;
	if (!CortexSTEdit::ReadString(Object, TEXT("struct_part"), Part, OutError))
	{
		return false;
	}
	if (!Part.IsEmpty() && Part != TEXT("instance") && Part != TEXT("node_struct"))
	{
		OutError = BindEditInvalid(TEXT("struct_part must be instance or node_struct"));
		return false;
	}

	const FGuid DefinitionId = CortexSTCompat::GetNodeDefinitionId(*End.Node.Node);
	End.bNodeStruct = Part == TEXT("node_struct");
	if (Part.IsEmpty() && !PathText.IsEmpty())
	{
		FPropertyBindingPath Probe;
		const FStateTreeDataView Instance = End.Node.Node->GetInstance();
		const UScriptStruct* NodeStruct = End.Node.Node->Node.GetScriptStruct();
		if (Probe.FromString(PathText) && !Probe.IsPathEmpty() && Instance.GetStruct() != nullptr && NodeStruct != nullptr)
		{
			const FName First = Probe.GetSegment(0).GetName();
			End.bNodeStruct = Instance.GetStruct()->FindPropertyByName(First) == nullptr && NodeStruct->FindPropertyByName(First) != nullptr;
		}
	}
	End.StructId = End.bNodeStruct ? DefinitionId : NodeId;
	if (!Context.EditorData->GetBindingDataViewByID(End.StructId, End.View))
	{
		OutError = BindEditSideError(CortexErrorCodes::InvalidPropertyPath, Side, PathText, End.StructId,
			TEXT("The node has no bindable data"));
		return false;
	}
	return true;
}

bool BindEditIsListener(const FProperty* Property)
{
	return BindEditIsStruct(Property, FStateTreeDelegateListener::StaticStruct())
		|| BindEditIsStruct(Property, FStateTreeTransitionDelegateListener::StaticStruct());
}

// ---------------------------------------------------------------------------------------------------------------------
// Target and source
// ---------------------------------------------------------------------------------------------------------------------

struct FBindTarget
{
	FBindEnd End;
	UStateTreeState* OwnerState = nullptr;
};

bool BindEditReadTarget(const FCortexSTAssetContext& Context, const TSharedPtr<FJsonObject>& Object, FBindTarget& Out, FCortexCommandResult& OutError)
{
	if (!BindEditCheckFields(Object, TEXT("target"), { TEXT("node_id"), TEXT("transition_id"), TEXT("property_path"), TEXT("struct_part") }, OutError))
	{
		return false;
	}
	FString PathText;
	if (!CortexSTEdit::ReadString(Object, TEXT("property_path"), PathText, OutError)
		|| !BindEditCheckSyntax(TEXT("target"), PathText, OutError))
	{
		return false;
	}
	if (PathText.IsEmpty())
	{
		OutError = BindEditInvalid(TEXT("target.property_path is required"));
		return false;
	}
	const bool bNode = Object->HasField(TEXT("node_id"));
	if (bNode == Object->HasField(TEXT("transition_id")))
	{
		OutError = BindEditInvalid(TEXT("target needs exactly one of node_id or transition_id"));
		return false;
	}

	if (bNode)
	{
		if (!BindEditResolveNode(Context, Object, TEXT("target"), PathText, Out.End, OutError))
		{
			return false;
		}
		Out.OwnerState = Out.End.Node.OwnerState;
	}
	else
	{
		FGuid TransitionId;
		FStateTreeTransition* Transition = nullptr;
		if (!BindEditReadGuid(Object, TEXT("transition_id"), TransitionId, OutError))
		{
			return false;
		}
		if (Object->HasField(TEXT("struct_part")))
		{
			OutError = BindEditInvalid(TEXT("target.struct_part applies to node_id only"));
			return false;
		}
		if (!BindEditFindTransition(Context, TransitionId, Out.OwnerState, Transition))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::StateTreeTransitionNotFound, TEXT("StateTree transition not found"));
			return false;
		}
		Out.End.StructId = TransitionId;
		if (PathText != TEXT("DelegateListener"))
		{
			OutError = BindEditSideError(CortexErrorCodes::InvalidOperation, TEXT("target"), PathText, TransitionId,
				TEXT("A transition only takes a binding on DelegateListener"));
			return false;
		}
		if (!EnumHasAnyFlags(Transition->Trigger, EStateTreeTransitionTrigger::OnDelegate))
		{
			OutError = BindEditSideError(CortexErrorCodes::InvalidOperation, TEXT("target"), PathText, TransitionId,
				TEXT("The transition trigger must be OnDelegate (statetree.set_transition_properties)"));
			return false;
		}
		if (!Context.EditorData->GetBindingDataViewByID(TransitionId, Out.End.View))
		{
			OutError = BindEditSideError(CortexErrorCodes::InvalidPropertyPath, TEXT("target"), PathText, TransitionId,
				TEXT("The transition has no bindable data"));
			return false;
		}
	}

	if (!BindEditParsePath(Out.End, TEXT("target"), PathText, OutError)
		|| !BindEditResolve(Out.End, TEXT("target"), PathText, OutError))
	{
		return false;
	}

	const auto Refuse = [&OutError, &Out, &PathText](const TCHAR* Reason)
	{
		OutError = BindEditSideError(CortexErrorCodes::InvalidOperation, TEXT("target"), PathText, Out.End.StructId, Reason);
		return false;
	};

	// The editor's rule (FStateTreeBindingExtension::CanBindToProperty) plus the compiler's node-struct rule.
	const FProperty* Root = Out.End.Indirections[0].GetProperty();
	const FProperty* Leaf = Out.End.Leaf();
	if (Out.End.bNodeStruct && !BindEditIsListener(Leaf) && !BindEditIsStruct(Leaf, FStateTreePropertyRef::StaticStruct()))
	{
		return Refuse(TEXT("A node-struct member can only be bound when it is a delegate listener or property reference"));
	}
	const EStateTreePropertyUsage Usage = UE::StateTree::GetUsageFromMetaData(Root);
	if (Usage == EStateTreePropertyUsage::Output)
	{
		return Refuse(TEXT("Output properties are not binding targets"));
	}
	if ((Usage == EStateTreePropertyUsage::Input || Usage == EStateTreePropertyUsage::Context) && Out.End.Path.NumSegments() > 1)
	{
		return Refuse(TEXT("Input and Context properties bind only as a whole"));
	}
	for (int32 Index = 0; Index < Out.End.Indirections.Num(); ++Index)
	{
		const FPropertyBindingPathIndirection& Indirection = Out.End.Indirections[Index];
		const FProperty* Property = Indirection.GetProperty();
		// By position: a self-referencing class repeats one property along a path.
		const bool bLeaf = Index == Out.End.Indirections.Num() - 1;
		// An array element's inner property carries no edit flags of its own.
		if (Property->GetOwner<UStruct>() != nullptr && !Property->HasAnyPropertyFlags(CPF_Edit))
		{
			return Refuse(TEXT("The property is not editable"));
		}
		if (!bLeaf && (BindEditIsListener(Property)
			|| BindEditIsStruct(Property, FStateTreeDelegateDispatcher::StaticStruct())
			|| BindEditIsStruct(Property, FStateTreePropertyRef::StaticStruct())))
		{
			return Refuse(TEXT("Members of a delegate or property reference cannot be bound"));
		}
		// The copy follows object pointers, so only an instanced object the node owns may be written into.
		const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property);
		if (!bLeaf && ObjectProperty != nullptr && (!Property->HasAnyPropertyFlags(CPF_InstancedReference)
			|| ObjectProperty->GetObjectPropertyValue(Indirection.GetPropertyAddress()) == nullptr))
		{
			return Refuse(TEXT("Only members of a set, instanced object can be bound"));
		}
	}
	return true;
}

struct FBindSource
{
	FBindEnd End;
	FString Kind;
	TOptional<UE::StateTree::ETaskCompletionCondition> Completion;
	FString PathText;
};

bool BindEditReadSource(const FCortexSTAssetContext& Context, const TSharedPtr<FJsonObject>& Object, FBindSource& Out, FCortexCommandResult& OutError)
{
	if (!CortexSTEdit::ReadString(Object, TEXT("kind"), Out.Kind, OutError)
		|| !CortexSTEdit::ReadString(Object, TEXT("property_path"), Out.PathText, OutError)
		|| !BindEditCheckSyntax(TEXT("source"), Out.PathText, OutError))
	{
		return false;
	}

	if (Out.Kind == TEXT("node"))
	{
		FString Completion;
		if (!BindEditCheckFields(Object, TEXT("a node source"), { TEXT("kind"), TEXT("node_id"), TEXT("struct_part"), TEXT("property_path"), TEXT("completion") }, OutError)
			|| !CortexSTEdit::ReadString(Object, TEXT("completion"), Completion, OutError))
		{
			return false;
		}
		if (Completion.IsEmpty() == Out.PathText.IsEmpty())
		{
			OutError = BindEditInvalid(TEXT("A node source needs exactly one of property_path or completion"));
			return false;
		}
		if (!BindEditResolveNode(Context, Object, TEXT("source"), Out.PathText, Out.End, OutError))
		{
			return false;
		}
		if (!Completion.IsEmpty())
		{
			if (Completion == TEXT("Succeeds"))
			{
				Out.Completion = UE::StateTree::ETaskCompletionCondition::Succeeds;
			}
			else if (Completion == TEXT("Fails"))
			{
				Out.Completion = UE::StateTree::ETaskCompletionCondition::Fails;
			}
			else if (Completion == TEXT("Completes"))
			{
				Out.Completion = UE::StateTree::ETaskCompletionCondition::Completes;
			}
			else
			{
				OutError = BindEditInvalid(TEXT("completion must be Succeeds, Fails or Completes"));
				return false;
			}
			const ECortexSTNodeSlot Slot = Out.End.Node.Slot;
			if (Slot != ECortexSTNodeSlot::Task && Slot != ECortexSTNodeSlot::SingleTask && Slot != ECortexSTNodeSlot::GlobalTask)
			{
				OutError = BindEditSideError(CortexErrorCodes::InvalidOperation, TEXT("source"), FString(), Out.End.Node.Node->ID,
					TEXT("Only tasks report completion"));
				return false;
			}
			// Task completion is addressed by the node-struct ID with an empty path.
			Out.End.StructId = CortexSTCompat::GetNodeDefinitionId(*Out.End.Node.Node);
			Out.End.Path = FPropertyBindingPath(Out.End.StructId);
			return true;
		}
	}
	else if (Out.Kind == TEXT("state_parameter"))
	{
		FString StateId;
		FString StatePath;
		if (!BindEditCheckFields(Object, TEXT("a state_parameter source"), { TEXT("kind"), TEXT("state_id"), TEXT("state_path"), TEXT("property_path") }, OutError)
			|| !CortexSTEdit::ReadString(Object, TEXT("state_id"), StateId, OutError)
			|| !CortexSTEdit::ReadString(Object, TEXT("state_path"), StatePath, OutError))
		{
			return false;
		}
		// ResolveState falls back to the first state when neither selector is set.
		if (StateId.IsEmpty() && StatePath.IsEmpty())
		{
			OutError = BindEditInvalid(TEXT("A state_parameter source needs state_id or state_path"));
			return false;
		}
		FCortexSTStateRef State;
		if (!CortexST::ResolveState(Context, Object, State, OutError))
		{
			return false;
		}
		Out.End.StructId = State.State->Parameters.ID;
	}
	else if (Out.Kind == TEXT("tree_parameter"))
	{
		if (!BindEditCheckFields(Object, TEXT("a tree_parameter source"), { TEXT("kind"), TEXT("property_path") }, OutError))
		{
			return false;
		}
		Out.End.StructId = Context.EditorData->GetRootParametersGuid();
	}
	else if (Out.Kind == TEXT("context"))
	{
		FString Name;
		if (!BindEditCheckFields(Object, TEXT("a context source"), { TEXT("kind"), TEXT("context_name"), TEXT("property_path") }, OutError)
			|| !CortexSTEdit::ReadString(Object, TEXT("context_name"), Name, OutError))
		{
			return false;
		}
		TArray<FString> Names;
		TArray<FGuid> Ids;
		if (Context.EditorData->Schema != nullptr)
		{
			for (const FStateTreeExternalDataDesc& Desc : Context.EditorData->Schema->GetContextDataDescs())
			{
				if (Desc.Struct != nullptr)
				{
					Names.Add(Desc.Name.ToString());
					Ids.Add(Desc.ID);
				}
			}
		}
		const int32 Index = Name.IsEmpty() ? (Names.Num() == 1 ? 0 : INDEX_NONE) : Names.IndexOfByKey(Name);
		if (Index == INDEX_NONE)
		{
			OutError = BindEditSideError(CortexErrorCodes::InvalidPropertyPath, TEXT("source"), Out.PathText, FGuid(),
				Name.IsEmpty() ? FString(TEXT("context_name is required: the schema does not declare exactly one context"))
					: FString::Printf(TEXT("The schema declares no context named '%s'"), *Name),
				Names);
			return false;
		}
		Out.End.StructId = Ids[Index];
	}
	else
	{
		OutError = BindEditInvalid(TEXT("source.kind must be node, state_parameter, tree_parameter or context"));
		return false;
	}

	// A context source may name the context object itself; everything else needs a property.
	if (Out.PathText.IsEmpty() && Out.Kind != TEXT("context"))
	{
		OutError = BindEditInvalid(TEXT("source.property_path is required"));
		return false;
	}
	if (Out.Kind != TEXT("node") && !Context.EditorData->GetBindingDataViewByID(Out.End.StructId, Out.End.View))
	{
		OutError = BindEditSideError(CortexErrorCodes::InvalidPropertyPath, TEXT("source"), Out.PathText, Out.End.StructId,
			TEXT("There is no bindable data for this source"));
		return false;
	}
	if (!BindEditParsePath(Out.End, TEXT("source"), Out.PathText, OutError))
	{
		return false;
	}
	if (Out.PathText.IsEmpty())
	{
		return true;
	}
	if (!BindEditResolve(Out.End, TEXT("source"), Out.PathText, OutError))
	{
		return false;
	}
	// The compiler reads a node struct only for delegates and property references (IsNodeStructEligibleForBinding).
	if (Out.End.bNodeStruct && !BindEditIsStruct(Out.End.Leaf(), FStateTreeDelegateDispatcher::StaticStruct())
		&& !BindEditIsStruct(Out.End.Leaf(), FStateTreePropertyRef::StaticStruct()))
	{
		OutError = BindEditSideError(CortexErrorCodes::InvalidOperation, TEXT("source"), Out.PathText, Out.End.StructId,
			TEXT("A node-struct member can only be a source when it is a delegate dispatcher or property reference"));
		return false;
	}
	for (const FPropertyBindingPathIndirection& Indirection : Out.End.Indirections)
	{
		const FProperty* Property = Indirection.GetProperty();
		if (Property->GetOwner<UStruct>() != nullptr && !Property->HasAnyPropertyFlags(CPF_Edit | CPF_BlueprintVisible))
		{
			OutError = BindEditSideError(CortexErrorCodes::InvalidOperation, TEXT("source"), Out.PathText, Out.End.StructId,
				TEXT("The property is neither editable nor Blueprint visible"));
			return false;
		}
	}
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Compatibility (the editor's FStateTreeBindingExtension rules)
// ---------------------------------------------------------------------------------------------------------------------

/** Empty when the source may feed the target. */
FString BindEditIncompatibility(const FCortexSTAssetContext& Context, const FBindTarget& Target, const FBindSource& Source)
{
	const FProperty* TargetProperty = Target.End.Leaf();
	const FProperty* SourceProperty = Source.End.Leaf();
	if (BindEditIsWholeStaticArray(Source.End) || BindEditIsWholeStaticArray(Target.End))
	{
		return TEXT("A static array binds one element at a time");
	}
	const bool bListener = BindEditIsListener(TargetProperty);
	const bool bDispatcher = Source.Completion.IsSet() || BindEditIsStruct(SourceProperty, FStateTreeDelegateDispatcher::StaticStruct());
	if (bListener || bDispatcher)
	{
		return bListener && bDispatcher ? FString() : FString(TEXT("A delegate listener takes a dispatcher, and a dispatcher feeds only listeners"));
	}

	if (SourceProperty == nullptr)
	{
		// The context object or struct itself.
		const UStruct* SourceStruct = Source.End.View.GetStruct();
		const FStructProperty* TargetStruct = CastField<FStructProperty>(TargetProperty);
		const FObjectPropertyBase* TargetObject = CastField<FObjectPropertyBase>(TargetProperty);
		if ((TargetStruct != nullptr && TargetStruct->Struct == SourceStruct)
			|| (TargetObject != nullptr && SourceStruct != nullptr && SourceStruct->IsChildOf(TargetObject->PropertyClass)))
		{
			return FString();
		}
		return FString::Printf(TEXT("The context %s does not fit the target type %s"),
			*GetNameSafe(SourceStruct), *TargetProperty->GetCPPType());
	}

	const FString Mismatch = FString::Printf(TEXT("Source type %s cannot be copied to target type %s"),
		*SourceProperty->GetCPPType(), *TargetProperty->GetCPPType());
	const FStructProperty* TargetStruct = CastField<FStructProperty>(TargetProperty);
	const FStructProperty* SourceStruct = CastField<FStructProperty>(SourceProperty);
	if (BindEditIsStruct(TargetProperty, FStateTreePropertyRef::StaticStruct()))
	{
		TInstancedStruct<FPropertyBindingBindableStructDescriptor> Descriptor;
		const FStateTreeBindableStructDesc* Desc = Context.EditorData->GetBindableStructByID(Source.End.StructId, Descriptor)
			? Descriptor.GetPtr<FStateTreeBindableStructDesc>() : nullptr;
		const bool bFits = Desc != nullptr
			&& UE::StateTree::PropertyRefHelpers::IsPropertyAccessibleForPropertyRef(Source.End.Indirections, *Desc)
			&& UE::StateTree::PropertyRefHelpers::IsPropertyRefCompatibleWithProperty(*TargetProperty, *SourceProperty,
				Target.End.Indirections.Last().GetPropertyAddress(), Source.End.Indirections.Last().GetPropertyAddress());
		return bFits ? FString() : Mismatch;
	}
	if (TargetStruct != nullptr && TargetStruct->Struct == FStateTreeAnyEnum::StaticStruct())
	{
		const UEnum* Enum = nullptr;
		if (const FByteProperty* Byte = CastField<FByteProperty>(SourceProperty))
		{
			Enum = Byte->GetIntPropertyEnum();
		}
		else if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(SourceProperty))
		{
			Enum = EnumProperty->GetEnum();
		}
		if (Enum != nullptr)
		{
			const FStateTreeAnyEnum* Value = static_cast<const FStateTreeAnyEnum*>(Target.End.Indirections.Last().GetPropertyAddress());
			const bool bFits = TargetProperty->HasMetaData(TEXT("AllowAnyBinding")) || (Value != nullptr && Value->Enum == Enum);
			return bFits ? FString() : Mismatch;
		}
	}
	if (TargetStruct != nullptr && TargetStruct->Struct == FStateTreeStructRef::StaticStruct() && SourceStruct != nullptr)
	{
		const UScriptStruct* TargetBase = UClass::TryFindTypeSlow<UScriptStruct>(TargetProperty->GetMetaData(TEXT("BaseStruct")));
		const UScriptStruct* SourceBase = SourceStruct->Struct == FStateTreeStructRef::StaticStruct()
			? UClass::TryFindTypeSlow<UScriptStruct>(SourceProperty->GetMetaData(TEXT("BaseStruct")))
			: SourceStruct->Struct.Get();
		return TargetBase != nullptr && SourceBase != nullptr && SourceBase->IsChildOf(TargetBase) ? FString() : Mismatch;
	}
	return UE::PropertyBinding::GetPropertyCompatibility(SourceProperty, TargetProperty) != UE::PropertyBinding::EPropertyCompatibility::Incompatible
		? FString() : Mismatch;
}

// ---------------------------------------------------------------------------------------------------------------------
// Stored bindings
// ---------------------------------------------------------------------------------------------------------------------

TArray<CortexSTCompat::FBindingInfo> BindEditReadAll(const UStateTreeEditorData& EditorData)
{
	TArray<CortexSTCompat::FBindingInfo> All;
	const int32 Count = CortexSTCompat::GetEditorBindingCount(EditorData);
	All.Reserve(Count);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		CortexSTCompat::ReadEditorBinding(EditorData, Index, All.AddDefaulted_GetRef());
	}
	return All;
}

/** Adds to Removed the inputs of the property functions owned by the bindings already in it, transitively. */
TArray<TSharedPtr<FJsonValue>> BindEditAddFunctionInputs(const TArray<CortexSTCompat::FBindingInfo>& All, TSet<int32>& Removed)
{
	TArray<TSharedPtr<FJsonValue>> Inputs;
	TSet<FGuid> FunctionIds;
	for (const int32 Index : Removed)
	{
		FunctionIds.Add(All[Index].FunctionNodeID);
		FunctionIds.Add(All[Index].FunctionNodeDefinitionID);
	}
	FunctionIds.Remove(FGuid());
	bool bGrew = !FunctionIds.IsEmpty();
	while (bGrew)
	{
		bGrew = false;
		for (const CortexSTCompat::FBindingInfo& Info : All)
		{
			if (!Removed.Contains(Info.Index) && FunctionIds.Contains(Info.Target.StructID))
			{
				Removed.Add(Info.Index);
				Inputs.Add(MakeShared<FJsonValueString>(FCortexSTBindingOps::MakeBindingId(Info.Target.StructID, Info.Target.Path)));
				if (Info.FunctionNodeID.IsValid())
				{
					FunctionIds.Add(Info.FunctionNodeID);
					FunctionIds.Add(Info.FunctionNodeDefinitionID);
				}
				bGrew = true;
			}
		}
	}
	return Inputs;
}

/** What the Details panel does after a binding change: the node reacts (enum types follow the binding) and editors refresh. */
void BindEditNotify(UStateTreeEditorData& EditorData, FStateTreeEditorNode* Node, const FPropertyBindingPath& Source, const FPropertyBindingPath& Target)
{
	if (Node != nullptr && Target.GetStructID() == Node->ID)
	{
		FStateTreeNodeBase* Base = Node->Node.GetMutablePtr<FStateTreeNodeBase>();
		const FStateTreeDataView Instance = Node->GetInstance();
		if (Base != nullptr && Instance.IsValid())
		{
			const FStateTreeBindingLookup Lookup(&EditorData);
			Base->OnBindingChanged(Node->ID, Instance, Source, Target, Lookup);
		}
	}
	EditorData.OnPropertyBindingChanged(Source, Target);
}

void BindEditSetCommonFields(const FCortexSTAssetContext& Context, FJsonObject& Data, const bool bDryRun, const FString& BindingId, const TArray<TSharedPtr<FJsonValue>>& FunctionInputs)
{
	Data.SetStringField(TEXT("asset_path"), Context.AssetPath);
	Data.SetBoolField(TEXT("dry_run"), bDryRun);
	Data.SetStringField(TEXT("binding_id"), BindingId);
	Data.SetArrayField(TEXT("removed_function_inputs"), FunctionInputs);
	// Binding changes never call ReallocInstanceData.
	Data.SetBoolField(TEXT("instance_data_reallocation"), false);
}

/** The source must be visible to the target and fit it. */
bool BindEditCheckPair(const FCortexSTAssetContext& Context, const FBindTarget& Target, const FBindSource& Source, FCortexCommandResult& OutError)
{
	const FString SourcePath = BindEditPathText(Source.End.Path);
	if (!CortexSTCompat::GetAccessibleStructIds(*Context.EditorData, Target.End.StructId).Contains(Source.End.StructId))
	{
		OutError = BindEditSideError(CortexErrorCodes::InvalidOperation, TEXT("source"), SourcePath, Source.End.StructId,
			TEXT("The source is not accessible to the target (it is not updated before it in every execution path)"));
		return false;
	}
	if (const FString Reason = BindEditIncompatibility(Context, Target, Source); !Reason.IsEmpty())
	{
		OutError = BindEditSideError(CortexErrorCodes::TypeMismatch, TEXT("source"), SourcePath, Source.End.StructId, Reason);
		return false;
	}
	if (BindEditIsListener(Target.End.Leaf()) && Source.Kind != TEXT("node"))
	{
		OutError = BindEditSideError(CortexErrorCodes::InvalidOperation, TEXT("source"), SourcePath, Source.End.StructId,
			TEXT("The compiler takes delegate dispatchers from nodes only"));
		return false;
	}
	return true;
}

int32 BindEditCountNodes(const FCortexSTAssetContext& Context)
{
	TArray<FCortexSTNodeLocation> Nodes;
	CortexST::CollectEditorNodes(Context, Nodes);
	return Nodes.Num();
}
}
#endif

FCortexCommandResult FCortexSTBindingEditOps::AddBinding(const TSharedPtr<FJsonObject>& Params)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	return FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, TEXT("StateTree binding authoring needs Unreal Engine 5.8 or newer"));
#else
	if (!Params.IsValid())
	{
		return BindEditInvalid(TEXT("Missing parameters"));
	}
	FCortexCommandResult Error;
	FCortexSTAssetContext Context;
	FCortexSTEdit Edit;
	bool bDryRun = false;
	if (!CortexSTEdit::ReadBool(Params, TEXT("dry_run"), bDryRun, Error)
		|| !CortexSTEdit::Open(Params, Context, Edit, Error))
	{
		return Error;
	}
	const TSharedPtr<FJsonObject>* TargetObject = nullptr;
	const TSharedPtr<FJsonObject>* SourceObject = nullptr;
	if (!Params->TryGetObjectField(TEXT("target"), TargetObject) || !Params->TryGetObjectField(TEXT("source"), SourceObject))
	{
		return BindEditInvalid(TEXT("target and source objects are required"));
	}

	FBindTarget Target;
	FBindSource Source;
	if (!BindEditReadTarget(Context, *TargetObject, Target, Error)
		|| !BindEditReadSource(Context, *SourceObject, Source, Error))
	{
		return Error;
	}

	UStateTreeEditorData& EditorData = *Context.EditorData;
	const FString TargetPath = BindEditPathText(Target.End.Path);
	const FString SourcePath = BindEditPathText(Source.End.Path);
	if (!BindEditCheckPair(Context, Target, Source, Error))
	{
		return Error;
	}

	// One binding per exact target; a nested target would make the engine delete one of the two on load.
	const TArray<CortexSTCompat::FBindingInfo> All = BindEditReadAll(EditorData);
	const TConstArrayView<FStateTreePropertyPathBinding> Stored = EditorData.EditorBindings.GetBindings();
	TSet<int32> Removed;
	for (int32 Index = 0; Index < Stored.Num(); ++Index)
	{
		const FPropertyBindingPath& Existing = Stored[Index].GetTargetPath();
		if (Existing.GetStructID() != Target.End.StructId)
		{
			continue;
		}
		if (All[Index].Target.Path == TargetPath)
		{
			Removed.Add(Index);
		}
		else if (Existing.Includes(Target.End.Path) || Target.End.Path.Includes(Existing))
		{
			const FString Conflict = FCortexSTBindingOps::MakeBindingId(Target.End.StructId, All[Index].Target.Path);
			FCortexCommandResult Refusal = BindEditSideError(CortexErrorCodes::InvalidOperation, TEXT("target"), TargetPath, Target.End.StructId,
				FString::Printf(TEXT("It overlaps the bound target of %s; remove that binding first"), *Conflict));
			Refusal.ErrorDetails->SetStringField(TEXT("binding_id"), Conflict);
			return Refusal;
		}
	}

	FStateTreePropertyPathBinding Binding(Source.End.Path, Target.End.Path, /*bInIsOutputBinding=*/false);
	if (Source.Completion.IsSet())
	{
		Binding.SetCompletionBinding(Source.Completion.GetValue());
	}

	const FString BindingId = FCortexSTBindingOps::MakeBindingId(Target.End.StructId, TargetPath);
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	const int32 ReplacedIndex = Removed.IsEmpty() ? INDEX_NONE : *Removed.CreateConstIterator();
	if (ReplacedIndex != INDEX_NONE)
	{
		Data->SetObjectField(TEXT("replaced_binding"), FCortexSTBindingOps::BuildBindingJson(Context, All[ReplacedIndex]));
	}
	const TArray<TSharedPtr<FJsonValue>> FunctionInputs = BindEditAddFunctionInputs(All, Removed);
	BindEditSetCommonFields(Context, *Data, bDryRun, BindingId, FunctionInputs);

	CortexSTCompat::FBindingInfo Planned;
	CortexSTCompat::DescribeBinding(EditorData, Binding, Planned);
	const TSharedPtr<FJsonObject> PlannedJson = FCortexSTBindingOps::BuildBindingJson(Context, Planned);
	const int32 CountAfter = All.Num() - Removed.Num() + 1;
	if (bDryRun)
	{
		PlannedJson->SetField(TEXT("binding_index"), MakeShared<FJsonValueNull>());
	}
	else
	{
		PlannedJson->SetNumberField(TEXT("binding_index"), CountAfter - 1);
	}
	Data->SetStringField(TEXT("kind"), PlannedJson->GetStringField(TEXT("kind")));
	Data->SetStringField(TEXT("source_path"), SourcePath);
	Data->SetStringField(TEXT("target_path"), TargetPath);
	Data->SetObjectField(TEXT("binding"), PlannedJson);
	if (bDryRun)
	{
		return CortexSTEdit::Unapplied(Context, Data);
	}

	FStateTreeEditorNode* TargetNode = Target.End.Node.Node;
	Edit.Label = TEXT("Cortex: Add StateTree binding");
	Edit.States.Add(Target.OwnerState);
	Edit.NodeId = TargetNode != nullptr ? TargetNode->ID : FGuid();
	Edit.NodeCountAfter = BindEditCountNodes(Context);
	Edit.BindingCountAfter = CountAfter;
	Edit.Mutate = [&EditorData, &Removed, &Binding, &Source, &Target, TargetNode]()
	{
		if (!Removed.IsEmpty())
		{
			CortexSTCompat::RemoveEditorBindings(EditorData, Removed);
		}
		EditorData.EditorBindings.AddStateTreeBinding(MoveTemp(Binding));
		BindEditNotify(EditorData, TargetNode, Source.End.Path, Target.End.Path);
	};

	const FCortexCommandResult Result = CortexSTEdit::Apply(Context, Edit, Data);
	if (Result.bSuccess)
	{
		UE_LOG(LogCortexStateTree, Log, TEXT("Added StateTree binding %s in %s"), *BindingId, *Context.AssetPath);
	}
	return Result;
#endif
}

bool FCortexSTBindingEditOps::BindTransitionListener(
	const FCortexSTAssetContext& Context,
	const FGuid& TransitionId,
	const TSharedPtr<FJsonObject>& SourceObject,
	FCortexCommandResult& OutError)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	OutError = FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, TEXT("StateTree binding authoring needs Unreal Engine 5.8 or newer"));
	return false;
#else
	TSharedPtr<FJsonObject> TargetObject = MakeShared<FJsonObject>();
	TargetObject->SetStringField(TEXT("transition_id"), BindEditGuid(TransitionId));
	TargetObject->SetStringField(TEXT("property_path"), TEXT("DelegateListener"));
	FBindTarget Target;
	FBindSource Source;
	if (!BindEditReadTarget(Context, TargetObject, Target, OutError)
		|| !BindEditReadSource(Context, SourceObject, Source, OutError)
		|| !BindEditCheckPair(Context, Target, Source, OutError))
	{
		return false;
	}

	UStateTreeEditorData& EditorData = *Context.EditorData;
	const TConstArrayView<FStateTreePropertyPathBinding> Stored = EditorData.EditorBindings.GetBindings();
	TSet<int32> Replaced;
	for (int32 Index = 0; Index < Stored.Num(); ++Index)
	{
		if (Stored[Index].GetTargetPath().GetStructID() == TransitionId)
		{
			Replaced.Add(Index);
		}
	}
	if (!Replaced.IsEmpty())
	{
		CortexSTCompat::RemoveEditorBindings(EditorData, Replaced);
	}
	FStateTreePropertyPathBinding Binding(Source.End.Path, Target.End.Path, /*bInIsOutputBinding=*/false);
	if (Source.Completion.IsSet())
	{
		Binding.SetCompletionBinding(Source.Completion.GetValue());
	}
	EditorData.EditorBindings.AddStateTreeBinding(MoveTemp(Binding));
	BindEditNotify(EditorData, nullptr, Source.End.Path, Target.End.Path);
	return true;
#endif
}

FCortexCommandResult FCortexSTBindingEditOps::RemoveBinding(const TSharedPtr<FJsonObject>& Params)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	return FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, TEXT("StateTree binding authoring needs Unreal Engine 5.8 or newer"));
#else
	if (!Params.IsValid())
	{
		return BindEditInvalid(TEXT("Missing parameters"));
	}
	FCortexCommandResult Error;
	FCortexSTAssetContext Context;
	FCortexSTEdit Edit;
	bool bDryRun = false;
	FString BindingId;
	if (!CortexSTEdit::ReadBool(Params, TEXT("dry_run"), bDryRun, Error)
		|| !CortexSTEdit::Open(Params, Context, Edit, Error)
		|| !CortexSTEdit::ReadString(Params, TEXT("binding_id"), BindingId, Error))
	{
		return Error;
	}
	FString StructText;
	FString TargetPath;
	FGuid StructId;
	if (!BindingId.Split(TEXT(":"), &StructText, &TargetPath) || !FGuid::Parse(StructText, StructId) || TargetPath.IsEmpty())
	{
		return BindEditInvalid(TEXT("binding_id must be '<target struct GUID>:<target path>' as get_node_bindings reports it"));
	}

	UStateTreeEditorData& EditorData = *Context.EditorData;
	const TArray<CortexSTCompat::FBindingInfo> All = BindEditReadAll(EditorData);
	const int32 Found = All.IndexOfByPredicate([&StructId, &TargetPath](const CortexSTCompat::FBindingInfo& Info)
	{
		return Info.Target.StructID == StructId && Info.Target.Path == TargetPath;
	});

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("removed"), Found != INDEX_NONE);
	TSet<int32> Removed;
	if (Found != INDEX_NONE)
	{
		Removed.Add(Found);
		Data->SetObjectField(TEXT("binding"), FCortexSTBindingOps::BuildBindingJson(Context, All[Found]));
	}
	const TArray<TSharedPtr<FJsonValue>> FunctionInputs = BindEditAddFunctionInputs(All, Removed);
	BindEditSetCommonFields(Context, *Data, bDryRun, BindingId, FunctionInputs);
	// An absent binding with save or compile still goes through Apply, which honours both without changing anything.
	if (bDryRun || (Found == INDEX_NONE && !Edit.bSave && !Edit.bCompile))
	{
		return CortexSTEdit::Unapplied(Context, Data);
	}
	if (Found == INDEX_NONE)
	{
		Edit.bChanges = false;
		Edit.Label = TEXT("Cortex: Remove StateTree binding");
		Edit.NodeCountAfter = BindEditCountNodes(Context);
		Edit.BindingCountAfter = All.Num();
		Edit.Mutate = []() {};
		return CortexSTEdit::Apply(Context, Edit, Data);
	}

	FCortexSTNodeLocation Node;
	UStateTreeState* OwnerState = nullptr;
	FStateTreeTransition* Transition = nullptr;
	if (BindEditFindOwnerNode(Context, StructId, Node))
	{
		OwnerState = Node.OwnerState;
	}
	else
	{
		BindEditFindTransition(Context, StructId, OwnerState, Transition);
	}

	const FPropertyBindingPath RemovedTarget = EditorData.EditorBindings.GetBindings()[Found].GetTargetPath();
	Edit.Label = TEXT("Cortex: Remove StateTree binding");
	Edit.States.Add(OwnerState);
	Edit.NodeId = Node.Node != nullptr ? Node.Node->ID : FGuid();
	Edit.NodeCountAfter = BindEditCountNodes(Context);
	Edit.BindingCountAfter = All.Num() - Removed.Num();
	Edit.Mutate = [&EditorData, &Removed, &Node, &RemovedTarget]()
	{
		CortexSTCompat::RemoveEditorBindings(EditorData, Removed);
		BindEditNotify(EditorData, Node.Node, FPropertyBindingPath(), RemovedTarget);
	};

	const FCortexCommandResult Result = CortexSTEdit::Apply(Context, Edit, Data);
	if (Result.bSuccess)
	{
		UE_LOG(LogCortexStateTree, Log, TEXT("Removed StateTree binding %s from %s"), *BindingId, *Context.AssetPath);
	}
	return Result;
#endif
}
