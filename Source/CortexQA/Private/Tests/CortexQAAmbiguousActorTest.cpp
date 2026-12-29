#include "Misc/AutomationTest.h"

#include "CortexQAConditionUtils.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQAAmbiguousActorTest,
	"Cortex.QA.Actor.SharedLabelIsRefused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQAAmbiguousActorTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UWorld* World = UWorld::CreateWorld(EWorldType::Editor, false);
	if (!TestNotNull(TEXT("Transient world created"), World))
	{
		return false;
	}
	ON_SCOPE_EXIT
	{
		World->DestroyWorld(false);
	};

	AActor* First = World->SpawnActor<AActor>();
	AActor* Second = World->SpawnActor<AActor>();
	if (!TestNotNull(TEXT("First actor"), First) || !TestNotNull(TEXT("Second actor"), Second))
	{
		return false;
	}
	First->SetActorLabel(TEXT("CortexQASharedLabel"));
	Second->SetActorLabel(TEXT("CortexQASharedLabel"));

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("type"), TEXT("actor_hidden"));
	Params->SetStringField(TEXT("actor"), TEXT("CortexQASharedLabel"));
	const FCortexQAConditionEvalResult Result = FCortexQAConditionUtils::Evaluate(World, Params);

	TestFalse(TEXT("A shared label is not evaluated"), Result.bValid);
	TestEqual(TEXT("Error code"), Result.ErrorCode, CortexErrorCodes::AmbiguousActor);
	TestTrue(TEXT("The error lists the matches"), Result.ErrorDetails.IsValid() && Result.ErrorDetails->HasField(TEXT("matches")));
	return true;
}
