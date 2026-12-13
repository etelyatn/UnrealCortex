#include "Operations/CortexMetaSoundReadOps.h"

#include "CortexCommandRouter.h"
#include "MetasoundDocumentInterface.h"
#include "MetasoundSource.h"
#include "Operations/CortexMetaSoundAsset.h"

namespace CortexMetaSound
{
	namespace
	{
		const TCHAR* FormatToString(EMetaSoundOutputAudioFormat Format)
		{
			switch (Format)
			{
			case EMetaSoundOutputAudioFormat::Mono:
				return TEXT("mono");

			case EMetaSoundOutputAudioFormat::Stereo:
				return TEXT("stereo");

			case EMetaSoundOutputAudioFormat::Quad:
				return TEXT("quad");

			case EMetaSoundOutputAudioFormat::FiveDotOne:
				return TEXT("5.1");

			case EMetaSoundOutputAudioFormat::SevenDotOne:
				return TEXT("7.1");

			case EMetaSoundOutputAudioFormat::ChannelAgnostic:
				return TEXT("channel_agnostic");

			default:
				return TEXT("unknown");
			}
		}

		const FMetasoundFrontendNode* FindNodeById(
			const FMetasoundFrontendGraph& Graph,
			const FGuid& NodeId)
		{
			return Graph.Nodes.FindByPredicate([&NodeId](const FMetasoundFrontendNode& Node)
			{
				return Node.GetID() == NodeId;
			});
		}

		FString FindVertexName(
			const FMetasoundFrontendGraph& Graph,
			const FGuid& NodeId,
			const FGuid& VertexId,
			bool bOutput)
		{
			const FMetasoundFrontendNode* Node = FindNodeById(Graph, NodeId);
			if (Node == nullptr)
			{
				return FString();
			}

			const TArray<FMetasoundFrontendVertex>& Vertices = bOutput ? Node->Interface.Outputs : Node->Interface.Inputs;
			const FMetasoundFrontendVertex* Vertex = Vertices.FindByPredicate(
				[&VertexId](const FMetasoundFrontendVertex& Candidate)
				{
					return Candidate.VertexID == VertexId;
				});
			return Vertex != nullptr ? Vertex->Name.ToString() : FString();
		}

		TSharedPtr<FJsonObject> MakeClassJson(const FMetasoundFrontendClass* Class)
		{
			TSharedPtr<FJsonObject> ClassJson = MakeShared<FJsonObject>();
			if (Class == nullptr)
			{
				ClassJson->SetStringField(TEXT("namespace"), FString());
				ClassJson->SetStringField(TEXT("name"), FString());
				ClassJson->SetStringField(TEXT("variant"), FString());
				ClassJson->SetStringField(TEXT("full_name"), FString());
				ClassJson->SetStringField(TEXT("type"), TEXT("Unknown"));
				return ClassJson;
			}

			const FMetasoundFrontendClassName& ClassName = Class->Metadata.GetClassName();
			ClassJson->SetStringField(TEXT("namespace"), ClassName.Namespace.ToString());
			ClassJson->SetStringField(TEXT("name"), ClassName.Name.ToString());
			ClassJson->SetStringField(TEXT("variant"), ClassName.Variant.ToString());
			ClassJson->SetStringField(TEXT("full_name"), ClassName.ToString());
			ClassJson->SetStringField(TEXT("type"), LexToString(Class->Metadata.GetType()));
			return ClassJson;
		}
	} // namespace

	TArray<TSharedPtr<FJsonValue>> MakePagesJson(const TArray<FPageRef>& Pages)
	{
		TArray<TSharedPtr<FJsonValue>> PageValues;
		PageValues.Reserve(Pages.Num());
		for (const FPageRef& Page : Pages)
		{
			TSharedPtr<FJsonObject> PageJson = MakeShared<FJsonObject>();
			PageJson->SetStringField(TEXT("name"), Page.Name.ToString());
			PageJson->SetStringField(TEXT("id"), FormatPageId(Page.Id));
			PageJson->SetBoolField(TEXT("is_default"), Page.bIsDefault);
			PageValues.Add(MakeShared<FJsonValueObject>(PageJson));
		}
		return PageValues;
	}

