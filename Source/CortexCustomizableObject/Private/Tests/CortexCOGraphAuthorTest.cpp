#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "CortexTypes.h"
#include "Editor.h"
#include "Tests/CortexCOTestUtils.h"

namespace
{
	TSharedPtr<FJsonObject> CortexCOReadGraphWithProps(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetBoolField(TEXT("include_properties"), true);
		const FCortexCommandResult Result = CortexCOTest::Run(Handler, TEXT("get_graph"), Params);
		Test.TestTrue(TEXT("get_graph with properties succeeds"), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	TSharedPtr<FJsonObject> CortexCOFindState(
		const TSharedPtr<FJsonObject>& GraphData,
		const FString& BaseNodeName,
		const FString& StateName)
	{
		const TSharedPtr<FJsonObject> BaseNode = CortexCOTest::FindNodeByName(GraphData, BaseNodeName);
		const TSharedPtr<FJsonObject>* Properties = nullptr;
		if (!BaseNode.IsValid() || !BaseNode->TryGetObjectField(TEXT("properties"), Properties) || Properties == nullptr)
		{
			return nullptr;
		}
		const TArray<TSharedPtr<FJsonValue>>* States = CortexCOTest::ArrayField(*Properties, TEXT("States"));
		if (States == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *States)
		{
			const TSharedPtr<FJsonObject> State = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Name;
			if (State.IsValid() && State->TryGetStringField(TEXT("Name"), Name) && Name == StateName)
			{
				return State;
			}
		}
		return nullptr;
	}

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

	// Replacing an existing link reports the broken link.
	const FString StringA = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeStaticString"));
	const FString StringB = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeStaticString"));
	const FString FanChildA = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectChild"));
	const FString FanChildB = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectChild"));
	const TSharedPtr<FJsonObject> WithStrings = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> BaseStringPin = CortexCOTest::FindPin(
		CortexCOTest::FindNodeByName(WithStrings, BaseName), TEXT("input"), TEXT("string"));
	const TSharedPtr<FJsonObject> StringAPin = CortexCOTest::FindPin(
		CortexCOTest::FindNodeByName(WithStrings, StringA), TEXT("output"), TEXT("string"));
	const TSharedPtr<FJsonObject> StringBPin = CortexCOTest::FindPin(
		CortexCOTest::FindNodeByName(WithStrings, StringB), TEXT("output"), TEXT("string"));
	const TSharedPtr<FJsonObject> FanChildAPin = CortexCOTest::FindPin(
		CortexCOTest::FindNodeByName(WithStrings, FanChildA), TEXT("input"), TEXT("string"));
	const TSharedPtr<FJsonObject> FanChildBPin = CortexCOTest::FindPin(
		CortexCOTest::FindNodeByName(WithStrings, FanChildB), TEXT("input"), TEXT("string"));
	if (TestTrue(TEXT("replacement pins resolve"),
		!StringA.IsEmpty() && !StringB.IsEmpty() && !FanChildA.IsEmpty() && !FanChildB.IsEmpty()
		&& BaseStringPin.IsValid() && StringAPin.IsValid() && StringBPin.IsValid()
		&& FanChildAPin.IsValid() && FanChildBPin.IsValid()))
	{
		const FString StringAFrom = CortexCOTest::PinAddress(StringAPin);
		const FString StringBFrom = CortexCOTest::PinAddress(StringBPin);
		const FString BaseStringTo = CortexCOTest::PinAddress(BaseStringPin);
		const FString FanChildATo = CortexCOTest::PinAddress(FanChildAPin);
		const FString FanChildBTo = CortexCOTest::PinAddress(FanChildBPin);
		if (CortexCOTest::LinkPins(*this, Handler, AssetPath, StringAFrom, BaseStringTo)
			&& CortexCOTest::LinkPins(*this, Handler, AssetPath, StringBFrom, FanChildATo)
			&& CortexCOTest::LinkPins(*this, Handler, AssetPath, StringBFrom, FanChildBTo))
		{
			const TSharedPtr<FJsonObject> BeforeReplace = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
			TSharedPtr<FJsonObject> ReplaceParams = CortexCOTest::MakeJson();
			ReplaceParams->SetStringField(TEXT("asset_path"), AssetPath);
			ReplaceParams->SetStringField(TEXT("from"), StringBFrom);
			ReplaceParams->SetStringField(TEXT("to"), BaseStringTo);
			ReplaceParams->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(BeforeReplace));

			const FCortexCommandResult Refused = CortexCOTest::Run(Handler, TEXT("link"), ReplaceParams);
			TestFalse(TEXT("replacement without opt-in is refused"), Refused.bSuccess);
			TestEqual(TEXT("replacement without opt-in is LINK_WOULD_REPLACE"), Refused.ErrorCode,
				CortexCustomizableObjectErrorCodes::LinkWouldReplace);
			const TArray<TSharedPtr<FJsonValue>>* RefusedBroken = CortexCOTest::ArrayField(Refused.ErrorDetails, TEXT("broken_links"));
			if (TestTrue(TEXT("refusal lists broken link"),
				RefusedBroken != nullptr && RefusedBroken->Num() == 1))
			{
				const TSharedPtr<FJsonObject> Broken = (*RefusedBroken)[0]->AsObject();
				TestEqual(TEXT("refusal broken link from matches first link"), Broken->GetStringField(TEXT("from")), StringAFrom);
				TestEqual(TEXT("refusal broken link to matches second link"), Broken->GetStringField(TEXT("to")), BaseStringTo);
			}

			ReplaceParams->SetBoolField(TEXT("replace_existing"), true);
			ReplaceParams->SetBoolField(TEXT("dry_run"), true);
			const FCortexCommandResult DryReplace = CortexCOTest::Run(Handler, TEXT("link"), ReplaceParams);
			TestTrue(TEXT("dry-run replacement succeeds"), DryReplace.bSuccess);
			if (DryReplace.bSuccess)
			{
				const TArray<TSharedPtr<FJsonValue>>* DryBroken = CortexCOTest::ArrayField(DryReplace.Data, TEXT("broken_links"));
				if (TestTrue(TEXT("dry-run reports only the input-side broken link"),
					DryBroken != nullptr && DryBroken->Num() == 1))
				{
					const TSharedPtr<FJsonObject> Broken = (*DryBroken)[0]->AsObject();
					TestEqual(TEXT("dry-run broken link is the old input source"),
						Broken->GetStringField(TEXT("from")), StringAFrom);
					TestEqual(TEXT("dry-run broken link target is base Name"),
						Broken->GetStringField(TEXT("to")), BaseStringTo);
				}
			}
			TestEqual(TEXT("dry-run replacement leaves fingerprint unchanged"),
				CortexCOTest::Serialize(CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))),
				CortexCOTest::Serialize(CortexCOTest::FingerprintOf(BeforeReplace)));

			ReplaceParams->SetBoolField(TEXT("dry_run"), false);
			const FCortexCommandResult Replaced = CortexCOTest::Run(Handler, TEXT("link"), ReplaceParams);
			TestTrue(TEXT("replacement succeeds with opt-in"), Replaced.bSuccess);
			if (Replaced.bSuccess)
			{
				const TArray<TSharedPtr<FJsonValue>>* ReplacedBroken = CortexCOTest::ArrayField(Replaced.Data, TEXT("broken_links"));
				if (TestTrue(TEXT("replacement reports only the input-side broken link"),
					ReplacedBroken != nullptr && ReplacedBroken->Num() == 1))
				{
					const TSharedPtr<FJsonObject> Broken = (*ReplacedBroken)[0]->AsObject();
					TestEqual(TEXT("replacement broken link is the old input source"),
						Broken->GetStringField(TEXT("from")), StringAFrom);
					TestEqual(TEXT("replacement broken link target is base Name"),
						Broken->GetStringField(TEXT("to")), BaseStringTo);
				}
			}
			const TSharedPtr<FJsonObject> AfterReplace = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
			const TSharedPtr<FJsonObject> ReplacedBasePin = CortexCOTest::FindPin(
				CortexCOTest::FindNodeByName(AfterReplace, BaseName), TEXT("input"), TEXT("string"));
			const TArray<TSharedPtr<FJsonValue>>* Links = CortexCOTest::ArrayField(ReplacedBasePin, TEXT("links"));
			bool bLinkedToB = false;
			bool bLinkedToA = false;
			if (Links != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Value : *Links)
				{
					FString Address;
					if (Value.IsValid() && Value->TryGetString(Address))
					{
						bLinkedToB |= Address == StringBFrom;
						bLinkedToA |= Address == StringAFrom;
					}
				}
			}
			TestTrue(TEXT("base Name is linked to the replacement source"), bLinkedToB);
			TestFalse(TEXT("base Name is no longer linked to the old source"), bLinkedToA);
			for (const FString& FanChildName : {FanChildA, FanChildB})
			{
				const TSharedPtr<FJsonObject> FanPin = CortexCOTest::FindPin(
					CortexCOTest::FindNodeByName(AfterReplace, FanChildName), TEXT("input"), TEXT("string"));
				const TArray<TSharedPtr<FJsonValue>>* FanLinks = CortexCOTest::ArrayField(FanPin, TEXT("links"));
				bool bStillFanOut = false;
				if (FanLinks != nullptr)
				{
					for (const TSharedPtr<FJsonValue>& Value : *FanLinks)
					{
						FString Address;
						if (Value.IsValid() && Value->TryGetString(Address) && Address == StringBFrom)
						{
							bStillFanOut = true;
						}
					}
				}
				TestTrue(*FString::Printf(TEXT("%s keeps its fan-out link after replacement"), *FanChildName), bStillFanOut);
			}
		}
	}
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOGraphAuthorArrayReallocTest,
	"Cortex.CustomizableObject.GraphAuthor.SetNodePropsArrayReallocation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOGraphAuthorArrayReallocTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	const FString AssetPath = Folder / TEXT("CO_Realloc");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_Realloc"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	FCortexCustomizableObjectCommandHandler Handler;
	const TSharedPtr<FJsonObject> Initial = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const FString BaseName = CortexCOTest::NodeName(
		CortexCOTest::FindNodeByClass(Initial, TEXT("CustomizableObjectNodeObject"), true));
	if (BaseName.IsEmpty())
	{
		AddError(TEXT("Base Object node not found"));
		return false;
	}

	auto MakeState = [](const TCHAR* Name)
	{
		TSharedPtr<FJsonObject> State = CortexCOTest::MakeJson();
		State->SetStringField(TEXT("Name"), Name);
		State->SetArrayField(TEXT("RuntimeParameters"), {});
		State->SetObjectField(TEXT("ForcedParameterValues"), CortexCOTest::MakeJson());
		return State;
	};
	TArray<TSharedPtr<FJsonValue>> InitialStates;
	InitialStates.Add(MakeShared<FJsonValueObject>(MakeState(TEXT("Default"))));
	InitialStates.Add(MakeShared<FJsonValueObject>(MakeState(TEXT("Second"))));
	TSharedPtr<FJsonObject> InitialProps = CortexCOTest::MakeJson();
	InitialProps->SetArrayField(TEXT("States"), InitialStates);
	if (!CortexCOTest::SetNodeProps(*this, Handler, AssetPath, BaseName, InitialProps, nullptr))
	{
		return false;
	}

	TArray<TSharedPtr<FJsonValue>> ReplacingStates;
	ReplacingStates.Add(MakeShared<FJsonValueObject>(MakeState(TEXT("Default"))));
	ReplacingStates.Add(MakeShared<FJsonValueObject>(MakeState(TEXT("Temp"))));
	ReplacingStates.Add(MakeShared<FJsonValueObject>(MakeState(TEXT("Extra"))));
	TSharedPtr<FJsonObject> ReplaceProps = CortexCOTest::MakeJson();
	// Replacing the whole array first reallocates its element storage; the nested path must be
	// re-resolved against the new storage instead of writing through the staged pointer.
	ReplaceProps->SetArrayField(TEXT("States"), ReplacingStates);
	ReplaceProps->SetStringField(TEXT("States[1].Name"), TEXT("RenamedSecond"));
	const TSharedPtr<FJsonObject> Graph = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
	Params->SetStringField(TEXT("asset_path"), AssetPath);
	Params->SetStringField(TEXT("node"), BaseName);
	Params->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(Graph));
	Params->SetObjectField(TEXT("props"), ReplaceProps);
	const FCortexCommandResult Result = CortexCOTest::Run(Handler, TEXT("set_node_props"), Params);
	if (!TestTrue(*FString::Printf(TEXT("array replacement edit succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* PropValues = CortexCOTest::ArrayField(Result.Data, TEXT("props"));
	bool bEchoedNestedPath = false;
	bool bNestedValue = false;
	if (TestTrue(TEXT("response lists both edited paths"), PropValues != nullptr && PropValues->Num() == 2))
	{
		for (const TSharedPtr<FJsonValue>& Value : *PropValues)
		{
			const TSharedPtr<FJsonObject> PropObj = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Path;
			if (PropObj.IsValid() && PropObj->TryGetStringField(TEXT("path"), Path))
			{
				if (Path == TEXT("States[1].Name"))
				{
					bEchoedNestedPath = true;
					const TSharedPtr<FJsonValue> NestedValue = PropObj->TryGetField(TEXT("value"));
					bNestedValue = NestedValue.IsValid() && NestedValue->AsString() == TEXT("RenamedSecond");
				}
			}
		}
	}
	TestTrue(TEXT("response echoes the requested nested path"), bEchoedNestedPath);
	TestTrue(TEXT("nested value reads back after array replacement"), bNestedValue);

	const TSharedPtr<FJsonObject> After = CortexCOReadGraphWithProps(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> BaseNode = CortexCOTest::FindNodeByName(After, BaseName);
	const TSharedPtr<FJsonObject>* Properties = nullptr;
	if (TestTrue(TEXT("properties are present"),
		BaseNode.IsValid() && BaseNode->TryGetObjectField(TEXT("properties"), Properties) && Properties != nullptr))
	{
		const TArray<TSharedPtr<FJsonValue>>* States = CortexCOTest::ArrayField(*Properties, TEXT("States"));
		TestTrue(TEXT("States has three entries"), States != nullptr && States->Num() == 3);
		const TSharedPtr<FJsonObject> SecondState = CortexCOFindState(After, BaseName, TEXT("RenamedSecond"));
		TestNotNull(TEXT("renamed second state is present"), SecondState.Get());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOGraphAuthorGroupRenameTest,
	"Cortex.CustomizableObject.GraphAuthor.GroupRenameStateSync",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOGraphAuthorGroupRenameTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	const FString AssetPath = Folder / TEXT("CO_GroupRename");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_GroupRename"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	FCortexCustomizableObjectCommandHandler Handler;
	if (!CortexCOTest::BuildCharacterFixture(*this, Handler, AssetPath))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> Graph = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const FString BaseName = CortexCOTest::NodeName(
		CortexCOTest::FindNodeByClass(Graph, TEXT("CustomizableObjectNodeObject"), true));
	const TSharedPtr<FJsonObject> OutfitGroup = CortexCOTest::FindGroup(Graph, TEXT("Outfit"));
	if (!TestNotNull(TEXT("Outfit group exists"), OutfitGroup.Get()))
	{
		return false;
	}
	const FString GroupNodeName = OutfitGroup->GetStringField(TEXT("node"));

	// Rename through the Name pin; the engine group handler rewrites the linked root's states.
	TSharedPtr<FJsonObject> RenameParams = CortexCOTest::MakeJson();
	RenameParams->SetStringField(TEXT("asset_path"), AssetPath);
	RenameParams->SetStringField(TEXT("node"), GroupNodeName);
	RenameParams->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(Graph));
	RenameParams->SetObjectField(TEXT("pin_names"), CortexCOTest::MakePinNames(TEXT("OutfitRenamed")));
	const FCortexCommandResult Renamed = CortexCOTest::Run(Handler, TEXT("set_node_props"), RenameParams);
	if (!TestTrue(*FString::Printf(TEXT("group rename succeeds: %s"), *Renamed.ErrorMessage), Renamed.bSuccess))
	{
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* Affected = CortexCOTest::ArrayField(Renamed.Data, TEXT("affected_nodes"));
	bool bAffectedBase = false;
	if (Affected != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& Value : *Affected)
		{
			FString NodeName;
			if (Value.IsValid() && Value->TryGetString(NodeName) && NodeName == BaseName)
			{
				bAffectedBase = true;
			}
		}
	}
	TestTrue(TEXT("rename reports the affected root node"), bAffectedBase);
	const TSharedPtr<FJsonObject> AfterRename = CortexCOReadGraphWithProps(*this, Handler, AssetPath);
	TestNotNull(TEXT("renamed group is visible"), CortexCOTest::FindGroup(AfterRename, TEXT("OutfitRenamed")).Get());
	const TSharedPtr<FJsonObject> RenamedState = CortexCOFindState(AfterRename, BaseName, TEXT("FormalState"));
	if (TestNotNull(TEXT("FormalState survives rename"), RenamedState.Get()))
	{
		const TSharedPtr<FJsonObject>* Forced = nullptr;
		if (TestTrue(TEXT("FormalState has forced values"),
			RenamedState->TryGetObjectField(TEXT("ForcedParameterValues"), Forced) && Forced != nullptr))
		{
			TestEqual(TEXT("forced value key follows the renamed group"),
				(*Forced)->GetStringField(TEXT("OutfitRenamed")), FString(TEXT("Formal")));
			TestFalse(TEXT("old forced key is gone"), (*Forced)->HasField(TEXT("Outfit")));
		}
	}

	TestTrue(TEXT("undo is available"), GEditor != nullptr && GEditor->UndoTransaction());
	const TSharedPtr<FJsonObject> AfterUndo = CortexCOReadGraphWithProps(*this, Handler, AssetPath);
	TestNotNull(TEXT("undo restores the group name"), CortexCOTest::FindGroup(AfterUndo, TEXT("Outfit")).Get());
	const TSharedPtr<FJsonObject> UndoState = CortexCOFindState(AfterUndo, BaseName, TEXT("FormalState"));
	if (TestNotNull(TEXT("FormalState survives undo"), UndoState.Get()))
	{
		const TSharedPtr<FJsonObject>* Forced = nullptr;
		if (TestTrue(TEXT("FormalState still has forced values"),
			UndoState->TryGetObjectField(TEXT("ForcedParameterValues"), Forced) && Forced != nullptr))
		{
			TestEqual(TEXT("undo restores the forced value key"), (*Forced)->GetStringField(TEXT("Outfit")), FString(TEXT("Formal")));
			TestFalse(TEXT("renamed forced key is gone after undo"), (*Forced)->HasField(TEXT("OutfitRenamed")));
		}
	}

	// A group whose linked root has a ParentObject is cross-asset and must refuse the rename.
	UCustomizableObject* DummyParent = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_RenameParent"));
	if (TestNotNull(TEXT("dummy parent is created"), DummyParent)
		&& TestTrue(TEXT("base parent is set"), CortexCOTest::SetParentObjectViaReflection(Object, DummyParent)))
	{
		const TSharedPtr<FJsonObject> BeforeCross = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
		TSharedPtr<FJsonObject> CrossParams = CortexCOTest::MakeJson();
		CrossParams->SetStringField(TEXT("asset_path"), AssetPath);
		CrossParams->SetStringField(TEXT("node"), GroupNodeName);
		CrossParams->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(BeforeCross));
		TSharedPtr<FJsonObject> CrossProps = CortexCOTest::MakeJson();
		CrossProps->SetStringField(TEXT("GroupName"), TEXT("OutfitCross"));
		CrossParams->SetObjectField(TEXT("props"), CrossProps);
		const FCortexCommandResult CrossResult = CortexCOTest::Run(Handler, TEXT("set_node_props"), CrossParams);
		TestFalse(TEXT("cross-asset group rename is refused"), CrossResult.bSuccess);
		TestEqual(TEXT("cross-asset rename is CROSS_ASSET_EDIT"), CrossResult.ErrorCode,
			CortexCustomizableObjectErrorCodes::CrossAssetEdit);
		const TSharedPtr<FJsonObject> AfterCross = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
		TestNotNull(TEXT("group name is unchanged after refusal"), CortexCOTest::FindGroup(AfterCross, TEXT("Outfit")).Get());
		TestEqual(TEXT("refusal leaves fingerprint unchanged"),
			CortexCOTest::Serialize(CortexCOTest::FingerprintOf(AfterCross)),
			CortexCOTest::Serialize(CortexCOTest::FingerprintOf(BeforeCross)));
	}
	return true;
}
