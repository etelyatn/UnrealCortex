#include "Misc/AutomationTest.h"

#include "CortexNiagaraTestUtils.h"
#include "Dom/JsonValue.h"
#include "NiagaraSystem.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	struct FCompileWaitState
	{
		FCortexCommandResult Result;
		bool bDone = false;
	};

	class FWaitForCompileLatentCommand : public IAutomationLatentCommand
	{
	public:
		FWaitForCompileLatentCommand(FAutomationTestBase* InTest, TSharedPtr<FCompileWaitState> InState, FString InAssetPath)
			: Test(InTest)
			, State(MoveTemp(InState))
			, AssetPath(MoveTemp(InAssetPath))
		{
		}

		virtual bool Update() override
		{
			++Frames;
			if (!State->bDone)
			{
				if (Frames > 1200)
				{
					Test->AddError(TEXT("niagara.compile deferred answer did not arrive"));
					return true;
				}
				return false;
			}

			Test->TestTrue(*FString::Printf(TEXT("deferred compile succeeds: %s"), *State->Result.ErrorMessage), State->Result.bSuccess);
			if (State->Result.bSuccess && State->Result.Data.IsValid())
			{
				const bool bTimedOut = State->Result.Data->GetBoolField(TEXT("timed_out"));
				Test->TestFalse(TEXT("the deferred compile completed instead of timing out"), bTimedOut);
				const TArray<TSharedPtr<FJsonValue>>* Scripts = nullptr;
				if (Test->TestTrue(TEXT("the deferred compile reports scripts"),
					State->Result.Data->TryGetArrayField(TEXT("scripts"), Scripts) && Scripts != nullptr))
				{
					Test->TestTrue(TEXT("the deferred compile reports at least one script"), Scripts->Num() > 0);
				}
			}
			CortexNiagaraTest::DeleteAsset(AssetPath);
			CortexNiagaraTest::DeleteFolder(AssetPath);
			return true;
		}

	private:
		FAutomationTestBase* Test = nullptr;
		TSharedPtr<FCompileWaitState> State;
		FString AssetPath;
		int32 Frames = 0;
	};

	bool FindAttributedEvent(
		const TSharedPtr<FJsonObject>& CompileData,
		const FString& Needle,
		FString& OutModule,
		FString& OutStackPath,
		FString& OutPinName,
		FString& OutInput)
	{
		const TArray<TSharedPtr<FJsonValue>>* Scripts = nullptr;
		if (!CompileData.IsValid() || !CompileData->TryGetArrayField(TEXT("scripts"), Scripts) || Scripts == nullptr)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& ScriptValue : *Scripts)
		{
			const TSharedPtr<FJsonObject> Script = ScriptValue.IsValid() ? ScriptValue->AsObject() : nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Events = nullptr;
			if (!Script.IsValid() || !Script->TryGetArrayField(TEXT("events"), Events) || Events == nullptr)
			{
				continue;
			}
			for (const TSharedPtr<FJsonValue>& EventValue : *Events)
			{
				const TSharedPtr<FJsonObject> Event = EventValue.IsValid() ? EventValue->AsObject() : nullptr;
				if (!Event.IsValid())
				{
					continue;
				}
				FString Message;
				FString ShortDescription;
				FString Module;
				Event->TryGetStringField(TEXT("message"), Message);
				Event->TryGetStringField(TEXT("short_description"), ShortDescription);
				Event->TryGetStringField(TEXT("module"), Module);
				if (Message.Contains(Needle) || ShortDescription.Contains(Needle) || Module.Equals(Needle))
				{
					Event->TryGetStringField(TEXT("stack_path"), OutStackPath);
					Event->TryGetStringField(TEXT("pin_name"), OutPinName);
					Event->TryGetStringField(TEXT("input"), OutInput);
					OutModule = Module;
					return true;
				}
			}
		}
		return false;
	}

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraCompileWaitTest,
	"Cortex.Niagara.Compile.WaitReturnsDiagnostics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraCompileWaitTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const FString AssetPath = CortexNiagaraTest::MakeAssetPath(TEXT("NS_CompileWait"));
	if (!TestNotNull(TEXT("create_system returns data"),
		CortexNiagaraTest::CreateSystem(*this, Handler, AssetPath, nullptr, false).Get()))
	{
		return false;
	}
	if (!TestNotNull(TEXT("add_emitter returns data"),
		CortexNiagaraTest::AddEmitter(*this, Handler, AssetPath, CortexNiagaraTest::EmitterTemplateMinimal, false).Get()))
	{
		return false;
	}

	TSharedPtr<FJsonObject> CompileParams = CortexNiagaraTest::ParamsWithPath(AssetPath);
	CompileParams->SetBoolField(TEXT("wait"), true);
	CompileParams->SetNumberField(TEXT("timeout_seconds"), 60.0);

	TSharedPtr<FCompileWaitState> State = MakeShared<FCompileWaitState>();
	const FCortexCommandResult Deferred = Handler.Execute(
		TEXT("compile"), CompileParams,
		[State](FCortexCommandResult Result)
		{
			State->Result = MoveTemp(Result);
			State->bDone = true;
		});
	TestTrue(TEXT("compile with wait=true is deferred"), Deferred.bIsDeferred);
	ADD_LATENT_AUTOMATION_COMMAND(FWaitForCompileLatentCommand(this, State, AssetPath));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraCompileNoWaitTest,
	"Cortex.Niagara.Compile.NoWaitReportsRequest",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraCompileNoWaitTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const FString AssetPath = CortexNiagaraTest::MakeAssetPath(TEXT("NS_CompileNoWait"));
	if (!TestNotNull(TEXT("create_system returns data"),
		CortexNiagaraTest::CreateSystem(*this, Handler, AssetPath, nullptr, false).Get()))
	{
		return false;
	}

	TSharedPtr<FJsonObject> CompileParams = CortexNiagaraTest::ParamsWithPath(AssetPath);
	CompileParams->SetBoolField(TEXT("wait"), false);
	const FCortexCommandResult Result = CortexNiagaraTest::Run(Handler, TEXT("compile"), CompileParams);
	if (TestTrue(*FString::Printf(TEXT("compile wait=false succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		TestTrue(TEXT("compile wait=false reports requested"), Result.Data->HasField(TEXT("requested")));
		TestTrue(TEXT("compile wait=false reports completed"), Result.Data->HasField(TEXT("completed")));
		TestFalse(TEXT("compile wait=false reports timed_out false"), Result.Data->GetBoolField(TEXT("timed_out")));
	}

	UNiagaraSystem* System = LoadObject<UNiagaraSystem>(nullptr, *AssetPath);
	if (System != nullptr)
	{
		System->WaitForCompilationComplete(true);
	}
	CortexNiagaraTest::DeleteAsset(AssetPath);
	CortexNiagaraTest::DeleteFolder(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraCompileSaveRefusedTest,
	"Cortex.Niagara.Compile.SaveRefusedWhileCompiling",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraCompileSaveRefusedTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const FString AssetPath = CortexNiagaraTest::MakeAssetPath(TEXT("NS_CompileBusy"));
	if (!TestNotNull(TEXT("create_system returns data"),
		CortexNiagaraTest::CreateSystem(*this, Handler, AssetPath, nullptr, false).Get()))
	{
		return false;
	}

	UNiagaraSystem* System = LoadObject<UNiagaraSystem>(nullptr, *AssetPath);
	if (!TestNotNull(TEXT("the created system loads"), System))
	{
		return false;
	}
	System->RequestCompile(true);
	TestTrue(TEXT("a compile is outstanding"), System->HasOutstandingCompilationRequests(true));

	const TSharedPtr<FJsonObject> SystemData = CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath);
	TSharedPtr<FJsonObject> AddParams = CortexNiagaraTest::ParamsWithPath(AssetPath);
	AddParams->SetBoolField(TEXT("save"), true);
	CortexNiagaraTest::WithFingerprint(AddParams, CortexNiagaraTest::FingerprintOf(SystemData));
	const FCortexCommandResult Result = CortexNiagaraTest::Run(Handler, TEXT("add_emitter"), AddParams);
	TestFalse(TEXT("save is refused while a compile is outstanding"), Result.bSuccess);
	TestEqual(TEXT("the refusal is EDITOR_BUSY"), Result.ErrorCode, TEXT("EDITOR_BUSY"));

	System->WaitForCompilationComplete(true);
	CortexNiagaraTest::DeleteAsset(AssetPath);
	CortexNiagaraTest::DeleteFolder(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraCompileAttributionTest,
	"Cortex.Niagara.Compile.ModuleErrorAttribution",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraCompileAttributionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const FString AssetPath = CortexNiagaraTest::MakeAssetPath(TEXT("NS_CompileErrors"));
	if (!TestNotNull(TEXT("create_system returns data"),
		CortexNiagaraTest::CreateSystem(*this, Handler, AssetPath, nullptr, false).Get()))
	{
		return false;
	}
	if (!TestNotNull(TEXT("add_emitter returns data"),
		CortexNiagaraTest::AddEmitter(*this, Handler, AssetPath, CortexNiagaraTest::EmitterTemplateMinimal, false).Get()))
	{
		return false;
	}

	const FString EmitterName = CortexNiagaraTest::FirstEmitterName(
		CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath));

	// SpawnRate is an emitter-update module; forcing it into particle update makes it compile-fail.
	// The engine reports the induced diagnostics as warnings; declare them expected so the suite's
	// zero-warning gate only reports unexpected warnings.
	AddExpectedMessage(TEXT("Cannot Set external constant"), ELogVerbosity::Warning,
		EAutomationExpectedMessageFlags::Contains, 2);
	TestNotNull(TEXT("the wrong-usage module is added"),
		CortexNiagaraTest::AddModule(*this, Handler, AssetPath, EmitterName,
			CortexNiagaraTest::ModuleSpawnRate, TEXT("particle_update")).Get());

	TSharedPtr<FJsonObject> CompileParams = CortexNiagaraTest::ParamsWithPath(AssetPath);
	CompileParams->SetBoolField(TEXT("wait"), true);
	CompileParams->SetNumberField(TEXT("timeout_seconds"), 60.0);

	TSharedPtr<FCompileWaitState> State = MakeShared<FCompileWaitState>();
	const FCortexCommandResult Deferred = Handler.Execute(
		TEXT("compile"), CompileParams,
		[State](FCortexCommandResult Result)
		{
			State->Result = MoveTemp(Result);
			State->bDone = true;
		});
	TestTrue(TEXT("the diagnostics compile is deferred"), Deferred.bIsDeferred);

	// The latent wait is inlined so the assertion can run on the deferred answer.
	class FAttributionLatent : public IAutomationLatentCommand
	{
	public:
		FAttributionLatent(FAutomationTestBase* InTest, TSharedPtr<FCompileWaitState> InState, FString InAssetPath)
			: Test(InTest), State(MoveTemp(InState)), AssetPath(MoveTemp(InAssetPath))
		{
		}

		virtual bool Update() override
		{
			++Frames;
			if (!State->bDone)
			{
				if (Frames > 1200)
				{
					Test->AddError(TEXT("niagara.compile diagnostics did not answer"));
					CortexNiagaraTest::DeleteAsset(AssetPath);
					CortexNiagaraTest::DeleteFolder(AssetPath);
					return true;
				}
				return false;
			}
			if (!Test->TestTrue(*FString::Printf(TEXT("diagnostics compile succeeds: %s"), *State->Result.ErrorMessage), State->Result.bSuccess))
			{
				CortexNiagaraTest::DeleteAsset(AssetPath);
				CortexNiagaraTest::DeleteFolder(AssetPath);
				return true;
			}
			Test->TestTrue(TEXT("the invalid module produces compile errors"), State->Result.Data->GetBoolField(TEXT("has_errors")));
			FString Module;
			FString StackPath;
			FString PinName;
			FString Input;
			const bool bAttributed = FindAttributedEvent(
				State->Result.Data, TEXT("SpawnRate"), Module, StackPath, PinName, Input);
			Test->TestTrue(TEXT("a compile event names the module"), bAttributed);
			Test->TestEqual(TEXT("the event attributes the calling module"), Module, TEXT("SpawnRate"));
			Test->TestFalse(TEXT("the event reports its stack path"), StackPath.IsEmpty());
			Test->TestFalse(TEXT("the event attributes a pin/input"), PinName.IsEmpty() && Input.IsEmpty());
			CortexNiagaraTest::DeleteAsset(AssetPath);
			CortexNiagaraTest::DeleteFolder(AssetPath);
			return true;
		}

		FAutomationTestBase* Test = nullptr;
		TSharedPtr<FCompileWaitState> State;
		FString AssetPath;
		int32 Frames = 0;
	};
	ADD_LATENT_AUTOMATION_COMMAND(FAttributionLatent(this, State, AssetPath));

	return true;
}
