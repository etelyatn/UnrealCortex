#include "Misc/AutomationTest.h"
#include "CortexBatchMutation.h"
#include "CortexCommandRouter.h"
#include "CortexCoreCommandHandler.h"
#include "ICortexDomainHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace
{
class FCortexIssue363SchemaHandler : public ICortexDomainHandler
{
public:
	virtual FCortexCommandResult Execute(
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback = nullptr) override
	{
		(void)Command;
		(void)Params;
		(void)DeferredCallback;
		return FCortexCommandRouter::Success(MakeShared<FJsonObject>());
	}

	virtual TArray<FCortexCommandInfo> GetSupportedCommands() const override
	{
		return {
			FCortexCommandInfo{ TEXT("batch_cmd"), TEXT("Issue 363 batch command") }
				.Optional(TEXT("actor"), TEXT("string"), TEXT("Single target; required unless items is used"))
				.OptionalBatchItems(
					TEXT("Batch items with target, confirm_class, expected_fingerprint"),
					TEXT("actor"),
					{ FCortexParamInfo{ TEXT("confirm_class"), TEXT("string"), false, TEXT("Expected actor class guard") } }),
		};
	}
};

const TSharedPtr<FJsonObject>* Issue363FindParam(const TSharedPtr<FJsonObject>& Command, const FString& Name)
{
	const TArray<TSharedPtr<FJsonValue>>* Params = nullptr;
	if (!Command.IsValid() || !Command->TryGetArrayField(TEXT("params"), Params) || Params == nullptr)
	{
		return nullptr;
	}
	for (const TSharedPtr<FJsonValue>& ParamValue : *Params)
	{
		const TSharedPtr<FJsonObject>* Param = nullptr;
		if (ParamValue.IsValid() && ParamValue->TryGetObject(Param) && Param != nullptr
			&& (*Param)->GetStringField(TEXT("name")) == Name)
		{
			return Param;
		}
	}
	return nullptr;
}

const TSharedPtr<FJsonObject>* Issue363FindCommand(const TSharedPtr<FJsonObject>& Domains, const FString& Domain, const FString& Command)
{
	const TSharedPtr<FJsonObject>* DomainObject = nullptr;
	const TArray<TSharedPtr<FJsonValue>>* Commands = nullptr;
	if (!Domains.IsValid()
		|| !Domains->TryGetObjectField(Domain, DomainObject) || DomainObject == nullptr
		|| !(*DomainObject)->TryGetArrayField(TEXT("commands"), Commands) || Commands == nullptr)
	{
		return nullptr;
	}
	for (const TSharedPtr<FJsonValue>& CommandValue : *Commands)
	{
		const TSharedPtr<FJsonObject>* CommandObject = nullptr;
		if (CommandValue.IsValid() && CommandValue->TryGetObject(CommandObject) && CommandObject != nullptr
			&& (*CommandObject)->GetStringField(TEXT("name")) == Command)
		{
			return CommandObject;
		}
	}
	return nullptr;
}

void Issue363TestItemSchema(FAutomationTestBase& Test, const TSharedPtr<FJsonObject>& Command)
{
	const TSharedPtr<FJsonObject>* ActorParam = Issue363FindParam(Command, TEXT("actor"));
	Test.TestTrue(TEXT("actor param is declared"), ActorParam != nullptr);
	if (ActorParam != nullptr)
	{
		Test.TestFalse(TEXT("actor param is optional next to items"), (*ActorParam)->GetBoolField(TEXT("required")));
	}

	const TSharedPtr<FJsonObject>* ItemsParam = Issue363FindParam(Command, TEXT("items"));
	Test.TestTrue(TEXT("items param is declared"), ItemsParam != nullptr);
	if (ItemsParam == nullptr)
	{
		return;
	}

	const TSharedPtr<FJsonObject>* ItemSchema = nullptr;
	Test.TestTrue(TEXT("items carries a nested item schema"),
		(*ItemsParam)->TryGetObjectField(TEXT("item_schema"), ItemSchema) && ItemSchema != nullptr);
	if (ItemSchema == nullptr)
	{
		return;
	}

	const TArray<TSharedPtr<FJsonValue>>* Fields = nullptr;
	Test.TestTrue(TEXT("item schema lists fields"), (*ItemSchema)->TryGetArrayField(TEXT("fields"), Fields) && Fields != nullptr);
	if (Fields == nullptr)
	{
		return;
	}

	auto FindField = [Fields](const FString& Name) -> const TSharedPtr<FJsonObject>*
	{
		for (const TSharedPtr<FJsonValue>& FieldValue : *Fields)
		{
			const TSharedPtr<FJsonObject>* Field = nullptr;
			if (FieldValue.IsValid() && FieldValue->TryGetObject(Field) && Field != nullptr
				&& (*Field)->GetStringField(TEXT("name")) == Name)
			{
				return Field;
			}
		}
		return nullptr;
	};

	const TSharedPtr<FJsonObject>* TargetField = FindField(TEXT("target"));
	Test.TestTrue(TEXT("item schema declares target"), TargetField != nullptr);
	if (TargetField != nullptr)
	{
		Test.TestTrue(TEXT("target is required per item"), (*TargetField)->GetBoolField(TEXT("required")));
		Test.TestTrue(TEXT("target description names the alias"),
			(*TargetField)->GetStringField(TEXT("description")).Contains(TEXT("actor")));
	}
	Test.TestTrue(TEXT("item schema declares the command field"), FindField(TEXT("confirm_class")) != nullptr);
	Test.TestTrue(TEXT("item schema declares expected_fingerprint"), FindField(TEXT("expected_fingerprint")) != nullptr);
}

TSharedPtr<FJsonObject> Issue363Item(const TArray<TPair<FString, FString>>& Fields)
{
	TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
	for (const TPair<FString, FString>& Field : Fields)
	{
		Item->SetStringField(Field.Key, Field.Value);
	}
	return Item;
}

TSharedPtr<FJsonObject> Issue363BatchParams(const TArray<TSharedPtr<FJsonValue>>& Items)
{
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetArrayField(TEXT("items"), Items);
	return Params;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexIssue363BatchItemAliasTest,
	"Cortex.Core.Issue363.BatchItemAlias",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** #363: the flat single-target key is accepted inside items as an alias of target. */
bool FCortexIssue363BatchItemAliasTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexBatchMutationRequest ActorRequest;
	FCortexCommandResult ActorError;
	TArray<TSharedPtr<FJsonValue>> ActorItems;
	ActorItems.Add(MakeShared<FJsonValueObject>(Issue363Item({
		{ TEXT("actor"), TEXT("Bench_Light") },
		{ TEXT("confirm_class"), TEXT("PointLight") }
	})));
	TestTrue(TEXT("actor alias parses as a batch target"),
		FCortexBatchMutation::ParseRequest(Issue363BatchParams(ActorItems), TEXT("actor"), ActorRequest, ActorError));
	TestEqual(TEXT("actor alias produces one item"), ActorRequest.Items.Num(), 1);
	if (ActorRequest.Items.Num() == 1)
	{
		TestEqual(TEXT("actor alias becomes the target"), ActorRequest.Items[0].Target, TEXT("Bench_Light"));
		TestFalse(TEXT("actor alias is not forwarded as an item field"),
			ActorRequest.Items[0].Params.IsValid() && ActorRequest.Items[0].Params->HasField(TEXT("actor")));
		TestEqual(TEXT("other item fields are forwarded"),
			ActorRequest.Items[0].Params->GetStringField(TEXT("confirm_class")), TEXT("PointLight"));
	}

	FCortexBatchMutationRequest AssetRequest;
	FCortexCommandResult AssetError;
	TArray<TSharedPtr<FJsonValue>> AssetItems;
	AssetItems.Add(MakeShared<FJsonValueObject>(Issue363Item({
		{ TEXT("asset_path"), TEXT("/Game/Test/Asset.Asset") }
	})));
	TestTrue(TEXT("asset_path alias parses as a batch target"),
		FCortexBatchMutation::ParseRequest(Issue363BatchParams(AssetItems), TEXT("asset_path"), AssetRequest, AssetError));
	TestEqual(TEXT("asset_path alias produces one item"), AssetRequest.Items.Num(), 1);
	if (AssetRequest.Items.Num() == 1)
	{
		TestEqual(TEXT("asset_path alias becomes the target"), AssetRequest.Items[0].Target, TEXT("/Game/Test/Asset.Asset"));
		TestFalse(TEXT("asset_path alias is not forwarded as an item field"),
			AssetRequest.Items[0].Params.IsValid() && AssetRequest.Items[0].Params->HasField(TEXT("asset_path")));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexIssue363BatchItemConflictTest,
	"Cortex.Core.Issue363.BatchItemConflict",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** #363: a dual target+alias item is refused when the values differ and accepted when equal; an empty target falls through to the alias. */
bool FCortexIssue363BatchItemConflictTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexBatchMutationRequest Request;
	FCortexCommandResult Error;
	TArray<TSharedPtr<FJsonValue>> Items;
	Items.Add(MakeShared<FJsonValueObject>(Issue363Item({
		{ TEXT("target"), TEXT("Bench_A") },
		{ TEXT("actor"), TEXT("Bench_B") }
	})));

	TestFalse(TEXT("conflicting target and actor are refused"),
		FCortexBatchMutation::ParseRequest(Issue363BatchParams(Items), TEXT("actor"), Request, Error));
	TestEqual(TEXT("conflict uses INVALID_FIELD"), Error.ErrorCode, CortexErrorCodes::InvalidField);
	TestTrue(TEXT("conflict message names target"), Error.ErrorMessage.Contains(TEXT("target")));
	TestTrue(TEXT("conflict message names actor"), Error.ErrorMessage.Contains(TEXT("actor")));

	{
		FCortexBatchMutationRequest EqualRequest;
		FCortexCommandResult EqualError;
		TArray<TSharedPtr<FJsonValue>> EqualItems;
		EqualItems.Add(MakeShared<FJsonValueObject>(Issue363Item({
			{ TEXT("target"), TEXT("Bench_A") },
			{ TEXT("actor"), TEXT("Bench_A") }
		})));

		TestTrue(TEXT("equal target and actor are accepted"),
			FCortexBatchMutation::ParseRequest(Issue363BatchParams(EqualItems), TEXT("actor"), EqualRequest, EqualError));
		TestEqual(TEXT("equal values resolve to one item"), EqualRequest.Items.Num(), 1);
		if (EqualRequest.Items.Num() == 1)
		{
			TestEqual(TEXT("equal values keep the shared target"), EqualRequest.Items[0].Target, TEXT("Bench_A"));
		}
	}

	{
		FCortexBatchMutationRequest EmptyRequest;
		FCortexCommandResult EmptyError;
		TArray<TSharedPtr<FJsonValue>> EmptyItems;
		EmptyItems.Add(MakeShared<FJsonValueObject>(Issue363Item({
			{ TEXT("target"), TEXT("") },
			{ TEXT("actor"), TEXT("Bench_B") }
		})));

		TestTrue(TEXT("an empty target falls through to the actor alias"),
			FCortexBatchMutation::ParseRequest(Issue363BatchParams(EmptyItems), TEXT("actor"), EmptyRequest, EmptyError));
		TestEqual(TEXT("empty target produces one item"), EmptyRequest.Items.Num(), 1);
		if (EmptyRequest.Items.Num() == 1)
		{
			TestEqual(TEXT("empty target does not mask the alias"), EmptyRequest.Items[0].Target, TEXT("Bench_B"));
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexIssue363BatchItemDiagnosticsTest,
	"Cortex.Core.Issue363.BatchItemDiagnostics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** #363: item-shape refusals state the required key and the accepted alias. */
bool FCortexIssue363BatchItemDiagnosticsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	{
		FCortexBatchMutationRequest Request;
		FCortexCommandResult Error;
		TArray<TSharedPtr<FJsonValue>> Items;
		Items.Add(MakeShared<FJsonValueString>(TEXT("Bench_Light")));

		TestFalse(TEXT("a string item is refused"),
			FCortexBatchMutation::ParseRequest(Issue363BatchParams(Items), TEXT("actor"), Request, Error));
		TestEqual(TEXT("string item uses INVALID_FIELD"), Error.ErrorCode, CortexErrorCodes::InvalidField);
		TestTrue(TEXT("string item message names target"), Error.ErrorMessage.Contains(TEXT("target")));
		TestTrue(TEXT("string item message names actor"), Error.ErrorMessage.Contains(TEXT("actor")));
	}

	{
		FCortexBatchMutationRequest Request;
		FCortexCommandResult Error;
		TArray<TSharedPtr<FJsonValue>> Items;
		Items.Add(MakeShared<FJsonValueObject>(MakeShared<FJsonObject>()));

		TestFalse(TEXT("an item without a target is refused"),
			FCortexBatchMutation::ParseRequest(Issue363BatchParams(Items), TEXT("actor"), Request, Error));
		TestEqual(TEXT("missing target uses INVALID_FIELD"), Error.ErrorCode, CortexErrorCodes::InvalidField);
		TestTrue(TEXT("missing target message names target"), Error.ErrorMessage.Contains(TEXT("target")));
		TestTrue(TEXT("missing target message names actor"), Error.ErrorMessage.Contains(TEXT("actor")));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexIssue363BatchItemTypeTest,
	"Cortex.Core.Issue363.BatchItemType",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** #363: a present-but-not-string target or alias is refused, never silently ignored. */
bool FCortexIssue363BatchItemTypeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	{
		FCortexBatchMutationRequest Request;
		FCortexCommandResult Error;
		TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetObjectField(TEXT("target"), MakeShared<FJsonObject>());
		Item->SetStringField(TEXT("actor"), TEXT("Bench_Light"));
		TArray<TSharedPtr<FJsonValue>> Items;
		Items.Add(MakeShared<FJsonValueObject>(Item));

		TestFalse(TEXT("non-string target is refused even when the alias is usable"),
			FCortexBatchMutation::ParseRequest(Issue363BatchParams(Items), TEXT("actor"), Request, Error));
		TestEqual(TEXT("non-string target uses INVALID_FIELD"), Error.ErrorCode, CortexErrorCodes::InvalidField);
		TestTrue(TEXT("non-string target message names target"), Error.ErrorMessage.Contains(TEXT("target")));
	}

	{
		FCortexBatchMutationRequest Request;
		FCortexCommandResult Error;
		TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("target"), TEXT("Bench_Light"));
		Item->SetObjectField(TEXT("actor"), MakeShared<FJsonObject>());
		TArray<TSharedPtr<FJsonValue>> Items;
		Items.Add(MakeShared<FJsonValueObject>(Item));

		TestFalse(TEXT("non-string alias is refused even when target is usable"),
			FCortexBatchMutation::ParseRequest(Issue363BatchParams(Items), TEXT("actor"), Request, Error));
		TestEqual(TEXT("non-string alias uses INVALID_FIELD"), Error.ErrorCode, CortexErrorCodes::InvalidField);
		TestTrue(TEXT("non-string alias message names actor"), Error.ErrorMessage.Contains(TEXT("actor")));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexIssue363BatchItemSchemaTest,
	"Cortex.Core.Issue363.BatchItemSchema",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** #363: operation schema and capabilities publish the nested batch item shape. */
bool FCortexIssue363BatchItemSchemaTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"),
		MakeShared<FCortexIssue363SchemaHandler>());
	Router.RegisterDomain(TEXT("core"), TEXT("Cortex Core"), TEXT("1.0.1"),
		MakeShared<FCortexCoreCommandHandler>(&Router));

	TSharedPtr<FJsonObject> SchemaParams = MakeShared<FJsonObject>();
	SchemaParams->SetStringField(TEXT("domain"), TEXT("graph"));
	SchemaParams->SetStringField(TEXT("command"), TEXT("batch_cmd"));
	const FCortexCommandResult SchemaResult = Router.Execute(TEXT("core.get_operation_schema"), SchemaParams);
	TestTrue(TEXT("live operation schema succeeds"), SchemaResult.bSuccess);
	if (SchemaResult.bSuccess)
	{
		Issue363TestItemSchema(*this, SchemaResult.Data);
	}

	const FCortexCommandResult CapsResult = Router.Execute(TEXT("get_capabilities"), MakeShared<FJsonObject>());
	TestTrue(TEXT("live capabilities succeed"), CapsResult.bSuccess);
	if (CapsResult.bSuccess && CapsResult.Data.IsValid())
	{
		const TSharedPtr<FJsonObject>* Domains = nullptr;
		TestTrue(TEXT("capabilities publish domains"),
			CapsResult.Data->TryGetObjectField(TEXT("domains"), Domains) && Domains != nullptr);
		if (Domains != nullptr)
		{
			const TSharedPtr<FJsonObject>* Command = Issue363FindCommand(*Domains, TEXT("graph"), TEXT("batch_cmd"));
			TestTrue(TEXT("capabilities publish the batch command"), Command != nullptr);
			if (Command != nullptr)
			{
				Issue363TestItemSchema(*this, *Command);
			}
		}
	}

	return true;
}
