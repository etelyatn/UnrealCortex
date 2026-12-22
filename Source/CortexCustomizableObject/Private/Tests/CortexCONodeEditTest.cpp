#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "CortexTypes.h"
#include "Editor.h"
#include "MuCO/CustomizableObject.h"
#include "MuCOE/Nodes/CustomizableObjectNode.h"
#include "Operations/CortexCOGraphAuthorOps.h"
#include "Tests/CortexCOTestUtils.h"

namespace
{
	struct FCortexCONodeEditFixture
	{
		UCustomizableObject* Object = nullptr;
		FString AssetPath;
		FString BaseName;
		FString GroupA;
		FString GroupB;
		FString Child;
	};

	/** Base object with two Object Groups linked into it and one child linked into group A. */
	bool CortexCOBuildNodeEditFixture(
		FAutomationTestBase& Test,
		CortexCOTest::FScope& Scope,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& Folder,
		FCortexCONodeEditFixture& Out)
	{
		Out.AssetPath = Folder / TEXT("CO_Edit");
		TSharedPtr<FJsonObject> Create = CortexCOTest::MakeJson();
		Create->SetStringField(TEXT("asset_path"), Out.AssetPath);
		const FCortexCommandResult Created = CortexCOTest::Run(Handler, TEXT("create_object"), Create);
		if (!Created.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("create_object failed: [%s] %s"), *Created.ErrorCode, *Created.ErrorMessage));
			return false;
		}
		FString ObjectPath;
		Created.Data->TryGetStringField(TEXT("object_path"), ObjectPath);
		Out.Object = Cast<UCustomizableObject>(StaticFindObject(UCustomizableObject::StaticClass(), nullptr, *ObjectPath));
		Scope.Track(Out.Object);

		const TSharedPtr<FJsonObject> Graph = CortexCOTest::ReadGraph(Test, Handler, Out.AssetPath);
		Out.BaseName = CortexCOTest::NodeName(CortexCOTest::FindNodeByClass(Graph, TEXT("CustomizableObjectNodeObject"), true));
		Out.GroupA = CortexCOTest::AddNode(Test, Handler, Out.AssetPath, TEXT("CustomizableObjectNodeObjectGroup"));
		Out.GroupB = CortexCOTest::AddNode(Test, Handler, Out.AssetPath, TEXT("CustomizableObjectNodeObjectGroup"));
		if (Out.BaseName.IsEmpty() || Out.GroupA.IsEmpty() || Out.GroupB.IsEmpty())
		{
			return false;
		}
		if (!CortexCOTest::LinkByCategory(Test, Handler, Out.AssetPath, Out.GroupA, TEXT("object"), Out.BaseName, TEXT("object"))
			|| !CortexCOTest::LinkByCategory(Test, Handler, Out.AssetPath, Out.GroupB, TEXT("object"), Out.BaseName, TEXT("object")))
		{
			return false;
		}
		Out.Child = CortexCOTest::AddNode(Test, Handler, Out.AssetPath, TEXT("CustomizableObjectNodeObjectChild"), Out.GroupA);
		return !Out.Child.IsEmpty();
	}

	TSharedPtr<FJsonObject> CortexCONodeEditParams(
		const FString& AssetPath,
		const FString& Node,
		const TSharedPtr<FJsonObject>& Fingerprint)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node"), Node);
		Params->SetObjectField(TEXT("expected_fingerprint"), Fingerprint);
		return Params;
	}

	int32 CortexCOObjectsLinkCount(const TSharedPtr<FJsonObject>& Graph, const FString& GroupName)
	{
		const TSharedPtr<FJsonObject> Group = CortexCOTest::FindNodeByName(Graph, GroupName);
		const TArray<TSharedPtr<FJsonValue>>* Pins = CortexCOTest::ArrayField(Group, TEXT("pins"));
		if (Pins == nullptr)
		{
			return -1;
		}
		for (const TSharedPtr<FJsonValue>& PinValue : *Pins)
		{
			const TSharedPtr<FJsonObject> Pin = PinValue.IsValid() ? PinValue->AsObject() : nullptr;
			FString PinName;
			if (Pin.IsValid() && Pin->TryGetStringField(TEXT("pin_name"), PinName) && PinName == TEXT("Objects"))
			{
				const TArray<TSharedPtr<FJsonValue>>* Links = CortexCOTest::ArrayField(Pin, TEXT("links"));
				return Links != nullptr ? Links->Num() : 0;
			}
		}
		return -1;
	}

	/**
	 * Nodes, pins and links of a graph read, lower-cased and without the fingerprint: the engine restores
	 * an FName pin category through the name table, so "enum" can read back as "Enum" with identical content.
	 */
	FString CortexCOGraphContent(const TSharedPtr<FJsonObject>& Graph)
	{
		TSharedPtr<FJsonObject> Content = CortexCOTest::MakeJson();
		for (const TCHAR* Field : { TEXT("nodes"), TEXT("links") })
		{
			const TArray<TSharedPtr<FJsonValue>>* Values = CortexCOTest::ArrayField(Graph, Field);
			if (Values != nullptr)
			{
				Content->SetArrayField(Field, *Values);
			}
		}
		return CortexCOTest::Serialize(Content).ToLower();
	}

	/** Number of links on a node's output pin of the given category (Object group -> base: "object"). */
	int32 CortexCOOutputLinkCount(const TSharedPtr<FJsonObject>& Graph, const FString& NodeName, const TCHAR* Category)
	{
		const TSharedPtr<FJsonObject> Pin = CortexCOTest::FindPin(CortexCOTest::FindNodeByName(Graph, NodeName), TEXT("output"), Category);
		const TArray<TSharedPtr<FJsonValue>>* Links = Pin.IsValid() ? CortexCOTest::ArrayField(Pin, TEXT("links")) : nullptr;
		return Links != nullptr ? Links->Num() : -1;
	}

	bool CortexCOHasNode(const TSharedPtr<FJsonObject>& Graph, const FString& Name)
	{
		return CortexCOTest::FindNodeByName(Graph, Name).IsValid();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCORemoveNodeTest,
	"Cortex.CustomizableObject.NodeEdit.RemoveNodeLinksUndoAndGuards",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCORemoveNodeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;
	FCortexCONodeEditFixture Fixture;
	if (!CortexCOBuildNodeEditFixture(*this, Scope, Handler, Folder, Fixture))
	{
		return false;
	}
	const FString& AssetPath = Fixture.AssetPath;

	const TSharedPtr<FJsonObject> Before = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> BeforeFingerprint = CortexCOTest::FingerprintOf(Before);
	TestEqual(TEXT("fixture links the child into group A"), CortexCOObjectsLinkCount(Before, Fixture.GroupA), 1);

	// dry_run reports what would go away and changes nothing.
	TSharedPtr<FJsonObject> DryParams = CortexCONodeEditParams(AssetPath, Fixture.Child, BeforeFingerprint);
	DryParams->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Dry = CortexCOTest::Run(Handler, TEXT("remove_node"), DryParams);
	if (TestTrue(*FString::Printf(TEXT("dry_run succeeds: %s"), *Dry.ErrorMessage), Dry.bSuccess))
	{
		TestTrue(TEXT("dry_run flag echoed"), Dry.Data->GetBoolField(TEXT("dry_run")));
		TestEqual(TEXT("dry_run changes nothing"), static_cast<int32>(Dry.Data->GetNumberField(TEXT("changed"))), 0);
		const TSharedPtr<FJsonObject>* Removed = nullptr;
		if (TestTrue(TEXT("dry_run reports the removal"), Dry.Data->TryGetObjectField(TEXT("removed"), Removed) && Removed != nullptr))
		{
			TestEqual(TEXT("dry_run names the node that would be removed"), (*Removed)->GetStringField(TEXT("node")), Fixture.Child);
			const TArray<TSharedPtr<FJsonValue>>* WouldBreak = CortexCOTest::ArrayField(*Removed, TEXT("links"));
			TestTrue(TEXT("dry_run lists the link that would break"), WouldBreak != nullptr && WouldBreak->Num() == 1);
		}
	}
	TestEqual(TEXT("dry_run leaves the fingerprint unchanged"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))),
		CortexCOTest::Serialize(BeforeFingerprint));

	// Real removal.
	const FCortexCommandResult Result = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, Fixture.Child, BeforeFingerprint));
	if (!TestTrue(*FString::Printf(TEXT("remove_node succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		return false;
	}
	TestEqual(TEXT("one node changed"), static_cast<int32>(Result.Data->GetNumberField(TEXT("changed"))), 1);
	const TSharedPtr<FJsonObject>* Removed = nullptr;
	if (TestTrue(TEXT("removed node is reported"), Result.Data->TryGetObjectField(TEXT("removed"), Removed) && Removed != nullptr))
	{
		FString RemovedName;
		(*Removed)->TryGetStringField(TEXT("node"), RemovedName);
		TestEqual(TEXT("removed node name"), RemovedName, Fixture.Child);
		const TArray<TSharedPtr<FJsonValue>>* RemovedLinks = CortexCOTest::ArrayField(*Removed, TEXT("links"));
		TestTrue(TEXT("the broken child->group link is reported"), RemovedLinks != nullptr && RemovedLinks->Num() == 1);
	}
	const TSharedPtr<FJsonObject> After = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestFalse(TEXT("node is gone from the graph"), CortexCOHasNode(After, Fixture.Child));
	TestEqual(TEXT("no dangling link remains on group A"), CortexCOObjectsLinkCount(After, Fixture.GroupA), 0);
	TestEqual(TEXT("sibling group link to base is intact"), CortexCOOutputLinkCount(After, Fixture.GroupB, TEXT("object")), 1);
	TestEqual(TEXT("group A link to base is intact"), CortexCOOutputLinkCount(After, Fixture.GroupA, TEXT("object")), 1);
	const TArray<TSharedPtr<FJsonValue>>* AfterLinks = CortexCOTest::ArrayField(After, TEXT("links"));
	if (AfterLinks != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& Link : *AfterLinks)
		{
			const FString Serialized = Link.IsValid() ? CortexCOTest::Serialize(Link->AsObject()) : FString();
			TestFalse(TEXT("no graph link references the removed node"), Serialized.Contains(Fixture.Child));
		}
	}
	TestNotEqual(TEXT("fingerprint changes after removal"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(After)), CortexCOTest::Serialize(BeforeFingerprint));
	const TSharedPtr<FJsonObject>* ResultFingerprint = nullptr;
	if (TestTrue(TEXT("response carries the new fingerprint"), Result.Data->TryGetObjectField(TEXT("fingerprint"), ResultFingerprint) && ResultFingerprint != nullptr))
	{
		TestEqual(TEXT("response fingerprint matches the graph"),
			CortexCOTest::Serialize(*ResultFingerprint), CortexCOTest::Serialize(CortexCOTest::FingerprintOf(After)));
	}

	// The stale fingerprint now refuses.
	const FCortexCommandResult Stale = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, Fixture.GroupB, BeforeFingerprint));
	TestEqual(TEXT("stale fingerprint is STALE_PRECONDITION"), Stale.ErrorCode, CortexErrorCodes::StalePrecondition);
	TestTrue(TEXT("refused remove keeps the node"), CortexCOHasNode(CortexCOTest::ReadGraph(*this, Handler, AssetPath), Fixture.GroupB));

	// Undo restores the node and its link.
	TestTrue(TEXT("editor undo succeeds"), GEditor != nullptr && GEditor->UndoTransaction());
	const TSharedPtr<FJsonObject> Undone = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestTrue(TEXT("undo restores the node"), CortexCOHasNode(Undone, Fixture.Child));
	TestEqual(TEXT("undo restores the group link"), CortexCOObjectsLinkCount(Undone, Fixture.GroupA), 1);

	// Base Object node cannot be removed; unknown nodes are refused with candidates.
	const TSharedPtr<FJsonObject> Current = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const FCortexCommandResult BaseRefusal = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, Fixture.BaseName, CortexCOTest::FingerprintOf(Current)));
	TestFalse(TEXT("base node removal is refused"), BaseRefusal.bSuccess);
	TestEqual(TEXT("base node removal is INVALID_OPERATION"), BaseRefusal.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestTrue(TEXT("base node is still present"), CortexCOHasNode(CortexCOTest::ReadGraph(*this, Handler, AssetPath), Fixture.BaseName));
	const FCortexCommandResult Unknown = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, TEXT("NoSuchNode_99"), CortexCOTest::FingerprintOf(Current)));
	TestFalse(TEXT("unknown node is refused"), Unknown.bSuccess);
	TSharedPtr<FJsonObject> NoFingerprint = CortexCOTest::MakeJson();
	NoFingerprint->SetStringField(TEXT("asset_path"), AssetPath);
	NoFingerprint->SetStringField(TEXT("node"), Fixture.Child);
	TestEqual(TEXT("missing fingerprint is INVALID_FIELD"), CortexCOTest::Run(Handler, TEXT("remove_node"), NoFingerprint).ErrorCode, CortexErrorCodes::InvalidField);

	// A late fault rolls the removal back completely.
	Fixture.Object->GetOutermost()->SetDirtyFlag(false);
	const TSharedPtr<FJsonObject> BeforeFault = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::AfterRemoveNode);
	const FCortexCommandResult Fault = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, Fixture.Child, CortexCOTest::FingerprintOf(BeforeFault)));
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::None);
	TestEqual(TEXT("faulted remove reports READBACK_MISMATCH"), Fault.ErrorCode, CortexErrorCodes::ReadbackMismatch);
	const TSharedPtr<FJsonObject> AfterFault = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestEqual(TEXT("rollback restores the fingerprint"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(AfterFault)),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(BeforeFault)));
	TestTrue(TEXT("rollback restores the node"), CortexCOHasNode(AfterFault, Fixture.Child));
	TestEqual(TEXT("rollback restores the link"), CortexCOObjectsLinkCount(AfterFault, Fixture.GroupA), 1);
	TestFalse(TEXT("rollback restores the clean package flag"), Fixture.Object->GetOutermost()->IsDirty());
	return true;
}

