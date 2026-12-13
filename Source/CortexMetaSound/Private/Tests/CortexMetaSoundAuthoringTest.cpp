#include "Misc/AutomationTest.h"

#include "CortexEngineCompat.h"
#include "MetasoundFrontendQuery.h"
#include "MetasoundFrontendSearchEngine.h"
#include "CortexMetaSoundTestUtils.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"

namespace
{
	TSharedPtr<FJsonObject> ReadParams(const FString& AssetPath)
	{
		return CortexMetaSoundTest::ParamsWithPath(AssetPath);
	}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundAuthorSourceGraphTest,
	"Cortex.MetaSound.Authoring.SourceGraph",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundAuthorSourceGraphTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexMetaSoundCommandHandler Handler;
	const FString AssetPath = CortexMetaSoundTest::MakeAssetPath(TEXT("MS_SineGraph"));

	if (!TestNotNull(TEXT("create_source returns data"),
		CortexMetaSoundTest::CreateSource(*this, Handler, AssetPath, TEXT("mono"), /*bOneShot=*/false, false).Get()))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> InputJson = CortexMetaSoundTest::MakeFloatInputJson(TEXT("Frequency"), 440.0);
	if (!TestNotNull(TEXT("add_graph_input returns data"),
		CortexMetaSoundTest::AddGraphInput(*this, Handler, AssetPath,
			{ MakeShared<FJsonValueObject>(InputJson) }).Get()))
	{
		CortexMetaSoundTest::DeleteAsset(AssetPath);
		return false;
	}

	const TSharedPtr<FJsonObject> Before = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	if (!TestNotNull(TEXT("get_graph returns the pre-add document"), Before.Get()))
	{
		CortexMetaSoundTest::DeleteAsset(AssetPath);
		return false;
	}

	TSharedPtr<FJsonObject> SineInputs = MakeShared<FJsonObject>();
	SineInputs->SetNumberField(TEXT("Frequency"), 220.0);
	const TSharedPtr<FJsonObject> Added = CortexMetaSoundTest::AddNodeByClass(
		*this, Handler, AssetPath, TEXT("UE.Sine.Audio"), SineInputs);
	if (!TestNotNull(TEXT("add_node returns data"), Added.Get()))
	{
		CortexMetaSoundTest::DeleteAsset(AssetPath);
		return false;
	}
	TestEqual(TEXT("add_node reports one changed item"), Added->GetIntegerField(TEXT("changed")), 1);

	const TArray<TSharedPtr<FJsonValue>>* AddedNodes = CortexMetaSoundTest::ArrayField(Added, TEXT("nodes"));
	if (TestNotNull(TEXT("add_node returns the added node"), AddedNodes)
		&& TestTrue(TEXT("one node was added"), AddedNodes->Num() == 1))
	{
		const TSharedPtr<FJsonObject> AddedNode = (*AddedNodes)[0]->AsObject();
		const TSharedPtr<FJsonObject> Frequency = CortexMetaSoundTest::FindPin(AddedNode, TEXT("inputs"), TEXT("Frequency"));
		if (TestNotNull(TEXT("the sine node reports the Frequency input"), Frequency.Get()))
		{
			TestEqual(TEXT("the Frequency literal is applied"), Frequency->GetNumberField(TEXT("value")), 220.0);
		}
	}

	const TSharedPtr<FJsonObject> After = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	if (!TestNotNull(TEXT("get_graph returns the post-add document"), After.Get()))
	{
		CortexMetaSoundTest::DeleteAsset(AssetPath);
		return false;
	}

	const TSharedPtr<FJsonObject> SineNode = CortexMetaSoundTest::FindNodeByClassFullName(After, TEXT("UE.Sine.Audio"));
	const TSharedPtr<FJsonObject> OutputNode = CortexMetaSoundTest::FindNodeByClassType(After, TEXT("Output"));
	if (!TestNotNull(TEXT("the sine node is present"), SineNode.Get())
		|| !TestNotNull(TEXT("the output node is present"), OutputNode.Get()))
	{
		CortexMetaSoundTest::DeleteAsset(AssetPath);
		return false;
	}

