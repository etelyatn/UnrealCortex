#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"

#include "CortexCommandRouter.h"
#include "CortexEditorCommandHandler.h"
#include "CortexEditorPIEState.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "EdGraphSchema_K2.h"
#include "BlueprintEditorSettings.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Operations/CortexEditorPIEOps.h"
#include "Tests/AutomationCommon.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

/**
 * Issue 341 item 1: a loaded Blueprint in an error state makes the engine open its modal "Blueprints have
 * compile errors" prompt while PlayInEditor applies the queued session. That dialog blocks the game thread, so the
 * deferred start_pie response never arrives and every later command stalls behind it. start_pie refuses up front and
 * names the Blueprints that would trigger the prompt, so nothing is queued and no dialog can open.
 */
namespace CortexEditorIssue341Test
{
	struct FFixture
	{
		UPackage* ErroredPackage = nullptr;
		UBlueprint* Errored = nullptr;
		UPackage* CleanPackage = nullptr;
		UBlueprint* Clean = nullptr;
	};

	UBlueprint* CreateBlueprint(UPackage* Package, const TCHAR* Name)
	{
		return FKismetEditorUtilities::CreateBlueprint(
			AActor::StaticClass(), Package, FName(Name), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	}

	bool Build(FAutomationTestBase& Test, FFixture& Out, bool bMarkErrored = true)
	{
		// Unique per run: both editor cases build this fixture in one automation session, and a package (or Blueprint
		// name) that a previous case left behind would trip CreateBlueprint's no-duplicate assertion.
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
		const FString ErroredLeaf = FString::Printf(TEXT("BP_Issue341Errored_%s"), *Suffix);
		const FString CleanLeaf = FString::Printf(TEXT("BP_Issue341Clean_%s"), *Suffix);

		Out.ErroredPackage = CreatePackage(*FString::Printf(TEXT("/Game/Temp/CortexEditorIssue341Errored_%s"), *Suffix));
		Out.ErroredPackage->SetPackageFlags(PKG_PlayInEditor);
		Out.Errored = CreateBlueprint(Out.ErroredPackage, *ErroredLeaf);

		Out.CleanPackage = CreatePackage(*FString::Printf(TEXT("/Game/Temp/CortexEditorIssue341Clean_%s"), *Suffix));
		Out.CleanPackage->SetPackageFlags(PKG_PlayInEditor);
		Out.Clean = CreateBlueprint(Out.CleanPackage, *CleanLeaf);

		if (!Test.TestTrue(TEXT("fixture Blueprints created"), Out.Errored != nullptr && Out.Clean != nullptr))
		{
			return false;
		}

		if (!bMarkErrored)
		{
			return true;
		}

		// The editor's pre-play scan selects the errored Blueprints by status; the reported scenario left them failing
		// to compile, so this is the state the prompt is shown for.
		Out.Errored->Status = BS_Error;
		return Test.TestEqual(TEXT("the errored fixture Blueprint is in an error state"),
			static_cast<int32>(Out.Errored->Status), static_cast<int32>(BS_Error));
	}

	/** An event that calls a function which doesn't exist, so the Blueprint fails to compile. */
	void AddMissingFunctionCall(UBlueprint* Blueprint)
	{
		UEdGraph* const Graph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
		UK2Node_CustomEvent* const Event = NewObject<UK2Node_CustomEvent>(Graph);
		Event->CustomFunctionName = TEXT("Caller");
		Graph->AddNode(Event);
		Event->AllocateDefaultPins();

		UK2Node_CallFunction* const Call = NewObject<UK2Node_CallFunction>(Graph);
		Call->FunctionReference.SetSelfMember(TEXT("MissingFunction"));
		Graph->AddNode(Call);
		UEdGraphPin* const ExecutePin = Call->CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Exec, UEdGraphSchema_K2::PN_Execute);
		Event->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(ExecutePin);
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
	}

	/** A cancellation is broadcast to every listener, so it is sent only when a test left a session queued. */
	void CancelQueuedSession()
	{
		if (GEditor->IsPlaySessionRequestQueued())
		{
			GEditor->CancelRequestPlaySession();
		}
	}

