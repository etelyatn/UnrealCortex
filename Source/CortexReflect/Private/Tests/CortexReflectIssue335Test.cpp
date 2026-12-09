// Issue 335 reflect gaps: find_usages must publish that class_name is required, type references (cast/spawn/
// component) must be distinguishable from symbol references, and class_hierarchy must include unloaded Blueprint
// children discovered through the Asset Registry instead of listing only resident classes.

#include "Misc/AutomationTest.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexReflectCommandHandler.h"
#include "CortexReflectIssue122TestSupport.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "K2Node_VariableGet.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexReflectIssue335Test
{
	using namespace CortexIssue122ReflectTest;

	const FCortexParamInfo* FindParam(const FCortexCommandInfo& CommandInfo, const TCHAR* Name)
	{
		for (const FCortexParamInfo& Param : CommandInfo.Params)
		{
			if (Param.Name == Name)
			{
				return &Param;
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> FindUsageRecord(
		const TSharedPtr<FJsonObject>& Data, const FString& BlueprintName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Usages = nullptr;
		if (!Data.IsValid() || !Data->TryGetArrayField(TEXT("usages"), Usages))
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Usages)
		{
			const TSharedPtr<FJsonObject> Usage = Value->AsObject();
			if (Usage.IsValid() && Usage->GetStringField(TEXT("class_name")) == BlueprintName)
			{
				return Usage;
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> FindReferenceOfType(
		const TSharedPtr<FJsonObject>& Usage, const TCHAR* Type)
	{
		const TArray<TSharedPtr<FJsonValue>>* References = nullptr;
		if (!Usage.IsValid() || !Usage->TryGetArrayField(TEXT("references"), References))
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *References)
		{
			const TSharedPtr<FJsonObject> Reference = Value->AsObject();
			if (Reference.IsValid() && Reference->GetStringField(TEXT("type")) == Type)
			{
				return Reference;
			}
		}
		return nullptr;
	}

	bool HasForbiddenClassName(const TSharedPtr<FJsonObject>& Node)
	{
		FString Name;
		if (!Node.IsValid() || !Node->TryGetStringField(TEXT("name"), Name))
		{
			return false;
		}
		if (Name.StartsWith(TEXT("SKEL_")) || Name.Contains(TEXT("SKEL_"))
			|| Name.StartsWith(TEXT("REINST_")) || Name.Contains(TEXT("REINST_")))
		{
			return true;
		}
		const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
		if (Node->TryGetArrayField(TEXT("children"), Children) && Children != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Child : *Children)
			{
				if (HasForbiddenClassName(Child->AsObject()))
				{
					return true;
				}
			}
		}
		return false;
	}

	TSharedPtr<FJsonObject> FindChildByAssetPath(
		const TSharedPtr<FJsonObject>& Node, const FString& AssetPath)
	{
		const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
		if (!Node.IsValid() || !Node->TryGetArrayField(TEXT("children"), Children))
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Children)
		{
			const TSharedPtr<FJsonObject> Child = Value->AsObject();
			FString ChildAssetPath;
			if (Child.IsValid()
				&& Child->TryGetStringField(TEXT("asset_path"), ChildAssetPath)
				&& ChildAssetPath == AssetPath)
			{
				return Child;
			}
		}
		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectFindUsagesSchemaRequiredTest,
	"Cortex.Reflect.FindUsagesSchemaClassNameRequired",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectFindUsagesSchemaRequiredTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue335Test;
	using namespace CortexIssue122ReflectTest;

	FCortexReflectCommandHandler Handler;
	TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();
	const FCortexCommandInfo* FindUsages = nullptr;
	for (const FCortexCommandInfo& CommandInfo : Commands)
	{
		if (CommandInfo.Name == TEXT("find_usages"))
		{
			FindUsages = &CommandInfo;
			break;
		}
	}
	if (!TestNotNull(TEXT("find_usages command info exists"), FindUsages))
	{
		return false;
	}

	const FCortexParamInfo* ClassNameParam = FindParam(*FindUsages, TEXT("class_name"));
	if (!TestNotNull(TEXT("find_usages declares class_name"), ClassNameParam))
	{
		return false;
	}
	TestTrue(TEXT("class_name is required by the handler and must be published as required"),
		ClassNameParam->bRequired);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectFindUsagesTypeReferenceKindTest,
	"Cortex.Reflect.FindUsagesTypeReferenceKind",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectFindUsagesTypeReferenceKindTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue335Test;
	using namespace CortexIssue122ReflectTest;

	FFixture Fixture;
	UBlueprint* Caller = Fixture.MakeBlueprint(TEXT("BP_Issue335Caller"), AActor::StaticClass());
	UBlueprint* Caster = Fixture.MakeBlueprint(TEXT("BP_Issue335Caster"), AActor::StaticClass());
	if (!TestNotNull(TEXT("caller Blueprint created"), Caller)
		|| !TestNotNull(TEXT("caster Blueprint created"), Caster))
	{
		return false;
	}

	UEdGraph* CallerGraph = FFixture::EventGraph(Caller);
	UEdGraph* CasterGraph = FFixture::EventGraph(Caster);
	if (!TestNotNull(TEXT("caller event graph"), CallerGraph)
		|| !TestNotNull(TEXT("caster event graph"), CasterGraph))
	{
		return false;
	}
	TestNotNull(TEXT("caller node added"),
		FFixture::AddTypedCall(CallerGraph, TEXT("SetActorHiddenInGame"), AActor::StaticClass()));
	TestNotNull(TEXT("caster node added"), FFixture::AddCast(CasterGraph, AActor::StaticClass()));

	UK2Node_VariableGet* HiddenGet = NewObject<UK2Node_VariableGet>(CallerGraph);
	HiddenGet->VariableReference.SetSelfMember(FName(TEXT("bHidden")));
	HiddenGet->CreateNewGuid();
	HiddenGet->AllocateDefaultPins();
	CallerGraph->AddNode(HiddenGet, true, false);

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("symbol"), TEXT("SetActorHiddenInGame"));
	Params->SetStringField(TEXT("class_name"), TEXT("AActor"));
	Params->SetStringField(TEXT("scope"), TEXT("derived"));
	Params->SetStringField(TEXT("path_filter"), Fixture.Dir);
	Params->SetBoolField(TEXT("deep_scan"), false);
	Params->SetNumberField(TEXT("max_blueprints"), 50);

	const FCortexCommandResult Result = Run(TEXT("find_usages"), Params);
	if (!TestTrue(*FString::Printf(TEXT("find_usages succeeds (%s: %s)"),
			*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid()))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> CallerUsage = FindUsageRecord(Result.Data, TEXT("BP_Issue335Caller"));
	if (TestNotNull(TEXT("the real call site is a usage"), CallerUsage.Get()))
	{
		const TSharedPtr<FJsonObject> CallReference = FindReferenceOfType(CallerUsage, TEXT("call"));
		if (TestNotNull(TEXT("the real call site carries a call reference"), CallReference.Get()))
		{
			TestEqual(TEXT("a member reference is marked kind=member"),
				CallReference->GetStringField(TEXT("kind")), FString(TEXT("member")));
		}
	}

	// A cast to the owning class is a type reference, not a usage of the searched function.
	const TSharedPtr<FJsonObject> CasterUsage = FindUsageRecord(Result.Data, TEXT("BP_Issue335Caster"));
	if (TestNotNull(TEXT("the cast-only Blueprint is present"), CasterUsage.Get()))
	{
		const TSharedPtr<FJsonObject> CastReference = FindReferenceOfType(CasterUsage, TEXT("cast"));
		if (TestNotNull(TEXT("the cast-only Blueprint's cast reference is present"), CastReference.Get()))
		{
			TestEqual(TEXT("a cast reference is marked kind=type"),
				CastReference->GetStringField(TEXT("kind")), FString(TEXT("type")));
		}
	}

	TSharedPtr<FJsonObject> PropertyParams = MakeShared<FJsonObject>();
	PropertyParams->SetStringField(TEXT("symbol"), TEXT("bHidden"));
	PropertyParams->SetStringField(TEXT("class_name"), TEXT("AActor"));
	PropertyParams->SetStringField(TEXT("scope"), TEXT("derived"));
	PropertyParams->SetStringField(TEXT("path_filter"), Fixture.Dir);
	PropertyParams->SetBoolField(TEXT("deep_scan"), false);
	PropertyParams->SetNumberField(TEXT("max_blueprints"), 50);
	const FCortexCommandResult PropertyResult = Run(TEXT("find_usages"), PropertyParams);
	if (TestTrue(*FString::Printf(TEXT("property find_usages succeeds (%s: %s)"),
			*PropertyResult.ErrorCode, *PropertyResult.ErrorMessage), PropertyResult.bSuccess))
	{
		const TSharedPtr<FJsonObject> PropertyUsage = FindUsageRecord(PropertyResult.Data, TEXT("BP_Issue335Caller"));
		if (TestNotNull(TEXT("the property read is a usage"), PropertyUsage.Get()))
		{
			const TSharedPtr<FJsonObject> ReadReference = FindReferenceOfType(PropertyUsage, TEXT("read"));
			if (TestNotNull(TEXT("the property read reference is present"), ReadReference.Get()))
			{
				TestEqual(TEXT("a property reference is marked kind=member"),
					ReadReference->GetStringField(TEXT("kind")), FString(TEXT("member")));
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectHierarchyUnloadedBlueprintsTest,
	"Cortex.Reflect.HierarchyUnloadedBlueprints",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectHierarchyUnloadedBlueprintsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue335Test;
	using namespace CortexIssue122ReflectTest;

	FFixture Fixture;
	UBlueprint* Blueprint = Fixture.MakeBlueprint(TEXT("BP_Issue335Hierarchy"), AActor::StaticClass());
	if (!TestNotNull(TEXT("hierarchy Blueprint created"), Blueprint))
	{
		return false;
	}
	// A Blueprint under an engine intermediary (ACharacter) is the common CommonUI/Actor case: the
	// project-only walk prunes the engine parent, so the registry record must attach to the nearest
	// emitted ancestor instead of being dropped.
	UBlueprint* CharacterBlueprint = Fixture.MakeBlueprint(
		TEXT("BP_Issue335HierarchyCharacter"), ACharacter::StaticClass());
	if (!TestNotNull(TEXT("character hierarchy Blueprint created"), CharacterBlueprint))
	{
		return false;
	}
	UBlueprint* GrandchildBlueprint = Fixture.MakeBlueprint(
		TEXT("BP_Issue335HierarchyGrandchild"), CharacterBlueprint->GeneratedClass);
	if (!TestNotNull(TEXT("grandchild hierarchy Blueprint created"), GrandchildBlueprint))
	{
		return false;
	}
	const FString ExpectedAssetPath = Blueprint->GetPathName();
	const FString ExpectedGeneratedClassPath = Blueprint->GeneratedClass->GetPathName();
	const FString ExpectedCharacterAssetPath = CharacterBlueprint->GetPathName();
	if (!TestTrue(TEXT("saved hierarchy Blueprint"), Fixture.SaveAsset(Blueprint)))
	{
		return false;
	}
	if (!TestTrue(TEXT("saved character hierarchy Blueprint"), Fixture.SaveAsset(CharacterBlueprint)))
	{
		return false;
	}
	if (!TestTrue(TEXT("saved grandchild hierarchy Blueprint"), Fixture.SaveAsset(GrandchildBlueprint)))
	{
		return false;
	}
	Fixture.RegisterSavedFiles();
	if (!TestTrue(TEXT("unloaded hierarchy Blueprints"), FFixture::Unload({Blueprint, CharacterBlueprint, GrandchildBlueprint})))
	{
		return false;
	}
	TestNull(TEXT("generated class is not resident before the hierarchy query"),
		FindObject<UClass>(nullptr, *ExpectedGeneratedClassPath));

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("root"), TEXT("AActor"));
	Params->SetNumberField(TEXT("depth"), 1);
	Params->SetBoolField(TEXT("include_engine"), false);
	Params->SetNumberField(TEXT("max_results"), 1000);

	const FCortexCommandResult Result = Run(TEXT("class_hierarchy"), Params);
	if (!TestTrue(*FString::Printf(TEXT("class_hierarchy succeeds (%s: %s)"),
			*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid()))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> Node = FindChildByAssetPath(Result.Data, ExpectedAssetPath);
	if (!TestNotNull(TEXT("the unloaded Blueprint child is listed"), Node.Get()))
	{
		return false;
	}
	TestEqual(TEXT("the unloaded Blueprint child keeps its generated class name"),
		Node->GetStringField(TEXT("name")), FString(TEXT("ABP_Issue335Hierarchy_C")));
	TestEqual(TEXT("the unloaded Blueprint child is typed as a blueprint"),
		Node->GetStringField(TEXT("type")), FString(TEXT("blueprint")));
	bool bLoaded = true;
	TestTrue(TEXT("the unloaded Blueprint child reports its loaded state"),
		Node->TryGetBoolField(TEXT("loaded"), bLoaded));
	TestFalse(TEXT("the unloaded Blueprint child reports loaded=false"), bLoaded);

	const TSharedPtr<FJsonObject> CharacterNode = FindChildByAssetPath(Result.Data, ExpectedCharacterAssetPath);
	TestNotNull(TEXT("an unloaded Blueprint under a pruned engine parent is listed"), CharacterNode.Get());
	double Unplaced = -1.0;
	TestTrue(TEXT("the hierarchy reports the unplaced count"),
		Result.Data->TryGetNumberField(TEXT("unplaced_unloaded_blueprints"), Unplaced));
	TestEqual(TEXT("no registry Blueprint is unplaced"), static_cast<int32>(Unplaced), 0);
	bool bDepthTruncated = false;
	TestTrue(TEXT("depth reports truncation"), Result.Data->TryGetBoolField(TEXT("truncated"), bDepthTruncated) && bDepthTruncated);

	TestFalse(TEXT("the unloaded tree filters skeleton/reinstanced classes"), HasForbiddenClassName(Result.Data));

	// Keep the same Blueprint resident (compiling it creates a skeleton class) and query again.
	UBlueprint* Resident = LoadObject<UBlueprint>(nullptr, *ExpectedAssetPath);
	if (TestNotNull(TEXT("the Blueprint reloads resident"), Resident))
	{
		const FCortexCommandResult ResidentResult = Run(TEXT("class_hierarchy"), Params);
		if (TestTrue(TEXT("class_hierarchy succeeds with the Blueprint resident"), ResidentResult.bSuccess))
		{
			TestFalse(TEXT("the resident tree filters skeleton/reinstanced classes"),
				HasForbiddenClassName(ResidentResult.Data));
			const TSharedPtr<FJsonObject> ResidentNode = FindChildByAssetPath(
				ResidentResult.Data, ExpectedAssetPath);
			if (TestNotNull(TEXT("the resident Blueprint child is listed"), ResidentNode.Get()))
			{
				bool bResidentLoaded = false;
				TestTrue(TEXT("the resident Blueprint child reports loaded"),
					ResidentNode->TryGetBoolField(TEXT("loaded"), bResidentLoaded));
				TestTrue(TEXT("the resident Blueprint child reports loaded=true"), bResidentLoaded);
			}
		}
	}
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
