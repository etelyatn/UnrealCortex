#include "Operations/CortexAITreeWriteOps.h"

#include "AIGraphNode.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BTCompositeNode.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/BTTaskNode.h"
#include "BehaviorTree/BehaviorTreeTypes.h"
#include "BehaviorTree/Composites/BTComposite_SimpleParallel.h"
#include "BehaviorTree/Tasks/BTTask_RunBehavior.h"
#include "BehaviorTree/ValueOrBBKey.h"
#include "BehaviorTreeGraph.h"
#include "BehaviorTreeGraphNode.h"
#include "BehaviorTreeGraphNode_Composite.h"
#include "BehaviorTreeGraphNode_CompositeDecorator.h"
#include "BehaviorTreeGraphNode_Decorator.h"
#include "BehaviorTreeGraphNode_Root.h"
#include "BehaviorTreeGraphNode_Service.h"
#include "BehaviorTreeGraphNode_SubtreeTask.h"
#include "BehaviorTreeGraphNode_Task.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexEngineCompat.h"
#include "CortexSerializer.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_BehaviorTree.h"
#include "Engine/Blueprint.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Operations/CortexAIAsset.h"
#include "Operations/CortexAIKeyRefs.h"
#include "Operations/CortexAITreeModel.h"
#include "ScopedTransaction.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"

