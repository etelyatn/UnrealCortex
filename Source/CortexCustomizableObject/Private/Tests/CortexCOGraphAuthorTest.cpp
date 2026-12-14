#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "CortexTypes.h"
#include "Editor.h"
#include "Tests/CortexCOTestUtils.h"

namespace
{
	TSharedPtr<FJsonObject> CortexCOAddNodeParams(
		const FString& AssetPath,
		const TCHAR* ClassName,
		const TSharedPtr<FJsonObject>& Fingerprint,
		bool bDryRun = false)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("class"), ClassName);
		if (Fingerprint.IsValid())
		{
			Params->SetObjectField(TEXT("expected_fingerprint"), Fingerprint);
		}
		if (bDryRun)
		{
			Params->SetBoolField(TEXT("dry_run"), true);
		}
		return Params;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOGraphAuthorAddNodeTest,
	"Cortex.CustomizableObject.GraphAuthor.AddNode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOGraphAuthorAddNodeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	const FString AssetPath = Folder / TEXT("CO_AddNode");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_AddNode"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	UPackage* Package = Object->GetOutermost();
	Package->SetDirtyFlag(false);
	FCortexCustomizableObjectCommandHandler Handler;

	const TSharedPtr<FJsonObject> Initial = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> InitialFingerprint = CortexCOTest::FingerprintOf(Initial);
	TestFalse(TEXT("graph starts clean"), Package->IsDirty());

	const FCortexCommandResult Added = CortexCOTest::Run(Handler, TEXT("add_node"),
		CortexCOAddNodeParams(AssetPath, TEXT("CustomizableObjectNodeObjectChild"), InitialFingerprint));
	if (!TestTrue(*FString::Printf(TEXT("add_node succeeds: %s"), *Added.ErrorMessage), Added.bSuccess))
	{
		return false;
	}
	TestTrue(TEXT("add_node dirties package"), Package->IsDirty());
	const TSharedPtr<FJsonObject>* AddedNodePtr = nullptr;
	TestTrue(TEXT("add_node returns node"), Added.Data->TryGetObjectField(TEXT("node"), AddedNodePtr) && AddedNodePtr != nullptr);
	const FString AddedName = AddedNodePtr != nullptr ? CortexCOTest::NodeName(*AddedNodePtr) : FString();
	const TSharedPtr<FJsonObject> AfterAdd = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestNotEqual(TEXT("fingerprint changes after add_node"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(AfterAdd)),
		CortexCOTest::Serialize(InitialFingerprint));
	const TSharedPtr<FJsonObject> GraphNode = CortexCOTest::FindNodeByName(AfterAdd, AddedName);
	if (TestNotNull(TEXT("added node appears in get_graph"), GraphNode.Get()) && AddedNodePtr != nullptr)
	{
		TestEqual(TEXT("add_node JSON matches get_graph node"),
			CortexCOTest::Serialize(*AddedNodePtr), CortexCOTest::Serialize(GraphNode));
	}

	TestTrue(TEXT("undo is available"), GEditor != nullptr && GEditor->UndoTransaction());
	const TSharedPtr<FJsonObject> AfterUndo = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestNull(TEXT("undo removes the node"), CortexCOTest::FindNodeByName(AfterUndo, AddedName).Get());
	TestNull(TEXT("undo leaves only the base node"),
		CortexCOTest::FindNodeByClass(AfterUndo, TEXT("CustomizableObjectNodeObjectChild"), false).Get());

	// Refusals leave the graph intact.
	const TSharedPtr<FJsonObject> CurrentFingerprint = CortexCOTest::FingerprintOf(AfterUndo);
	const FCortexCommandResult MissingFingerprint = CortexCOTest::Run(Handler, TEXT("add_node"),
		CortexCOAddNodeParams(AssetPath, TEXT("CustomizableObjectNodeObjectChild"), nullptr));
	TestFalse(TEXT("missing fingerprint is refused"), MissingFingerprint.bSuccess);
	TestEqual(TEXT("missing fingerprint is INVALID_FIELD"), MissingFingerprint.ErrorCode, CortexErrorCodes::InvalidField);

	const FCortexCommandResult UnknownClass = CortexCOTest::Run(Handler, TEXT("add_node"),
		CortexCOAddNodeParams(AssetPath, TEXT("Nope"), CurrentFingerprint));
	TestFalse(TEXT("unknown class is refused"), UnknownClass.bSuccess);
	TestEqual(TEXT("unknown class is CLASS_NOT_FOUND"), UnknownClass.ErrorCode, CortexErrorCodes::ClassNotFound);

	const FCortexCommandResult SecondBase = CortexCOTest::Run(Handler, TEXT("add_node"),
		CortexCOAddNodeParams(AssetPath, TEXT("CustomizableObjectNodeObject"), CurrentFingerprint));
	TestFalse(TEXT("second base is refused"), SecondBase.bSuccess);
	TestEqual(TEXT("second base is INVALID_OPERATION"), SecondBase.ErrorCode, CortexErrorCodes::InvalidOperation);

	const FCortexCommandResult SwitchClass = CortexCOTest::Run(Handler, TEXT("add_node"),
		CortexCOAddNodeParams(AssetPath, TEXT("CONodeSwitch"), CurrentFingerprint));
	TestFalse(TEXT("CONodeSwitch needs configuration"), SwitchClass.bSuccess);
	TestEqual(TEXT("CONodeSwitch is CLASS_REQUIRES_CONFIGURATION"), SwitchClass.ErrorCode,
		CortexCustomizableObjectErrorCodes::ClassRequiresConfiguration);

	Package->SetDirtyFlag(false);
	const FCortexCommandResult DryRun = CortexCOTest::Run(Handler, TEXT("add_node"),
		CortexCOAddNodeParams(AssetPath, TEXT("CustomizableObjectNodeObjectChild"), CurrentFingerprint, true));
	TestTrue(TEXT("dry_run succeeds"), DryRun.bSuccess);
	TestFalse(TEXT("dry_run does not dirty package"), Package->IsDirty());
	TestEqual(TEXT("dry_run leaves fingerprint unchanged"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))),
		CortexCOTest::Serialize(CurrentFingerprint));

	// Stale fingerprint after a real add.
	const FString AddedAgain = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectChild"));
	if (!AddedAgain.IsEmpty())
	{
		const FCortexCommandResult Stale = CortexCOTest::Run(Handler, TEXT("add_node"),
			CortexCOAddNodeParams(AssetPath, TEXT("CustomizableObjectNodeObjectChild"), CurrentFingerprint));
		TestFalse(TEXT("stale fingerprint is refused"), Stale.bSuccess);
		TestEqual(TEXT("stale fingerprint is STALE_PRECONDITION"), Stale.ErrorCode, CortexErrorCodes::StalePrecondition);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOGraphAuthorLinkTest,
	"Cortex.CustomizableObject.GraphAuthor.Link",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOGraphAuthorLinkTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	const FString AssetPath = Folder / TEXT("CO_Link");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_Link"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	FCortexCustomizableObjectCommandHandler Handler;

	const TSharedPtr<FJsonObject> Graph = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> Base = CortexCOTest::FindNodeByClass(Graph, TEXT("CustomizableObjectNodeObject"), true);
	const FString BaseName = CortexCOTest::NodeName(Base);
	const FString ChildName = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectChild"));
	if (ChildName.IsEmpty())
	{
		return false;
	}
	const TSharedPtr<FJsonObject> Ready = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> ChildPin = CortexCOTest::FindPin(
		CortexCOTest::FindNodeByName(Ready, ChildName), TEXT("output"), TEXT("object"));
	const TSharedPtr<FJsonObject> BasePin = CortexCOTest::FindPin(
		CortexCOTest::FindNodeByName(Ready, BaseName), TEXT("input"), TEXT("object"));
	if (!TestTrue(TEXT("link pins resolve"), ChildPin.IsValid() && BasePin.IsValid()))
	{
		return false;
	}
	const FString FromAddress = CortexCOTest::PinAddress(ChildPin);
	const FString ToAddress = CortexCOTest::PinAddress(BasePin);

	TSharedPtr<FJsonObject> LinkParams = CortexCOTest::MakeJson();
	LinkParams->SetStringField(TEXT("asset_path"), AssetPath);
	LinkParams->SetStringField(TEXT("from"), FromAddress);
	LinkParams->SetStringField(TEXT("to"), ToAddress);
	LinkParams->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(Ready));
	const FCortexCommandResult Linked = CortexCOTest::Run(Handler, TEXT("link"), LinkParams);
	if (TestTrue(*FString::Printf(TEXT("link succeeds: %s"), *Linked.ErrorMessage), Linked.bSuccess))
	{
		TestEqual(TEXT("link reports changed 1"), Linked.Data->GetIntegerField(TEXT("changed")), 1);
	}
	TestTrue(TEXT("link dirty expected"), Object->GetOutermost()->IsDirty());

	const TSharedPtr<FJsonObject> LinkedGraph = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	LinkParams->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(LinkedGraph));
	const FCortexCommandResult Repeat = CortexCOTest::Run(Handler, TEXT("link"), LinkParams);
	TestTrue(TEXT("repeat link succeeds"), Repeat.bSuccess);
	if (Repeat.bSuccess)
	{
		TestEqual(TEXT("repeat link is a no-op"), Repeat.Data->GetIntegerField(TEXT("changed")), 0);
	}

	// Reversed direction.
	TSharedPtr<FJsonObject> ReversedParams = CortexCOTest::MakeJson();
	ReversedParams->SetStringField(TEXT("asset_path"), AssetPath);
	ReversedParams->SetStringField(TEXT("from"), ToAddress);
	ReversedParams->SetStringField(TEXT("to"), FromAddress);
	ReversedParams->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(LinkedGraph));
	const FCortexCommandResult Reversed = CortexCOTest::Run(Handler, TEXT("link"), ReversedParams);
	TestFalse(TEXT("reversed link is refused"), Reversed.bSuccess);
	TestEqual(TEXT("reversed link is PIN_DIRECTION"), Reversed.ErrorCode, CortexCustomizableObjectErrorCodes::PinDirection);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOGraphAuthorSetPropsTest,
	"Cortex.CustomizableObject.GraphAuthor.SetNodeProps",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOGraphAuthorSetPropsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	const FString AssetPath = Folder / TEXT("CO_Props");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_Props"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	FCortexCustomizableObjectCommandHandler Handler;

	const TSharedPtr<FJsonObject> Graph = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> Base = CortexCOTest::FindNodeByClass(Graph, TEXT("CustomizableObjectNodeObject"), true);
	const FString BaseName = CortexCOTest::NodeName(Base);
	TestTrue(TEXT("base pin_names rename succeeds"),
		CortexCOTest::SetNodeProps(*this, Handler, AssetPath, BaseName, nullptr, CortexCOTest::MakePinNames(TEXT("Character"))));

	const TSharedPtr<FJsonObject> AfterRename = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> BaseAfter = CortexCOTest::FindNodeByName(AfterRename, BaseName);
	const TSharedPtr<FJsonObject> NamePin = CortexCOTest::FindPin(BaseAfter, TEXT("input"), TEXT("string"));
	FString EditableName;
	if (TestNotNull(TEXT("base Name pin exists"), NamePin.Get()) && NamePin->TryGetStringField(TEXT("editable_name"), EditableName))
	{
		TestEqual(TEXT("base editable name reads back"), EditableName, FString(TEXT("Character")));
	}

	// Group property editing and canonical rename.
	const FString GroupName = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectGroup"));
	if (GroupName.IsEmpty())
	{
		return false;
	}
	TSharedPtr<FJsonObject> GroupProps = CortexCOTest::MakeJson();
	GroupProps->SetStringField(TEXT("GroupType"), TEXT("COGT_TOGGLE"));
	TSharedPtr<FJsonObject> GroupPins = CortexCOTest::MakePinNames(TEXT("Outfit"));
	TestTrue(TEXT("group type and name edit succeeds"),
		CortexCOTest::SetNodeProps(*this, Handler, AssetPath, GroupName, GroupProps, GroupPins));

	TSharedPtr<FJsonObject> ReadPropsParams = CortexCOTest::MakeJson();
	ReadPropsParams->SetStringField(TEXT("asset_path"), AssetPath);
	ReadPropsParams->SetBoolField(TEXT("include_properties"), true);
	const FCortexCommandResult ReadProps = CortexCOTest::Run(Handler, TEXT("get_graph"), ReadPropsParams);
	TestTrue(TEXT("get_graph with properties succeeds"), ReadProps.bSuccess);
	if (ReadProps.bSuccess)
	{
		const TSharedPtr<FJsonObject> GroupNode = CortexCOTest::FindNodeByName(ReadProps.Data, GroupName);
		const TSharedPtr<FJsonObject>* Properties = nullptr;
		if (TestTrue(TEXT("group properties are present"),
			GroupNode.IsValid() && GroupNode->TryGetObjectField(TEXT("properties"), Properties) && Properties != nullptr))
		{
			TestEqual(TEXT("GroupType reads back as toggle"),
				(*Properties)->GetStringField(TEXT("GroupType")), FString(TEXT("COGT_TOGGLE")));
			TestEqual(TEXT("GroupName reads back as Outfit"),
				(*Properties)->GetStringField(TEXT("GroupName")), FString(TEXT("Outfit")));
		}
	}

	// Refusals leave the graph untouched.
	const TSharedPtr<FJsonObject> BeforeRefusals = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> BeforeFingerprint = CortexCOTest::FingerprintOf(BeforeRefusals);

	TSharedPtr<FJsonObject> NotEditable = CortexCOTest::MakeJson();
	NotEditable->SetStringField(TEXT("ObjectName"), TEXT("Nope"));
	const FCortexCommandResult NotEditableResult = CortexCOTest::Run(Handler, TEXT("set_node_props"),
		[&]()
		{
			TSharedPtr<FJsonObject> P = CortexCOTest::MakeJson();
			P->SetStringField(TEXT("asset_path"), AssetPath);
			P->SetStringField(TEXT("node"), BaseName);
			P->SetObjectField(TEXT("expected_fingerprint"), BeforeFingerprint);
			P->SetObjectField(TEXT("props"), NotEditable);
			return P;
		}());
	TestFalse(TEXT("ObjectName is refused"), NotEditableResult.bSuccess);
	TestEqual(TEXT("ObjectName is PROPERTY_NOT_EDITABLE"), NotEditableResult.ErrorCode, CortexErrorCodes::PropertyNotEditable);

	TSharedPtr<FJsonObject> ParentProp = CortexCOTest::MakeJson();
	ParentProp->SetStringField(TEXT("ParentObject"), TEXT("/Game/X.X"));
	const FCortexCommandResult ParentResult = CortexCOTest::Run(Handler, TEXT("set_node_props"),
		[&]()
		{
			TSharedPtr<FJsonObject> P = CortexCOTest::MakeJson();
			P->SetStringField(TEXT("asset_path"), AssetPath);
			P->SetStringField(TEXT("node"), BaseName);
			P->SetObjectField(TEXT("expected_fingerprint"), BeforeFingerprint);
			P->SetObjectField(TEXT("props"), ParentProp);
			return P;
		}());
	TestFalse(TEXT("ParentObject is refused"), ParentResult.bSuccess);
	TestEqual(TEXT("ParentObject is PROPERTY_NOT_EDITABLE"), ParentResult.ErrorCode, CortexErrorCodes::PropertyNotEditable);

	const FCortexCommandResult UnknownPropResult = CortexCOTest::Run(Handler, TEXT("set_node_props"),
		[&]()
		{
			TSharedPtr<FJsonObject> Props = CortexCOTest::MakeJson();
			Props->SetStringField(TEXT("Nope"), TEXT("x"));
			TSharedPtr<FJsonObject> P = CortexCOTest::MakeJson();
			P->SetStringField(TEXT("asset_path"), AssetPath);
			P->SetStringField(TEXT("node"), BaseName);
			P->SetObjectField(TEXT("expected_fingerprint"), BeforeFingerprint);
			P->SetObjectField(TEXT("props"), Props);
			return P;
		}());
	TestFalse(TEXT("unknown property is refused"), UnknownPropResult.bSuccess);
	TestEqual(TEXT("unknown property is PROPERTY_NOT_FOUND"), UnknownPropResult.ErrorCode, CortexErrorCodes::PropertyNotFound);

	// Non-editable pin.
	const FCortexCommandResult PinRefuse = CortexCOTest::Run(Handler, TEXT("set_node_props"),
		[&]()
		{
			TSharedPtr<FJsonObject> PinNames = CortexCOTest::MakeJson();
			PinNames->SetStringField(TEXT("Components"), TEXT("Bad"));
			TSharedPtr<FJsonObject> P = CortexCOTest::MakeJson();
			P->SetStringField(TEXT("asset_path"), AssetPath);
			P->SetStringField(TEXT("node"), BaseName);
			P->SetObjectField(TEXT("expected_fingerprint"), BeforeFingerprint);
			P->SetObjectField(TEXT("pin_names"), PinNames);
			return P;
		}());
	TestFalse(TEXT("renaming Components pin is refused"), PinRefuse.bSuccess);
	TestEqual(TEXT("Components pin rename is PIN_NOT_RENAMEABLE"), PinRefuse.ErrorCode,
		CortexCustomizableObjectErrorCodes::PinNotRenameable);

	TSharedPtr<FJsonObject> LongPin = CortexCOTest::MakeJson();
	LongPin->SetStringField(TEXT("Name"), FString::ChrN(NAME_SIZE + 5, TEXT('x')));
	const FCortexCommandResult LongPinResult = CortexCOTest::Run(Handler, TEXT("set_node_props"),
		[&]()
		{
			TSharedPtr<FJsonObject> P = CortexCOTest::MakeJson();
			P->SetStringField(TEXT("asset_path"), AssetPath);
			P->SetStringField(TEXT("node"), BaseName);
			P->SetObjectField(TEXT("expected_fingerprint"), BeforeFingerprint);
			P->SetObjectField(TEXT("pin_names"), LongPin);
			return P;
		}());
	TestFalse(TEXT("overlong pin name is refused"), LongPinResult.bSuccess);
	TestEqual(TEXT("overlong pin name is INVALID_VALUE"), LongPinResult.ErrorCode, CortexErrorCodes::InvalidValue);

	TestEqual(TEXT("refusals leave fingerprint unchanged"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))),
		CortexCOTest::Serialize(BeforeFingerprint));

	// Dry run leaves the fingerprint.
	TSharedPtr<FJsonObject> DryProps = CortexCOTest::MakeJson();
	DryProps->SetStringField(TEXT("GroupName"), TEXT("DryOutfit"));
	const FCortexCommandResult DryRun = CortexCOTest::Run(Handler, TEXT("set_node_props"),
		[&]()
		{
			TSharedPtr<FJsonObject> P = CortexCOTest::MakeJson();
			P->SetStringField(TEXT("asset_path"), AssetPath);
			P->SetStringField(TEXT("node"), GroupName);
			P->SetObjectField(TEXT("expected_fingerprint"), BeforeFingerprint);
			P->SetObjectField(TEXT("props"), DryProps);
			P->SetBoolField(TEXT("dry_run"), true);
			return P;
		}());
	TestTrue(TEXT("dry run succeeds"), DryRun.bSuccess);
	TestEqual(TEXT("dry run leaves fingerprint unchanged"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))),
		CortexCOTest::Serialize(BeforeFingerprint));
	return true;
}
