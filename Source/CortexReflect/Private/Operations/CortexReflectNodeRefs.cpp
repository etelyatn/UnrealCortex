#include "Operations/CortexReflectNodeRefs.h"

#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "Engine/Blueprint.h"
#include "Features/IModularFeatures.h"
#include "IPropertyAccessEditor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Composite.h"
#include "K2Node_ConstructObjectFromClass.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_SpawnActorFromClass.h"
#include "K2Node_Variable.h"
#include "UObject/UnrealType.h"

namespace CortexReflectNodeRefs
{
namespace
{
constexpr int32 MaxSubgraphDepth = 16;

void VisitGraph(
	const UEdGraph* TopGraph,
	const UEdGraph* Graph,
	const FString& SubgraphPath,
	const int32 Depth,
	const TFunctionRef<void(const UEdGraph*, const FString&, const UEdGraphNode*)>& Visitor)
{
	if (!Graph || Depth > MaxSubgraphDepth)
	{
		return;
	}
	for (const UEdGraphNode* Node : Graph->Nodes)
	{
		if (!Node)
		{
			continue;
		}
		Visitor(TopGraph, SubgraphPath, Node);
	}

	// Child graphs: composite (collapsed) graphs and the graphs the animation editor keeps in SubGraphs (state machines, states,
	// transitions, blend spaces). A composite's bound graph is normally also in SubGraphs, so it is visited once.
	TArray<const UEdGraph*> Children;
	for (const UEdGraph* Child : Graph->SubGraphs)
	{
		Children.AddUnique(Child);
	}
	for (const UEdGraphNode* Node : Graph->Nodes)
	{
		if (const UK2Node_Composite* Composite = Cast<UK2Node_Composite>(Node))
		{
			Children.AddUnique(Composite->BoundGraph);
		}
	}
	for (const UEdGraph* Child : Children)
	{
		if (Child && Child != Graph)
		{
			const FString Name = Child->GetName();
			VisitGraph(TopGraph, Child, SubgraphPath.IsEmpty() ? Name : FString::Printf(TEXT("%s.%s"), *SubgraphPath, *Name), Depth + 1, Visitor);
		}
	}
}

UClass* GetClassPinDefault(const UK2Node_ConstructObjectFromClass* Node)
{
	const UEdGraphPin* ClassPin = Node->GetClassPin();
	return ClassPin ? Cast<UClass>(ClassPin->DefaultObject) : nullptr;
}
}

UClass* GetCastTargetClass(const UEdGraphNode* Node)
{
	const UK2Node_DynamicCast* CastNode = Cast<UK2Node_DynamicCast>(Node);
	return CastNode ? CastNode->TargetType.Get() : nullptr;
}

UClass* GetSpawnedClass(const UEdGraphNode* Node)
{
	const UK2Node_SpawnActorFromClass* SpawnNode = Cast<UK2Node_SpawnActorFromClass>(Node);
	return SpawnNode ? GetClassPinDefault(SpawnNode) : nullptr;
}

UClass* GetCreatedWidgetClass(const UEdGraphNode* Node)
{
	static const FName CreateWidgetNodeName(TEXT("K2Node_CreateWidget"));
	const UK2Node_ConstructObjectFromClass* ConstructNode = Cast<UK2Node_ConstructObjectFromClass>(Node);
	if (!ConstructNode)
	{
		return nullptr;
	}
	for (const UClass* NodeClass = ConstructNode->GetClass(); NodeClass; NodeClass = NodeClass->GetSuperClass())
	{
		if (NodeClass->GetFName() == CreateWidgetNodeName)
		{
			return GetClassPinDefault(ConstructNode);
		}
	}
	return nullptr;
}

FString GetNodeClassLabel(const UEdGraphNode* Node)
{
	if (!Node)
	{
		return FString();
	}
	const UClass* NodeClass = Node->GetClass();
	return FString(NodeClass->GetPrefixCPP()) + NodeClass->GetName();
}

const UClass* GetCallMemberOwner(const UK2Node_CallFunction* Node, const UClass* Context)
{
	if (!Node)
	{
		return nullptr;
	}
	const UClass* Owner = Node->FunctionReference.GetMemberParentClass(const_cast<UClass*>(Context));
	if (!Owner)
	{
		const UFunction* Function = Node->GetTargetFunction();
		Owner = Function ? Function->GetOwnerClass() : nullptr;
	}
	return Owner ? Owner->GetAuthoritativeClass() : nullptr;
}

void ForEachNode(
	const UBlueprint* Blueprint,
	TFunctionRef<void(const UEdGraph* TopGraph, const FString& SubgraphPath, const UEdGraphNode* Node)> Visitor)
{
	if (!Blueprint)
	{
		return;
	}
	TArray<const UEdGraph*> TopGraphs;
	for (const TArray<TObjectPtr<UEdGraph>>* List : {&Blueprint->UbergraphPages, &Blueprint->FunctionGraphs, &Blueprint->MacroGraphs, &Blueprint->DelegateSignatureGraphs})
	{
		for (const UEdGraph* Graph : *List)
		{
			TopGraphs.Add(Graph);
		}
	}
	for (const FBPInterfaceDescription& Description : Blueprint->ImplementedInterfaces)
	{
		for (const UEdGraph* Graph : Description.Graphs)
		{
			TopGraphs.Add(Graph);
		}
	}
	for (const UEdGraph* Graph : TopGraphs)
	{
		VisitGraph(Graph, Graph, FString(), 0, Visitor);
	}
}

const UClass* GetVariableMemberOwner(const UK2Node_Variable* Node, const UClass* Context)
{
	if (!Node || !Context || Node->VariableReference.IsLocalScope())
	{
		return nullptr;
	}
	// A self-context reference resolves to the scanning Blueprint's class; an external one to its declared member parent.
	UClass* Owner = Node->VariableReference.GetMemberParentClass(const_cast<UClass*>(Context));
	return Owner ? Owner->GetAuthoritativeClass() : nullptr;
}

bool ForEachPropertyAccessFunction(const UEdGraphNode* Node, TFunctionRef<void(const UFunction*)> Visitor)
{
	if (!Node || Node->GetClass()->GetName() != TEXT("K2Node_PropertyAccess"))
	{
		return false;
	}
	const UBlueprint* Blueprint = Node->GetTypedOuter<UBlueprint>();
	const UStruct* Context = Blueprint
		? (Blueprint->SkeletonGeneratedClass ? static_cast<const UStruct*>(Blueprint->SkeletonGeneratedClass)
											 : static_cast<const UStruct*>(Blueprint->GeneratedClass))
		: nullptr;
	const FArrayProperty* PathProperty = FindFProperty<FArrayProperty>(Node->GetClass(), TEXT("Path"));
	if (!Context || !PathProperty || !CastField<FStrProperty>(PathProperty->Inner))
	{
		return false;
	}

	TArray<FString> Path;
	UEdGraphNode* MutableNode = const_cast<UEdGraphNode*>(Node);
	FScriptArrayHelper Helper(PathProperty, PathProperty->ContainerPtrToValuePtr<void>(MutableNode));
	Path.Reserve(Helper.Num());
	for (int32 Index = 0; Index < Helper.Num(); ++Index)
	{
		Path.Add(*reinterpret_cast<const FString*>(Helper.GetRawPtr(Index)));
	}
	if (Path.IsEmpty() || !IModularFeatures::Get().IsModularFeatureAvailable(TEXT("PropertyAccessEditor")))
	{
		return false;
	}

	IPropertyAccessEditor& Editor =
		IModularFeatures::Get().GetModularFeature<IPropertyAccessEditor>(TEXT("PropertyAccessEditor"));
	IPropertyAccessEditor::FResolvePropertyAccessArgs Args;
	Args.FunctionFunction = [&Visitor](int32, UFunction* Function, FProperty*)
	{
		if (Function)
		{
			Visitor(Function);
		}
	};
	return Editor.ResolvePropertyAccess(Context, Path, Args).Result == EPropertyAccessResolveResult::Succeeded;
}
}