namespace
{
constexpr int32 SiblingSpacing = 300;
constexpr int32 LevelSpacing = 200;

/** A node addressed by id. Parent is the composite above a composite/task, or the host of a sub node. */
struct FGraphRef
{
	UBehaviorTreeGraphNode* Node = nullptr;
	UBehaviorTreeGraphNode* Parent = nullptr;
	bool bSub = false;
	bool bRoot = false;
};

/** Where a node goes. For composites and tasks Pin is the parent's output pin. */
struct FSlot
{
	UEdGraphPin* Pin = nullptr;
	int32 Index = 0;
	/** 0 main task, 1 background under SimpleParallel, otherwise INDEX_NONE. */
	int32 ParallelBranch = INDEX_NONE;
};

UEdGraphPin* InputPin(const UBehaviorTreeGraphNode* Node)
{
	for (UEdGraphPin* Pin : Node->Pins)
	{
		if (Pin->Direction == EGPD_Input)
		{
			return Pin;
		}
	}
	return nullptr;
}

TArray<UEdGraphPin*> OutputPins(const UBehaviorTreeGraphNode* Node)
{
	return Node->Pins.FilterByPredicate([](const UEdGraphPin* Pin) { return Pin->Direction == EGPD_Output; });
}

UBehaviorTreeGraphNode* ParentOf(const UBehaviorTreeGraphNode* Node)
{
	const UEdGraphPin* Pin = InputPin(Node);
	return Pin && !Pin->LinkedTo.IsEmpty() ? Cast<UBehaviorTreeGraphNode>(Pin->LinkedTo[0]->GetOwningNode()) : nullptr;
}

/** Children linked to one output pin, in execution order, without Skip. */
TArray<UBehaviorTreeGraphNode*> Siblings(const UEdGraphPin* Pin, const UBehaviorTreeGraphNode* Skip)
{
	TArray<UBehaviorTreeGraphNode*> Result;
	for (const UEdGraphPin* Linked : Pin->LinkedTo)
	{
		UBehaviorTreeGraphNode* Child = Cast<UBehaviorTreeGraphNode>(Linked->GetOwningNode());
		if (Child && Child != Skip)
		{
			Result.Add(Child);
		}
	}
	Result.StableSort([](const UBehaviorTreeGraphNode& A, const UBehaviorTreeGraphNode& B) { return A.NodePosX < B.NodePosX; });
	return Result;
}

void CollectSubtree(UBehaviorTreeGraphNode* Node, TArray<UBehaviorTreeGraphNode*>& Out)
{
	if (Out.Contains(Node))
	{
		return;
	}
	Out.Add(Node);
	for (const UEdGraphPin* Pin : OutputPins(Node))
	{
		for (UBehaviorTreeGraphNode* Child : Siblings(Pin, nullptr))
		{
			CollectSubtree(Child, Out);
		}
	}
}

TPair<int32, int32> Span(UBehaviorTreeGraphNode* Node)
{
	TArray<UBehaviorTreeGraphNode*> Nodes;
	CollectSubtree(Node, Nodes);
	TPair<int32, int32> Result(Node->NodePosX, Node->NodePosX);
	for (const UBehaviorTreeGraphNode* Member : Nodes)
	{
		Result.Key = FMath::Min(Result.Key, Member->NodePosX);
		Result.Value = FMath::Max(Result.Value, Member->NodePosX);
	}
	return Result;
}

void Shift(UBehaviorTreeGraphNode* Node, int32 DeltaX, int32 DeltaY)
{
	TArray<UBehaviorTreeGraphNode*> Nodes;
	CollectSubtree(Node, Nodes);
	for (UBehaviorTreeGraphNode* Member : Nodes)
	{
		Member->Modify();
		Member->NodePosX += DeltaX;
		Member->NodePosY += DeltaY;
	}
}

/**
 * Child order is node X. Puts the subtree between its new neighbours, shifting the following siblings
 * only when there is no room, so the rest of the authored layout survives.
 */
void Place(const UBehaviorTreeGraphNode* Parent, UBehaviorTreeGraphNode* Node, const FSlot& Slot)
{
	const TArray<UBehaviorTreeGraphNode*> Others = Siblings(Slot.Pin, Node);
	const TPair<int32, int32> Own = Span(Node);
	const int32 DeltaY = (Others.IsEmpty() ? Parent->NodePosY + LevelSpacing : Others[0]->NodePosY) - Node->NodePosY;
	if (Slot.ParallelBranch != INDEX_NONE)
	{
		const int32 Offset = Slot.ParallelBranch == 0 ? -SiblingSpacing / 2 : SiblingSpacing / 2;
		Shift(Node, Parent->NodePosX + Offset - Node->NodePosX, Parent->NodePosY + LevelSpacing - Node->NodePosY);
		return;
	}
	int32 DeltaX = Parent->NodePosX - Node->NodePosX;
	if (!Others.IsEmpty())
	{
		DeltaX = Slot.Index == 0
			? Span(Others[0]).Key - SiblingSpacing - Own.Value
			: Span(Others[Slot.Index - 1]).Value + SiblingSpacing - Own.Key;
	}
	Shift(Node, DeltaX, DeltaY);
	if (Slot.Index > 0 && Others.IsValidIndex(Slot.Index))
	{
		int32 Following = MAX_int32;
		for (int32 Index = Slot.Index; Index < Others.Num(); ++Index)
		{
			Following = FMath::Min(Following, Span(Others[Index]).Key);
		}
		const int32 Needed = Own.Value + DeltaX + SiblingSpacing - Following;
		for (int32 Index = Slot.Index; Needed > 0 && Index < Others.Num(); ++Index)
		{
			Shift(Others[Index], Needed, 0);
		}
	}
}

UClass* ResolveNodeClass(const FString& Name, ECortexAINodeKind Kind)
{
	UClass* Base = Kind == ECortexAINodeKind::Composite ? UBTCompositeNode::StaticClass()
		: Kind == ECortexAINodeKind::Task ? UBTTaskNode::StaticClass()
		: Kind == ECortexAINodeKind::Decorator ? UBTDecorator::StaticClass()
		: UBTService::StaticClass();

	UClass* Found = nullptr;
	if (Name.StartsWith(TEXT("/Script/")))
	{
		Found = LoadObject<UClass>(nullptr, *Name, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	else if (Name.StartsWith(TEXT("/")))
	{
		UObject* Blueprint = nullptr;
		FString ResolvedPath;
		if (FCortexEditorUtils::FindAssetObject(Name, UBlueprint::StaticClass(), Blueprint, ResolvedPath)
			== FCortexEditorUtils::EAssetPathStatus::Found)
		{
			Found = CastChecked<UBlueprint>(Blueprint)->GeneratedClass;
		}
	}
	else
	{
		TArray<UClass*> Classes;
		GetDerivedClasses(Base, Classes);
		for (UClass* Class : Classes)
		{
			if (Class->GetName() == Name || Class->GetName() == Name + TEXT("_C"))
			{
				Found = Class;
				break;
			}
		}
	}

	const bool bUsable = Found && Found->IsChildOf(Base)
		&& !Found->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists)
		&& !Found->GetName().StartsWith(TEXT("SKEL_")) && !Found->GetName().StartsWith(TEXT("REINST_"));
	return bUsable ? Found : nullptr;
}

UClass* GraphNodeClass(const UClass* InstanceClass, ECortexAINodeKind Kind)
{
	switch (Kind)
	{
	case ECortexAINodeKind::Composite:
		if (InstanceClass->IsChildOf(UBTComposite_SimpleParallel::StaticClass()))
		{
			// Not exported by the editor module.
			return FindObjectChecked<UClass>(nullptr, TEXT("/Script/BehaviorTreeEditor.BehaviorTreeGraphNode_SimpleParallel"));
		}
		return UBehaviorTreeGraphNode_Composite::StaticClass();
	case ECortexAINodeKind::Task:
		return InstanceClass->IsChildOf(UBTTask_RunBehavior::StaticClass())
			? UBehaviorTreeGraphNode_SubtreeTask::StaticClass()
			: UBehaviorTreeGraphNode_Task::StaticClass();
	case ECortexAINodeKind::Decorator:
		return UBehaviorTreeGraphNode_Decorator::StaticClass();
	default:
		return UBehaviorTreeGraphNode_Service::StaticClass();
	}
}

TMap<FString, FName> KeysOf(const UBTNode* Node, FName RootProperty)
{
	TArray<FCortexAIKeyRef> Refs;
	CortexAI::CollectKeyRefs(Node, Refs);
	TMap<FString, FName> Keys;
	for (const FCortexAIKeyRef& Ref : Refs)
	{
		if (Ref.RootProperty == RootProperty && !Ref.Key.IsNone())
		{
			Keys.Add(Ref.Property, Ref.Key);
		}
	}
	return Keys;
}

TSet<FString> BrokenProperties(const UBTNode* Node, const UBlackboardData* Blackboard)
{
	TArray<FCortexAIKeyRef> Refs;
	CortexAI::CollectKeyRefs(Node, Refs);
	TSet<FString> Broken;
	for (const FCortexAIKeyRef& Ref : Refs)
	{
		if (!CortexAI::DescribeBrokenRef(Ref, Blackboard).IsEmpty())
		{
			Broken.Add(Ref.Property);
		}
	}
	return Broken;
}

/**
 * Assigns JSON values to editable node properties, sends the change notifications the details panel would
 * send and checks the resulting key references. Run on a scratch copy first: a refusal must not reach the asset.
 *
 * Order matters. Object and class properties come first because nodes reset their keys when the value type
 * changes, then key selectors because decorators derive other state from the selected key's type.
 */
bool ApplyProperties(
	UBTNode* Node, const FJsonObject& Properties, UBehaviorTree& Tree, FCortexCommandResult& OutError)
{
	const UScriptStruct* SelectorStruct = FBlackboardKeySelector::StaticStruct();
	static const UScriptStruct* ValueOrKey = FindObjectChecked<UScriptStruct>(nullptr, TEXT("/Script/AIModule.ValueOrBlackboardKeyBase"));
	auto IsSelector = [SelectorStruct](const FProperty* Property)
	{
		const FStructProperty* Struct = CastField<FStructProperty>(Property);
		return Struct && Struct->Struct->IsChildOf(SelectorStruct);
	};

	TArray<TPair<FProperty*, TSharedPtr<FJsonValue>>> Values;
	for (const auto& Pair : Properties.Values)
	{
		const FString Name = CortexEngineCompat::JsonKeyToString(Pair.Key);
		FProperty* Property = FindFProperty<FProperty>(Node->GetClass(), *Name);
		if (!Property || !Property->HasAnyPropertyFlags(CPF_Edit)
			|| Property->HasAnyPropertyFlags(CPF_EditConst | CPF_DisableEditOnInstance))
		{
			OutError = CortexAI::Fail(CortexErrorCodes::InvalidPropertyPath,
				FString::Printf(TEXT("%s has no editable property '%s'"), *Node->GetClass()->GetName(), *Name));
			return false;
		}
		Values.Emplace(Property, Pair.Value);
	}
	auto Rank = [&IsSelector](const FProperty* Property)
	{
		return Property->IsA<FObjectPropertyBase>() ? 0 : IsSelector(Property) ? 1 : 2;
	};
	Values.StableSort([&Rank](const TPair<FProperty*, TSharedPtr<FJsonValue>>& A, const TPair<FProperty*, TSharedPtr<FJsonValue>>& B)
	{
		return Rank(A.Key) < Rank(B.Key);
	});

	Node->InitializeFromAsset(Tree);
	const UBlackboardData* Blackboard = Tree.BlackboardAsset;
	const TSet<FString> BrokenBefore = BrokenProperties(Node, Blackboard);

	auto Notify = [Node](FProperty* Member, FProperty* Changed)
	{
		Node->PreEditChange(Member);
		FPropertyChangedEvent Event(Changed);
		Event.MemberProperty = Member;
		Node->PostEditChangeProperty(Event);
	};

	TMap<FName, TMap<FString, FName>> Requested;
	for (const TPair<FProperty*, TSharedPtr<FJsonValue>>& Pair : Values)
	{
		FProperty* Property = Pair.Key;
		const TSharedPtr<FJsonValue>& Value = Pair.Value;
		void* Data = Property->ContainerPtrToValuePtr<void>(Node);
		const FStructProperty* Struct = CastField<FStructProperty>(Property);
		TArray<FString> Warnings;
		bool bAssigned = true;
		if (IsSelector(Property) && (Value->Type == EJson::String || Value->IsNull()))
		{
			FBlackboardKeySelector* Selector = static_cast<FBlackboardKeySelector*>(Data);
			Selector->SelectedKeyName = Value->IsNull() || Value->AsString().IsEmpty() ? NAME_None : FName(*Value->AsString());
			Selector->InvalidateResolvedKey();
		}
		else if (Struct && Struct->Struct->IsChildOf(ValueOrKey) && Value->Type != EJson::Object)
		{
			// A plain literal is the default value; {"Key": ...} binds a blackboard key instead.
			static_cast<FValueOrBlackboardKeyBase*>(Data)->SetKey(NAME_None);
			FProperty* Default = FindFProperty<FProperty>(Struct->Struct, TEXT("DefaultValue"));
			bAssigned = Default && FCortexSerializer::JsonToProperty(Value, Default, Default->ContainerPtrToValuePtr<void>(Data), Node, Warnings);
		}
		else
		{
			bAssigned = FCortexSerializer::JsonToProperty(Value, Property, Data, Node, Warnings);
		}
		if (!bAssigned || !Warnings.IsEmpty())
		{
			OutError = CortexAI::Fail(CortexErrorCodes::InvalidPropertyValue,
				FString::Printf(TEXT("Cannot set '%s': %s"), *Property->GetName(), *FString::Join(Warnings, TEXT("; "))));
			return false;
		}
		Requested.Add(Property->GetFName(), KeysOf(Node, Property->GetFName()));
		if (IsSelector(Property))
		{
			// Refused before InitializeFromAsset would try to resolve it.
			TArray<FCortexAIKeyRef> Assigned;
			CortexAI::CollectKeyRefs(Node, Assigned);
			for (const FCortexAIKeyRef& Ref : Assigned)
			{
				const FString Broken = Ref.RootProperty == Property->GetFName() ? CortexAI::DescribeBrokenRef(Ref, Blackboard) : FString();
				if (!Broken.IsEmpty())
				{
					OutError = CortexAI::Fail(CortexErrorCodes::InvalidPropertyValue, Broken);
					return false;
				}
			}
		}

		if (IsSelector(Property))
		{
			Node->InitializeFromAsset(Tree);
			Notify(Property, FindFProperty<FProperty>(SelectorStruct, TEXT("SelectedKeyType")));
			Notify(Property, FindFProperty<FProperty>(SelectorStruct, TEXT("SelectedKeyName")));
		}
		else
		{
			Notify(Property, Property);
		}
	}

	// A requested key the node replaced afterwards is not what the caller asked for.
	for (const TPair<FName, TMap<FString, FName>>& Property : Requested)
	{
		if (!KeysOf(Node, Property.Key).OrderIndependentCompareEqual(Property.Value))
		{
			OutError = CortexAI::Fail(CortexErrorCodes::InvalidPropertyValue, FString::Printf(
				TEXT("%s resets the key of '%s' for these values"), *Node->GetClass()->GetName(), *Property.Key.ToString()));
			return false;
		}
	}
	TArray<FCortexAIKeyRef> Refs;
	CortexAI::CollectKeyRefs(Node, Refs);
	for (const FCortexAIKeyRef& Ref : Refs)
	{
		if (Requested.Contains(Ref.RootProperty) || !BrokenBefore.Contains(Ref.Property))
		{
			const FString Broken = CortexAI::DescribeBrokenRef(Ref, Blackboard);
			if (!Broken.IsEmpty())
			{
				OutError = CortexAI::Fail(CortexErrorCodes::InvalidPropertyValue, Broken);
				return false;
			}
		}
	}
	return true;
}

/** Refuses an explicitly requested observer abort mode the parent composite would discard. */
bool CheckRequestedAbortMode(
	const UBTNode* Node, const FJsonObject& Properties, const UBTCompositeNode* Parent, FCortexCommandResult& OutError)
{
	const UBTDecorator* Decorator = Cast<UBTDecorator>(Node);
	if (Decorator && Parent && Properties.HasField(TEXT("FlowAbortMode"))
		&& CortexAI::ClampAbortMode(Decorator->GetFlowAbortMode(), Parent) != Decorator->GetFlowAbortMode())
	{
		OutError = CortexAI::Fail(CortexErrorCodes::InvalidPropertyValue,
			FString::Printf(TEXT("%s does not support this FlowAbortMode for its children"), *Parent->GetClass()->GetName()));
		return false;
	}
	return true;
}

struct FTreeWrite
{
	UBehaviorTree* Tree = nullptr;
	UBehaviorTreeGraph* Graph = nullptr;
	bool bDryRun = false;
	bool bSave = false;

	bool Open(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
	{
		Tree = CortexAI::LoadAsset<UBehaviorTree>(Params, OutError);
		if (!Tree || !CortexAI::CheckWrite(Tree, Params, OutError))
		{
			return false;
		}
		bDryRun = CortexAI::GetBool(Params, TEXT("dry_run"));
		bSave = CortexAI::GetBool(Params, TEXT("save"));
		Graph = Cast<UBehaviorTreeGraph>(Tree->BTGraph);
		if (!Graph)
		{
			if (Tree->RootNode)
			{
				OutError = CortexAI::Fail(CortexErrorCodes::InvalidOperation,
					TEXT("Tree has no editor graph; open it in the Behavior Tree editor and save it first"));
				return false;
			}
			return true;
		}
		const UBehaviorTreeGraphNode* Root = RootNode();
		if (!Root)
		{
			OutError = CortexAI::Fail(CortexErrorCodes::InvalidOperation, TEXT("Tree graph has no Root node"));
			return false;
		}
		for (const UEdGraphPin* Pin : OutputPins(Root))
		{
			for (const UBehaviorTreeGraphNode* Child : Siblings(Pin, nullptr))
			{
				if (!Child->NodeInstance || !Child->NodeInstance->IsA<UBTCompositeNode>())
				{
					OutError = CortexAI::Fail(CortexErrorCodes::InvalidOperation,
						TEXT("The root node is not a usable composite (missing class?); fix it in the editor first"));
					return false;
				}
			}
		}
		return true;
	}

	UBehaviorTreeGraphNode_Root* RootNode() const
	{
		UBehaviorTreeGraphNode_Root* Root = nullptr;
		if (Graph)
		{
			Graph->Nodes.FindItemByClass(&Root);
		}
		return Root;
	}

	/** Creates the graph the asset editor would, keeping the tree's blackboard. Call inside a transaction. */
	void EnsureGraph()
	{
		Tree->Modify();
		if (Graph)
		{
			Graph->Modify();
			return;
		}
		UBlackboardData* Blackboard = Tree->BlackboardAsset;
		{
			// A new object's undo snapshot is taken at construction, so the Root node's would hold no blackboard
			// and undo would unbind the tree through its PostEditUndo.
			TGuardValue<ITransaction*> NotRecorded(GUndo, nullptr);
			Tree->BTGraph = FBlueprintEditorUtils::CreateNewGraph(
				Tree, TEXT("Behavior Tree"), UBehaviorTreeGraph::StaticClass(), UEdGraphSchema_BehaviorTree::StaticClass());
			Graph = CastChecked<UBehaviorTreeGraph>(Tree->BTGraph);
			Graph->GetSchema()->CreateDefaultNodesForGraph(*Graph);
			// The new Root node picks an arbitrary blackboard on its own.
			RootNode()->BlackboardAsset = Blackboard;
			Tree->BlackboardAsset = Blackboard;
			Graph->OnCreated();
		}
		// Recorded once complete: undoing the write must take its nodes out of Graph->Nodes too, or a
		// collection before redo leaves a dead entry there.
		Graph->Modify();
	}

	bool Find(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, FGraphRef& Out, FCortexCommandResult& OutError) const
	{
		FString Id;
		if (!CortexAI::GetString(Params, Field, Id, OutError))
		{
			return false;
		}
		if (Id == TEXT("root"))
		{
			Out.Node = RootNode();
			Out.bRoot = true;
			return true;
		}
		FGuid Guid;
		if (Graph && FGuid::Parse(Id, Guid))
		{
			for (UEdGraphNode* GraphNode : Graph->Nodes)
			{
				UBehaviorTreeGraphNode* Node = Cast<UBehaviorTreeGraphNode>(GraphNode);
				if (!Node)
				{
					continue;
				}
				if (Node->NodeGuid == Guid)
				{
					Out.Node = Node;
					Out.bRoot = Node->IsA<UBehaviorTreeGraphNode_Root>();
					Out.Parent = Out.bRoot ? nullptr : ParentOf(Node);
					return true;
				}
				for (const auto& SubNodes : { &Node->Decorators, &Node->Services })
				{
					for (UBehaviorTreeGraphNode* Sub : *SubNodes)
					{
						if (Sub && Sub->NodeGuid == Guid)
						{
							Out.Node = Sub;
							Out.Parent = Node;
							Out.bSub = true;
							return true;
						}
					}
				}
			}
		}
		OutError = CortexAI::Fail(CortexErrorCodes::NodeNotFound, FString::Printf(TEXT("Node not found: %s"), *Id));
		return false;
	}

	/** Checks the engine's structural rules and resolves the position. Moving is excluded from occupancy. */
	bool ResolveSlot(
		const FGraphRef& Dest, ECortexAINodeKind Kind, const TSharedPtr<FJsonObject>& Params,
		const UBehaviorTreeGraphNode* Moving, FSlot& Out, FCortexCommandResult& OutError) const
	{
		auto Refuse = [&OutError](const TCHAR* Code, const TCHAR* Message)
		{
			OutError = CortexAI::Fail(Code, Message);
			return false;
		};
		int32 Index = INDEX_NONE;
		if (Params->HasField(TEXT("index")) && (!Params->TryGetNumberField(TEXT("index"), Index) || Index < 0))
		{
			return Refuse(*CortexErrorCodes::InvalidValue, TEXT("index must be a non-negative integer"));
		}

		const bool bSubKind = Kind == ECortexAINodeKind::Decorator || Kind == ECortexAINodeKind::Service
			|| Kind == ECortexAINodeKind::CompositeDecorator;
		if (Dest.bRoot)
		{
			if (Kind != ECortexAINodeKind::Composite)
			{
				return Refuse(*CortexErrorCodes::InvalidOperation, TEXT("root takes a single composite and nothing else"));
			}
			if (Dest.Node)
			{
				Out.Pin = OutputPins(Dest.Node)[0];
				if (!Siblings(Out.Pin, Moving).IsEmpty())
				{
					return Refuse(*CortexErrorCodes::InvalidOperation, TEXT("The tree already has a root composite"));
				}
			}
			return Index <= 0 ? true : Refuse(*CortexErrorCodes::InvalidValue, TEXT("index is out of range"));
		}
		if (Dest.bSub || !Dest.Node->NodeInstance)
		{
			return Refuse(*CortexErrorCodes::InvalidOperation, TEXT("Only composites and tasks can hold other nodes"));
		}

		if (bSubKind)
		{
			const auto& List = Kind == ECortexAINodeKind::Service ? Dest.Node->Services : Dest.Node->Decorators;
			const int32 Count = List.FilterByPredicate([Moving](const TObjectPtr<UBehaviorTreeGraphNode>& Sub)
			{
				return Sub && Sub != Moving && !Sub->bInjectedNode;
			}).Num();
			Out.Index = Index == INDEX_NONE ? Count : Index;
			return Out.Index <= Count ? true : Refuse(*CortexErrorCodes::InvalidValue, TEXT("index is out of range"));
		}

		if (!Dest.Node->NodeInstance->IsA<UBTCompositeNode>())
		{
			return Refuse(*CortexErrorCodes::InvalidOperation, TEXT("Only composites can have child composites or tasks"));
		}
		const TArray<UEdGraphPin*> Pins = OutputPins(Dest.Node);
		if (Dest.Node->NodeInstance->IsA<UBTComposite_SimpleParallel>())
		{
			const bool bTask = Kind == ECortexAINodeKind::Task;
			Out.ParallelBranch = Index != INDEX_NONE ? Index : (bTask && Siblings(Pins[0], Moving).IsEmpty() ? 0 : 1);
			if (Out.ParallelBranch > 1)
			{
				return Refuse(*CortexErrorCodes::InvalidValue, TEXT("SimpleParallel has index 0 (main task) and 1 (background)"));
			}
			if (Out.ParallelBranch == 0 && !bTask)
			{
				return Refuse(*CortexErrorCodes::InvalidOperation, TEXT("The main branch of SimpleParallel takes a task"));
			}
			Out.Pin = Pins[Out.ParallelBranch];
			return Siblings(Out.Pin, Moving).IsEmpty()
				? true
				: Refuse(*CortexErrorCodes::InvalidOperation, TEXT("That SimpleParallel branch is already occupied"));
		}
		Out.Pin = Pins[0];
		const int32 Count = Siblings(Out.Pin, Moving).Num();
		Out.Index = Index == INDEX_NONE ? Count : Index;
		return Out.Index <= Count ? true : Refuse(*CortexErrorCodes::InvalidValue, TEXT("index is out of range"));
	}

	/** save would let UBTNode::PreSave silently rewrite broken keys, so it is refused while any remain. */
	bool CheckSavable(
		const UBlackboardData* Blackboard, TFunctionRef<bool(const FCortexAITreeRef&)> Ignore, FCortexCommandResult& OutError) const
	{
		if (!bSave)
		{
			return true;
		}
		TArray<TSharedPtr<FJsonValue>> Broken = BrokenRefs(Blackboard, Ignore);
		if (Broken.IsEmpty())
		{
			return true;
		}
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetArrayField(TEXT("broken_references"), Broken);
		OutError = CortexAI::Fail(CortexErrorCodes::InvalidOperation,
			TEXT("Cannot save: the tree has broken blackboard key references that saving would silently rewrite; fix them or omit save"),
			Details);
		return false;
	}

	TArray<TSharedPtr<FJsonValue>> BrokenRefs(
		const UBlackboardData* Blackboard, TFunctionRef<bool(const FCortexAITreeRef&)> Ignore) const
	{
		TArray<FCortexAITreeRef> Refs;
		CortexAI::CollectTreeRefs(CortexAI::BuildTreeView(Tree), Refs);
		TArray<TSharedPtr<FJsonValue>> Broken;
		for (const FCortexAITreeRef& Ref : Refs)
		{
			if (!Ignore(Ref) && !CortexAI::DescribeBrokenRef(Ref.Ref, Blackboard).IsEmpty())
			{
				Broken.Add(MakeShared<FJsonValueObject>(CortexAI::RefToJson(Tree, Ref)));
			}
		}
		return Broken;
	}

	/** Regenerates the runtime tree from the edited graph. Call inside the write transaction. */
	void Compile()
	{
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node->IsA<UBehaviorTreeGraphNode_SubtreeTask>())
			{
				Node->Modify();
			}
		}
		Graph->UpdateInjectedNodes();
		Graph->UpdateAsset();
		Graph->NotifyGraphChanged();
		Tree->MarkPackageDirty();
		FCortexEditorUtils::NotifyAssetModified(Tree);
	}

	/** Adds the common response fields, saving first when requested. NodeGuid adds that node's readback. */
	FCortexCommandResult Finish(const TSharedRef<FJsonObject>& Data, const FGuid& NodeGuid = FGuid()) const
	{
		bool bSaved = false;
		if (!bDryRun && bSave)
		{
			FCortexCommandResult Error;
			if (!CortexAI::SaveAsset(Tree, Error))
			{
				return Error;
			}
			bSaved = true;
		}
		const FCortexAITreeView View = CortexAI::BuildTreeView(Tree);
		if (NodeGuid.IsValid())
		{
			const FString Id = NodeGuid.ToString(EGuidFormats::DigitsWithHyphens);
			Data->SetStringField(TEXT("node_id"), Id);
			CortexAI::ForEachNode(View, [&Data, &Id](const FCortexAINode& Node)
			{
				if (Node.Id == Id)
				{
					Data->SetObjectField(TEXT("node"), CortexAI::NodeToJson(Node, true, false));
				}
			});
		}
		Data->SetStringField(TEXT("asset_path"), Tree->GetPathName());
		Data->SetBoolField(TEXT("dry_run"), bDryRun);
		Data->SetBoolField(TEXT("saved"), bSaved);
		Data->SetBoolField(TEXT("compiled"), View.bHasRoot && CortexAI::IsRuntimeInSync(Tree, View));
		Data->SetObjectField(TEXT("fingerprint"), CortexAI::MakeFingerprint(Tree));
		return FCortexCommandRouter::Success(Data);
	}
};

bool GetKind(const TSharedPtr<FJsonObject>& Params, ECortexAINodeKind& Out, FCortexCommandResult& OutError)
{
	FString Kind;
	if (!CortexAI::GetString(Params, TEXT("kind"), Kind, OutError))
	{
		return false;
	}
	for (const ECortexAINodeKind Candidate :
		{ ECortexAINodeKind::Composite, ECortexAINodeKind::Task, ECortexAINodeKind::Decorator, ECortexAINodeKind::Service })
	{
		if (Kind == CortexAI::KindName(Candidate))
		{
			Out = Candidate;
			return true;
		}
	}
	OutError = CortexAI::Fail(CortexErrorCodes::InvalidValue, TEXT("kind must be composite, task, decorator or service"));
	return false;
}

ECortexAINodeKind KindOfGraphNode(const UBehaviorTreeGraphNode* Node)
{
	if (Node->IsA<UBehaviorTreeGraphNode_CompositeDecorator>())
	{
		return ECortexAINodeKind::CompositeDecorator;
	}
	if (Node->IsA<UBehaviorTreeGraphNode_Decorator>())
	{
		return ECortexAINodeKind::Decorator;
	}
	if (Node->IsA<UBehaviorTreeGraphNode_Service>())
	{
		return ECortexAINodeKind::Service;
	}
	return Node->IsA<UBehaviorTreeGraphNode_Composite>() ? ECortexAINodeKind::Composite : ECortexAINodeKind::Task;
}

/** The composite whose child holds decorators placed on Host; null for the root composite. */
const UBTCompositeNode* AbortScope(const FGraphRef& Host)
{
	const UBehaviorTreeGraphNode* Above = Host.Parent;
	return Above ? Cast<UBTCompositeNode>(Above->NodeInstance) : nullptr;
}

/** Records a node instance for undo. Trees built by code or script hold instances without the flag. */
void ModifyInstance(UObject* Instance)
{
	Instance->SetFlags(RF_Transactional);
	Instance->Modify();
}

/** Records the removal in the transaction, including a composite decorator's logic graph. */
void ModifyForRemoval(UBehaviorTreeGraphNode* Node)
{
	Node->Modify();
	if (const UBehaviorTreeGraphNode_CompositeDecorator* Composite = Cast<UBehaviorTreeGraphNode_CompositeDecorator>(Node))
	{
		if (UEdGraph* BoundGraph = Composite->GetBoundGraph())
		{
			BoundGraph->Modify();
			for (UEdGraphNode* Inner : BoundGraph->Nodes)
			{
				Inner->Modify();
			}
		}
	}
}

void ReorderSubNode(UBehaviorTreeGraphNode* Host, UBehaviorTreeGraphNode* Sub, ECortexAINodeKind Kind, int32 Index)
{
	Host->Modify();
	auto& List = Kind == ECortexAINodeKind::Service ? Host->Services : Host->Decorators;
	List.Remove(Sub);
	List.Insert(Sub, FMath::Min(Index, List.Num()));
}
}

