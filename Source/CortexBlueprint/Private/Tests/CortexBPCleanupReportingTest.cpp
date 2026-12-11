#include "Misc/AutomationTest.h"

#include "CortexBPAdoptMemberTestSupport.h"
#include "CortexBPEmbeddedTestTypes.h"
#include "CortexBPRenameMemberTestSupport.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Operations/CortexBPCleanupOps.h"
#include "Operations/CortexBPRenameMemberOps.h"

/** Issue 282: cleanup_migration names every blocker, removes functions with the variables they reference, and reports remove vs adopt per variable. */
namespace
{
	TSharedPtr<FJsonObject> ReportParams(const UBlueprint* Blueprint)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Params->SetBoolField(TEXT("save"), false);
		return Params;
	}

	/** The object in Field's array whose `Key` string equals Value; null when absent. */
	TSharedPtr<FJsonObject> FindEntry(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, const TCHAR* Key, const FString& Value)
	{
		const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
		if (Object.IsValid() && Object->TryGetArrayField(Field, Array) && Array != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Entry : *Array)
			{
				const TSharedPtr<FJsonObject>* Item = nullptr;
				FString Actual;
				if (Entry->TryGetObject(Item) && Item != nullptr && (*Item)->TryGetStringField(Key, Actual) && Actual == Value)
				{
					return *Item;
				}
			}
		}
		return nullptr;
	}

	int32 CountEntries(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
		return Object.IsValid() && Object->TryGetArrayField(Field, Array) && Array != nullptr ? Array->Num() : 0;
	}

	UBlueprint* MakeActorBlueprint(const TCHAR* Name)
	{
		return CortexAdoptTest::MakeBlueprint(Name, AActor::StaticClass());
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPCleanupDryRunBlockersTest,
	"Cortex.Blueprint.Cleanup.Reporting.DryRunBlockers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPCleanupDryRunBlockersTest::RunTest(const FString& Parameters)
{
	using namespace CortexReparentTest;
	using CortexRenameTest::RetireBlueprint;

	const FString Target = ACortexBPAdoptParent::StaticClass()->GetPathName();

	UBlueprint* Blueprint = MakeActorBlueprint(TEXT("CleanupReportBlockers"));
	if (!TestNotNull(TEXT("Blueprint"), Blueprint))
	{
		return false;
	}
	AddVariable(Blueprint, TEXT("bPowerOn"), BoolPin(), TEXT("true"));
	AddVariable(Blueprint, TEXT("CounterToRemove"), DoublePin(), TEXT("1"));
	UK2Node_VariableGet* Get = AddVariableGet(Blueprint, TEXT("CounterToRemove"));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	if (!TestNotNull(TEXT("Get node"), Get))
	{
		RetireBlueprint(Blueprint);
		return false;
	}

	// Two independent gates fail: a referenced removal and an unacknowledged adoption.
	TSharedPtr<FJsonObject> Params = ReportParams(Blueprint);
	Params->SetStringField(TEXT("new_parent_class"), Target);
	Params->SetBoolField(TEXT("dry_run"), true);
	SetStrings(Params, TEXT("remove_variables"), {TEXT("CounterToRemove")});
	const FCortexCommandResult Blocked = FCortexBPCleanupOps::CleanupMigration(Params);
	if (TestTrue(TEXT("Blocked dry run reports a plan"), Blocked.bSuccess && Blocked.Data.IsValid()))
	{
		TestFalse(TEXT("Cannot apply"), Blocked.Data->GetBoolField(TEXT("can_apply")));
		TestEqual(TEXT("Every blocker is named"), CountEntries(Blocked.Data, TEXT("blockers")), 2);
		const TSharedPtr<FJsonObject> Referenced = FindEntry(Blocked.Data, TEXT("blockers"), TEXT("kind"), TEXT("referenced_variable"));
		if (TestTrue(TEXT("Referenced removal is a blocker"), Referenced.IsValid()))
		{
			TestEqual(TEXT("Names the variable"), Referenced->GetStringField(TEXT("subject")), FString(TEXT("CounterToRemove")));
			TestEqual(TEXT("Carries the apply error code"), Referenced->GetStringField(TEXT("error_code")), CortexErrorCodes::MemberReferenced);
			TestFalse(TEXT("Explains the fix"), Referenced->GetStringField(TEXT("message")).IsEmpty());
		}
		const TSharedPtr<FJsonObject> Missing = FindEntry(Blocked.Data, TEXT("blockers"), TEXT("kind"), TEXT("acknowledgment_missing"));
		if (TestTrue(TEXT("Unacknowledged adoption is a blocker"), Missing.IsValid()))
		{
			TestEqual(TEXT("Names the key"), Missing->GetStringField(TEXT("subject")), FString(TEXT("variable:bPowerOn")));
			TestEqual(TEXT("Carries the apply error code"), Missing->GetStringField(TEXT("error_code")), CortexErrorCodes::PotentialDataLoss);
		}
	}

	// A call that satisfies both gates reports no blocker and can apply.
	Params->SetBoolField(TEXT("remove_referencing_nodes"), true);
	SetStrings(Params, TEXT("acknowledged_collisions"), {TEXT("variable:bPowerOn")});
	const FCortexCommandResult Clear = FCortexBPCleanupOps::CleanupMigration(Params);
	if (TestTrue(TEXT("Clear dry run reports a plan"), Clear.bSuccess && Clear.Data.IsValid()))
	{
		TestTrue(TEXT("Can apply"), Clear.Data->GetBoolField(TEXT("can_apply")));
		TestEqual(TEXT("No blocker remains"), CountEntries(Clear.Data, TEXT("blockers")), 0);
	}

	// A stray acknowledgment is a blocker too, and the apply refusal carries the same list.
	SetStrings(Params, TEXT("acknowledged_collisions"), {TEXT("variable:bPowerOn"), TEXT("variable:NotInThePlan")});
	Params->SetBoolField(TEXT("dry_run"), false);
	const FCortexCommandResult Refused = FCortexBPCleanupOps::CleanupMigration(Params);
	TestFalse(TEXT("A stray acknowledgment refuses the apply"), Refused.bSuccess);
	TestEqual(TEXT("Acknowledgment refusal code"), Refused.ErrorCode, CortexErrorCodes::PotentialDataLoss);
	if (TestTrue(TEXT("Refusal details"), Refused.ErrorDetails.IsValid()))
	{
		const TSharedPtr<FJsonObject> Unexpected = FindEntry(Refused.ErrorDetails, TEXT("blockers"), TEXT("kind"), TEXT("acknowledgment_unexpected"));
		if (TestTrue(TEXT("Refusal names the stray key"), Unexpected.IsValid()))
		{
			TestEqual(TEXT("Stray key"), Unexpected->GetStringField(TEXT("subject")), FString(TEXT("variable:NotInThePlan")));
		}
		// A refusal reports the per-variable outcomes too, not only a successful call or a dry run.
		const TSharedPtr<FJsonObject> Planned = FindEntry(Refused.ErrorDetails, TEXT("variables"), TEXT("name"), TEXT("CounterToRemove"));
		if (TestTrue(TEXT("Refusal lists the requested variable"), Planned.IsValid()))
		{
			TestEqual(TEXT("Planned outcome"), Planned->GetStringField(TEXT("outcome")), FString(TEXT("removed")));
		}
	}
	TestTrue(TEXT("Refusal keeps the variable"), HasVariable(Blueprint, TEXT("CounterToRemove")));

	RetireBlueprint(Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPCleanupRenamedUncompiledTest,
	"Cortex.Blueprint.Cleanup.Reporting.RenamedUncompiled",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPCleanupRenamedUncompiledTest::RunTest(const FString& Parameters)
{
	using namespace CortexReparentTest;
	using CortexRenameTest::RetireBlueprint;
	using CortexRenameTest::RenameParams;

	const FString Target = ACortexBPAdoptParent::StaticClass()->GetPathName();

	UBlueprint* Blueprint = MakeActorBlueprint(TEXT("CleanupReportRenamed"));
	if (!TestNotNull(TEXT("Blueprint"), Blueprint))
	{
		return false;
	}
	AddVariable(Blueprint, TEXT("OldPowerFlag"), BoolPin(), TEXT("true"));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	// Rename without a compile, so the compiled class still carries only the old name.
	TSharedPtr<FJsonObject> Rename = RenameParams(Blueprint, TEXT("variable"), TEXT("OldPowerFlag"), TEXT("bPowerOn"));
	Rename->SetBoolField(TEXT("compile"), false);
	const FCortexCommandResult Renamed = FCortexBPRenameMemberOps::Execute(Rename);
	if (!TestTrue(TEXT("Rename without compile succeeds"), Renamed.bSuccess))
	{
		RetireBlueprint(Blueprint);
		return false;
	}
	TestTrue(TEXT("The Blueprint declares the new name"), HasVariable(Blueprint, TEXT("bPowerOn")));

	TSharedPtr<FJsonObject> Params = ReportParams(Blueprint);
	Params->SetStringField(TEXT("new_parent_class"), Target);
	Params->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Uncompiled = FCortexBPCleanupOps::CleanupMigration(Params);
	if (TestTrue(TEXT("Uncompiled dry run reports a plan"), Uncompiled.bSuccess && Uncompiled.Data.IsValid()))
	{
		TestFalse(TEXT("Cannot apply before a compile"), Uncompiled.Data->GetBoolField(TEXT("can_apply")));
		const TSharedPtr<FJsonObject> Needed = FindEntry(Uncompiled.Data, TEXT("blockers"), TEXT("kind"), TEXT("compile_required"));
		if (TestTrue(TEXT("The response says a compile is required"), Needed.IsValid()))
		{
			TestEqual(TEXT("Names the renamed variable"), Needed->GetStringField(TEXT("subject")), FString(TEXT("variable:bPowerOn")));
			TestTrue(TEXT("Tells the caller to compile"), Needed->GetStringField(TEXT("message")).Contains(TEXT("compile")));
		}
	}

	// After the compile the plan sees the new name: the only remaining gate is the adoption acknowledgment.
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	const FCortexCommandResult Compiled = FCortexBPCleanupOps::CleanupMigration(Params);
	if (TestTrue(TEXT("Compiled dry run reports a plan"), Compiled.bSuccess && Compiled.Data.IsValid()))
	{
		TestNull(TEXT("No compile is required any more"),
			FindEntry(Compiled.Data, TEXT("blockers"), TEXT("kind"), TEXT("compile_required")).Get());
		TestTrue(TEXT("The acknowledgment is the remaining blocker"),
			FindEntry(Compiled.Data, TEXT("blockers"), TEXT("kind"), TEXT("acknowledgment_missing")).IsValid());
	}

	RetireBlueprint(Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPCleanupFunctionAndVariablesTest,
	"Cortex.Blueprint.Cleanup.Reporting.FunctionAndVariables",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPCleanupFunctionAndVariablesTest::RunTest(const FString& Parameters)
{
	using namespace CortexReparentTest;
	using CortexAdoptMemberTest::HasNodeGuid;
	using CortexRenameTest::AddFunctionGraph;
	using CortexRenameTest::AddGet;
	using CortexRenameTest::RetireBlueprint;

	// --- A variable only the removed function reads goes with it in one call ---
	{
		UBlueprint* Blueprint = MakeActorBlueprint(TEXT("CleanupReportFunctionOnly"));
		if (!TestNotNull(TEXT("Function-only Blueprint"), Blueprint))
		{
			return false;
		}
		AddVariable(Blueprint, TEXT("OnlyInFunction"), DoublePin(), TEXT("2"));
		UEdGraph* Function = AddFunctionGraph(Blueprint, TEXT("ReadsOnlyInFunction"));
		UK2Node_VariableGet* Get = Function != nullptr ? AddGet(Function, TEXT("OnlyInFunction")) : nullptr;
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		if (!TestNotNull(TEXT("Function get node"), Get))
		{
			RetireBlueprint(Blueprint);
			return false;
		}

		TSharedPtr<FJsonObject> Params = ReportParams(Blueprint);
		SetStrings(Params, TEXT("remove_functions"), {TEXT("ReadsOnlyInFunction")});
		SetStrings(Params, TEXT("remove_variables"), {TEXT("OnlyInFunction")});

		TSharedPtr<FJsonObject> DryParams = ReportParams(Blueprint);
		DryParams->SetBoolField(TEXT("dry_run"), true);
		SetStrings(DryParams, TEXT("remove_functions"), {TEXT("ReadsOnlyInFunction")});
		SetStrings(DryParams, TEXT("remove_variables"), {TEXT("OnlyInFunction")});
		const FCortexCommandResult Dry = FCortexBPCleanupOps::CleanupMigration(DryParams);
		if (TestTrue(TEXT("Dry run reports a plan"), Dry.bSuccess && Dry.Data.IsValid()))
		{
			TestTrue(TEXT("References inside the removed function do not block"), Dry.Data->GetBoolField(TEXT("can_apply")));
			TestEqual(TEXT("No blocker"), CountEntries(Dry.Data, TEXT("blockers")), 0);
			const TSharedPtr<FJsonObject> Node = FindEntry(Dry.Data, TEXT("referencing_nodes"), TEXT("variable"), TEXT("OnlyInFunction"));
			if (TestTrue(TEXT("The reference is still reported"), Node.IsValid()))
			{
				TestEqual(TEXT("It goes with the function"), Node->GetStringField(TEXT("resolution")), FString(TEXT("removed_with_function")));
			}
		}

		const FCortexCommandResult Result = FCortexBPCleanupOps::CleanupMigration(Params);
		TestTrue(TEXT("One call removes the function and its variable"), Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			TestEqual(TEXT("Function reported"), ReadStrings(Result.Data, TEXT("removed_functions")), TArray<FString>{TEXT("ReadsOnlyInFunction")});
			TestEqual(TEXT("Variable reported"), ReadStrings(Result.Data, TEXT("removed_variables")), TArray<FString>{TEXT("OnlyInFunction")});
			TestEqual(TEXT("No separate node removal"), CountEntries(Result.Data, TEXT("removed_nodes")), 0);
		}
		TestFalse(TEXT("Variable removed"), HasVariable(Blueprint, TEXT("OnlyInFunction")));
		TestFalse(TEXT("Function removed"), Blueprint->FunctionGraphs.ContainsByPredicate(
			[](const UEdGraph* Graph) { return Graph != nullptr && Graph->GetName() == TEXT("ReadsOnlyInFunction"); }));
		TestTrue(TEXT("Blueprint compiles clean"), Blueprint->Status == BS_UpToDate);
		RetireBlueprint(Blueprint);
	}

	// --- A reference outside the removed function still blocks, and only it is counted ---
	{
		UBlueprint* Blueprint = MakeActorBlueprint(TEXT("CleanupReportFunctionShared"));
		if (!TestNotNull(TEXT("Shared Blueprint"), Blueprint))
		{
			return false;
		}
		AddVariable(Blueprint, TEXT("SharedVariable"), DoublePin(), TEXT("3"));
		UEdGraph* Function = AddFunctionGraph(Blueprint, TEXT("ReadsSharedVariable"));
		UK2Node_VariableGet* InFunction = Function != nullptr ? AddGet(Function, TEXT("SharedVariable")) : nullptr;
		UK2Node_VariableGet* InEvents = AddVariableGet(Blueprint, TEXT("SharedVariable"));
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		if (!TestNotNull(TEXT("Function get node"), InFunction) || !TestNotNull(TEXT("Event graph get node"), InEvents))
		{
			RetireBlueprint(Blueprint);
			return false;
		}

		TSharedPtr<FJsonObject> Params = ReportParams(Blueprint);
		SetStrings(Params, TEXT("remove_functions"), {TEXT("ReadsSharedVariable")});
		SetStrings(Params, TEXT("remove_variables"), {TEXT("SharedVariable")});
		const FCortexCommandResult Refused = FCortexBPCleanupOps::CleanupMigration(Params);
		TestFalse(TEXT("The outside reference blocks"), Refused.bSuccess);
		TestEqual(TEXT("Reference refusal code"), Refused.ErrorCode, CortexErrorCodes::MemberReferenced);
		if (TestTrue(TEXT("Refusal details"), Refused.ErrorDetails.IsValid()))
		{
			TestEqual(TEXT("Only the outside node is counted"),
				ReadStrings(Refused.ErrorDetails, TEXT("referencing")), TArray<FString>{TEXT("SharedVariable (1 node(s))")});
		}
		TestTrue(TEXT("Refusal keeps the function"), Blueprint->FunctionGraphs.ContainsByPredicate(
			[](const UEdGraph* Graph) { return Graph != nullptr && Graph->GetName() == TEXT("ReadsSharedVariable"); }));
		TestTrue(TEXT("Refusal keeps the variable"), HasVariable(Blueprint, TEXT("SharedVariable")));

		Params->SetBoolField(TEXT("remove_referencing_nodes"), true);
		const FCortexCommandResult Result = FCortexBPCleanupOps::CleanupMigration(Params);
		TestTrue(TEXT("The opt-in completes the removal"), Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			TestEqual(TEXT("Only the outside node is removed explicitly"), CountEntries(Result.Data, TEXT("removed_nodes")), 1);
		}
		TestFalse(TEXT("Outside node removed"), HasNodeGuid(Blueprint, InEvents->NodeGuid));
		TestFalse(TEXT("Variable removed"), HasVariable(Blueprint, TEXT("SharedVariable")));
		TestFalse(TEXT("Function removed"), Blueprint->FunctionGraphs.ContainsByPredicate(
			[](const UEdGraph* Graph) { return Graph != nullptr && Graph->GetName() == TEXT("ReadsSharedVariable"); }));
		RetireBlueprint(Blueprint);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPCleanupVariableOutcomesTest,
	"Cortex.Blueprint.Cleanup.Reporting.VariableOutcomes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPCleanupVariableOutcomesTest::RunTest(const FString& Parameters)
{
	using namespace CortexReparentTest;
	using CortexRenameTest::RetireBlueprint;

	const FString Target = ACortexBPAdoptParent::StaticClass()->GetPathName();

	UBlueprint* Blueprint = MakeActorBlueprint(TEXT("CleanupReportOutcomes"));
	if (!TestNotNull(TEXT("Blueprint"), Blueprint))
	{
		return false;
	}
	AddVariable(Blueprint, TEXT("bPowerOn"), BoolPin(), TEXT("true"));
	AddVariable(Blueprint, TEXT("bIsOpen"), BoolPin(), TEXT("true"));
	AddVariable(Blueprint, TEXT("PlainVariable"), DoublePin(), TEXT("4"));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	// bPowerOn: requested, a native member replaces it. bIsOpen: not requested, replaced anyway. PlainVariable: removed.
	const auto MakeParams = [&Blueprint, &Target](const bool bDryRun)
	{
		TSharedPtr<FJsonObject> Params = ReportParams(Blueprint);
		Params->SetStringField(TEXT("new_parent_class"), Target);
		Params->SetBoolField(TEXT("dry_run"), bDryRun);
		SetStrings(Params, TEXT("remove_variables"), {TEXT("bPowerOn"), TEXT("PlainVariable"), TEXT("GhostVariable")});
		SetStrings(Params, TEXT("acknowledged_collisions"), {TEXT("variable:bIsOpen")});
		return Params;
	};

	const auto CheckOutcomes = [this](const TSharedPtr<FJsonObject>& Data, const TCHAR* Phase)
	{
		const FString Label(Phase);
		const TSharedPtr<FJsonObject> Adopted = FindEntry(Data, TEXT("variables"), TEXT("name"), TEXT("bPowerOn"));
		if (TestTrue(*(Label + TEXT(": requested adoption listed")), Adopted.IsValid()))
		{
			TestEqual(*(Label + TEXT(": adopted, not removed")), Adopted->GetStringField(TEXT("outcome")), FString(TEXT("adopted_by_engine")));
			TestTrue(*(Label + TEXT(": was requested")), Adopted->GetBoolField(TEXT("requested")));
			TestTrue(*(Label + TEXT(": names the native member")), Adopted->GetStringField(TEXT("native_member")).Contains(TEXT("bPowerOn")));
		}
		const TSharedPtr<FJsonObject> Implicit = FindEntry(Data, TEXT("variables"), TEXT("name"), TEXT("bIsOpen"));
		if (TestTrue(*(Label + TEXT(": unrequested adoption listed")), Implicit.IsValid()))
		{
			TestEqual(*(Label + TEXT(": adopted")), Implicit->GetStringField(TEXT("outcome")), FString(TEXT("adopted_by_engine")));
			TestFalse(*(Label + TEXT(": was not requested")), Implicit->GetBoolField(TEXT("requested")));
		}
		const TSharedPtr<FJsonObject> Plain = FindEntry(Data, TEXT("variables"), TEXT("name"), TEXT("PlainVariable"));
		if (TestTrue(*(Label + TEXT(": plain removal listed")), Plain.IsValid()))
		{
			TestEqual(*(Label + TEXT(": removed")), Plain->GetStringField(TEXT("outcome")), FString(TEXT("removed")));
			TestFalse(*(Label + TEXT(": no native member")), Plain->HasField(TEXT("native_member")));
		}
		const TSharedPtr<FJsonObject> Ghost = FindEntry(Data, TEXT("variables"), TEXT("name"), TEXT("GhostVariable"));
		if (TestTrue(*(Label + TEXT(": missing variable listed")), Ghost.IsValid()))
		{
			TestEqual(*(Label + TEXT(": not found")), Ghost->GetStringField(TEXT("outcome")), FString(TEXT("not_found")));
		}
	};

	const FCortexCommandResult Dry = FCortexBPCleanupOps::CleanupMigration(MakeParams(true));
	if (TestTrue(TEXT("Dry run reports a plan"), Dry.bSuccess && Dry.Data.IsValid()))
	{
		TestTrue(TEXT("Dry run can apply"), Dry.Data->GetBoolField(TEXT("can_apply")));
		CheckOutcomes(Dry.Data, TEXT("dry run"));
	}

	const FCortexCommandResult Result = FCortexBPCleanupOps::CleanupMigration(MakeParams(false));
	if (TestTrue(TEXT("Cleanup succeeds"), Result.bSuccess && Result.Data.IsValid()))
	{
		CheckOutcomes(Result.Data, TEXT("apply"));
		TestEqual(TEXT("Only the plain variable is reported removed"),
			ReadStrings(Result.Data, TEXT("removed_variables")), TArray<FString>{TEXT("PlainVariable")});
		TArray<FString> Adopted = ReadStrings(Result.Data, TEXT("adopted_by_engine"));
		Adopted.Sort();
		TestEqual(TEXT("Both native replacements are reported adopted"), Adopted, TArray<FString>{TEXT("bIsOpen"), TEXT("bPowerOn")});
	}
	TestFalse(TEXT("Plain variable removed"), HasVariable(Blueprint, TEXT("PlainVariable")));
	TestFalse(TEXT("Adopted variable no longer declared"), HasVariable(Blueprint, TEXT("bPowerOn")));

	RetireBlueprint(Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPCleanupAdoptedRemovalAckConsistencyTest,
	"Cortex.Blueprint.Cleanup.Reporting.AdoptedRemovalAckConsistency",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPCleanupAdoptedRemovalAckConsistencyTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReparentTest;
	using CortexRenameTest::RetireBlueprint;

	const FString Target = ACortexBPAdoptParent::StaticClass()->GetPathName();

	UBlueprint* Blueprint = MakeActorBlueprint(TEXT("CleanupAdoptedAckConsistency"));
	if (!TestNotNull(TEXT("Blueprint"), Blueprint))
	{
		return false;
	}
	AddVariable(Blueprint, TEXT("bPowerOn"), BoolPin(), TEXT("true"));
	AddVariable(Blueprint, TEXT("CounterToRemove"), DoublePin(), TEXT("1"));
	UK2Node_VariableGet* Get = AddVariableGet(Blueprint, TEXT("CounterToRemove"));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	if (!TestNotNull(TEXT("Get node"), Get))
	{
		RetireBlueprint(Blueprint);
		return false;
	}

	// Issue 306 item 1: when an adopted variable is listed in remove_variables, neither the top-level
	// required_acknowledgment nor reparent_plan.required_acknowledgment should still list it, and any
	// refusal details must match Outcome.RequiredAcknowledgment instead of clobbering it with Plan.
	TSharedPtr<FJsonObject> DryParams = ReportParams(Blueprint);
	DryParams->SetStringField(TEXT("new_parent_class"), Target);
	DryParams->SetBoolField(TEXT("dry_run"), true);
	SetStrings(DryParams, TEXT("remove_variables"), {TEXT("bPowerOn")});
	const FCortexCommandResult Dry = FCortexBPCleanupOps::CleanupMigration(DryParams);
	if (TestTrue(TEXT("Dry run succeeds"), Dry.bSuccess && Dry.Data.IsValid()))
	{
		TestTrue(TEXT("Dry run can apply without ack"), Dry.Data->GetBoolField(TEXT("can_apply")));
		TestEqual(TEXT("Top-level required_acknowledgment is empty"),
			ReadStrings(Dry.Data, TEXT("required_acknowledgment")), TArray<FString>());
		const TSharedPtr<FJsonObject>* ReparentPlanPtr = nullptr;
		if (TestTrue(TEXT("Dry run carries reparent_plan"),
			Dry.Data->TryGetObjectField(TEXT("reparent_plan"), ReparentPlanPtr) && ReparentPlanPtr != nullptr && ReparentPlanPtr->IsValid()))
		{
			TestEqual(TEXT("reparent_plan.required_acknowledgment also excludes listed variable"),
				ReadStrings(*ReparentPlanPtr, TEXT("required_acknowledgment")), TArray<FString>());
		}
	}

	// Passing the stale variable:<name> acknowledgment must refuse AND report required_acknowledgment: [].
	TSharedPtr<FJsonObject> AckParams = ReportParams(Blueprint);
	AckParams->SetStringField(TEXT("new_parent_class"), Target);
	SetStrings(AckParams, TEXT("remove_variables"), {TEXT("bPowerOn")});
	SetStrings(AckParams, TEXT("acknowledged_collisions"), {TEXT("variable:bPowerOn")});
	const FCortexCommandResult UnexpectedAck = FCortexBPCleanupOps::CleanupMigration(AckParams);
	TestFalse(TEXT("Unexpected ack refuses"), UnexpectedAck.bSuccess);
	TestEqual(TEXT("Unexpected ack error code"), UnexpectedAck.ErrorCode, CortexErrorCodes::PotentialDataLoss);
	if (TestTrue(TEXT("Unexpected ack error details"), UnexpectedAck.ErrorDetails.IsValid()))
	{
		TestTrue(TEXT("Blocker names acknowledgment_unexpected"),
			FindEntry(UnexpectedAck.ErrorDetails, TEXT("blockers"), TEXT("kind"), TEXT("acknowledgment_unexpected")).IsValid());
		TestEqual(TEXT("Refusal details required_acknowledgment must not contradict blocker"),
			ReadStrings(UnexpectedAck.ErrorDetails, TEXT("required_acknowledgment")), TArray<FString>());
	}

	// Another refusal path (referenced variable) must also keep Outcome.RequiredAcknowledgment (empty).
	TSharedPtr<FJsonObject> RefParams = ReportParams(Blueprint);
	RefParams->SetStringField(TEXT("new_parent_class"), Target);
	SetStrings(RefParams, TEXT("remove_variables"), {TEXT("bPowerOn"), TEXT("CounterToRemove")});
	const FCortexCommandResult Referenced = FCortexBPCleanupOps::CleanupMigration(RefParams);
	TestFalse(TEXT("Referenced variable refuses"), Referenced.bSuccess);
	TestEqual(TEXT("Referenced error code"), Referenced.ErrorCode, CortexErrorCodes::MemberReferenced);
	if (TestTrue(TEXT("Referenced error details"), Referenced.ErrorDetails.IsValid()))
	{
		TestEqual(TEXT("Referenced refusal details required_acknowledgment excludes bPowerOn"),
			ReadStrings(Referenced.ErrorDetails, TEXT("required_acknowledgment")), TArray<FString>());
	}

	// Applying without acknowledged_collisions succeeds and adopts bPowerOn.
	TSharedPtr<FJsonObject> ApplyParams = ReportParams(Blueprint);
	ApplyParams->SetStringField(TEXT("new_parent_class"), Target);
	SetStrings(ApplyParams, TEXT("remove_variables"), {TEXT("bPowerOn")});
	const FCortexCommandResult Applied = FCortexBPCleanupOps::CleanupMigration(ApplyParams);
	TestTrue(TEXT("Apply without redundant ack succeeds"), Applied.bSuccess);
	TestFalse(TEXT("Adopted variable no longer declared"), HasVariable(Blueprint, TEXT("bPowerOn")));

	RetireBlueprint(Blueprint);

	// Issue 306 F-7: refusal details merge Plan type_changing_call_sites warnings and Outcome warnings.
	{
		UBlueprint* WarnBP = MakeActorBlueprint(TEXT("CleanupRefusalMergedWarnings"));
		if (TestNotNull(TEXT("WarnBP"), WarnBP))
		{
			FEdGraphPinType MeshPin = MakePin(UEdGraphSchema_K2::PC_Object);
			MeshPin.PinSubCategoryObject = UStaticMeshComponent::StaticClass();
			AddVariable(WarnBP, TEXT("Target"), MeshPin);
			AddVariable(WarnBP, TEXT("BlockedVar"), DoublePin(), TEXT("1"));
			FKismetEditorUtilities::CompileBlueprint(WarnBP);
			UK2Node_VariableGet* GetTarget = AddVariableGet(WarnBP, TEXT("Target"));
			UK2Node_VariableGet* GetBlocked = AddVariableGet(WarnBP, TEXT("BlockedVar"));
			UK2Node_CallFunction* CallSite = nullptr;
			if (UEdGraph* EventGraph = FBlueprintEditorUtils::FindEventGraph(WarnBP);
				EventGraph != nullptr && GetTarget != nullptr)
			{
				FGraphNodeCreator<UK2Node_CallFunction> Creator(*EventGraph);
				UK2Node_CallFunction* Call = Creator.CreateNode();
				Call->FunctionReference.SetExternalMember(TEXT("SetStaticMesh"), UStaticMeshComponent::StaticClass());
				Creator.Finalize();
				UEdGraphPin* SelfPin = Call->FindPin(UEdGraphSchema_K2::PN_Self);
				if (SelfPin != nullptr && GetDefault<UEdGraphSchema_K2>()->TryCreateConnection(GetTarget->GetValuePin(), SelfPin))
				{
					CallSite = Call;
				}
			}
			if (TestNotNull(TEXT("CallSite"), CallSite) && TestNotNull(TEXT("GetBlocked"), GetBlocked))
			{
				TSharedPtr<FJsonObject> WarnParams = ReportParams(WarnBP);
				WarnParams->SetStringField(TEXT("new_parent_class"), ACortexBPBaseTypeParent::StaticClass()->GetPathName());
				SetStrings(WarnParams, TEXT("remove_variables"), {TEXT("MissingVar"), TEXT("BlockedVar")});
				const FCortexCommandResult Refused = FCortexBPCleanupOps::CleanupMigration(WarnParams);
				TestFalse(TEXT("BlockedVar reference refuses"), Refused.bSuccess);
				if (TestTrue(TEXT("Refusal details valid"), Refused.ErrorDetails.IsValid()))
				{
					const TArray<FString> Warnings = ReadStrings(Refused.ErrorDetails, TEXT("warnings"));
					TestTrue(TEXT("Merged warnings include Plan type-changing call-site warning"),
						Warnings.ContainsByPredicate([](const FString& W) { return W.Contains(TEXT("reparenting")); }));
					TestTrue(TEXT("Merged warnings include Outcome missing-variable warning"),
						Warnings.ContainsByPredicate([](const FString& W) { return W.Contains(TEXT("MissingVar")); }));
				}
			}
			RetireBlueprint(WarnBP);
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPCleanupRemovedFunctionCollisionTest,
	"Cortex.Blueprint.Cleanup.Reporting.RemovedFunctionCollision",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPCleanupRemovedFunctionCollisionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReparentTest;
	using CortexRenameTest::AddFunctionGraph;
	using CortexRenameTest::RetireBlueprint;

	const FString Target = ACortexBPAdoptParent::StaticClass()->GetPathName();

	UBlueprint* Blueprint = MakeActorBlueprint(TEXT("CleanupReportRemovedFunction"));
	if (!TestNotNull(TEXT("Blueprint"), Blueprint))
	{
		return false;
	}
	UEdGraph* Function = AddFunctionGraph(Blueprint, TEXT("NativeCall"));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	if (!TestNotNull(TEXT("Clashing function graph"), Function))
	{
		RetireBlueprint(Blueprint);
		return false;
	}

	// An unlisted function with a native name clash still blocks: only the planned removals are excluded.
	TSharedPtr<FJsonObject> UnlistedParams = ReportParams(Blueprint);
	UnlistedParams->SetStringField(TEXT("new_parent_class"), Target);
	UnlistedParams->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Unlisted = FCortexBPCleanupOps::CleanupMigration(UnlistedParams);
	if (TestTrue(TEXT("Unlisted dry run reports a plan"), Unlisted.bSuccess && Unlisted.Data.IsValid()))
	{
		TestFalse(TEXT("An unlisted clash cannot apply"), Unlisted.Data->GetBoolField(TEXT("can_apply")));
		const TSharedPtr<FJsonObject> Collision = FindEntry(Unlisted.Data, TEXT("blockers"), TEXT("subject"), TEXT("function:NativeCall"));
		if (TestTrue(TEXT("The unlisted clash is a blocker"), Collision.IsValid()))
		{
			TestEqual(TEXT("Blocker carries the apply error code"),
				Collision->GetStringField(TEXT("error_code")), CortexErrorCodes::NameCollision);
		}
	}

	// Issue 374: the function this call removes is gone before the reparent compile, so its native name clash
	// is not a blocker and the dry run reports a plan that can apply in one call.
	TSharedPtr<FJsonObject> DryParams = ReportParams(Blueprint);
	DryParams->SetStringField(TEXT("new_parent_class"), Target);
	DryParams->SetBoolField(TEXT("dry_run"), true);
	SetStrings(DryParams, TEXT("remove_functions"), {TEXT("NativeCall")});
	const FCortexCommandResult Dry = FCortexBPCleanupOps::CleanupMigration(DryParams);
	if (TestTrue(TEXT("Dry run reports a plan"), Dry.bSuccess && Dry.Data.IsValid()))
	{
		TestTrue(TEXT("Can apply"), Dry.Data->GetBoolField(TEXT("can_apply")));
		TestEqual(TEXT("No blocker"), CountEntries(Dry.Data, TEXT("blockers")), 0);
		const TSharedPtr<FJsonObject>* ReparentPlan = nullptr;
		if (TestTrue(TEXT("Dry run carries reparent_plan"),
			Dry.Data->TryGetObjectField(TEXT("reparent_plan"), ReparentPlan)
				&& ReparentPlan != nullptr && (*ReparentPlan).IsValid()))
		{
			TestFalse(TEXT("The removed function is not blocking"),
				ReadStrings(*ReparentPlan, TEXT("blocking")).Contains(TEXT("function:NativeCall")));
		}
	}

	// The same call applies: the function graph goes first, then the parent assignment compiles once.
	TSharedPtr<FJsonObject> Params = ReportParams(Blueprint);
	Params->SetStringField(TEXT("new_parent_class"), Target);
	SetStrings(Params, TEXT("remove_functions"), {TEXT("NativeCall")});
	const FCortexCommandResult Applied = FCortexBPCleanupOps::CleanupMigration(Params);
	TestTrue(TEXT("One call removes the function and reparents"), Applied.bSuccess);
	if (TestTrue(TEXT("Apply reports data"), Applied.Data.IsValid()))
	{
		TestEqual(TEXT("Function reported removed"),
			ReadStrings(Applied.Data, TEXT("removed_functions")), TArray<FString>{TEXT("NativeCall")});
	}
	TestTrue(TEXT("Parent changed"), Blueprint->ParentClass == ACortexBPAdoptParent::StaticClass());
	TestFalse(TEXT("Function removed"), Blueprint->FunctionGraphs.ContainsByPredicate(
		[](const UEdGraph* Graph) { return Graph != nullptr && Graph->GetName() == TEXT("NativeCall"); }));
	TestTrue(TEXT("Compiled clean"), Blueprint->Status == BS_UpToDate);

	RetireBlueprint(Blueprint);
	return true;
}
