#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "CortexTypes.h"
#include "MuCO/CustomizableObject.h"
#include "Tests/CortexCOTestUtils.h"

namespace
{
	UCustomizableObject* CortexCONodeTypeCreateObject(
		CortexCOTest::FScope& Scope,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		const FCortexCommandResult Result = CortexCOTest::Run(Handler, TEXT("create_object"), Params);
		if (!Result.bSuccess || !Result.Data.IsValid())
		{
			return nullptr;
		}
		FString ObjectPath;
		Result.Data->TryGetStringField(TEXT("object_path"), ObjectPath);
		UCustomizableObject* Object = Cast<UCustomizableObject>(
			StaticFindObject(UCustomizableObject::StaticClass(), nullptr, *ObjectPath));
		Scope.Track(Object);
		return Object;
	}

	TSharedPtr<FJsonObject> CortexCOListNodeTypes(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath,
		const TSharedPtr<FJsonObject>& Extra = nullptr)
	{
		TSharedPtr<FJsonObject> Params = Extra.IsValid() ? MakeShared<FJsonObject>(*Extra) : CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		const FCortexCommandResult Result = CortexCOTest::Run(Handler, TEXT("list_node_types"), Params);
		if (!Result.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("list_node_types failed: [%s] %s"), *Result.ErrorCode, *Result.ErrorMessage));
			return nullptr;
		}
		return Result.Data;
	}

	TArray<TSharedPtr<FJsonObject>> CortexCONodeTypeEntries(const TSharedPtr<FJsonObject>& Data)
	{
		TArray<TSharedPtr<FJsonObject>> Entries;
		const TArray<TSharedPtr<FJsonValue>>* Values = CortexCOTest::ArrayField(Data, TEXT("node_types"));
		if (Values != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				if (Value.IsValid() && Value->AsObject().IsValid())
				{
					Entries.Add(Value->AsObject());
				}
			}
		}
		return Entries;
	}

	/** Follow next_offset until the list is exhausted; returns every entry. */
	TArray<TSharedPtr<FJsonObject>> CortexCOCollectAllNodeTypes(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath,
		const TSharedPtr<FJsonObject>& Extra = nullptr)
	{
		TArray<TSharedPtr<FJsonObject>> All;
		int32 Offset = 0;
		for (int32 Guard = 0; Guard < 20; ++Guard)
		{
			TSharedPtr<FJsonObject> Page = Extra.IsValid() ? MakeShared<FJsonObject>(*Extra) : CortexCOTest::MakeJson();
			Page->SetNumberField(TEXT("limit"), 200);
			Page->SetNumberField(TEXT("offset"), Offset);
			const TSharedPtr<FJsonObject> Data = CortexCOListNodeTypes(Test, Handler, AssetPath, Page);
			if (!Data.IsValid())
			{
				break;
			}
			All.Append(CortexCONodeTypeEntries(Data));
			if (!Data->GetBoolField(TEXT("has_more")))
			{
				break;
			}
			Offset = static_cast<int32>(Data->GetNumberField(TEXT("next_offset")));
		}
		return All;
	}

	FString CortexCOEntryString(const TSharedPtr<FJsonObject>& Entry, const TCHAR* Field)
	{
		FString Value;
		if (Entry.IsValid())
		{
			Entry->TryGetStringField(Field, Value);
		}
		return Value;
	}

	TSharedPtr<FJsonObject> CortexCOAddNodeTypeParams(
		const FString& AssetPath,
		const FString& NodeType,
		const TSharedPtr<FJsonObject>& Fingerprint,
		bool bDryRun = false)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_type"), NodeType);
		Params->SetObjectField(TEXT("expected_fingerprint"), Fingerprint);
		if (bDryRun)
		{
			Params->SetBoolField(TEXT("dry_run"), true);
		}
		return Params;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCONodeTypeListTest,
	"Cortex.CustomizableObject.NodeTypes.ListMenuVariantsPagingAndSearch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCONodeTypeListTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;
	const FString AssetPath = Folder / TEXT("CO_Types");
	if (!TestNotNull(TEXT("object is created"), CortexCONodeTypeCreateObject(Scope, Handler, AssetPath)))
	{
		return false;
	}

	const TArray<TSharedPtr<FJsonObject>> Entries = CortexCOCollectAllNodeTypes(*this, Handler, AssetPath);
	if (!TestTrue(TEXT("the editor menu yields node types"), Entries.Num() > 10))
	{
		return false;
	}

	TSet<FString> Ids;
	int32 SwitchVariants = 0;
	bool bFloatAddition = false;
	for (const TSharedPtr<FJsonObject>& Entry : Entries)
	{
		const FString NodeType = CortexCOEntryString(Entry, TEXT("node_type"));
		TestFalse(TEXT("node_type is non-empty"), NodeType.IsEmpty());
		TestFalse(*FString::Printf(TEXT("node_type ids are unique: %s"), *NodeType), Ids.Contains(NodeType));
		Ids.Add(NodeType);
		TestFalse(TEXT("class is non-empty"), CortexCOEntryString(Entry, TEXT("class")).IsEmpty());
		TestEqual(TEXT("recommended entries come from the menu"), CortexCOEntryString(Entry, TEXT("source")), FString(TEXT("menu")));
		if (CortexCOEntryString(Entry, TEXT("class")) == TEXT("CONodeSwitch"))
		{
			++SwitchVariants;
			TestTrue(TEXT("a configured Switch variant is instantiable"), Entry->GetBoolField(TEXT("instantiable")));
		}
		if (CortexCOEntryString(Entry, TEXT("title")).Contains(TEXT("Float Addition")))
		{
			bFloatAddition = true;
		}
	}
	TestTrue(TEXT("Switch is offered once per pin type (configured variants)"), SwitchVariants >= 3);
	TestTrue(TEXT("operation-specific Float Addition variant is offered"), bFloatAddition);
	// Paging is native limit/offset.
	TSharedPtr<FJsonObject> Page = CortexCOTest::MakeJson();
	Page->SetNumberField(TEXT("limit"), 5);
	Page->SetNumberField(TEXT("offset"), 2);
	const TSharedPtr<FJsonObject> PageData = CortexCOListNodeTypes(*this, Handler, AssetPath, Page);
	if (TestNotNull(TEXT("page succeeds"), PageData.Get()))
	{
		const TArray<TSharedPtr<FJsonObject>> PageEntries = CortexCONodeTypeEntries(PageData);
		TestEqual(TEXT("page returns limit entries"), PageEntries.Num(), 5);
		TestEqual(TEXT("returned_count matches"), static_cast<int32>(PageData->GetNumberField(TEXT("returned_count"))), 5);
		TestEqual(TEXT("offset echoed"), static_cast<int32>(PageData->GetNumberField(TEXT("offset"))), 2);
		TestTrue(TEXT("has_more is true mid-list"), PageData->GetBoolField(TEXT("has_more")));
		TestEqual(TEXT("next_offset follows the page"), static_cast<int32>(PageData->GetNumberField(TEXT("next_offset"))), 7);
		TestEqual(TEXT("total counts all entries"), static_cast<int32>(PageData->GetNumberField(TEXT("total"))), Entries.Num());
		if (PageEntries.Num() == 5 && Entries.Num() >= 7)
		{
			TestEqual(TEXT("page is a stable slice of the full list"),
				CortexCOEntryString(PageEntries[0], TEXT("node_type")), CortexCOEntryString(Entries[2], TEXT("node_type")));
		}
	}

	// Search narrows by class, title or category, case-insensitively.
	TSharedPtr<FJsonObject> Search = CortexCOTest::MakeJson();
	Search->SetStringField(TEXT("search"), TEXT("sWiTcH"));
	{
		const TArray<TSharedPtr<FJsonObject>> Found = CortexCOCollectAllNodeTypes(*this, Handler, AssetPath, Search);
		TestTrue(TEXT("search finds the Switch variants"), Found.Num() >= SwitchVariants && Found.Num() > 0);
		TestTrue(TEXT("search narrows the list"), Found.Num() < Entries.Num());
		for (const TSharedPtr<FJsonObject>& Entry : Found)
		{
			const FString Haystack = CortexCOEntryString(Entry, TEXT("class")) + CortexCOEntryString(Entry, TEXT("title"))
				+ CortexCOEntryString(Entry, TEXT("category")) + CortexCOEntryString(Entry, TEXT("node_type"));
			TestTrue(TEXT("search result matches the query"), Haystack.Contains(TEXT("switch"), ESearchCase::IgnoreCase));
		}
	}

	// recommended_only:false adds every other compatible concrete class as source:class entries.
	TSharedPtr<FJsonObject> All = CortexCOTest::MakeJson();
	All->SetBoolField(TEXT("recommended_only"), false);
	{
		const TArray<TSharedPtr<FJsonObject>> AllEntries = CortexCOCollectAllNodeTypes(*this, Handler, AssetPath, All);
		TestTrue(TEXT("all list is a superset in size"), AllEntries.Num() >= Entries.Num());
		for (const TSharedPtr<FJsonObject>& Entry : AllEntries)
		{
			const FString Source = CortexCOEntryString(Entry, TEXT("source"));
			TestTrue(TEXT("source is menu or class"), Source == TEXT("menu") || Source == TEXT("class"));
			TestFalse(TEXT("macro-only tunnel nodes are never offered"), CortexCOEntryString(Entry, TEXT("class")).Contains(TEXT("Tunnel")));
			if (Source == TEXT("class"))
			{
				TestFalse(TEXT("class-only entries carry no menu node_type"), Entry->HasField(TEXT("node_type")));
			}
		}
	}

	// Refusals.
	const FCortexCommandResult Missing = CortexCOTest::Run(Handler, TEXT("list_node_types"), CortexCOTest::MakeJson());
	TestEqual(TEXT("missing asset_path is INVALID_FIELD"), Missing.ErrorCode, CortexErrorCodes::InvalidField);
	TSharedPtr<FJsonObject> BadLimit = CortexCOTest::MakeJson();
	BadLimit->SetStringField(TEXT("asset_path"), AssetPath);
	BadLimit->SetNumberField(TEXT("limit"), 0);
	TestEqual(TEXT("limit 0 is INVALID_FIELD"), CortexCOTest::Run(Handler, TEXT("list_node_types"), BadLimit).ErrorCode, CortexErrorCodes::InvalidField);
	TSharedPtr<FJsonObject> NoAsset = CortexCOTest::MakeJson();
	NoAsset->SetStringField(TEXT("asset_path"), Folder / TEXT("CO_Missing"));
	TestEqual(TEXT("unknown asset is ASSET_NOT_FOUND"), CortexCOTest::Run(Handler, TEXT("list_node_types"), NoAsset).ErrorCode, CortexErrorCodes::AssetNotFound);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCONodeTypeAddConfiguredTest,
	"Cortex.CustomizableObject.NodeTypes.AddConfiguredNodeType",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCONodeTypeAddConfiguredTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;
	const FString AssetPath = Folder / TEXT("CO_Add");
	UCustomizableObject* Object = CortexCONodeTypeCreateObject(Scope, Handler, AssetPath);
	if (!TestNotNull(TEXT("object is created"), Object))
	{
		return false;
	}

	TSharedPtr<FJsonObject> Search = CortexCOTest::MakeJson();
	Search->SetStringField(TEXT("search"), TEXT("CONodeSwitch"));
	const TArray<TSharedPtr<FJsonObject>> Variants = CortexCOCollectAllNodeTypes(*this, Handler, AssetPath, Search);
	if (!TestTrue(TEXT("Switch variants are discoverable"), Variants.Num() >= 2))
	{
		return false;
	}

	// The plain class still needs configuration; the refusal points at the configured variants.
	const TSharedPtr<FJsonObject> Graph0 = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TSharedPtr<FJsonObject> ClassParams = CortexCOTest::MakeJson();
	ClassParams->SetStringField(TEXT("asset_path"), AssetPath);
	ClassParams->SetStringField(TEXT("class"), TEXT("CONodeSwitch"));
	ClassParams->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(Graph0));
	const FCortexCommandResult Refused = CortexCOTest::Run(Handler, TEXT("add_node"), ClassParams);
	TestEqual(TEXT("plain class is CLASS_REQUIRES_CONFIGURATION"), Refused.ErrorCode,
		CortexCustomizableObjectErrorCodes::ClassRequiresConfiguration);
	const TArray<TSharedPtr<FJsonValue>>* Hints = CortexCOTest::ArrayField(Refused.ErrorDetails, TEXT("node_types"));
	TestTrue(TEXT("refusal lists the configured node_types"), Hints != nullptr && Hints->Num() >= 2);
	FString FirstHint;
	if (Hints != nullptr && Hints->Num() > 0)
	{
		(*Hints)[0]->TryGetString(FirstHint);
	}
	TestEqual(TEXT("the first hint is a discoverable node_type"), FirstHint, CortexCOEntryString(Variants[0], TEXT("node_type")));

	// Dry run leaves the graph untouched.
	const FString NodeTypeA = CortexCOEntryString(Variants[0], TEXT("node_type"));
	const FString NodeTypeB = CortexCOEntryString(Variants[1], TEXT("node_type"));
	const TSharedPtr<FJsonObject> Fingerprint = CortexCOTest::FingerprintOf(Graph0);
	const FCortexCommandResult DryRun = CortexCOTest::Run(Handler, TEXT("add_node"),
		CortexCOAddNodeTypeParams(AssetPath, NodeTypeA, Fingerprint, true));
	TestTrue(TEXT("dry_run by node_type succeeds"), DryRun.bSuccess);
	TestEqual(TEXT("dry_run leaves the fingerprint unchanged"),
		CortexCOTest::Serialize(CortexCOTest::FingerprintOf(CortexCOTest::ReadGraph(*this, Handler, AssetPath))),
		CortexCOTest::Serialize(Fingerprint));

	// Real add: the configured template yields valid, categorized pins.
	const FCortexCommandResult AddA = CortexCOTest::Run(Handler, TEXT("add_node"),
		CortexCOAddNodeTypeParams(AssetPath, NodeTypeA, Fingerprint));
	if (!TestTrue(*FString::Printf(TEXT("add_node by node_type succeeds: %s"), *AddA.ErrorMessage), AddA.bSuccess))
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* NodeA = nullptr;
	if (TestTrue(TEXT("response carries the node"), AddA.Data->TryGetObjectField(TEXT("node"), NodeA) && NodeA != nullptr))
	{
		TestEqual(TEXT("node class is the Switch class"), CortexCOEntryString(*NodeA, TEXT("class")), FString(TEXT("CONodeSwitch")));
		const TArray<TSharedPtr<FJsonValue>>* Pins = CortexCOTest::ArrayField(*NodeA, TEXT("pins"));
		TestTrue(TEXT("configured node has pins"), Pins != nullptr && Pins->Num() > 0);
	}
	TestTrue(TEXT("package is dirty after a real add"), Object->GetOutermost()->IsDirty());

	// A different variant yields a different configuration (pin categories differ).
	const TSharedPtr<FJsonObject> Graph1 = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const FCortexCommandResult AddB = CortexCOTest::Run(Handler, TEXT("add_node"),
		CortexCOAddNodeTypeParams(AssetPath, NodeTypeB, CortexCOTest::FingerprintOf(Graph1)));
	TestTrue(TEXT("second variant is addable"), AddB.bSuccess);
	if (AddA.bSuccess && AddB.bSuccess)
	{
		const TSharedPtr<FJsonObject>* NodeB = nullptr;
		AddB.Data->TryGetObjectField(TEXT("node"), NodeB);
		auto Categories = [](const TSharedPtr<FJsonObject>& Node)
		{
			TSet<FString> Result;
			const TArray<TSharedPtr<FJsonValue>>* Pins = CortexCOTest::ArrayField(Node, TEXT("pins"));
			if (Pins != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Pin : *Pins)
				{
					Result.Add(CortexCOEntryString(Pin->AsObject(), TEXT("category")));
				}
			}
			return Result;
		};
		TestTrue(TEXT("variants differ by configured pin type"),
			NodeA != nullptr && NodeB != nullptr && !Categories(*NodeA).Difference(Categories(*NodeB)).IsEmpty());
	}

	// Argument validation.
	const TSharedPtr<FJsonObject> Graph2 = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	TSharedPtr<FJsonObject> Both = CortexCOAddNodeTypeParams(AssetPath, NodeTypeA, CortexCOTest::FingerprintOf(Graph2));
	Both->SetStringField(TEXT("class"), TEXT("CustomizableObjectNodeObjectChild"));
	TestEqual(TEXT("class + node_type is INVALID_FIELD"), CortexCOTest::Run(Handler, TEXT("add_node"), Both).ErrorCode, CortexErrorCodes::InvalidField);
	TSharedPtr<FJsonObject> Neither = CortexCOTest::MakeJson();
	Neither->SetStringField(TEXT("asset_path"), AssetPath);
	Neither->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(Graph2));
	TestEqual(TEXT("neither class nor node_type is INVALID_FIELD"), CortexCOTest::Run(Handler, TEXT("add_node"), Neither).ErrorCode, CortexErrorCodes::InvalidField);
	const FCortexCommandResult Unknown = CortexCOTest::Run(Handler, TEXT("add_node"),
		CortexCOAddNodeTypeParams(AssetPath, TEXT("Nope|Nothing"), CortexCOTest::FingerprintOf(Graph2)));
	TestEqual(TEXT("unknown node_type is CLASS_NOT_FOUND"), Unknown.ErrorCode, CortexErrorCodes::ClassNotFound);

	// A menu entry that is the base Object node is refused when the graph already has one.
	TSharedPtr<FJsonObject> BaseSearch = CortexCOTest::MakeJson();
	BaseSearch->SetStringField(TEXT("search"), TEXT("Base Object"));
	const TArray<TSharedPtr<FJsonObject>> BaseEntries = CortexCOCollectAllNodeTypes(*this, Handler, AssetPath, BaseSearch);
	TestEqual(TEXT("a graph that already has a base node is not offered another one"), BaseEntries.Num(), 0);
	return true;
}