	TSharedPtr<FJsonObject> BuildGraphDocument(UObject* Asset, const FPageRef& Page)
	{
		const IMetaSoundDocumentInterface* DocumentInterface = Cast<IMetaSoundDocumentInterface>(Asset);
		if (DocumentInterface == nullptr)
		{
			return nullptr;
		}

		const FMetasoundFrontendDocument& Document = DocumentInterface->GetConstDocument();
		const FMetasoundFrontendGraph* Graph = Document.RootGraph.FindConstGraph(Page.Id);
		if (Graph == nullptr)
		{
			return nullptr;
		}

		TSet<FGuid> ConnectedInputs;
		TSet<FGuid> ConnectedOutputs;
		for (const FMetasoundFrontendEdge& Edge : Graph->Edges)
		{
			ConnectedInputs.Add(Edge.ToVertexID);
			ConnectedOutputs.Add(Edge.FromVertexID);
		}

		TArray<TSharedPtr<FJsonValue>> NodeValues;
		NodeValues.Reserve(Graph->Nodes.Num());
		for (const FMetasoundFrontendNode& Node : Graph->Nodes)
		{
			const FMetasoundFrontendClass* Class = FindDependency(Document, Node.ClassID);

			TSharedPtr<FJsonObject> NodeJson = MakeShared<FJsonObject>();
			NodeJson->SetStringField(TEXT("id"), FormatPageId(Node.GetID()));
			NodeJson->SetStringField(TEXT("name"), Node.Name.ToString());
			NodeJson->SetStringField(TEXT("class_id"), FormatPageId(Node.ClassID));
			NodeJson->SetObjectField(TEXT("class"), MakeClassJson(Class));

			TArray<TSharedPtr<FJsonValue>> InputValues;
			InputValues.Reserve(Node.Interface.Inputs.Num());
			for (const FMetasoundFrontendVertex& Input : Node.Interface.Inputs)
			{
				TSharedPtr<FJsonObject> InputJson = MakeShared<FJsonObject>();
				InputJson->SetStringField(TEXT("name"), Input.Name.ToString());
				InputJson->SetStringField(TEXT("type"), Input.TypeName.ToString());
				InputJson->SetBoolField(TEXT("connected"), ConnectedInputs.Contains(Input.VertexID));

				const FMetasoundFrontendLiteral Default = ResolveInputDefault(Node, Input, Class, Page.Id);
				if (const TSharedPtr<FJsonValue> DefaultJson = LiteralToJson(Default))
				{
					InputJson->SetField(TEXT("default"), DefaultJson);
				}

				InputValues.Add(MakeShared<FJsonValueObject>(InputJson));
			}
			NodeJson->SetArrayField(TEXT("inputs"), InputValues);

			TArray<TSharedPtr<FJsonValue>> OutputValues;
			OutputValues.Reserve(Node.Interface.Outputs.Num());
			for (const FMetasoundFrontendVertex& Output : Node.Interface.Outputs)
			{
				TSharedPtr<FJsonObject> OutputJson = MakeShared<FJsonObject>();
				OutputJson->SetStringField(TEXT("name"), Output.Name.ToString());
				OutputJson->SetStringField(TEXT("type"), Output.TypeName.ToString());
				OutputJson->SetBoolField(TEXT("connected"), ConnectedOutputs.Contains(Output.VertexID));
				OutputValues.Add(MakeShared<FJsonValueObject>(OutputJson));
			}
			NodeJson->SetArrayField(TEXT("outputs"), OutputValues);

			NodeValues.Add(MakeShared<FJsonValueObject>(NodeJson));
		}

		TArray<TSharedPtr<FJsonValue>> EdgeValues;
		EdgeValues.Reserve(Graph->Edges.Num());
		for (const FMetasoundFrontendEdge& Edge : Graph->Edges)
		{
			TSharedPtr<FJsonObject> FromJson = MakeShared<FJsonObject>();
			FromJson->SetStringField(TEXT("node"), FormatPageId(Edge.FromNodeID));
			FromJson->SetStringField(TEXT("output"), FindVertexName(*Graph, Edge.FromNodeID, Edge.FromVertexID, true));

			TSharedPtr<FJsonObject> ToJson = MakeShared<FJsonObject>();
			ToJson->SetStringField(TEXT("node"), FormatPageId(Edge.ToNodeID));
			ToJson->SetStringField(TEXT("input"), FindVertexName(*Graph, Edge.ToNodeID, Edge.ToVertexID, false));

			TSharedPtr<FJsonObject> EdgeJson = MakeShared<FJsonObject>();
			EdgeJson->SetObjectField(TEXT("from"), FromJson);
			EdgeJson->SetObjectField(TEXT("to"), ToJson);
			EdgeValues.Add(MakeShared<FJsonValueObject>(EdgeJson));
		}

		const FMetasoundFrontendClassInterface& Interface = Document.RootGraph.GetDefaultInterface();

		TArray<TSharedPtr<FJsonValue>> InputValues;
		InputValues.Reserve(Interface.Inputs.Num());
		for (const FMetasoundFrontendClassInput& Input : Interface.Inputs)
		{
			TSharedPtr<FJsonObject> InputJson = MakeShared<FJsonObject>();
			InputJson->SetStringField(TEXT("name"), Input.Name.ToString());
			InputJson->SetStringField(TEXT("type"), Input.TypeName.ToString());

			FMetasoundFrontendLiteral Default = MakeTypeDefaultLiteral(Input.TypeName);
			if (const FMetasoundFrontendLiteral* PageDefault = Input.FindConstDefault(Page.Id))
			{
				Default = *PageDefault;
			}
			else if (Input.GetDefaults().Num() > 0)
			{
				Default = Input.GetDefaults()[0].Literal;
			}

			if (const TSharedPtr<FJsonValue> DefaultJson = LiteralToJson(Default))
			{
				InputJson->SetField(TEXT("default"), DefaultJson);
			}
			InputValues.Add(MakeShared<FJsonValueObject>(InputJson));
		}

		TArray<TSharedPtr<FJsonValue>> OutputValues;
		OutputValues.Reserve(Interface.Outputs.Num());
		for (const FMetasoundFrontendClassOutput& Output : Interface.Outputs)
		{
			TSharedPtr<FJsonObject> OutputJson = MakeShared<FJsonObject>();
			OutputJson->SetStringField(TEXT("name"), Output.Name.ToString());
			OutputJson->SetStringField(TEXT("type"), Output.TypeName.ToString());
			OutputValues.Add(MakeShared<FJsonValueObject>(OutputJson));
		}

		const TArray<FPageRef> Pages = ListPages(Document);

		TSharedPtr<FJsonObject> PageJson = MakeShared<FJsonObject>();
		PageJson->SetStringField(TEXT("name"), Page.Name.ToString());
		PageJson->SetStringField(TEXT("id"), FormatPageId(Page.Id));

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), Asset->GetPathName());
		Data->SetStringField(TEXT("asset_class"), AssetClassName(Asset));
		if (const UMetaSoundSource* Source = Cast<UMetaSoundSource>(Asset))
		{
			Data->SetStringField(TEXT("format"), FormatToString(Source->OutputFormat));
			Data->SetBoolField(TEXT("one_shot"), Source->IsOneShot());
		}
		Data->SetObjectField(TEXT("page"), PageJson);
		Data->SetArrayField(TEXT("pages"), MakePagesJson(Pages));
		Data->SetArrayField(TEXT("nodes"), NodeValues);
		Data->SetArrayField(TEXT("edges"), EdgeValues);
		Data->SetArrayField(TEXT("inputs"), InputValues);
		Data->SetArrayField(TEXT("outputs"), OutputValues);

		if (const TSharedPtr<FJsonObject> Fingerprint = MakeFingerprint(Asset))
		{
			Data->SetObjectField(TEXT("fingerprint"), Fingerprint);
		}

		return Data;
	}

	FCortexCommandResult GetGraph(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		FCortexCommandResult Error;
		if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, Error))
		{
			return Error;
		}

		UObject* Asset = nullptr;
		FString ResolvedPath;
		if (!LoadMetaSoundAsset(AssetPath, Asset, ResolvedPath, Error))
		{
			return Error;
		}

		const IMetaSoundDocumentInterface* DocumentInterface = Cast<IMetaSoundDocumentInterface>(Asset);
		if (DocumentInterface == nullptr)
		{
			return InvalidOperationError(FString::Printf(
				TEXT("'%s' does not implement the MetaSound document interface"), *ResolvedPath));
		}

		FPageRef Page;
		if (!ResolvePage(DocumentInterface->GetConstDocument(), Params, /*bForWrite=*/false, Page, Error))
		{
			return Error;
		}

		const TSharedPtr<FJsonObject> Data = BuildGraphDocument(Asset, Page);
		if (!Data.IsValid())
		{
			return InvalidOperationError(FString::Printf(
				TEXT("Could not read the graph page of '%s'"), *ResolvedPath));
		}

		return FCortexCommandRouter::Success(Data);
	}
} // namespace CortexMetaSound
