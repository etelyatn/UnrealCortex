#include "Operations/CortexAITreeReadOps.h"

#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BTCompositeNode.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/Composites/BTComposite_SimpleParallel.h"
#include "BehaviorTreeGraphNode.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraphPin.h"
#include "Operations/CortexAIAsset.h"
#include "Operations/CortexAITreeModel.h"

namespace
{
struct FValidation
{
	const UBehaviorTree* Tree = nullptr;
	TArray<TSharedPtr<FJsonValue>> Errors;
	TArray<TSharedPtr<FJsonValue>> Warnings;

	static void Add(TArray<TSharedPtr<FJsonValue>>& List, const FString& NodeId, const FString& Message)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		if (!NodeId.IsEmpty())
		{
			Entry->SetStringField(TEXT("node_id"), NodeId);
		}
		Entry->SetStringField(TEXT("message"), Message);
		List.Add(MakeShared<FJsonValueObject>(Entry));
	}

	void CheckAbortMode(const UBTNode* Node, const FString& NodeId, const UBTCompositeNode* Parent)
	{
		const UBTDecorator* Instance = Cast<UBTDecorator>(Node);
		// Root-level decorators keep their mode: it applies where the tree runs as a subtree.
		if (Instance && Parent && CortexAI::ClampAbortMode(Instance->GetFlowAbortMode(), Parent) != Instance->GetFlowAbortMode())
		{
			Add(Errors, NodeId, FString::Printf(TEXT("%s: observer abort mode is not supported by %s"),
				*Instance->GetNodeName(), *Parent->GetClass()->GetName()));
		}
	}

	void Check(const FCortexAINode& Node, const UBTCompositeNode* Parent)
	{
		if (Node.Kind != ECortexAINodeKind::CompositeDecorator && !Node.Instance)
		{
			Add(Errors, Node.Id, TEXT("Node class is missing"));
		}
		else if (Node.Instance)
		{
			const FString Message = Node.Instance->GetErrorMessage();
			if (!Message.IsEmpty())
			{
				Add(Errors, Node.Id, FString::Printf(TEXT("%s: %s"), *Node.Instance->GetNodeName(), *Message));
			}
		}

		for (const FCortexAINode& Decorator : Node.Decorators)
		{
			const bool bComposite = Decorator.Kind == ECortexAINodeKind::CompositeDecorator;
			if (bComposite)
			{
				for (const FCortexAINode& Inner : Decorator.Decorators)
				{
					Check(Inner, Parent);
				}
			}
			else
			{
				Check(Decorator, Parent);
			}
			// The engine clamps neither injected decorators nor unlinked inner ones.
			if (!Decorator.bInjected)
			{
				for (const UBTNode* Clamped : bComposite ? Decorator.Linked : TArray<UBTNode*>{ Decorator.Instance })
				{
					CheckAbortMode(Clamped, Decorator.Id, Parent);
				}
			}
		}
		for (const FCortexAINode& Service : Node.Services)
		{
			Check(Service, Parent);
		}

		if (Node.Kind == ECortexAINodeKind::Composite)
		{
			if (Node.Instance && Node.Instance->IsA<UBTComposite_SimpleParallel>())
			{
				bool bComplete = Node.Children.Num() == 2;
				if (Node.GraphNode)
				{
					bComplete = true;
					for (const UEdGraphPin* Pin : Node.GraphNode->Pins)
					{
						bComplete &= Pin->Direction != EGPD_Output || !Pin->LinkedTo.IsEmpty();
					}
				}
				if (!bComplete)
				{
					Add(Errors, Node.Id, TEXT("SimpleParallel needs both a main task and a background branch"));
				}
			}
			else if (Node.Children.IsEmpty())
			{
				Add(Warnings, Node.Id, TEXT("Composite has no children"));
			}
			for (const FCortexAINode& Child : Node.Children)
			{
				Check(Child, Cast<UBTCompositeNode>(Node.Instance));
			}
		}
	}
};
}

FCortexCommandResult FCortexAITreeReadOps::List(const TSharedPtr<FJsonObject>& Params)
{
	return CortexAI::ListAssets(Params, UBehaviorTree::StaticClass(), TEXT("trees"));
}

