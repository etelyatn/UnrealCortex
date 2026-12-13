#include "Operations/CortexMetaSoundCompileOps.h"

#include "CortexCommandRouter.h"
#include "CortexMetaSoundErrorCodes.h"
#include "MetasoundDocumentInterface.h"
#include "Operations/CortexMetaSoundAsset.h"

namespace CortexMetaSound
{
	namespace
	{
		struct FDiagnostic
		{
			FString Severity;
			FString Code;
			FString NodeId;
			FString NodeName;
			FString Pin;
			FString Message;
		};

		TSharedPtr<FJsonObject> MakeDiagnosticJson(
			const FDiagnostic& Diagnostic)
		{
			TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
			Json->SetStringField(TEXT("severity"), Diagnostic.Severity);
			Json->SetStringField(TEXT("code"), Diagnostic.Code);
			Json->SetStringField(TEXT("node_id"), Diagnostic.NodeId);
			Json->SetStringField(TEXT("node_name"), Diagnostic.NodeName);
			Json->SetStringField(TEXT("pin"), Diagnostic.Pin);
			Json->SetStringField(TEXT("message"), Diagnostic.Message);
			return Json;
		}

		const FMetasoundFrontendVertex* FindVertexById(
			const TArray<FMetasoundFrontendVertex>& Vertices,
			const FGuid& VertexId)
		{
			return Vertices.FindByPredicate([&VertexId](const FMetasoundFrontendVertex& Vertex)
			{
				return Vertex.VertexID == VertexId;
			});
		}

		const FMetasoundFrontendNode* FindEdgeNodeById(
			const FMetasoundFrontendGraph& Graph,
			const FGuid& NodeId)
		{
			return Graph.Nodes.FindByPredicate([&NodeId](const FMetasoundFrontendNode& Node)
			{
				return Node.GetID() == NodeId;
			});
		}

		bool IsConnected(
			const FMetasoundFrontendGraph& Graph,
			const FGuid& NodeId,
			const FGuid& VertexId)
		{
			return Graph.Edges.ContainsByPredicate([&NodeId, &VertexId](const FMetasoundFrontendEdge& Edge)
			{
				return Edge.ToNodeID == NodeId && Edge.ToVertexID == VertexId;
			});
		}

		void AddDiagnostic(
			TArray<FDiagnostic>& Diagnostics,
			const TCHAR* Code,
			const FMetasoundFrontendNode* Node,
			const FString& Pin,
			const FString& Message)
		{
			FDiagnostic Diagnostic;
			Diagnostic.Severity = TEXT("error");
			Diagnostic.Code = Code;
			Diagnostic.NodeId = Node != nullptr
				? Node->GetID().ToString(EGuidFormats::DigitsWithHyphens)
				: FString();
			Diagnostic.NodeName = Node != nullptr ? Node->Name.ToString() : FString();
			Diagnostic.Pin = Pin;
			Diagnostic.Message = Message;
			Diagnostics.Add(MoveTemp(Diagnostic));
		}
	} // namespace

	TSharedPtr<FJsonObject> BuildCompileReport(
		UObject* Asset,
		const FPageRef& Page,
		int32 DiagnosticLimit)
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

		TArray<FDiagnostic> Diagnostics;
		bool bHasGraphOutput = false;

		for (const FMetasoundFrontendNode& Node : Graph->Nodes)
		{
			const FMetasoundFrontendClass* Class = FindDependency(Document, Node.ClassID);
			if (Class == nullptr)
			{
				AddDiagnostic(Diagnostics, TEXT("UNKNOWN_NODE_CLASS"), &Node, FString(),
					FString::Printf(TEXT("Node '%s' references class id %s, which the document does not define"),
						*Node.Name.ToString(), *FormatPageId(Node.ClassID)));
				continue;
			}

			if (Class->Metadata.GetType() != EMetasoundFrontendClassType::Output)
			{
				continue;
			}

			bHasGraphOutput = true;
			for (const FMetasoundFrontendVertex& Input : Node.Interface.Inputs)
			{
				if (IsConnected(*Graph, Node.GetID(), Input.VertexID))
				{
					continue;
				}

				const FString PinName = Input.Name.ToString();
				if (Input.TypeName == FName(TEXT("Audio")))
				{
					AddDiagnostic(Diagnostics, TEXT("MISSING_REQUIRED_INPUT"), &Node, PinName,
						FString::Printf(
							TEXT("Graph output '%s' (pin '%s') has no input connection; audio outputs require a source"),
							*Node.Name.ToString(), *PinName));
					continue;
				}

				const FMetasoundFrontendLiteral Default = ResolveInputDefault(Node, Input, Class, Page.Id);
				if (!Default.IsValid())
				{
					AddDiagnostic(Diagnostics, TEXT("MISSING_REQUIRED_INPUT"), &Node, PinName,
						FString::Printf(
							TEXT("Graph output '%s' (pin '%s') has no input connection and no default literal for type '%s'"),
							*Node.Name.ToString(), *PinName, *Input.TypeName.ToString()));
				}
			}
		}