namespace
{
	/** First instantiable menu entry of a node class, via list_node_types. */
	FString CortexCOFirstNodeTypeOfClass(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath,
		const TCHAR* ClassName)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("search"), ClassName);
		Params->SetNumberField(TEXT("limit"), 200);
		const FCortexCommandResult Result = CortexCOTest::Run(Handler, TEXT("list_node_types"), Params);
		const TArray<TSharedPtr<FJsonValue>>* Entries = Result.bSuccess ? CortexCOTest::ArrayField(Result.Data, TEXT("node_types")) : nullptr;
		if (Entries != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Entries)
			{
				const TSharedPtr<FJsonObject> Entry = Value->AsObject();
				if (Entry->GetStringField(TEXT("class")) == ClassName && Entry->GetBoolField(TEXT("instantiable")))
				{
					return Entry->GetStringField(TEXT("node_type"));
				}
			}
		}
		Test.AddError(FString::Printf(TEXT("no instantiable node type for %s"), ClassName));
		return FString();
	}

	FString CortexCOAddNodeType(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath,
		const FString& NodeType)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_type"), NodeType);
		Params->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(Test, Handler, AssetPath)));
		const FCortexCommandResult Result = CortexCOTest::Run(Handler, TEXT("add_node"), Params);
		const TSharedPtr<FJsonObject>* Node = nullptr;
		if (!Result.bSuccess || !Result.Data->TryGetObjectField(TEXT("node"), Node) || Node == nullptr)
		{
			Test.AddError(FString::Printf(TEXT("add_node(%s) failed: %s"), *NodeType, *Result.ErrorMessage));
			return FString();
		}
		return CortexCOTest::NodeName(*Node);
	}

	UEdGraphNode* CortexCOFindGraphNode(UCustomizableObject* Object, const FString& Name)
	{
		UEdGraph* Graph = CortexCO::GetSourceGraph(Object);
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node != nullptr && Node->GetName() == Name)
			{
				return Node;
			}
		}
		return nullptr;
	}

	FGuid* CortexCOGuidProperty(UObject* Node, const TCHAR* Name)
	{
		FStructProperty* Property = FindFProperty<FStructProperty>(Node->GetClass(), Name);
		return Property != nullptr ? Property->ContainerPtrToValuePtr<FGuid>(Node) : nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCORemoveNodeReferencesTest,
	"Cortex.CustomizableObject.NodeEdit.RemoveNodeClearsImportsAndRefusesCrossAssetReferences",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCORemoveNodeReferencesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;
	FCortexCONodeEditFixture Fixture;
	if (!CortexCOBuildNodeEditFixture(*this, Scope, Handler, Folder, Fixture))
	{
		return false;
	}
	const FString& AssetPath = Fixture.AssetPath;

	// Same-asset Import -> Export reference: removing the Export clears the Import's reference, undo restores it.
	const FString ExportName = CortexCOAddNodeType(*this, Handler, AssetPath,
		CortexCOFirstNodeTypeOfClass(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeExposePin")));
	const FString ImportName = CortexCOAddNodeType(*this, Handler, AssetPath,
		CortexCOFirstNodeTypeOfClass(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeExternalPin")));
	UEdGraphNode* Export = CortexCOFindGraphNode(Fixture.Object, ExportName);
	UEdGraphNode* Import = CortexCOFindGraphNode(Fixture.Object, ImportName);
	if (!TestTrue(TEXT("export and import nodes exist"), Export != nullptr && Import != nullptr))
	{
		return false;
	}
	FObjectProperty* ExternalObject = FindFProperty<FObjectProperty>(Import->GetClass(), TEXT("ExternalObject"));
	FGuid* ImportedId = CortexCOGuidProperty(Import, TEXT("ExternalObjectNodeId"));
	if (!TestTrue(TEXT("the import node exposes its reference properties"), ExternalObject != nullptr && ImportedId != nullptr))
	{
		return false;
	}
	ExternalObject->SetObjectPropertyValue_InContainer(Import, Fixture.Object);
	const FGuid ExportGuid = Export->NodeGuid;
	*ImportedId = ExportGuid;

	const TSharedPtr<FJsonObject> Graph = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TSharedPtr<FJsonObject> Dry = CortexCONodeEditParams(AssetPath, ExportName, CortexCOTest::FingerprintOf(Graph));
	Dry->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Preview = CortexCOTest::Run(Handler, TEXT("remove_node"), Dry);
	if (TestTrue(*FString::Printf(TEXT("dry_run succeeds: %s"), *Preview.ErrorMessage), Preview.bSuccess))
	{
		const TSharedPtr<FJsonObject>* Removed = nullptr;
		Preview.Data->TryGetObjectField(TEXT("removed"), Removed);
		const TArray<TSharedPtr<FJsonValue>>* Cleared = Removed != nullptr ? CortexCOTest::ArrayField(*Removed, TEXT("cleared_imports")) : nullptr;
		TestTrue(TEXT("dry_run names the import it would clear"),
			Cleared != nullptr && Cleared->Num() == 1 && (*Cleared)[0]->AsString() == ImportName);
	}
	TestTrue(TEXT("dry_run leaves the reference"), *CortexCOGuidProperty(Import, TEXT("ExternalObjectNodeId")) == ExportGuid);

	const FCortexCommandResult Removed = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, ExportName, CortexCOTest::FingerprintOf(Graph)));
	TestTrue(*FString::Printf(TEXT("removing the export succeeds: %s"), *Removed.ErrorMessage), Removed.bSuccess);
	UEdGraphNode* ImportAfter = CortexCOFindGraphNode(Fixture.Object, ImportName);
	if (TestNotNull(TEXT("the import node itself survives"), ImportAfter))
	{
		TestFalse(TEXT("the import no longer points at the removed export"),
			*CortexCOGuidProperty(ImportAfter, TEXT("ExternalObjectNodeId")) == ExportGuid);
	}
	TestNull(TEXT("the export is gone"), CortexCOFindGraphNode(Fixture.Object, ExportName));

	TestTrue(TEXT("undo succeeds"), GEditor != nullptr && GEditor->UndoTransaction());
	UEdGraphNode* ImportUndone = CortexCOFindGraphNode(Fixture.Object, ImportName);
	TestNotNull(TEXT("undo restores the export"), CortexCOFindGraphNode(Fixture.Object, ExportName));
	if (TestNotNull(TEXT("the import is still present after undo"), ImportUndone))
	{
		TestTrue(TEXT("undo restores the import reference"), *CortexCOGuidProperty(ImportUndone, TEXT("ExternalObjectNodeId")) == ExportGuid);
	}

	// Cross-asset reference: a child CustomizableObject names a group of this object as its parent group.
	UCustomizableObject* Child = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_ChildRef"));
	if (!TestTrue(TEXT("child is created and parented"),
		Child != nullptr && CortexCOTest::SetParentObjectViaReflection(Child, Fixture.Object)))
	{
		return false;
	}
	UEdGraphNode* ChildBase = CortexCO::FindBaseObjectNode(Child);
	FGuid* ParentGroupId = ChildBase != nullptr ? CortexCOGuidProperty(ChildBase, TEXT("ParentObjectGroupId")) : nullptr;
	UEdGraphNode* Group = CortexCOFindGraphNode(Fixture.Object, Fixture.GroupB);
	if (!TestTrue(TEXT("child base node exposes ParentObjectGroupId"), ParentGroupId != nullptr && Group != nullptr))
	{
		return false;
	}
	*ParentGroupId = Group->NodeGuid;

	const TSharedPtr<FJsonObject> Current = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const FCortexCommandResult CrossAsset = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, Fixture.GroupB, CortexCOTest::FingerprintOf(Current)));
	TestFalse(TEXT("removing a group another object uses is refused"), CrossAsset.bSuccess);
	TestEqual(TEXT("cross-asset reference is CROSS_ASSET_EDIT"), CrossAsset.ErrorCode, CortexCustomizableObjectErrorCodes::CrossAssetEdit);
	const TArray<TSharedPtr<FJsonValue>>* ReferencedBy = CortexCOTest::ArrayField(CrossAsset.ErrorDetails, TEXT("referenced_by"));
	TestTrue(TEXT("the referencing object is named"),
		ReferencedBy != nullptr && ReferencedBy->Num() == 1 && (*ReferencedBy)[0]->AsString() == Child->GetPathName());
	TestNotNull(TEXT("the referenced group is untouched"), CortexCOFindGraphNode(Fixture.Object, Fixture.GroupB));
	TestEqual(TEXT("the refused removal leaves the fingerprint"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(Current)));
	return true;
}

