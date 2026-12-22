#include "Operations/CortexAITreeModel.h"

#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BTCompositeNode.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/BTTaskNode.h"
#include "BehaviorTreeGraph.h"
#include "BehaviorTreeGraphNode.h"
#include "BehaviorTreeGraphNode_Composite.h"
#include "BehaviorTreeGraphNode_CompositeDecorator.h"
#include "BehaviorTreeGraphNode_Decorator.h"
#include "BehaviorTreeGraphNode_Root.h"
#include "BehaviorTreeGraphNode_Service.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraphPin.h"
#include "Operations/CortexAIAsset.h"
#include "UObject/UnrealType.h"

namespace
{
ECortexAINodeKind KindOfInstance(const UBTNode* Instance)
{
	if (Instance->IsA<UBTCompositeNode>())
	{
		return ECortexAINodeKind::Composite;
	}
	if (Instance->IsA<UBTDecorator>())
	{
		return ECortexAINodeKind::Decorator;
	}
	if (Instance->IsA<UBTService>())
	{
		return ECortexAINodeKind::Service;
	}
	return ECortexAINodeKind::Task;
}

FCortexAINode FromInstance(UBTNode* Instance)
{
	FCortexAINode Node;
	Node.Instance = Instance;
	Node.Kind = KindOfInstance(Instance);
	return Node;
}

/** Children pins of a graph node in pin order, each sorted the way UpdateAsset orders them. */
TArray<UBehaviorTreeGraphNode*> LinkedChildren(const UBehaviorTreeGraphNode* Node)
{
	TArray<UBehaviorTreeGraphNode*> Children;
	for (const UEdGraphPin* Pin : Node->Pins)
	{
		if (Pin->Direction != EGPD_Output)
		{
			continue;
		}
		TArray<UBehaviorTreeGraphNode*> Linked;
		for (const UEdGraphPin* Other : Pin->LinkedTo)
		{
			if (UBehaviorTreeGraphNode* Child = Cast<UBehaviorTreeGraphNode>(Other->GetOwningNode()))
			{
				Linked.Add(Child);
			}
		}
		Linked.StableSort([](const UBehaviorTreeGraphNode& A, const UBehaviorTreeGraphNode& B) { return A.NodePosX < B.NodePosX; });
		Children.Append(Linked);
	}
	return Children;
}

/** The logic graph of a composite decorator: one entry per decorator node, null when its class is missing. */
TArray<UBTNode*> InnerDecorators(const UBehaviorTreeGraphNode_CompositeDecorator* Composite)
{
	TArray<UBTNode*> Result;
	if (const UEdGraph* BoundGraph = Composite->GetBoundGraph())
	{
		for (const UEdGraphNode* Inner : BoundGraph->Nodes)
		{
			// The logic graph's decorator node class is not exported.
			const FObjectProperty* Property = FindFProperty<FObjectProperty>(Inner->GetClass(), TEXT("NodeInstance"));
			if (Property)
			{
				Result.Add(Cast<UBTDecorator>(Property->GetObjectPropertyValue_InContainer(Inner)));
			}
		}
	}
	return Result;
}

TArray<UBTNode*> LinkedDecorators(const UBehaviorTreeGraphNode_CompositeDecorator* Composite)
{
	TArray<UBTDecorator*> Compiled;
	TArray<FBTDecoratorLogic> Operations;
	Composite->CollectDecoratorData(Compiled, Operations);
	return TArray<UBTNode*>(Compiled);
}

FCortexAINode FromSubNode(UBehaviorTreeGraphNode* GraphNode)
{
	FCortexAINode Node;
	Node.GraphNode = GraphNode;
	Node.Id = CortexAI::NodeId(GraphNode);
	Node.bInjected = GraphNode->bInjectedNode;
	if (const UBehaviorTreeGraphNode_CompositeDecorator* Composite = Cast<UBehaviorTreeGraphNode_CompositeDecorator>(GraphNode))
	{
		Node.Kind = ECortexAINodeKind::CompositeDecorator;
		for (UBTNode* Decorator : InnerDecorators(Composite))
		{
			FCortexAINode& Inner = Node.Decorators.AddDefaulted_GetRef();
			Inner.Instance = Decorator;
			Inner.Kind = ECortexAINodeKind::Decorator;
		}
		Node.Linked = LinkedDecorators(Composite);
		return Node;
	}
	Node.Instance = Cast<UBTNode>(GraphNode->NodeInstance);
	Node.Kind = Node.Instance
		? KindOfInstance(Node.Instance)
		: GraphNode->IsA<UBehaviorTreeGraphNode_Decorator>() ? ECortexAINodeKind::Decorator : ECortexAINodeKind::Service;
	return Node;
}

FCortexAINode FromGraphNode(UBehaviorTreeGraphNode* GraphNode, TSet<const UBehaviorTreeGraphNode*>& Visited)
{
	Visited.Add(GraphNode);
	FCortexAINode Node;
	Node.GraphNode = GraphNode;
	Node.Id = CortexAI::NodeId(GraphNode);
	Node.Instance = Cast<UBTNode>(GraphNode->NodeInstance);
	Node.Kind = Node.Instance
		? KindOfInstance(Node.Instance)
		: GraphNode->IsA<UBehaviorTreeGraphNode_Composite>() ? ECortexAINodeKind::Composite : ECortexAINodeKind::Task;
	for (UBehaviorTreeGraphNode* Decorator : GraphNode->Decorators)
	{
		if (Decorator)
		{
			Node.Decorators.Add(FromSubNode(Decorator));
		}
	}
	for (UBehaviorTreeGraphNode* Service : GraphNode->Services)
	{
		if (Service)
		{
			Node.Services.Add(FromSubNode(Service));
		}
	}
	for (UBehaviorTreeGraphNode* Child : LinkedChildren(GraphNode))
	{
		if (!Visited.Contains(Child))
		{
			Node.Children.Add(FromGraphNode(Child, Visited));
		}
	}
	return Node;
}

FCortexAINode FromRuntime(UBTNode* Instance)
{
	FCortexAINode Node = FromInstance(Instance);
	if (const UBTTaskNode* Task = Cast<UBTTaskNode>(Instance))
	{
		for (UBTService* Service : Task->Services)
		{
			if (Service)
			{
				Node.Services.Add(FromInstance(Service));
			}
		}
	}
	else if (const UBTCompositeNode* Composite = Cast<UBTCompositeNode>(Instance))
	{
		for (UBTService* Service : Composite->Services)
		{
			if (Service)
			{
				Node.Services.Add(FromInstance(Service));
			}
		}
		for (const FBTCompositeChild& Child : Composite->Children)
		{
			UBTNode* ChildNode = Child.ChildTask ? static_cast<UBTNode*>(Child.ChildTask) : static_cast<UBTNode*>(Child.ChildComposite);
			if (!ChildNode)
			{
				continue;
			}
			FCortexAINode& Added = Node.Children.Add_GetRef(FromRuntime(ChildNode));
			for (UBTDecorator* Decorator : Child.Decorators)
			{
				if (Decorator)
				{
					Added.Decorators.Add(FromInstance(Decorator));
				}
			}
		}
	}
	return Node;
}

void VisitNode(const FCortexAINode& Node, TFunctionRef<void(const FCortexAINode&)> Visit)
{
	Visit(Node);
	for (const FCortexAINode& Sub : Node.Decorators)
	{
		VisitNode(Sub, Visit);
	}
	for (const FCortexAINode& Sub : Node.Services)
	{
		VisitNode(Sub, Visit);
	}
	for (const FCortexAINode& Child : Node.Children)
	{
		VisitNode(Child, Visit);
	}
}

/** The decorator instances UpdateAsset compiles for a node, composite decorators flattened. */
TArray<const UBTNode*> CompiledDecorators(const FCortexAINode& Node)
{
	TArray<const UBTNode*> Result;
	for (const FCortexAINode& Decorator : Node.Decorators)
	{
		if (Decorator.bInjected)
		{
			continue;
		}
		if (Decorator.Kind == ECortexAINodeKind::CompositeDecorator)
		{
			Result.Append(Decorator.Linked);
		}
		else if (Decorator.Instance)
		{
			Result.Add(Decorator.Instance);
		}
	}
	return Result;
}

template <typename T>
bool SameNodes(const TArray<TObjectPtr<T>>& Runtime, const TArray<const UBTNode*>& Expected)
{
	if (Runtime.Num() != Expected.Num())
	{
		return false;
	}
	for (const TObjectPtr<T>& Node : Runtime)
	{
		if (!Expected.Contains(Node.Get()))
		{
			return false;
		}
	}
	return true;
}

TArray<const UBTNode*> Instances(const TArray<FCortexAINode>& Nodes)
{
	TArray<const UBTNode*> Result;
	for (const FCortexAINode& Node : Nodes)
	{
		if (Node.Instance)
		{
			Result.Add(Node.Instance);
		}
	}
	return Result;
}

bool CompositeInSync(const UBTCompositeNode* Runtime, const FCortexAINode& View)
{
	if (!SameNodes(Runtime->Services, Instances(View.Services)))
	{
		return false;
	}
	int32 Index = 0;
	for (const FCortexAINode& Child : View.Children)
	{
		if (!Child.Instance)
		{
			continue;
		}
		if (!Runtime->Children.IsValidIndex(Index))
		{
			return false;
		}
		const FBTCompositeChild& Info = Runtime->Children[Index++];
		if (!SameNodes(Info.Decorators, CompiledDecorators(Child)))
		{
			return false;
		}
		if (Child.Kind == ECortexAINodeKind::Composite)
		{
			if (Info.ChildComposite.Get() != Child.Instance || !CompositeInSync(Info.ChildComposite, Child))
			{
				return false;
			}
		}
		else if (Info.ChildTask.Get() != Child.Instance || !SameNodes(Info.ChildTask->Services, Instances(Child.Services)))
		{
			return false;
		}
	}
	return Index == Runtime->Children.Num();
}
}