FCortexCommandResult FCortexAITreeWriteOps::AddNode(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FTreeWrite Write;
	ECortexAINodeKind Kind = ECortexAINodeKind::Task;
	FString ClassName;
	FGraphRef Dest;
	if (!Write.Open(Params, Error) || !GetKind(Params, Kind, Error)
		|| !CortexAI::GetString(Params, TEXT("class"), ClassName, Error) || !Write.Find(Params, TEXT("parent"), Dest, Error))
	{
		return Error;
	}
	UClass* Class = ResolveNodeClass(ClassName, Kind);
	if (!Class)
	{
		return CortexAI::Fail(CortexErrorCodes::InvalidValue,
			FString::Printf(TEXT("Not a usable %s class: %s"), CortexAI::KindName(Kind), *ClassName));
	}
	FSlot Slot;
	if (!Write.ResolveSlot(Dest, Kind, Params, nullptr, Slot, Error))
	{
		return Error;
	}

	const TSharedPtr<FJsonObject>* Properties = nullptr;
	if (Params->HasField(TEXT("properties")) && !Params->TryGetObjectField(TEXT("properties"), Properties))
	{
		return CortexAI::Fail(CortexErrorCodes::InvalidValue, TEXT("properties must be an object"));
	}
	// Rehearsed even without properties: the class defaults may name keys this blackboard lacks.
	UBlackboardData* Blackboard = Write.Tree->BlackboardAsset;
	const FJsonObject Empty;
	UBTNode* Scratch = NewObject<UBTNode>(GetTransientPackage(), Class);
	if (Write.bSave)
	{
		TArray<FCortexAIKeyRef> Defaults;
		CortexAI::CollectKeyRefs(Scratch, Defaults);
		for (const FCortexAIKeyRef& Ref : Defaults)
		{
			const bool bOverridden = Properties && (*Properties)->HasField(Ref.RootProperty.ToString());
			const FString Broken = bOverridden ? FString() : CortexAI::DescribeBrokenRef(Ref, Blackboard);
			if (!Broken.IsEmpty())
			{
				Scratch->MarkAsGarbage();
				return CortexAI::Fail(CortexErrorCodes::InvalidOperation, FString::Printf(
					TEXT("Cannot save: the class default %s and saving would silently rewrite it; set it or omit save"), *Broken));
			}
		}
	}
	const bool bAccepted = ApplyProperties(Scratch, Properties ? **Properties : Empty, *Write.Tree, Error)
		&& (!Properties || Kind != ECortexAINodeKind::Decorator
			|| CheckRequestedAbortMode(Scratch, **Properties, AbortScope(Dest), Error));
	Scratch->MarkAsGarbage();
	if (!bAccepted)
	{
		return Error;
	}
	if (!Write.CheckSavable(Blackboard, [](const FCortexAITreeRef&) { return false; }, Error))
	{
		return Error;
	}

	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("class"), Class->GetPathName());
	if (Write.bDryRun)
	{
		return Write.Finish(Data);
	}

	FGuid NewGuid;
	{
		FScopedTransaction Transaction(NSLOCTEXT("CortexAI", "AddNode", "Cortex: Add Behavior Tree node"));
		Write.EnsureGraph();
		if (Dest.bRoot)
		{
			Dest.Node = Write.RootNode();
			Slot.Pin = OutputPins(Dest.Node)[0];
		}

		UBehaviorTreeGraphNode* Node = NewObject<UBehaviorTreeGraphNode>(
			Write.Graph, GraphNodeClass(Class, Kind), NAME_None, RF_Transactional);
		UAIGraphNode::UpdateNodeClassDataFrom(Class, Node->ClassData);

		if (Kind == ECortexAINodeKind::Decorator || Kind == ECortexAINodeKind::Service)
		{
			Dest.Node->AddSubNode(Node, Write.Graph);
			ReorderSubNode(Dest.Node, Node, Kind, Slot.Index);
		}
		else
		{
			Write.Graph->AddNode(Node, false, false);
			Node->CreateNewGuid();
			Node->PostPlacedNewNode();
			Node->AllocateDefaultPins();
			Place(Dest.Node, Node, Slot);
			Dest.Node->Modify();
			Slot.Pin->MakeLinkTo(InputPin(Node));
		}
		NewGuid = Node->NodeGuid;

		if (Properties)
		{
			UBTNode* Instance = CastChecked<UBTNode>(Node->NodeInstance);
			ModifyInstance(Instance);
			if (!ApplyProperties(Instance, **Properties, *Write.Tree, Error))
			{
				return Error;
			}
		}
		Write.Compile();
	}
	return Write.Finish(Data, NewGuid);
}

