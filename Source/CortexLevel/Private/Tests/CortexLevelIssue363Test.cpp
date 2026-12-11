#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexLevelCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"

namespace
{
	FCortexCommandRouter CreateIssue363LevelRouter()
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("level"), TEXT("Cortex Level"), TEXT("1.0.1"),
			MakeShared<FCortexLevelCommandHandler>());
		return Router;
	}

	TSharedPtr<FJsonObject> Issue363SpawnParams(const FString& Label)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("class_name"), TEXT("PointLight"));
		TArray<TSharedPtr<FJsonValue>> Location;
		Location.Add(MakeShared<FJsonValueNumber>(0.0));
		Location.Add(MakeShared<FJsonValueNumber>(0.0));
		Location.Add(MakeShared<FJsonValueNumber>(0.0));
		Params->SetArrayField(TEXT("location"), Location);
		Params->SetStringField(TEXT("label"), Label);
		return Params;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexLevelIssue363BatchAliasTest,
	"Cortex.Level.Issue363.BatchItemAlias",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** #363: level.delete_actor accepts the flat actor key inside batch items. */
bool FCortexLevelIssue363BatchAliasTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	if (!GEditor)
	{
		AddInfo(TEXT("No editor - skipping"));
		return true;
	}

	FCortexCommandRouter Router = CreateIssue363LevelRouter();

	TArray<FString> SpawnedNames;
	for (const TCHAR* Label : { TEXT("Issue363AliasA"), TEXT("Issue363AliasB") })
	{
		const FCortexCommandResult SpawnResult = Router.Execute(TEXT("level.spawn_actor"), Issue363SpawnParams(Label));
		if (!TestTrue(FString::Printf(TEXT("spawn %s succeeds"), Label), SpawnResult.bSuccess))
		{
			break;
		}
		SpawnedNames.Add(SpawnResult.Data->GetStringField(TEXT("name")));
	}

	if (SpawnedNames.Num() == 2)
	{
		TArray<TSharedPtr<FJsonValue>> Items;
		for (const FString& Name : SpawnedNames)
		{
			TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("actor"), Name);
			Items.Add(MakeShared<FJsonValueObject>(Item));
		}
		TSharedPtr<FJsonObject> DeleteParams = MakeShared<FJsonObject>();
		DeleteParams->SetArrayField(TEXT("items"), Items);

		const FCortexCommandResult DeleteResult = Router.Execute(TEXT("level.delete_actor"), DeleteParams);
		TestTrue(TEXT("batched delete_actor with actor alias succeeds"), DeleteResult.bSuccess);
		if (DeleteResult.Data.IsValid())
		{
			TestEqual(TEXT("batch committed"), DeleteResult.Data->GetStringField(TEXT("status")), TEXT("committed"));
			const TArray<TSharedPtr<FJsonValue>>* PerItem = nullptr;
			TestTrue(TEXT("batch reports per-item results"), DeleteResult.Data->TryGetArrayField(TEXT("per_item"), PerItem));
			TestEqual(TEXT("one result per item"), PerItem ? PerItem->Num() : 0, 2);
		}

		for (const FString& Name : SpawnedNames)
		{
			TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
			GetParams->SetStringField(TEXT("actor"), Name);
			const FCortexCommandResult GetResult = Router.Execute(TEXT("level.get_actor"), GetParams);
			TestFalse(FString::Printf(TEXT("%s is deleted"), *Name), GetResult.bSuccess);
		}
	}

	// A failed assertion path must not leave the test actors behind.
	for (const FString& Name : SpawnedNames)
	{
		TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
		GetParams->SetStringField(TEXT("actor"), Name);
		if (Router.Execute(TEXT("level.get_actor"), GetParams).bSuccess)
		{
			TSharedPtr<FJsonObject> Cleanup = MakeShared<FJsonObject>();
			Cleanup->SetStringField(TEXT("actor"), Name);
			Router.Execute(TEXT("level.delete_actor"), Cleanup);
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexLevelIssue363BatchItemSchemaTest,
	"Cortex.Level.Issue363.BatchItemSchema",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** #363: every level batch command declares an optional singular target and its per-item fields. */
bool FCortexLevelIssue363BatchItemSchemaTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexLevelCommandHandler Handler;
	const TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();

	auto CheckCommand = [this, &Commands](const FString& Name, const TArray<FString>& ExpectedItemFields)
	{
		const FCortexCommandInfo* Command = Commands.FindByPredicate(
			[&Name](const FCortexCommandInfo& Candidate) { return Candidate.Name == Name; });
		if (!TestTrue(FString::Printf(TEXT("%s is declared"), *Name), Command != nullptr))
		{
			return;
		}

		TestEqual(FString::Printf(TEXT("%s accepts actor inside items"), *Name), Command->BatchTargetAlias, TEXT("actor"));

		const FCortexParamInfo* ActorParam = Command->Params.FindByPredicate(
			[](const FCortexParamInfo& Param) { return Param.Name == TEXT("actor"); });
		if (TestTrue(FString::Printf(TEXT("%s declares actor"), *Name), ActorParam != nullptr))
		{
			TestFalse(FString::Printf(TEXT("%s actor is optional next to items"), *Name), ActorParam->bRequired);
		}

		const FCortexParamInfo* TargetParam = Command->BatchItemParams.FindByPredicate(
			[](const FCortexParamInfo& Param) { return Param.Name == TEXT("target"); });
		if (TestTrue(FString::Printf(TEXT("%s item schema declares target"), *Name), TargetParam != nullptr))
		{
			TestTrue(FString::Printf(TEXT("%s item target is required"), *Name), TargetParam->bRequired);
			TestTrue(FString::Printf(TEXT("%s item target names actor alias"), *Name),
				TargetParam->Description.Contains(TEXT("actor")));
		}
		TestTrue(FString::Printf(TEXT("%s item schema declares expected_fingerprint"), *Name),
			Command->BatchItemParams.ContainsByPredicate(
				[](const FCortexParamInfo& Param) { return Param.Name == TEXT("expected_fingerprint"); }));

		for (const FString& Field : ExpectedItemFields)
		{
			TestTrue(FString::Printf(TEXT("%s item schema declares %s"), *Name, *Field),
				Command->BatchItemParams.ContainsByPredicate(
					[&Field](const FCortexParamInfo& Param) { return Param.Name == Field; }));
		}
	};

	CheckCommand(TEXT("delete_actor"), { TEXT("confirm_class") });
	CheckCommand(TEXT("duplicate_actor"), { TEXT("offset") });
	CheckCommand(TEXT("rename_actor"), { TEXT("label") });
	CheckCommand(TEXT("set_component_property"), { TEXT("component"), TEXT("property"), TEXT("value") });
	CheckCommand(TEXT("attach_actor"), { TEXT("parent"), TEXT("socket") });
	CheckCommand(TEXT("detach_actor"), {});
	CheckCommand(TEXT("set_tags"), { TEXT("tags") });
	CheckCommand(TEXT("set_folder"), { TEXT("folder") });

	return true;
}