const TCHAR* CortexAI::KindName(ECortexAINodeKind Kind)
{
	switch (Kind)
	{
	case ECortexAINodeKind::Composite:
		return TEXT("composite");
	case ECortexAINodeKind::Task:
		return TEXT("task");
	case ECortexAINodeKind::Decorator:
		return TEXT("decorator");
	case ECortexAINodeKind::Service:
		return TEXT("service");
	default:
		return TEXT("composite_decorator");
	}
}

FString CortexAI::NodeId(const UBehaviorTreeGraphNode* Node)
{
	return Node->NodeGuid.ToString(EGuidFormats::DigitsWithHyphens);
}

TArray<UBTNode*> CortexAI::SubNodeInstances(const UBehaviorTreeGraphNode* Node)
{
	TArray<UBTNode*> Result;
	if (const UBehaviorTreeGraphNode_CompositeDecorator* Composite = Cast<UBehaviorTreeGraphNode_CompositeDecorator>(Node))
	{
		Result = InnerDecorators(Composite);
		Result.Remove(nullptr);
	}
	else if (UBTNode* Instance = Cast<UBTNode>(Node->NodeInstance))
	{
		Result.Add(Instance);
	}
	return Result;
}

TArray<UBTNode*> CortexAI::CompiledSubNodeInstances(const UBehaviorTreeGraphNode* Node)
{
	const UBehaviorTreeGraphNode_CompositeDecorator* Composite = Cast<UBehaviorTreeGraphNode_CompositeDecorator>(Node);
	return Composite ? LinkedDecorators(Composite) : SubNodeInstances(Node);
}

