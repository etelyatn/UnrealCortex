#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "CortexTypes.h"
#include "Misc/EngineVersionComparison.h"
#include "Operations/CortexCOAsset.h"
#include "Tests/CortexCOTestUtils.h"
#if !UE_VERSION_OLDER_THAN(5, 9, 0)
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "MuCOE/EdGraphSchema_CustomizableObject.h"
#include "UObject/UnrealType.h"
#endif

namespace
{
	FString CortexCOCollectDiagnostics(const TSharedPtr<FJsonObject>& Result)
	{
		if (!Result.IsValid())
		{
			return FString();
		}
		const TArray<TSharedPtr<FJsonValue>>* Diagnostics = nullptr;
		if (!Result->TryGetArrayField(TEXT("diagnostics"), Diagnostics) || Diagnostics == nullptr)
		{
			return FString();
		}
		FString Text;
		for (const TSharedPtr<FJsonValue>& Value : *Diagnostics)
		{
			const TSharedPtr<FJsonObject> Diag = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Message;
			if (Diag.IsValid() && Diag->TryGetStringField(TEXT("message"), Message))
			{
				Text += Message + TEXT("\n");
			}
		}
		return Text;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOCompileParentChainTest,
	"Cortex.CustomizableObject.Compile.ParentChainRooting",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOCompileParentChainTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();

	UCustomizableObject* Parent = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_Parent"));
	UCustomizableObject* Child = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_Child"));
	if (!TestNotNull(TEXT("parent CO is created"), Parent)
		|| !TestNotNull(TEXT("child CO is created"), Child)
		|| !TestTrue(TEXT("child ParentObject is set"), CortexCOTest::SetParentObjectViaReflection(Child, Parent)))
	{
		return false;
	}
	const FString ParentPath = Folder / TEXT("CO_Parent");
	const FString ChildPath = Folder / TEXT("CO_Child");

	const TSharedPtr<FJsonObject> ParentCompile = CortexCOTest::StartCompile(*this, *Handler, ParentPath);
	if (!TestNotNull(TEXT("parent compile starts"), ParentCompile.Get()))
	{
		return false;
	}
	const FString ParentJobId = ParentCompile->GetStringField(TEXT("job_id"));
	TSharedPtr<FJsonObject> ChildCompileParams = CortexCOTest::MakeJson();
	ChildCompileParams->SetStringField(TEXT("asset_path"), ChildPath);
	const FCortexCommandResult ChildCompile = CortexCOTest::Run(*Handler, TEXT("compile"), ChildCompileParams);
	if (TestTrue(TEXT("child compile during parent compile succeeds"), ChildCompile.bSuccess))
	{
		TestEqual(TEXT("child compile reuses the parent-root job"),
			ChildCompile.Data->GetStringField(TEXT("job_id")), ParentJobId);
		TestTrue(TEXT("child compile reports reused"), ChildCompile.Data->GetBoolField(TEXT("reused")));
	}
	else
	{
		AddError(FString::Printf(TEXT("child compile failed: [%s] %s"), *ChildCompile.ErrorCode, *ChildCompile.ErrorMessage));
	}

	// A cycle in the ParentObject chain is refused before any job is created.
	UCustomizableObject* CycleA = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_CycleA"));
	UCustomizableObject* CycleB = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_CycleB"));
	if (TestNotNull(TEXT("cycle A is created"), CycleA)
		&& TestNotNull(TEXT("cycle B is created"), CycleB)
		&& TestTrue(TEXT("cycle A parent is set"), CortexCOTest::SetParentObjectViaReflection(CycleA, CycleB))
		&& TestTrue(TEXT("cycle B parent is set"), CortexCOTest::SetParentObjectViaReflection(CycleB, CycleA)))
	{
		for (const TCHAR* CycleName : { TEXT("CO_CycleA"), TEXT("CO_CycleB") })
		{
			TSharedPtr<FJsonObject> CycleParams = CortexCOTest::MakeJson();
			CycleParams->SetStringField(TEXT("asset_path"), Folder / CycleName);
			const FCortexCommandResult CycleCompile = CortexCOTest::Run(*Handler, TEXT("compile"), CycleParams);
			TestFalse(TEXT("cycle compile is refused"), CycleCompile.bSuccess);
			TestEqual(TEXT("cycle compile is PARENT_GRAPH_INVALID"), CycleCompile.ErrorCode,
				CortexCustomizableObjectErrorCodes::ParentGraphInvalid);
		}
	}

	// A child whose parent has no base Object node is refused without traversal.
	UCustomizableObject* NoBaseParent = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_NoBaseParent"));
	UCustomizableObject* NoBaseChild = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_NoBaseChild"));
	if (TestNotNull(TEXT("no-base parent is created"), NoBaseParent)
		&& TestNotNull(TEXT("no-base child is created"), NoBaseChild)
		&& TestTrue(TEXT("no-base child parent is set"), CortexCOTest::SetParentObjectViaReflection(NoBaseChild, NoBaseParent)))
	{
		UEdGraph* NoBaseGraph = CortexCO::GetSourceGraph(NoBaseParent);
		UEdGraphNode* NoBaseNode = CortexCO::FindBaseObjectNode(NoBaseParent);
		if (TestNotNull(TEXT("no-base parent graph exists"), NoBaseGraph)
			&& TestNotNull(TEXT("no-base parent base node exists"), NoBaseNode))
		{
			NoBaseGraph->RemoveNode(NoBaseNode);
			NoBaseGraph->NotifyGraphChanged();
			TSharedPtr<FJsonObject> NoBaseParams = CortexCOTest::MakeJson();
			NoBaseParams->SetStringField(TEXT("asset_path"), Folder / TEXT("CO_NoBaseChild"));
			const FCortexCommandResult NoBaseCompile = CortexCOTest::Run(*Handler, TEXT("compile"), NoBaseParams);
			TestFalse(TEXT("child of base-less parent is refused"), NoBaseCompile.bSuccess);
			TestEqual(TEXT("child of base-less parent is PARENT_GRAPH_INVALID"), NoBaseCompile.ErrorCode,
				CortexCustomizableObjectErrorCodes::ParentGraphInvalid);
		}
	}

	CortexCOTest::AddJobWait(*this, Handler, ParentJobId, 240.0,
		[this, Scope, Handler](const TSharedPtr<FJsonObject>& Summary)
		{
			FString TerminalStatus;
			Summary->TryGetStringField(TEXT("status"), TerminalStatus);
			TestTrue(TEXT("parent compile reaches a terminal state"),
				TerminalStatus == TEXT("succeeded") || TerminalStatus == TEXT("failed"));
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOCompileRealErrorTest,
	"Cortex.CustomizableObject.Compile.RealCompilerDiagnostics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOCompileRealErrorTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_RealError");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_RealError"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	const TSharedPtr<FJsonObject> Initial = CortexCOTest::ReadGraph(*this, *Handler, AssetPath);
	const FString BaseName = CortexCOTest::NodeName(
		CortexCOTest::FindNodeByClass(Initial, TEXT("CustomizableObjectNodeObject"), true));
	if (BaseName.IsEmpty())
	{
		AddError(TEXT("Base Object node not found"));
		return false;
	}
#if UE_VERSION_OLDER_THAN(5, 9, 0)
	const FString ComponentName = CortexCOTest::AddNode(*this, *Handler, AssetPath, TEXT("CONodeComponentSkeletalMesh"));
	const FString MakeName = CortexCOTest::AddNode(*this, *Handler, AssetPath, TEXT("CONodeSkeletalMeshObjectMake"));
	if (ComponentName.IsEmpty() || MakeName.IsEmpty())
	{
		return false;
	}
	// No ReferenceSkeletalMesh on the component; Mutable's real compiler logs the missing
	// reference mesh as an error when the Object Make node is generated.
	const TCHAR* ExpectedDiagnostic = TEXT("Missing reference Skeletal Mesh");
	if (!CortexCOTest::LinkByCategory(*this, *Handler, AssetPath, ComponentName, TEXT("component"), BaseName, TEXT("component"))
		|| !CortexCOTest::LinkByCategory(*this, *Handler, AssetPath, MakeName, TEXT("passThroughSkeletalMesh"), ComponentName, TEXT("passThroughSkeletalMesh")))
	{
		return false;
	}
#else
	// 5.9 dropped the missing-reference-mesh error. A Component conditional without a
	// Condition input is still a compiler error.
	// add_node refuses the generic conditional node, so build it here: its pin category must be set
	// before its pins are allocated.
	UEdGraph* Graph = CortexCO::GetSourceGraph(Object);
	UClass* ConditionalClass = FindObject<UClass>(nullptr, TEXT("/Script/CustomizableObjectEditor.CONodeConditional"));
	const FNameProperty* PinType = ConditionalClass == nullptr
		? nullptr : FindFProperty<FNameProperty>(ConditionalClass, TEXT("PinType"));
	if (!TestNotNull(TEXT("CO graph exists"), Graph) || !TestNotNull(TEXT("conditional PinType property exists"), PinType))
	{
		return false;
	}
	UEdGraphNode* Conditional = NewObject<UEdGraphNode>(Graph, ConditionalClass);
	PinType->SetPropertyValue_InContainer(Conditional, UEdGraphSchema_CustomizableObject::PC_Component);
	Conditional->CreateNewGuid();
	Graph->AddNode(Conditional, false, false);
	Conditional->AllocateDefaultPins();
	const TCHAR* ExpectedDiagnostic = TEXT("Required Conditional connection not found");
	if (!CortexCOTest::LinkByCategory(*this, *Handler, AssetPath, Conditional->GetName(), TEXT("component"), BaseName, TEXT("component")))
	{
		return false;
	}
#endif
	AddExpectedError(ExpectedDiagnostic, EAutomationExpectedErrorFlags::Contains, 1);
#if UE_VERSION_OLDER_THAN(5, 9, 0)
	AddExpectedError(TEXT("CO_RealError finished compiling with 0 warnings and 1 error"), EAutomationExpectedErrorFlags::Contains, 1);
#else
	// The runtime model reports the same unconnected condition a second time.
	AddExpectedError(TEXT("Required connection not found: Conditional Condition"), EAutomationExpectedErrorFlags::Contains, 1);
	AddExpectedError(TEXT("CO_RealError finished compiling with 0 warnings and 2 errors"), EAutomationExpectedErrorFlags::Contains, 1);
#endif

	const TSharedPtr<FJsonObject> CompileData = CortexCOTest::StartCompile(*this, *Handler, AssetPath);
	if (!TestNotNull(TEXT("compile starts"), CompileData.Get()))
	{
		return false;
	}
	const FString JobId = CompileData->GetStringField(TEXT("job_id"));
	CortexCOTest::AddJobWait(*this, Handler, JobId, 240.0,
		[this, Scope, Handler, ExpectedDiagnostic](const TSharedPtr<FJsonObject>& Summary)
		{
			FString Status;
			Summary->TryGetStringField(TEXT("status"), Status);
			TestEqual(TEXT("real compiler error ends failed"), Status, FString(TEXT("failed")));
			const TSharedPtr<FJsonObject>* Result = nullptr;
			if (TestTrue(TEXT("failed compile has result"),
				Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr))
			{
				TestEqual(TEXT("compile_result is errors"),
					(*Result)->GetStringField(TEXT("compile_result")), FString(TEXT("errors")));
				const FString Diagnostics = CortexCOCollectDiagnostics(*Result);
				TestTrue(*FString::Printf(TEXT("real diagnostics report the compiler error: %s"), *Diagnostics),
					Diagnostics.Contains(ExpectedDiagnostic));
			}
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOCompileDiagnosticsTest,
	"Cortex.CustomizableObject.Compile.HandleThenDiagnostics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOCompileDiagnosticsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_BadGraph");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_BadGraph"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	UEdGraph* Graph = CortexCO::GetSourceGraph(Object);
	UEdGraphNode* BaseNode = CortexCO::FindBaseObjectNode(Object);
	if (!TestNotNull(TEXT("base node exists"), BaseNode))
	{
		return false;
	}
	Graph->RemoveNode(BaseNode);
	Graph->NotifyGraphChanged();

	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	const TSharedPtr<FJsonObject> CompileData = CortexCOTest::StartCompile(*this, *Handler, AssetPath);
	if (!TestNotNull(TEXT("compile returns a handle"), CompileData.Get()))
	{
		return false;
	}
	FString JobId;
	CompileData->TryGetStringField(TEXT("job_id"), JobId);
	FString Status;
	CompileData->TryGetStringField(TEXT("status"), Status);
	TestTrue(TEXT("compile answers immediately with a non-terminal job"), Status == TEXT("queued") || Status == TEXT("running"));
	const TSharedPtr<FJsonObject> Immediate = CortexCOTest::GetJob(*this, *Handler, JobId);
	FString ImmediateStatus;
	if (Immediate.IsValid())
	{
		Immediate->TryGetStringField(TEXT("status"), ImmediateStatus);
		TestTrue(TEXT("get_job in the calling frame is not terminal"), ImmediateStatus == TEXT("queued") || ImmediateStatus == TEXT("running"));
	}

	CortexCOTest::AddJobWait(*this, Handler, JobId, 120.0,
		[this, Scope, Handler, JobId](const TSharedPtr<FJsonObject>& Summary)
		{
			FString TerminalStatus;
			Summary->TryGetStringField(TEXT("status"), TerminalStatus);
			TestEqual(TEXT("failed compile ends failed"), TerminalStatus, FString(TEXT("failed")));
			const TSharedPtr<FJsonObject>* Result = nullptr;
			if (TestTrue(TEXT("failed compile has result"),
				Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr))
			{
				TestEqual(TEXT("compile_result is errors"), (*Result)->GetStringField(TEXT("compile_result")), FString(TEXT("errors")));
				const FString Diagnostics = CortexCOCollectDiagnostics(*Result);
				TestTrue(TEXT("diagnostics include missing base node"),
					Diagnostics.Contains(TEXT("No base object node found")));
			}
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOCompileFixtureTest,
	"Cortex.CustomizableObject.Compile.FixtureSucceeds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOCompileFixtureTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_Character");
	if (!TestNotNull(TEXT("CO is created"), CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_Character"))))
	{
		return false;
	}
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	if (!CortexCOTest::BuildCharacterFixture(*this, *Handler, AssetPath))
	{
		return false;
	}

	// Unknown job id.
	TSharedPtr<FJsonObject> UnknownParams = CortexCOTest::MakeJson();
	UnknownParams->SetStringField(TEXT("job_id"), TEXT("00000000-0000-0000-0000-000000000000"));
	const FCortexCommandResult Unknown = CortexCOTest::Run(*Handler, TEXT("get_job"), UnknownParams);
	TestFalse(TEXT("unknown job is refused"), Unknown.bSuccess);
	TestEqual(TEXT("unknown job reports JOB_NOT_FOUND"), Unknown.ErrorCode, CortexErrorCodes::JobNotFound);

	const TSharedPtr<FJsonObject> CompileData = CortexCOTest::StartCompile(*this, *Handler, AssetPath);
	if (!TestNotNull(TEXT("compile returns a handle"), CompileData.Get()))
	{
		return false;
	}
	FString JobId;
	CompileData->TryGetStringField(TEXT("job_id"), JobId);

	TSharedPtr<FJsonObject> DuplicateParams = CortexCOTest::MakeJson();
	DuplicateParams->SetStringField(TEXT("asset_path"), AssetPath);
	const FCortexCommandResult Duplicate = CortexCOTest::Run(*Handler, TEXT("compile"), DuplicateParams);
	TestTrue(TEXT("second compile while active is accepted"), Duplicate.bSuccess);
	if (Duplicate.bSuccess)
	{
		TestEqual(TEXT("second compile reuses the active job"), Duplicate.Data->GetStringField(TEXT("job_id")), JobId);
		TestTrue(TEXT("second compile reports reused"), Duplicate.Data->GetBoolField(TEXT("reused")));
	}

	CortexCOTest::AddJobWait(*this, Handler, JobId, 240.0,
		[this, Scope, Handler, JobId](const TSharedPtr<FJsonObject>& Summary)
		{
			FString TerminalStatus;
			Summary->TryGetStringField(TEXT("status"), TerminalStatus);
			if (TerminalStatus != TEXT("succeeded"))
			{
				const TSharedPtr<FJsonObject>* Result = nullptr;
				FString Detail = CortexCOTest::Serialize(Summary);
				if (Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr)
				{
					Detail += TEXT(" diagnostics=") + CortexCOCollectDiagnostics(*Result);
				}
				TestEqual(*FString::Printf(TEXT("fixture compiles: %s"), *Detail), TerminalStatus, FString(TEXT("succeeded")));
				return;
			}
			const TSharedPtr<FJsonObject>* Result = nullptr;
			if (TestTrue(TEXT("successful compile has result"),
				Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr))
			{
				TestTrue(TEXT("compiled flag is true"), (*Result)->GetBoolField(TEXT("compiled")));
				TestTrue(TEXT("compile_result is success or warnings"),
					(*Result)->GetStringField(TEXT("compile_result")) == TEXT("success")
					|| (*Result)->GetStringField(TEXT("compile_result")) == TEXT("warnings"));
			}
		});
	return true;
}
