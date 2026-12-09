#include "Operations/CortexBPGraphMetricsOps.h"
#include "CortexEngineCompat.h"

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexBlueprintModule.h"
#include "CortexEditorUtils.h"
#include "CortexGraphTree.h"
#include "CortexGraphNodeVariation.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphNode_Comment.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "K2Node_Composite.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_Event.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_IfThenElse.h"
#include "K2Node_Knot.h"
#include "K2Node_Select.h"
#include "K2Node_Switch.h"
#include "K2Node_VariableGet.h"
#include "Misc/PackageName.h"
#include "Operations/CortexBPAssetOps.h"
#include "Operations/CortexBPGraphExecReach.h"
#include "Operations/CortexBPGraphReachability.h"
#include "UObject/ObjectRedirector.h"

namespace
{
	constexpr int32 MaxUnreachableNodeIds = 50;

	/**
	 * The destination of an ObjectRedirector stored at AssetPath, or an empty string when the asset is
	 * not a redirector. Reads the Asset Registry tag, so the answer does not depend on loading either object.
	 */
	FString FindRedirectorDestinationPath(const FString& AssetPath)
	{
		IAssetRegistry* AssetRegistry = IAssetRegistry::Get();
		if (AssetRegistry == nullptr)
		{
			return FString();
		}
		// Match LoadBlueprint's mounted-path normalization so a project-relative request still reports its redirector.
		const FString NormalizedPath = FCortexEditorUtils::NormalizeMountedContentPath(AssetPath);
		const FString ObjectPath = FPackageName::ExportTextPathToObjectPath(
			NormalizedPath.IsEmpty() ? AssetPath : NormalizedPath);
		const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
		// A package-only path has no object delimiter; UE's load retry uses the package short name as the object name.
		const FString ObjectName = ObjectPath.Contains(TEXT(".")) || ObjectPath.Contains(TEXT(":"))
			? FPackageName::ObjectPathToObjectName(ObjectPath)
			: FPackageName::GetShortName(PackageName);
		if (PackageName.IsEmpty() || ObjectName.IsEmpty())
		{
			return FString();
		}

		TArray<FAssetData> Assets;
		AssetRegistry->GetAssetsByPackageName(FName(*PackageName), Assets, /*bIncludeOnlyOnDiskAssets=*/true, /*bSkipARFilteredAssets=*/false);
		for (const FAssetData& Asset : Assets)
		{
			if (!Asset.IsValid() || Asset.AssetName.ToString() != ObjectName)
			{
				continue;
			}
			if (Asset.AssetClassPath != UObjectRedirector::StaticClass()->GetClassPathName())
			{
				return FString();
			}
			const FAssetTagValueRef DestinationTag = Asset.TagsAndValues.FindTag(TEXT("DestinationObject"));
			return DestinationTag.IsSet()
				? FPackageName::ExportTextPathToObjectPath(DestinationTag.AsString())
				: FString();
		}
		return FString();
	}

	/** Adds redirector provenance so a metrics payload is never silently read as the requested live asset. */
	void AddRedirectorProvenance(const TSharedPtr<FJsonObject>& Data, const FString& RequestedAssetPath)
	{
		if (!Data.IsValid())
		{
			return;
		}
		const FString Destination = FindRedirectorDestinationPath(RequestedAssetPath);
		if (!Destination.IsEmpty())
		{
			Data->SetStringField(TEXT("resolved_from_redirector"), Destination);
		}
	}

	struct FLogicCounts
	{
		int32 Functional = 0;
		int32 Conditionals = 0;
		/** Reached macro/collapsed instances whose bodies the functional count represents (a recursive instance contributes no body). */
		int32 MacroInstances = 0;
		/** Functional nodes counted inside those bodies; the expansion part of Functional. */
		int32 ExpansionNodes = 0;
	};

	enum class EEntryKind : uint8
	{
		Event,
		Function,
		Input,
		CustomEvent,
		BoundEvent
	};

	struct FEntryMetrics
	{
		const UEdGraph* Graph = nullptr;
		const UEdGraphNode* Node = nullptr;
		FString Name;
		EEntryKind Kind = EEntryKind::Event;
		bool bLive = false;
		FLogicCounts Counts;
		int32 VariableGets = 0;
		int32 MaxGetterFanout = 0;
	};

	const TCHAR* KindToString(const EEntryKind Kind)
	{
		switch (Kind)
		{
		case EEntryKind::Event:
			return TEXT("event");
		case EEntryKind::Function:
			return TEXT("function");
		case EEntryKind::Input:
			return TEXT("input");
		case EEntryKind::CustomEvent:
			return TEXT("custom_event");
		case EEntryKind::BoundEvent:
			return TEXT("bound_event");
		}
		return TEXT("event");
	}

	bool IsCommentOrKnot(const UEdGraphNode* Node)
	{
		return Node->IsA<UEdGraphNode_Comment>() || Node->IsA<UK2Node_Knot>();
	}

	/** Counted as logic: enabled, and not a comment, knot, or function result. */
	bool IsFunctionalNode(const UEdGraphNode* Node)
	{
		return Node->IsNodeEnabled() && !IsCommentOrKnot(Node) && !Node->IsA<UK2Node_FunctionResult>();
	}

	bool IsConditionalNode(const UEdGraphNode* Node)
	{
		if (Node->IsA<UK2Node_IfThenElse>() || Node->IsA<UK2Node_Switch>() || Node->IsA<UK2Node_Select>()
			|| FCortexGraphNodeVariation::IsConditionalVariableGet(Node))
		{
			return true;
		}
		const UK2Node_DynamicCast* DynamicCast = Cast<UK2Node_DynamicCast>(Node);
		return DynamicCast && !DynamicCast->IsNodePure();
	}