FCortexAITreeView CortexAI::BuildTreeView(UBehaviorTree* Tree)
{
	FCortexAITreeView View;
	const UBehaviorTreeGraph* Graph = Cast<UBehaviorTreeGraph>(Tree->BTGraph);
	if (!Graph)
	{
		if (Tree->RootNode)
		{
			View.bHasRoot = true;
			View.Root = FromRuntime(Tree->RootNode);
			for (UBTDecorator* Decorator : Tree->RootDecorators)
			{
				if (Decorator)
				{
					View.Root.Decorators.Add(FromInstance(Decorator));
				}
			}
		}
		return View;
	}

	View.bHasGraph = true;
	TSet<const UBehaviorTreeGraphNode*> Visited;
	for (UEdGraphNode* GraphNode : Graph->Nodes)
	{
		if (const UBehaviorTreeGraphNode_Root* Root = Cast<UBehaviorTreeGraphNode_Root>(GraphNode))
		{
			const TArray<UBehaviorTreeGraphNode*> Children = LinkedChildren(Root);
			if (!Children.IsEmpty())
			{
				View.bHasRoot = true;
				View.Root = FromGraphNode(Children[0], Visited);
			}
			break;
		}
	}
	for (UEdGraphNode* GraphNode : Graph->Nodes)
	{
		UBehaviorTreeGraphNode* Node = Cast<UBehaviorTreeGraphNode>(GraphNode);
		if (Node && !Node->IsA<UBehaviorTreeGraphNode_Root>() && !Visited.Contains(Node))
		{
			View.Unconnected.Add(FromGraphNode(Node, Visited));
		}
	}
	return View;
}