FCortexCommandResult FCortexAITreeWriteOps::RemoveNode(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FTreeWrite Write;
	FGraphRef Target;
	if (!Write.Open(Params, Error) || !Write.Find(Params, TEXT("node"), Target, Error))
	{
		return Error;
	}
	if (Target.bRoot || Target.Node->bInjectedNode)
	{
		return CortexAI::Fail(CortexErrorCodes::InvalidOperation,
			Target.bRoot ? TEXT("The Root node cannot be removed") : TEXT("Injected subtree nodes are read-only"));
	}

	TArray<UBehaviorTreeGraphNode*> Mains;
	TArray<UBehaviorTreeGraphNode*> Removed;
	if (Target.bSub)
	{
		Removed.Add(Target.Node);
	}
	else
	{
		CollectSubtree(Target.Node, Mains);
		for (UBehaviorTreeGraphNode* Main : Mains)
		{
			Removed.Add(Main);
			Removed.Append(Main->Decorators.FilterByPredicate([](const TObjectPtr<UBehaviorTreeGraphNode>& Sub) { return Sub != nullptr; }));
			Removed.Append(Main->Services.FilterByPredicate([](const TObjectPtr<UBehaviorTreeGraphNode>& Sub) { return Sub != nullptr; }));
		}
	}

	TArray<TSharedPtr<FJsonValue>> RemovedIds;
	TSet<const UObject*> RemovedInstances;
	TSet<FString> Keys;
	for (const UBehaviorTreeGraphNode* Node : Removed)
	{
		RemovedIds.Add(MakeShared<FJsonValueString>(CortexAI::NodeId(Node)));
		if (Node->bInjectedNode)
		{
			continue;
		}
		for (const UBTNode* Instance : CortexAI::SubNodeInstances(Node))
		{
			RemovedInstances.Add(Instance);
			TArray<FCortexAIKeyRef> Refs;
			CortexAI::CollectKeyRefs(Instance, Refs);
			for (const FCortexAIKeyRef& Ref : Refs)
			{
				if (!Ref.Key.IsNone())
				{
					Keys.Add(Ref.Key.ToString());
				}
			}
		}
	}
	if (!Write.CheckSavable(Write.Tree->BlackboardAsset,
		[&RemovedInstances](const FCortexAITreeRef& Ref) { return RemovedInstances.Contains(Ref.Node); }, Error))
	{
		return Error;
	}

	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("removed_node_ids"), RemovedIds);
	TArray<TSharedPtr<FJsonValue>> KeyValues;
	for (const FString& Key : Keys)
	{
		KeyValues.Add(MakeShared<FJsonValueString>(Key));
	}
	Data->SetArrayField(TEXT("referenced_keys"), KeyValues);
	if (Write.bDryRun)
	{
		return Write.Finish(Data);
	}

	{
		FScopedTransaction Transaction(NSLOCTEXT("CortexAI", "RemoveNode", "Cortex: Remove Behavior Tree node"));
		Write.EnsureGraph();
		for (UBehaviorTreeGraphNode* Node : Removed)
		{
			ModifyForRemoval(Node);
		}
		if (Target.bSub)
		{
			Target.Parent->Modify();
			Target.Parent->RemoveSubNode(Target.Node);
		}
		for (UBehaviorTreeGraphNode* Main : Mains)
		{
			for (UEdGraphPin* Pin : Main->Pins)
			{
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					Linked->GetOwningNode()->Modify();
				}
				Pin->BreakAllPinLinks();
			}
			Main->DestroyNode();
		}
		Write.Compile();
	}
	return Write.Finish(Data);
}

