#include "Misc/AutomationTest.h"

#include "CortexNiagaraTestUtils.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "NiagaraSystem.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	bool FindLocalInputValue(
		const TSharedPtr<FJsonObject>& Emitter,
		FString& OutModule,
		FString& OutInput,
		TSharedPtr<FJsonValue>& OutValue)
	{
		const TArray<TSharedPtr<FJsonValue>>* Stacks = nullptr;
		if (!Emitter.IsValid() || !Emitter->TryGetArrayField(TEXT("stacks"), Stacks) || Stacks == nullptr)
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& StackValue : *Stacks)
		{
			const TSharedPtr<FJsonObject> Stack = StackValue.IsValid() ? StackValue->AsObject() : nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Modules = nullptr;
			if (!Stack.IsValid() || !Stack->TryGetArrayField(TEXT("modules"), Modules) || Modules == nullptr)
			{
				continue;
			}
			for (const TSharedPtr<FJsonValue>& ModuleValue : *Modules)
			{
				const TSharedPtr<FJsonObject> Module = ModuleValue.IsValid() ? ModuleValue->AsObject() : nullptr;
				const TArray<TSharedPtr<FJsonValue>>* Inputs = nullptr;
				if (!Module.IsValid() || !Module->TryGetArrayField(TEXT("inputs"), Inputs) || Inputs == nullptr)
				{
					continue;
				}
				for (const TSharedPtr<FJsonValue>& InputValue : *Inputs)
				{
					const TSharedPtr<FJsonObject> Input = InputValue.IsValid() ? InputValue->AsObject() : nullptr;
					FString Mode;
					if (!Input.IsValid() || !Input->TryGetStringField(TEXT("mode"), Mode) || Mode != TEXT("local"))
					{
						continue;
					}
					const TSharedPtr<FJsonValue> Value = Input->TryGetField(TEXT("value"));
					if (!Value.IsValid())
					{
						continue;
					}
					Module->TryGetStringField(TEXT("name"), OutModule);
					Input->TryGetStringField(TEXT("name"), OutInput);
					OutValue = Value;
					return true;
				}
			}
		}
		return false;
	}

	TSharedPtr<FJsonObject> FirstEmitter(const TSharedPtr<FJsonObject>& SystemData)
	{
		const TArray<TSharedPtr<FJsonValue>>* Emitters = nullptr;
		if (!SystemData.IsValid() || !SystemData->TryGetArrayField(TEXT("emitters"), Emitters)
			|| Emitters == nullptr || Emitters->Num() == 0)
		{
			return nullptr;
		}
		return (*Emitters)[0].IsValid() ? (*Emitters)[0]->AsObject() : nullptr;
	}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraReadSystemInventoryTest,
	"Cortex.Niagara.Read.SystemInventory",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraReadSystemInventoryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const TSharedPtr<FJsonObject> SystemData = CortexNiagaraTest::ReadSystem(
		*this, Handler, CortexNiagaraTest::SystemTemplateFountain);
	if (!TestNotNull(TEXT("get_system returns data"), SystemData.Get()))
	{
		return false;
	}

	const int32 NumEmitters = SystemData->GetIntegerField(TEXT("num_emitters"));
	TestTrue(TEXT("the template has emitters"), NumEmitters > 0);

	const TArray<TSharedPtr<FJsonValue>>* UserParams = nullptr;
	TestTrue(TEXT("get_system reports user_params"),
		SystemData->TryGetArrayField(TEXT("user_params"), UserParams) && UserParams != nullptr);

	const TSharedPtr<FJsonObject>* Bounds = nullptr;
	TestTrue(TEXT("get_system reports bounds"),
		SystemData->TryGetObjectField(TEXT("bounds"), Bounds) && Bounds != nullptr);

	const TSharedPtr<FJsonObject> Emitter = FirstEmitter(SystemData);
	if (TestNotNull(TEXT("get_system reports the first emitter"), Emitter.Get()))
	{
		FString Module;
		FString Input;
		TSharedPtr<FJsonValue> Value;
		if (!FindLocalInputValue(Emitter, Module, Input, Value))
		{
			FString EmitterJson;
			TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
				TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&EmitterJson);
			FJsonSerializer::Serialize(Emitter.ToSharedRef(), Writer);
			AddInfo(FString::Printf(TEXT("first emitter json: %s"), *EmitterJson.Left(6000)));
		}
		TestTrue(
			TEXT("get_system lists a module input with a local value"),
			FindLocalInputValue(Emitter, Module, Input, Value));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraReadEmitterStacksTest,
	"Cortex.Niagara.Read.EmitterStacks",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraReadEmitterStacksTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const TSharedPtr<FJsonObject> SystemData = CortexNiagaraTest::ReadSystem(
		*this, Handler, CortexNiagaraTest::SystemTemplateFountain);
	const FString EmitterName = CortexNiagaraTest::FirstEmitterName(SystemData);
	if (!TestFalse(TEXT("the template has a first emitter"), EmitterName.IsEmpty()))
	{
		return false;
	}

	TSharedPtr<FJsonObject> Params = CortexNiagaraTest::ParamsWithPath(CortexNiagaraTest::SystemTemplateFountain);
	Params->SetStringField(TEXT("emitter"), EmitterName);
	FCortexCommandResult Result = CortexNiagaraTest::Run(Handler, TEXT("get_emitter"), Params);
	if (!TestTrue(*FString::Printf(TEXT("get_emitter succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* Stacks = nullptr;
	if (!TestTrue(TEXT("get_emitter reports stacks"),
		Result.Data->TryGetArrayField(TEXT("stacks"), Stacks) && Stacks != nullptr))
	{
		return false;
	}
	TestTrue(TEXT("the emitter has three or more stack groups"), Stacks->Num() >= 3);

	int32 ModuleCount = 0;
	for (const TSharedPtr<FJsonValue>& StackValue : *Stacks)
	{
		const TArray<TSharedPtr<FJsonValue>>* Modules = nullptr;
		if (StackValue.IsValid() && StackValue->AsObject()->TryGetArrayField(TEXT("modules"), Modules) && Modules != nullptr)
		{
			ModuleCount += Modules->Num();
		}
	}
	TestTrue(TEXT("the emitter stacks report modules"), ModuleCount > 0);

	TSharedPtr<FJsonObject> Filtered = CortexNiagaraTest::ParamsWithPath(CortexNiagaraTest::SystemTemplateFountain);
	Filtered->SetStringField(TEXT("emitter"), EmitterName);
	Filtered->SetStringField(TEXT("usage"), TEXT("emitter_update"));
	Result = CortexNiagaraTest::Run(Handler, TEXT("get_emitter"), Filtered);
	if (TestTrue(*FString::Printf(TEXT("filtered get_emitter succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		const TArray<TSharedPtr<FJsonValue>>* FilteredStacks = nullptr;
		if (TestTrue(TEXT("filtered get_emitter reports stacks"),
			Result.Data->TryGetArrayField(TEXT("stacks"), FilteredStacks) && FilteredStacks != nullptr))
		{
			TestEqual(TEXT("the usage filter returns exactly one stack"), FilteredStacks->Num(), 1);
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraReadCompileStateTest,
	"Cortex.Niagara.Read.CompileState",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraReadCompileStateTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const FCortexCommandResult Result = CortexNiagaraTest::Run(
		Handler, TEXT("get_compile_state"), CortexNiagaraTest::ParamsWithPath(CortexNiagaraTest::SystemTemplateFountain));
	if (!TestTrue(*FString::Printf(TEXT("get_compile_state succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* Scripts = nullptr;
	if (TestTrue(TEXT("get_compile_state reports scripts"),
		Result.Data->TryGetArrayField(TEXT("scripts"), Scripts) && Scripts != nullptr))
	{
		TestTrue(TEXT("the template reports at least one script"), Scripts->Num() > 0);
	}
	TestTrue(TEXT("get_compile_state reports requested"), Result.Data->HasField(TEXT("requested")));
	TestTrue(TEXT("get_compile_state reports an aggregate status"), Result.Data->HasField(TEXT("status")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraReadDoesNotRequestCompileTest,
	"Cortex.Niagara.Read.NoCompileRequest",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraReadDoesNotRequestCompileTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UNiagaraSystem* System = LoadObject<UNiagaraSystem>(nullptr, CortexNiagaraTest::SystemTemplateFountain);
	if (!TestNotNull(TEXT("the template system loads"), System))
	{
		return false;
	}

	System->WaitForCompilationComplete(true);
	TestFalse(TEXT("the template is not waiting for a compile after the wait"), System->NeedsRequestCompile());

	FCortexNiagaraCommandHandler Handler;
	CortexNiagaraTest::ReadSystem(*this, Handler, CortexNiagaraTest::SystemTemplateFountain);
	TestFalse(TEXT("get_system does not request a compile"), System->NeedsRequestCompile());

	const TSharedPtr<FJsonObject> SystemData = CortexNiagaraTest::ReadSystem(
		*this, Handler, CortexNiagaraTest::SystemTemplateFountain);
	const FString EmitterName = CortexNiagaraTest::FirstEmitterName(SystemData);
	if (!EmitterName.IsEmpty())
	{
		TSharedPtr<FJsonObject> Params = CortexNiagaraTest::ParamsWithPath(CortexNiagaraTest::SystemTemplateFountain);
		Params->SetStringField(TEXT("emitter"), EmitterName);
		CortexNiagaraTest::Run(Handler, TEXT("get_emitter"), Params);
		TestFalse(TEXT("get_emitter does not request a compile"), System->NeedsRequestCompile());
	}

	CortexNiagaraTest::Run(Handler, TEXT("get_compile_state"), CortexNiagaraTest::ParamsWithPath(CortexNiagaraTest::SystemTemplateFountain));
	TestFalse(TEXT("get_compile_state does not request a compile"), System->NeedsRequestCompile());
	return true;
}
