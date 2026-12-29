// Issue 502: object.find, object.call and the live-object selectors.

#include "Misc/AutomationTest.h"

#include "CortexCommandRouter.h"
#include "CortexObjectCommandHandler.h"
#include "CortexObjectLiveOpsTestTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Subsystems/WorldSubsystem.h"
#include "Tests/AutomationEditorCommon.h"
#include "UObject/Package.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace
{
	FCortexCommandResult RunLiveCommand(const FString& Command, const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(
			TEXT("object"), TEXT("Cortex Object"), TEXT("1.0.0"), MakeShared<FCortexObjectCommandHandler>());
		return Router.Execute(FString::Printf(TEXT("object.%s"), *Command), Params);
	}

	TSharedPtr<FJsonObject> ParseParams(const FString& Json)
	{
		TSharedPtr<FJsonObject> Params;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		FJsonSerializer::Deserialize(Reader, Params);
		check(Params.IsValid());
		return Params;
	}

	TSharedPtr<FJsonObject> CallParams(const UObject* Target, const TCHAR* Function, const FString& ArgsJson = TEXT("{}"))
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("object_path"), Target->GetPathName());
		Params->SetStringField(TEXT("function"), Function);
		Params->SetObjectField(TEXT("args"), ParseParams(ArgsJson));
		return Params;
	}

	FString OutputValue(const FCortexCommandResult& Result, const TCHAR* Name)
	{
		const TSharedPtr<FJsonObject>* Outputs = nullptr;
		FString Value;
		if (Result.Data.IsValid() && Result.Data->TryGetObjectField(TEXT("outputs"), Outputs))
		{
			(*Outputs)->TryGetStringField(Name, Value);
		}
		return Value;
	}

	TArray<TSharedPtr<FJsonObject>> FoundObjects(const FCortexCommandResult& Result)
	{
		TArray<TSharedPtr<FJsonObject>> Objects;
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (Result.Data.IsValid() && Result.Data->TryGetArrayField(TEXT("objects"), Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				Objects.Add(Value->AsObject());
			}
		}
		return Objects;
	}

	bool ContainsPath(const FCortexCommandResult& Result, const UObject* Object)
	{
		return FoundObjects(Result).ContainsByPredicate([Object](const TSharedPtr<FJsonObject>& Entry)
		{
			return Entry->GetStringField(TEXT("object_path")) == Object->GetPathName();
		});
	}

	ACortexObjectCallTestActor* SpawnTestActor(UWorld* World, const TCHAR* Label)
	{
		FActorSpawnParameters SpawnParameters;
		SpawnParameters.ObjectFlags = RF_Transient;
		ACortexObjectCallTestActor* Actor = World->SpawnActor<ACortexObjectCallTestActor>(SpawnParameters);
		if (Actor != nullptr)
		{
			Actor->SetActorLabel(Label);
		}
		return Actor;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectLiveEditorWorldTest,
	"Cortex.Core.Object.Live.EditorWorld",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectLiveEditorWorldTest::RunTest(const FString& Parameters)
{
	if (GEditor == nullptr || GEditor->PlayWorld != nullptr)
	{
		AddError(TEXT("The test requires an editor with no running play session"));
		return false;
	}

	UWorld* World = GEditor->GetEditorWorldContext().World();
	const bool bWasDirty = World->GetOutermost()->IsDirty();
	ACortexObjectCallTestActor* Actor = SpawnTestActor(World, TEXT("CortexEditorFindTarget"));
	if (!TestNotNull(TEXT("test actor spawned"), Actor))
	{
		return false;
	}

	const FCortexCommandResult Found = RunLiveCommand(TEXT("find"), ParseParams(
		TEXT("{\"class\":\"CortexObjectCallTestActor\",\"world\":\"editor\",\"properties\":[\"Counter\",\"Missing\"]}")));
	TestTrue(TEXT("find succeeds in the editor world"), Found.bSuccess);
	TestTrue(TEXT("find returns the spawned actor"), ContainsPath(Found, Actor));
	const TArray<TSharedPtr<FJsonObject>> Objects = FoundObjects(Found);
	if (Objects.Num() == 1)
	{
		TestEqual(TEXT("label"), Objects[0]->GetStringField(TEXT("label")), FString(TEXT("CortexEditorFindTarget")));
		TestEqual(TEXT("selected property"),
			Objects[0]->GetObjectField(TEXT("properties"))->GetStringField(TEXT("Counter")), FString(TEXT("3")));
		TestTrue(TEXT("unresolved property is reported"), Objects[0]->HasField(TEXT("errors")));
	}
	else
	{
		AddError(FString::Printf(TEXT("expected one test actor, found %d"), Objects.Num()));
	}

	TestEqual(TEXT("pie world without play session"),
		RunLiveCommand(TEXT("find"), ParseParams(TEXT("{\"class\":\"Actor\"}"))).ErrorCode,
		CortexErrorCodes::PIENotActive);
	TestEqual(TEXT("unknown world"),
		RunLiveCommand(TEXT("find"), ParseParams(TEXT("{\"class\":\"Actor\",\"world\":\"game\"}"))).ErrorCode,
		CortexErrorCodes::InvalidField);
	TestEqual(TEXT("missing class"),
		RunLiveCommand(TEXT("find"), ParseParams(TEXT("{}"))).ErrorCode, CortexErrorCodes::InvalidField);
	TestEqual(TEXT("unknown class"),
		RunLiveCommand(TEXT("find"), ParseParams(
			TEXT("{\"class\":\"CortexNoSuchClass\",\"world\":\"editor\"}"))).ErrorCode,
		CortexErrorCodes::ClassNotFound);
	TestEqual(TEXT("limit out of range"),
		RunLiveCommand(TEXT("find"), ParseParams(
			TEXT("{\"class\":\"Actor\",\"world\":\"editor\",\"limit\":0}"))).ErrorCode,
		CortexErrorCodes::InvalidField);
	TestEqual(TEXT("call without play session"),
		RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("SetCounter"), TEXT("{\"NewCounter\":9}"))).ErrorCode,
		CortexErrorCodes::PIENotActive);
	TestEqual(TEXT("refused call changed nothing"), Actor->Counter, 3);

	FCortexCommandRouter BatchRouter;
	BatchRouter.RegisterDomain(
		TEXT("object"), TEXT("Cortex Object"), TEXT("1.0.0"), MakeShared<FCortexObjectCommandHandler>());
	TSharedPtr<FJsonObject> Step = MakeShared<FJsonObject>();
	Step->SetStringField(TEXT("command"), TEXT("object.call"));
	Step->SetObjectField(TEXT("params"), CallParams(Actor, TEXT("SetCounter"), TEXT("{\"NewCounter\":9}")));
	TSharedPtr<FJsonObject> Batch = MakeShared<FJsonObject>();
	Batch->SetArrayField(TEXT("commands"), { MakeShared<FJsonValueObject>(Step) });
	const FCortexCommandResult Batched = BatchRouter.Execute(TEXT("batch"), Batch);
	const TArray<TSharedPtr<FJsonValue>>* Results = nullptr;
	if (TestTrue(TEXT("batch reports its step"),
		Batched.Data.IsValid() && Batched.Data->TryGetArrayField(TEXT("results"), Results) && Results->Num() == 1))
	{
		TestEqual(TEXT("object.call cannot run inside a batch"),
			(*Results)[0]->AsObject()->GetStringField(TEXT("error_code")), CortexErrorCodes::InvalidOperation);
	}
	TestEqual(TEXT("play-session selector without play session"),
		RunLiveCommand(TEXT("describe"), ParseParams(TEXT("{\"object_path\":\"pawn\"}"))).ErrorCode,
		CortexErrorCodes::PIENotActive);
	TestEqual(TEXT("a selector for a class that is no subsystem is a bad request"),
		RunLiveCommand(TEXT("describe"), ParseParams(
			TEXT("{\"object_path\":\"subsystem:PlayerController\"}"))).ErrorCode,
		CortexErrorCodes::InvalidField);
	TestTrue(TEXT("editor subsystem selector needs no play session"),
		RunLiveCommand(TEXT("describe"), ParseParams(
			TEXT("{\"object_path\":\"subsystem:AssetEditorSubsystem\",\"max_properties\":1}"))).bSuccess);

	TSharedPtr<FJsonObject> Word = ParseParams(TEXT("{\"property_path\":\"Counter\",\"value\":\"many\"}"));
	Word->SetStringField(TEXT("object_path"), Actor->GetPathName());
	TestEqual(TEXT("a word is not an integer"),
		RunLiveCommand(TEXT("set"), Word).ErrorCode, CortexErrorCodes::InvalidPropertyValue);
	TestEqual(TEXT("refused set changed nothing"), Actor->Counter, 3);

	World->DestroyActor(Actor);
	World->GetOutermost()->SetDirtyFlag(bWasDirty);
	return true;
}

