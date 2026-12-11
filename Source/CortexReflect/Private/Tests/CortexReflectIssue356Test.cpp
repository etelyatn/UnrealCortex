// Issue 356: exact-first class resolution, real Blueprint display names, missing-asset refusals,
// delegate member usages, type-reference separation, and aggregated missing parameters.

#include "Misc/AutomationTest.h"

#include "CortexCommandRouter.h"
#include "CortexReflectCommandHandler.h"
#include "CortexReflectIssue122TestSupport.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "K2Node_AddDelegate.h"
#include "K2Node_CallDelegate.h"
#include "K2Node_ClearDelegate.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_RemoveDelegate.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexReflectIssue356Test
{
	using namespace CortexIssue122ReflectTest;

	UBlueprint* MakeBlueprintIn(const FString& Directory, const FString& Name)
	{
		UPackage* Package = CreatePackage(*FString::Printf(TEXT("%s/%s"), *Directory, *Name));
		UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
			AActor::StaticClass(),
			Package,
			FName(*Name),
			BPTYPE_Normal,
			UBlueprint::StaticClass(),
			UBlueprintGeneratedClass::StaticClass(),
			NAME_None);
		if (Blueprint)
		{
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
		}
		return Blueprint;
	}

	void RetireBlueprintTree(UBlueprint* Blueprint)
	{
		if (!Blueprint)
		{
			return;
		}
		ResetUndoHistory();
		if (Blueprint->GeneratedClass)
		{
			Blueprint->GeneratedClass->MarkAsGarbage();
		}
		if (Blueprint->SkeletonGeneratedClass)
		{
			Blueprint->SkeletonGeneratedClass->MarkAsGarbage();
		}
		Blueprint->ClearFlags(RF_Public | RF_Standalone);
		if (UPackage* Package = Blueprint->GetOutermost())
		{
			Package->ClearDirtyFlag();
			Blueprint->MarkAsGarbage();
			Package->MarkAsGarbage();
		}
	}

	void AddDispatcher(UBlueprint* Blueprint, const TCHAR* Name)
	{
		FEdGraphPinType DelegateType;
		DelegateType.PinCategory = UEdGraphSchema_K2::PC_MCDelegate;
		FBlueprintEditorUtils::AddMemberVariable(Blueprint, FName(Name), DelegateType);

		const UEdGraphSchema_K2* K2Schema = GetDefault<UEdGraphSchema_K2>();
		UEdGraph* Signature = FBlueprintEditorUtils::CreateNewGraph(
			Blueprint, FName(Name), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		Signature->bEditable = false;
		K2Schema->CreateDefaultNodesForGraph(*Signature);
		K2Schema->CreateFunctionGraphTerminators(*Signature, static_cast<UClass*>(nullptr));
		K2Schema->AddExtraFunctionFlags(Signature, FUNC_BlueprintCallable | FUNC_BlueprintEvent | FUNC_Public);
		K2Schema->MarkFunctionEntryAsEditable(Signature, true);
		Blueprint->DelegateSignatureGraphs.Add(Signature);
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
	}

	template <typename TNode>
	TNode* AddNode(UEdGraph* Graph, UClass* DelegateOwner, const TCHAR* DelegateName)
	{
		FGraphNodeCreator<TNode> Creator(*Graph);
		TNode* Node = Creator.CreateNode();
		Node->DelegateReference.SetExternalMember(FName(DelegateName), DelegateOwner);
		Creator.Finalize();
		return Node;
	}

	TSharedPtr<FJsonObject> FindChildByAssetPath(const TSharedPtr<FJsonObject>& Node, const FString& AssetPath)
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
			if (const TSharedPtr<FJsonObject> Found = FindChildByAssetPath(Child, AssetPath))
			{
				return Found;
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> FindUsageRecord(const TSharedPtr<FJsonObject>& Data, const FString& BlueprintName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Usages = nullptr;
		if (!Data.IsValid() || !Data->TryGetArrayField(TEXT("usages"), Usages) || Usages == nullptr)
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

	const TArray<TSharedPtr<FJsonValue>>* ReferencesOf(const TSharedPtr<FJsonObject>& Usage)
	{
		const TArray<TSharedPtr<FJsonValue>>* References = nullptr;
		return Usage.IsValid() && Usage->TryGetArrayField(TEXT("references"), References) ? References : nullptr;
	}

	bool HasReferenceType(const TSharedPtr<FJsonObject>& Usage, const TCHAR* Type)
	{
		const TArray<TSharedPtr<FJsonValue>>* References = ReferencesOf(Usage);
		if (!References)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *References)
		{
			const TSharedPtr<FJsonObject> Reference = Value->AsObject();
			if (Reference.IsValid() && Reference->GetStringField(TEXT("type")) == Type)
			{
				return true;
			}
		}
		return false;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue356ExactNameTest,
	"Cortex.Reflect.Issue356.ExactBlueprintName",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexReflectIssue356ExactNameTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue356Test;

	FFixture Fixture;
	const FString Suffix = Fixture.Suffix;
	UBlueprint* Foo = Fixture.MakeBlueprint(FString::Printf(TEXT("Foo_%s"), *Suffix), AActor::StaticClass());
	UBlueprint* AFoo = Fixture.MakeBlueprint(FString::Printf(TEXT("AFoo_%s"), *Suffix), AActor::StaticClass());
	if (!TestNotNull(TEXT("Foo Blueprint"), Foo) || !TestNotNull(TEXT("AFoo Blueprint"), AFoo)
		|| !TestNotNull(TEXT("Foo generated class"), Foo->GeneratedClass.Get())
		|| !TestNotNull(TEXT("AFoo generated class"), AFoo->GeneratedClass.Get()))
	{
		return false;
	}

	const FString InputName = AFoo->GeneratedClass->GetName();
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("class_name"), InputName);
	const FCortexCommandResult Result = Run(TEXT("class_detail"), Params);

	TestTrue(*FString::Printf(TEXT("class_detail resolves the exact A-named Blueprint (%s)"), *Result.ErrorMessage), Result.bSuccess);
	if (!Result.Data.IsValid())
	{
		return false;
	}
	TestEqual(TEXT("name is the exact generated class"), Result.Data->GetStringField(TEXT("name")), InputName);
	TestEqual(TEXT("asset_path is the AFoo Blueprint"), Result.Data->GetStringField(TEXT("asset_path")), AFoo->GetPathName());

	const TSharedPtr<FJsonObject>* Resolution = nullptr;
	if (TestTrue(TEXT("class_resolution object"), Result.Data->TryGetObjectField(TEXT("class_resolution"), Resolution) && Resolution && Resolution->IsValid()))
	{
		TestEqual(TEXT("matched_by exact_class_name"), (*Resolution)->GetStringField(TEXT("matched_by")), FString(TEXT("exact_class_name")));
		TestEqual(TEXT("resolved name"), (*Resolution)->GetStringField(TEXT("resolved")), InputName);
		TestEqual(TEXT("class path"), (*Resolution)->GetStringField(TEXT("class_path")), AFoo->GeneratedClass->GetPathName());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue356NativePrefixTest,
	"Cortex.Reflect.Issue356.NativePrefixReported",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexReflectIssue356NativePrefixTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue356Test;

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("class_name"), TEXT("AActor"));
		const FCortexCommandResult Result = Run(TEXT("class_detail"), Params);
		TestTrue(TEXT("AActor resolves"), Result.bSuccess);
		const TSharedPtr<FJsonObject>* Resolution = nullptr;
		if (TestTrue(TEXT("AActor class_resolution"), Result.Data.IsValid()
			&& Result.Data->TryGetObjectField(TEXT("class_resolution"), Resolution) && Resolution && Resolution->IsValid()))
		{
			TestEqual(TEXT("AActor used the native prefix"), (*Resolution)->GetStringField(TEXT("matched_by")), FString(TEXT("native_prefix")));
			TestEqual(TEXT("AActor resolved name"), (*Resolution)->GetStringField(TEXT("resolved")), FString(TEXT("AActor")));
		}
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("class_name"), TEXT("Actor"));
		const FCortexCommandResult Result = Run(TEXT("class_detail"), Params);
		TestTrue(TEXT("Actor resolves"), Result.bSuccess);
		const TSharedPtr<FJsonObject>* Resolution = nullptr;
		if (TestTrue(TEXT("Actor class_resolution"), Result.Data.IsValid()
			&& Result.Data->TryGetObjectField(TEXT("class_resolution"), Resolution) && Resolution && Resolution->IsValid()))
		{
			TestEqual(TEXT("stripped native name is an exact class name"), (*Resolution)->GetStringField(TEXT("matched_by")), FString(TEXT("exact_class_name")));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue356AmbiguousTest,
	"Cortex.Reflect.Issue356.AmbiguousNameRefused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexReflectIssue356AmbiguousTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue356Test;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Name = FString::Printf(TEXT("Dup_%s"), *Suffix);
	const FString DirA = FString::Printf(TEXT("/Game/Temp/Issue356A_%s"), *Suffix);
	const FString DirB = FString::Printf(TEXT("/Game/Temp/Issue356B_%s"), *Suffix);
	UBlueprint* A = MakeBlueprintIn(DirA, Name);
	UBlueprint* B = MakeBlueprintIn(DirB, Name);
	if (!TestNotNull(TEXT("first duplicate Blueprint"), A) || !TestNotNull(TEXT("second duplicate Blueprint"), B))
	{
		RetireBlueprintTree(A);
		RetireBlueprintTree(B);
		return false;
	}

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("class_name"), FString::Printf(TEXT("%s_C"), *Name));
	const FCortexCommandResult Result = Run(TEXT("class_detail"), Params);

	TestFalse(TEXT("short name is ambiguous"), Result.bSuccess);
	TestEqual(TEXT("ambiguity code"), Result.ErrorCode, FString(CortexErrorCodes::AmbiguousClass));
	const TArray<TSharedPtr<FJsonValue>>* Candidates = nullptr;
	if (TestTrue(TEXT("candidates details"), Result.ErrorDetails.IsValid()
		&& Result.ErrorDetails->TryGetArrayField(TEXT("candidates"), Candidates) && Candidates))
	{
		TestEqual(TEXT("both classes are listed"), Candidates->Num(), 2);
	}

	RetireBlueprintTree(A);
	RetireBlueprintTree(B);
	CollectGarbage(RF_NoFlags);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue356HierarchyNameTest,
	"Cortex.Reflect.Issue356.HierarchyName",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexReflectIssue356HierarchyNameTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue356Test;

	FFixture Fixture;
	UBlueprint* Blueprint = Fixture.MakeBlueprint(FString::Printf(TEXT("Hier_%s"), *Fixture.Suffix), AActor::StaticClass());
	if (!TestNotNull(TEXT("hierarchy Blueprint"), Blueprint) || !TestNotNull(TEXT("generated class"), Blueprint->GeneratedClass.Get()))
	{
		return false;
	}

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("root"), TEXT("AActor"));
	Params->SetNumberField(TEXT("depth"), 1);
	Params->SetBoolField(TEXT("include_engine"), false);
	Params->SetNumberField(TEXT("max_results"), 1000);
	const FCortexCommandResult Result = Run(TEXT("class_hierarchy"), Params);

	if (!TestTrue(TEXT("class_hierarchy succeeds"), Result.bSuccess))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> Node = FindChildByAssetPath(Result.Data, Blueprint->GetPathName());
	if (!TestNotNull(TEXT("loaded Blueprint child"), Node.Get()))
	{
		return false;
	}
	TestEqual(TEXT("the child shows the real generated class name"),
		Node->GetStringField(TEXT("name")), Blueprint->GeneratedClass->GetName());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue356MissingAssetTest,
	"Cortex.Reflect.Issue356.MissingAssetRefused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexReflectIssue356MissingAssetTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue356Test;

	const FString Missing = FString::Printf(TEXT("/Game/NoSuchPath/Issue356_%s"),
		*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8));

	for (const TCHAR* Command : { TEXT("get_referencers"), TEXT("get_dependencies") })
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Missing);
		const FCortexCommandResult Result = Run(Command, Params);
		TestFalse(*FString::Printf(TEXT("%s refuses a missing package"), Command), Result.bSuccess);
		TestEqual(*FString::Printf(TEXT("%s returns ASSET_NOT_FOUND"), Command),
			Result.ErrorCode, FString(CortexErrorCodes::AssetNotFound));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue356MissingParamsTest,
	"Cortex.Reflect.Issue356.MissingParamsAggregated",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexReflectIssue356MissingParamsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("reflect"), TEXT("Cortex Reflect"), TEXT("1.0.0"),
		MakeShared<FCortexReflectCommandHandler>());

	const FCortexCommandResult Result = Router.Execute(TEXT("reflect.find_usages"), MakeShared<FJsonObject>());
	TestFalse(TEXT("find_usages without either required param fails"), Result.bSuccess);
	TestEqual(TEXT("aggregated refusal code"), Result.ErrorCode, FString(CortexErrorCodes::InvalidField));
	TestTrue(TEXT("symbol is named"), Result.ErrorMessage.Contains(TEXT("symbol (string)")));
	TestTrue(TEXT("class_name is named in the same refusal"), Result.ErrorMessage.Contains(TEXT("class_name (string)")));
	TestTrue(TEXT("refusal is plural"), Result.ErrorMessage.Contains(TEXT("Missing required params:")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue356DelegateUsagesTest,
	"Cortex.Reflect.Issue356.DelegateBindUsage",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexReflectIssue356DelegateUsagesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue356Test;

	FFixture Fixture;
	UBlueprint* Source = Fixture.MakeBlueprint(FString::Printf(TEXT("Source_%s"), *Fixture.Suffix), AActor::StaticClass());
	if (!TestNotNull(TEXT("source Blueprint"), Source) || !TestNotNull(TEXT("source generated class"), Source->GeneratedClass.Get()))
	{
		return false;
	}
	AddDispatcher(Source, TEXT("OnDone"));
	FKismetEditorUtilities::CompileBlueprint(Source);
	if (!TestTrue(TEXT("source Blueprint saved"), Fixture.SaveAsset(Source)))
	{
		return false;
	}

	UBlueprint* Target = Fixture.MakeBlueprint(FString::Printf(TEXT("Target_%s"), *Fixture.Suffix), AActor::StaticClass());
	if (!TestNotNull(TEXT("target Blueprint"), Target))
	{
		return false;
	}
	UEdGraph* Graph = FBlueprintEditorUtils::FindEventGraph(Target);
	if (!TestNotNull(TEXT("target event graph"), Graph))
	{
		return false;
	}

	AddNode<UK2Node_AddDelegate>(Graph, Source->GeneratedClass, TEXT("OnDone"));
	AddNode<UK2Node_RemoveDelegate>(Graph, Source->GeneratedClass, TEXT("OnDone"));
	AddNode<UK2Node_ClearDelegate>(Graph, Source->GeneratedClass, TEXT("OnDone"));
	AddNode<UK2Node_CallDelegate>(Graph, Source->GeneratedClass, TEXT("OnDone"));

	FGraphNodeCreator<UK2Node_DynamicCast> CastCreator(*Graph);
	UK2Node_DynamicCast* Cast = CastCreator.CreateNode();
	Cast->TargetType = Source->GeneratedClass;
	CastCreator.Finalize();

	// The cast node makes the target package a hard referencer of the source package, so find_usages
	// discovers it. The target is saved but not compiled: unwired delegate pins would log compiler errors.
	Target->GetOutermost()->MarkPackageDirty();
	if (!TestTrue(TEXT("target Blueprint saved"), Fixture.SaveAsset(Target)))
	{
		return false;
	}
	Fixture.RegisterSavedFiles();
	IAssetRegistry::GetChecked().WaitForCompletion();

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("symbol"), TEXT("OnDone"));
	Params->SetStringField(TEXT("class_name"), Source->GetPathName());
	Params->SetStringField(TEXT("path_filter"), Fixture.Dir);
	Params->SetNumberField(TEXT("max_blueprints"), 200);
	Params->SetNumberField(TEXT("limit"), 100);
	const FCortexCommandResult Result = Run(TEXT("find_usages"), Params);

	if (!TestTrue(*FString::Printf(TEXT("find_usages succeeds (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> Usage = FindUsageRecord(Result.Data, Target->GetName());
	if (!TestNotNull(TEXT("target Blueprint is listed as a usage"), Usage.Get()))
	{
		return false;
	}
	TestTrue(TEXT("bind node is a member usage"), HasReferenceType(Usage, TEXT("bind")));
	TestTrue(TEXT("unbind node is a member usage"), HasReferenceType(Usage, TEXT("unbind")));
	TestTrue(TEXT("clear node is a member usage"), HasReferenceType(Usage, TEXT("clear")));
	TestTrue(TEXT("call node is a member usage"), HasReferenceType(Usage, TEXT("call")));
	TestTrue(TEXT("cast counts by default"), HasReferenceType(Usage, TEXT("cast")));

	const TSharedPtr<FJsonObject>* Counts = nullptr;
	if (TestTrue(TEXT("usage_counts object"), Result.Data->TryGetObjectField(TEXT("usage_counts"), Counts) && Counts && Counts->IsValid()))
	{
		TestTrue(TEXT("member count is reported"), (*Counts)->GetNumberField(TEXT("member")) >= 4.0);
		TestTrue(TEXT("type count is reported"), (*Counts)->GetNumberField(TEXT("type")) >= 1.0);
	}

	TSharedPtr<FJsonObject> ExcludeParams = MakeShared<FJsonObject>();
	ExcludeParams->SetStringField(TEXT("symbol"), TEXT("OnDone"));
	ExcludeParams->SetStringField(TEXT("class_name"), Source->GetPathName());
	ExcludeParams->SetStringField(TEXT("path_filter"), Fixture.Dir);
	ExcludeParams->SetNumberField(TEXT("max_blueprints"), 200);
	ExcludeParams->SetNumberField(TEXT("limit"), 100);
	ExcludeParams->SetBoolField(TEXT("include_type_references"), false);
	const FCortexCommandResult Excluded = Run(TEXT("find_usages"), ExcludeParams);
	if (TestTrue(TEXT("find_usages without type references succeeds"), Excluded.bSuccess))
	{
		const TSharedPtr<FJsonObject> ExcludedUsage = FindUsageRecord(Excluded.Data, Target->GetName());
		TestTrue(TEXT("bind remains when type references are excluded"), HasReferenceType(ExcludedUsage, TEXT("bind")));
		TestFalse(TEXT("cast is excluded"), HasReferenceType(ExcludedUsage, TEXT("cast")));
		const TSharedPtr<FJsonObject>* ExcludedCounts = nullptr;
		if (TestTrue(TEXT("excluded usage_counts object"), Excluded.Data->TryGetObjectField(TEXT("usage_counts"), ExcludedCounts)
			&& ExcludedCounts && ExcludedCounts->IsValid()))
		{
			TestEqual(TEXT("no type references are counted"), (*ExcludedCounts)->GetNumberField(TEXT("type")), 0.0);
		}
	}
	return true;
}

#endif