	TestEqual(TEXT("the sine node Frequency default survives readback"),
		CortexMetaSoundTest::FindPin(SineNode, TEXT("inputs"), TEXT("Frequency"))->GetNumberField(TEXT("default")), 220.0);

	const TArray<TSharedPtr<FJsonValue>>* GraphInputs = CortexMetaSoundTest::ArrayField(After, TEXT("inputs"));
	TSharedPtr<FJsonObject> FrequencyInput;
	if (TestNotNull(TEXT("graph inputs are present"), GraphInputs))
	{
		for (const TSharedPtr<FJsonValue>& Value : *GraphInputs)
		{
			const TSharedPtr<FJsonObject> Candidate = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Name;
			if (Candidate.IsValid() && Candidate->TryGetStringField(TEXT("name"), Name) && Name == TEXT("Frequency"))
			{
				FrequencyInput = Candidate;
				break;
			}
		}
	}
	if (TestNotNull(TEXT("the Frequency graph input exists"), FrequencyInput.Get()))
	{
		TestEqual(TEXT("the Frequency graph input is a Float"), FrequencyInput->GetStringField(TEXT("type")), TEXT("Float"));
		TestEqual(TEXT("the Frequency graph input default is 440"), FrequencyInput->GetNumberField(TEXT("default")), 440.0);
	}

	// Round-trip: removing the one added node (and the fingerprint, which changes by design)
	// must reproduce the pre-add export exactly.
	const FString SineId = CortexMetaSoundTest::NodeString(SineNode, TEXT("id"));
	TArray<TSharedPtr<FJsonValue>> BeforeNodes = *CortexMetaSoundTest::ArrayField(Before, TEXT("nodes"));
	TArray<TSharedPtr<FJsonValue>> AfterNodes = *CortexMetaSoundTest::ArrayField(After, TEXT("nodes"));
	const int32 NodeCountAfterAdd = AfterNodes.Num();
	AfterNodes.RemoveAll([&SineId](const TSharedPtr<FJsonValue>& Value)
	{
		const TSharedPtr<FJsonObject> Node = Value.IsValid() ? Value->AsObject() : nullptr;
		return CortexMetaSoundTest::NodeString(Node, TEXT("id")) == SineId;
	});
	Before->RemoveField(TEXT("fingerprint"));
	After->RemoveField(TEXT("fingerprint"));
	Before->SetArrayField(TEXT("nodes"), BeforeNodes);
	After->SetArrayField(TEXT("nodes"), AfterNodes);
	TestEqual(TEXT("only the added node differs between the two exports"),
		CortexMetaSoundTest::Serialize(After), CortexMetaSoundTest::Serialize(Before));

