#include "Misc/AutomationTest.h"

#include "CortexMetaSoundTestUtils.h"
#include "Engine/Engine.h"
#include "Tests/AutomationCommon.h"

namespace
{
	FCortexCommandResult Audition(
		FCortexMetaSoundCommandHandler& Handler,
		const FString& AssetPath,
		bool& bOutCalled)
	{
		TSharedPtr<FJsonObject> Params = CortexMetaSoundTest::ParamsWithPath(AssetPath);
		Params->SetNumberField(TEXT("seconds"), 0.1);
		return Handler.Execute(
			TEXT("audition"),
			Params,
			[&bOutCalled](FCortexCommandResult)
			{
				bOutCalled = true;
			});
	}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundAuditionRefusalTest,
	"Cortex.MetaSound.Audition.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundAuditionRefusalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexMetaSoundCommandHandler Handler;
	const FString PatchPath = CortexMetaSoundTest::MakeAssetPath(TEXT("MSP_Audition"));
	const FString SourcePath = CortexMetaSoundTest::MakeAssetPath(TEXT("MS_Audition"));

	if (!TestNotNull(TEXT("create_patch returns data"),
		CortexMetaSoundTest::CreatePatch(*this, Handler, PatchPath, false).Get()))
	{
		return false;
	}

	bool bCalled = false;
	const FCortexCommandResult PatchAudition = Audition(Handler, PatchPath, bCalled);
	TestFalse(TEXT("a patch cannot be auditioned"), PatchAudition.bSuccess);
	TestEqual(TEXT("a patch audition reports INVALID_OPERATION"), PatchAudition.ErrorCode, TEXT("INVALID_OPERATION"));
	TestFalse(TEXT("the refusal is synchronous"), PatchAudition.bIsDeferred);
	TestFalse(TEXT("the refusal never calls the deferred response"), bCalled);

	if (!TestNotNull(TEXT("create_source returns data"),
		CortexMetaSoundTest::CreateSource(*this, Handler, SourcePath, TEXT("mono"), false, false).Get()))
	{
		CortexMetaSoundTest::DeleteAsset(PatchPath);
		return false;
	}

	bCalled = false;
	const FCortexCommandResult Broken = Audition(Handler, SourcePath, bCalled);
	TestFalse(TEXT("a compile-broken source is refused"), Broken.bSuccess);
	TestEqual(TEXT("a broken source reports COMPILE_FAILED"), Broken.ErrorCode, TEXT("COMPILE_FAILED"));
	TestTrue(TEXT("the refusal carries compile diagnostics"),
		Broken.ErrorDetails.IsValid() && Broken.ErrorDetails->HasField(TEXT("diagnostics")));
	TestFalse(TEXT("the compile refusal is synchronous"), Broken.bIsDeferred);

	if (!CortexMetaSoundTest::BuildSineSource(*this, Handler, SourcePath))
	{
		CortexMetaSoundTest::DeleteAsset(PatchPath);
		CortexMetaSoundTest::DeleteAsset(SourcePath);
		return false;
	}

	if (GEngine != nullptr && GEngine->GetMainAudioDeviceRaw() == nullptr)
	{
		bCalled = false;
		const FCortexCommandResult NoDevice = Audition(Handler, SourcePath, bCalled);
		TestFalse(TEXT("a source audition without an audio device is refused"), NoDevice.bSuccess);
		TestEqual(TEXT("no audio device reports NOT_AVAILABLE"), NoDevice.ErrorCode, TEXT("NOT_AVAILABLE"));
		TestFalse(TEXT("the no-device refusal is synchronous"), NoDevice.bIsDeferred);
		TestFalse(TEXT("the no-device refusal never starts playback"), bCalled);
	}
	else
	{
		AddInfo(TEXT("An audio device exists; the no-device refusal path was not exercised."));
	}

	CortexMetaSoundTest::DeleteAsset(PatchPath);
	CortexMetaSoundTest::DeleteAsset(SourcePath);
	return true;
}


namespace
{
	struct FAuditionPlaybackState
	{
		bool bCalled = false;
		bool bSuccess = false;
		FString ErrorCode;
		TSharedPtr<FJsonObject> Data;
	};

	class FCortexWaitForAudition : public IAutomationLatentCommand
	{
	public:
		FCortexWaitForAudition(
			FAutomationTestBase* InTest,
			const TSharedRef<FAuditionPlaybackState>& InState,
			const FString& InAssetPath)
			: Test(InTest)
			, State(InState)
			, AssetPath(InAssetPath)
		{
		}