	void Release(FFixture& Fixture)
	{
		UBlueprint* Blueprints[] = { Fixture.Errored, Fixture.Clean };
		for (UBlueprint* Blueprint : Blueprints)
		{
			if (Blueprint)
			{
				Blueprint->Status = BS_UpToDate;
				Blueprint->ClearFlags(RF_Standalone | RF_Public);
				Blueprint->MarkAsGarbage();
			}
		}
		UPackage* Packages[] = { Fixture.ErroredPackage, Fixture.CleanPackage };
		for (UPackage* Package : Packages)
		{
			if (Package)
			{
				Package->ClearFlags(RF_Standalone);
				Package->MarkAsGarbage();
			}
		}
	}

	/** The asset paths named by details.blueprints[]. */
	TArray<FString> ListedAssetPaths(const FCortexCommandResult& Result)
	{
		TArray<FString> Paths;
		const TArray<TSharedPtr<FJsonValue>>* Blueprints = nullptr;
		if (!Result.ErrorDetails.IsValid()
			|| !Result.ErrorDetails->TryGetArrayField(TEXT("blueprints"), Blueprints)
			|| Blueprints == nullptr)
		{
			return Paths;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Blueprints)
		{
			const TSharedPtr<FJsonObject>* Object = nullptr;
			FString AssetPath;
			if (Value.IsValid() && Value->TryGetObject(Object) && Object != nullptr
				&& (*Object)->TryGetStringField(TEXT("asset_path"), AssetPath))
			{
				Paths.Add(AssetPath);
			}
		}
		return Paths;
	}

	/** Shared state for the restart refusal test; the ticker and the test keep the tracked state alive. */
	struct FRestartFixture
	{
		TSharedPtr<FCortexEditorPIEState> State;
		FFixture Blueprints;
		bool bAnswered = false;
		bool bAnsweredDeferred = false;
		FString ResultCode;
		TSharedPtr<FJsonObject> ResultDetails;
	};


	/**
	 * Completes the restart's stop phase by moving the tracked state to Stopped, then waits for the forwarded refusal.
	 * The engine side of a real PIE stop is not exercised: the case under test is the restart ticker's answer when
	 * StartPIE refuses synchronously, which used to be dropped into a client timeout (issue 341).
	 */
	class FRestartAwaitForwardedRefusalCommand : public IAutomationLatentCommand
	{
	public:
		FRestartAwaitForwardedRefusalCommand(FAutomationTestBase* InTest, TSharedRef<FRestartFixture> InFixture)
			: Test(InTest), Fixture(InFixture)
		{
		}

		virtual bool Update() override
		{
			if (GEditor == nullptr)
			{
				Test->AddError(TEXT("GEditor is null while awaiting the restart refusal"));
				return true;
			}
			if (!bStopped)
			{
				Fixture->State->SetState(ECortexPIEState::Stopped);
				bStopped = true;
				StartTime = FPlatformTime::Seconds();
				return false;
			}
			if (!Fixture->bAnswered)
			{
				if ((FPlatformTime::Seconds() - StartTime) > TimeoutSeconds)
				{
					Test->AddError(TEXT("restart_pie never answered the compile-error refusal"));
					Release(Fixture->Blueprints);
					return true;
				}
				return false;
			}

			Test->TestEqual(TEXT("restart_pie answers with COMPILE_FAILED"),
				Fixture->ResultCode, CortexErrorCodes::CompileFailed);
			Test->TestFalse(TEXT("the refusal is a single immediate answer"), Fixture->bAnsweredDeferred);
			bool bNamed = false;
			const TArray<TSharedPtr<FJsonValue>>* Blueprints = nullptr;
			if (Fixture->ResultDetails.IsValid()
				&& Fixture->ResultDetails->TryGetArrayField(TEXT("blueprints"), Blueprints)
				&& Blueprints != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Value : *Blueprints)
				{
					const TSharedPtr<FJsonObject>* Object = nullptr;
					FString AssetPath;
					if (Value.IsValid() && Value->TryGetObject(Object) && Object != nullptr
						&& (*Object)->TryGetStringField(TEXT("asset_path"), AssetPath)
						&& AssetPath == Fixture->Blueprints.Errored->GetPathName())
					{
						bNamed = true;
					}
				}
			}
			Test->TestTrue(TEXT("the errored Blueprint is named in the restart refusal"), bNamed);
			Test->TestTrue(TEXT("the refused restart requested no PIE session"), GEditor->PlayWorld == nullptr);
			Release(Fixture->Blueprints);
			return true;
		}