FCortexCommandResult FCortexAITreeWriteOps::MoveNode(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FTreeWrite Write;
	FGraphRef Target;
	FGraphRef Dest;
	if (!Write.Open(Params, Error) || !Write.Find(Params, TEXT("node"), Target, Error)
		|| !Write.Find(Params, TEXT("new_parent"), Dest, Error))
	{
		return Error;
	}
	if (Target.bRoot || Target.Node->bInjectedNode)
	{
		return CortexAI::Fail(CortexErrorCodes::InvalidOperation,
			Target.bRoot ? TEXT("The Root node cannot be moved") : TEXT("Injected subtree nodes are read-only"));
	}
	const ECortexAINodeKind Kind = KindOfGraphNode(Target.Node);
	if (!Target.bSub)
	{
		TArray<UBehaviorTreeGraphNode*> Subtree;
		CollectSubtree(Target.Node, Subtree);
		if (Dest.Node && (Subtree.Contains(Dest.Node) || (Dest.bSub && Subtree.Contains(Dest.Parent))))
		{
			return CortexAI::Fail(CortexErrorCodes::InvalidOperation, TEXT("A node cannot be moved under its own subtree"));
		}
	}
	FSlot Slot;
	if (!Write.ResolveSlot(Dest, Kind, Params, Target.Node, Slot, Error)
		|| !Write.CheckSavable(Write.Tree->BlackboardAsset, [](const FCortexAITreeRef&) { return false; }, Error))
	{
		return Error;
	}

	// Decorators whose observer abort mode the destination composite will discard.
	const UBTCompositeNode* Scope = Target.bSub ? AbortScope(Dest) : Cast<UBTCompositeNode>(Dest.Node ? Dest.Node->NodeInstance : nullptr);
	TArray<UBehaviorTreeGraphNode*> Affected;
	// Injected subtree decorators keep their mode, and so do unlinked ones inside a composite decorator.
	if (Kind == ECortexAINodeKind::Decorator || Kind == ECortexAINodeKind::CompositeDecorator)
	{
		Affected.Add(Target.Node);
	}
	else if (!Target.bSub)
	{
		for (UBehaviorTreeGraphNode* Decorator : Target.Node->Decorators)
		{
			Affected.Add(Decorator);
		}
	}
	TArray<UBTDecorator*> Reset;
	TArray<TSharedPtr<FJsonValue>> ResetValues;
	for (const UBehaviorTreeGraphNode* Node : Affected)
	{
		for (UBTNode* Instance : Node && !Node->bInjectedNode && Scope ? CortexAI::CompiledSubNodeInstances(Node) : TArray<UBTNode*>())
		{
			UBTDecorator* Decorator = Cast<UBTDecorator>(Instance);
			if (!Decorator || CortexAI::ClampAbortMode(Decorator->GetFlowAbortMode(), Scope) == Decorator->GetFlowAbortMode())
			{
				continue;
			}
			Reset.Add(Decorator);
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("node_id"), CortexAI::NodeId(Node));
			Entry->SetStringField(TEXT("from"), UBehaviorTreeTypes::DescribeFlowAbortMode(Decorator->GetFlowAbortMode()));
			Entry->SetStringField(TEXT("to"), UBehaviorTreeTypes::DescribeFlowAbortMode(
				CortexAI::ClampAbortMode(Decorator->GetFlowAbortMode(), Scope)));
			ResetValues.Add(MakeShared<FJsonValueObject>(Entry));
		}
	}

	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("reset_flow_abort_modes"), ResetValues);
	const FGuid Guid = Target.Node->NodeGuid;
	if (Write.bDryRun)
	{
		return Write.Finish(Data, Guid);
	}

	{
		FScopedTransaction Transaction(NSLOCTEXT("CortexAI", "MoveNode", "Cortex: Move Behavior Tree node"));
		Write.EnsureGraph();
		for (UBTDecorator* Decorator : Reset)
		{
			ModifyInstance(Decorator);
		}
		if (Target.bSub)
		{
			if (Target.Parent != Dest.Node)
			{
				Target.Parent->Modify();
				Target.Node->Modify();
				Target.Parent->RemoveSubNode(Target.Node);
				Dest.Node->Modify();
				Target.Node->ParentNode = Dest.Node;
				Dest.Node->SubNodes.Add(Target.Node);
				Dest.Node->OnSubNodeAdded(Target.Node);
			}
			ReorderSubNode(Dest.Node, Target.Node, Kind, Slot.Index);
		}
		else
		{
			UEdGraphPin* Input = InputPin(Target.Node);
			Target.Node->Modify();
			for (const UEdGraphPin* Linked : Input->LinkedTo)
			{
				Linked->GetOwningNode()->Modify();
			}
			Input->BreakAllPinLinks();
			Place(Dest.Node, Target.Node, Slot);
			Dest.Node->Modify();
			Slot.Pin->MakeLinkTo(Input);
		}
		Write.Compile();
	}
	return Write.Finish(Data, Guid);
}

