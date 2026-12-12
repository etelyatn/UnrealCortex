#include "Misc/AutomationTest.h"

#include "CortexBPCommandHandler.h"
#include "CortexBPRenameMemberTestSupport.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Operations/CortexBPChangeVariableTypeOps.h"
#include "Operations/CortexBPSCSSupport.h"

namespace CortexChangeVariableTypeTest
{
	inline FEdGraphPinType ObjectPin(UClass* Class)
	{
		FEdGraphPinType PinType;
		PinType.PinCategory = UEdGraphSchema_K2::PC_Object;
		PinType.PinSubCategoryObject = Class;
		return PinType;
	}

	inline TSharedPtr<FJsonObject> ChangeParams(const UBlueprint* Blueprint, const TCHAR* Variable, const TCHAR* Type)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Params->SetStringField(TEXT("variable"), Variable);
		Params->SetStringField(TEXT("type"), Type);
		return Params;
	}

	/** Getter of Source feeding a setter of Source and a setter of an Actor variable, compiled. */
	struct FLinkFixture
	{
		UBlueprint* Blueprint = nullptr;
		UK2Node_VariableGet* SourceGet = nullptr;
		UK2Node_VariableSet* SourceSet = nullptr;
		UK2Node_VariableSet* SinkSet = nullptr;

		bool Build(const TCHAR* AssetName)
		{
			Blueprint = CortexAdoptTest::MakeBlueprint(AssetName, AActor::StaticClass());
			if (Blueprint == nullptr)
			{
				return false;
			}
			CortexReparentTest::AddVariable(Blueprint, TEXT("Source"), ObjectPin(AActor::StaticClass()));
			CortexReparentTest::AddVariable(Blueprint, TEXT("Sink"), ObjectPin(AActor::StaticClass()));
			FKismetEditorUtilities::CompileBlueprint(Blueprint);

			UEdGraph* Graph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
			if (Graph == nullptr)
			{
				return false;
			}
			SourceGet = CortexRenameTest::AddGet(Graph, TEXT("Source"));
			SourceSet = CortexRenameTest::AddSet(Graph, TEXT("Source"));
			SinkSet = CortexRenameTest::AddSet(Graph, TEXT("Sink"));
			return CortexRenameTest::Connect(SourceGet->GetValuePin(), SourceSet->FindPin(TEXT("Source"), EGPD_Input))
				&& CortexRenameTest::Connect(SourceGet->GetValuePin(), SinkSet->FindPin(TEXT("Sink"), EGPD_Input));
		}

		void Retire() const
		{
			CortexRenameTest::RetireBlueprint(Blueprint);
		}
	};

	inline UEdGraphPin* SetterValuePin(UK2Node_VariableSet* Node, const TCHAR* Variable)
	{
		return Node != nullptr ? Node->FindPin(Variable, EGPD_Input) : nullptr;
	}

	/** UK2Node_VariableSet names its data output pin "Output_Get" (K2Node_VariableSet.cpp:400; the getter is not exported). */
	inline UEdGraphPin* SetterOutputPin(UK2Node_VariableSet* Node)
	{
		return Node != nullptr ? Node->FindPin(TEXT("Output_Get"), EGPD_Output) : nullptr;
	}

	inline bool IsCharacterPin(const UEdGraphPin* Pin)
	{
		return Pin != nullptr
			&& Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Object
			&& Pin->PinType.PinSubCategoryObject.Get() == ACharacter::StaticClass();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPChangeVariableTypeApplyTest,
	"Cortex.Blueprint.ChangeVariableType.Apply",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPChangeVariableTypeApplyTest::RunTest(const FString& Parameters)
{
	using namespace CortexChangeVariableTypeTest;
	FCortexBPCommandHandler Handler;
	FLinkFixture Fixture;
	if (!TestTrue(TEXT("fixture built"), Fixture.Build(TEXT("BP_ChangeVariableType"))))
	{
		Fixture.Retire();
		return false;
	}
	UBlueprint* Blueprint = Fixture.Blueprint;
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	TestTrue(TEXT("fixture compiles"), Blueprint->Status == BS_UpToDate || Blueprint->Status == BS_UpToDateWithWarnings);

	const CortexRenameTest::FUnchanged Before(Blueprint);

	TSharedPtr<FJsonObject> Params = ChangeParams(Blueprint, TEXT("Source"), TEXT("Character"));
	Params->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Dry = Handler.Execute(TEXT("change_variable_type"), Params);
	TSharedPtr<FJsonObject> Fingerprint;
	if (TestTrue(TEXT("dry_run succeeds"), Dry.bSuccess) && Dry.Data.IsValid())
	{
		TestFalse(TEXT("dry_run reports no change"), Dry.Data->GetBoolField(TEXT("changed")));
		TestTrue(TEXT("dry_run can apply"), Dry.Data->GetBoolField(TEXT("can_apply")));
		TestEqual(TEXT("dry_run lists the get and the set"), Dry.Data->GetIntegerField(TEXT("reference_count")), 2);
		TestEqual(TEXT("dry_run names the old type"), Dry.Data->GetStringField(TEXT("old_type")), TEXT("Actor"));
		TestEqual(TEXT("dry_run names the new type"), Dry.Data->GetStringField(TEXT("new_type")), TEXT("Character"));
		TestEqual(TEXT("dry_run predicts no invalid links"),
			Dry.Data->GetArrayField(TEXT("invalid_links")).Num(), 0);
		Fingerprint = Dry.Data->GetObjectField(TEXT("fingerprint_before"));
	}
	Before.Check(*this, Blueprint, TEXT("dry_run"));
	const int32 SourceIndexBefore = FBlueprintEditorUtils::FindNewVariableIndex(Blueprint, FName(TEXT("Source")));
	if (TestTrue(TEXT("dry_run keeps the declared variable"), SourceIndexBefore != INDEX_NONE))
	{
		TestTrue(TEXT("dry_run keeps the declared type"),
			Blueprint->NewVariables[SourceIndexBefore].VarType.PinSubCategoryObject.Get() == AActor::StaticClass());
	}
	TestTrue(TEXT("dry_run keeps the getter pin"), Fixture.SourceGet->GetValuePin()->PinType.PinSubCategoryObject.Get() == AActor::StaticClass());

	Params->SetBoolField(TEXT("dry_run"), false);
	if (Fingerprint.IsValid())
	{
		Params->SetObjectField(TEXT("expected_fingerprint"), Fingerprint);
	}
	const FCortexCommandResult Result = Handler.Execute(TEXT("change_variable_type"), Params);
	if (TestTrue(TEXT("apply succeeds"), Result.bSuccess) && Result.Data.IsValid())
	{
		TestTrue(TEXT("apply reports the type change"), Result.Data->GetBoolField(TEXT("type_changed")));
		TestEqual(TEXT("apply status"), Result.Data->GetStringField(TEXT("apply_status")), TEXT("applied"));
		TestEqual(TEXT("readback matched"), Result.Data->GetStringField(TEXT("readback_status")), TEXT("matched"));
		TestEqual(TEXT("no compile errors"), Result.Data->GetIntegerField(TEXT("error_count")), 0);
		TestEqual(TEXT("both variable nodes reconstructed"),
			Result.Data->GetIntegerField(TEXT("reconstructed_node_count")), 2);
		TestTrue(TEXT("the default value was reset"), Result.Data->GetBoolField(TEXT("default_value_reset")));
	}
	else
	{
		AddError(FString::Printf(TEXT("change_variable_type failed: %s %s"), *Result.ErrorCode, *Result.ErrorMessage));
	}

	const int32 SourceIndex = FBlueprintEditorUtils::FindNewVariableIndex(Blueprint, FName(TEXT("Source")));
	if (TestTrue(TEXT("the variable is still declared"), SourceIndex != INDEX_NONE))
	{
		const FEdGraphPinType& VariableType = Blueprint->NewVariables[SourceIndex].VarType;
		TestTrue(TEXT("the declared type is Character"),
			VariableType.PinCategory == UEdGraphSchema_K2::PC_Object
			&& VariableType.PinSubCategoryObject.Get() == ACharacter::StaticClass());
	}
	TestTrue(TEXT("the getter value pin follows the new type"), IsCharacterPin(Fixture.SourceGet->GetValuePin()));
	TestTrue(TEXT("the setter value pin follows the new type"), IsCharacterPin(SetterValuePin(Fixture.SourceSet, TEXT("Source"))));
	TestTrue(TEXT("the setter output pin follows the new type"), IsCharacterPin(SetterOutputPin(Fixture.SourceSet)));
	TestTrue(TEXT("the compatible getter-to-Actor link survives"),
		SetterValuePin(Fixture.SinkSet, TEXT("Sink")) != nullptr
		&& SetterValuePin(Fixture.SinkSet, TEXT("Sink"))->LinkedTo.Contains(Fixture.SourceGet->GetValuePin()));
	TestTrue(TEXT("the compiled class is up to date"),
		Blueprint->Status == BS_UpToDate || Blueprint->Status == BS_UpToDateWithWarnings);
	TestTrue(TEXT("the package is dirty after the change"), Blueprint->GetOutermost()->IsDirty());

	Fixture.Retire();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPChangeVariableTypeRefusalTest,
	"Cortex.Blueprint.ChangeVariableType.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPChangeVariableTypeRefusalTest::RunTest(const FString& Parameters)
{
	using namespace CortexChangeVariableTypeTest;
	FCortexBPCommandHandler Handler;
	FLinkFixture Fixture;
	if (!TestTrue(TEXT("fixture built"), Fixture.Build(TEXT("BP_ChangeVariableTypeRefusals"))))
	{
		Fixture.Retire();
		return false;
	}
	UBlueprint* Blueprint = Fixture.Blueprint;
	CortexRenameTest::AddDispatcher(Blueprint, TEXT("OnDone"));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	CortexRenameTest::ExpectRefusal(*this, Handler.Execute(TEXT("change_variable_type"),
		ChangeParams(Blueprint, TEXT("Nope"), TEXT("Character"))),
		CortexErrorCodes::VariableNotFound, TEXT("unknown variable"));

	CortexRenameTest::ExpectRefusal(*this, Handler.Execute(TEXT("change_variable_type"),
		ChangeParams(Blueprint, TEXT("Tags"), TEXT("Character"))),
		CortexErrorCodes::InvalidOperation, TEXT("inherited property"));

	CortexRenameTest::ExpectRefusal(*this, Handler.Execute(TEXT("change_variable_type"),
		ChangeParams(Blueprint, TEXT("OnDone"), TEXT("int"))),
		CortexErrorCodes::InvalidOperation, TEXT("dispatcher"));

	CortexRenameTest::ExpectRefusal(*this, Handler.Execute(TEXT("change_variable_type"),
		ChangeParams(Blueprint, TEXT("Source"), TEXT("DefinitelyNotAType386"))),
		CortexErrorCodes::InvalidValue, TEXT("unknown type"));

	CortexRenameTest::ExpectRefusal(*this, Handler.Execute(TEXT("change_variable_type"),
		ChangeParams(Blueprint, TEXT("Source"), TEXT("Actor"))),
		CortexErrorCodes::InvalidValue, TEXT("same type"));

	// An Actor consumer linked to the getter makes float incompatible: the dry run predicts it, apply refuses.
	const CortexRenameTest::FUnchanged Before(Blueprint);
	TSharedPtr<FJsonObject> InvalidParams = ChangeParams(Blueprint, TEXT("Source"), TEXT("float"));
	InvalidParams->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult InvalidDry = Handler.Execute(TEXT("change_variable_type"), InvalidParams);
	if (TestTrue(TEXT("invalid-link dry_run succeeds"), InvalidDry.bSuccess) && InvalidDry.Data.IsValid())
	{
		TestFalse(TEXT("invalid-link dry_run cannot apply"), InvalidDry.Data->GetBoolField(TEXT("can_apply")));
		TestTrue(TEXT("invalid-link dry_run lists the link"), InvalidDry.Data->GetArrayField(TEXT("invalid_links")).Num() > 0);
	}
	InvalidParams->SetBoolField(TEXT("dry_run"), false);
	const FCortexCommandResult InvalidApply = Handler.Execute(TEXT("change_variable_type"), InvalidParams);
	TestEqual(TEXT("invalid link refuses INVALID_OPERATION"), InvalidApply.ErrorCode, CortexErrorCodes::InvalidOperation);
	if (TestTrue(TEXT("invalid link carries details"), InvalidApply.ErrorDetails.IsValid()))
	{
		TestTrue(TEXT("refusal lists the invalid link"),
			InvalidApply.ErrorDetails->GetArrayField(TEXT("invalid_links")).Num() > 0);
	}
	Before.Check(*this, Blueprint, TEXT("invalid link"));

	Fixture.Retire();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPChangeVariableTypeSaveGameTest,
	"Cortex.Blueprint.ChangeVariableType.SaveGame",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPChangeVariableTypeSaveGameTest::RunTest(const FString& Parameters)
{
	using namespace CortexChangeVariableTypeTest;
	FCortexBPCommandHandler Handler;
	UBlueprint* Blueprint = CortexAdoptTest::MakeBlueprint(TEXT("BP_ChangeVariableTypeSaveGame"), AActor::StaticClass());
	if (!TestNotNull(TEXT("Blueprint"), Blueprint))
	{
		return false;
	}
	CortexReparentTest::AddVariable(Blueprint, TEXT("SaveMe"), CortexReparentTest::MakePin(UEdGraphSchema_K2::PC_Int), FString(), /*bSaveGame=*/true);
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	TSharedPtr<FJsonObject> Params = ChangeParams(Blueprint, TEXT("SaveMe"), TEXT("float"));
	Params->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Dry = Handler.Execute(TEXT("change_variable_type"), Params);
	if (TestTrue(TEXT("SaveGame dry_run succeeds"), Dry.bSuccess) && Dry.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>> Required = Dry.Data->GetArrayField(TEXT("required_acknowledgment"));
		TestEqual(TEXT("one acknowledgment key"), Required.Num(), 1);
		if (Required.Num() == 1)
		{
			TestEqual(TEXT("the acknowledgment names the SaveGame variable"), Required[0]->AsString(), TEXT("save_game:SaveMe"));
		}
	}

	Params->SetBoolField(TEXT("dry_run"), false);
	CortexRenameTest::ExpectRefusal(*this, Handler.Execute(TEXT("change_variable_type"), Params),
		CortexErrorCodes::PotentialDataLoss, TEXT("SaveGame without acknowledgment"));

	TArray<TSharedPtr<FJsonValue>> Acknowledged;
	Acknowledged.Add(MakeShared<FJsonValueString>(TEXT("save_game:SaveMe")));
	Params->SetArrayField(TEXT("acknowledged_losses"), Acknowledged);
	const FCortexCommandResult Applied = Handler.Execute(TEXT("change_variable_type"), Params);
	if (TestTrue(TEXT("SaveGame apply succeeds"), Applied.bSuccess) && Applied.Data.IsValid())
	{
		TestTrue(TEXT("SaveGame type changed"), Applied.Data->GetBoolField(TEXT("type_changed")));
	}
	else
	{
		AddError(FString::Printf(TEXT("SaveGame apply failed: %s %s"), *Applied.ErrorCode, *Applied.ErrorMessage));
	}
	const int32 Index = FBlueprintEditorUtils::FindNewVariableIndex(Blueprint, FName(TEXT("SaveMe")));
	if (TestTrue(TEXT("SaveMe still declared"), Index != INDEX_NONE))
	{
		TestTrue(TEXT("SaveMe became a float"),
			Blueprint->NewVariables[Index].VarType.PinCategory == UEdGraphSchema_K2::PC_Real);
	}

	CortexRenameTest::RetireBlueprint(Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPChangeVariableTypeDependentTest,
	"Cortex.Blueprint.ChangeVariableType.Dependents",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPChangeVariableTypeDependentTest::RunTest(const FString& Parameters)
{
	using namespace CortexChangeVariableTypeTest;
	FCortexBPCommandHandler Handler;
	UBlueprint* Parent = CortexAdoptTest::MakeBlueprint(TEXT("BP_ChangeVariableTypeParent"), AActor::StaticClass());
	if (!TestNotNull(TEXT("parent Blueprint"), Parent))
	{
		return false;
	}
	CortexReparentTest::AddVariable(Parent, TEXT("Source"), ObjectPin(AActor::StaticClass()));
	FKismetEditorUtilities::CompileBlueprint(Parent);

	UBlueprint* Child = CortexAdoptTest::MakeBlueprint(TEXT("BP_ChangeVariableTypeChild"), Parent->GeneratedClass);
	if (!TestNotNull(TEXT("child Blueprint"), Child))
	{
		CortexRenameTest::RetireBlueprint(Parent);
		return false;
	}
	UEdGraph* ChildGraph = FBlueprintEditorUtils::FindEventGraph(Child);
	UK2Node_VariableGet* ChildGet = ChildGraph != nullptr ? CortexRenameTest::AddGet(ChildGraph, TEXT("Source")) : nullptr;
	FKismetEditorUtilities::CompileBlueprint(Child);
	TestTrue(TEXT("child getter exists"), ChildGet != nullptr);

	const CortexRenameTest::FUnchanged Before(Parent);
	TSharedPtr<FJsonObject> Params = ChangeParams(Parent, TEXT("Source"), TEXT("Character"));
	Params->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Dry = Handler.Execute(TEXT("change_variable_type"), Params);
	if (TestTrue(TEXT("dependent dry_run succeeds"), Dry.bSuccess) && Dry.Data.IsValid())
	{
		TestFalse(TEXT("dependent dry_run cannot apply"), Dry.Data->GetBoolField(TEXT("can_apply")));
		TestTrue(TEXT("dependent dry_run lists the child"), Dry.Data->GetArrayField(TEXT("dependents")).Num() > 0);
	}

	Params->SetBoolField(TEXT("dry_run"), false);
	const FCortexCommandResult Apply = Handler.Execute(TEXT("change_variable_type"), Params);
	TestEqual(TEXT("dependent refuses INVALID_OPERATION"), Apply.ErrorCode, CortexErrorCodes::InvalidOperation);
	if (TestTrue(TEXT("dependent refusal carries details"), Apply.ErrorDetails.IsValid()))
	{
		TestTrue(TEXT("refusal lists the dependent"), Apply.ErrorDetails->GetArrayField(TEXT("dependents")).Num() > 0);
	}
	Before.Check(*this, Parent, TEXT("dependent refusal"));

	CortexRenameTest::RetireBlueprint(Child);
	CortexRenameTest::RetireBlueprint(Parent);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPChangeVariableTypeSplitPinTest,
	"Cortex.Blueprint.ChangeVariableType.SplitStructPin",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPChangeVariableTypeSplitPinTest::RunTest(const FString& Parameters)
{
	using namespace CortexChangeVariableTypeTest;
	FCortexBPCommandHandler Handler;
	UBlueprint* Blueprint = CortexAdoptTest::MakeBlueprint(TEXT("BP_ChangeVariableTypeSplitPin"), AActor::StaticClass());
	if (!TestNotNull(TEXT("Blueprint"), Blueprint))
	{
		return false;
	}
	FEdGraphPinType VectorPin;
	VectorPin.PinCategory = UEdGraphSchema_K2::PC_Struct;
	VectorPin.PinSubCategoryObject = TBaseStructure<FVector>::Get();
	CortexReparentTest::AddVariable(Blueprint, TEXT("Direction"), VectorPin);
	CortexReparentTest::AddVariable(Blueprint, TEXT("Sink"), CortexReparentTest::MakePin(UEdGraphSchema_K2::PC_Real, UEdGraphSchema_K2::PC_Float));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	UEdGraph* Graph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
	UK2Node_VariableGet* DirectionGet = Graph != nullptr ? CortexRenameTest::AddGet(Graph, TEXT("Direction")) : nullptr;
	UK2Node_VariableSet* SinkSet = Graph != nullptr ? CortexRenameTest::AddSet(Graph, TEXT("Sink")) : nullptr;
	if (!TestTrue(TEXT("nodes created"), DirectionGet != nullptr && SinkSet != nullptr))
	{
		CortexRenameTest::RetireBlueprint(Blueprint);
		return false;
	}

	UEdGraphPin* ValuePin = DirectionGet->GetValuePin();
	GetDefault<UEdGraphSchema_K2>()->SplitPin(ValuePin, /*bNotify=*/false);
	TestTrue(TEXT("value pin is split"), ValuePin != nullptr && ValuePin->SubPins.Num() > 0);
	UEdGraphPin* MemberPin = ValuePin != nullptr && ValuePin->SubPins.Num() > 0 ? ValuePin->SubPins[0] : nullptr;
	TestTrue(TEXT("a split member feeds the float sink"),
		MemberPin != nullptr && CortexRenameTest::Connect(MemberPin, SinkSet->FindPin(TEXT("Sink"), EGPD_Input)));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	const CortexRenameTest::FUnchanged Before(Blueprint);
	TSharedPtr<FJsonObject> Params = ChangeParams(Blueprint, TEXT("Direction"), TEXT("float"));
	Params->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Dry = Handler.Execute(TEXT("change_variable_type"), Params);
	if (TestTrue(TEXT("split-pin dry_run succeeds"), Dry.bSuccess) && Dry.Data.IsValid())
	{
		TestFalse(TEXT("split-pin dry_run cannot apply"), Dry.Data->GetBoolField(TEXT("can_apply")));
		TestTrue(TEXT("split-pin dry_run lists the member link"),
			Dry.Data->GetArrayField(TEXT("invalid_links")).Num() > 0);
	}

	Params->SetBoolField(TEXT("dry_run"), false);
	const FCortexCommandResult Apply = Handler.Execute(TEXT("change_variable_type"), Params);
	TestEqual(TEXT("split-pin refuses INVALID_OPERATION"), Apply.ErrorCode, CortexErrorCodes::InvalidOperation);
	Before.Check(*this, Blueprint, TEXT("split-pin refusal"));

	CortexRenameTest::RetireBlueprint(Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPChangeVariableTypeRollbackTest,
	"Cortex.Blueprint.ChangeVariableType.Rollback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPChangeVariableTypeRollbackTest::RunTest(const FString& Parameters)
{
	using namespace CortexChangeVariableTypeTest;
	FCortexBPCommandHandler Handler;
	FLinkFixture Fixture;
	if (!TestTrue(TEXT("fixture built"), Fixture.Build(TEXT("BP_ChangeVariableTypeRollback"))))
	{
		Fixture.Retire();
		return false;
	}
	UBlueprint* Blueprint = Fixture.Blueprint;
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	const CortexRenameTest::FUnchanged Before(Blueprint);
	const FGuid GetGuid = Fixture.SourceGet->NodeGuid;
	const FGuid SinkGuid = Fixture.SinkSet->NodeGuid;

	// Fault injection: change the declared type behind the apply step, so the readback mismatches and the run must roll back.
	TSharedPtr<FJsonObject> Params = ChangeParams(Blueprint, TEXT("Source"), TEXT("Character"));
	FCortexBPChangeVariableTypeOps::SetPostApplyHookForTest([](UBlueprint* Target)
	{
		const int32 Index = FBlueprintEditorUtils::FindNewVariableIndex(Target, FName(TEXT("Source")));
		if (Index != INDEX_NONE)
		{
			Target->NewVariables[Index].VarType.PinCategory = UEdGraphSchema_K2::PC_Real;
		}
	});
	const FCortexCommandResult Result = Handler.Execute(TEXT("change_variable_type"), Params);
	FCortexBPChangeVariableTypeOps::ClearPostApplyHookForTest();

	TestEqual(TEXT("readback mismatch is reported"), Result.ErrorCode, CortexErrorCodes::ReadbackMismatch);
	if (TestTrue(TEXT("failure carries details"), Result.ErrorDetails.IsValid()))
	{
		TestEqual(TEXT("rollback restored the Blueprint"),
			Result.ErrorDetails->GetStringField(TEXT("rollback_status")), TEXT("restored"));
		TestEqual(TEXT("readback status is mismatched"),
			Result.ErrorDetails->GetStringField(TEXT("readback_status")), TEXT("mismatched"));
		TestFalse(TEXT("a verified rollback does not block the asset"), Result.ErrorDetails->GetBoolField(TEXT("blocked")));
	}
	Before.Check(*this, Blueprint, TEXT("rollback"));

	const int32 Index = FBlueprintEditorUtils::FindNewVariableIndex(Blueprint, FName(TEXT("Source")));
	if (TestTrue(TEXT("the variable is still declared"), Index != INDEX_NONE))
	{
		TestTrue(TEXT("the old declared type is restored"),
			Blueprint->NewVariables[Index].VarType.PinSubCategoryObject.Get() == AActor::StaticClass());
	}
	UK2Node_VariableGet* GetAfter = Cast<UK2Node_VariableGet>(CortexBPSCSSupport::FindNodeByGuid(Blueprint, GetGuid));
	UK2Node_VariableSet* SinkAfter = Cast<UK2Node_VariableSet>(CortexBPSCSSupport::FindNodeByGuid(Blueprint, SinkGuid));
	TestTrue(TEXT("the getter pin is back to the old type"),
		GetAfter != nullptr && GetAfter->GetValuePin()->PinType.PinSubCategoryObject.Get() == AActor::StaticClass());
	TestTrue(TEXT("the compatible link is restored"),
		GetAfter != nullptr && SinkAfter != nullptr
		&& SinkAfter->FindPin(TEXT("Sink"), EGPD_Input) != nullptr
		&& SinkAfter->FindPin(TEXT("Sink"), EGPD_Input)->LinkedTo.Contains(GetAfter->GetValuePin()));
	TestTrue(TEXT("the Blueprint compiles after the recovery"),
		Blueprint->Status == BS_UpToDate || Blueprint->Status == BS_UpToDateWithWarnings);

	Fixture.Retire();
	return true;
}
