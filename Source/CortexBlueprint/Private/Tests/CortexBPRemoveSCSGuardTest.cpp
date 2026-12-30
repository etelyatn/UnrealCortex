#include "Misc/AutomationTest.h"
#include "Operations/CortexBPCleanupOps.h"
#include "CortexEditorUtils.h"
#include "CortexBPTestLiftActor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/GarbageCollection.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"
#include "CortexTestRetire.h"

namespace
{
	bool RemoveGuardIsPackageUnderRoot(const FString& PackageName, const FString& Root)
	{
		return PackageName == Root || PackageName.StartsWith(Root + TEXT("/"));
	}

	struct FScopedRemoveGuardWritableMountedRoot
	{
		FString Root;
		FString PhysicalDir;

		FScopedRemoveGuardWritableMountedRoot()
		{
			Root = FString::Printf(
				TEXT("/CortexRemoveGuard%s"),
				*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8));
			PhysicalDir = FPaths::ProjectSavedDir() / TEXT("CortexRemoveGuardBlueprintTests") / Root.RightChop(1);
			IFileManager::Get().MakeDirectory(*PhysicalDir, true);
			FPackageName::RegisterMountPoint(Root + TEXT("/"), PhysicalDir / TEXT(""));
			FCortexEditorUtils::AddTestWritableContentRoot(Root);
		}