FCortexCommandResult FCortexAITreeWriteOps::SetNodeProperties(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FTreeWrite Write;
	FGraphRef Target;
	if (!Write.Open(Params, Error) || !Write.Find(Params, TEXT("node"), Target, Error))
	{
		return Error;
	}
	const TSharedPtr<FJsonObject>* Properties = nullptr;
	if (!Params->TryGetObjectField(TEXT("properties"), Properties) || (*Properties)->Values.IsEmpty())
	{
		return CortexAI::Fail(CortexErrorCodes::InvalidField, TEXT("properties must be a non-empty object"));
	}
	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();

	if (Target.bRoot)
	{
		const TSharedPtr<FJsonValue> Value = (*Properties)->TryGetField(TEXT("BlackboardAsset"));
		if (!Value || (*Properties)->Values.Num() != 1)
		{
			return CortexAI::Fail(CortexErrorCodes::InvalidPropertyPath, TEXT("The Root node only has BlackboardAsset"));
		}
		UBlackboardData* Blackboard = nullptr;
		if (!Value->IsNull())
		{
			TSharedRef<FJsonObject> Lookup = MakeShared<FJsonObject>();
			Lookup->SetStringField(TEXT("asset_path"), Value->AsString());
			Blackboard = CortexAI::LoadAsset<UBlackboardData>(Lookup, Error);
			if (!Blackboard)
			{
				return Error;
			}
		}
		auto None = [](const FCortexAITreeRef&) { return false; };
		if (!Write.CheckSavable(Blackboard, None, Error))
		{
			return Error;
		}
		Data->SetArrayField(TEXT("broken_references"), Write.BrokenRefs(Blackboard, None));
		if (!Write.bDryRun)
		{
			FScopedTransaction Transaction(NSLOCTEXT("CortexAI", "SetBlackboard", "Cortex: Set Behavior Tree blackboard"));
			Write.EnsureGraph();
			UBehaviorTreeGraphNode_Root* Root = Write.RootNode();
			Root->Modify();
			// Rebinding makes the engine auto-select keys on any node, so all of them belong to the undo step.
			CortexAI::ForEachNode(CortexAI::BuildTreeView(Write.Tree), [](const FCortexAINode& Node)
			{
				if (Node.Instance)
				{
					ModifyInstance(Node.Instance);
				}
			});
			Root->BlackboardAsset = Blackboard;
			Root->UpdateBlackboard();
			Write.Compile();
			CortexAI::RefreshOpenBlackboardViews();
		}
		return Write.Finish(Data);
	}

	if (Target.Node->bInjectedNode || Target.Node->IsA<UBehaviorTreeGraphNode_CompositeDecorator>())
	{
		return CortexAI::Fail(CortexErrorCodes::InvalidOperation,
			TEXT("Injected subtree nodes and composite decorators are read-only"));
	}
	UBTNode* Instance = Cast<UBTNode>(Target.Node->NodeInstance);
	if (!Instance)
	{
		return CortexAI::Fail(CortexErrorCodes::InvalidOperation, TEXT("The node's class is missing"));
	}

	UBlackboardData* Blackboard = Write.Tree->BlackboardAsset;
	FGraphRef Host = Target;
	if (Target.bSub)
	{
		Host = FGraphRef();
		Host.Node = Target.Parent;
		Host.Parent = ParentOf(Target.Parent);
	}
	UBTNode* Scratch = DuplicateObject<UBTNode>(Instance, GetTransientPackage());
	const bool bAccepted = ApplyProperties(Scratch, **Properties, *Write.Tree, Error)
		&& CheckRequestedAbortMode(Scratch, **Properties, AbortScope(Host), Error);
	Scratch->MarkAsGarbage();
	if (!bAccepted || !Write.CheckSavable(Blackboard,
		[Instance, &Properties](const FCortexAITreeRef& Ref)
		{
			return Ref.Node == Instance && (*Properties)->HasField(Ref.Ref.RootProperty.ToString());
		}, Error))
	{
		return Error;
	}

	const FGuid Guid = Target.Node->NodeGuid;
	if (!Write.bDryRun)
	{
		FScopedTransaction Transaction(NSLOCTEXT("CortexAI", "SetProperties", "Cortex: Set Behavior Tree node properties"));
		Write.EnsureGraph();
		Target.Node->Modify();
		ModifyInstance(Instance);
		if (!ApplyProperties(Instance, **Properties, *Write.Tree, Error))
		{
			return Error;
		}
		Write.Compile();
	}
	return Write.Finish(Data, Guid);
}