void CortexAI::ForEachNode(const FCortexAITreeView& View, TFunctionRef<void(const FCortexAINode&)> Visit)
{
	if (View.bHasRoot)
	{
		VisitNode(View.Root, Visit);
	}
	for (const FCortexAINode& Node : View.Unconnected)
	{
		VisitNode(Node, Visit);
	}
}

int32 CortexAI::CountNodes(const FCortexAINode& Node)
{
	int32 Count = 1;
	if (Node.Kind != ECortexAINodeKind::CompositeDecorator)
	{
		for (const FCortexAINode& Sub : Node.Decorators)
		{
			Count += CountNodes(Sub);
		}
	}
	for (const FCortexAINode& Sub : Node.Services)
	{
		Count += CountNodes(Sub);
	}
	for (const FCortexAINode& Child : Node.Children)
	{
		Count += CountNodes(Child);
	}
	return Count;
}

TSharedRef<FJsonObject> CortexAI::NodeToJson(const FCortexAINode& Node, bool bProperties, bool bChildren)
{
	TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
	if (!Node.Id.IsEmpty())
	{
		Json->SetStringField(TEXT("node_id"), Node.Id);
	}
	Json->SetStringField(TEXT("node_type"), KindName(Node.Kind));
	if (Node.Instance)
	{
		Json->SetStringField(TEXT("class"), Node.Instance->GetClass()->GetName());
		Json->SetStringField(TEXT("class_path"), Node.Instance->GetClass()->GetPathName());
		Json->SetStringField(TEXT("name"), Node.Instance->GetNodeName());
		if (bProperties)
		{
			Json->SetObjectField(TEXT("properties"), EditedProperties(Node.Instance, true));
		}

		TArray<FCortexAIKeyRef> Refs;
		CollectKeyRefs(Node.Instance, Refs);
		TArray<TSharedPtr<FJsonValue>> Keys;
		for (const FCortexAIKeyRef& Ref : Refs)
		{
			if (!Ref.Key.IsNone())
			{
				TSharedRef<FJsonObject> Key = MakeShared<FJsonObject>();
				Key->SetStringField(TEXT("property"), Ref.Property);
				Key->SetStringField(TEXT("key"), Ref.Key.ToString());
				Keys.Add(MakeShared<FJsonValueObject>(Key));
			}
		}
		if (!Keys.IsEmpty())
		{
			Json->SetArrayField(TEXT("blackboard_keys"), Keys);
		}
	}
	else if (const UBehaviorTreeGraphNode_CompositeDecorator* Composite = Cast<UBehaviorTreeGraphNode_CompositeDecorator>(Node.GraphNode))
	{
		Json->SetStringField(TEXT("name"), Composite->CompositeName);
	}
	else
	{
		if (Node.GraphNode)
		{
			Json->SetStringField(TEXT("class"), Node.GraphNode->ClassData.GetClassName());
		}
		Json->SetBoolField(TEXT("missing_class"), true);
	}
	if (Node.bInjected)
	{
		Json->SetBoolField(TEXT("injected"), true);
	}

	auto SetNodes = [&](const TCHAR* Field, const TArray<FCortexAINode>& Nodes)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FCortexAINode& Child : Nodes)
		{
			Values.Add(MakeShared<FJsonValueObject>(NodeToJson(Child, bProperties, bChildren)));
		}
		Json->SetArrayField(Field, Values);
	};
	if (!Node.Decorators.IsEmpty())
	{
		SetNodes(TEXT("decorators"), Node.Decorators);
	}
	if (!Node.Services.IsEmpty())
	{
		SetNodes(TEXT("services"), Node.Services);
	}
	if (bChildren && Node.Kind == ECortexAINodeKind::Composite)
	{
		SetNodes(TEXT("children"), Node.Children);
	}
	return Json;
}

