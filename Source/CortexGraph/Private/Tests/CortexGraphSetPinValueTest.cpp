#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"
#include "CortexCommandRouter.h"
#include "CortexGraphCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Actor.h"
#include "Misc/Guid.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphSetPinValueTest,
	"Cortex.Graph.SetPinValue.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexGraphSetPinValueTest::RunTest(const FString& Parameters)
{
	// Setup: Create a transient Blueprint for testing
	UPackage* TestPackage = CreatePackage(TEXT("/Game/Temp/CortexGraphSetPinValueTest"));
	TestPackage->SetPackageFlags(PKG_PlayInEditor);

	UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(),
		TestPackage,
		TEXT("BP_SetPinValueTest"),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass()
	);
	TestNotNull(TEXT("Test Blueprint should be created"), TestBP);
	if (TestBP == nullptr) return false;

	FString AssetPath = TestBP->GetPathName();

	// Register handler
	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"),
		MakeShared<FCortexGraphCommandHandler>());

	// Add a Delay node
	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), AssetPath);
	AddParams->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
	TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
	NodeParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.Delay"));
	AddParams->SetObjectField(TEXT("params"), NodeParams);

	FCortexCommandResult AddResult = Router.Execute(TEXT("graph.add_node"), AddParams);
	TestTrue(TEXT("add_node should succeed"), AddResult.bSuccess);

	FString NodeId;
	if (AddResult.bSuccess && AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}
	TestFalse(TEXT("Should have node_id"), NodeId.IsEmpty());

	// Test: Set Duration pin to 5.0
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), NodeId);
		Params->SetStringField(TEXT("pin_name"), TEXT("Duration"));
		Params->SetStringField(TEXT("value"), TEXT("5.0"));

		FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestTrue(TEXT("set_pin_value should succeed"), Result.bSuccess);

		if (Result.bSuccess && Result.Data.IsValid())
		{
			FString SetValue;
			Result.Data->TryGetStringField(TEXT("value"), SetValue);
			TestEqual(TEXT("Value should be 5.0"), SetValue, TEXT("5.0"));
		}
	}

	// Test: Verify the value was set by getting node info
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), NodeId);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.get_subgraph"), Params);
		TestTrue(TEXT("get_subgraph with node_id should succeed"), Result.bSuccess);

		if (Result.bSuccess && Result.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Pins = nullptr;
			if (Result.Data->TryGetArrayField(TEXT("pins"), Pins))
			{
				bool bFoundDurationPin = false;
				for (const TSharedPtr<FJsonValue>& PinValue : *Pins)
				{
					const TSharedPtr<FJsonObject>* PinObj = nullptr;
					if (PinValue->TryGetObject(PinObj) && PinObj)
					{
						FString PinName;
						(*PinObj)->TryGetStringField(TEXT("name"), PinName);
						if (PinName == TEXT("Duration"))
						{
							bFoundDurationPin = true;
							FString DefaultValue;
							(*PinObj)->TryGetStringField(TEXT("default_value"), DefaultValue);
							TestEqual(TEXT("Duration pin should have value 5.0"), DefaultValue, TEXT("5.0"));
							break;
						}
					}
				}
				TestTrue(TEXT("Should find Duration pin"), bFoundDurationPin);
			}
		}
	}

	// Test: Add a PrintString node
	TSharedPtr<FJsonObject> AddPrintParams = MakeShared<FJsonObject>();
	AddPrintParams->SetStringField(TEXT("asset_path"), AssetPath);
	AddPrintParams->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
	TSharedPtr<FJsonObject> PrintNodeParams = MakeShared<FJsonObject>();
	PrintNodeParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	AddPrintParams->SetObjectField(TEXT("params"), PrintNodeParams);

	FCortexCommandResult AddPrintResult = Router.Execute(TEXT("graph.add_node"), AddPrintParams);
	TestTrue(TEXT("add_node PrintString should succeed"), AddPrintResult.bSuccess);

	FString PrintNodeId;
	if (AddPrintResult.bSuccess && AddPrintResult.Data.IsValid())
	{
		AddPrintResult.Data->TryGetStringField(TEXT("node_id"), PrintNodeId);
	}

	// Test: Set InString pin to "Hello World"
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), PrintNodeId);
		Params->SetStringField(TEXT("pin_name"), TEXT("InString"));
		Params->SetStringField(TEXT("value"), TEXT("Hello World"));

		FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestTrue(TEXT("set_pin_value InString should succeed"), Result.bSuccess);
	}

	// Test: Missing asset_path
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("node_id"), NodeId);
		Params->SetStringField(TEXT("pin_name"), TEXT("Duration"));
		Params->SetStringField(TEXT("value"), TEXT("1.0"));

		FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestFalse(TEXT("set_pin_value without asset_path should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: Invalid pin name
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), NodeId);
		Params->SetStringField(TEXT("pin_name"), TEXT("NonExistentPin"));
		Params->SetStringField(TEXT("value"), TEXT("1.0"));

		FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestFalse(TEXT("set_pin_value with invalid pin should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be PIN_NOT_FOUND"), Result.ErrorCode, CortexErrorCodes::PinNotFound);
	}

	// Test: Try to set value on output pin (should fail)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), NodeId);
		Params->SetStringField(TEXT("pin_name"), TEXT("then"));
		Params->SetStringField(TEXT("value"), TEXT("test"));

		FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestFalse(TEXT("set_pin_value on output pin should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_OPERATION"), Result.ErrorCode, CortexErrorCodes::InvalidOperation);
	}

	// Test: expected_fingerprint is enforced on legacy value writes
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), NodeId);
		Params->SetStringField(TEXT("pin_name"), TEXT("Duration"));
		Params->SetStringField(TEXT("value"), TEXT("2.0"));

		TSharedPtr<FJsonObject> StaleFingerprint = MakeShared<FJsonObject>();
		StaleFingerprint->SetStringField(TEXT("package_saved_hash"), TEXT("stale"));
		StaleFingerprint->SetBoolField(TEXT("is_dirty"), false);
		StaleFingerprint->SetStringField(TEXT("dirty_epoch"), TEXT("0"));
		StaleFingerprint->SetBoolField(TEXT("not_ready"), false);
		Params->SetObjectField(TEXT("expected_fingerprint"), StaleFingerprint);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestFalse(TEXT("stale expected_fingerprint should fail before value write"), Result.bSuccess);
		TestEqual(TEXT("Error should be STALE_PRECONDITION"), Result.ErrorCode, CortexErrorCodes::StalePrecondition);
	}

	// Test: value and text are mutually exclusive
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), PrintNodeId);
		Params->SetStringField(TEXT("pin_name"), TEXT("InString"));
		Params->SetStringField(TEXT("value"), TEXT("Hello"));
		TSharedPtr<FJsonObject> Text = MakeShared<FJsonObject>();
		Text->SetStringField(TEXT("type"), TEXT("FText"));
		Text->SetStringField(TEXT("source_kind"), TEXT("literal"));
		Text->SetStringField(TEXT("value"), TEXT("Hello"));
		Params->SetObjectField(TEXT("text"), Text);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestFalse(TEXT("value plus text should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_OPERATION"), Result.ErrorCode, CortexErrorCodes::InvalidOperation);
	}

	// Test: structured text on non-text pin fails
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), NodeId);
		Params->SetStringField(TEXT("pin_name"), TEXT("Duration"));
		TSharedPtr<FJsonObject> Text = MakeShared<FJsonObject>();
		Text->SetStringField(TEXT("type"), TEXT("FText"));
		Text->SetStringField(TEXT("source_kind"), TEXT("literal"));
		Text->SetStringField(TEXT("value"), TEXT("Not duration"));
		Params->SetObjectField(TEXT("text"), Text);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestFalse(TEXT("structured text on float pin should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be TYPE_MISMATCH"), Result.ErrorCode, CortexErrorCodes::TypeMismatch);
	}

	CortexTest::Retire(TestBP);

	return true;
}