		for (const FMetasoundFrontendEdge& Edge : Graph->Edges)
		{
			const FMetasoundFrontendNode* FromNode = FindEdgeNodeById(*Graph, Edge.FromNodeID);
			const FMetasoundFrontendNode* ToNode = FindEdgeNodeById(*Graph, Edge.ToNodeID);
			const bool bFromValid = FromNode != nullptr
				&& FindVertexById(FromNode->Interface.Outputs, Edge.FromVertexID) != nullptr;
			const bool bToValid = ToNode != nullptr
				&& FindVertexById(ToNode->Interface.Inputs, Edge.ToVertexID) != nullptr;
			if (!bFromValid || !bToValid)
			{
				AddDiagnostic(Diagnostics, TEXT("BROKEN_EDGE"), ToNode, FString(),
					FString::Printf(TEXT("An edge references a missing %s vertex"),
						bFromValid ? TEXT("input") : TEXT("output")));
			}
		}

		if (!bHasGraphOutput)
		{
			AddDiagnostic(Diagnostics, TEXT("MISSING_GRAPH_OUTPUT"), nullptr, FString(),
				FString::Printf(TEXT("Page '%s' has no graph output node"), *Page.Name.ToString()));
		}

		const int32 TotalCount = Diagnostics.Num();
		const int32 ReturnedCount = FMath::Min(TotalCount, DiagnosticLimit);

		TArray<TSharedPtr<FJsonValue>> DiagnosticValues;
		DiagnosticValues.Reserve(ReturnedCount);
		int32 ErrorCount = 0;
		int32 WarningCount = 0;
		for (int32 Index = 0; Index < TotalCount; ++Index)
		{
			const FDiagnostic& Diagnostic = Diagnostics[Index];
			if (Diagnostic.Severity == TEXT("error"))
			{
				++ErrorCount;
			}
			else if (Diagnostic.Severity == TEXT("warning"))
			{
				++WarningCount;
			}

			if (Index < ReturnedCount)
			{
				DiagnosticValues.Add(MakeShared<FJsonValueObject>(MakeDiagnosticJson(Diagnostic)));
			}
		}

		TSharedPtr<FJsonObject> PageJson = MakeShared<FJsonObject>();
		PageJson->SetStringField(TEXT("name"), Page.Name.ToString());
		PageJson->SetStringField(TEXT("id"), FormatPageId(Page.Id));

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetObjectField(TEXT("page"), PageJson);
		Data->SetBoolField(TEXT("compiled"), ErrorCount == 0);
		Data->SetNumberField(TEXT("error_count"), ErrorCount);
		Data->SetNumberField(TEXT("warning_count"), WarningCount);
		Data->SetNumberField(TEXT("total_count"), TotalCount);
		Data->SetBoolField(TEXT("truncated"), TotalCount > ReturnedCount);
		Data->SetArrayField(TEXT("diagnostics"), DiagnosticValues);
		return Data;
	}

	FCortexCommandResult Compile(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		double DiagnosticLimitNumber = 200.0;
		FCortexCommandResult CommandError;
		if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, CommandError)
			|| !ReadNumberParam(Params, TEXT("diagnostic_limit"), 200.0, 1.0, 1000.0, DiagnosticLimitNumber, CommandError))
		{
			return CommandError;
		}

		UObject* Asset = nullptr;
		FString ResolvedPath;
		if (!LoadMetaSoundAsset(AssetPath, Asset, ResolvedPath, CommandError))
		{
			return CommandError;
		}

		const IMetaSoundDocumentInterface* DocumentInterface = Cast<IMetaSoundDocumentInterface>(Asset);
		if (DocumentInterface == nullptr)
		{
			return InvalidOperationError(FString::Printf(
				TEXT("'%s' does not implement the MetaSound document interface"), *ResolvedPath));
		}

		FPageRef Page;
		if (!ResolvePage(DocumentInterface->GetConstDocument(), Params, /*bForWrite=*/false, Page, CommandError))
		{
			return CommandError;
		}

		const TSharedPtr<FJsonObject> Data = BuildCompileReport(Asset, Page, static_cast<int32>(DiagnosticLimitNumber));
		if (!Data.IsValid())
		{
			return Error(
				CortexMetaSoundErrorCodes::PageNotFound,
				FString::Printf(TEXT("Could not read the graph page of '%s'"), *ResolvedPath));
		}

		return FCortexCommandRouter::Success(Data);
	}
} // namespace CortexMetaSound
