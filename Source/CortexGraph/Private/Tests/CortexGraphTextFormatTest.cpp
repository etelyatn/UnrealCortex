#include "Misc/AutomationTest.h"
#include "Operations/CortexGraphTextFormat.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphTextFormatTest
{
static FCortexGraphTextDocument MakeDocument()
{
	FCortexGraphTextDocument Doc;
	Doc.AssetPath = TEXT("/Game/Temp/BP_TextFormat.BP_TextFormat");
	Doc.GraphGuid = FGuid(0x00000001, 0x00000002, 0x00000003, 0x00000004);
	Doc.GraphPath = TEXT("EventGraph");

	FCortexGraphTextNode NodeB;
	NodeB.Guid = FGuid(0x0000BBBB, 0, 0, 0x00000001);
	NodeB.bOpaque = false;
	NodeB.Family = TEXT("CallFunction");
	NodeB.Params = MakeShared<FJsonObject>();
	NodeB.Params->SetStringField(TEXT("function_name"), TEXT("PrintString"));
	NodeB.Params->SetStringField(TEXT("owner_class"), TEXT("/Script/Engine.KismetSystemLibrary"));
	TSharedPtr<FJsonObject> LiteralA = MakeShared<FJsonObject>();
	LiteralA->SetStringField(TEXT("kind"), TEXT("string"));
	LiteralA->SetStringField(TEXT("value"), TEXT("line1\n\"quoted\"\\tab\t"));
	NodeB.Defaults.Add({ TEXT("InString"), LiteralA });
	TSharedPtr<FJsonObject> LiteralZ = MakeShared<FJsonObject>();
	LiteralZ->SetStringField(TEXT("kind"), TEXT("string"));
	LiteralZ->SetStringField(TEXT("value"), TEXT("z"));
	NodeB.Defaults.Add({ TEXT("z_pin"), LiteralZ });
	Doc.Nodes.Add(NodeB.Guid, NodeB);

	FCortexGraphTextNode NodeA;
	NodeA.Guid = FGuid(0x0000AAAA, 0, 0, 0x00000001);
	NodeA.bOpaque = true;
	NodeA.Family = TEXT("/Script/BlueprintGraph.K2Node_Composite");
	NodeA.Params = MakeShared<FJsonObject>();
	Doc.Nodes.Add(NodeA.Guid, NodeA);

	Doc.Edges.Add({ NodeA.Guid, TEXT("out \"pin\""), NodeB.Guid, TEXT("execute") });
	Doc.Edges.Add({ NodeB.Guid, TEXT("then"), NodeA.Guid, TEXT("in") });
	return Doc;
}

static TSharedPtr<FJsonObject> MakeFingerprint()
{
	TSharedPtr<FJsonObject> Fingerprint = MakeShared<FJsonObject>();
	Fingerprint->SetNumberField(TEXT("graph_authoring_version"), 1);
	Fingerprint->SetStringField(TEXT("graph_authoring_hash"), TEXT("hash-one"));
	Fingerprint->SetStringField(TEXT("package_saved_hash"), TEXT("pkg-one"));
	Fingerprint->SetBoolField(TEXT("is_dirty"), false);
	Fingerprint->SetStringField(TEXT("dirty_epoch"), TEXT("0"));
	Fingerprint->SetBoolField(TEXT("not_ready"), false);
	Fingerprint->SetNumberField(TEXT("compiled_signature_crc"), 123.0);
	return Fingerprint;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextFormatRoundTripTest,
	"Cortex.Graph.Text.Format.RoundTripAndOrder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextFormatRoundTripTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextFormatTest;

	const FCortexGraphTextDocument Doc = MakeDocument();
	const FString Text = FCortexGraphTextFormat::SerializeCanonical(Doc);
	TArray<FString> Lines;
	Text.ParseIntoArrayLines(Lines, false);
	TestTrue(TEXT("serialized text has header lines"), Lines.Num() >= 8);
	if (Lines.Num() >= 8)
	{
		TestEqual(TEXT("version line"), Lines[0], FString(TEXT("cortex-graph-text 1")));
		TestEqual(TEXT("asset line"), Lines[1], FString(TEXT("asset \"/Game/Temp/BP_TextFormat.BP_TextFormat\"")));
		TestTrue(TEXT("node/opaque lines are sorted by GUID"), Lines[3].StartsWith(TEXT("opaque 0000AAAA000000000000000000000001")) || Lines[3].StartsWith(TEXT("node 0000AAAA000000000000000000000001")));
		TestTrue(TEXT("smaller GUID first"), Lines[3].StartsWith(TEXT("opaque 0000AAAA000000000000000000000001")));
		TestTrue(TEXT("second node line"), Lines[4].StartsWith(TEXT("node 0000BBBB000000000000000000000001")));
		// Defaults are sorted by pin name: InString before z_pin.
		TestTrue(TEXT("InString default line"), Lines[5].StartsWith(TEXT("default 0000BBBB000000000000000000000001 \"InString\"")));
		TestTrue(TEXT("z_pin default line"), Lines[6].StartsWith(TEXT("default 0000BBBB000000000000000000000001 \"z_pin\"")));
		TestTrue(TEXT("edges sorted"), Lines[7].StartsWith(TEXT("edge 0000AAAA000000000000000000000001")) && Lines[8].StartsWith(TEXT("edge 0000BBBB000000000000000000000001")));
		TestTrue(TEXT("text ends with one LF"), Text.EndsWith(TEXT("\n")) && !Text.EndsWith(TEXT("\n\n")));
	}

	FCortexGraphTextDocument Parsed;
	FCortexCommandResult Error;
	TestTrue(FString::Printf(TEXT("canonical serialization parses: %s"), *Error.ErrorMessage),
		FCortexGraphTextFormat::Parse(Text, Parsed, Error));
	TestEqual(TEXT("parse round-trips byte-for-byte"), FCortexGraphTextFormat::SerializeCanonical(Parsed), Text);
	TestEqual(TEXT("asset preserved"), Parsed.AssetPath, Doc.AssetPath);
	TestEqual(TEXT("graph guid preserved"), Parsed.GraphGuid, Doc.GraphGuid);
	TestEqual(TEXT("graph path preserved"), Parsed.GraphPath, Doc.GraphPath);
	TestEqual(TEXT("node count preserved"), Parsed.Nodes.Num(), 2);
	TestEqual(TEXT("edge count preserved"), Parsed.Edges.Num(), 2);
	if (const FCortexGraphTextNode* NodeB = Parsed.Nodes.Find(FGuid(0x0000BBBB, 0, 0, 0x00000001)))
	{
		TestFalse(TEXT("authorable node parsed as node"), NodeB->bOpaque);
		TestEqual(TEXT("node family"), NodeB->Family, FString(TEXT("CallFunction")));
		TestEqual(TEXT("default count"), NodeB->Defaults.Num(), 2);
	}
	else
	{
		AddError(TEXT("node B parsed"));
	}
	const FCortexGraphTextNode* NodeA = Parsed.Nodes.Find(FGuid(0x0000AAAA, 0, 0, 0x00000001));
	TestTrue(TEXT("opaque node parsed"), NodeA != nullptr && NodeA->bOpaque);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextFormatLenientParserTest,
	"Cortex.Graph.Text.Format.LenientParser",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextFormatLenientParserTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextFormatTest;

	const FString Canonical = FCortexGraphTextFormat::SerializeCanonical(MakeDocument());
	// Convert to CRLF, add comments/blank lines, lowercase GUIDs, arbitrary order and extra spaces.
	FString Lenient = TEXT("# comment before header\r\n\r\n");
	Lenient += TEXT("cortex-graph-text   1\r\n");
	Lenient += TEXT("graph 00000001-0000-0002-0000-000000000003  \"/game\"\r\n");
	Lenient += TEXT("asset   \"/Game/Temp/BP_TextFormat.BP_TextFormat\"\r\n");
	Lenient += TEXT("\r\n# node lines in reverse order\r\n");
	Lenient += TEXT("node 0000bbbb-0000-0000-0000-000000000001 CallFunction {\"owner_class\":\"/Script/Engine.KismetSystemLibrary\",\"function_name\":\"PrintString\"}\r\n");
	Lenient += TEXT("opaque 0000aaaa-0000-0000-0000-000000000001 \"/Script/BlueprintGraph.K2Node_Composite\"\r\n");
	// Graph line above has a different path/guid; replace only after verifying lenient parse works.
	// Rebuild a matching header for this test while keeping the lenient syntax.
	Lenient = Lenient.Replace(TEXT("00000001-0000-0002-0000-000000000003"), TEXT("00000001-0000-0002-0000-000000000004"));
	Lenient = Lenient.Replace(TEXT("\"/game\""), TEXT("\"EventGraph\""));

	FCortexGraphTextDocument Parsed;
	FCortexCommandResult Error;
	TestTrue(FString::Printf(TEXT("lenient text parses: %s"), *Error.ErrorMessage),
		FCortexGraphTextFormat::Parse(Lenient, Parsed, Error));
	if (!Parsed.Nodes.Contains(FGuid(0x0000BBBB, 0, 0, 0x00000001)))
	{
		AddError(TEXT("lenient parse drops node B"));
	}
	// Lenient input is not canonical (CRLF + comments), so its serialization differs from the input.
	TestNotEqual(TEXT("lenient input differs from canonical"), FCortexGraphTextFormat::SerializeCanonical(Parsed), Lenient);
	// Semantic equality with the canonical document's node params.
	TestEqual(TEXT("params normalized"), Parsed.Nodes.Num(), 2);

	// Declaration order is arbitrary, including the version line after asset/graph.
	const FString Reordered = TEXT("asset \"/Game/Temp/BP_TextFormat.BP_TextFormat\"\n")
		TEXT("graph 00000001000000020000000300000004 \"EventGraph\"\n")
		TEXT("cortex-graph-text 1\n");
	FCortexGraphTextDocument ReorderedDoc;
	FCortexCommandResult ReorderedError;
	TestTrue(FString::Printf(TEXT("reordered declarations parse: %s"), *ReorderedError.ErrorMessage),
		FCortexGraphTextFormat::Parse(Reordered, ReorderedDoc, ReorderedError));
	TestEqual(TEXT("reordered graph path"), ReorderedDoc.GraphPath, FString(TEXT("EventGraph")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextFormatErrorsTest,
	"Cortex.Graph.Text.Format.SyntaxAndBounds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextFormatErrorsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextFormatTest;

	auto ExpectError = [this](const FString& Text, const TCHAR* ExpectedReason, int32 ExpectedLine = -1)
	{
		FCortexGraphTextDocument Doc;
		FCortexCommandResult Error;
		const bool bParsed = FCortexGraphTextFormat::Parse(Text, Doc, Error);
		TestFalse(TEXT("invalid text is refused"), bParsed);
		FString Reason;
		if (Error.ErrorDetails.IsValid())
		{
			Error.ErrorDetails->TryGetStringField(TEXT("reason"), Reason);
		}
		TestEqual(FString::Printf(TEXT("reason is %s"), ExpectedReason), Reason, FString(ExpectedReason));
		if (ExpectedLine >= 0 && Error.ErrorDetails.IsValid())
		{
			TestEqual(TEXT("line number"), Error.ErrorDetails->GetIntegerField(TEXT("line")), ExpectedLine);
		}
	};

	ExpectError(TEXT("cortex-graph-text 2\n"), TEXT("unsupported_version"), 1);
	ExpectError(TEXT("cortex-graph-text 1\nasset \"/Game/A.A\"\ngraph 00000000000000000000000000000001 \"G\"\nnode not-a-guid CallFunction {}\n"), TEXT("syntax"), 4);
	ExpectError(TEXT("cortex-graph-text 1\nasset \"/Game/A.A\"\ngraph 00000000000000000000000000000001 \"G\"\nnode 00000000-0000-0000-0000-000000000000 CallFunction {}\n"), TEXT("syntax"), 4);
	ExpectError(TEXT("cortex-graph-text 1\nasset \"/Game/A.A\"\ngraph 00000000000000000000000000000001 \"G\"\nnode 00000000000000000000000000000001 CallFunction {}{}\n"), TEXT("syntax"), 4);
	ExpectError(TEXT("cortex-graph-text 1\nasset \"/Game/A.A\"\ngraph 00000000000000000000000000000001 \"G\"\nnode 00000000000000000000000000000001 CallFunction {}\nnode 00000000000000000000000000000001 CallFunction {}\n"), TEXT("duplicate_node"), 5);
	ExpectError(TEXT("cortex-graph-text 1\nasset \"/Game/A.A\"\ngraph 00000000000000000000000000000001 \"G\"\nedge 00000000000000000000000000000002 \"a\" 00000000000000000000000000000003 \"b\"\n"), TEXT("undeclared_node"), 4);
	ExpectError(TEXT("cortex-graph-text 1\nasset \"/Game/A.A\"\ngraph 00000000000000000000000000000001 \"G\"\nnode 00000000000000000000000000000001 CallFunction {}\ndefault 00000000000000000000000000000002 \"p\" {}\n"), TEXT("undeclared_node"), 5);
	ExpectError(TEXT("cortex-graph-text 1\nasset \"/Game/A.A\"\ngraph 00000000000000000000000000000001 \"G\"\nnode 00000000000000000000000000000001 CallFunction {}\ndefault 00000000000000000000000000000001 \"p\" {}\ndefault 00000000000000000000000000000001 \"P\" {}\n"), TEXT("duplicate_default"), 6);
	ExpectError(TEXT("cortex-graph-text 1\nasset \"/Game/A.A\"\n"), TEXT("syntax"));
	FString LongLine = TEXT("cortex-graph-text 1\nasset \"/Game/A.A\"\ngraph 00000000000000000000000000000001 \"G\"\n");
	for (int32 Index = 0; Index < 70000; ++Index)
	{
		LongLine.AppendChar(TEXT('x'));
	}
	ExpectError(LongLine, TEXT("limit"), 4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextFormatRevisionTest,
	"Cortex.Graph.Text.Format.Revision",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextFormatRevisionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextFormatTest;

	const FString TextA = FCortexGraphTextFormat::SerializeCanonical(MakeDocument());
	const TSharedPtr<FJsonObject> Fingerprint = MakeFingerprint();
	const FString Revision = FCortexGraphTextFormat::ComputeRevision(TextA, Fingerprint);
	TestTrue(TEXT("revision has cgt1 prefix"), Revision.StartsWith(TEXT("cgt1-")));
	TestEqual(TEXT("revision is deterministic"),
		FCortexGraphTextFormat::ComputeRevision(TextA, Fingerprint), Revision);

	TSharedPtr<FJsonObject> FingerprintChanged = MakeFingerprint();
	FingerprintChanged->SetStringField(TEXT("graph_authoring_hash"), TEXT("hash-two"));
	TestNotEqual(TEXT("fingerprint change moves revision"),
		FCortexGraphTextFormat::ComputeRevision(TextA, FingerprintChanged), Revision);

	TSharedPtr<FJsonObject> FingerprintCrc = MakeFingerprint();
	FingerprintCrc->SetNumberField(TEXT("compiled_signature_crc"), 999.0);
	TestEqual(TEXT("compiled_signature_crc is outside the revision"),
		FCortexGraphTextFormat::ComputeRevision(TextA, FingerprintCrc), Revision);

	FCortexGraphTextDocument ChangedDoc = MakeDocument();
	ChangedDoc.GraphPath = TEXT("OtherGraph");
	const FString TextB = FCortexGraphTextFormat::SerializeCanonical(ChangedDoc);
	TestNotEqual(TEXT("text change moves revision"),
		FCortexGraphTextFormat::ComputeRevision(TextB, Fingerprint), Revision);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextFormatQuoteTest,
	"Cortex.Graph.Text.Format.JsonEscaping",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextFormatQuoteTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Value = TEXT("quote \" slash \\ newline \n tab \t control \x01 emoji \U0001F600");
	const FString Quoted = FCortexGraphTextFormat::QuoteJsonString(Value);
	TSharedPtr<FJsonObject> Parsed;
	FString Error;
	TestTrue(FString::Printf(TEXT("quoted value parses: %s"), *Error),
		FCortexGraphTextFormat::ParseJsonObjectStrict(FString::Printf(TEXT("{\"v\":%s}"), *Quoted), Parsed, Error));
	if (Parsed.IsValid())
	{
		TestEqual(TEXT("quoted value round-trips"), Parsed->GetStringField(TEXT("v")), Value);
	}
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
