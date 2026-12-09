#include "Misc/AutomationTest.h"
#include "CortexBPCommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexAssetMutationGuard.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Containers/Ticker.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/Blueprint.h"
#include "Engine/World.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "EdGraph/EdGraph.h"
#include "K2Node_CallFunction.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "GameFramework/Actor.h"
#include "Misc/Guid.h"
#include "UObject/UObjectIterator.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "BlueprintEditorSettings.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/SavePackage.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPCompileTest,
	"Cortex.Blueprint.Compile.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPCompileTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;

	// Test: compile pre-built BP_SimpleActor (already clean, should succeed).
	// Cortex.Blueprint.ContentSetup creates it but sorts after this test, so a host without it skips this block.
	if (!FPackageName::DoesPackageExist(TEXT("/Game/Blueprints/BP_SimpleActor")))
	{
		AddInfo(TEXT("BP_SimpleActor not available in this project (run Cortex.Blueprint.ContentSetup) - skipping the pre-built compile block"));
	}
	else
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"),
			TEXT("/Game/Blueprints/BP_SimpleActor"));

		FCortexCommandResult Result = Handler.Execute(TEXT("compile"), Params);
		TestTrue(TEXT("compile should succeed"), Result.bSuccess);
		if (TestTrue(TEXT("data should exist"), Result.Data.IsValid()))
		{
			FString CompileStatus;
			double ErrorCount = -1;
			double WarningCount = -1;
			const TArray<TSharedPtr<FJsonValue>>* Diagnostics = nullptr;

			TestTrue(TEXT("compile_status exists"),
				Result.Data->TryGetStringField(TEXT("compile_status"), CompileStatus));
			TestEqual(TEXT("compile_status should be success"), CompileStatus, TEXT("success"));
			TestTrue(TEXT("error_count exists"),
				Result.Data->TryGetNumberField(TEXT("error_count"), ErrorCount));
			TestTrue(TEXT("warning_count exists"),
				Result.Data->TryGetNumberField(TEXT("warning_count"), WarningCount));
			TestEqual(TEXT("error_count should be 0"), ErrorCount, 0.0);
			TestEqual(TEXT("warning_count should be 0"), WarningCount, 0.0);
			TestTrue(TEXT("diagnostics array exists"),
				Result.Data->TryGetArrayField(TEXT("diagnostics"), Diagnostics));
			TestEqual(TEXT("diagnostics should be empty"), Diagnostics ? Diagnostics->Num() : -1, 0);
		}
	}

	// The Level Script cases load /Game/Maps/TestMap when it is not the editor world; the editor initializes
	// that inactive world on load and the test cleans it up below.
	const bool bTestMapWasLoaded = FindPackage(nullptr, TEXT("/Game/Maps/TestMap")) != nullptr;

	// Test: compile with missing asset_path
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		FCortexCommandResult Result = Handler.Execute(TEXT("compile"), Params);
		TestFalse(TEXT("compile without asset_path should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_FIELD"),
			Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: items and asset_path are mutually exclusive; batch items name target
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TEXT("/Game/Blueprints/BP_SimpleActor"));
		TArray<TSharedPtr<FJsonValue>> Items;
		TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("target"), TEXT("/Game/Blueprints/BP_SimpleActor"));
		Items.Add(MakeShared<FJsonValueObject>(Item));
		Params->SetArrayField(TEXT("items"), Items);
		const FCortexCommandResult Result = Handler.Execute(TEXT("compile"), Params);
		TestFalse(TEXT("compile with both items and asset_path should fail"), Result.bSuccess);
		TestEqual(TEXT("mixed modes are INVALID_FIELD"),
			Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: compile non-existent Blueprint
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TEXT("/Game/NonExistent/BP_Fake"));
		FCortexCommandResult Result = Handler.Execute(TEXT("compile"), Params);
		TestFalse(TEXT("compile non-existent should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be BLUEPRINT_NOT_FOUND"),
			Result.ErrorCode, CortexErrorCodes::BlueprintNotFound);
	}

	// Test: compile read-only mounted root rejects before loading
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TEXT("/Engine/BasicShapes/Cube"));
		FCortexCommandResult Result = Handler.Execute(TEXT("compile"), Params);
		TestFalse(TEXT("compile read-only mounted root should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_FIELD"),
			Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: compile supported Level Script Blueprint synthetic path
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TEXT("__level_bp__:/Game/Maps/TestMap"));
		FCortexCommandResult Result = Handler.Execute(TEXT("compile"), Params);
		if (!Result.bSuccess)
		{
			AddInfo(FString::Printf(
				TEXT("Level BP compile failed with %s: %s"),
				*Result.ErrorCode,
				*Result.ErrorMessage));
		}
		TestTrue(TEXT("compile level script Blueprint should succeed"), Result.bSuccess);
		TestTrue(TEXT("level BP compile data should exist"), Result.Data.IsValid());
		if (Result.Data.IsValid())
		{
			FString CompileStatus;
			TestTrue(TEXT("level BP compile_status exists"),
				Result.Data->TryGetStringField(TEXT("compile_status"), CompileStatus));
			TestTrue(TEXT("level BP compile status should be non-error"),
				CompileStatus == TEXT("success") || CompileStatus == TEXT("warning"));
		}
	}

	// Test: relative Level Script Blueprint synthetic paths default to /Game
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TEXT("__level_bp__:Maps/TestMap"));
		FCortexCommandResult Result = Handler.Execute(TEXT("compile"), Params);
		if (!Result.bSuccess)
		{
			AddInfo(FString::Printf(
				TEXT("Relative Level BP compile failed with %s: %s"),
				*Result.ErrorCode,
				*Result.ErrorMessage));
		}
		TestTrue(TEXT("compile relative level script Blueprint should succeed"), Result.bSuccess);
	}

	// Test: compile Level Script Blueprint synthetic path still rejects read-only roots
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TEXT("__level_bp__:/Engine/Maps/Entry"));
		FCortexCommandResult Result = Handler.Execute(TEXT("compile"), Params);
		TestFalse(TEXT("compile read-only level script Blueprint should fail"), Result.bSuccess);
		TestEqual(TEXT("read-only level BP compile error should be INVALID_FIELD"),
			Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: batch compile preflight supports Level Script Blueprint synthetic path
	{
		TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("target"), TEXT("__level_bp__:/Game/Maps/TestMap"));
		Item->SetObjectField(TEXT("expected_fingerprint"), MakeShared<FJsonObject>());

		TArray<TSharedPtr<FJsonValue>> Items;
		Items.Add(MakeShared<FJsonValueObject>(Item));

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetArrayField(TEXT("items"), Items);

		FCortexCommandResult Result = Handler.Execute(TEXT("compile"), Params);
		TestFalse(TEXT("batch compile level script Blueprint stale preflight should fail"), Result.bSuccess);
		TestEqual(TEXT("batch compile level BP stale preflight error"),
			Result.ErrorCode, CortexErrorCodes::StalePrecondition);
		TestTrue(TEXT("batch compile level BP error details should exist"), Result.ErrorDetails.IsValid());
		if (Result.ErrorDetails.IsValid())
		{
			TestEqual(TEXT("batch compile level BP status"),
				Result.ErrorDetails->GetStringField(TEXT("status")), TEXT("preflight_failed"));
		}
	}

	// Test: batch compile preflight rejects read-only mounted root before loading
	{
		TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("target"), TEXT("/Engine/BasicShapes/Cube"));

		TArray<TSharedPtr<FJsonValue>> Items;
		Items.Add(MakeShared<FJsonValueObject>(Item));

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetArrayField(TEXT("items"), Items);

		FCortexCommandResult Result = Handler.Execute(TEXT("compile"), Params);
		TestFalse(TEXT("batch compile read-only mounted root should fail"), Result.bSuccess);
		TestEqual(TEXT("Batch error should be INVALID_FIELD"),
			Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// A loaded inactive world left initialized makes a later GC destroy its LandscapeSubsystem first and fire
	// "destroyed while still initialized" (WorldSubsystem.cpp). Clean it up the way UEditorEngine::PreExit does.
	if (!bTestMapWasLoaded)
	{
		UPackage* MapPackage = FindPackage(nullptr, TEXT("/Game/Maps/TestMap"));
		UWorld* World = MapPackage ? UWorld::FindWorldInPackage(MapPackage) : nullptr;
		if (World && World->WorldType == EWorldType::Inactive && World->IsInitialized())
		{
			World->ClearWorldComponents();
			World->CleanupWorld();
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPBlockedMutationDispatchTest,
	"Cortex.Blueprint.Compile.BlockedMutationDispatch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPBlockedMutationDispatchTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = CreatePackage(TEXT("/Game/Blueprints/BP"));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), Package, FName("BP"), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	TestNotNull(TEXT("blocked Blueprint fixture created"), Blueprint);
	if (!Blueprint) return false;
	Package->SetDirtyFlag(false);
	FCortexAssetMutationGuard::Block(Blueprint, TEXT("forced recovery verification failure"));
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TEXT("Blueprints/BP.BP"));
	FCortexBPCommandHandler Handler;
	const FCortexCommandResult CompileResult = Handler.Execute(TEXT("compile"), Params);
	const FCortexCommandResult SaveResult = Handler.Execute(TEXT("save"), Params);
	TestFalse(TEXT("relative alias compile refuses canonical blocked asset before load side effects"), CompileResult.bSuccess);
	TestEqual(TEXT("relative alias compile refusal is guard-specific"), CompileResult.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestTrue(TEXT("relative alias compile refusal identifies blocked asset"), CompileResult.ErrorMessage.Contains(TEXT("Asset is blocked after failed recovery")));
	TestFalse(TEXT("relative alias save refuses canonical blocked asset before load side effects"), SaveResult.bSuccess);
	TestEqual(TEXT("relative alias save refusal is guard-specific"), SaveResult.ErrorCode, CortexErrorCodes::InvalidOperation);
	TSharedPtr<FJsonObject> DefaultsParams = MakeShared<FJsonObject>();
	DefaultsParams->SetStringField(TEXT("blueprint_path"), TEXT("Blueprints/BP.BP"));
	TSharedPtr<FJsonObject> Properties = MakeShared<FJsonObject>();
	Properties->SetNumberField(TEXT("InitialLifeSpan"), 12.0);
	DefaultsParams->SetObjectField(TEXT("properties"), Properties);
	const FCortexCommandResult DefaultsResult = Handler.Execute(TEXT("set_class_defaults"), DefaultsParams);
	TestFalse(TEXT("blueprint_path alias blocks class defaults before side effects"), DefaultsResult.bSuccess);
	TestEqual(TEXT("blueprint_path refusal is guard-specific"), DefaultsResult.ErrorCode, CortexErrorCodes::InvalidOperation);
	bool bBlockedSaved = true;
	TestTrue(TEXT("blocked class defaults refusal reports saved"),
		DefaultsResult.ErrorDetails.IsValid() && DefaultsResult.ErrorDetails->TryGetBoolField(TEXT("saved"), bBlockedSaved));
	TestFalse(TEXT("blocked class defaults refusal saved is false"), bBlockedSaved);
	TestFalse(TEXT("blocked alias dispatch leaves package clean"), Package->IsDirty());
	TestTrue(TEXT("relative alias read dispatch remains available"),
		Handler.Execute(TEXT("get_info"), Params).bSuccess);
	if (GEditor && GEditor->Trans)
	{
		GEditor->Trans->Reset(FText::FromString(TEXT("CortexBPBlockedMutationCleanup")));
	}
	if (Blueprint->IsRooted())
	{
		Blueprint->RemoveFromRoot();
	}
	Blueprint->ClearFlags(RF_Standalone);
	Blueprint->MarkAsGarbage();
	if (Package->IsRooted())
	{
		Package->RemoveFromRoot();
	}
	Package->ClearFlags(RF_Standalone);
	Package->MarkAsGarbage();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPCompileIgnoresSaveOnCompileTest,
	"Cortex.Blueprint.CompileIgnoresSaveOnCompile",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPCompileIgnoresSaveOnCompileTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString PackageName = TEXT("/Game/Temp/CortexBPTest_SaveOnCompile/BP_CompileSaveOnCompile_T230");
	const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
	IFileManager::Get().Delete(*Filename, false, true, true);
	UPackage* Package = CreatePackage(*PackageName);
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), Package, FName(TEXT("BP_CompileSaveOnCompile_T230")), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	TestNotNull(TEXT("fixture Blueprint created"), Blueprint);
	if (!Blueprint) return false;
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
	TestTrue(TEXT("baseline fixture saved to disk"), UPackage::SavePackage(Package, Blueprint, *Filename, SaveArgs));
	TArray<uint8> BaselineBytes;
	FFileHelper::LoadFileToArray(BaselineBytes, *Filename);
	TestTrue(TEXT("baseline file exists"), BaselineBytes.Num() > 0);
	FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
	TestTrue(TEXT("fixture package is dirty before compile"), Package->IsDirty());

	int32 SaveEvents = 0;
	const FDelegateHandle SaveHandle = UPackage::PackageSavedWithContextEvent.AddLambda(
		[&SaveEvents](const FString&, UPackage*, FObjectPostSaveContext) { ++SaveEvents; });
	{
		UBlueprintEditorSettings* Settings = GetMutableDefault<UBlueprintEditorSettings>();
		TGuardValue<TEnumAsByte<ESaveOnCompile>> SaveOnCompileGuard(Settings->SaveOnCompile, SoC_Always);
		// Unattended runs cancel the engine's save prompt; the scripted route saves like an interactive editor.
		TGuardValue<bool> UnattendedScriptGuard(GIsRunningUnattendedScript, true);
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), PackageName);
		FCortexBPCommandHandler Handler;
		const FCortexCommandResult Result = Handler.Execute(TEXT("compile"), Params);
		TestTrue(FString::Printf(TEXT("compile succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
	}
	UPackage::PackageSavedWithContextEvent.Remove(SaveHandle);

	TestEqual(TEXT("compile under Save on Compile performs zero engine save events"), SaveEvents, 0);
	TestTrue(TEXT("compile under Save on Compile leaves the package dirty"), Package->IsDirty());
	TArray<uint8> AfterBytes;
	FFileHelper::LoadFileToArray(AfterBytes, *Filename);
	TestTrue(TEXT("compile under Save on Compile keeps the file bytes identical"),
		AfterBytes.Num() == BaselineBytes.Num()
		&& FMemory::Memcmp(AfterBytes.GetData(), BaselineBytes.GetData(), BaselineBytes.Num()) == 0);

	if (GEditor && GEditor->Trans)
	{
		GEditor->Trans->Reset(FText::FromString(TEXT("CortexBPCompileSaveOnCompileCleanup")));
	}
	Blueprint->ClearFlags(RF_Public | RF_Standalone);
	Blueprint->MarkAsGarbage();
	Package->ClearFlags(RF_Standalone);
	Package->MarkAsGarbage();
	IFileManager::Get().Delete(*Filename, false, true, true);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPCompileWarningContractTest,
	"Cortex.Blueprint.CompileWarningContract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPCompileWarningContractTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;
	const FString UniqueSuffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString BlueprintName = FString::Printf(TEXT("BP_CompileWarn_%s"), *UniqueSuffix);
	const FString BlueprintDir = FString::Printf(TEXT("/Game/Temp/CortexBPTest_CompileWarn_%s"), *UniqueSuffix);
	const FString BlueprintPath = FString::Printf(TEXT("%s/%s"), *BlueprintDir, *BlueprintName);
	auto CleanupBlueprint = [&]()
	{
		UObject* CreatedBP = LoadObject<UBlueprint>(nullptr, *BlueprintPath);
		if (CreatedBP)
		{
			CreatedBP->MarkAsGarbage();
		}
	};

	{
		TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
		CreateParams->SetStringField(TEXT("name"), BlueprintName);
		CreateParams->SetStringField(TEXT("path"), BlueprintDir);
		CreateParams->SetStringField(TEXT("type"), TEXT("Actor"));
		FCortexCommandResult CreateResult = Handler.Execute(TEXT("create"), CreateParams);
		TestTrue(TEXT("Setup: create should succeed"), CreateResult.bSuccess);
	}

	UBlueprint* TestBP = LoadObject<UBlueprint>(nullptr, *BlueprintPath);
	TestNotNull(TEXT("Blueprint should exist"), TestBP);
	if (!TestBP || TestBP->UbergraphPages.Num() == 0)
	{
		CleanupBlueprint();
		return true;
	}

	UEdGraph* EventGraph = TestBP->UbergraphPages[0];

	TArray<UFunction*> DeprecatedCallableFunctions;
	for (TObjectIterator<UFunction> It; It; ++It)
	{
		UFunction* Function = *It;
		if (!Function
			|| Function->HasAnyFlags(RF_MirroredGarbage | RF_NewerVersionExists)
			|| !IsValid(Function)
			|| !Function->HasAllFunctionFlags(FUNC_BlueprintCallable | FUNC_Static)
			|| !Function->HasMetaData(TEXT("DeprecatedFunction")))
		{
			continue;
		}

		UClass* OwnerClass = Function->GetOwnerClass();
		if (!OwnerClass
			|| OwnerClass->HasAnyFlags(RF_MirroredGarbage | RF_NewerVersionExists)
			|| !IsValid(OwnerClass)
			|| !OwnerClass->IsNative()
			|| !OwnerClass->IsChildOf(UBlueprintFunctionLibrary::StaticClass()))
		{
			continue;
		}

		DeprecatedCallableFunctions.Add(Function);
	}

	for (TObjectIterator<UFunction> It; It; ++It)
	{
		UFunction* Function = *It;
		if (!Function
			|| Function->HasAnyFlags(RF_MirroredGarbage | RF_NewerVersionExists)
			|| !IsValid(Function)
			|| !Function->HasAllFunctionFlags(FUNC_BlueprintCallable)
			|| Function->HasAnyFunctionFlags(FUNC_Static)
			|| !Function->HasMetaData(TEXT("DeprecatedFunction")))
		{
			continue;
		}

		UClass* OwnerClass = Function->GetOwnerClass();
		if (!OwnerClass
			|| OwnerClass->HasAnyFlags(RF_MirroredGarbage | RF_NewerVersionExists)
			|| !IsValid(OwnerClass)
			|| !OwnerClass->IsNative()
			|| !OwnerClass->IsChildOf(AActor::StaticClass()))
		{
			continue;
		}

		DeprecatedCallableFunctions.AddUnique(Function);
	}

	DeprecatedCallableFunctions.Sort([](const UFunction& A, const UFunction& B)
	{
		return A.GetPathName() < B.GetPathName();
	});

	TSharedPtr<FJsonObject> CompileParams = MakeShared<FJsonObject>();
	CompileParams->SetStringField(TEXT("asset_path"), BlueprintPath);

	FCortexCommandResult WarningResult;
	bool bFoundWarningCase = false;
	const int32 MaxAttempts = DeprecatedCallableFunctions.Num();
	for (int32 Index = 0; Index < MaxAttempts; ++Index)
	{
		UFunction* Candidate = DeprecatedCallableFunctions[Index];
		UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(EventGraph);
		Node->CreateNewGuid();
		Node->SetFromFunction(Candidate);
		EventGraph->AddNode(Node, false, false);
		Node->AllocateDefaultPins();
		FBlueprintEditorUtils::MarkBlueprintAsModified(TestBP);

		FCortexCommandResult Result = Handler.Execute(TEXT("compile"), CompileParams);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			FString CompileStatus;
			double ErrorCount = -1;
			double WarningCount = -1;
			if (Result.Data->TryGetStringField(TEXT("compile_status"), CompileStatus)
				&& Result.Data->TryGetNumberField(TEXT("error_count"), ErrorCount)
				&& Result.Data->TryGetNumberField(TEXT("warning_count"), WarningCount)
				&& CompileStatus == TEXT("warning")
				&& ErrorCount == 0.0
				&& WarningCount > 0.0)
			{
				WarningResult = Result;
				bFoundWarningCase = true;
				break;
			}
		}

		EventGraph->RemoveNode(Node);
		Node->MarkAsGarbage();
		FBlueprintEditorUtils::MarkBlueprintAsModified(TestBP);
		FTSTicker::GetCoreTicker().Tick(0.0f);
	}

	if (!bFoundWarningCase)
	{
		AddInfo(TEXT("Skipping warning-path contract check: no deprecated callable produced compile warnings in this runtime."));
		CleanupBlueprint();
		return true;
	}

	FString CompileStatus;
	double ErrorCount = -1;
	double WarningCount = -1;
	const TArray<TSharedPtr<FJsonValue>>* Diagnostics = nullptr;

	TestTrue(TEXT("compile should succeed on warning path"), WarningResult.bSuccess);
	TestTrue(TEXT("warning payload should exist"), WarningResult.Data.IsValid());
	TestTrue(TEXT("compile_status exists"),
		WarningResult.Data->TryGetStringField(TEXT("compile_status"), CompileStatus));
	TestEqual(TEXT("compile_status should be warning"), CompileStatus, TEXT("warning"));
	TestTrue(TEXT("error_count exists"),
		WarningResult.Data->TryGetNumberField(TEXT("error_count"), ErrorCount));
	TestTrue(TEXT("warning_count exists"),
		WarningResult.Data->TryGetNumberField(TEXT("warning_count"), WarningCount));
	TestEqual(TEXT("error_count should be 0"), ErrorCount, 0.0);
	TestTrue(TEXT("warning_count should be > 0"), WarningCount > 0.0);
	TestTrue(TEXT("diagnostics exists"),
		WarningResult.Data->TryGetArrayField(TEXT("diagnostics"), Diagnostics));
	TestTrue(TEXT("diagnostics should contain at least one warning"),
		Diagnostics && Diagnostics->Num() > 0);

	bool bFoundWarningSeverity = false;
	if (Diagnostics)
	{
		for (const TSharedPtr<FJsonValue>& Value : *Diagnostics)
		{
			const TSharedPtr<FJsonObject> Diag = Value.IsValid() ? Value->AsObject() : nullptr;
			if (!Diag.IsValid())
			{
				continue;
			}

			FString Severity;
			if (Diag->TryGetStringField(TEXT("severity"), Severity)
				&& Severity == TEXT("warning"))
			{
				bFoundWarningSeverity = true;
				break;
			}
		}
	}
	TestTrue(TEXT("at least one diagnostic should be warning"), bFoundWarningSeverity);

	CleanupBlueprint();

	return true;
}
