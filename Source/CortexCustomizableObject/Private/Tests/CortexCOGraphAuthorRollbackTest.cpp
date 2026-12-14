#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexTypes.h"
#include "Operations/CortexCOGraphAuthorOps.h"
#include "Tests/CortexCOTestUtils.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOGraphAuthorFaultRollbackTest,
	"Cortex.CustomizableObject.GraphAuthor.FaultRollback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOGraphAuthorFaultRollbackTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	const FString AssetPath = Folder / TEXT("CO_Rollback");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_Rollback"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	UPackage* Package = Object->GetOutermost();
	Package->SetDirtyFlag(false);
	FCortexCustomizableObjectCommandHandler Handler;

	// add_node late fault rollback.
	const TSharedPtr<FJsonObject> Initial = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> InitialFingerprint = CortexCOTest::FingerprintOf(Initial);
	TSharedPtr<FJsonObject> AddParams = CortexCOTest::MakeJson();
	AddParams->SetStringField(TEXT("asset_path"), AssetPath);
	AddParams->SetStringField(TEXT("class"), TEXT("CustomizableObjectNodeObjectChild"));
	AddParams->SetObjectField(TEXT("expected_fingerprint"), InitialFingerprint);
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::AfterAddNode);
	const FCortexCommandResult AddFault = CortexCOTest::Run(Handler, TEXT("add_node"), AddParams);
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::None);
	TestFalse(TEXT("faulted add_node fails"), AddFault.bSuccess);
	TestEqual(TEXT("faulted add_node reports READBACK_MISMATCH"), AddFault.ErrorCode, CortexErrorCodes::ReadbackMismatch);
	const TSharedPtr<FJsonObject> AfterAddRollback = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestNull(TEXT("rollback removes the new node"),
		CortexCOTest::FindNodeByClass(AfterAddRollback, TEXT("CustomizableObjectNodeObjectChild"), false).Get());
	TestEqual(TEXT("rollback restores the add_node fingerprint"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(AfterAddRollback)),
		CortexCOTest::Serialize(InitialFingerprint));
	TestFalse(TEXT("rollback restores the clean package flag"), Package->IsDirty());

	// Prepare a child and base pins for link fault rollback.
	const FString ChildName = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectChild"));
	if (ChildName.IsEmpty())
	{
		return false;
	}
	Package->SetDirtyFlag(false);
	const TSharedPtr<FJsonObject> BeforeLink = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> BeforeLinkFingerprint = CortexCOTest::FingerprintOf(BeforeLink);
	const TSharedPtr<FJsonObject> Base = CortexCOTest::FindNodeByClass(BeforeLink, TEXT("CustomizableObjectNodeObject"), true);
	const FString BaseName = CortexCOTest::NodeName(Base);
	const TSharedPtr<FJsonObject> ChildPin = CortexCOTest::FindPin(
		CortexCOTest::FindNodeByName(BeforeLink, ChildName), TEXT("output"), TEXT("object"));
	const TSharedPtr<FJsonObject> BasePin = CortexCOTest::FindPin(
		CortexCOTest::FindNodeByName(BeforeLink, BaseName), TEXT("input"), TEXT("object"));
	if (!TestTrue(TEXT("link pins resolve"), ChildPin.IsValid() && BasePin.IsValid()))
	{
		return false;
	}
	TSharedPtr<FJsonObject> LinkParams = CortexCOTest::MakeJson();
	LinkParams->SetStringField(TEXT("asset_path"), AssetPath);
	LinkParams->SetStringField(TEXT("from"), CortexCOTest::PinAddress(ChildPin));
	LinkParams->SetStringField(TEXT("to"), CortexCOTest::PinAddress(BasePin));
	LinkParams->SetObjectField(TEXT("expected_fingerprint"), BeforeLinkFingerprint);
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::AfterLink);
	const FCortexCommandResult LinkFault = CortexCOTest::Run(Handler, TEXT("link"), LinkParams);
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::None);
	TestFalse(TEXT("faulted link fails"), LinkFault.bSuccess);
	TestEqual(TEXT("faulted link reports READBACK_MISMATCH"), LinkFault.ErrorCode, CortexErrorCodes::ReadbackMismatch);
	const TSharedPtr<FJsonObject> AfterLinkRollback = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestEqual(TEXT("rollback restores the link fingerprint"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(AfterLinkRollback)),
		CortexCOTest::Serialize(BeforeLinkFingerprint));
	const TArray<TSharedPtr<FJsonValue>>* Links = CortexCOTest::ArrayField(AfterLinkRollback, TEXT("links"));
	TestTrue(TEXT("rollback leaves no link"), Links == nullptr || Links->Num() == 0);
	TestFalse(TEXT("rollback restores the clean package flag after link"), Package->IsDirty());

	// set_node_props late fault rollback.
	const FString GroupName = CortexCOTest::AddNode(*this, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectGroup"));
	if (GroupName.IsEmpty())
	{
		return false;
	}
	Package->SetDirtyFlag(false);
	const TSharedPtr<FJsonObject> BeforeProps = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> BeforePropsFingerprint = CortexCOTest::FingerprintOf(BeforeProps);
	TSharedPtr<FJsonObject> Props = CortexCOTest::MakeJson();
	Props->SetStringField(TEXT("GroupType"), TEXT("COGT_ONE"));
	TSharedPtr<FJsonObject> PropsParams = CortexCOTest::MakeJson();
	PropsParams->SetStringField(TEXT("asset_path"), AssetPath);
	PropsParams->SetStringField(TEXT("node"), GroupName);
	PropsParams->SetObjectField(TEXT("expected_fingerprint"), BeforePropsFingerprint);
	PropsParams->SetObjectField(TEXT("props"), Props);
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::AfterNodeProps);
	const FCortexCommandResult PropsFault = CortexCOTest::Run(Handler, TEXT("set_node_props"), PropsParams);
	CortexCO::SetGraphAuthorFaultPointForTest(CortexCO::ECortexCOFaultPoint::None);
	TestFalse(TEXT("faulted set_node_props fails"), PropsFault.bSuccess);
	TestEqual(TEXT("faulted set_node_props reports READBACK_MISMATCH"), PropsFault.ErrorCode, CortexErrorCodes::ReadbackMismatch);
	const TSharedPtr<FJsonObject> AfterPropsRollback = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TestEqual(TEXT("rollback restores the set_node_props fingerprint"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(AfterPropsRollback)),
		CortexCOTest::Serialize(BeforePropsFingerprint));
	TestFalse(TEXT("rollback restores the clean package flag after set_node_props"), Package->IsDirty());
	return true;
}
