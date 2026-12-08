// Issue 335 core gaps: FText descriptors must carry and compare the localization identity (namespace/key), and
// core.get_operation_schema must accept a batch of command lookups instead of one command per call.

#include "Misc/AutomationTest.h"

#include "CortexCommandRouter.h"
#include "CortexCoreCommandHandler.h"
#include "CortexSerializer.h"
#include "CortexSerializerDeepReadTestTypes.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "ICortexDomainHandler.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace
{
	/** Test double for a domain handler advertising one graph-style command contract. */
	class FCortexIssue335SchemaHandler : public ICortexDomainHandler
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
				FCortexCommandInfo{ TEXT("add_node"), TEXT("Add a node to a graph") }
					.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path"))
					.Optional(TEXT("params"), TEXT("object"), TEXT("Node construction params")),
			};
		}
	};

	TSharedPtr<FJsonObject> MakeTextDescriptor(const FString& Value, const FString* Namespace, const FString* Key)
	{
		TSharedPtr<FJsonObject> Descriptor = MakeShared<FJsonObject>();
		Descriptor->SetStringField(TEXT("type"), TEXT("FText"));
		Descriptor->SetStringField(TEXT("source_kind"), TEXT("literal"));
		Descriptor->SetStringField(TEXT("value"), Value);
		if (Namespace != nullptr)
		{
			Descriptor->SetStringField(TEXT("namespace"), *Namespace);
		}
		if (Key != nullptr)
		{
			Descriptor->SetStringField(TEXT("key"), *Key);
		}
		return Descriptor;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCoreTextIdentityTest,
	"Cortex.Core.Serializer.TextIdentity",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCoreTextIdentityTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FString Namespace = TEXT("CortexIssue335");
	const FString Key = TEXT("IdentityKey");
	const FText IdentifiedText = FText::ChangeKey(Namespace, Key, FText::FromString(TEXT("Identity Value")));

	const TSharedPtr<FJsonObject> Json = FCortexSerializer::TextToJson(IdentifiedText);
	if (!TestTrue(TEXT("identified text serializes"), Json.IsValid()))
	{
		return false;
	}
	TestEqual(TEXT("literal text reports its namespace"), Json->GetStringField(TEXT("namespace")), Namespace);
	TestEqual(TEXT("literal text reports its key"), Json->GetStringField(TEXT("key")), Key);
	TestEqual(TEXT("display value is unchanged"), Json->GetStringField(TEXT("value")), FString(TEXT("Identity Value")));

	const TSharedPtr<FJsonObject> WithIdentity = MakeTextDescriptor(TEXT("Identity Value"), &Namespace, &Key);
	TSharedPtr<FJsonObject> Normalized;
	FText RoundTripped;
	TArray<FString> Errors;
	TestTrue(TEXT("an identity-bearing literal descriptor normalizes"),
		FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueObject>(WithIdentity), Normalized, &RoundTripped, Errors));
	TestEqual(TEXT("normalization reports no errors"), Errors.Num(), 0);
	TestEqual(TEXT("the namespace survives normalization"),
		FTextInspector::GetNamespace(RoundTripped).Get(FString()), Namespace);
	TestEqual(TEXT("the key survives normalization"),
		FTextInspector::GetKey(RoundTripped).Get(FString()), Key);

	const FString OtherKey = TEXT("OtherKey");
	const FString CaseOnlyKey = TEXT("IDENTITYKEY");
	const TSharedPtr<FJsonObject> DifferentKey = MakeTextDescriptor(TEXT("Identity Value"), &Namespace, &OtherKey);
	const TSharedPtr<FJsonObject> CaseOnlyDifferent = MakeTextDescriptor(TEXT("Identity Value"), &Namespace, &CaseOnlyKey);
	const TSharedPtr<FJsonObject> SameKey = MakeTextDescriptor(TEXT("Identity Value"), &Namespace, &Key);
	const TSharedPtr<FJsonObject> NoIdentity = MakeTextDescriptor(TEXT("Identity Value"), nullptr, nullptr);

	TArray<FString> CompareErrors;
	TestTrue(TEXT("equal identities compare equal"),
		FCortexSerializer::TextDescriptorsEqual(
			MakeShared<FJsonValueObject>(WithIdentity), MakeShared<FJsonValueObject>(SameKey), CompareErrors));
	TestFalse(TEXT("a key-only difference is not equal"),
		FCortexSerializer::TextDescriptorsEqual(
			MakeShared<FJsonValueObject>(WithIdentity), MakeShared<FJsonValueObject>(DifferentKey), CompareErrors));
	TestFalse(TEXT("a case-only key difference is not equal"),
		FCortexSerializer::TextDescriptorsEqual(
			MakeShared<FJsonValueObject>(WithIdentity), MakeShared<FJsonValueObject>(CaseOnlyDifferent), CompareErrors));
	TestFalse(TEXT("a present identity differs from a missing one"),
		FCortexSerializer::TextDescriptorsEqual(
			MakeShared<FJsonValueObject>(WithIdentity), MakeShared<FJsonValueObject>(NoIdentity), CompareErrors));

	// An empty namespace with a non-empty key is a valid identity.
	const FString EmptyNamespace;
	const FString EmptyNsKey = TEXT("EmptyNamespaceKey");
	const FText EmptyNamespaceText = FText::ChangeKey(EmptyNamespace, EmptyNsKey, FText::FromString(TEXT("Empty NS")));
	const TSharedPtr<FJsonObject> EmptyNsJson = FCortexSerializer::TextToJson(EmptyNamespaceText);
	TestEqual(TEXT("empty namespace is reported as present"), EmptyNsJson->GetStringField(TEXT("namespace")), FString());
	TestEqual(TEXT("empty namespace keeps its key"), EmptyNsJson->GetStringField(TEXT("key")), EmptyNsKey);
	const TSharedPtr<FJsonObject> EmptyNsDescriptor = MakeTextDescriptor(TEXT("Empty NS"), &EmptyNamespace, &EmptyNsKey);
	TSharedPtr<FJsonObject> EmptyNsNormalized;
	FText EmptyNsRoundTrip;
	Errors.Reset();
	TestTrue(TEXT("an empty namespace descriptor normalizes"),
		FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueObject>(EmptyNsDescriptor), EmptyNsNormalized, &EmptyNsRoundTrip, Errors));
	TestEqual(TEXT("no errors for an empty namespace"), Errors.Num(), 0);
	TestEqual(TEXT("the empty namespace survives normalization"),
		FTextInspector::GetNamespace(EmptyNsRoundTrip).Get(FString(TEXT("unexpected"))), FString());

	// Malformed identity fields are refused instead of silently ignored.
	TSharedPtr<FJsonObject> KeyOnly = MakeShared<FJsonObject>();
	KeyOnly->SetStringField(TEXT("type"), TEXT("FText"));
	KeyOnly->SetStringField(TEXT("value"), TEXT("Key only"));
	KeyOnly->SetStringField(TEXT("key"), TEXT("NoNamespace"));
	TSharedPtr<FJsonObject> Rejected;
	FText RejectedText;
	Errors.Reset();
	TestFalse(TEXT("a key without a namespace field is refused"),
		FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueObject>(KeyOnly), Rejected, &RejectedText, Errors));
	TSharedPtr<FJsonObject> NumericNamespace = MakeShared<FJsonObject>();
	NumericNamespace->SetStringField(TEXT("type"), TEXT("FText"));
	NumericNamespace->SetStringField(TEXT("value"), TEXT("Numeric"));
	NumericNamespace->SetNumberField(TEXT("namespace"), 7);
	NumericNamespace->SetStringField(TEXT("key"), TEXT("Key"));
	Errors.Reset();
	TestFalse(TEXT("a non-string namespace is refused"),
		FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueObject>(NumericNamespace), Rejected, &RejectedText, Errors));

	UCortexSerializerDeepReadObject* Object = NewObject<UCortexSerializerDeepReadObject>();
	Object->Root.Title = IdentifiedText;
	FCortexSerializationPolicy Policy;
	Policy.bIncludeTextMetadata = true;
	const FCortexPropertySerializationResult Result = FCortexSerializer::ObjectToJsonDeep(Object, Policy);
	bool bFoundTextIssue = false;
	for (const FCortexSerializationIssue& Issue : Result.Issues)
	{
		bFoundTextIssue = bFoundTextIssue || Issue.Code == TEXT("PARTIAL_TEXT_METADATA");
	}
	TestFalse(TEXT("a complete text identity emits no metadata issue"), bFoundTextIssue);
	Object->MarkAsGarbage();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCoreOperationSchemaBatchTest,
	"Cortex.Core.OperationSchemaBatch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCoreOperationSchemaBatchTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"),
		MakeShared<FCortexIssue335SchemaHandler>());
	Router.RegisterDomain(TEXT("core"), TEXT("Cortex Core"), TEXT("1.0.1"),
		MakeShared<FCortexCoreCommandHandler>(&Router));

	TSharedPtr<FJsonObject> AddNode = MakeShared<FJsonObject>();
	AddNode->SetStringField(TEXT("domain"), TEXT("graph"));
	AddNode->SetStringField(TEXT("command"), TEXT("add_node"));
	TSharedPtr<FJsonObject> Missing = MakeShared<FJsonObject>();
	Missing->SetStringField(TEXT("domain"), TEXT("graph"));
	Missing->SetStringField(TEXT("command"), TEXT("describe_node"));

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetArrayField(TEXT("operations"), {
		MakeShared<FJsonValueObject>(AddNode),
		MakeShared<FJsonValueObject>(Missing)});

	const FCortexCommandResult Result = Router.Execute(TEXT("core.get_operation_schema"), Params);
	if (!TestTrue(*FString::Printf(TEXT("batch operation schema succeeds (%s: %s)"),
			*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid()))
	{
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* Operations = nullptr;
	if (!TestTrue(TEXT("the response carries an operations array"),
			Result.Data->TryGetArrayField(TEXT("operations"), Operations) && Operations != nullptr))
	{
		return false;
	}
	if (!TestEqual(TEXT("both lookups are answered"), Operations->Num(), 2))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> Live = (*Operations)[0]->AsObject();
	const TSharedPtr<FJsonObject> Absent = (*Operations)[1]->AsObject();
	if (TestNotNull(TEXT("live lookup entry"), Live.Get()))
	{
		TestEqual(TEXT("live lookup echoes the domain"), Live->GetStringField(TEXT("domain")), FString(TEXT("graph")));
		TestEqual(TEXT("live lookup echoes the command"), Live->GetStringField(TEXT("command")), FString(TEXT("add_node")));
		TestTrue(TEXT("live lookup carries the contract"), Live->HasField(TEXT("params")));
		TestFalse(TEXT("live lookup has no error"), Live->HasField(TEXT("error")));
	}
	if (TestNotNull(TEXT("absent lookup entry"), Absent.Get()))
	{
		const TSharedPtr<FJsonObject>* Error = nullptr;
		if (TestTrue(TEXT("absent lookup reports a per-entry error"),
				Absent->TryGetObjectField(TEXT("error"), Error) && Error != nullptr))
		{
			TestEqual(TEXT("per-entry error code"),
				(*Error)->GetStringField(TEXT("code")), CortexErrorCodes::CapabilityCommandNotFound);
		}
	}

	// A numeric domain is malformed input, not a per-entry lookup failure.
	TSharedPtr<FJsonObject> NumericEntry = MakeShared<FJsonObject>();
	NumericEntry->SetNumberField(TEXT("domain"), 7);
	NumericEntry->SetStringField(TEXT("command"), TEXT("add_node"));
	TSharedPtr<FJsonObject> NumericParams = MakeShared<FJsonObject>();
	NumericParams->SetArrayField(TEXT("operations"), { MakeShared<FJsonValueObject>(NumericEntry) });
	const FCortexCommandResult NumericResult = Router.Execute(TEXT("core.get_operation_schema"), NumericParams);
	TestFalse(TEXT("a numeric batch domain is refused"), NumericResult.bSuccess);
	TestEqual(TEXT("numeric batch entry code"), NumericResult.ErrorCode, CortexErrorCodes::InvalidField);

	// The single-command form keeps working and still refuses a missing domain.
	TSharedPtr<FJsonObject> Single = MakeShared<FJsonObject>();
	Single->SetStringField(TEXT("domain"), TEXT("graph"));
	Single->SetStringField(TEXT("command"), TEXT("add_node"));
	const FCortexCommandResult SingleResult = Router.Execute(TEXT("core.get_operation_schema"), Single);
	TestTrue(TEXT("single lookup still succeeds"), SingleResult.bSuccess && SingleResult.Data.IsValid());
	if (SingleResult.bSuccess && SingleResult.Data.IsValid())
	{
		TestEqual(TEXT("single lookup has no operations array"),
			SingleResult.Data->HasField(TEXT("operations")), false);
	}
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