	using CortexBPGraphReachability::FReachContext;
	using CortexBPGraphReachability::GetInnerGraph;
	using CortexBPGraphReachability::IsExpandableNode;
	using CortexBPGraphReachability::IsStructuralTunnel;

	bool HasLinkedExecOutput(const UEdGraphNode* Node)
	{
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin && Pin->Direction == EGPD_Output && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec
				&& Pin->LinkedTo.Num() > 0)
			{
				return true;
			}
		}
		return false;
	}

	/**
	 * Functional/conditional count of what a context reached. A macro or composite instance is replaced by the nodes its own
	 * context reached; an unresolved instance counts as the node itself, a recursive one adds nothing (its ancestor counts it).
	 * MacroInstances/ExpansionNodes make that weighting explicit: Functional = direct nodes + ExpansionNodes.
	 */
	void CountContext(const FReachContext& Context, FLogicCounts& InOutCounts)
	{
		for (const UEdGraphNode* Node : Context.Reached)
		{
			if (!Node || (Context.IsRoot() && CortexBPGraphReachability::IsEntryNode(Node))
				|| IsStructuralTunnel(Node) || !IsFunctionalNode(Node))
			{
				continue;
			}

			if (IsExpandableNode(Node))
			{
				if (const FReachContext* Child = Context.FindChild(Node))
				{
					FLogicCounts ChildCounts;
					CountContext(*Child, ChildCounts);
					++InOutCounts.MacroInstances;
					InOutCounts.MacroInstances += ChildCounts.MacroInstances;
					InOutCounts.Functional += ChildCounts.Functional;
					InOutCounts.Conditionals += ChildCounts.Conditionals;
					// The child's whole functional count is expansion; nested expansion is already part of it.
					InOutCounts.ExpansionNodes += ChildCounts.Functional;
					continue;
				}
				if (GetInnerGraph(Node))
				{
					// Recursive: the node is replaced by nothing in the expanded unit, so it still counts as an instance.
					++InOutCounts.MacroInstances;
					continue;
				}
			}

			++InOutCounts.Functional;
			if (IsConditionalNode(Node))
			{
				++InOutCounts.Conditionals;
			}
		}
	}

	EEntryKind ClassifyEntry(const UEdGraphNode* Node)
	{
		if (Node->IsA<UK2Node_FunctionEntry>())
		{
			return EEntryKind::Function;
		}
		if (Node->IsA<UK2Node_ComponentBoundEvent>())
		{
			return EEntryKind::BoundEvent;
		}
		if (Node->IsA<UK2Node_CustomEvent>())
		{
			return EEntryKind::CustomEvent;
		}
		if (Node->IsA<UK2Node_Event>())
		{
			return EEntryKind::Event;
		}
		return EEntryKind::Input;
	}

	FString GetEntryName(const UEdGraph* Graph, const UEdGraphNode* Node, const EEntryKind Kind)
	{
		switch (Kind)
		{
		case EEntryKind::Function:
			return Graph->GetName();
		case EEntryKind::BoundEvent:
		{
			const UK2Node_ComponentBoundEvent* Bound = CastChecked<UK2Node_ComponentBoundEvent>(Node);
			return FString::Printf(TEXT("%s.%s"),
				*Bound->ComponentPropertyName.ToString(), *Bound->DelegatePropertyName.ToString());
		}
		case EEntryKind::CustomEvent:
			return CastChecked<UK2Node_CustomEvent>(Node)->CustomFunctionName.ToString();
		case EEntryKind::Event:
		{
			const FName MemberName = CastChecked<UK2Node_Event>(Node)->EventReference.GetMemberName();
			if (!MemberName.IsNone())
			{
				return MemberName.ToString();
			}
			break;
		}
		case EEntryKind::Input:
			break;
		}
		return Node->GetNodeTitle(ENodeTitleType::ListView).ToString();
	}

	/**
	 * Distinct consumer nodes of an output pin. A boundary edge is translated instead of counted: a wire into a reached
	 * macro/composite continues to the consumers of the matching entry tunnel pin inside it, and a wire into an exit tunnel
	 * continues to the consumers of the matching output pin of the owning instance.
	 */
	void CollectConsumers(const FReachContext& Context, const UEdGraphPin* Output, TSet<TPair<const FReachContext*, const UEdGraphNode*>>& OutConsumers)
	{
		for (const UEdGraphPin* Linked : Output->LinkedTo)
		{
			const UEdGraphNode* Consumer = Linked ? Linked->GetOwningNode() : nullptr;
			if (!Consumer)
			{
				continue;
			}

			if (IsStructuralTunnel(Consumer))
			{
				const UEdGraphPin* InstanceOutput = (Context.Parent && Context.Instance)
					? Context.Instance->FindPin(Linked->PinName, EGPD_Output) : nullptr;
				if (InstanceOutput)
				{
					CollectConsumers(*Context.Parent, InstanceOutput, OutConsumers);
				}
				continue;
			}

			if (const FReachContext* Child = Context.FindChild(Consumer))
			{
				for (const UEdGraphNode* InnerNode : Child->Graph->Nodes)
				{
					const UEdGraphPin* EntryPin = IsStructuralTunnel(InnerNode) ? InnerNode->FindPin(Linked->PinName, EGPD_Output) : nullptr;
					if (EntryPin)
					{
						CollectConsumers(*Child, EntryPin, OutConsumers);
					}
				}
				continue;
			}

			OutConsumers.Add(TPair<const FReachContext*, const UEdGraphNode*>(&Context, Consumer));
		}
	}

	/** Variable getters of the context and of every instance it expanded; fan-out is measured over the expanded consumers. */
	void MeasureGetters(const FReachContext& Context, FEntryMetrics& InOutMetrics)
	{
		for (const UEdGraphNode* Node : Context.Reached)
		{
			if (!Node || !Node->IsA<UK2Node_VariableGet>())
			{
				continue;
			}

			TSet<TPair<const FReachContext*, const UEdGraphNode*>> Consumers;
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (Pin && Pin->Direction == EGPD_Output)
				{
					CollectConsumers(Context, Pin, Consumers);
				}
			}
			++InOutMetrics.VariableGets;
			InOutMetrics.MaxGetterFanout = FMath::Max(InOutMetrics.MaxGetterFanout, Consumers.Num());
		}
		for (const TPair<const UEdGraphNode*, TUniquePtr<FReachContext>>& Pair : Context.Children)
		{
			MeasureGetters(*Pair.Value, InOutMetrics);
		}
	}

	void MeasureEntry(const FReachContext& Root, FEntryMetrics& InOutMetrics)
	{
		CountContext(Root, InOutMetrics.Counts);
		MeasureGetters(Root, InOutMetrics);
	}

	/** Reads an optional strictly-positive integer threshold. Returns false and fills OutError when invalid. */
	bool ReadThreshold(const TSharedPtr<FJsonObject>& Thresholds, const TCHAR* Field, int32& InOutValue, FString& OutError)
	{
		const TSharedPtr<FJsonValue> FieldValue = Thresholds.IsValid() ? Thresholds->TryGetField(Field) : nullptr;
		if (!FieldValue.IsValid() || FieldValue->IsNull())
		{
			return true;
		}

		double Value = 0.0;
		if (!Thresholds->TryGetNumberField(Field, Value)
			|| Value < 1.0 || Value > static_cast<double>(MAX_int32) || FMath::FloorToDouble(Value) != Value)
		{
			OutError = FString::Printf(TEXT("thresholds.%s must be a positive integer"), Field);
			return false;
		}
		InOutValue = static_cast<int32>(Value);
		return true;
	}

	TSharedRef<FJsonValueString> StringValue(const FString& Value)
	{
		return MakeShared<FJsonValueString>(Value);
	}

	/**
	 * Appends one {graph[, graph_guid][, subgraph], count, node_ids} row; no-op for an empty node list. graph_guid is published
	 * only for a graph nested below a root graph, so a Blueprint without nested graphs keeps its existing rows.
	 */
	void AddNodeRow(TArray<TSharedPtr<FJsonValue>>& Rows, int32& InOutTotal, const UEdGraph* Graph, const UEdGraph* Subgraph,
		const TSet<const UEdGraph*>& NestedGraphs, const TArray<const UEdGraphNode*>& Nodes)
	{
		if (Nodes.IsEmpty())
		{
			return;
		}

		TArray<TSharedPtr<FJsonValue>> NodeIds;
		for (const UEdGraphNode* Node : Nodes)
		{
			if (NodeIds.Num() >= MaxUnreachableNodeIds)
			{
				break;
			}
			NodeIds.Add(StringValue(Node->GetName()));
		}

		TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
		Row->SetStringField(TEXT("graph"), Graph ? Graph->GetName() : FString());
		if (Graph && NestedGraphs.Contains(Graph))
		{
			Row->SetStringField(TEXT("graph_guid"), Graph->GraphGuid.ToString());
		}
		if (Subgraph)
		{
			Row->SetStringField(TEXT("subgraph"), Subgraph->GetName());
		}
		Row->SetNumberField(TEXT("count"), Nodes.Num());
		Row->SetArrayField(TEXT("node_ids"), NodeIds);
		Rows.Add(MakeShared<FJsonValueObject>(Row));
		InOutTotal += Nodes.Num();
	}

	/** One inner graph with the union of the nodes its instances' contexts reached, and the graph that holds the first instance. */
	struct FInnerGraphReach
	{
		const UEdGraph* Inner = nullptr;
		const UEdGraph* OuterGraph = nullptr;
		TSet<UEdGraphNode*> Reached;
	};

	void CollectInnerGraphs(const FReachContext& Context, TArray<FInnerGraphReach>& OutInnerGraphs)
	{
		for (const TPair<const UEdGraphNode*, TUniquePtr<FReachContext>>& Pair : Context.Children)
		{
			const FReachContext& Child = *Pair.Value;
			FInnerGraphReach* Existing = OutInnerGraphs.FindByPredicate(
				[&Child](const FInnerGraphReach& Candidate) { return Candidate.Inner == Child.Graph; });
			if (!Existing)
			{
				Existing = &OutInnerGraphs.AddDefaulted_GetRef();
				Existing->Inner = Child.Graph;
				Existing->OuterGraph = Pair.Key->GetGraph();
			}
			Existing->Reached.Append(Child.Reached);
			CollectInnerGraphs(Child, OutInnerGraphs);
		}
	}

	/**
	 * Seeds one entry exactly as graph_metrics measures it: a disabled entry seeds nothing, a function entry also seeds its results
	 * when the function is pure or its single result is unwired (the pure feeders then compute the return value), and the data
	 * closure is expanded.
	 */
	void SeedEntryForMetrics(const UEdGraph* Graph, UEdGraphNode* Node, const TArray<UEdGraphNode*>& FunctionResults, FReachContext& Root)
	{
		(void)Graph;
		Root.SeedEntry(Node);
		const UK2Node_FunctionEntry* FunctionEntry = Cast<UK2Node_FunctionEntry>(Node);
		if (FunctionEntry && Root.Reached.Contains(Node))
		{
			// A result with no exec wire from the entry is logic only for a pure function or a function whose single
			// result is simply unwired. Any other exec-unreachable result is dead code and is reported as unreachable.
			const bool bPure = (FunctionEntry->GetExtraFlags() & FUNC_BlueprintPure) != 0;
			const bool bSoleUnwiredResult = FunctionResults.Num() == 1 && !HasLinkedExecOutput(Node);
			if (bPure || bSoleUnwiredResult)
			{
				for (UEdGraphNode* ResultNode : FunctionResults)
				{
					Root.AddNode(ResultNode);
				}
			}
		}
		Root.ExpandDataClosure();
	}

	/** Every node a context and the contexts of the macro/composite instances it expanded reached. */
	void AppendContextNodes(const FReachContext& Context, TSet<const UEdGraphNode*>& OutNodes)
	{
		for (const UEdGraphNode* Node : Context.Reached)
		{
			OutNodes.Add(Node);
		}
		for (const TPair<const UEdGraphNode*, TUniquePtr<FReachContext>>& Pair : Context.Children)
		{
			AppendContextNodes(*Pair.Value, OutNodes);
		}
	}

	/**
	 * The data input pins of the owning composite that the nodes a context reached read through the body's entry tunnel: an inner
	 * entry depends on exactly those outer producers, never on the composite's other data inputs.
	 */
	void CollectCompositeDataInputs(const FReachContext& Context, const UK2Node_Composite* Owner, TArray<const UEdGraphPin*>& OutInputPins)
	{
		// Entry tunnel outputs a previous crossing fed straight into this graph (no reached node reads them through an input pin).
		for (const FName TunnelPin : Context.GetSeededEntryTunnelPins())
		{
			const UEdGraphPin* InstanceInput = Owner->FindPin(TunnelPin, EGPD_Input);
			if (InstanceInput && InstanceInput->PinType.PinCategory != UEdGraphSchema_K2::PC_Exec)
			{
				OutInputPins.AddUnique(InstanceInput);
			}
		}
		for (const UEdGraphNode* Node : Context.Reached)
		{
			if (!Node)
			{
				continue;
			}
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (!Pin || Pin->Direction != EGPD_Input || Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
				{
					continue;
				}
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					const UEdGraphNode* Producer = Linked ? Linked->GetOwningNodeUnchecked() : nullptr;
					const UK2Node_Tunnel* Tunnel = IsStructuralTunnel(Producer) ? Cast<UK2Node_Tunnel>(Producer) : nullptr;
					if (!Tunnel || !Tunnel->bCanHaveOutputs || Tunnel->bCanHaveInputs)
					{
						continue;
					}
					const UEdGraphPin* InstanceInput = Owner->FindPin(Linked->PinName, EGPD_Input);
					if (InstanceInput && InstanceInput->PinType.PinCategory != UEdGraphSchema_K2::PC_Exec)
					{
						OutInputPins.AddUnique(InstanceInput);
					}
				}
			}
		}
	}
}