	private:
		static constexpr double TimeoutSeconds = 60.0;
		FAutomationTestBase* Test;
		TSharedRef<FRestartFixture> Fixture;
		bool bStopped = false;
		double StartTime = 0.0;
	};

}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue341StartPIERefusesCompileErrorsTest,
	"Cortex.Editor.Issue341.StartPIE.RefusesCompileErrors",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue341StartPIERefusesCompileErrorsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue341Test;

	if (GEditor == nullptr)
	{
		AddError(TEXT("the refusal test requires a running editor"));
		return false;
	}
	if (GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddError(TEXT("the refusal test requires an editor with no PIE session"));
		return false;
	}

	FFixture Fixture;
	if (!Build(*this, Fixture))
	{
		Release(Fixture);
		return false;
	}

	FCortexEditorCommandHandler Handler;
	bool bCallbackRan = false;
	FDeferredResponseCallback Callback = [&bCallbackRan](FCortexCommandResult Result)
	{
		(void)Result;
		bCallbackRan = true;
	};

	const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("mode"), TEXT("selected_viewport"));
	const FCortexCommandResult Result = Handler.Execute(TEXT("start_pie"), Params, MoveTemp(Callback));

	TestFalse(TEXT("start_pie refuses while a loaded Blueprint has compile errors"), Result.bSuccess);
	TestEqual(TEXT("the refusal is COMPILE_FAILED"), Result.ErrorCode, CortexErrorCodes::CompileFailed);
	TestFalse(TEXT("the refusal is answered immediately, not deferred"), Result.bIsDeferred);
	TestFalse(TEXT("nothing is left waiting on a PIE transition"), bCallbackRan);

	const TArray<FString> Listed = ListedAssetPaths(Result);
	TestTrue(TEXT("the errored Blueprint is named"), Listed.Contains(Fixture.Errored->GetPathName()));
	TestFalse(TEXT("a healthy Blueprint is not named"), Listed.Contains(Fixture.Clean->GetPathName()));
	if (Result.ErrorDetails.IsValid())
	{
		const int32 Count = static_cast<int32>(Result.ErrorDetails->GetNumberField(TEXT("count")));
		TestEqual(TEXT("count matches the listed Blueprints"), Count, Listed.Num());
		TestTrue(TEXT("count covers the errored Blueprint"), Count >= 1);
	}

	TestTrue(TEXT("no PIE session was requested"), GEditor->PlayWorld == nullptr && !GEditor->IsPlaySessionInProgress());

	// The whole point of the refusal: the editor and its command router stay alive and answerable afterwards.
	const FCortexCommandResult After = Handler.Execute(TEXT("get_pie_state"), MakeShared<FJsonObject>());
	TestTrue(TEXT("the editor still answers after the refusal"), After.bSuccess);
	if (After.Data.IsValid())
	{
		TestEqual(TEXT("PIE is still stopped"), After.Data->GetStringField(TEXT("state")), FString(TEXT("stopped")));
	}

	// Never leave a queued or running session behind: a refused call queues nothing, and a run that did queue one
	// must not contaminate the tests that follow.
	if (GEditor->PlayWorld != nullptr)
	{
		GEditor->RequestEndPlayMap();
	}
	else
	{
		GEditor->CancelRequestPlaySession();
	}

	Release(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue341RestartPIERefusalTest,
	"Cortex.Editor.Issue341.RestartPIE.ForwardsCompileErrorRefusal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue341RestartPIERefusalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue341Test;

	if (GEditor == nullptr || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddError(TEXT("the restart refusal test requires an editor with no PIE session"));
		return false;
	}

	TSharedRef<FRestartFixture> Fixture = MakeShared<FRestartFixture>();
	Fixture->State = MakeShared<FCortexEditorPIEState>();
	if (!Build(*this, Fixture->Blueprints))
	{
		Release(Fixture->Blueprints);
		return false;
	}

	// A restart only starts once the tracked session is active. The stop phase is completed by the latent command,
	// so the case under test is purely the synchronous StartPIE refusal inside the restart ticker.
	Fixture->State->SetState(ECortexPIEState::Playing);
	const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("mode"), TEXT("selected_viewport"));
	const FCortexCommandResult Result = FCortexEditorPIEOps::RestartPIE(
		*Fixture->State, Params,
		[InFixture = Fixture](FCortexCommandResult CallbackResult)
		{
			InFixture->bAnswered = true;
			InFixture->bAnsweredDeferred = CallbackResult.bIsDeferred;
			InFixture->ResultCode = CallbackResult.ErrorCode;
			InFixture->ResultDetails = CallbackResult.ErrorDetails;
		});
	TestTrue(FString::Printf(TEXT("restart_pie is deferred while PIE runs: %s"), *Result.ErrorCode), Result.bIsDeferred);

	ADD_LATENT_AUTOMATION_COMMAND(FRestartAwaitForwardedRefusalCommand(this, Fixture));
	return true;
}