	// Dry run: validated, no mutation, no dirty, same fingerprint.
	UObject* Asset = LoadObject<UObject>(nullptr, *AssetPath);
	const bool bDirtyBefore = Asset->GetPackage()->IsDirty();
	const TSharedPtr<FJsonObject> DryData = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	TSharedPtr<FJsonObject> DryInputs = MakeShared<FJsonObject>();
	DryInputs->SetNumberField(TEXT("Frequency"), 1.0);
	TSharedPtr<FJsonObject> DrySpec = MakeShared<FJsonObject>();
	DrySpec->SetStringField(TEXT("class"), TEXT("UE.Sine.Audio"));
	DrySpec->SetObjectField(TEXT("inputs"), DryInputs);
	TSharedPtr<FJsonObject> DryParams = ReadParams(AssetPath);
	DryParams->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(DrySpec) });
	DryParams->SetBoolField(TEXT("dry_run"), true);
	CortexMetaSoundTest::WithFingerprint(DryParams, CortexMetaSoundTest::FingerprintOf(DryData));
	const FCortexCommandResult Dry = CortexMetaSoundTest::Run(Handler, TEXT("add_node"), DryParams);
	TestTrue(*FString::Printf(TEXT("dry-run add_node succeeds: %s"), *Dry.ErrorMessage), Dry.bSuccess);
	if (Dry.bSuccess)
	{
		TestEqual(TEXT("dry run changed nothing"), Dry.Data->GetIntegerField(TEXT("changed")), 0);
	}
	TestEqual(TEXT("dry run leaves the package dirty state alone"), Asset->GetPackage()->IsDirty(), bDirtyBefore);
	const TSharedPtr<FJsonObject> AfterDry = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	TestEqual(TEXT("dry run leaves the node count unchanged"),
		CortexMetaSoundTest::ArrayField(AfterDry, TEXT("nodes"))->Num(),
		NodeCountAfterAdd);

	// Stale and CRC-less fingerprints are refused.
	TSharedPtr<FJsonObject> Fresh = CortexMetaSoundTest::FingerprintOf(AfterDry);
	const TSharedPtr<FJsonObject> FreshCopy = MakeShared<FJsonObject>();
	for (const auto& Pair : Fresh->Values)
	{
		FreshCopy->SetField(CortexEngineCompat::JsonKeyToString(Pair.Key), Pair.Value);
	}
	FreshCopy->SetNumberField(TEXT("compiled_signature_crc"), 1);
	TSharedPtr<FJsonObject> StaleParams = ReadParams(AssetPath);
	StaleParams->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(DrySpec) });
	CortexMetaSoundTest::WithFingerprint(StaleParams, FreshCopy);
	const FCortexCommandResult Stale = CortexMetaSoundTest::Run(Handler, TEXT("add_node"), StaleParams);
	TestEqual(TEXT("a stale fingerprint reports STALE_PRECONDITION"), Stale.ErrorCode, TEXT("STALE_PRECONDITION"));
	TestTrue(TEXT("a stale refusal returns the current fingerprint"),
		Stale.ErrorDetails.IsValid() && Stale.ErrorDetails->HasField(TEXT("current_fingerprint")));

	TSharedPtr<FJsonObject> NoCrcFingerprint = MakeShared<FJsonObject>();
	for (const auto& Pair : Fresh->Values)
	{
		const FString Key = CortexEngineCompat::JsonKeyToString(Pair.Key);
		if (Key != TEXT("compiled_signature_crc"))
		{
			NoCrcFingerprint->SetField(Key, Pair.Value);
		}
	}
	TSharedPtr<FJsonObject> NoCrcParams = ReadParams(AssetPath);
	NoCrcParams->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(DrySpec) });
	CortexMetaSoundTest::WithFingerprint(NoCrcParams, NoCrcFingerprint);
	const FCortexCommandResult NoCrc = CortexMetaSoundTest::Run(Handler, TEXT("add_node"), NoCrcParams);
	TestEqual(TEXT("a fingerprint without the content CRC reports STALE_PRECONDITION"),
		NoCrc.ErrorCode, TEXT("STALE_PRECONDITION"));

	// Invalid node input refusals mutate nothing.
	TSharedPtr<FJsonObject> UnknownPinInputs = MakeShared<FJsonObject>();
	UnknownPinInputs->SetNumberField(TEXT("Nope"), 1.0);
	TSharedPtr<FJsonObject> UnknownPinSpec = MakeShared<FJsonObject>();
	UnknownPinSpec->SetStringField(TEXT("class"), TEXT("UE.Sine.Audio"));
	UnknownPinSpec->SetObjectField(TEXT("inputs"), UnknownPinInputs);
	TSharedPtr<FJsonObject> UnknownPinParams = ReadParams(AssetPath);
	UnknownPinParams->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(UnknownPinSpec) });
	CortexMetaSoundTest::WithFingerprint(UnknownPinParams, Fresh);
	const FCortexCommandResult UnknownPin = CortexMetaSoundTest::Run(Handler, TEXT("add_node"), UnknownPinParams);
	TestEqual(TEXT("an unknown pin reports PIN_NOT_FOUND"), UnknownPin.ErrorCode, TEXT("PIN_NOT_FOUND"));

	TSharedPtr<FJsonObject> BadValueInputs = MakeShared<FJsonObject>();
	BadValueInputs->SetStringField(TEXT("Frequency"), TEXT("not-a-number"));
	TSharedPtr<FJsonObject> BadValueSpec = MakeShared<FJsonObject>();
	BadValueSpec->SetStringField(TEXT("class"), TEXT("UE.Sine.Audio"));
	BadValueSpec->SetObjectField(TEXT("inputs"), BadValueInputs);
	TSharedPtr<FJsonObject> BadValueParams = ReadParams(AssetPath);
	BadValueParams->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(BadValueSpec) });
	CortexMetaSoundTest::WithFingerprint(BadValueParams, Fresh);
	const FCortexCommandResult BadValue = CortexMetaSoundTest::Run(Handler, TEXT("add_node"), BadValueParams);
	TestEqual(TEXT("a wrong literal type reports UNSUPPORTED_LITERAL_TYPE"),
		BadValue.ErrorCode, TEXT("UNSUPPORTED_LITERAL_TYPE"));

	TSharedPtr<FJsonObject> UnknownClassSpec = MakeShared<FJsonObject>();
	UnknownClassSpec->SetStringField(TEXT("class"), TEXT("NoSuchClass"));
	TSharedPtr<FJsonObject> UnknownClassParams = ReadParams(AssetPath);
	UnknownClassParams->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(UnknownClassSpec) });
	CortexMetaSoundTest::WithFingerprint(UnknownClassParams, Fresh);
	const FCortexCommandResult UnknownClass = CortexMetaSoundTest::Run(Handler, TEXT("add_node"), UnknownClassParams);
	TestEqual(TEXT("an unknown class reports CLASS_NOT_FOUND"), UnknownClass.ErrorCode, TEXT("CLASS_NOT_FOUND"));

	// Connect the sine output to the mono graph output, then compile clean.
	const FString OutputInputPin = CortexMetaSoundTest::FirstInputPinName(OutputNode);
	if (!CortexMetaSoundTest::ConnectPins(*this, Handler, AssetPath,
		CortexMetaSoundTest::NodeString(SineNode, TEXT("id")), TEXT("Audio"),
		CortexMetaSoundTest::NodeString(OutputNode, TEXT("id")), *OutputInputPin))
	{
		CortexMetaSoundTest::DeleteAsset(AssetPath);
		return false;
	}

	const TSharedPtr<FJsonObject> Compiled = CortexMetaSoundTest::Compile(*this, Handler, AssetPath);
	if (TestNotNull(TEXT("compile returns a report"), Compiled.Get()))
	{
		TestTrue(TEXT("the connected sine source compiles clean"), Compiled->GetBoolField(TEXT("compiled")));
		TestEqual(TEXT("no compile errors remain"), Compiled->GetIntegerField(TEXT("error_count")), 0);
	}

	// Reconnecting the same input is refused and changes nothing.
	const TSharedPtr<FJsonObject> Connected = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	const int32 EdgeCount = CortexMetaSoundTest::ArrayField(Connected, TEXT("edges"))->Num();
	TSharedPtr<FJsonObject> FromJson = MakeShared<FJsonObject>();
	FromJson->SetStringField(TEXT("node"), CortexMetaSoundTest::NodeString(SineNode, TEXT("id")));
	FromJson->SetStringField(TEXT("output"), TEXT("Audio"));
	TSharedPtr<FJsonObject> ToJson = MakeShared<FJsonObject>();
	ToJson->SetStringField(TEXT("node"), CortexMetaSoundTest::NodeString(OutputNode, TEXT("id")));
	ToJson->SetStringField(TEXT("input"), OutputInputPin);
	TSharedPtr<FJsonObject> Connection = MakeShared<FJsonObject>();
	Connection->SetObjectField(TEXT("from"), FromJson);
	Connection->SetObjectField(TEXT("to"), ToJson);
	TSharedPtr<FJsonObject> DuplicateParams = ReadParams(AssetPath);
	DuplicateParams->SetArrayField(TEXT("connections"), { MakeShared<FJsonValueObject>(Connection) });
	CortexMetaSoundTest::WithFingerprint(DuplicateParams, CortexMetaSoundTest::FingerprintOf(Connected));
	const FCortexCommandResult Duplicate = CortexMetaSoundTest::Run(Handler, TEXT("connect"), DuplicateParams);
	TestEqual(TEXT("reconnecting a wired input reports CONNECTION_EXISTS"),
		Duplicate.ErrorCode, TEXT("CONNECTION_EXISTS"));
	const TSharedPtr<FJsonObject> Unchanged = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	TestEqual(TEXT("the refused reconnect changed no edge"),
		CortexMetaSoundTest::ArrayField(Unchanged, TEXT("edges"))->Num(), EdgeCount);

	// A duplicate graph input is refused without mutation.
	const TSharedPtr<FJsonObject> BeforeDupInput = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	TSharedPtr<FJsonObject> DuplicateInputParams = ReadParams(AssetPath);
	DuplicateInputParams->SetArrayField(TEXT("inputs"), { MakeShared<FJsonValueObject>(InputJson) });
	CortexMetaSoundTest::WithFingerprint(DuplicateInputParams, CortexMetaSoundTest::FingerprintOf(BeforeDupInput));
	const FCortexCommandResult DuplicateInput = CortexMetaSoundTest::Run(Handler, TEXT("add_graph_input"), DuplicateInputParams);
	TestEqual(TEXT("a duplicate graph input reports NAME_COLLISION"), DuplicateInput.ErrorCode, TEXT("NAME_COLLISION"));

	// A bare class name shared by more than one full name is refused with candidates.
	FString AmbiguousBareName;
	{
		TMap<FString, TSet<FString>> NamesByBareName;
		for (const Metasound::Frontend::FMetaSoundClassInfo& Info : Metasound::Frontend::ISearchEngine::Get().FindAllClasses(
			Metasound::Frontend::ISearchEngine::EResultVersion::All))
		{
			NamesByBareName.FindOrAdd(Info.ClassName.Name.ToString()).Add(Info.ClassName.ToString());
		}
		for (const TPair<FString, TSet<FString>>& Pair : NamesByBareName)
		{
			if (Pair.Value.Num() > 1)
			{
				AmbiguousBareName = Pair.Key;
				break;
			}
		}
	}

	if (!AmbiguousBareName.IsEmpty())
	{
		TSharedPtr<FJsonObject> AmbiguousSpec = MakeShared<FJsonObject>();
		AmbiguousSpec->SetStringField(TEXT("class"), AmbiguousBareName);
		TSharedPtr<FJsonObject> AmbiguousParams = ReadParams(AssetPath);
		AmbiguousParams->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(AmbiguousSpec) });
		CortexMetaSoundTest::WithFingerprint(AmbiguousParams, CortexMetaSoundTest::FingerprintOf(BeforeDupInput));
		const FCortexCommandResult Ambiguous = CortexMetaSoundTest::Run(Handler, TEXT("add_node"), AmbiguousParams);
		TestEqual(TEXT("an ambiguous bare class name reports AMBIGUOUS_CLASS"),
			Ambiguous.ErrorCode, TEXT("AMBIGUOUS_CLASS"));
		TestTrue(TEXT("the ambiguity lists candidates"),
			Ambiguous.ErrorDetails.IsValid() && Ambiguous.ErrorDetails->HasField(TEXT("candidates")));
	}
	else
	{
		AddInfo(TEXT("No bare class name is shared by two full names in this engine; ambiguity was not exercised."));
	}

	// Two nodes of one class can share a display name; a name reference then must refuse.
	const TSharedPtr<FJsonObject> SecondSine = CortexMetaSoundTest::AddNodeByClass(*this, Handler, AssetPath, TEXT("UE.Sine.Audio"));
	if (SecondSine.IsValid())
	{
		const TSharedPtr<FJsonObject> TwoSineData = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
		TMap<FString, int32> NameCounts;
		for (const TSharedPtr<FJsonValue>& Value : *CortexMetaSoundTest::ArrayField(TwoSineData, TEXT("nodes")))
		{
			const TSharedPtr<FJsonObject> Node = Value.IsValid() ? Value->AsObject() : nullptr;
			const FString Name = CortexMetaSoundTest::NodeString(Node, TEXT("name"));
			if (!Name.IsEmpty())
			{
				NameCounts.FindOrAdd(Name) += 1;
			}
		}

		FString DuplicateNodeName;
		for (const TPair<FString, int32>& Pair : NameCounts)
		{
			if (Pair.Value > 1)
			{
				DuplicateNodeName = Pair.Key;
				break;
			}
		}

		if (!DuplicateNodeName.IsEmpty())
		{
			TSharedPtr<FJsonObject> AmbiguousNodeParams = ReadParams(AssetPath);
			TSharedPtr<FJsonObject> AmbiguousInput = MakeShared<FJsonObject>();
			AmbiguousInput->SetStringField(TEXT("node"), DuplicateNodeName);
			AmbiguousInput->SetStringField(TEXT("input"), TEXT("Frequency"));
			AmbiguousInput->SetNumberField(TEXT("value"), 1.0);
			AmbiguousNodeParams->SetArrayField(TEXT("inputs"), { MakeShared<FJsonValueObject>(AmbiguousInput) });
			CortexMetaSoundTest::WithFingerprint(AmbiguousNodeParams, CortexMetaSoundTest::FingerprintOf(TwoSineData));
			const FCortexCommandResult AmbiguousNode = CortexMetaSoundTest::Run(Handler, TEXT("set_input"), AmbiguousNodeParams);
			TestEqual(TEXT("an ambiguous node name reports AMBIGUOUS_NODE"),
				AmbiguousNode.ErrorCode, TEXT("AMBIGUOUS_NODE"));
		}
		else
		{
			AddInfo(TEXT("The engine assigned unique node names; the ambiguous-node refusal was not exercised."));
		}
	}

	// save=true persists the set_input change.
	TSharedPtr<FJsonObject> SetParams = ReadParams(AssetPath);
	SetParams->SetBoolField(TEXT("save"), true);
	TSharedPtr<FJsonObject> SetInput = MakeShared<FJsonObject>();
	SetInput->SetStringField(TEXT("node"), CortexMetaSoundTest::NodeString(SineNode, TEXT("id")));
	SetInput->SetStringField(TEXT("input"), TEXT("Frequency"));
	SetInput->SetNumberField(TEXT("value"), 123.0);
	SetParams->SetArrayField(TEXT("inputs"), { MakeShared<FJsonValueObject>(SetInput) });
	const TSharedPtr<FJsonObject> SaveRead = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	CortexMetaSoundTest::WithFingerprint(SetParams, CortexMetaSoundTest::FingerprintOf(SaveRead));
	const FCortexCommandResult Set = CortexMetaSoundTest::Run(Handler, TEXT("set_input"), SetParams);
	TestTrue(*FString::Printf(TEXT("set_input with save succeeds: %s"), *Set.ErrorMessage), Set.bSuccess);
	if (Set.bSuccess)
	{
		const TArray<TSharedPtr<FJsonValue>>* Saved = CortexMetaSoundTest::ArrayField(Set.Data, TEXT("saved_packages"));
		TestTrue(TEXT("set_input reports the saved package"), Saved != nullptr && Saved->Num() == 1);
	}
	const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
	TestTrue(TEXT("set_input with save writes the asset to disk"), FPackageName::DoesPackageExist(PackageName));

	const TSharedPtr<FJsonObject> Final = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> FinalSine = CortexMetaSoundTest::FindNodeByClassFullName(Final, TEXT("UE.Sine.Audio"));
	if (TestNotNull(TEXT("the sine node survives the round trip"), FinalSine.Get()))
	{
		TestEqual(TEXT("the saved Frequency literal is 123"),
			CortexMetaSoundTest::FindPin(FinalSine, TEXT("inputs"), TEXT("Frequency"))->GetNumberField(TEXT("default")), 123.0);
	}

	CortexMetaSoundTest::DeleteAsset(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundAuthorPatchOutputTest,
	"Cortex.MetaSound.Authoring.PatchOutputs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundAuthorPatchOutputTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexMetaSoundCommandHandler Handler;
	const FString AssetPath = CortexMetaSoundTest::MakeAssetPath(TEXT("MSP_Outputs"));

	if (!TestNotNull(TEXT("create_patch returns data"),
		CortexMetaSoundTest::CreatePatch(*this, Handler, AssetPath, false).Get()))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> Data = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	if (!TestNotNull(TEXT("get_graph returns data"), Data.Get()))
	{
		CortexMetaSoundTest::DeleteAsset(AssetPath);
		return false;
	}

	TSharedPtr<FJsonObject> OutputSpec = MakeShared<FJsonObject>();
	OutputSpec->SetStringField(TEXT("name"), TEXT("Out"));
	OutputSpec->SetStringField(TEXT("type"), TEXT("Float"));
	OutputSpec->SetNumberField(TEXT("default"), 0.5);
	TSharedPtr<FJsonObject> AddParams = ReadParams(AssetPath);
	AddParams->SetArrayField(TEXT("outputs"), { MakeShared<FJsonValueObject>(OutputSpec) });
	CortexMetaSoundTest::WithFingerprint(AddParams, CortexMetaSoundTest::FingerprintOf(Data));
	const FCortexCommandResult Add = CortexMetaSoundTest::Run(Handler, TEXT("add_graph_output"), AddParams);
	TestTrue(*FString::Printf(TEXT("add_graph_output succeeds: %s"), *Add.ErrorMessage), Add.bSuccess);

	const TSharedPtr<FJsonObject> After = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	const TArray<TSharedPtr<FJsonValue>>* Outputs = CortexMetaSoundTest::ArrayField(After, TEXT("outputs"));
	if (TestNotNull(TEXT("graph outputs are present"), Outputs) && TestTrue(TEXT("one output exists"), Outputs->Num() == 1))
	{
		const TSharedPtr<FJsonObject> Out = (*Outputs)[0]->AsObject();
		TestEqual(TEXT("the output is named Out"), Out->GetStringField(TEXT("name")), TEXT("Out"));
		TestEqual(TEXT("the output is a Float"), Out->GetStringField(TEXT("type")), TEXT("Float"));
	}

	const TSharedPtr<FJsonObject> Compiled = CortexMetaSoundTest::Compile(*this, Handler, AssetPath);
	if (TestNotNull(TEXT("compile returns a report"), Compiled.Get()))
	{
		TestTrue(TEXT("a patch output with a default compiles clean"), Compiled->GetBoolField(TEXT("compiled")));
	}

	TSharedPtr<FJsonObject> DuplicateOutput = MakeShared<FJsonObject>();
	DuplicateOutput->SetStringField(TEXT("name"), TEXT("Out"));
	DuplicateOutput->SetStringField(TEXT("type"), TEXT("Float"));
	DuplicateOutput->SetNumberField(TEXT("default"), 1.0);
	TSharedPtr<FJsonObject> DuplicateParams = ReadParams(AssetPath);
	DuplicateParams->SetArrayField(TEXT("outputs"), { MakeShared<FJsonValueObject>(DuplicateOutput) });
	CortexMetaSoundTest::WithFingerprint(DuplicateParams, CortexMetaSoundTest::FingerprintOf(After));
	const FCortexCommandResult Duplicate = CortexMetaSoundTest::Run(Handler, TEXT("add_graph_output"), DuplicateParams);
	TestEqual(TEXT("a duplicate graph output reports NAME_COLLISION"), Duplicate.ErrorCode, TEXT("NAME_COLLISION"));

	CortexMetaSoundTest::DeleteAsset(AssetPath);
	return true;
}