namespace
{
	TArray<FString>* CortexCORequiredTags(UEdGraphNode* Node)
	{
		FArrayProperty* Property = FindFProperty<FArrayProperty>(Node->GetClass(), TEXT("RequiredTags"));
		return Property != nullptr ? Property->ContainerPtrToValuePtr<TArray<FString>>(Node) : nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCORemoveSectionTagsTest,
	"Cortex.CustomizableObject.NodeEdit.RemoveMeshSectionClearsModifierTags",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCORemoveSectionTagsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;
	FCortexCONodeEditFixture Fixture;
	if (!CortexCOBuildNodeEditFixture(*this, Scope, Handler, Folder, Fixture))
	{
		return false;
	}
	const FString& AssetPath = Fixture.AssetPath;

	const FString SectionName = CortexCOAddNodeType(*this, Handler, AssetPath,
		CortexCOFirstNodeTypeOfClass(*this, Handler, AssetPath, TEXT("CONodeSkeletalMeshSection")));
	const FString ModifierName = CortexCOAddNodeType(*this, Handler, AssetPath,
		CortexCOFirstNodeTypeOfClass(*this, Handler, AssetPath, TEXT("CONodeModifierExtendSkeletalMeshSection")));
	UEdGraphNode* Section = CortexCOFindGraphNode(Fixture.Object, SectionName);
	UEdGraphNode* Modifier = CortexCOFindGraphNode(Fixture.Object, ModifierName);
	UCustomizableObjectNode* SectionNode = Cast<UCustomizableObjectNode>(Section);
	TArray<FString>* Tags = Modifier != nullptr ? CortexCORequiredTags(Modifier) : nullptr;
	if (!TestTrue(TEXT("section and modifier exist and the modifier has RequiredTags"), SectionNode != nullptr && Tags != nullptr))
	{
		return false;
	}
	const FString SectionTag = SectionNode->GetInternalTag();
	const FString OtherTag = TEXT("UserTag");
	*Tags = { OtherTag, SectionTag };

	// A modifier that needs ALL its tags: dropping the section tag would make it match every surface with
	// UserTag, so its tag stays and is reported instead.
	const FString StrictName = CortexCOAddNodeType(*this, Handler, AssetPath,
		CortexCOFirstNodeTypeOfClass(*this, Handler, AssetPath, TEXT("CONodeModifierExtendSkeletalMeshSection")));
	UEdGraphNode* Strict = CortexCOFindGraphNode(Fixture.Object, StrictName);
	TArray<FString>* StrictTags = Strict != nullptr ? CortexCORequiredTags(Strict) : nullptr;
	FProperty* Policy = Strict != nullptr ? FindFProperty<FProperty>(Strict->GetClass(), TEXT("MultipleTagPolicy")) : nullptr;
	if (!TestTrue(TEXT("the strict modifier exposes RequiredTags and MultipleTagPolicy"), StrictTags != nullptr && Policy != nullptr))
	{
		return false;
	}
	TestTrue(TEXT("the policy is set to AllRequired"), Policy->ImportText_InContainer(TEXT("AllRequired"), Strict, Strict, PPF_None, nullptr) != nullptr);
	*StrictTags = { OtherTag, SectionTag };

	const TSharedPtr<FJsonObject> Graph = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TSharedPtr<FJsonObject> Dry = CortexCONodeEditParams(AssetPath, SectionName, CortexCOTest::FingerprintOf(Graph));
	Dry->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Preview = CortexCOTest::Run(Handler, TEXT("remove_node"), Dry);
	if (TestTrue(*FString::Printf(TEXT("dry_run succeeds: %s"), *Preview.ErrorMessage), Preview.bSuccess))
	{
		const TSharedPtr<FJsonObject>* Removed = nullptr;
		Preview.Data->TryGetObjectField(TEXT("removed"), Removed);
		const TArray<TSharedPtr<FJsonValue>>* Cleared = Removed != nullptr ? CortexCOTest::ArrayField(*Removed, TEXT("cleared_tags")) : nullptr;
		TestTrue(TEXT("dry_run names the modifier whose tag would be cleared"),
			Cleared != nullptr && Cleared->Num() == 1 && (*Cleared)[0]->AsString() == ModifierName);
		const TArray<TSharedPtr<FJsonValue>>* Kept = Removed != nullptr ? CortexCOTest::ArrayField(*Removed, TEXT("kept_tags")) : nullptr;
		TestTrue(TEXT("dry_run names the all-required modifier whose tag stays"),
			Kept != nullptr && Kept->Num() == 1 && (*Kept)[0]->AsString() == StrictName);
	}
	TestTrue(TEXT("dry_run leaves the tag"), CortexCORequiredTags(Modifier)->Contains(SectionTag));

	// A late fault rolls the tag cleanup back with the rest of the removal.
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::AfterRemoveNode);
	const FCortexCommandResult Fault = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, SectionName, CortexCOTest::FingerprintOf(Graph)));
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::None);
	TestEqual(TEXT("faulted remove reports READBACK_MISMATCH"), Fault.ErrorCode, CortexErrorCodes::ReadbackMismatch);
	Modifier = CortexCOFindGraphNode(Fixture.Object, ModifierName);
	TestNotNull(TEXT("rollback restores the section"), CortexCOFindGraphNode(Fixture.Object, SectionName));
	if (TestNotNull(TEXT("rollback keeps the modifier"), Modifier))
	{
		TestTrue(TEXT("rollback restores the section tag"), CortexCORequiredTags(Modifier)->Contains(SectionTag));
	}

	const FCortexCommandResult Removed = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, SectionName, CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))));
	TestTrue(*FString::Printf(TEXT("removing the section succeeds: %s"), *Removed.ErrorMessage), Removed.bSuccess);
	Modifier = CortexCOFindGraphNode(Fixture.Object, ModifierName);
	if (TestNotNull(TEXT("the modifier survives"), Modifier))
	{
		const TArray<FString>& After = *CortexCORequiredTags(Modifier);
		TestFalse(TEXT("the removed section's tag is cleared"), After.Contains(SectionTag));
		TestTrue(TEXT("unrelated user tags are kept"), After.Contains(OtherTag));
	}
	if (UEdGraphNode* StrictAfter = CortexCOFindGraphNode(Fixture.Object, StrictName))
	{
		TestTrue(TEXT("an all-required modifier keeps its tags (it must not widen to every UserTag surface)"),
			CortexCORequiredTags(StrictAfter)->Num() == 2 && CortexCORequiredTags(StrictAfter)->Contains(SectionTag));
	}
	TestTrue(TEXT("undo succeeds"), GEditor != nullptr && GEditor->UndoTransaction());
	Modifier = CortexCOFindGraphNode(Fixture.Object, ModifierName);
	if (TestNotNull(TEXT("the modifier survives undo"), Modifier))
	{
		TestTrue(TEXT("undo restores the section tag"), CortexCORequiredTags(Modifier)->Contains(SectionTag));
	}

	// Cross-asset: a child object's modifier selects the section by tag, so the removal is refused.
	UCustomizableObject* Child = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_TagChild"));
	if (!TestTrue(TEXT("child is created and parented"),
		Child != nullptr && CortexCOTest::SetParentObjectViaReflection(Child, Fixture.Object)))
	{
		return false;
	}
	const FString ChildAssetPath = Folder / TEXT("CO_TagChild");
	const FString ChildModifierName = CortexCOAddNodeType(*this, Handler, ChildAssetPath,
		CortexCOFirstNodeTypeOfClass(*this, Handler, ChildAssetPath, TEXT("CONodeModifierExtendSkeletalMeshSection")));
	UEdGraphNode* ChildModifier = CortexCOFindGraphNode(Child, ChildModifierName);
	TArray<FString>* ChildTags = ChildModifier != nullptr ? CortexCORequiredTags(ChildModifier) : nullptr;
	if (!TestNotNull(TEXT("the child modifier has RequiredTags"), ChildTags))
	{
		return false;
	}
	*ChildTags = { SectionTag };
	const FCortexCommandResult CrossAsset = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, SectionName, CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))));
	TestFalse(TEXT("removing a section a child modifier selects is refused"), CrossAsset.bSuccess);
	TestEqual(TEXT("cross-asset tag reference is CROSS_ASSET_EDIT"), CrossAsset.ErrorCode, CortexCustomizableObjectErrorCodes::CrossAssetEdit);
	TestNotNull(TEXT("the refused removal keeps the section"), CortexCOFindGraphNode(Fixture.Object, SectionName));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCORemoveEnumParameterRollbackTest,
	"Cortex.CustomizableObject.NodeEdit.RemoveEnumParameterRollsBackSwitchPins",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCORemoveEnumParameterRollbackTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;
	FCortexCONodeEditFixture Fixture;
	if (!CortexCOBuildNodeEditFixture(*this, Scope, Handler, Folder, Fixture))
	{
		return false;
	}
	const FString& AssetPath = Fixture.AssetPath;

	// An Enum parameter drives a Switch; removing it makes the Switch rebuild its pins.
	const FString EnumName = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeEnumParameter"));
	const FString SwitchName = CortexCOAddNodeType(*this, Handler, AssetPath,
		CortexCOFirstNodeTypeOfClass(*this, Handler, AssetPath, TEXT("CONodeSwitch")));
	if (EnumName.IsEmpty() || SwitchName.IsEmpty()
		|| !CortexCOTest::LinkByCategory(*this, Handler, AssetPath, EnumName, TEXT("enum"), SwitchName, TEXT("enum")))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> Before = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const FString BeforeContent = CortexCOGraphContent(Before);
	const FString BeforeFingerprint = CortexCOTest::Serialize(CortexCOTest::FingerprintOf(Before));
	TestEqual(TEXT("fixture links the enum into the switch"), CortexCOOutputLinkCount(Before, EnumName, TEXT("enum")), 1);

	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::AfterRemoveNode);
	const FCortexCommandResult Fault = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, EnumName, CortexCOTest::FingerprintOf(Before)));
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::None);
	TestEqual(TEXT("faulted remove reports READBACK_MISMATCH"), Fault.ErrorCode, CortexErrorCodes::ReadbackMismatch);
	const TSharedPtr<FJsonObject> AfterFault = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestEqual(TEXT("rollback restores the whole graph including the switch pins"), CortexCOGraphContent(AfterFault), BeforeContent);
	TestEqual(TEXT("rollback restores the fingerprint exactly (pin type casing included), so the caller's token stays valid"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(AfterFault)), BeforeFingerprint);
	TestEqual(TEXT("rollback restores the enum -> switch link"), CortexCOOutputLinkCount(AfterFault, EnumName, TEXT("enum")), 1);

	const FCortexCommandResult Removed = CortexCOTest::Run(Handler, TEXT("remove_node"),
		CortexCONodeEditParams(AssetPath, EnumName, CortexCOTest::FingerprintOf(AfterFault)));
	TestTrue(*FString::Printf(TEXT("removing the enum parameter succeeds: %s"), *Removed.ErrorMessage), Removed.bSuccess);
	TestTrue(TEXT("editor undo succeeds"), GEditor != nullptr && GEditor->UndoTransaction());
	const TSharedPtr<FJsonObject> Undone = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestEqual(TEXT("undo restores the whole graph including the switch pins"), CortexCOGraphContent(Undone), BeforeContent);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOMoveNodeFaultTest,
	"Cortex.CustomizableObject.NodeEdit.MoveNodeRollsBackOnFault",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOMoveNodeFaultTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;
	FCortexCONodeEditFixture Fixture;
	if (!CortexCOBuildNodeEditFixture(*this, Scope, Handler, Folder, Fixture))
	{
		return false;
	}
	const FString& AssetPath = Fixture.AssetPath;

	Fixture.Object->GetOutermost()->SetDirtyFlag(false);
	const TSharedPtr<FJsonObject> Before = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TSharedPtr<FJsonObject> Params = CortexCONodeEditParams(AssetPath, Fixture.Child, CortexCOTest::FingerprintOf(Before));
	Params->SetStringField(TEXT("parent"), Fixture.GroupB);
	Params->SetArrayField(TEXT("position"), { MakeShared<FJsonValueNumber>(90), MakeShared<FJsonValueNumber>(91) });
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::AfterMoveNode);
	const FCortexCommandResult Fault = CortexCOTest::Run(Handler, TEXT("move_node"), Params);
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::None);
	TestEqual(TEXT("faulted move reports READBACK_MISMATCH"), Fault.ErrorCode, CortexErrorCodes::ReadbackMismatch);
	const TSharedPtr<FJsonObject> After = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestEqual(TEXT("rollback restores the fingerprint (position and links)"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(After)), CortexCOTest::Serialize(CortexCOTest::FingerprintOf(Before)));
	TestEqual(TEXT("rollback keeps the child under group A"), CortexCOObjectsLinkCount(After, Fixture.GroupA), 1);
	TestEqual(TEXT("rollback leaves group B empty"), CortexCOObjectsLinkCount(After, Fixture.GroupB), 0);
	TestFalse(TEXT("rollback restores the clean package flag"), Fixture.Object->GetOutermost()->IsDirty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOMoveNodeTest,
	"Cortex.CustomizableObject.NodeEdit.MoveNodePositionAndParent",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOMoveNodeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;
	FCortexCONodeEditFixture Fixture;
	if (!CortexCOBuildNodeEditFixture(*this, Scope, Handler, Folder, Fixture))
	{
		return false;
	}
	const FString& AssetPath = Fixture.AssetPath;

	// Position.
	const TSharedPtr<FJsonObject> Before = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TSharedPtr<FJsonObject> PosParams = CortexCONodeEditParams(AssetPath, Fixture.Child, CortexCOTest::FingerprintOf(Before));
	PosParams->SetArrayField(TEXT("position"), { MakeShared<FJsonValueNumber>(321), MakeShared<FJsonValueNumber>(-45) });
	PosParams->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult DryMove = CortexCOTest::Run(Handler, TEXT("move_node"), PosParams);
	TestTrue(TEXT("dry_run move succeeds"), DryMove.bSuccess);
	TestEqual(TEXT("dry_run move leaves the fingerprint"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(Before)));

	PosParams->RemoveField(TEXT("dry_run"));
	const FCortexCommandResult Moved = CortexCOTest::Run(Handler, TEXT("move_node"), PosParams);
	if (!TestTrue(*FString::Printf(TEXT("position move succeeds: %s"), *Moved.ErrorMessage), Moved.bSuccess))
	{
		return false;
	}
	TestEqual(TEXT("one node changed"), static_cast<int32>(Moved.Data->GetNumberField(TEXT("changed"))), 1);
	const TSharedPtr<FJsonObject> AfterMove = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> ChildNode = CortexCOTest::FindNodeByName(AfterMove, Fixture.Child);
	const TArray<TSharedPtr<FJsonValue>>* Position = CortexCOTest::ArrayField(ChildNode, TEXT("position"));
	if (TestTrue(TEXT("child has a position"), Position != nullptr && Position->Num() == 2))
	{
		TestEqual(TEXT("x moved"), static_cast<int32>((*Position)[0]->AsNumber()), 321);
		TestEqual(TEXT("y moved"), static_cast<int32>((*Position)[1]->AsNumber()), -45);
	}
	TestNotEqual(TEXT("position changes the fingerprint"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(AfterMove)), CortexCOTest::Serialize(CortexCOTest::FingerprintOf(Before)));
	TestEqual(TEXT("position move keeps the group link"), CortexCOObjectsLinkCount(AfterMove, Fixture.GroupA), 1);

	// The old fingerprint is stale.
	const FCortexCommandResult Stale = CortexCOTest::Run(Handler, TEXT("move_node"), PosParams);
	TestEqual(TEXT("stale fingerprint is STALE_PRECONDITION"), Stale.ErrorCode, CortexErrorCodes::StalePrecondition);

	// Re-parent into group B.
	TSharedPtr<FJsonObject> ParentParams = CortexCONodeEditParams(AssetPath, Fixture.Child, CortexCOTest::FingerprintOf(AfterMove));
	ParentParams->SetStringField(TEXT("parent"), Fixture.GroupB);
	const FCortexCommandResult Reparented = CortexCOTest::Run(Handler, TEXT("move_node"), ParentParams);
	if (!TestTrue(*FString::Printf(TEXT("re-parent succeeds: %s"), *Reparented.ErrorMessage), Reparented.bSuccess))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> AfterParent = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestEqual(TEXT("old group no longer links the child"), CortexCOObjectsLinkCount(AfterParent, Fixture.GroupA), 0);
	TestEqual(TEXT("new group links the child"), CortexCOObjectsLinkCount(AfterParent, Fixture.GroupB), 1);
	const TArray<TSharedPtr<FJsonValue>>* Unlinked = CortexCOTest::ArrayField(Reparented.Data, TEXT("unlinked"));
	TestTrue(TEXT("replaced group links are reported"), Unlinked != nullptr && Unlinked->Num() == 1);

	// Same parent again is a clean no-op.
	ParentParams->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(AfterParent));
	const FCortexCommandResult NoOp = CortexCOTest::Run(Handler, TEXT("move_node"), ParentParams);
	if (TestTrue(TEXT("re-parent to the current parent succeeds"), NoOp.bSuccess))
	{
		TestEqual(TEXT("no-op reports zero changes"), static_cast<int32>(NoOp.Data->GetNumberField(TEXT("changed"))), 0);
	}
	TestEqual(TEXT("no-op keeps exactly one link"), CortexCOObjectsLinkCount(CortexCOTest::ReadGraph(*this, Handler, AssetPath), Fixture.GroupB), 1);

	// Undo returns the child to group A.
	TestTrue(TEXT("editor undo succeeds"), GEditor != nullptr && GEditor->UndoTransaction());
	const TSharedPtr<FJsonObject> Undone = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestEqual(TEXT("undo restores the group A link"), CortexCOObjectsLinkCount(Undone, Fixture.GroupA), 1);
	TestEqual(TEXT("undo drops the group B link"), CortexCOObjectsLinkCount(Undone, Fixture.GroupB), 0);

	// Validation.
	const TSharedPtr<FJsonObject> Fingerprint = CortexCOTest::FingerprintOf(Undone);
	const FCortexCommandResult Nothing = CortexCOTest::Run(Handler, TEXT("move_node"),
		CortexCONodeEditParams(AssetPath, Fixture.Child, Fingerprint));
	TestEqual(TEXT("neither position nor parent is INVALID_FIELD"), Nothing.ErrorCode, CortexErrorCodes::InvalidField);
	TSharedPtr<FJsonObject> BadPosition = CortexCONodeEditParams(AssetPath, Fixture.Child, Fingerprint);
	BadPosition->SetArrayField(TEXT("position"), { MakeShared<FJsonValueString>(TEXT("x")) });
	TestEqual(TEXT("malformed position is INVALID_FIELD"), CortexCOTest::Run(Handler, TEXT("move_node"), BadPosition).ErrorCode, CortexErrorCodes::InvalidField);
	TSharedPtr<FJsonObject> NotGroup = CortexCONodeEditParams(AssetPath, Fixture.Child, Fingerprint);
	NotGroup->SetStringField(TEXT("parent"), Fixture.BaseName);
	TestEqual(TEXT("parent must be an Object Group"), CortexCOTest::Run(Handler, TEXT("move_node"), NotGroup).ErrorCode, CortexErrorCodes::InvalidField);
	TSharedPtr<FJsonObject> MissingParent = CortexCONodeEditParams(AssetPath, Fixture.Child, Fingerprint);
	MissingParent->SetStringField(TEXT("parent"), TEXT("NoSuchGroup_7"));
	TestFalse(TEXT("unknown parent is refused"), CortexCOTest::Run(Handler, TEXT("move_node"), MissingParent).bSuccess);
	TSharedPtr<FJsonObject> SelfParent = CortexCONodeEditParams(AssetPath, Fixture.GroupA, Fingerprint);
	SelfParent->SetStringField(TEXT("parent"), Fixture.GroupA);
	TestEqual(TEXT("a node cannot be its own parent"), CortexCOTest::Run(Handler, TEXT("move_node"), SelfParent).ErrorCode, CortexErrorCodes::InvalidOperation);
	TSharedPtr<FJsonObject> BaseParent = CortexCONodeEditParams(AssetPath, Fixture.BaseName, Fingerprint);
	BaseParent->SetStringField(TEXT("parent"), Fixture.GroupA);
	TestEqual(TEXT("the base Object node cannot be re-parented"), CortexCOTest::Run(Handler, TEXT("move_node"), BaseParent).ErrorCode, CortexErrorCodes::InvalidOperation);

	// Nesting group A under group B works and reports the replaced link into the base; the reverse would be a cycle.
	TSharedPtr<FJsonObject> Nest = CortexCONodeEditParams(AssetPath, Fixture.GroupA, Fingerprint);
	Nest->SetStringField(TEXT("parent"), Fixture.GroupB);
	TSharedPtr<FJsonObject> NestDry = MakeShared<FJsonObject>(*Nest);
	NestDry->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult NestPreview = CortexCOTest::Run(Handler, TEXT("move_node"), NestDry);
	if (TestTrue(*FString::Printf(TEXT("nesting dry_run succeeds: %s"), *NestPreview.ErrorMessage), NestPreview.bSuccess))
	{
		const TArray<TSharedPtr<FJsonValue>>* WouldUnlink = CortexCOTest::ArrayField(NestPreview.Data, TEXT("unlinked"));
		TestTrue(TEXT("dry_run reports the link that would be replaced"), WouldUnlink != nullptr && WouldUnlink->Num() == 1);
	}
	TestEqual(TEXT("dry_run did not nest the group"), CortexCOObjectsLinkCount(CortexCOTest::ReadGraph(*this, Handler, AssetPath), Fixture.GroupB), 0);
	const FCortexCommandResult Nested = CortexCOTest::Run(Handler, TEXT("move_node"), Nest);
	TestTrue(TEXT("nesting a group under another group succeeds"), Nested.bSuccess);
	const TSharedPtr<FJsonObject> AfterNest = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestEqual(TEXT("group B now holds group A"), CortexCOObjectsLinkCount(AfterNest, Fixture.GroupB), 1);
	TSharedPtr<FJsonObject> Cycle = CortexCONodeEditParams(AssetPath, Fixture.GroupB, CortexCOTest::FingerprintOf(AfterNest));
	Cycle->SetStringField(TEXT("parent"), Fixture.GroupA);
	const FCortexCommandResult CycleResult = CortexCOTest::Run(Handler, TEXT("move_node"), Cycle);
	TestFalse(TEXT("re-parenting a group below its own descendant is refused"), CycleResult.bSuccess);
	TestEqual(TEXT("cycle is INVALID_OPERATION"), CycleResult.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("refused cycle leaves the graph intact"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(AfterNest)));
	return true;
}