/**
 * Issue 476: one errored Blueprint that has nothing to do with the session blocked start_pie completely. The caller can
 * accept named Blueprints, which does what answering the engine's prompt with yes does; every other one still refuses.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue476StartPIEAllowsNamedBlueprintsTest,
	"Cortex.Editor.Issue476.StartPIE.AllowsNamedErroredBlueprints",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue476StartPIEAllowsNamedBlueprintsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue341Test;

	if (GEditor == nullptr || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddError(TEXT("the allow-list test requires an editor with no PIE session"));
		return false;
	}

	FFixture Accepted;
	FFixture Other;
	ON_SCOPE_EXIT
	{
		CancelQueuedSession();
		Release(Accepted);
		Release(Other);
	};
	if (!Build(*this, Accepted) || !Build(*this, Other))
	{
		return false;
	}
	TestTrue(TEXT("a compiled Blueprint warns before play"), Accepted.Errored->bDisplayCompilePIEWarning);

	FCortexEditorPIEState State;
	FCortexCommandResult Reply;
	const auto Start = [&State, &Reply](const TArray<FString>& Allowed)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FString& Path : Allowed)
		{
			Values.Add(MakeShared<FJsonValueString>(Path));
		}
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetArrayField(TEXT("allow_errored_blueprints"), Values);
		return FCortexEditorPIEOps::StartPIE(State, Params, [&Reply](FCortexCommandResult Result) { Reply = Result; });
	};

	const FCortexCommandResult Refused = Start({ Accepted.Errored->GetPathName() });
	TestEqual(TEXT("an errored Blueprint that is not listed still refuses"), Refused.ErrorCode, CortexErrorCodes::CompileFailed);
	const TArray<FString> Listed = ListedAssetPaths(Refused);
	TestTrue(TEXT("the refusal names the Blueprint that is not listed"), Listed.Contains(Other.Errored->GetPathName()));
	TestFalse(TEXT("the refusal does not name the accepted Blueprint"), Listed.Contains(Accepted.Errored->GetPathName()));
	TestTrue(TEXT("a refused request accepts nothing"), Accepted.Errored->bDisplayCompilePIEWarning);
	TestFalse(TEXT("a refused request queues no session"), GEditor->IsPlaySessionRequestQueued());

	const FCortexCommandResult WrongPath = Start({ Accepted.Errored->GetPathName(), Other.ErroredPackage->GetName() + TEXT(".Unknown_C") });
	TestEqual(TEXT("another object in the package does not name the Blueprint"), WrongPath.ErrorCode, CortexErrorCodes::CompileFailed);

	// A copied reference and a package path: both name the asset.
	const FString CopiedReference = FString::Printf(TEXT("/Script/Engine.Blueprint'%s'"), *Accepted.Errored->GetPathName());
	const FCortexCommandResult Started = Start({ CopiedReference, Other.ErroredPackage->GetName() });
	TestTrue(FString::Printf(TEXT("start_pie is deferred once every errored Blueprint is listed: %s"), *Started.ErrorMessage), Started.bIsDeferred);
	TestTrue(TEXT("the play session is queued"), GEditor->IsPlaySessionRequestQueued());
	TestFalse(TEXT("the engine will not prompt for the first"), Accepted.Errored->bDisplayCompilePIEWarning);
	TestFalse(TEXT("the engine will not prompt for the second"), Other.Errored->bDisplayCompilePIEWarning);
	CancelQueuedSession();

	FCortexCommandResult Playing;
	Playing.bSuccess = true;
	Playing.Data = MakeShared<FJsonObject>();
	Playing.Data->SetStringField(TEXT("state"), TEXT("playing"));
	State.CompletePendingCallbacks(Playing);
	const TArray<TSharedPtr<FJsonValue>>* AcceptedPaths = nullptr;
	if (TestTrue(TEXT("the reply lists the accepted Blueprints"),
		Reply.Data.IsValid() && Reply.Data->TryGetArrayField(TEXT("accepted_errored_blueprints"), AcceptedPaths)))
	{
		TArray<FString> Paths;
		for (const TSharedPtr<FJsonValue>& Value : *AcceptedPaths)
		{
			Paths.Add(Value->AsString());
		}
		TestEqual(TEXT("both are listed"), Paths.Num(), 2);
		TestTrue(TEXT("the first is listed by its asset path"), Paths.Contains(Accepted.Errored->GetPathName()));
		TestTrue(TEXT("the second is listed by its asset path"), Paths.Contains(Other.Errored->GetPathName()));
		TestEqual(TEXT("the reply keeps the state"), Reply.Data->GetStringField(TEXT("state")), FString(TEXT("playing")));
	}
	TestFalse(TEXT("the shared result is not changed"), Playing.Data->HasField(TEXT("accepted_errored_blueprints")));

	// Accepted errors, here or by a person in the engine's prompt, open no prompt until the next compile.
	State.SetState(ECortexPIEState::Stopped);
	const FCortexCommandResult Again = Start({});
	TestTrue(FString::Printf(TEXT("already accepted errors do not refuse: %s"), *Again.ErrorMessage), Again.bIsDeferred);
	CancelQueuedSession();
	State.CompletePendingCallbacks(Playing);
	State.SetState(ECortexPIEState::Stopped);

	Accepted.Errored->bDisplayCompilePIEWarning = true;
	TestEqual(TEXT("a Blueprint that warns again refuses again"), Start({}).ErrorCode, CortexErrorCodes::CompileFailed);

	// The engine can still cancel a queued session, for example when a PIE authorizer refuses it.
	TestTrue(TEXT("the class path names the Blueprint"), Start({ Accepted.Errored->GetPathName() + TEXT("_C") }).bIsDeferred);
	TestFalse(TEXT("the errors are accepted while the session is queued"), Accepted.Errored->bDisplayCompilePIEWarning);
	CancelQueuedSession();
	State.CompletePendingCallbacks(FCortexCommandRouter::Error(CortexErrorCodes::PIETerminated, TEXT("cancelled")));
	TestTrue(TEXT("a session that never started accepts nothing"), Accepted.Errored->bDisplayCompilePIEWarning);
	State.SetState(ECortexPIEState::Stopped);

	// A session torn down while it starts is answered as a success with the state "stopped".
	TestTrue(TEXT("the start is queued again"), Start({ Accepted.Errored->GetPathName() }).bIsDeferred);
	CancelQueuedSession();
	const TSharedPtr<FJsonObject> StoppedData = MakeShared<FJsonObject>();
	StoppedData->SetStringField(TEXT("state"), TEXT("stopped"));
	State.CompletePendingCallbacks(FCortexCommandRouter::Success(StoppedData));
	TestTrue(TEXT("a session torn down while it starts accepts nothing"), Accepted.Errored->bDisplayCompilePIEWarning);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue476CompilesBeforePlayTest,
	"Cortex.Editor.Issue476.StartPIE.CompilesChangedBlueprintsFirst",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue476CompilesBeforePlayTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue341Test;

	if (GEditor == nullptr || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddError(TEXT("the compile-before-play test requires an editor with no PIE session"));
		return false;
	}

	FFixture Fixture;
	ON_SCOPE_EXIT
	{
		CancelQueuedSession();
		Release(Fixture);
	};
	if (!Build(*this, Fixture))
	{
		return false;
	}
	const auto Start = [](FCortexEditorPIEState& State, const TArray<FString>& Allowed)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FString& Path : Allowed)
		{
			Values.Add(MakeShared<FJsonValueString>(Path));
		}
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetArrayField(TEXT("allow_errored_blueprints"), Values);
		return FCortexEditorPIEOps::StartPIE(State, Params, [](FCortexCommandResult) {});
	};

	// The engine compiles only Blueprints with content of their own; a variable makes this one not data-only.
	const FEdGraphPinType BoolType(UEdGraphSchema_K2::PC_Boolean, NAME_None, nullptr, EPinContainerType::None, false, FEdGraphTerminalType());
	FBlueprintEditorUtils::AddMemberVariable(Fixture.Clean, TEXT("Changed"), BoolType);
	TestEqual(TEXT("the edit leaves uncompiled changes"), static_cast<int32>(Fixture.Clean->Status), static_cast<int32>(BS_Dirty));

	const FString ErroredPath = Fixture.Errored->GetPathName();
	FCortexEditorPIEState State;
	TestTrue(TEXT("a changed Blueprint that compiles does not refuse"), Start(State, { ErroredPath }).bIsDeferred);
	TestTrue(TEXT("it is compiled before the session is queued"), Fixture.Clean->IsUpToDate());
	CancelQueuedSession();

	// The accepted Blueprint, edited since and still broken.
	AddExpectedMessagePlain(TEXT("MissingFunction"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, -1);
	AddMissingFunctionCall(Fixture.Errored);
	Fixture.Errored->bDisplayCompilePIEWarning = false;
	FCortexEditorPIEState LaterState;
	const FCortexCommandResult Refused = Start(LaterState, {});
	TestEqual(TEXT("an accepted Blueprint that fails again refuses again"), Refused.ErrorCode, CortexErrorCodes::CompileFailed);
	TestTrue(TEXT("the refusal names it"), ListedAssetPaths(Refused).Contains(ErroredPath));
	TestFalse(TEXT("no session is queued"), GEditor->IsPlaySessionRequestQueued());
	TestTrue(TEXT("it can be accepted again"), Start(LaterState, { ErroredPath }).bIsDeferred);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue476CompilesWithoutSavingTest,
	"Cortex.Editor.Issue476.StartPIE.IgnoresSaveOnCompile",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue476CompilesWithoutSavingTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue341Test;

	if (GEditor == nullptr || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddError(TEXT("the save-on-compile test requires an editor with no PIE session"));
		return false;
	}

	const FString Name = TEXT("BP_StartPIESaveOnCompile");
	const FString PackageName = TEXT("/Game/Temp/CortexEditorTest_SaveOnCompile/") + Name;
	const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
	UPackage* const Package = CreatePackage(*PackageName);
	UBlueprint* const Blueprint = CreateBlueprint(Package, *Name);
	int32 SaveEvents = 0;
	const FDelegateHandle SaveHandle = UPackage::PackageSavedWithContextEvent.AddLambda(
		[&SaveEvents](const FString&, UPackage*, FObjectPostSaveContext) { ++SaveEvents; });
	ON_SCOPE_EXIT
	{
		CancelQueuedSession();
		UPackage::PackageSavedWithContextEvent.Remove(SaveHandle);
		IFileManager::Get().DeleteDirectory(*FPaths::GetPath(Filename), false, true);
		if (Blueprint != nullptr)
		{
			Blueprint->ClearFlags(RF_Public | RF_Standalone);
			Blueprint->MarkAsGarbage();
		}
		Package->SetDirtyFlag(false);
		Package->MarkAsGarbage();
	};
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint)
		|| !TestTrue(TEXT("fixture saved to disk"), UPackage::SavePackage(Package, Blueprint, *Filename, SaveArgs)))
	{
		return false;
	}
	FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Changed"),
		FEdGraphPinType(UEdGraphSchema_K2::PC_Boolean, NAME_None, nullptr, EPinContainerType::None, false, FEdGraphTerminalType()));
	SaveEvents = 0;

	UBlueprintEditorSettings* const Settings = GetMutableDefault<UBlueprintEditorSettings>();
	const TGuardValue<TEnumAsByte<ESaveOnCompile>> SaveOnCompileGuard(Settings->SaveOnCompile, SoC_Always);
	// Unattended runs cancel the engine's save prompt; the scripted route saves like an interactive editor.
	const TGuardValue<bool> UnattendedScriptGuard(GIsRunningUnattendedScript, true);
	FCortexEditorPIEState State;
	FCortexEditorPIEOps::StartPIE(State, nullptr, [](FCortexCommandResult) {});
	TestTrue(TEXT("the changed Blueprint is compiled"), Blueprint->IsUpToDate());
	TestEqual(TEXT("nothing is saved"), SaveEvents, 0);
	TestTrue(TEXT("the package stays dirty"), Package->IsDirty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue476RejectsInvalidAllowListTest,
	"Cortex.Editor.Issue476.RejectsInvalidAllowList",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue476RejectsInvalidAllowListTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (GEditor == nullptr || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddError(TEXT("the allow-list validation test requires an editor with no PIE session"));
		return false;
	}

	ON_SCOPE_EXIT
	{
		CortexEditorIssue341Test::CancelQueuedSession();
	};
	const TSharedPtr<FJsonValue> InvalidValues[] = {
		MakeShared<FJsonValueString>(TEXT("/Game/BP_Name")),
		MakeShared<FJsonValueBoolean>(true),
		MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{ MakeShared<FJsonValueNumber>(1) }),
		MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{ MakeShared<FJsonValueString>(TEXT("BP_Name")) }),
		MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{ MakeShared<FJsonValueString>(TEXT("/")) }),
	};
	for (const TSharedPtr<FJsonValue>& Invalid : InvalidValues)
	{
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetField(TEXT("allow_errored_blueprints"), Invalid);

		FCortexEditorPIEState Stopped;
		const FCortexCommandResult Start = FCortexEditorPIEOps::StartPIE(Stopped, Params, [](FCortexCommandResult) {});
		TestEqual(TEXT("start_pie refuses an invalid list"), Start.ErrorCode, CortexErrorCodes::InvalidField);
		TestTrue(TEXT("the refusal names the parameter"), Start.ErrorMessage.Contains(TEXT("allow_errored_blueprints")));

		FCortexEditorPIEState Playing;
		Playing.SetState(ECortexPIEState::Playing);
		const FCortexCommandResult Restart = FCortexEditorPIEOps::RestartPIE(Playing, Params, [](FCortexCommandResult) {});
		TestEqual(TEXT("restart_pie refuses it before PIE is stopped"), Restart.ErrorCode, CortexErrorCodes::InvalidField);
		TestEqual(TEXT("the session keeps playing"), Playing.GetState(), ECortexPIEState::Playing);
	}
	TestFalse(TEXT("no session was queued"), GEditor->IsPlaySessionRequestQueued());
	return true;
}