// The engine schema owns pin-default validity: a value it refuses must never be written, and a
// Blueprint path that does not resolve is BLUEPRINT_NOT_FOUND in Graph as it is in Blueprint/UMG.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphSetPinValueInvalidDefaultTest,
	"Cortex.Graph.SetPinValue.InvalidDefaultValue",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexGraphSetPinValueInvalidDefaultTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	UPackage* TestPackage = CreatePackage(*FString::Printf(
		TEXT("/Game/Temp/CortexGraphSetPinValueInvalid_%s"), *Suffix));
	TestPackage->SetPackageFlags(PKG_PlayInEditor);

	UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(),
		TestPackage,
		FName(*FString::Printf(TEXT("BP_SetPinValueInvalid_%s"), *Suffix)),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass());
	TestNotNull(TEXT("Test Blueprint should be created"), TestBP);
	if (TestBP == nullptr)
	{
		return false;
	}

	const FString AssetPath = TestBP->GetPathName();

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"),
		MakeShared<FCortexGraphCommandHandler>());

	// Delay's Duration input is a real (float) pin with a default value widget.
	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), AssetPath);
	AddParams->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
	TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
	NodeParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.Delay"));
	AddParams->SetObjectField(TEXT("params"), NodeParams);

	const FCortexCommandResult AddResult = Router.Execute(TEXT("graph.add_node"), AddParams);
	TestTrue(TEXT("add_node should succeed"), AddResult.bSuccess);

	FString NodeId;
	if (AddResult.bSuccess && AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}
	TestFalse(TEXT("Should have node_id"), NodeId.IsEmpty());
	if (NodeId.IsEmpty())
	{
		CortexTest::Retire(TestBP);
		return false;
	}

	const auto ReadDurationDefault = [&Router, &AssetPath, &NodeId](FString& OutValue) -> bool
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), NodeId);

		const FCortexCommandResult Result = Router.Execute(TEXT("graph.get_subgraph"), Params);
		if (!Result.bSuccess || !Result.Data.IsValid())
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* Pins = nullptr;
		if (!Result.Data->TryGetArrayField(TEXT("pins"), Pins))
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& PinValue : *Pins)
		{
			const TSharedPtr<FJsonObject>* PinObj = nullptr;
			if (!PinValue->TryGetObject(PinObj) || PinObj == nullptr)
			{
				continue;
			}

			FString PinName;
			if ((*PinObj)->TryGetStringField(TEXT("name"), PinName) && PinName == TEXT("Duration"))
			{
				(*PinObj)->TryGetStringField(TEXT("default_value"), OutValue);
				return true;
			}
		}

		return false;
	};

	// A valid real default is accepted and stored.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), NodeId);
		Params->SetStringField(TEXT("pin_name"), TEXT("Duration"));
		Params->SetStringField(TEXT("value"), TEXT("5.0"));

		const FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestTrue(TEXT("a valid real default is accepted"), Result.bSuccess);

		FString CurrentValue;
		TestTrue(TEXT("Duration default is readable before the refusal"), ReadDurationDefault(CurrentValue));
		TestEqual(TEXT("valid default is stored as 5.0"), CurrentValue, FString(TEXT("5.0")));
	}

	// "abc" is refused by the engine schema before the write, so the default never changes.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), NodeId);
		Params->SetStringField(TEXT("pin_name"), TEXT("Duration"));
		Params->SetStringField(TEXT("value"), TEXT("abc"));

		const FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestFalse(TEXT("a non-numeric real default is refused"), Result.bSuccess);
		TestEqual(TEXT("refusal uses INVALID_VALUE"), Result.ErrorCode, CortexErrorCodes::InvalidValue);
		TestFalse(TEXT("refusal carries the schema message"), Result.ErrorMessage.IsEmpty());

		FString CurrentValue;
		TestTrue(TEXT("Duration default is readable after the refusal"), ReadDurationDefault(CurrentValue));
		TestEqual(TEXT("refused value leaves the pin default unchanged"), CurrentValue, FString(TEXT("5.0")));
	}

	// The refused write does not poison the pin: a later valid value still applies.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_id"), NodeId);
		Params->SetStringField(TEXT("pin_name"), TEXT("Duration"));
		Params->SetStringField(TEXT("value"), TEXT("2.5"));

		const FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestTrue(TEXT("a valid real default is accepted after a refusal"), Result.bSuccess);

		FString CurrentValue;
		TestTrue(TEXT("Duration default is readable after the valid write"), ReadDurationDefault(CurrentValue));
		TestEqual(TEXT("valid default replaces the refused write"), CurrentValue, FString(TEXT("2.5")));
	}

	// Rule 2: an unresolved Blueprint path is BLUEPRINT_NOT_FOUND, not ASSET_NOT_FOUND.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), FString::Printf(
			TEXT("/Game/Temp/CortexGraphSetPinValueMissing_%s/BP_Missing_%s"), *Suffix, *Suffix));
		Params->SetStringField(TEXT("node_id"), TEXT("00000000-0000-0000-0000-000000000000"));
		Params->SetStringField(TEXT("pin_name"), TEXT("Duration"));
		Params->SetStringField(TEXT("value"), TEXT("1.0"));

		const FCortexCommandResult Result = Router.Execute(TEXT("graph.set_pin_value"), Params);
		TestFalse(TEXT("a missing Blueprint is refused"), Result.bSuccess);
		TestEqual(TEXT("missing Blueprint uses BLUEPRINT_NOT_FOUND"),
			Result.ErrorCode, CortexErrorCodes::BlueprintNotFound);
	}

	CortexTest::Retire(TestBP);
	return true;
}
