// Issue 385: one undo entry per labeled batch and the core.undo escape hatch.

#include "Misc/AutomationTest.h"

#include "CortexCommandRouter.h"
#include "CortexCoreCommandHandler.h"
#include "CortexObjectCommandHandler.h"
#include "CortexObjectPropertyOpsTestTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Editor/TransBuffer.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace
{
	const TCHAR* Undo385Label = TEXT("Cortex: Compose Test \"Undo385\"");

	UCortexObjectTestDataAsset* CreateUndo385Asset(UPackage*& OutPackage)
	{
		const FString Name = TEXT("DA_Undo385_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
		OutPackage = CreatePackage(*(TEXT("/Temp/") + Name));
		return NewObject<UCortexObjectTestDataAsset>(
			OutPackage, *Name, RF_Public | RF_Standalone | RF_Transactional);
	}

	struct FUndo385Asset
	{
		UPackage* Package = nullptr;
		UCortexObjectTestDataAsset* Asset = nullptr;

		~FUndo385Asset()
		{
			if (Asset != nullptr)
			{
				Asset->MarkAsGarbage();
			}
			if (Package != nullptr)
			{
				Package->MarkAsGarbage();
			}
		}
	};

	TUniquePtr<FCortexCommandRouter> MakeUndo385Router()
	{
		TUniquePtr<FCortexCommandRouter> Router = MakeUnique<FCortexCommandRouter>();
		Router->RegisterDomain(TEXT("core"), TEXT("Cortex Core"), TEXT("1.0.0"),
			MakeShared<FCortexCoreCommandHandler>(Router.Get()));
		Router->RegisterDomain(TEXT("object"), TEXT("Cortex Object"), TEXT("1.0.0"),
			MakeShared<FCortexObjectCommandHandler>());
		return Router;
	}

	TSharedPtr<FJsonObject> Undo385SetCommand(const UObject* Object, int32 Value)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("object_path"), Object->GetPathName());
		Params->SetStringField(TEXT("property_path"), TEXT("Scalar"));
		Params->SetNumberField(TEXT("value"), Value);

		TSharedPtr<FJsonObject> Command = MakeShared<FJsonObject>();
		Command->SetStringField(TEXT("command"), TEXT("object.set"));
		Command->SetObjectField(TEXT("params"), Params);
		return Command;
	}

	TSharedPtr<FJsonObject> Undo385BatchParams(const UObject* Object, int32 FirstValue, int32 SecondValue)
	{
		TArray<TSharedPtr<FJsonValue>> Commands;
		Commands.Add(MakeShared<FJsonValueObject>(Undo385SetCommand(Object, FirstValue)));
		Commands.Add(MakeShared<FJsonValueObject>(Undo385SetCommand(Object, SecondValue)));

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetArrayField(TEXT("commands"), Commands);
		Params->SetBoolField(TEXT("stop_on_error"), true);
		Params->SetStringField(TEXT("label"), Undo385Label);
		return Params;
	}

	TSharedPtr<FJsonObject> Undo385UndoParams(int32 Steps, bool bDryRun = false)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetNumberField(TEXT("steps"), Steps);
		Params->SetBoolField(TEXT("dry_run"), bDryRun);
		return Params;
	}

	int32 Undo385QueueLength()
	{
		return (GEditor != nullptr && GEditor->Trans != nullptr) ? GEditor->Trans->GetQueueLength() : 0;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUndoBatchLabelTest,
	"Cortex.Core.Batch.TransactionLabel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUndoBatchLabelTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	if (GEditor == nullptr || GEditor->Trans == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Undo385 label test setup")));

	UPackage* Package = nullptr;
	FUndo385Asset Fixture;
	Fixture.Asset = CreateUndo385Asset(Package);
	Fixture.Package = Package;
	const TUniquePtr<FCortexCommandRouter> Router = MakeUndo385Router();

	const int32 Before = Undo385QueueLength();
	const FCortexCommandResult Labeled = Router->Execute(TEXT("batch"), Undo385BatchParams(Fixture.Asset, 5, 9));
	TestTrue(TEXT("Labeled batch succeeds"), Labeled.bSuccess);
	TestEqual(TEXT("Two object edits are one undo entry"), Undo385QueueLength(), Before + 1);
	TestEqual(TEXT("The batch label is the undo entry title"),
		GEditor->GetTransactionName().ToString(), FString(Undo385Label));
	TestEqual(TEXT("Both steps applied in order"), Fixture.Asset->Scalar, 9);

	TSharedPtr<FJsonObject> UnlabeledParams = Undo385BatchParams(Fixture.Asset, 11, 12);
	UnlabeledParams->RemoveField(TEXT("label"));
	const FCortexCommandResult Unlabeled = Router->Execute(TEXT("batch"), UnlabeledParams);
	TestTrue(TEXT("Unlabeled batch succeeds"), Unlabeled.bSuccess);
	TestEqual(TEXT("Unlabeled batch is still one entry"), Undo385QueueLength(), Before + 2);
	TestTrue(TEXT("Unlabeled batch keeps the default title"),
		GEditor->GetTransactionName().ToString().StartsWith(TEXT("Cortex: Batch (")));

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Undo385 label test cleanup")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUndoCommandTest,
	"Cortex.Core.Undo.Command",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUndoCommandTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	if (GEditor == nullptr || GEditor->Trans == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Undo385 command test setup")));

	UPackage* Package = nullptr;
	FUndo385Asset Fixture;
	Fixture.Asset = CreateUndo385Asset(Package);
	Fixture.Package = Package;
	const TUniquePtr<FCortexCommandRouter> Router = MakeUndo385Router();

	TestTrue(TEXT("Labeled batch succeeds"),
		Router->Execute(TEXT("batch"), Undo385BatchParams(Fixture.Asset, 5, 9)).bSuccess);
	TestEqual(TEXT("Pre-undo value"), Fixture.Asset->Scalar, 9);
	const int32 QueueAfterBatch = Undo385QueueLength();

	const FCortexCommandResult UndoResult = Router->Execute(TEXT("core.undo"), Undo385UndoParams(1));
	TestTrue(TEXT("core.undo succeeds"), UndoResult.bSuccess);
	if (UndoResult.Data.IsValid())
	{
		double Undone = 0;
		bool bComplete = false;
		double Available = -1;
		bool bCanUndo = true;
		bool bCanRedo = false;
		UndoResult.Data->TryGetNumberField(TEXT("undone"), Undone);
		UndoResult.Data->TryGetBoolField(TEXT("complete"), bComplete);
		UndoResult.Data->TryGetNumberField(TEXT("available_steps"), Available);
		UndoResult.Data->TryGetBoolField(TEXT("can_undo"), bCanUndo);
		UndoResult.Data->TryGetBoolField(TEXT("can_redo"), bCanRedo);
		TestEqual(TEXT("One entry was undone"), static_cast<int32>(Undone), 1);
		TestTrue(TEXT("The requested step completed"), bComplete);
		TestEqual(TEXT("No undo entries remain"), static_cast<int32>(Available), 0);
		TestFalse(TEXT("Nothing left to undo"), bCanUndo);
		TestTrue(TEXT("Redo is available"), bCanRedo);

		const TArray<TSharedPtr<FJsonValue>>* Transactions = nullptr;
		TestTrue(TEXT("transactions array is reported"),
			UndoResult.Data->TryGetArrayField(TEXT("transactions"), Transactions) && Transactions != nullptr);
		if (Transactions != nullptr && Transactions->Num() == 1)
		{
			const TSharedPtr<FJsonObject>* Transaction = nullptr;
			FString Title;
			if ((*Transactions)[0]->TryGetObject(Transaction) && Transaction != nullptr)
			{
				(*Transaction)->TryGetStringField(TEXT("title"), Title);
			}
			TestEqual(TEXT("The undone title is the batch label"), Title, FString(Undo385Label));
		}
		else
		{
			AddError(TEXT("Expected exactly one undone transaction entry"));
		}
	}
	TestEqual(TEXT("Undo restores the pre-batch value"), Fixture.Asset->Scalar, 1);
	TestEqual(TEXT("Undo keeps the entry in the redo history"), Undo385QueueLength(), QueueAfterBatch);

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Undo385 command test cleanup")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUndoRefusalsTest,
	"Cortex.Core.Undo.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUndoRefusalsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	if (GEditor == nullptr || GEditor->Trans == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Undo385 refusal test setup")));

	UPackage* Package = nullptr;
	FUndo385Asset Fixture;
	Fixture.Asset = CreateUndo385Asset(Package);
	Fixture.Package = Package;
	const TUniquePtr<FCortexCommandRouter> Router = MakeUndo385Router();

	const FCortexCommandResult Empty = Router->Execute(TEXT("core.undo"), Undo385UndoParams(1));
	TestFalse(TEXT("Empty history refuses"), Empty.bSuccess);
	TestEqual(TEXT("Empty history refusal code"), Empty.ErrorCode, CortexErrorCodes::InvalidOperation);

	const FCortexCommandResult Zero = Router->Execute(TEXT("core.undo"), Undo385UndoParams(0));
	TestFalse(TEXT("steps=0 refuses"), Zero.bSuccess);
	TestEqual(TEXT("steps=0 refusal code"), Zero.ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> Fractional = Undo385UndoParams(1);
	Fractional->SetNumberField(TEXT("steps"), 1.5);
	const FCortexCommandResult FractionalResult = Router->Execute(TEXT("core.undo"), Fractional);
	TestFalse(TEXT("Fractional steps refuses"), FractionalResult.bSuccess);
	TestEqual(TEXT("Fractional steps refusal code"), FractionalResult.ErrorCode, CortexErrorCodes::InvalidField);

	TestTrue(TEXT("Batch succeeds"),
		Router->Execute(TEXT("batch"), Undo385BatchParams(Fixture.Asset, 4, 7)).bSuccess);

	// A mistyped dry_run must refuse, never silently perform the destructive path.
	TSharedPtr<FJsonObject> StringDryRun = Undo385UndoParams(1);
	StringDryRun->SetStringField(TEXT("dry_run"), TEXT("true"));
	const FCortexCommandResult StringDryRunResult = Router->Execute(TEXT("core.undo"), StringDryRun);
	TestFalse(TEXT("Non-boolean dry_run refuses"), StringDryRunResult.bSuccess);
	TestEqual(TEXT("Non-boolean dry_run refusal code"), StringDryRunResult.ErrorCode, CortexErrorCodes::InvalidField);
	TestEqual(TEXT("Non-boolean dry_run undoes nothing"), Fixture.Asset->Scalar, 7);

	GEditor->BeginTransaction(FText::FromString(TEXT("Undo385 open transaction")));
	const FCortexCommandResult During = Router->Execute(TEXT("core.undo"), Undo385UndoParams(1));
	GEditor->EndTransaction();
	TestFalse(TEXT("Undo refuses while a transaction is active"), During.bSuccess);
	TestEqual(TEXT("Active-transaction refusal code"), During.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("Refusal changes nothing"), Fixture.Asset->Scalar, 7);

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Undo385 refusal test cleanup")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUndoDryRunAndPartialTest,
	"Cortex.Core.Undo.DryRunAndPartial",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUndoDryRunAndPartialTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	if (GEditor == nullptr || GEditor->Trans == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Undo385 dry run test setup")));

	UPackage* Package = nullptr;
	FUndo385Asset Fixture;
	Fixture.Asset = CreateUndo385Asset(Package);
	Fixture.Package = Package;
	const TUniquePtr<FCortexCommandRouter> Router = MakeUndo385Router();

	TSharedPtr<FJsonObject> First = Undo385BatchParams(Fixture.Asset, 10, 20);
	First->SetStringField(TEXT("label"), TEXT("Undo385: first"));
	TSharedPtr<FJsonObject> Second = Undo385BatchParams(Fixture.Asset, 30, 40);
	Second->SetStringField(TEXT("label"), TEXT("Undo385: second"));
	TestTrue(TEXT("First batch succeeds"), Router->Execute(TEXT("batch"), First).bSuccess);
	TestTrue(TEXT("Second batch succeeds"), Router->Execute(TEXT("batch"), Second).bSuccess);
	TestEqual(TEXT("Both batches applied"), Fixture.Asset->Scalar, 40);

	const FCortexCommandResult DryRun = Router->Execute(TEXT("core.undo"), Undo385UndoParams(2, true));
	TestTrue(TEXT("Dry run succeeds"), DryRun.bSuccess);
	TestEqual(TEXT("Dry run does not undo"), Fixture.Asset->Scalar, 40);
	if (DryRun.Data.IsValid())
	{
		double Undone = -1;
		double Available = -1;
		DryRun.Data->TryGetNumberField(TEXT("undone"), Undone);
		DryRun.Data->TryGetNumberField(TEXT("available_steps"), Available);
		TestEqual(TEXT("Dry run reports nothing undone"), static_cast<int32>(Undone), 0);
		TestEqual(TEXT("Dry run reports both available entries"), static_cast<int32>(Available), 2);

		const TArray<TSharedPtr<FJsonValue>>* Transactions = nullptr;
		if (TestTrue(TEXT("Dry run lists transactions"),
			DryRun.Data->TryGetArrayField(TEXT("transactions"), Transactions) && Transactions != nullptr)
			&& Transactions != nullptr && Transactions->Num() == 2)
		{
			FString Newest;
			FString Oldest;
			const TSharedPtr<FJsonObject>* Entry = nullptr;
			if ((*Transactions)[0]->TryGetObject(Entry) && Entry != nullptr)
			{
				(*Entry)->TryGetStringField(TEXT("title"), Newest);
			}
			if ((*Transactions)[1]->TryGetObject(Entry) && Entry != nullptr)
			{
				(*Entry)->TryGetStringField(TEXT("title"), Oldest);
			}
			TestEqual(TEXT("Newest entry is reported first"), Newest, FString(TEXT("Undo385: second")));
			TestEqual(TEXT("Older entry follows"), Oldest, FString(TEXT("Undo385: first")));
		}
		else
		{
			AddError(TEXT("Expected two dry-run transaction titles"));
		}
	}

	const FCortexCommandResult Partial = Router->Execute(TEXT("core.undo"), Undo385UndoParams(5));
	TestTrue(TEXT("Partial undo succeeds"), Partial.bSuccess);
	if (Partial.Data.IsValid())
	{
		double Undone = -1;
		bool bComplete = true;
		FString StoppedReason;
		Partial.Data->TryGetNumberField(TEXT("undone"), Undone);
		Partial.Data->TryGetBoolField(TEXT("complete"), bComplete);
		Partial.Data->TryGetStringField(TEXT("stopped_reason"), StoppedReason);
		TestEqual(TEXT("Partial undo reports the two available entries"), static_cast<int32>(Undone), 2);
		TestFalse(TEXT("Partial undo is not complete"), bComplete);
		TestEqual(TEXT("Partial undo names the stop reason"), StoppedReason, FString(TEXT("undo_history_exhausted")));
	}
	TestEqual(TEXT("Partial undo restores the initial value"), Fixture.Asset->Scalar, 1);

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Undo385 dry run test cleanup")));
	return true;
}
#endif