void CortexAI::CollectTreeRefs(const FCortexAITreeView& View, TArray<FCortexAITreeRef>& Out)
{
	ForEachNode(View, [&Out](const FCortexAINode& Node)
	{
		if (!Node.Instance || Node.bInjected)
		{
			return;
		}
		TArray<FCortexAIKeyRef> Refs;
		CollectKeyRefs(Node.Instance, Refs);
		for (FCortexAIKeyRef& Ref : Refs)
		{
			Out.Add({ Node.Id, Node.Instance, MoveTemp(Ref) });
		}
	});
}

FString CortexAI::DescribeBrokenRef(const FCortexAIKeyRef& Ref, const UBlackboardData* Blackboard)
{
	if (Ref.Key.IsNone())
	{
		return FString();
	}
	if (!Blackboard)
	{
		return FString::Printf(TEXT("%s names key '%s' but the tree has no blackboard"), *Ref.Property, *Ref.Key.ToString());
	}
	const FBlackboardEntry* Entry = FindKey(Blackboard, Ref.Key);
	if (!Entry)
	{
		return FString::Printf(TEXT("%s names missing key '%s'"), *Ref.Property, *Ref.Key.ToString());
	}
	if (!IsKeyTypeAccepted(Ref, Entry->KeyType))
	{
		return FString::Printf(TEXT("%s does not accept the type of key '%s'"), *Ref.Property, *Ref.Key.ToString());
	}
	return FString();
}

TSharedRef<FJsonObject> CortexAI::RefToJson(const UBehaviorTree* Tree, const FCortexAITreeRef& Ref)
{
	TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetStringField(TEXT("tree"), Tree->GetPathName());
	Json->SetStringField(TEXT("node_id"), Ref.NodeId);
	Json->SetStringField(TEXT("node_name"), Ref.Node->GetNodeName());
	Json->SetStringField(TEXT("node_class"), Ref.Node->GetClass()->GetName());
	Json->SetStringField(TEXT("property"), Ref.Ref.Property);
	Json->SetStringField(TEXT("key"), Ref.Ref.Key.ToString());
	return Json;
}

bool CortexAI::IsRuntimeInSync(const UBehaviorTree* Tree, const FCortexAITreeView& View)
{
	if (!View.bHasGraph)
	{
		return true;
	}
	if (!View.bHasRoot)
	{
		return Tree->RootNode == nullptr;
	}
	return Tree->RootNode && Tree->RootNode.Get() == View.Root.Instance
		&& SameNodes(Tree->RootDecorators, CompiledDecorators(View.Root))
		&& CompositeInSync(Tree->RootNode, View.Root);
}

EBTFlowAbortMode::Type CortexAI::ClampAbortMode(EBTFlowAbortMode::Type Mode, const UBTCompositeNode* Parent)
{
	const bool bSelf = Parent && Parent->CanAbortSelf()
		&& (Mode == EBTFlowAbortMode::Self || Mode == EBTFlowAbortMode::Both);
	const bool bLower = Parent && Parent->CanAbortLowerPriority()
		&& (Mode == EBTFlowAbortMode::LowerPriority || Mode == EBTFlowAbortMode::Both);
	if (bSelf && bLower)
	{
		return EBTFlowAbortMode::Both;
	}
	return bSelf ? EBTFlowAbortMode::Self : bLower ? EBTFlowAbortMode::LowerPriority : EBTFlowAbortMode::None;
}