FCortexCommandResult FCortexBPGraphMetricsOps::GraphMetrics(const TSharedPtr<FJsonObject>& Params)
{
	const bool bHasAssetPath = Params.IsValid() && Params->HasField(TEXT("asset_path"));
	const bool bHasAssetPaths = Params.IsValid() && Params->HasField(TEXT("asset_paths"));
	if (bHasAssetPath && bHasAssetPaths)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("asset_path and asset_paths are exclusive: pass one Blueprint or a list"));
	}
	FString AssetPath;
	TArray<FString> AssetPaths;
	if (bHasAssetPaths)
	{
		const TArray<TSharedPtr<FJsonValue>>* PathValues = nullptr;
		if (!Params->TryGetArrayField(TEXT("asset_paths"), PathValues) || PathValues == nullptr || PathValues->IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_paths must be a non-empty array of asset path strings"));
		}
		for (const TSharedPtr<FJsonValue>& PathValue : *PathValues)
		{
			FString Entry;
			if (!PathValue.IsValid() || PathValue->Type != EJson::String || !PathValue->TryGetString(Entry) || Entry.IsEmpty())
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_paths entries must be non-empty strings"));
			}
			AssetPaths.Add(Entry);
		}
	}
	else if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: asset_path (or asset_paths for several Blueprints)"));
	}

	FThresholds Thresholds;
	const TSharedPtr<FJsonValue> ThresholdsValue = Params->TryGetField(TEXT("thresholds"));
	if (ThresholdsValue.IsValid() && !ThresholdsValue->IsNull())
	{
		const TSharedPtr<FJsonObject>* ThresholdsPtr = nullptr;
		if (!ThresholdsValue->TryGetObject(ThresholdsPtr) || !ThresholdsPtr || !ThresholdsPtr->IsValid())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("thresholds must be an object"));
		}

		for (const auto& Pair : (*ThresholdsPtr)->Values)
		{
			const FString Key = CortexEngineCompat::JsonKeyToString(Pair.Key);
			if (Key != TEXT("max_nodes_per_entry") && Key != TEXT("max_nodes_per_blueprint"))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(
					TEXT("Unknown thresholds key '%s'; allowed: max_nodes_per_entry, max_nodes_per_blueprint"), *Key));
			}
		}

		FString ThresholdError;
		if (!ReadThreshold(*ThresholdsPtr, TEXT("max_nodes_per_entry"), Thresholds.MaxNodesPerEntry, ThresholdError)
			|| !ReadThreshold(*ThresholdsPtr, TEXT("max_nodes_per_blueprint"), Thresholds.MaxNodesPerBlueprint, ThresholdError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ThresholdError);
		}
	}

	if (bHasAssetPaths)
	{
		// One per-asset payload identical to the single-asset response; an asset that cannot be loaded is an error row, not a failure.
		TArray<TSharedPtr<FJsonValue>> Assets;
		for (const FString& BatchPath : AssetPaths)
		{
			FString BatchLoadError;
			const UBlueprint* BatchBlueprint = FCortexBPAssetOps::LoadBlueprint(BatchPath, BatchLoadError);
			if (BatchBlueprint != nullptr)
			{
				const TSharedPtr<FJsonObject> Metrics = BuildGraphMetrics(BatchBlueprint, BatchPath, Thresholds);
				AddRedirectorProvenance(Metrics, BatchPath);
				Assets.Add(MakeShared<FJsonValueObject>(Metrics));
				continue;
			}
			TSharedPtr<FJsonObject> ErrorBody = MakeShared<FJsonObject>();
			ErrorBody->SetStringField(TEXT("code"), CortexErrorCodes::BlueprintNotFound);
			ErrorBody->SetStringField(TEXT("message"), BatchLoadError);
			TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
			Row->SetStringField(TEXT("asset_path"), BatchPath);
			Row->SetObjectField(TEXT("error"), ErrorBody);
			Assets.Add(MakeShared<FJsonValueObject>(Row));
		}
		TSharedPtr<FJsonObject> Batch = MakeShared<FJsonObject>();
		Batch->SetNumberField(TEXT("count"), Assets.Num());
		Batch->SetArrayField(TEXT("assets"), Assets);
		return FCortexCommandRouter::Success(Batch);
	}

	FString LoadError;
	UBlueprint* Blueprint = FCortexBPAssetOps::LoadBlueprint(AssetPath, LoadError);
	if (!Blueprint)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, LoadError);
	}

	const TSharedPtr<FJsonObject> Metrics = BuildGraphMetrics(Blueprint, AssetPath, Thresholds);
	AddRedirectorProvenance(Metrics, AssetPath);
	return FCortexCommandRouter::Success(Metrics);
}

