#include "Misc/AutomationTest.h"
#include "CortexBPCommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexConversionTypes.h"
#include "Operations/CortexBPSerializationOps.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Blueprint.h"
#include "Misc/Guid.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAddVariableTest,
	"Cortex.Blueprint.AddVariable.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAddVariableInheritedPropertyCollisionTest,
	"Cortex.Blueprint.AddVariable.InheritedPropertyCollision",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAddVariableInstanceEditableTest,
	"Cortex.Blueprint.AddVariable.InstanceEditable",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPAddVariableTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;
	const FString FixtureName = TEXT("BP_AddVarTest_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString TestDirectory = TEXT("/Game/Temp/CortexBPTest_AddVar_") + FixtureName;
	const FString TestBPPath = TestDirectory / FixtureName;

	// Setup: create a Blueprint
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("name"), FixtureName);
		Params->SetStringField(TEXT("path"), TestDirectory);
		Params->SetStringField(TEXT("type"), TEXT("Actor"));
		if (!TestTrue(TEXT("Setup: create BP"), Handler.Execute(TEXT("create"), Params).bSuccess))
		{
			return false;
		}
	}


	// Test: add a float variable
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		Params->SetStringField(TEXT("name"), TEXT("Health"));
		Params->SetStringField(TEXT("type"), TEXT("float"));
		Params->SetStringField(TEXT("default_value"), TEXT("100.0"));
		Params->SetBoolField(TEXT("is_exposed"), true);
		Params->SetStringField(TEXT("category"), TEXT("Stats"));

		FCortexCommandResult Result = Handler.Execute(TEXT("add_variable"), Params);
		TestTrue(TEXT("add_variable should succeed"), Result.bSuccess);

		if (Result.Data.IsValid())
		{
			bool bAdded = false;
			Result.Data->TryGetBoolField(TEXT("added"), bAdded);
			TestTrue(TEXT("added should be true"), bAdded);

			FString VarName;
			Result.Data->TryGetStringField(TEXT("name"), VarName);
			TestEqual(TEXT("name should be Health"), VarName, TEXT("Health"));
		}
	}

	// Test: an unresolvable type is rejected instead of creating a wildcard variable
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		Params->SetStringField(TEXT("name"), TEXT("Typo"));
		Params->SetStringField(TEXT("type"), TEXT("CortexNoSuchType_Flaot"));

		FCortexCommandResult Result = Handler.Execute(TEXT("add_variable"), Params);
		TestFalse(TEXT("add_variable with an unknown type should fail"), Result.bSuccess);
		TestEqual(TEXT("Unknown type should be INVALID_VALUE"), Result.ErrorCode, CortexErrorCodes::InvalidValue);

		UBlueprint* LoadedBP = LoadObject<UBlueprint>(nullptr, *TestBPPath);
		TestNotNull(TEXT("Blueprint should load"), LoadedBP);
		if (LoadedBP)
		{
			const bool bHasTypo = LoadedBP->NewVariables.ContainsByPredicate(
				[](const FBPVariableDescription& Var) { return Var.VarName == FName(TEXT("Typo")); });
			TestFalse(TEXT("Rejected variable should not be added"), bHasTypo);
		}
	}

	// Test: add a bool variable
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		Params->SetStringField(TEXT("name"), TEXT("bIsAlive"));
		Params->SetStringField(TEXT("type"), TEXT("bool"));

		FCortexCommandResult Result = Handler.Execute(TEXT("add_variable"), Params);
		TestTrue(TEXT("add bool variable should succeed"), Result.bSuccess);
	}

	// Test: add a dispatcher (multicast delegate) variable
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		Params->SetStringField(TEXT("name"), TEXT("OnHealthChanged"));
		Params->SetStringField(TEXT("type"), TEXT("dispatcher"));

		FCortexCommandResult Result = Handler.Execute(TEXT("add_variable"), Params);
		TestTrue(TEXT("add dispatcher variable should succeed"), Result.bSuccess);

		if (Result.Data.IsValid())
		{
			bool bAdded = false;
			Result.Data->TryGetBoolField(TEXT("added"), bAdded);
			TestTrue(TEXT("dispatcher added should be true"), bAdded);

			FString VarType;
			Result.Data->TryGetStringField(TEXT("type"), VarType);
			TestEqual(TEXT("dispatcher type should round-trip as dispatcher"), VarType, TEXT("dispatcher"));
		}
	}

	// Verify via get_info
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);

		FCortexCommandResult Result = Handler.Execute(TEXT("get_info"), Params);
		TestTrue(TEXT("get_info should succeed"), Result.bSuccess);

		if (Result.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* VarsArray = nullptr;
			if (Result.Data->TryGetArrayField(TEXT("variables"), VarsArray) && VarsArray != nullptr)
			{
				bool bFoundHealth = false;
				bool bFoundIsAlive = false;
				bool bFoundDispatcher = false;

				for (const TSharedPtr<FJsonValue>& VarVal : *VarsArray)
				{
					TSharedPtr<FJsonObject> VarObj = VarVal->AsObject();
					if (!VarObj.IsValid())
					{
						continue;
					}

					FString VarName;
					VarObj->TryGetStringField(TEXT("name"), VarName);

					if (VarName == TEXT("Health"))
					{
						bFoundHealth = true;
					}
					if (VarName == TEXT("bIsAlive"))
					{
						bFoundIsAlive = true;
					}
					if (VarName == TEXT("OnHealthChanged"))
					{
						bFoundDispatcher = true;

						// Verify FriendlyTypeName round-trip: get_info must report "dispatcher", not raw "PC_MCDelegate"
						FString DispatcherType;
						VarObj->TryGetStringField(TEXT("type"), DispatcherType);
						TestEqual(TEXT("OnHealthChanged type should be dispatcher in get_info"), DispatcherType, TEXT("dispatcher"));
					}
				}

				TestTrue(TEXT("Health variable should exist"), bFoundHealth);
				TestTrue(TEXT("bIsAlive variable should exist"), bFoundIsAlive);
				TestTrue(TEXT("OnHealthChanged dispatcher should exist"), bFoundDispatcher);
			}
		}
	}

	// Verify: DelegateSignatureGraph was created for the dispatcher variable
	{
		UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *TestBPPath);
		if (BP != nullptr)
		{
			const bool bHasSignatureGraph = BP->DelegateSignatureGraphs.ContainsByPredicate(
				[](const UEdGraph* Graph)
				{
					return Graph && Graph->GetFName() == FName(TEXT("OnHealthChanged"));
				}
			);
			TestTrue(TEXT("OnHealthChanged should have a DelegateSignatureGraph"), bHasSignatureGraph);
		}
	}

	// Test: duplicate variable name
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		Params->SetStringField(TEXT("name"), TEXT("Health"));
		Params->SetStringField(TEXT("type"), TEXT("float"));

		FCortexCommandResult Result = Handler.Execute(TEXT("add_variable"), Params);
		TestFalse(TEXT("duplicate variable should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be VARIABLE_EXISTS"),
			Result.ErrorCode, CortexErrorCodes::VariableExists);
	}

	// Test: missing params
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);

		FCortexCommandResult Result = Handler.Execute(TEXT("add_variable"), Params);
		TestFalse(TEXT("add_variable without name should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_FIELD"),
			Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Use the asset owner to retire the Blueprint, generated classes and saved file together.
	TSharedPtr<FJsonObject> DeleteParams = MakeShared<FJsonObject>();
	DeleteParams->SetStringField(TEXT("asset_path"), TestBPPath);
	DeleteParams->SetBoolField(TEXT("force"), true);
	TestTrue(TEXT("Cleanup: delete owned Blueprint"), Handler.Execute(TEXT("delete"), DeleteParams).bSuccess);

	return true;
}