		virtual bool Update() override
		{
			if (State->bCalled)
			{
				Test->TestTrue(TEXT("the live audition succeeds"), State->bSuccess);
				if (State->bSuccess && State->Data.IsValid())
				{
					Test->TestTrue(TEXT("the live audition created a generator"),
						State->Data->GetBoolField(TEXT("generator_created")));
					Test->TestTrue(TEXT("the audition reported playback"), State->Data->GetBoolField(TEXT("auditioned")));
					Test->TestTrue(TEXT("the audition reports a component id"),
						!State->Data->GetStringField(TEXT("audio_component_id")).IsEmpty());
				}
				else
				{
					Test->AddError(FString::Printf(TEXT("live audition failed: %s"), *State->ErrorCode));
				}
				CortexMetaSoundTest::DeleteAsset(AssetPath);
				return true;
			}

			if (FPlatformTime::Seconds() - StartTime > 20.0)
			{
				Test->AddError(TEXT("Timed out waiting for the live audition deferred response"));
				CortexMetaSoundTest::DeleteAsset(AssetPath);
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FAuditionPlaybackState> State;
		FString AssetPath;
		double StartTime = FPlatformTime::Seconds();
	};
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundAuditionPlaysSourceTest,
	"Cortex.MetaSound.Audition.PlaysSource",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundAuditionPlaysSourceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	if (GEngine == nullptr || GEngine->GetMainAudioDeviceRaw() == nullptr)
	{
		AddInfo(TEXT("No audio device exists; the live audition path is unavailable in this run."));
		return true;
	}

	const TSharedRef<FCortexMetaSoundCommandHandler> Handler = MakeShared<FCortexMetaSoundCommandHandler>();
	const FString AssetPath = CortexMetaSoundTest::MakeAssetPath(TEXT("MS_Playback"));
	if (!TestNotNull(TEXT("create_source returns data"),
		CortexMetaSoundTest::CreateSource(*this, *Handler, AssetPath, TEXT("mono"), /*bOneShot=*/false, false).Get()))
	{
		return false;
	}

	if (!CortexMetaSoundTest::BuildSineSource(*this, *Handler, AssetPath))
	{
		CortexMetaSoundTest::DeleteAsset(AssetPath);
		return false;
	}

	const TSharedRef<FAuditionPlaybackState> State = MakeShared<FAuditionPlaybackState>();
	TSharedPtr<FJsonObject> Params = CortexMetaSoundTest::ParamsWithPath(AssetPath);
	Params->SetNumberField(TEXT("seconds"), 0.3);
	const FCortexCommandResult Result = Handler->Execute(
		TEXT("audition"),
		Params,
		[State](FCortexCommandResult InResult)
		{
			State->bCalled = true;
			State->bSuccess = InResult.bSuccess;
			State->ErrorCode = InResult.ErrorCode;
			State->Data = InResult.Data;
		});

	if (!Result.bIsDeferred)
	{
		if (Result.ErrorCode == TEXT("NOT_AVAILABLE"))
		{
			AddInfo(TEXT("The editor reported no live audio; the audition playback path was not exercised."));
			CortexMetaSoundTest::DeleteAsset(AssetPath);
			return true;
		}

		AddError(FString::Printf(TEXT("audition did not defer: %s"), *Result.ErrorCode));
		CortexMetaSoundTest::DeleteAsset(AssetPath);
		return false;
	}

	// The first audition is still active until its deferred answer arrives.
	bool bSecondCalled = false;
	const FCortexCommandResult Overlap = Handler->Execute(
		TEXT("audition"),
		Params,
		[&bSecondCalled](FCortexCommandResult)
		{
			bSecondCalled = true;
		});
	if (Overlap.ErrorCode == TEXT("NOT_AVAILABLE"))
	{
		AddInfo(TEXT("The audio device disappeared before the overlap check."));
	}
	else
	{
		TestFalse(TEXT("an overlapping audition is refused"), Overlap.bSuccess);
		TestEqual(TEXT("an overlapping audition reports AUDITION_IN_PROGRESS"),
			Overlap.ErrorCode, TEXT("AUDITION_IN_PROGRESS"));
		TestFalse(TEXT("the overlap refusal is synchronous"), Overlap.bIsDeferred);
	}

	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForAudition(this, State, AssetPath));
	return true;
}