namespace
{
	void CheckFindInPlay(FAutomationTestBase& Test, ACortexObjectCallTestActor* First, ACortexObjectCallTestActor* Second)
	{
		const FCortexCommandResult All = RunLiveCommand(TEXT("find"), ParseParams(
			TEXT("{\"class\":\"CortexObjectCallTestActor\"}")));
		Test.TestTrue(TEXT("find defaults to the play world"), All.bSuccess && ContainsPath(All, First) && ContainsPath(All, Second));

		const FCortexCommandResult Named = RunLiveCommand(TEXT("find"), ParseParams(
			TEXT("{\"class\":\"CortexObjectCallTestActor\",\"name_contains\":\"secondtarget\"}")));
		Test.TestTrue(TEXT("name_contains matches the label"),
			FoundObjects(Named).Num() == 1 && ContainsPath(Named, Second));

		const FCortexCommandResult Capped = RunLiveCommand(TEXT("find"), ParseParams(
			TEXT("{\"class\":\"CortexObjectCallTestActor\",\"limit\":1}")));
		Test.TestTrue(TEXT("limit truncates and keeps the total"),
			Capped.bSuccess && FoundObjects(Capped).Num() == 1
			&& Capped.Data->GetBoolField(TEXT("truncated")) && Capped.Data->GetIntegerField(TEXT("total")) == 2);

		TSharedPtr<FJsonObject> Inside = ParseParams(TEXT("{\"class\":\"/Script/Engine.SceneComponent\"}"));
		Inside->SetStringField(TEXT("outer"), First->GetPathName());
		const FCortexCommandResult Components = RunLiveCommand(TEXT("find"), Inside);
		Test.TestTrue(TEXT("outer limits matches to the object's own"),
			FoundObjects(Components).Num() == 1 && ContainsPath(Components, First->GetRootComponent()));
	}

