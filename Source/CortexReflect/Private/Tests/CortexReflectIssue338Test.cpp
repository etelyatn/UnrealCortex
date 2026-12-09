// Issue 338 item 2: find_usages must match a variable by its resolved owner, not by member name alone, and must
// report getter calls carried by K2Node_PropertyAccess paths in Animation Blueprints.

#include "Misc/AutomationTest.h"

#include "CortexReflectCommandHandler.h"
#include "CortexReflectIssue122TestSupport.h"
#include "CortexReflectIssue338TestTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "K2Node_VariableGet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/UnrealType.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexReflectIssue338Test
{
	using namespace CortexIssue122ReflectTest;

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

	TSharedPtr<FJsonObject> FindReferenceOfType(const TSharedPtr<FJsonObject>& Usage, const TCHAR* Type)
	{
		const TArray<TSharedPtr<FJsonValue>>* References = nullptr;
		if (!Usage.IsValid() || !Usage->TryGetArrayField(TEXT("references"), References) || References == nullptr)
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

	TSharedPtr<FJsonObject> FindReferenceByPath(const TSharedPtr<FJsonObject>& Usage, const FString& Path)
	{
		const TArray<TSharedPtr<FJsonValue>>* References = nullptr;
		if (!Usage.IsValid() || !Usage->TryGetArrayField(TEXT("references"), References) || References == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *References)
		{
			const TSharedPtr<FJsonObject> Reference = Value->AsObject();
			FString ReferencePath;
			if (Reference.IsValid()
				&& Reference->TryGetStringField(TEXT("path"), ReferencePath)
				&& ReferencePath == Path)
			{
				return Reference;
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> MakeFindUsagesParams(
		const FString& Symbol,
		const FString& ClassName,
		const FString& PathFilter)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("symbol"), Symbol);
		Params->SetStringField(TEXT("class_name"), ClassName);
		Params->SetStringField(TEXT("scope"), TEXT("all"));
		Params->SetStringField(TEXT("path_filter"), PathFilter);
		Params->SetBoolField(TEXT("deep_scan"), false);
		Params->SetNumberField(TEXT("max_blueprints"), 50);
		return Params;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue338VariableOwnerContextTest,
	"Cortex.Reflect.Issue338.FindUsages.VariableOwnerContext",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectIssue338VariableOwnerContextTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue338Test;

	FFixture Fixture;

	FEdGraphPinType BoolPin;
	BoolPin.PinCategory = UEdGraphSchema_K2::PC_Boolean;

	UBlueprint* Owner = Fixture.MakeBlueprint(TEXT("BP_Issue338Owner"), AActor::StaticClass());
	if (!TestNotNull(TEXT("the symbol owner Blueprint is created"), Owner)
		|| !TestTrue(TEXT("the owner declares the queried variable"),
			FBlueprintEditorUtils::AddMemberVariable(Owner, TEXT("bIssue338Flag"), BoolPin)))
	{
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(Owner);
	if (!TestNotNull(TEXT("the owner generated class exists"), Owner->GeneratedClass.Get())
		|| !TestTrue(TEXT("the owner is saved"), Fixture.SaveAsset(Owner)))
	{
		return false;
	}

	// An unrelated Blueprint that declares a variable of the same name and also references the queried class, so
	// the scan inspects it. Before the fix its own read was reported as a read of the queried symbol.
	UBlueprint* Referencer = Fixture.MakeBlueprint(TEXT("BP_Issue338Referencer"), AActor::StaticClass());
	if (!TestNotNull(TEXT("the referencing Blueprint is created"), Referencer)
		|| !TestTrue(TEXT("the referencer declares its own same-named variable"),
			FBlueprintEditorUtils::AddMemberVariable(Referencer, TEXT("bIssue338Flag"), BoolPin)))
	{
		return false;
	}

	UEdGraph* ReferencerGraph = FFixture::EventGraph(Referencer);
	if (!TestNotNull(TEXT("the referencer event graph exists"), ReferencerGraph))
	{
		return false;
	}

	UK2Node_VariableGet* SelfRead = NewObject<UK2Node_VariableGet>(ReferencerGraph);
	SelfRead->VariableReference.SetSelfMember(FName(TEXT("bIssue338Flag")));
	SelfRead->CreateNewGuid();
	SelfRead->AllocateDefaultPins();
	ReferencerGraph->AddNode(SelfRead, true, false);

	TestNotNull(TEXT("the referencer casts to the queried class"),
		FFixture::AddCast(ReferencerGraph, Owner->GeneratedClass));
	FKismetEditorUtilities::CompileBlueprint(Referencer);
	if (!TestTrue(TEXT("the referencer is saved"), Fixture.SaveAsset(Referencer)))
	{
		return false;
	}
	Fixture.RegisterSavedFiles();

	const FCortexCommandResult Result = Run(TEXT("find_usages"),
		MakeFindUsagesParams(TEXT("bIssue338Flag"), Owner->GetPathName(), Fixture.Dir));
	if (!TestTrue(FString::Printf(TEXT("find_usages succeeds (%s: %s)"),
			*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid()))
	{
		return false;
	}

	// Fixture precondition: the cast makes the unrelated Blueprint a scanned usage of the queried class.
	const TSharedPtr<FJsonObject> Usage = FindUsageRecord(Result.Data, Referencer->GetName());
	if (TestNotNull(TEXT("the unrelated Blueprint is scanned through its cast reference"), Usage.Get()))
	{
		TestNull(TEXT("its own same-named variable is not reported as a read"),
			FindReferenceOfType(Usage, TEXT("read")).Get());
		TestNull(TEXT("its own same-named variable is not reported as a write"),
			FindReferenceOfType(Usage, TEXT("write")).Get());
		TestNotNull(TEXT("the cast reference is still reported"),
			FindReferenceOfType(Usage, TEXT("cast")).Get());
	}

	Fixture.Cleanup();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue338PropertyAccessPathTest,
	"Cortex.Reflect.Issue338.FindUsages.PropertyAccessPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectIssue338PropertyAccessPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue338Test;

	FFixture Fixture;

	UBlueprint* Holder = Fixture.MakeBlueprint(
		TEXT("BP_Issue338PropertyAccess"), ACortexReflectIssue338Actor::StaticClass());
	if (!TestNotNull(TEXT("the property access holder Blueprint is created"), Holder))
	{
		return false;
	}

	UEdGraph* Graph = FFixture::EventGraph(Holder);
	if (!TestNotNull(TEXT("the holder event graph exists"), Graph))
	{
		return false;
	}

	UClass* NodeClass = FindObject<UClass>(nullptr, TEXT("/Script/PropertyAccessNode.K2Node_PropertyAccess"));
	if (!NodeClass)
	{
		AddInfo(TEXT("PropertyAccessNode plugin is unavailable; the property access case is skipped"));
		Fixture.Cleanup();
		return true;
	}

	// Fixture precondition: the native getter really returns an object array through GetReturnProperty.
	const UFunction* TargetGetter = ACortexReflectIssue338Actor::StaticClass()->FindFunctionByName(TEXT("GetTargets"));
	if (TestNotNull(TEXT("the native test actor exposes the GetTargets getter"), TargetGetter))
	{
		TestEqual(TEXT("the getter has one return parameter"), TargetGetter->NumParms, 1);
		const FProperty* ReturnProperty = TargetGetter->GetReturnProperty();
		if (TestNotNull(TEXT("the getter has a return property"), ReturnProperty))
		{
			const FArrayProperty* ReturnArray = CastField<FArrayProperty>(ReturnProperty);
			if (TestNotNull(TEXT("the getter return property is an array"), ReturnArray))
			{
				TestNotNull(TEXT("the getter array element is an object"),
					CastField<FObjectPropertyBase>(ReturnArray->Inner));
			}
		}
	}

	const auto AddPropertyAccessNode = [Graph, NodeClass](const TArray<FString>& InPath) -> UEdGraphNode*
	{
		UEdGraphNode* Node = NewObject<UEdGraphNode>(Graph, NodeClass, NAME_None, RF_Transactional);
		if (!Node)
		{
			return nullptr;
		}
		Node->CreateNewGuid();
		FArrayProperty* PathProperty = FindFProperty<FArrayProperty>(Node->GetClass(), TEXT("Path"));
		if (!PathProperty || !CastField<FStrProperty>(PathProperty->Inner))
		{
			return nullptr;
		}
		*PathProperty->ContainerPtrToValuePtr<TArray<FString>>(Node) = InPath;
		Graph->Nodes.Add(Node);
		return Node;
	};

	// 1. A getter returning AActor, then the queried function on that class.
	TestNotNull(TEXT("the non-indexed property access node is created"),
		AddPropertyAccessNode({ TEXT("GetOwner"), TEXT("K2_GetActorLocation") }));
	// 2. A getter returning an array of actors: the index unwraps it for the next segment.
	TestNotNull(TEXT("the indexed getter property access node is created"),
		AddPropertyAccessNode({ TEXT("GetTargets[0]"), TEXT("K2_GetActorLocation") }));

	const FCortexCommandResult Result = Run(TEXT("find_usages"),
		MakeFindUsagesParams(TEXT("K2_GetActorLocation"), TEXT("AActor"), Fixture.Dir));
	if (!TestTrue(FString::Printf(TEXT("find_usages succeeds (%s: %s)"),
			*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid()))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> Usage = FindUsageRecord(Result.Data, Holder->GetName());
	if (TestNotNull(TEXT("the property access Blueprint is reported as a usage"), Usage.Get()))
	{
		const TSharedPtr<FJsonObject> OwnerReference =
			FindReferenceByPath(Usage, TEXT("GetOwner.K2_GetActorLocation"));
		if (TestNotNull(TEXT("the non-indexed getter path is reported"), OwnerReference.Get()))
		{
			TestEqual(TEXT("the reference names the property access node class"),
				OwnerReference->GetStringField(TEXT("node_class")), FString(TEXT("UK2Node_PropertyAccess")));
			TestEqual(TEXT("the reference is a member reference"),
				OwnerReference->GetStringField(TEXT("kind")), FString(TEXT("member")));
			TestEqual(TEXT("the reference is a call"),
				OwnerReference->GetStringField(TEXT("type")), FString(TEXT("call")));
		}

		const TSharedPtr<FJsonObject> IndexedReference =
			FindReferenceByPath(Usage, TEXT("GetTargets[0].K2_GetActorLocation"));
		if (TestNotNull(TEXT("the indexed getter path is reported"), IndexedReference.Get()))
		{
			TestEqual(TEXT("the indexed reference names the property access node class"),
				IndexedReference->GetStringField(TEXT("node_class")), FString(TEXT("UK2Node_PropertyAccess")));
			TestEqual(TEXT("the indexed reference is a call"),
				IndexedReference->GetStringField(TEXT("type")), FString(TEXT("call")));
		}
	}

	Fixture.Cleanup();
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
