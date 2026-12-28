#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "ICortexDomainHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace CortexRouterSuggestionTest
{
	/** Answers its declared commands and refuses the rest, as domain handlers do. */
	class FNamedHandler : public ICortexDomainHandler
	{
	public:
		explicit FNamedHandler(std::initializer_list<const TCHAR*> InNames)
		{
			for (const TCHAR* Name : InNames)
			{
				Names.Add(Name);
			}
		}

		virtual FCortexCommandResult Execute(
			const FString& Command,
			const TSharedPtr<FJsonObject>& Params,
			FDeferredResponseCallback DeferredCallback = nullptr) override
		{
			(void)Params;
			(void)DeferredCallback;
			if (Names.Contains(Command))
			{
				TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
				Data->SetStringField(TEXT("ran"), Command);
				return FCortexCommandRouter::Success(Data);
			}
			return FCortexCommandRouter::Error(CortexErrorCodes::UnknownCommand, TEXT("unknown command"));
		}

		virtual TArray<FCortexCommandInfo> GetSupportedCommands() const override
		{
			TArray<FCortexCommandInfo> Commands;
			for (const FString& Name : Names)
			{
				Commands.Add(FCortexCommandInfo{ *Name, TEXT("probe") });
			}
			return Commands;
		}

		TArray<FString> Names;
	};

	void Register(FCortexCommandRouter& Router)
	{
		Router.RegisterDomain(TEXT("graph"), TEXT("Graph"), TEXT("1.0.0"),
			MakeShared<FNamedHandler>(std::initializer_list<const TCHAR*>{ TEXT("search_nodes"), TEXT("get_subgraph"), TEXT("list_graphs") }));
		Router.RegisterDomain(TEXT("reflect"), TEXT("Reflect"), TEXT("1.0.0"),
			MakeShared<FNamedHandler>(std::initializer_list<const TCHAR*>{ TEXT("get_referencers"), TEXT("find_usages") }));
		Router.RegisterDomain(TEXT("object"), TEXT("Object"), TEXT("1.0.0"),
			MakeShared<FNamedHandler>(std::initializer_list<const TCHAR*>{ TEXT("get"), TEXT("set") }));
	}

	TArray<FString> Suggestions(const FCortexCommandResult& Result, const TCHAR* Field = TEXT("did_you_mean"))
	{
		TArray<FString> Names;
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (Result.ErrorDetails.IsValid() && Result.ErrorDetails->TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				Names.Add(Value->AsString());
			}
		}
		return Names;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexRouterSuggestionUnknownCommandTest,
	"Cortex.Core.Router.Suggestions.UnknownCommandNamesCloseOnes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexRouterSuggestionUnknownCommandTest::RunTest(const FString& Parameters)
{
	using namespace CortexRouterSuggestionTest;
	(void)Parameters;
	FCortexCommandRouter Router;
	Register(Router);

	const FCortexCommandResult OtherDomain = Router.Execute(TEXT("graph.find_usages"), nullptr);
	TestEqual(TEXT("still UNKNOWN_COMMAND"), OtherDomain.ErrorCode, FString(CortexErrorCodes::UnknownCommand));
	TestTrue(TEXT("same name in another domain is suggested"), Suggestions(OtherDomain).Contains(TEXT("reflect.find_usages")));
	TestTrue(TEXT("the message carries the suggestion"), OtherDomain.ErrorMessage.Contains(TEXT("reflect.find_usages")));

	const FCortexCommandResult Misspelled = Router.Execute(TEXT("reflect.find_references"), nullptr);
	TestTrue(TEXT("a near name is suggested"), Suggestions(Misspelled).Contains(TEXT("reflect.get_referencers")));

	const FCortexCommandResult Nothing = Router.Execute(TEXT("graph.export"), nullptr);
	TestTrue(TEXT("no close name lists the domain's commands"),
		Suggestions(Nothing, TEXT("domain_commands")).Contains(TEXT("search_nodes")));
	TestTrue(TEXT("the message lists them"), Nothing.ErrorMessage.Contains(TEXT("search_nodes")));

	const FCortexCommandResult Bare = Router.Execute(TEXT("search_nodes"), nullptr);
	TestTrue(TEXT("a name without a domain suggests the qualified one"), Suggestions(Bare).Contains(TEXT("graph.search_nodes")));

	const FCortexCommandResult Domain = Router.Execute(TEXT("grap.get_subgraph"), nullptr);
	TestTrue(TEXT("an unknown domain suggests the command elsewhere"), Suggestions(Domain).Contains(TEXT("graph.get_subgraph")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexRouterSuggestionAliasTest,
	"Cortex.Core.Router.Suggestions.AliasesRunTheRealCommand",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexRouterSuggestionAliasTest::RunTest(const FString& Parameters)
{
	using namespace CortexRouterSuggestionTest;
	(void)Parameters;
	FCortexCommandRouter Router;
	Register(Router);

	const TPair<const TCHAR*, const TCHAR*> Aliases[] = {
		{ TEXT("graph.list_nodes"), TEXT("search_nodes") },
		{ TEXT("graph.get_node"), TEXT("get_subgraph") },
		{ TEXT("object.get_property"), TEXT("get") },
		{ TEXT("core.get_referencers"), TEXT("get_referencers") },
	};
	for (const TPair<const TCHAR*, const TCHAR*>& Alias : Aliases)
	{
		const FCortexCommandResult Result = Router.Execute(Alias.Key, nullptr);
		TestTrue(*FString::Printf(TEXT("%s runs"), Alias.Key), Result.bSuccess);
		if (Result.Data.IsValid())
		{
			TestEqual(*FString::Printf(TEXT("%s runs the real command"), Alias.Key), Result.Data->GetStringField(TEXT("ran")), FString(Alias.Value));
		}
	}
	return true;
}

#endif
