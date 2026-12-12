#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "CortexEngineCompat.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Modules/ModuleManager.h"

/**
 * Pins the published capability inventory against the live operation schema.
 *
 * `get_capabilities` and `core.get_operation_schema` both serialize FCortexCommandInfo declarations,
 * but through two different builders. This test compares the two serialized endpoints for every
 * registered command, so a future divergence in either builder (or a command published by only one
 * of them) fails here. The agent-facing `core.capabilities` index is projected from this same
 * capability document, so its required-param lists cannot drift from the live schema.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCapabilitiesSchemaDriftTest,
	"Cortex.Core.Capabilities.SchemaDrift",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

namespace
{
	struct FCapabilityContract
	{
		TArray<FString> Required;
		TArray<FString> All;
	};

	/** Per-command params split into required and complete names, both sorted for comparison. */
	void ReadCommandContract(const TSharedPtr<FJsonObject>& CommandObj, FCapabilityContract& OutContract)
	{
		const TArray<TSharedPtr<FJsonValue>>* Params = nullptr;
		if (CommandObj.IsValid() && CommandObj->TryGetArrayField(TEXT("params"), Params) && Params != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& ParamValue : *Params)
			{
				const TSharedPtr<FJsonObject>* ParamObj = nullptr;
				FString ParamName;
				if (ParamValue.IsValid() && ParamValue->TryGetObject(ParamObj) && ParamObj != nullptr
					&& (*ParamObj)->TryGetStringField(TEXT("name"), ParamName))
				{
					OutContract.All.Add(ParamName);
					bool bRequired = false;
					if ((*ParamObj)->TryGetBoolField(TEXT("required"), bRequired) && bRequired)
					{
						OutContract.Required.Add(ParamName);
					}
				}
			}
		}
		OutContract.Required.Sort();
		OutContract.All.Sort();
	}

	FString JoinNames(const TArray<FString>& Names)
	{
		return FString::Join(Names, TEXT(","));
	}
}

bool FCortexCapabilitiesSchemaDriftTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const TCHAR* DomainModules[] = {
		TEXT("CortexData"),
		TEXT("CortexEditor"),
		TEXT("CortexBlueprint"),
		TEXT("CortexMaterial"),
		TEXT("CortexLevel"),
		TEXT("CortexUMG"),
		TEXT("CortexQA"),
		TEXT("CortexReflect"),
		TEXT("CortexStateTree"),
		TEXT("CortexSequencer"),
	};
	for (const TCHAR* ModuleName : DomainModules)
	{
		FModuleManager::Get().LoadModule(ModuleName);
	}

	FCortexCoreModule& CoreModule =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"));
	FCortexCommandRouter& Router = CoreModule.GetCommandRouter();

	const FCortexCommandResult CapabilityResult =
		Router.Execute(TEXT("get_capabilities"), MakeShared<FJsonObject>());
	if (!TestTrue(TEXT("get_capabilities succeeds"), CapabilityResult.bSuccess) || !CapabilityResult.Data.IsValid())
	{
		return false;
	}

	const TSharedPtr<FJsonObject>* DomainsObj = nullptr;
	if (!TestTrue(TEXT("capabilities carry a domains object"),
			CapabilityResult.Data->TryGetObjectField(TEXT("domains"), DomainsObj) && DomainsObj != nullptr)
		|| DomainsObj == nullptr)
	{
		return false;
	}

	TMap<FString, FCapabilityContract> Expected;
	TArray<FString> Operations;
	for (const auto& DomainPair : (*DomainsObj)->Values)
	{
		const FString DomainName = CortexEngineCompat::JsonKeyToString(DomainPair.Key);
		const TSharedPtr<FJsonObject>* DomainObj = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Commands = nullptr;
		if (!DomainPair.Value.IsValid() || !DomainPair.Value->TryGetObject(DomainObj) || DomainObj == nullptr
			|| !(*DomainObj)->TryGetArrayField(TEXT("commands"), Commands) || Commands == nullptr)
		{
			AddError(FString::Printf(TEXT("capability domain has no command list: %s"), *DomainName));
			continue;
		}

		for (const TSharedPtr<FJsonValue>& CommandValue : *Commands)
		{
			const TSharedPtr<FJsonObject>* CommandObj = nullptr;
			FString CommandName;
			if (!CommandValue.IsValid() || !CommandValue->TryGetObject(CommandObj) || CommandObj == nullptr
				|| !(*CommandObj)->TryGetStringField(TEXT("name"), CommandName))
			{
				AddError(FString::Printf(TEXT("capability domain %s has an unnamed command"), *DomainName));
				continue;
			}

			const FString Operation = DomainName + TEXT(".") + CommandName;
			FCapabilityContract Contract;
			ReadCommandContract(*CommandObj, Contract);
			Expected.Add(Operation, MoveTemp(Contract));
			Operations.Add(Operation);
		}
	}

	if (!TestTrue(TEXT("the live editor publishes at least one command"), Operations.Num() > 0))
	{
		return false;
	}

	// The schema lookup is batched (200 entries max per call) so one command per call is not paid.
	constexpr int32 OperationsPerBatch = 100;
	TSet<FString> Seen;
	for (int32 BatchStart = 0; BatchStart < Operations.Num(); BatchStart += OperationsPerBatch)
	{
		TArray<TSharedPtr<FJsonValue>> BatchEntries;
		const int32 BatchEnd = FMath::Min(BatchStart + OperationsPerBatch, Operations.Num());
		BatchEntries.Reserve(BatchEnd - BatchStart);
		for (int32 Index = BatchStart; Index < BatchEnd; ++Index)
		{
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("operation"), Operations[Index]);
			BatchEntries.Add(MakeShared<FJsonValueObject>(Entry));
		}

		TSharedPtr<FJsonObject> SchemaParams = MakeShared<FJsonObject>();
		SchemaParams->SetArrayField(TEXT("operations"), BatchEntries);
		const FCortexCommandResult SchemaResult =
			Router.Execute(TEXT("core.get_operation_schema"), SchemaParams);
		if (!TestTrue(
				FString::Printf(TEXT("operation schema batch %d succeeds"), BatchStart / OperationsPerBatch),
				SchemaResult.bSuccess)
			|| !SchemaResult.Data.IsValid())
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		if (!TestTrue(
				FString::Printf(TEXT("operation schema batch %d returns entries"), BatchStart / OperationsPerBatch),
				SchemaResult.Data->TryGetArrayField(TEXT("operations"), Entries) && Entries != nullptr)
			|| Entries == nullptr)
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& EntryValue : *Entries)
		{
			const TSharedPtr<FJsonObject>* EntryObj = nullptr;
			FString Operation;
			if (!EntryValue.IsValid() || !EntryValue->TryGetObject(EntryObj) || EntryObj == nullptr
				|| !(*EntryObj)->TryGetStringField(TEXT("domain"), Operation))
			{
				AddError(TEXT("operation schema entry has no domain"));
				continue;
			}
			FString CommandName;
			(*EntryObj)->TryGetStringField(TEXT("command"), CommandName);
			Operation += TEXT(".") + CommandName;

			const TSharedPtr<FJsonObject>* ErrorObj = nullptr;
			if ((*EntryObj)->TryGetObjectField(TEXT("error"), ErrorObj) && ErrorObj != nullptr)
			{
				FString ErrorCode;
				(*ErrorObj)->TryGetStringField(TEXT("code"), ErrorCode);
				AddError(FString::Printf(
					TEXT("capability-advertised command has no live schema: %s (%s)"), *Operation, *ErrorCode));
				continue;
			}

			const FCapabilityContract* ExpectedContract = Expected.Find(Operation);
			if (ExpectedContract == nullptr)
			{
				AddError(FString::Printf(TEXT("live schema exposes an undeclared command: %s"), *Operation));
				continue;
			}
			Seen.Add(Operation);

			FCapabilityContract SchemaContract;
			ReadCommandContract(*EntryObj, SchemaContract);
			TestEqual(
				FString::Printf(TEXT("%s required params match the live schema"), *Operation),
				JoinNames(SchemaContract.Required),
				JoinNames(ExpectedContract->Required));
			TestEqual(
				FString::Printf(TEXT("%s published params match the live schema"), *Operation),
				JoinNames(SchemaContract.All),
				JoinNames(ExpectedContract->All));
		}
	}

	TestEqual(TEXT("every capability-advertised command has a live schema"), Seen.Num(), Expected.Num());
	return true;
}