FCortexCommandResult FCortexAITreeReadOps::Get(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	UBehaviorTree* Tree = CortexAI::LoadAsset<UBehaviorTree>(Params, Error);
	if (!Tree)
	{
		return Error;
	}

	bool bProperties = true;
	Params->TryGetBoolField(TEXT("include_properties"), bProperties);
	FString NodeId;
	Params->TryGetStringField(TEXT("node"), NodeId);

	const FCortexAITreeView View = CortexAI::BuildTreeView(Tree);
	const FCortexAINode* Start = View.bHasRoot ? &View.Root : nullptr;
	if (!NodeId.IsEmpty())
	{
		Start = nullptr;
		CortexAI::ForEachNode(View, [&Start, &NodeId](const FCortexAINode& Node)
		{
			if (Node.Id == NodeId)
			{
				Start = &Node;
			}
		});
		if (!Start)
		{
			return CortexAI::Fail(CortexErrorCodes::NodeNotFound, FString::Printf(TEXT("Node not found: %s"), *NodeId));
		}
	}

	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Tree->GetPathName());
	Data->SetStringField(TEXT("blackboard"), Tree->BlackboardAsset ? Tree->BlackboardAsset->GetPathName() : FString());
	Data->SetBoolField(TEXT("has_graph"), View.bHasGraph);
	Data->SetNumberField(TEXT("node_count"), Start ? CortexAI::CountNodes(*Start) : 0);
	if (Start)
	{
		Data->SetObjectField(TEXT("root"), CortexAI::NodeToJson(*Start, bProperties));
	}
	if (NodeId.IsEmpty() && !View.Unconnected.IsEmpty())
	{
		TArray<TSharedPtr<FJsonValue>> Unconnected;
		for (const FCortexAINode& Node : View.Unconnected)
		{
			Unconnected.Add(MakeShared<FJsonValueObject>(CortexAI::NodeToJson(Node, bProperties)));
		}
		Data->SetArrayField(TEXT("unconnected"), Unconnected);
	}
	Data->SetObjectField(TEXT("fingerprint"), CortexAI::MakeFingerprint(Tree));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexAITreeReadOps::Validate(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	UBehaviorTree* Tree = CortexAI::LoadAsset<UBehaviorTree>(Params, Error);
	if (!Tree)
	{
		return Error;
	}

	const FCortexAITreeView View = CortexAI::BuildTreeView(Tree);
	FValidation Validation;
	Validation.Tree = Tree;
	if (!View.bHasRoot)
	{
		FValidation::Add(Validation.Errors, FString(), TEXT("Tree has no root composite"));
	}
	else
	{
		if (View.Root.Kind != ECortexAINodeKind::Composite)
		{
			FValidation::Add(Validation.Errors, View.Root.Id, TEXT("Root node is not a composite"));
		}
		Validation.Check(View.Root, nullptr);
	}
	for (const FCortexAINode& Node : View.Unconnected)
	{
		FValidation::Add(Validation.Warnings, Node.Id, TEXT("Node is not connected to the tree"));
	}

	TArray<FCortexAITreeRef> Refs;
	CortexAI::CollectTreeRefs(View, Refs);
	for (const FCortexAITreeRef& Ref : Refs)
	{
		const FString Broken = CortexAI::DescribeBrokenRef(Ref.Ref, Tree->BlackboardAsset);
		if (!Broken.IsEmpty())
		{
			FValidation::Add(Validation.Errors, Ref.NodeId, FString::Printf(TEXT("%s: %s"), *Ref.Node->GetNodeName(), *Broken));
		}
	}

	const bool bCompiled = View.bHasRoot && CortexAI::IsRuntimeInSync(Tree, View);
	if (View.bHasRoot && !bCompiled)
	{
		FValidation::Add(Validation.Errors, FString(),
			TEXT("Runtime tree is out of sync with the editor graph; open and save the tree in the editor"));
	}

	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Tree->GetPathName());
	Data->SetBoolField(TEXT("valid"), Validation.Errors.IsEmpty());
	Data->SetBoolField(TEXT("compiled"), bCompiled);
	Data->SetArrayField(TEXT("errors"), Validation.Errors);
	Data->SetArrayField(TEXT("warnings"), Validation.Warnings);
	return FCortexCommandRouter::Success(Data);
}