TSharedPtr<FJsonObject> FCortexBPGraphMetricsOps::BuildGraphMetrics(
	const UBlueprint* Blueprint, const FString& AssetPath, const FThresholds& Thresholds)
{
	const int32 MaxNodesPerEntry = Thresholds.MaxNodesPerEntry;
	const int32 MaxNodesPerBlueprint = Thresholds.MaxNodesPerBlueprint;

	// K2-derived schemas (including UWidgetGraphSchema) except animation and state machine graphs, whose
	// pose-flow networks have no event/exec semantics. The graph type is asked of the schema so no anim module is linked.
	// Macro graphs are not measured on their own; they count only where a macro instance expands them.
	TArray<const UEdGraph*> Graphs;
	const auto AddMeasurableGraph = [&Graphs](const UEdGraph* Graph)
	{
		if (Graph && Graph->Schema && Graph->Schema->IsChildOf(UEdGraphSchema_K2::StaticClass())
			&& !CortexBPGraphReachability::IsAnimationOrStateMachineGraph(Graph))
		{
			Graphs.Add(Graph);
			return true;
		}
		return false;
	};
	for (const UEdGraph* Graph : Blueprint->UbergraphPages)
	{
		AddMeasurableGraph(Graph);
	}
	for (const UEdGraph* Graph : Blueprint->FunctionGraphs)
	{
		AddMeasurableGraph(Graph);
	}
	for (const FBPInterfaceDescription& Interface : Blueprint->ImplementedInterfaces)
	{
		for (const UEdGraph* Graph : Interface.Graphs)
		{
			AddMeasurableGraph(Graph);
		}
	}

	// Every authored node of the Blueprint's own graphs (root graphs and the graphs nested below them, collapsed bodies and their
	// tunnels included; comments and reroute knots never), counted once each and independently of the expanded functional count.
	TSet<const UEdGraphNode*> AuthoredNodes;
	// Graphs nested below a measured root graph that a node publishes through GetSubGraphs(). Composite bodies are skipped: the
	// reachability walk already follows a composite instance into its body.
	TSet<const UEdGraph*> NestedGraphs;
	// Entries whose nested graphs were not catalogued (depth limit): what lies below them was not measured.
	TArray<FCortexGraphTreeEntry> CutEntries;
	{
		TArray<FCortexGraphTreeEntry> Tree;
		FCortexGraphTree::Collect(Blueprint, Tree);
		for (const FCortexGraphTreeEntry& TreeEntry : Tree)
		{
			const UEdGraph* TreeGraph = TreeEntry.Graph;
			if ((TreeEntry.RootKind == ECortexGraphKind::Ubergraph || TreeEntry.RootKind == ECortexGraphKind::Function
					|| TreeEntry.RootKind == ECortexGraphKind::Macro || TreeEntry.RootKind == ECortexGraphKind::InterfaceImpl)
				&& TreeGraph && TreeGraph->Schema && TreeGraph->Schema->IsChildOf(UEdGraphSchema_K2::StaticClass())
				&& !CortexBPGraphReachability::IsAnimationOrStateMachineGraph(TreeGraph)
				&& TreeGraph->GetTypedOuter<UBlueprint>() == Blueprint)
			{
				for (const UEdGraphNode* AuthoredNode : TreeGraph->Nodes)
				{
					if (AuthoredNode && !IsCommentOrKnot(AuthoredNode))
					{
						AuthoredNodes.Add(AuthoredNode);
					}
				}
				// A macro graph is counted here but never measured below: its truncation is reported here so an undercount is not silent.
				if (TreeEntry.RootKind == ECortexGraphKind::Macro && TreeEntry.bChildrenTruncated)
				{
					CutEntries.Add(TreeEntry);
				}
			}
			if (TreeEntry.RootKind != ECortexGraphKind::Ubergraph && TreeEntry.RootKind != ECortexGraphKind::Function
				&& TreeEntry.RootKind != ECortexGraphKind::InterfaceImpl)
			{
				continue;
			}
			if (TreeEntry.bChildrenTruncated)
			{
				CutEntries.Add(TreeEntry);
			}
			if (TreeEntry.bRoot || TreeEntry.Kind == TEXT("composite"))
			{
				continue;
			}
			if (AddMeasurableGraph(TreeEntry.Graph))
			{
				NestedGraphs.Add(TreeEntry.Graph);
			}
		}
	}

	TArray<FEntryMetrics> Entries;
	// One merged context per graph over its live entries: the distinct union behind the Blueprint totals and the inner-graph findings.
	TMap<const UEdGraph*, TUniquePtr<FReachContext>> LiveRoots;
	TArray<TSharedPtr<FJsonValue>> UnreachableArray;
	TArray<TSharedPtr<FJsonValue>> DisabledArray;
	int32 TotalUnreachable = 0;
	int32 TotalDisabled = 0;
	int32 TotalEntryNodes = 0;
	int32 TotalResultNodes = 0;

	for (const UEdGraph* Graph : Graphs)
	{
		TSet<UEdGraphNode*> GraphReachable;
		TArray<UEdGraphNode*> FunctionResults;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node && Node->IsA<UK2Node_FunctionResult>() && Node->IsNodeEnabled())
			{
				FunctionResults.Add(Node);
			}
		}

		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (!Node || !CortexBPGraphReachability::IsEntryNode(Node))
			{
				continue;
			}

			// A disabled entry seeds nothing: the compiler prunes it and everything only it reaches.
			FReachContext Root(Graph, nullptr, nullptr);
			SeedEntryForMetrics(Graph, Node, FunctionResults, Root);
			GraphReachable.Append(Root.Reached);

			FEntryMetrics Metrics;
			Metrics.Graph = Graph;
			Metrics.Node = Node;
			Metrics.Kind = ClassifyEntry(Node);
			Metrics.Name = GetEntryName(Graph, Node, Metrics.Kind);
			Metrics.bLive = CortexBPGraphReachability::IsLiveEntry(Node);
			if (Metrics.bLive)
			{
				MeasureEntry(Root, Metrics);
				TUniquePtr<FReachContext>& Merged = LiveRoots.FindOrAdd(Graph);
				if (!Merged)
				{
					Merged = MakeUnique<FReachContext>(Graph, nullptr, nullptr);
				}
				Merged->MergeFrom(Root);
			}
			Entries.Add(MoveTemp(Metrics));
		}

		TArray<const UEdGraphNode*> UnreachableNodes;
		TArray<const UEdGraphNode*> DisabledNodes;
		for (const UEdGraphNode* Node : Graph->Nodes)
		{
			if (!Node || IsCommentOrKnot(Node))
			{
				continue;
			}
			if (!Node->IsNodeEnabled())
			{
				DisabledNodes.Add(Node);
			}
			else if (CortexBPGraphReachability::IsEntryNode(Node))
			{
				++TotalEntryNodes;
			}
			else if (!GraphReachable.Contains(const_cast<UEdGraphNode*>(Node)))
			{
				UnreachableNodes.Add(Node);
			}
			else if (Node->IsA<UK2Node_FunctionResult>())
			{
				++TotalResultNodes;
			}
		}
		AddNodeRow(UnreachableArray, TotalUnreachable, Graph, nullptr, NestedGraphs, UnreachableNodes);
		AddNodeRow(DisabledArray, TotalDisabled, Graph, nullptr, NestedGraphs, DisabledNodes);
	}

	// Macro and collapsed-graph contents: inner nodes that no entry tunnel reaches (or that are disabled) are reported
	// once per inner graph, with the owning graph and the inner graph's name.
	{
		TArray<FInnerGraphReach> InnerGraphs;
		for (const TPair<const UEdGraph*, TUniquePtr<FReachContext>>& Pair : LiveRoots)
		{
			CollectInnerGraphs(*Pair.Value, InnerGraphs);
		}
		InnerGraphs.Sort([](const FInnerGraphReach& A, const FInnerGraphReach& B)
		{
			return A.Inner->GetPathName() < B.Inner->GetPathName();
		});

		for (const FInnerGraphReach& InnerReach : InnerGraphs)
		{
			// Macros of other assets are counted by reachability but are not this Blueprint's findings.
			if (InnerReach.Inner->GetTypedOuter<UBlueprint>() != Blueprint)
			{
				continue;
			}

			TArray<const UEdGraphNode*> UnreachableNodes;
			TArray<const UEdGraphNode*> DisabledNodes;
			for (const UEdGraphNode* InnerNode : InnerReach.Inner->Nodes)
			{
				if (!InnerNode || IsCommentOrKnot(InnerNode) || IsStructuralTunnel(InnerNode))
				{
					continue;
				}
				if (!InnerNode->IsNodeEnabled())
				{
					DisabledNodes.Add(InnerNode);
				}
				else if (!InnerReach.Reached.Contains(const_cast<UEdGraphNode*>(InnerNode)))
				{
					UnreachableNodes.Add(InnerNode);
				}
			}
			AddNodeRow(UnreachableArray, TotalUnreachable, InnerReach.OuterGraph, InnerReach.Inner, NestedGraphs, UnreachableNodes);
			AddNodeRow(DisabledArray, TotalDisabled, InnerReach.OuterGraph, InnerReach.Inner, NestedGraphs, DisabledNodes);
		}
	}

	bool bHasTick = false;
	int32 TotalFunctional = 0;
	int32 TotalDirectFunctional = 0;
	int32 TotalMacroInstances = 0;
	int32 TotalExpansionNodes = 0;
	for (const TPair<const UEdGraph*, TUniquePtr<FReachContext>>& Pair : LiveRoots)
	{
		FLogicCounts Distinct;
		CountContext(*Pair.Value, Distinct);
		TotalFunctional += Distinct.Functional;
		TotalDirectFunctional += Distinct.Functional - Distinct.ExpansionNodes;
		TotalMacroInstances += Distinct.MacroInstances;
		TotalExpansionNodes += Distinct.ExpansionNodes;
	}
	int32 GhostCount = 0;
	TArray<TSharedPtr<FJsonValue>> EntryArray;
	TArray<TSharedPtr<FJsonValue>> GhostArray;
	TArray<TSharedPtr<FJsonValue>> ViolationArray;

	for (const FEntryMetrics& Metrics : Entries)
	{
		TSharedPtr<FJsonObject> EntryObject = MakeShared<FJsonObject>();
		EntryObject->SetStringField(TEXT("graph"), Metrics.Graph->GetName());
		if (NestedGraphs.Contains(Metrics.Graph))
		{
			EntryObject->SetStringField(TEXT("graph_guid"), Metrics.Graph->GraphGuid.ToString());
		}
		EntryObject->SetStringField(TEXT("name"), Metrics.Name);
		EntryObject->SetStringField(TEXT("kind"), KindToString(Metrics.Kind));
		EntryObject->SetStringField(TEXT("node_id"), Metrics.Node->GetName());
		EntryObject->SetBoolField(TEXT("live"), Metrics.bLive);
		EntryObject->SetNumberField(TEXT("functional_nodes"), Metrics.Counts.Functional);
		// #317: the expanded unit is split so the authored unit (all_nodes) can be reconciled with it.
		EntryObject->SetNumberField(TEXT("direct_functional_nodes"), Metrics.Counts.Functional - Metrics.Counts.ExpansionNodes);
		EntryObject->SetNumberField(TEXT("macro_instances"), Metrics.Counts.MacroInstances);
		EntryObject->SetNumberField(TEXT("macro_expansion_nodes"), Metrics.Counts.ExpansionNodes);
		EntryObject->SetNumberField(TEXT("conditionals"), Metrics.Counts.Conditionals);
		EntryObject->SetNumberField(TEXT("variable_gets"), Metrics.VariableGets);
		EntryObject->SetNumberField(TEXT("max_getter_fanout"), Metrics.MaxGetterFanout);
		EntryArray.Add(MakeShared<FJsonValueObject>(EntryObject));

		if (!Metrics.bLive)
		{
			++GhostCount;
			TSharedPtr<FJsonObject> GhostObject = MakeShared<FJsonObject>();
			GhostObject->SetStringField(TEXT("graph"), Metrics.Graph->GetName());
			if (NestedGraphs.Contains(Metrics.Graph))
			{
				GhostObject->SetStringField(TEXT("graph_guid"), Metrics.Graph->GraphGuid.ToString());
			}
			GhostObject->SetStringField(TEXT("name"), Metrics.Name);
			GhostObject->SetStringField(TEXT("node_id"), Metrics.Node->GetName());
			GhostArray.Add(MakeShared<FJsonValueObject>(GhostObject));
			continue;
		}

		if (Metrics.Kind == EEntryKind::Event && (Metrics.Name == TEXT("ReceiveTick") || Metrics.Name == TEXT("Tick")))
		{
			bHasTick = true;
		}

		if (Metrics.Counts.Functional > MaxNodesPerEntry)
		{
			TSharedPtr<FJsonObject> Violation = MakeShared<FJsonObject>();
			Violation->SetStringField(TEXT("scope"), TEXT("entry"));
			Violation->SetStringField(TEXT("graph"), Metrics.Graph->GetName());
			if (NestedGraphs.Contains(Metrics.Graph))
			{
				Violation->SetStringField(TEXT("graph_guid"), Metrics.Graph->GraphGuid.ToString());
			}
			Violation->SetStringField(TEXT("name"), Metrics.Name);
			Violation->SetNumberField(TEXT("functional_nodes"), Metrics.Counts.Functional);
			Violation->SetNumberField(TEXT("limit"), MaxNodesPerEntry);
			ViolationArray.Add(MakeShared<FJsonValueObject>(Violation));
		}
	}

	if (TotalFunctional > MaxNodesPerBlueprint)
	{
		TSharedPtr<FJsonObject> Violation = MakeShared<FJsonObject>();
		Violation->SetStringField(TEXT("scope"), TEXT("blueprint"));
		Violation->SetNumberField(TEXT("functional_nodes"), TotalFunctional);
		Violation->SetNumberField(TEXT("limit"), MaxNodesPerBlueprint);
		ViolationArray.Add(MakeShared<FJsonValueObject>(Violation));
	}

	TSharedPtr<FJsonObject> Totals = MakeShared<FJsonObject>();
	Totals->SetNumberField(TEXT("functional_nodes"), TotalFunctional);
	// Same weighting contract as the entries: functional_nodes = direct_functional_nodes + macro_expansion_nodes.
	Totals->SetNumberField(TEXT("direct_functional_nodes"), TotalDirectFunctional);
	Totals->SetNumberField(TEXT("macro_instances"), TotalMacroInstances);
	Totals->SetNumberField(TEXT("macro_expansion_nodes"), TotalExpansionNodes);
	Totals->SetNumberField(TEXT("unreachable_nodes"), TotalUnreachable);
	Totals->SetNumberField(TEXT("disabled_nodes"), TotalDisabled);
	Totals->SetNumberField(TEXT("ghost_entries"), GhostCount);
	Totals->SetNumberField(TEXT("entries"), Entries.Num());
	Totals->SetNumberField(TEXT("entry_nodes"), TotalEntryNodes);
	Totals->SetNumberField(TEXT("result_nodes"), TotalResultNodes);
	// Unique authored nodes of the Blueprint's own graphs, never the expanded functional count.
	Totals->SetNumberField(TEXT("all_nodes"), AuthoredNodes.Num());

	TSharedPtr<FJsonObject> ThresholdsOut = MakeShared<FJsonObject>();
	ThresholdsOut->SetNumberField(TEXT("max_nodes_per_entry"), MaxNodesPerEntry);
	ThresholdsOut->SetNumberField(TEXT("max_nodes_per_blueprint"), MaxNodesPerBlueprint);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetBoolField(TEXT("has_tick"), bHasTick);
	Data->SetObjectField(TEXT("totals"), Totals);
	Data->SetArrayField(TEXT("entries"), EntryArray);
	Data->SetArrayField(TEXT("unreachable"), UnreachableArray);
	Data->SetArrayField(TEXT("disabled"), DisabledArray);
	Data->SetArrayField(TEXT("ghost_entries"), GhostArray);
	Data->SetObjectField(TEXT("thresholds"), ThresholdsOut);
	Data->SetArrayField(TEXT("violations"), ViolationArray);
	FCortexGraphTree::AppendTruncation(CutEntries, Data);
	return Data;
}