		~FScopedRemoveGuardWritableMountedRoot()
		{
			for (TObjectIterator<UPackage> It; It; ++It)
			{
				UPackage* Package = *It;
				if (Package && RemoveGuardIsPackageUnderRoot(Package->GetName(), Root))
				{
					CortexTest::Retire(Package);
				}
			}
			CortexTest::CollectAllGarbage();
			FCortexEditorUtils::RemoveTestWritableContentRoot(Root);
			FPackageName::UnRegisterMountPoint(Root + TEXT("/"), PhysicalDir / TEXT(""));
			IFileManager::Get().DeleteDirectory(*PhysicalDir, false, true);
		}
	};

	const FString& RemoveGuardWritableRoot()
	{
		static FScopedRemoveGuardWritableMountedRoot MountedRoot;
		return MountedRoot.Root;
	}

	UBlueprint* RemoveGuardCreateLiftBP(const TCHAR* Name, UClass* ParentClass = nullptr)
	{
		return FKismetEditorUtilities::CreateBlueprint(
			ParentClass ? ParentClass : ACortexBPTestLiftActor::StaticClass(),
			CreatePackage(*FString::Printf(
				TEXT("%s/%s_%s"),
				*RemoveGuardWritableRoot(),
				Name,
				*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8))),
			FName(Name),
			BPTYPE_Normal,
			UBlueprint::StaticClass(),
			UBlueprintGeneratedClass::StaticClass());
	}

	USCS_Node* RemoveGuardAddSCSNode(UBlueprint* BP, UClass* ComponentClass, const TCHAR* VarName)
	{
		if (!BP || !BP->SimpleConstructionScript)
		{
			return nullptr;
		}

		USCS_Node* Node = BP->SimpleConstructionScript->CreateNode(ComponentClass, FName(VarName));
		BP->SimpleConstructionScript->AddNode(Node);
		FKismetEditorUtilities::CompileBlueprint(BP);
		return BP->SimpleConstructionScript->FindSCSNode(FName(VarName));
	}

	UCortexBPTestSubobjComponent* RemoveGuardGetTemplateComponent(UBlueprint* BP, USCS_Node* Node)
	{
		if (!BP || !Node)
		{
			return nullptr;
		}

		UBlueprintGeneratedClass* BPGC = Cast<UBlueprintGeneratedClass>(BP->GeneratedClass);
		if (!BPGC)
		{
			return nullptr;
		}

		return Cast<UCortexBPTestSubobjComponent>(Node->GetActualComponentTemplate(BPGC));
	}

	TSharedPtr<FJsonObject> RemoveGuardMakeRemoveParams(UBlueprint* BP, const FString& ComponentName)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), BP->GetPathName());
		Params->SetStringField(TEXT("component_name"), ComponentName);
		Params->SetBoolField(TEXT("compile"), false);
		return Params;
	}

	TArray<FString> RemoveGuardGetStringArrayField(const TSharedPtr<FJsonObject>& Obj, const FString& FieldName)
	{
		TArray<FString> Out;
		if (!Obj.IsValid())
		{
			return Out;
		}

		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Obj->TryGetArrayField(FieldName, Values) || Values == nullptr)
		{
			return Out;
		}

		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			if (Value.IsValid() && Value->Type == EJson::String)
			{
				Out.Add(Value->AsString());
			}
		}
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRemoveSCSGuardCleanTest,
	"Cortex.Blueprint.Cleanup.RemoveSCSGuard.Clean",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRemoveSCSGuardCleanTest::RunTest(const FString& Parameters)
{
	UBlueprint* BP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardClean"));
	TestNotNull(TEXT("BP created"), BP);
	if (!BP)
	{
		return false;
	}

	USCS_Node* Node = RemoveGuardAddSCSNode(BP, UCortexBPTestSubobjComponent::StaticClass(), TEXT("GuardComp"));
	TestNotNull(TEXT("SCS node created"), Node);
	if (!Node)
	{
		CortexTest::Retire(BP);
		return false;
	}

	const FCortexCommandResult Result = FCortexBPCleanupOps::RemoveSCSComponent(
		RemoveGuardMakeRemoveParams(BP, TEXT("GuardComp")));
	TestTrue(TEXT("Remove succeeds for clean node"), Result.bSuccess);
	if (Result.Data.IsValid())
	{
		const TSharedPtr<FJsonObject>* DiffObj = nullptr;
		TestTrue(TEXT("diff exists"), Result.Data->TryGetObjectField(TEXT("diff"), DiffObj));
		FString GuardResult;
		TestTrue(TEXT("guard_result exists"), Result.Data->TryGetStringField(TEXT("guard_result"), GuardResult));
		TestEqual(TEXT("guard_result is clean"), GuardResult, FString(TEXT("clean")));
		if (DiffObj && DiffObj->IsValid())
		{
			const TArray<FString> DirtyKeys = RemoveGuardGetStringArrayField(*DiffObj, TEXT("dirty_keys"));
			TestEqual(TEXT("clean diff has no dirty keys"), DirtyKeys.Num(), 0);
			FString DiffSummary;
			TestTrue(TEXT("diff_summary exists"), (*DiffObj)->TryGetStringField(TEXT("diff_summary"), DiffSummary));
		}
	}

	CortexTest::Retire(BP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRemoveSCSGuardTopLevelDirtyTest,
	"Cortex.Blueprint.Cleanup.RemoveSCSGuard.TopLevelDirty",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRemoveSCSGuardTopLevelDirtyTest::RunTest(const FString& Parameters)
{
	UBlueprint* BP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardTopDirty"));
	TestNotNull(TEXT("BP created"), BP);
	if (!BP)
	{
		return false;
	}

	USCS_Node* Node = RemoveGuardAddSCSNode(BP, UCortexBPTestSubobjComponent::StaticClass(), TEXT("GuardComp"));
	UCortexBPTestSubobjComponent* Template = RemoveGuardGetTemplateComponent(BP, Node);
	TestNotNull(TEXT("Template exists"), Template);
	if (!Node || !Template)
	{
		CortexTest::Retire(BP);
		return false;
	}

	Template->ComponentTags.Add(TEXT("DirtyTag"));

	const FCortexCommandResult Result = FCortexBPCleanupOps::RemoveSCSComponent(
		RemoveGuardMakeRemoveParams(BP, TEXT("GuardComp")));
	TestTrue(TEXT("Remove succeeds for top-level dirty"), Result.bSuccess);
	if (Result.Data.IsValid())
	{
		FString GuardResult;
		TestTrue(TEXT("guard_result exists"), Result.Data->TryGetStringField(TEXT("guard_result"), GuardResult));
		TestEqual(TEXT("guard_result is top_level_dirty"), GuardResult, FString(TEXT("top_level_dirty")));

		const TSharedPtr<FJsonObject>* DiffObj = nullptr;
		TestTrue(TEXT("diff exists"), Result.Data->TryGetObjectField(TEXT("diff"), DiffObj));
		if (DiffObj && DiffObj->IsValid())
		{
			const TArray<FString> DirtyKeys = RemoveGuardGetStringArrayField(*DiffObj, TEXT("dirty_keys"));
			TestTrue(TEXT("diff includes ComponentTags"), DirtyKeys.Contains(TEXT("ComponentTags")));
		}
	}

	CortexTest::Retire(BP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRemoveSCSGuardSubObjectRefusalTest,
	"Cortex.Blueprint.Cleanup.RemoveSCSGuard.SubObjectRefusal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRemoveSCSGuardSubObjectRefusalTest::RunTest(const FString& Parameters)
{
	UBlueprint* BP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardSubRefuse"));
	TestNotNull(TEXT("BP created"), BP);
	if (!BP)
	{
		return false;
	}

	USCS_Node* Node = RemoveGuardAddSCSNode(BP, UCortexBPTestSubobjComponent::StaticClass(), TEXT("GuardComp"));
	UCortexBPTestSubobjComponent* Template = RemoveGuardGetTemplateComponent(BP, Node);
	TestNotNull(TEXT("Template exists"), Template);
	TestNotNull(TEXT("Payload exists"), Template ? Template->Payload.Get() : nullptr);
	if (!Node || !Template || !Template->Payload)
	{
		CortexTest::Retire(BP);
		return false;
	}

	Template->Payload->Tracks.Add(11);

	const FCortexCommandResult Result = FCortexBPCleanupOps::RemoveSCSComponent(
		RemoveGuardMakeRemoveParams(BP, TEXT("GuardComp")));
	TestFalse(TEXT("Remove refuses sub-object dirty without ack"), Result.bSuccess);
	TestEqual(TEXT("Error code is PotentialDataLoss"), Result.ErrorCode, CortexErrorCodes::PotentialDataLoss);
	if (Result.ErrorDetails.IsValid())
	{
		const TArray<FString> RequiredAck = RemoveGuardGetStringArrayField(Result.ErrorDetails, TEXT("required_acknowledgment"));
		TestTrue(TEXT("required_acknowledgment includes Payload"), RequiredAck.Contains(TEXT("Payload")));
		TestTrue(TEXT("dirty_details present"), Result.ErrorDetails->HasField(TEXT("dirty_details")));
		TestTrue(TEXT("explanation present"), Result.ErrorDetails->HasField(TEXT("explanation")));
	}

	CortexTest::Retire(BP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRemoveSCSGuardAcknowledgedRetryTest,
	"Cortex.Blueprint.Cleanup.RemoveSCSGuard.AcknowledgedRetry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRemoveSCSGuardAcknowledgedRetryTest::RunTest(const FString& Parameters)
{
	UBlueprint* BP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardAckRetry"));
	TestNotNull(TEXT("BP created"), BP);
	if (!BP)
	{
		return false;
	}

	USCS_Node* Node = RemoveGuardAddSCSNode(BP, UCortexBPTestSubobjComponent::StaticClass(), TEXT("GuardComp"));
	UCortexBPTestSubobjComponent* Template = RemoveGuardGetTemplateComponent(BP, Node);
	TestNotNull(TEXT("Template exists"), Template);
	TestNotNull(TEXT("Payload exists"), Template ? Template->Payload.Get() : nullptr);
	if (!Node || !Template || !Template->Payload)
	{
		CortexTest::Retire(BP);
		return false;
	}

	Template->Payload->Tracks.Add(22);

	const FCortexCommandResult First = FCortexBPCleanupOps::RemoveSCSComponent(RemoveGuardMakeRemoveParams(BP, TEXT("GuardComp")));
	TestFalse(TEXT("First call refuses"), First.bSuccess);
	TestEqual(TEXT("First call error code"), First.ErrorCode, CortexErrorCodes::PotentialDataLoss);
	const TArray<FString> RequiredAck = RemoveGuardGetStringArrayField(First.ErrorDetails, TEXT("required_acknowledgment"));
	TestTrue(TEXT("required_acknowledgment not empty"), RequiredAck.Num() > 0);

	TSharedPtr<FJsonObject> RetryParams = RemoveGuardMakeRemoveParams(BP, TEXT("GuardComp"));
	TArray<TSharedPtr<FJsonValue>> AckArray;
	for (const FString& Key : RequiredAck)
	{
		AckArray.Add(MakeShared<FJsonValueString>(Key));
	}
	RetryParams->SetArrayField(TEXT("acknowledged_losses"), AckArray);

	const FCortexCommandResult Retry = FCortexBPCleanupOps::RemoveSCSComponent(RetryParams);
	TestTrue(TEXT("Retry succeeds with matching ack"), Retry.bSuccess);
	if (Retry.Data.IsValid())
	{
		FString GuardResult;
		FString OverrideUsed;
		TestTrue(TEXT("guard_result exists"), Retry.Data->TryGetStringField(TEXT("guard_result"), GuardResult));
		TestTrue(TEXT("override_used exists"), Retry.Data->TryGetStringField(TEXT("override_used"), OverrideUsed));
		TestEqual(TEXT("guard_result is acknowledged"), GuardResult, FString(TEXT("acknowledged")));
		TestEqual(TEXT("override_used is acknowledged_losses"), OverrideUsed, FString(TEXT("acknowledged_losses")));
	}

	CortexTest::Retire(BP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRemoveSCSGuardStaleAckTest,
	"Cortex.Blueprint.Cleanup.RemoveSCSGuard.StaleAck",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRemoveSCSGuardStaleAckTest::RunTest(const FString& Parameters)
{
	UBlueprint* BP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardStaleAck"));
	TestNotNull(TEXT("BP created"), BP);
	if (!BP)
	{
		return false;
	}

	USCS_Node* Node = RemoveGuardAddSCSNode(BP, UCortexBPTestSubobjComponent::StaticClass(), TEXT("GuardComp"));
	UCortexBPTestSubobjComponent* Template = RemoveGuardGetTemplateComponent(BP, Node);
	TestNotNull(TEXT("Template exists"), Template);
	TestNotNull(TEXT("Payload exists"), Template ? Template->Payload.Get() : nullptr);
	if (!Node || !Template || !Template->Payload)
	{
		CortexTest::Retire(BP);
		return false;
	}

	Template->Payload->Tracks.Add(31);

	TSharedPtr<FJsonObject> Params = RemoveGuardMakeRemoveParams(BP, TEXT("GuardComp"));
	Params->SetArrayField(TEXT("acknowledged_losses"), {MakeShared<FJsonValueString>(TEXT("WrongKey"))});

	const FCortexCommandResult Result = FCortexBPCleanupOps::RemoveSCSComponent(Params);
	TestFalse(TEXT("Stale ack should be refused"), Result.bSuccess);
	TestEqual(TEXT("Error code is PotentialDataLoss"), Result.ErrorCode, CortexErrorCodes::PotentialDataLoss);

	CortexTest::Retire(BP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRemoveSCSGuardForceOverrideTest,
	"Cortex.Blueprint.Cleanup.RemoveSCSGuard.ForceOverride",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRemoveSCSGuardForceOverrideTest::RunTest(const FString& Parameters)
{
	UBlueprint* BP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardForce"));
	TestNotNull(TEXT("BP created"), BP);
	if (!BP)
	{
		return false;
	}

	USCS_Node* Node = RemoveGuardAddSCSNode(BP, UCortexBPTestSubobjComponent::StaticClass(), TEXT("GuardComp"));
	UCortexBPTestSubobjComponent* Template = RemoveGuardGetTemplateComponent(BP, Node);
	TestNotNull(TEXT("Template exists"), Template);
	TestNotNull(TEXT("Payload exists"), Template ? Template->Payload.Get() : nullptr);
	if (!Node || !Template || !Template->Payload)
	{
		CortexTest::Retire(BP);
		return false;
	}

	Template->Payload->Tracks.Add(41);

	TSharedPtr<FJsonObject> Params = RemoveGuardMakeRemoveParams(BP, TEXT("GuardComp"));
	Params->SetBoolField(TEXT("force"), true);

	const FCortexCommandResult Result = FCortexBPCleanupOps::RemoveSCSComponent(Params);
	TestTrue(TEXT("Force override succeeds"), Result.bSuccess);
	if (Result.Data.IsValid())
	{
		FString GuardResult;
		FString OverrideUsed;
		TestTrue(TEXT("guard_result exists"), Result.Data->TryGetStringField(TEXT("guard_result"), GuardResult));
		TestTrue(TEXT("override_used exists"), Result.Data->TryGetStringField(TEXT("override_used"), OverrideUsed));
		TestEqual(TEXT("guard_result is force_override"), GuardResult, FString(TEXT("force_override")));
		TestEqual(TEXT("override_used is force"), OverrideUsed, FString(TEXT("force")));
		const TArray<FString> Warnings = RemoveGuardGetStringArrayField(Result.Data, TEXT("warnings"));
		TestTrue(TEXT("warnings echoed in data"), Warnings.Num() > 0);
	}
	TestTrue(TEXT("Warning emitted for force override"), Result.Warnings.Num() > 0);

	CortexTest::Retire(BP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRemoveSCSGuardDefaultSceneRootTest,
	"Cortex.Blueprint.Cleanup.RemoveSCSGuard.DefaultSceneRoot",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRemoveSCSGuardDefaultSceneRootTest::RunTest(const FString& Parameters)
{
	UBlueprint* BP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardDefaultRoot"), AActor::StaticClass());
	TestNotNull(TEXT("BP created"), BP);
	TestNotNull(TEXT("SCS exists"), BP ? BP->SimpleConstructionScript.Get() : nullptr);
	if (!BP || !BP->SimpleConstructionScript)
	{
		return false;
	}

	USCS_Node* RootNode = BP->SimpleConstructionScript->GetDefaultSceneRootNode();
	TestNotNull(TEXT("Default scene root exists"), RootNode);
	if (!RootNode)
	{
		CortexTest::Retire(BP);
		return false;
	}

	const FCortexCommandResult Result = FCortexBPCleanupOps::RemoveSCSComponent(
		RemoveGuardMakeRemoveParams(BP, RootNode->GetVariableName().ToString()));
	TestFalse(TEXT("DefaultSceneRoot removal refused"), Result.bSuccess);
	TestEqual(TEXT("Error code is InvalidField"), Result.ErrorCode, CortexErrorCodes::InvalidField);

	CortexTest::Retire(BP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRemoveSCSGuardInheritedNodeTest,
	"Cortex.Blueprint.Cleanup.RemoveSCSGuard.InheritedNodeRefusal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRemoveSCSGuardInheritedNodeTest::RunTest(const FString& Parameters)
{
	UBlueprint* ParentBP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardParent"), AActor::StaticClass());
	TestNotNull(TEXT("Parent BP created"), ParentBP);
	if (!ParentBP)
	{
		return false;
	}

	USCS_Node* ParentNode = RemoveGuardAddSCSNode(ParentBP, USceneComponent::StaticClass(), TEXT("InheritedComp"));
	TestNotNull(TEXT("Parent node created"), ParentNode);
	if (!ParentNode)
	{
		CortexTest::Retire(ParentBP);
		return false;
	}

	UBlueprintGeneratedClass* ParentClass = Cast<UBlueprintGeneratedClass>(ParentBP->GeneratedClass);
	TestNotNull(TEXT("Parent class generated"), ParentClass);
	if (!ParentClass)
	{
		CortexTest::Retire(ParentBP);
		return false;
	}

	UBlueprint* ChildBP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardChild"), ParentClass);
	TestNotNull(TEXT("Child BP created"), ChildBP);
	if (!ChildBP)
	{
		CortexTest::Retire(ParentBP);
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(ChildBP);

	const FCortexCommandResult Result = FCortexBPCleanupOps::RemoveSCSComponent(
		RemoveGuardMakeRemoveParams(ChildBP, TEXT("InheritedComp")));
	TestFalse(TEXT("Inherited node removal refused"), Result.bSuccess);
	TestEqual(TEXT("Error code is InvalidField"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	TestTrue(TEXT("Error message references parent class"), Result.ErrorMessage.Contains(ParentClass->GetName()));

	CortexTest::Retire(ChildBP);
	CortexTest::Retire(ParentBP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRemoveSCSGuardTOCTOUTest,
	"Cortex.Blueprint.Cleanup.RemoveSCSGuard.TOCTOURecheck",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRemoveSCSGuardTOCTOUTest::RunTest(const FString& Parameters)
{
#if WITH_DEV_AUTOMATION_TESTS
	UBlueprint* BP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardTOCTOU"));
	TestNotNull(TEXT("BP created"), BP);
	if (!BP)
	{
		return false;
	}

	USCS_Node* Node = RemoveGuardAddSCSNode(BP, UCortexBPTestSubobjComponent::StaticClass(), TEXT("GuardComp"));
	TestNotNull(TEXT("Node created"), Node);
	if (!Node)
	{
		CortexTest::Retire(BP);
		return false;
	}

	FCortexBPCleanupOps::SetRemoveSCSComponentMidflightTestHook(
		[](USCS_Node* HookNode, UBlueprint* HookBP)
		{
			if (!HookNode || !HookBP || !HookBP->GeneratedClass)
			{
				return;
			}
			UBlueprintGeneratedClass* BPGC = Cast<UBlueprintGeneratedClass>(HookBP->GeneratedClass);
			if (!BPGC)
			{
				return;
			}
			UCortexBPTestSubobjComponent* Template =
				Cast<UCortexBPTestSubobjComponent>(HookNode->GetActualComponentTemplate(BPGC));
			if (Template && Template->Payload)
			{
				Template->Payload->Tracks.Add(999);
			}
		});

	const FCortexCommandResult Result = FCortexBPCleanupOps::RemoveSCSComponent(
		RemoveGuardMakeRemoveParams(BP, TEXT("GuardComp")));
	FCortexBPCleanupOps::SetRemoveSCSComponentMidflightTestHook(nullptr);

	TestFalse(TEXT("TOCTOU recheck refused changed dirty state"), Result.bSuccess);
	TestEqual(TEXT("Error code is PotentialDataLoss"), Result.ErrorCode, CortexErrorCodes::PotentialDataLoss);
	TestNotNull(TEXT("Node still exists after aborted transaction"),
		BP->SimpleConstructionScript->FindSCSNode(FName(TEXT("GuardComp"))));

	CortexTest::Retire(BP);
	return true;
#else
	AddInfo(TEXT("WITH_DEV_AUTOMATION_TESTS disabled; skipping TOCTOU hook test."));
	return true;
#endif
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRemoveSCSGuardTOCTOUForceOverrideTest,
	"Cortex.Blueprint.Cleanup.RemoveSCSGuard.TOCTOUForceOverride",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRemoveSCSGuardTOCTOUForceOverrideTest::RunTest(const FString& Parameters)
{
#if WITH_DEV_AUTOMATION_TESTS
	UBlueprint* BP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardTOCTOUForce"));
	TestNotNull(TEXT("BP created"), BP);
	if (!BP)
	{
		return false;
	}

	USCS_Node* Node = RemoveGuardAddSCSNode(BP, UCortexBPTestSubobjComponent::StaticClass(), TEXT("GuardComp"));
	TestNotNull(TEXT("Node created"), Node);
	if (!Node)
	{
		CortexTest::Retire(BP);
		return false;
	}

	TSharedPtr<FJsonObject> Params = RemoveGuardMakeRemoveParams(BP, TEXT("GuardComp"));
	Params->SetBoolField(TEXT("force"), true);

	FCortexBPCleanupOps::SetRemoveSCSComponentMidflightTestHook(
		[](USCS_Node* HookNode, UBlueprint* HookBP)
		{
			if (!HookNode || !HookBP || !HookBP->GeneratedClass)
			{
				return;
			}
			UBlueprintGeneratedClass* BPGC = Cast<UBlueprintGeneratedClass>(HookBP->GeneratedClass);
			if (!BPGC)
			{
				return;
			}
			UCortexBPTestSubobjComponent* Template =
				Cast<UCortexBPTestSubobjComponent>(HookNode->GetActualComponentTemplate(BPGC));
			if (Template && Template->Payload)
			{
				Template->Payload->Tracks.Add(1001);
			}
		});

	const FCortexCommandResult Result = FCortexBPCleanupOps::RemoveSCSComponent(Params);
	FCortexBPCleanupOps::SetRemoveSCSComponentMidflightTestHook(nullptr);

	TestTrue(TEXT("Force override survives TOCTOU recheck"), Result.bSuccess);
	TestNull(TEXT("Node removed after force override"), BP->SimpleConstructionScript->FindSCSNode(FName(TEXT("GuardComp"))));

	CortexTest::Retire(BP);
	return true;
#else
	AddInfo(TEXT("WITH_DEV_AUTOMATION_TESTS disabled; skipping TOCTOU force hook test."));
	return true;
#endif
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRemoveSCSGuardCompileFailureRollbackTest,
	"Cortex.Blueprint.Cleanup.RemoveSCSGuard.CompileFailureRollback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRemoveSCSGuardCompileFailureRollbackTest::RunTest(const FString& Parameters)
{
#if WITH_DEV_AUTOMATION_TESTS
	UBlueprint* BP = RemoveGuardCreateLiftBP(TEXT("BP_RemoveGuardCompileFailure"));
	TestNotNull(TEXT("BP created"), BP);
	if (!BP)
	{
		return false;
	}

	TestNotNull(TEXT("GuardComp added"),
		RemoveGuardAddSCSNode(BP, UCortexBPTestSubobjComponent::StaticClass(), TEXT("GuardComp")));

	TSharedPtr<FJsonObject> Params = RemoveGuardMakeRemoveParams(BP, TEXT("GuardComp"));
	Params->SetBoolField(TEXT("compile"), true);

	FCortexBPCleanupOps::SetRemoveSCSComponentPostCompileTestHook(
		[](UBlueprint* HookBP)
		{
			if (HookBP)
			{
				HookBP->Status = BS_Error;
			}
		});

	const FCortexCommandResult Result = FCortexBPCleanupOps::RemoveSCSComponent(Params);
	FCortexBPCleanupOps::SetRemoveSCSComponentPostCompileTestHook(nullptr);

	TestFalse(TEXT("Compile failure returns an error"), Result.bSuccess);
	TestEqual(TEXT("Error code is CompileFailed"), Result.ErrorCode, CortexErrorCodes::CompileFailed);
	TestNotNull(TEXT("Node restored after compile failure"),
		BP->SimpleConstructionScript->FindSCSNode(FName(TEXT("GuardComp"))));

	CortexTest::Retire(BP);
	return true;
#else
	AddInfo(TEXT("WITH_DEV_AUTOMATION_TESTS disabled; skipping compile failure rollback test."));
	return true;
#endif
}
