#include "Misc/AutomationTest.h"
#include "CortexEditorCommandHandler.h"
#include "Editor.h"
#include "EngineUtils.h"
#include "CortexTypes.h"
#include "GameFramework/Actor.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorGetViewportInfoTest,
	"Cortex.Editor.Viewport.GetViewportInfo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorGetViewportInfoTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexEditorCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();

	const FCortexCommandResult Result = Handler.Execute(TEXT("get_viewport_info"), Params);
	TestTrue(TEXT("get_viewport_info should succeed"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		TestTrue(TEXT("Should have resolution"), Result.Data->HasField(TEXT("resolution")));
		TestTrue(TEXT("Should have camera_location"), Result.Data->HasField(TEXT("camera_location")));
		TestTrue(TEXT("Should have view_mode"), Result.Data->HasField(TEXT("view_mode")));
		TestTrue(TEXT("Should have camera_rotation"), Result.Data->HasField(TEXT("camera_rotation")));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorSetViewportModeInvalidTest,
	"Cortex.Editor.Viewport.SetViewportMode.InvalidMode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorSetViewportModeInvalidTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexEditorCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("mode"), TEXT("not_a_mode"));

	const FCortexCommandResult Result = Handler.Execute(TEXT("set_viewport_mode"), Params);
	TestFalse(TEXT("set_viewport_mode should fail for invalid mode"), Result.bSuccess);
	TestEqual(TEXT("Error should be INVALID_VALUE"), Result.ErrorCode, TEXT("INVALID_VALUE"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorSetViewportCameraMissingLocationTest,
	"Cortex.Editor.Viewport.SetViewportCamera.MissingLocation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorSetViewportCameraMissingLocationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexEditorCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();

	const FCortexCommandResult Result = Handler.Execute(TEXT("set_viewport_camera"), Params);
	TestFalse(TEXT("set_viewport_camera should fail when location missing"), Result.bSuccess);
	TestEqual(TEXT("Error should be INVALID_FIELD"), Result.ErrorCode, TEXT("INVALID_FIELD"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorFocusActorMissingPathTest,
	"Cortex.Editor.Viewport.FocusActor.MissingActorPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorFocusActorMissingPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexEditorCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();

	const FCortexCommandResult Result = Handler.Execute(TEXT("focus_actor"), Params);
	TestFalse(TEXT("focus_actor should fail when actor_path missing"), Result.bSuccess);
	TestEqual(TEXT("Error should be INVALID_FIELD"), Result.ErrorCode, TEXT("INVALID_FIELD"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorFocusActorByLabelTest,
	"Cortex.Editor.Viewport.FocusActorByLabel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorFocusActorByLabelTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UWorld* EditorWorld = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!EditorWorld)
	{
		AddInfo(TEXT("No editor world available — skipping focus_actor label test"));
		return true;
	}

	FString ActorLabel;
	for (TActorIterator<AActor> It(EditorWorld); It; ++It)
	{
		FString Label = (*It)->GetActorLabel();
		if (!Label.IsEmpty())
		{
			ActorLabel = Label;
			break;
		}
	}

	if (ActorLabel.IsEmpty())
	{
		AddInfo(TEXT("No actors with labels in editor world — skipping"));
		return true;
	}

	FCortexEditorCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("actor_path"), ActorLabel);

	const FCortexCommandResult Result = Handler.Execute(TEXT("focus_actor"), Params);
	TestTrue(
		FString::Printf(TEXT("focus_actor by label '%s' should succeed"), *ActorLabel),
		Result.bSuccess
	);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorFocusActorSharedLabelTest,
	"Cortex.Editor.Viewport.FocusActorSharedLabelIsRefused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorFocusActorSharedLabelTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UWorld* EditorWorld = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!TestNotNull(TEXT("Editor world"), EditorWorld))
	{
		return false;
	}

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.ObjectFlags |= RF_Transient;
	AActor* First = EditorWorld->SpawnActor<AActor>(SpawnParameters);
	AActor* Second = EditorWorld->SpawnActor<AActor>(SpawnParameters);
	ON_SCOPE_EXIT
	{
		if (First)
		{
			EditorWorld->DestroyActor(First);
		}
		if (Second)
		{
			EditorWorld->DestroyActor(Second);
		}
	};
	if (!TestNotNull(TEXT("First actor"), First) || !TestNotNull(TEXT("Second actor"), Second))
	{
		return false;
	}
	const FString Label = TEXT("CortexFocusSharedLabel");
	First->SetActorLabel(Label);
	Second->SetActorLabel(Label);

	FCortexEditorCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("actor_path"), Label);

	const FCortexCommandResult Result = Handler.Execute(TEXT("focus_actor"), Params);
	TestFalse(TEXT("A shared label is not focused"), Result.bSuccess);
	TestEqual(TEXT("Error code"), Result.ErrorCode, CortexErrorCodes::AmbiguousActor);
	const TArray<TSharedPtr<FJsonValue>>* Matches = nullptr;
	TestTrue(TEXT("The error lists both matches"),
		Result.ErrorDetails.IsValid()
		&& Result.ErrorDetails->TryGetArrayField(TEXT("matches"), Matches)
		&& Matches->Num() == 2);

	Params->SetStringField(TEXT("actor_path"), Second->GetPathName());
	TestTrue(TEXT("The object path still focuses one of them"),
		Handler.Execute(TEXT("focus_actor"), Params).bSuccess);

	Params->SetStringField(TEXT("actor_path"), Second->GetName());
	TestTrue(TEXT("A unique internal name focuses its actor"),
		Handler.Execute(TEXT("focus_actor"), Params).bSuccess);

	Params->SetStringField(TEXT("actor_path"), TEXT("CortexFocusNoSuchActor"));
	TestEqual(TEXT("A missing actor is reported"),
		Handler.Execute(TEXT("focus_actor"), Params).ErrorCode, CortexErrorCodes::ActorNotFound);
	return true;
}