FString FCortexBPGraphMetricsOps::EntryName(const UEdGraph* Graph, const UEdGraphNode* Node)
{
	return GetEntryName(Graph, Node, ClassifyEntry(Node));
}

void FCortexBPGraphMetricsOps::CollectLiveEntryReaches(const UEdGraph* Graph, TArray<FLiveEntryReach>& OutEntries)
{
	TArray<UEdGraphNode*> FunctionResults;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (Node && Node->IsA<UK2Node_FunctionResult>() && Node->IsNodeEnabled())
		{
			FunctionResults.Add(Node);
		}
	}
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		// An inner graph's entry tunnel is a boundary, and so is a collapsed graph or macro instance seeded without an exec input
		// (an output-only gateway): the events inside its body are the entries, reached through the instance below.
		if (!Node || !CortexBPGraphReachability::IsEntryNode(Node) || IsStructuralTunnel(Node) || IsExpandableNode(Node)
			|| !CortexBPGraphReachability::IsLiveEntry(Node))
		{
			continue;
		}
		FReachContext Root(Graph, nullptr, nullptr);
		SeedEntryForMetrics(Graph, Node, FunctionResults, Root);
		FLiveEntryReach& Entry = OutEntries.AddDefaulted_GetRef();
		Entry.Name = GetEntryName(Graph, Node, ClassifyEntry(Node));
		Entry.NodeGuid = Node->NodeGuid;
		AppendContextNodes(Root, Entry.Reached);

		// An entry inside a collapsed graph continues out of the body, up through every enclosing collapsed graph, and the outer
		// nodes it reaches carry this entry's identity. Only what this entry actually uses crosses: the composite outputs matching
		// the exit tunnel pins it reached (exec), and the producers of the composite data inputs its reached nodes read through the
		// entry tunnel (data). The composite itself is never a blanket data source.
		const UEdGraph* CurrentGraph = Graph;
		const FReachContext* CurrentContext = &Root;
		TUniquePtr<FReachContext> OuterHolder;
		while (true)
		{
			const UK2Node_Composite* Owner = Cast<UK2Node_Composite>(CurrentGraph->GetOuter());
			const UEdGraph* OuterGraph = Owner != nullptr ? Owner->GetGraph() : nullptr;
			if (Owner == nullptr || Owner->BoundGraph != CurrentGraph || OuterGraph == nullptr)
			{
				break;
			}
			TArray<const UEdGraphPin*> DataInputs;
			CollectCompositeDataInputs(*CurrentContext, Owner, DataInputs);
			const TArray<FName> ExitPins = CurrentContext->GetReachedExitPins().Array();
			if (ExitPins.IsEmpty() && DataInputs.IsEmpty())
			{
				break;
			}
			TUniquePtr<FReachContext> Next = MakeUnique<FReachContext>(OuterGraph, nullptr, nullptr);
			Next->SeedFromInstanceOutputs(const_cast<UK2Node_Composite*>(Owner), ExitPins);
			Next->SeedDataProducers(DataInputs);
			Next->ExpandDataClosure();
			AppendContextNodes(*Next, Entry.Reached);
			OuterHolder = MoveTemp(Next);
			CurrentContext = OuterHolder.Get();
			CurrentGraph = OuterGraph;
		}
	}
}
