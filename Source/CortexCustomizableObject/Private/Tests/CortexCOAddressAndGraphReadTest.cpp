#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexTypes.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "Operations/CortexCOAddress.h"
#include "Tests/CortexCOTestUtils.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOAddressDuplicatePinsTest,
	"Cortex.CustomizableObject.Address.DuplicatePinNames",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOAddressDuplicatePinsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UEdGraphNode* Node = NewObject<UEdGraphNode>(GetTransientPackage(), NAME_None, RF_Transient);
	TestNotNull(TEXT("transient node exists"), Node);
	if (Node == nullptr)
	{
		return false;
	}
	Node->CreatePin(EGPD_Input, TEXT("string"), TEXT("Mesh"));
	Node->CreatePin(EGPD_Input, TEXT("string"), TEXT("Mesh"));
	Node->CreatePin(EGPD_Input, TEXT("string"), TEXT("mesh"));
	Node->CreatePin(EGPD_Input, TEXT("string"), TEXT("Mesh#1"));

	TArray<CortexCO::FExposedPin> Exposed;
	CortexCO::BuildExposedPins(Node, Exposed);
	TestEqual(TEXT("all four pins are exposed"), Exposed.Num(), 4);
	if (Exposed.Num() == 4)
	{
		TestEqual(TEXT("pin 0 keeps its bare name"), Exposed[0].Name, FString(TEXT("Mesh")));
		TestEqual(TEXT("pin 1 skips the literal Mesh#1"), Exposed[1].Name, FString(TEXT("Mesh#2")));
		TestEqual(TEXT("pin 2 uses its own casing and next free suffix"), Exposed[2].Name, FString(TEXT("mesh#3")));
		TestEqual(TEXT("pin 3 keeps its bare literal name"), Exposed[3].Name, FString(TEXT("Mesh#1")));
	}

	FString ErrorCode;
	FString Error;
	TArray<FString> Available;
	UEdGraphPin* Found = CortexCO::FindPinByExposedName(Node, TEXT("Mesh#2"), ErrorCode, Error, &Available);
	TestTrue(TEXT("Mesh#2 resolves"), Found == Node->Pins[1]);

	ErrorCode.Reset();
	Error.Reset();
	Found = CortexCO::FindPinByExposedName(Node, TEXT("Nope"), ErrorCode, Error, &Available);
	TestNull(TEXT("unknown pin does not resolve"), Found);
	TestEqual(TEXT("unknown pin reports PIN_NOT_FOUND"), ErrorCode, CortexErrorCodes::PinNotFound);
	TestTrue(TEXT("available names include exposed pins"), Available.Num() == 4);

	Node->MarkAsGarbage();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOGraphReadTwoNodeTest,
	"Cortex.CustomizableObject.GraphRead.TwoNodeObject",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOGraphReadTwoNodeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	const FString AssetPath = Folder / TEXT("CO_TwoNode");
	if (!TestNotNull(TEXT("CO is created"), CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_TwoNode"))))
	{
		return false;
	}
	FCortexCustomizableObjectCommandHandler Handler;

	const TSharedPtr<FJsonObject> Initial = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> Base = CortexCOTest::FindNodeByClass(Initial, TEXT("CustomizableObjectNodeObject"), true);
	if (!TestNotNull(TEXT("base node exists"), Base.Get()))
	{
		return false;
	}
	const FString BaseName = CortexCOTest::NodeName(Base);
	TestTrue(TEXT("base node is flagged is_base"), Base->GetBoolField(TEXT("is_base")));
	TestTrue(TEXT("base has a Name pin"), CortexCOTest::FindPin(Base, TEXT("input"), TEXT("string")).IsValid());
	TestTrue(TEXT("base has Components pin"), CortexCOTest::FindPin(Base, TEXT("input"), TEXT("component")).IsValid());
	TestTrue(TEXT("base has Modifiers pin"), CortexCOTest::FindPin(Base, TEXT("input"), TEXT("modifier")).IsValid());
	TestTrue(TEXT("base has Children pin"), CortexCOTest::FindPin(Base, TEXT("input"), TEXT("object")).IsValid());

	const FString ChildName = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectChild"));
	if (ChildName.IsEmpty())
	{
		return false;
	}
	const TSharedPtr<FJsonObject> GraphWithChild = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> Child = CortexCOTest::FindNodeByName(GraphWithChild, ChildName);
	const TSharedPtr<FJsonObject> ChildOutput = CortexCOTest::FindPin(Child, TEXT("output"), TEXT("object"));
	if (!TestNotNull(TEXT("child Object output pin exists"), ChildOutput.Get()))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> BaseInGraph = CortexCOTest::FindNodeByName(GraphWithChild, BaseName);
	const TSharedPtr<FJsonObject> ChildrenPin = CortexCOTest::FindPin(BaseInGraph, TEXT("input"), TEXT("object"));
	if (!TestNotNull(TEXT("base Children pin exists"), ChildrenPin.Get()))
	{
		return false;
	}
	if (!CortexCOTest::LinkPins(*this, Handler, AssetPath, CortexCOTest::PinAddress(ChildOutput), CortexCOTest::PinAddress(ChildrenPin)))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> Graph = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TArray<TSharedPtr<FJsonValue>>* Nodes = CortexCOTest::ArrayField(Graph, TEXT("nodes"));
	TestEqual(TEXT("two nodes are returned"), Nodes != nullptr ? Nodes->Num() : 0, 2);
	const TArray<TSharedPtr<FJsonValue>>* Links = CortexCOTest::ArrayField(Graph, TEXT("links"));
	if (TestNotNull(TEXT("links array exists"), Links) && TestEqual(TEXT("one link is returned"), Links->Num(), 1))
	{
		const TSharedPtr<FJsonObject> Link = (*Links)[0]->AsObject();
		TestTrue(TEXT("link originates at the child"), Link->GetStringField(TEXT("from")).StartsWith(ChildName + TEXT(".")));
		TestTrue(TEXT("link targets the base Children pin"), Link->GetStringField(TEXT("to")).StartsWith(BaseName + TEXT(".")));
	}
	const TSharedPtr<FJsonObject> BaseAfter = CortexCOTest::FindNodeByName(Graph, BaseName);
	const TSharedPtr<FJsonObject> ChildrenAfter = CortexCOTest::FindPin(BaseAfter, TEXT("input"), TEXT("object"));
	const TSharedPtr<FJsonObject> ChildAfter = CortexCOTest::FindNodeByName(Graph, ChildName);
	const TSharedPtr<FJsonObject> ChildOutAfter = CortexCOTest::FindPin(ChildAfter, TEXT("output"), TEXT("object"));
	if (ChildrenAfter.IsValid() && ChildOutAfter.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* LinksOnPin = CortexCOTest::ArrayField(ChildrenAfter, TEXT("links"));
		TestTrue(TEXT("base Children pin lists the child's output"),
			LinksOnPin != nullptr && LinksOnPin->Num() == 1 && (*LinksOnPin)[0]->AsString() == ChildOutAfter->GetStringField(TEXT("address")));
	}

	TestEqual(TEXT("second read has equal fingerprint"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(Graph)),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOGraphReadPaginationTest,
	"Cortex.CustomizableObject.GraphRead.PaginationAndMissingGraph",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOGraphReadPaginationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	const FString AssetPath = Folder / TEXT("CO_Paging");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_Paging"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	FCortexCustomizableObjectCommandHandler Handler;

	const FString ChildA = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectChild"));
	const FString ChildB = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectChild"));
	if (ChildA.IsEmpty() || ChildB.IsEmpty())
	{
		return false;
	}

	TSharedPtr<FJsonObject> PageParams = CortexCOTest::MakeJson();
	PageParams->SetStringField(TEXT("asset_path"), AssetPath);
	PageParams->SetNumberField(TEXT("limit"), 1);
	const FCortexCommandResult PageOne = CortexCOTest::Run(Handler, TEXT("get_graph"), PageParams);
	TestTrue(TEXT("get_graph page 1 succeeds"), PageOne.bSuccess);
	if (PageOne.bSuccess)
	{
		TestEqual(TEXT("total is three nodes"), PageOne.Data->GetIntegerField(TEXT("total")), 3);
		TestEqual(TEXT("one node returned"), PageOne.Data->GetIntegerField(TEXT("returned_count")), 1);
		TestTrue(TEXT("has_more is true"), PageOne.Data->GetBoolField(TEXT("has_more")));
		TestEqual(TEXT("next_offset is 1"), PageOne.Data->GetIntegerField(TEXT("next_offset")), 1);
		PageParams->SetNumberField(TEXT("offset"), 1);
		const FCortexCommandResult PageTwo = CortexCOTest::Run(Handler, TEXT("get_graph"), PageParams);
		TestTrue(TEXT("get_graph page 2 succeeds"), PageTwo.bSuccess);
		if (PageTwo.bSuccess)
		{
			TestEqual(TEXT("page 2 returns one node"), PageTwo.Data->GetIntegerField(TEXT("returned_count")), 1);
			TestTrue(TEXT("fingerprint equal across pages"),
				CortexCOTest::Serialize(CortexCOTest::FingerprintOf(PageOne.Data)) == CortexCOTest::Serialize(CortexCOTest::FingerprintOf(PageTwo.Data)));
		}
	}

	// Selector with pin paging.
	TSharedPtr<FJsonObject> Selector = CortexCOTest::MakeJson();
	Selector->SetStringField(TEXT("asset_path"), AssetPath);
	Selector->SetStringField(TEXT("node"), ChildA);
	Selector->SetNumberField(TEXT("pin_limit"), 1);
	const FCortexCommandResult Selected = CortexCOTest::Run(Handler, TEXT("get_graph"), Selector);
	TestTrue(TEXT("node selector succeeds"), Selected.bSuccess);
	if (Selected.bSuccess)
	{
		TestEqual(TEXT("selector returns one node"), Selected.Data->GetIntegerField(TEXT("returned_count")), 1);
		const TArray<TSharedPtr<FJsonValue>>* SelectedNodes = CortexCOTest::ArrayField(Selected.Data, TEXT("nodes"));
		const TSharedPtr<FJsonObject> SelectedNode = SelectedNodes != nullptr && SelectedNodes->Num() == 1
			? (*SelectedNodes)[0]->AsObject()
			: nullptr;
		bool bPinsTruncated = false;
		if (SelectedNode.IsValid())
		{
			SelectedNode->TryGetBoolField(TEXT("pins_truncated"), bPinsTruncated);
		}
		TestTrue(TEXT("pins_truncated is set for a one-pin page"), bPinsTruncated);
	}

	TSharedPtr<FJsonObject> BadPinOffset = CortexCOTest::MakeJson();
	BadPinOffset->SetStringField(TEXT("asset_path"), AssetPath);
	BadPinOffset->SetNumberField(TEXT("pin_offset"), 1);
	const FCortexCommandResult BadPinOffsetResult = CortexCOTest::Run(Handler, TEXT("get_graph"), BadPinOffset);
	TestFalse(TEXT("pin_offset without node is refused"), BadPinOffsetResult.bSuccess);
	TestEqual(TEXT("pin_offset without node is INVALID_FIELD"), BadPinOffsetResult.ErrorCode, CortexErrorCodes::InvalidField);

	// Missing graph.
	UPackage* EmptyPackage = CreatePackage(*(Folder / TEXT("CO_NoGraph")));
	UCustomizableObject* EmptyObject = NewObject<UCustomizableObject>(EmptyPackage, TEXT("CO_NoGraph"), RF_Public | RF_Standalone);
	FAssetRegistryModule::AssetCreated(EmptyObject);
	Scope.Track(EmptyObject);
	TSharedPtr<FJsonObject> MissingParams = CortexCOTest::MakeJson();
	MissingParams->SetStringField(TEXT("asset_path"), Folder / TEXT("CO_NoGraph"));
	const FCortexCommandResult Missing = CortexCOTest::Run(Handler, TEXT("get_graph"), MissingParams);
	TestFalse(TEXT("missing graph is refused"), Missing.bSuccess);
	TestEqual(TEXT("missing graph error code"), Missing.ErrorCode, CortexErrorCodes::GraphNotFound);
	return true;
}