bool FCortexBPAddVariableInheritedPropertyCollisionTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;
	const FString FixtureName = TEXT("BP_AddVarComponentTest_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString TestDirectory = TEXT("/Game/Temp/CortexBPTest_AddVarComponent_") + FixtureName;
	const FString TestBPPath = TestDirectory / FixtureName;

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("name"), FixtureName);
		Params->SetStringField(TEXT("path"), TestDirectory);
		Params->SetStringField(TEXT("type"), TEXT("Component"));

		const FCortexCommandResult CreateResult = Handler.Execute(TEXT("create"), Params);
		if (!TestTrue(TEXT("Component Blueprint create should succeed"), CreateResult.bSuccess))
		{
			return false;
		}
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		Params->SetStringField(TEXT("name"), TEXT("TickCount"));
		Params->SetStringField(TEXT("type"), TEXT("int"));

		const FCortexCommandResult Result = Handler.Execute(TEXT("add_variable"), Params);
		TestTrue(TEXT("Non-colliding component variable should succeed"), Result.bSuccess);
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		Params->SetStringField(TEXT("name"), TEXT("bIsActive"));
		Params->SetStringField(TEXT("type"), TEXT("bool"));

		const FCortexCommandResult Result = Handler.Execute(TEXT("add_variable"), Params);
		TestFalse(TEXT("Inherited property collision should be rejected"), Result.bSuccess);
		TestEqual(TEXT("Inherited property collision should use INVALID_VALUE"),
			Result.ErrorCode, CortexErrorCodes::InvalidValue);
		TestTrue(TEXT("Error should explain inherited UPROPERTY collision"),
			Result.ErrorMessage.Contains(TEXT("inherited UPROPERTY")));
	}

	TSharedPtr<FJsonObject> DeleteParams = MakeShared<FJsonObject>();
	DeleteParams->SetStringField(TEXT("asset_path"), TestBPPath);
	DeleteParams->SetBoolField(TEXT("force"), true);
	TestTrue(TEXT("Cleanup: delete owned Blueprint"), Handler.Execute(TEXT("delete"), DeleteParams).bSuccess);

	return true;
}

bool FCortexBPAddVariableInstanceEditableTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;
	const FString FixtureName = TEXT("BP_AddVarExposedTest_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString TestDirectory = TEXT("/Game/Temp/CortexBPTest_AddVarExposed_") + FixtureName;
	const FString TestBPPath = TestDirectory / FixtureName;

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("name"), FixtureName);
		Params->SetStringField(TEXT("path"), TestDirectory);
		Params->SetStringField(TEXT("type"), TEXT("Actor"));
		if (!TestTrue(TEXT("Setup: create BP"), Handler.Execute(TEXT("create"), Params).bSuccess))
		{
			return false;
		}
	}

	auto AddVariable = [this, &Handler, &TestBPPath](const TCHAR* Name, bool bExposed)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		Params->SetStringField(TEXT("name"), Name);
		Params->SetStringField(TEXT("type"), TEXT("float"));
		if (bExposed)
		{
			Params->SetBoolField(TEXT("is_exposed"), true);
		}
		TestTrue(TEXT("add_variable should succeed"), Handler.Execute(TEXT("add_variable"), Params).bSuccess);
	};
	AddVariable(TEXT("Shown"), true);
	AddVariable(TEXT("Hidden"), false);

	// Effect: the compiled property is editable on instances only when is_exposed was set
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		TestTrue(TEXT("compile should succeed"), Handler.Execute(TEXT("compile"), Params).bSuccess);
	}
	UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *TestBPPath);
	if (TestNotNull(TEXT("Blueprint should load"), BP) && TestNotNull(TEXT("Generated class"), BP->GeneratedClass.Get()))
	{
		const FProperty* Shown = BP->GeneratedClass->FindPropertyByName(TEXT("Shown"));
		const FProperty* Hidden = BP->GeneratedClass->FindPropertyByName(TEXT("Hidden"));
		if (TestNotNull(TEXT("Shown property"), Shown) && TestNotNull(TEXT("Hidden property"), Hidden))
		{
			TestTrue(TEXT("Shown is editable"), Shown->HasAnyPropertyFlags(CPF_Edit));
			TestFalse(TEXT("Shown is instance editable"), Shown->HasAnyPropertyFlags(CPF_DisableEditOnInstance));
			TestTrue(TEXT("Hidden stays instance read-only"), Hidden->HasAnyPropertyFlags(CPF_DisableEditOnInstance));
		}
	}

	// Readback: every variable listing reports the same is_exposed value that was written
	auto CheckListing = [this](const TCHAR* Source, const TSharedPtr<FJsonObject>& Data)
	{
		const TArray<TSharedPtr<FJsonValue>>* Vars = nullptr;
		if (!TestTrue(FString::Printf(TEXT("%s lists variables"), Source),
			Data.IsValid() && Data->TryGetArrayField(TEXT("variables"), Vars)))
		{
			return;
		}
		int32 Checked = 0;
		for (const TSharedPtr<FJsonValue>& Value : *Vars)
		{
			const TSharedPtr<FJsonObject> Var = Value->AsObject();
			const FString Name = Var->GetStringField(TEXT("name"));
			if (Name == TEXT("Shown") || Name == TEXT("Hidden"))
			{
				++Checked;
				TestEqual(FString::Printf(TEXT("%s is_exposed for %s"), Source, *Name),
					Var->GetBoolField(TEXT("is_exposed")), Name == TEXT("Shown"));
			}
		}
		TestEqual(FString::Printf(TEXT("%s checked both variables"), Source), Checked, 2);
	};

	for (const TCHAR* Command : {TEXT("get_info"), TEXT("analyze_for_migration")})
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		CheckListing(Command, Handler.Execute(Command, Params).Data);
	}

	FCortexSerializationRequest Request;
	Request.BlueprintPath = TestBPPath;
	Request.Scope = ECortexConversionScope::EntireBlueprint;
	TSharedPtr<FJsonObject> Serialized;
	FCortexBPSerializationOps::Serialize(Request, FOnSerializationComplete::CreateLambda(
		[&Serialized](const FCortexSerializationResult& Result)
		{
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Result.JsonPayload);
			FJsonSerializer::Deserialize(Reader, Serialized);
		}));
	CheckListing(TEXT("serialization"), Serialized);

	TSharedPtr<FJsonObject> DeleteParams = MakeShared<FJsonObject>();
	DeleteParams->SetStringField(TEXT("asset_path"), TestBPPath);
	DeleteParams->SetBoolField(TEXT("force"), true);
	TestTrue(TEXT("Cleanup: delete owned Blueprint"), Handler.Execute(TEXT("delete"), DeleteParams).bSuccess);

	return true;
}