	void CheckCallInPlay(FAutomationTestBase& Test, ACortexObjectCallTestActor* Actor)
	{
		const FCortexCommandResult Sum = RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("Add"), TEXT("{\"A\":2,\"B\":5}")));
		Test.TestEqual(TEXT("return value"), OutputValue(Sum, TEXT("ReturnValue")), FString(TEXT("7")));

		const FCortexCommandResult Defaulted = RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("Add"), TEXT("{\"A\":2}")));
		Test.TestEqual(TEXT("C++ default fills a missing input"), OutputValue(Defaulted, TEXT("ReturnValue")), FString(TEXT("12")));

		const FCortexCommandResult MathDefaults = RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("EchoDefaults")));
		Test.TestEqual(TEXT("vector default"), OutputValue(MathDefaults, TEXT("OutPoint")),
			FString(TEXT("(X=1.000000,Y=2.000000,Z=3.000000)")));
		Test.TestEqual(TEXT("rotator default"), OutputValue(MathDefaults, TEXT("OutTurn")),
			FString(TEXT("(Pitch=10.000000,Yaw=20.000000,Roll=30.000000)")));
		Test.TestEqual(TEXT("2D vector default"), OutputValue(MathDefaults, TEXT("OutSize")),
			FString(TEXT("(X=4.000000,Y=5.000000)")));
		Test.TestEqual(TEXT("color default"), OutputValue(MathDefaults, TEXT("OutTint")),
			FString(TEXT("(R=0.250000,G=0.500000,B=0.750000,A=1.000000)")));

		const FCortexCommandResult Described = RunLiveCommand(TEXT("call"),
			CallParams(Actor, TEXT("Describe"), TEXT("{\"Text\":\"ab c\"}")));
		Test.TestEqual(TEXT("string out param"), OutputValue(Described, TEXT("OutUpper")), FString(TEXT("AB C")));
		Test.TestEqual(TEXT("integer out param"), OutputValue(Described, TEXT("OutLength")), FString(TEXT("4")));

		const FCortexCommandResult Bumped = RunLiveCommand(TEXT("call"),
			CallParams(Actor, TEXT("Increment"), TEXT("{\"Value\":\"41\"}")));
		Test.TestEqual(TEXT("by-reference param comes back"), OutputValue(Bumped, TEXT("Value")), FString(TEXT("42")));

		const FCortexCommandResult Self = RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("GetSelf")));
		Test.TestEqual(TEXT("object output is a plain path"), OutputValue(Self, TEXT("ReturnValue")), Actor->GetPathName());

		Test.TestTrue(TEXT("setter runs"),
			RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("SetCounter"), TEXT("{\"NewCounter\":9}"))).bSuccess);
		Test.TestEqual(TEXT("setter side effect"), Actor->Counter, 9);

		const FCortexCommandResult Location = RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("GetActorLocation")));
		Test.TestTrue(TEXT("Blueprint display name finds the K2_ function"),
			Location.bSuccess && Location.Data->GetStringField(TEXT("function")) == TEXT("K2_GetActorLocation"));

		Test.TestEqual(TEXT("missing input without default"),
			RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("SetCounter"))).ErrorCode, CortexErrorCodes::InvalidField);
		Test.TestEqual(TEXT("unknown argument"),
			RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("SetCounter"), TEXT("{\"NewCounter\":1,\"Other\":2}"))).ErrorCode,
			CortexErrorCodes::InvalidField);
		Test.TestEqual(TEXT("unimportable argument"),
			RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("SetCounter"), TEXT("{\"NewCounter\":\"many\"}"))).ErrorCode,
			CortexErrorCodes::InvalidPropertyValue);
		Test.TestEqual(TEXT("refused calls changed nothing"), Actor->Counter, 9);
		const FCortexCommandResult Unknown = RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("Vanish")));
		Test.TestEqual(TEXT("unknown function"), Unknown.ErrorCode, CortexErrorCodes::FunctionNotFound);
		if (Test.TestTrue(TEXT("unknown function lists alternatives"), Unknown.ErrorDetails.IsValid()))
		{
			TArray<FString> Listed;
			Unknown.ErrorDetails->TryGetStringArrayField(TEXT("callable_functions"), Listed);
			Test.TestTrue(TEXT("the list has the class's own functions"), Listed.Contains(TEXT("Add")));
			Test.TestFalse(TEXT("the list omits functions call refuses"), Listed.Contains(TEXT("WaitForever")));
			Test.TestTrue(TEXT("the list reports how many there are"),
				Unknown.ErrorDetails->HasField(TEXT("callable_functions_total"))
				&& Unknown.ErrorDetails->GetIntegerField(TEXT("callable_functions_total")) >= Listed.Num());
		}
		const FCortexCommandResult TwoUnknown = RunLiveCommand(TEXT("call"),
			CallParams(Actor, TEXT("SetCounter"), TEXT("{\"NewCounter\":1,\"Zed\":2,\"Other\":3}")));
		Test.TestTrue(TEXT("every unknown argument is named"),
			TwoUnknown.ErrorMessage.Contains(TEXT("Other")) && TwoUnknown.ErrorMessage.Contains(TEXT("Zed")));
		Test.TestEqual(TEXT("an object the frame holds survives garbage collection inside the call"),
			OutputValue(RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("MakeThenCollect"))), TEXT("ReturnValue")),
			FString(TEXT("True")));
		Test.TestEqual(TEXT("function hidden from Blueprint"),
			RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("NotBlueprintCallable"))).ErrorCode,
			CortexErrorCodes::FunctionNotCallable);
		Test.TestEqual(TEXT("latent function"),
			RunLiveCommand(TEXT("call"), CallParams(Actor, TEXT("WaitForever"))).ErrorCode,
			CortexErrorCodes::UnsupportedOperation);
		Test.TestEqual(TEXT("object outside the play session"),
			RunLiveCommand(TEXT("call"), CallParams(GetDefault<ACortexObjectCallTestActor>(), TEXT("GetSelf"))).ErrorCode,
			CortexErrorCodes::InvalidOperation);
	}

	void CheckDestroyedTarget(FAutomationTestBase& Test, UWorld* World)
	{
		ACortexObjectCallTestActor* Doomed = SpawnTestActor(World, TEXT("CortexDestroyedTarget"));
		if (!Test.TestNotNull(TEXT("doomed actor spawned"), Doomed))
		{
			return;
		}
		const TSharedPtr<FJsonObject> Call = CallParams(Doomed, TEXT("SetCounter"), TEXT("{\"NewCounter\":9}"));
		TSharedPtr<FJsonObject> Describe = MakeShared<FJsonObject>();
		Describe->SetStringField(TEXT("object_path"), Doomed->GetPathName());
		World->DestroyActor(Doomed);

		Test.TestEqual(TEXT("no call on a destroyed object"),
			RunLiveCommand(TEXT("call"), Call).ErrorCode, CortexErrorCodes::ObjectNotFound);
		Test.TestEqual(TEXT("no read of a destroyed object"),
			RunLiveCommand(TEXT("describe"), Describe).ErrorCode, CortexErrorCodes::ObjectNotFound);
	}

	void CheckSelectorInPlay(FAutomationTestBase& Test, const FString& Selector, const UObject* Expected)
	{
		if (!Test.TestNotNull(*FString::Printf(TEXT("play session has a root for %s"), *Selector), Expected))
		{
			return;
		}
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("object_path"), Selector);
		Params->SetNumberField(TEXT("max_properties"), 1);
		const FCortexCommandResult Result = RunLiveCommand(TEXT("describe"), Params);
		Test.TestTrue(*FString::Printf(TEXT("%s resolves"), *Selector),
			Result.bSuccess && Result.Data->GetStringField(TEXT("object_path")) == Expected->GetPathName());
	}
}

DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(
	FCortexObjectLivePlayCommand, FAutomationTestBase*, Test, double, Deadline);

bool FCortexObjectLivePlayCommand::Update()
{
	UWorld* World = GEditor->PlayWorld;
	const APlayerController* Controller = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	if (World == nullptr || !World->HasBegunPlay() || Controller == nullptr || Controller->GetPawn() == nullptr)
	{
		if (FPlatformTime::Seconds() < Deadline)
		{
			return false;
		}
		Test->AddError(TEXT("The play session did not start with a possessed pawn in time"));
		return true;
	}

	ACortexObjectCallTestActor* First = SpawnTestActor(World, TEXT("CortexFirstTarget"));
	ACortexObjectCallTestActor* Second = SpawnTestActor(World, TEXT("CortexSecondTarget"));
	if (!Test->TestTrue(TEXT("test actors spawned in play"), First != nullptr && Second != nullptr))
	{
		return true;
	}

	CheckFindInPlay(*Test, First, Second);
	CheckCallInPlay(*Test, First);
	CheckDestroyedTarget(*Test, World);

	CheckSelectorInPlay(*Test, TEXT("player_controller"), Controller);
	CheckSelectorInPlay(*Test, TEXT("pawn"), Controller->GetPawn());
	CheckSelectorInPlay(*Test, TEXT("game_instance"), World->GetGameInstance());
	CheckSelectorInPlay(*Test, TEXT("game_state"), World->GetGameState());

	const TArray<UWorldSubsystem*> Subsystems = World->GetSubsystemArrayCopy<UWorldSubsystem>();
	if (Test->TestTrue(TEXT("play world has a subsystem"), Subsystems.Num() > 0))
	{
		CheckSelectorInPlay(*Test,
			FString::Printf(TEXT("subsystem:%s"), *Subsystems[0]->GetClass()->GetPathName()), Subsystems[0]);
	}

	World->DestroyActor(First);
	World->DestroyActor(Second);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectLivePlayTest,
	"Cortex.Core.Object.Live.PlaySession",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectLivePlayTest::RunTest(const FString& Parameters)
{
	if (GEditor == nullptr || GEditor->PlayWorld != nullptr)
	{
		AddError(TEXT("The test requires an editor with no running play session"));
		return false;
	}

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(/*bSimulateInEditor=*/ false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexObjectLivePlayCommand(this, FPlatformTime::Seconds() + 60.0));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
