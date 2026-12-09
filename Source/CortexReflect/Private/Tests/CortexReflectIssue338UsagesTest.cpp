// Issue 338 item 2: find_usages must resolve a variable node's member owner instead of matching its name alone, and
// must report a K2Node_PropertyAccess path that calls the queried function.

#include "Misc/AutomationTest.h"

#include "CortexReflectIssue122TestSupport.h"
#include "CortexTypes.h"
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
#include "Operations/CortexReflectNodeRefs.h"
#include "UObject/UnrealType.h"

namespace
{
	using FIssue338Fixture = CortexIssue122ReflectTest::FFixture;

	FEdGraphPinType DoubleType()
	{
		FEdGraphPinType Type;
		Type.PinCategory = UEdGraphSchema_K2::PC_Real;
		Type.PinSubCategory = UEdGraphSchema_K2::PC_Double;
		return Type;
	}

	void AddSelfVariable(UBlueprint* Blueprint, const TCHAR* Name)
	{
		FBlueprintEditorUtils::AddMemberVariable(Blueprint, FName(Name), DoubleType());
	}

	UK2Node_VariableGet* AddSelfVariableGet(UBlueprint* Blueprint, const TCHAR* Name)
	{
		UEdGraph* Graph = FIssue338Fixture::EventGraph(Blueprint);
		FGraphNodeCreator<UK2Node_VariableGet> Creator(*Graph);
		UK2Node_VariableGet* Node = Creator.CreateNode();
		Node->VariableReference.SetSelfMember(FName(Name));
		Creator.Finalize();
		return Node;
	}

	/**
	 * K2Node_PropertyAccess is declared in an engine plugin's private header, so it is recognised by class name and its
	 * reflected Path array is written directly, exactly as the production reader resolves it.
	 */
	UEdGraphNode* AddPropertyAccess(UEdGraph* Graph, const TArray<FString>& Path)
	{
		UClass* NodeClass = FindObject<UClass>(nullptr, TEXT("/Script/PropertyAccessNode.K2Node_PropertyAccess"));
		if (!NodeClass || !Graph)
		{
			return nullptr;
		}
		const FArrayProperty* PathProperty = FindFProperty<FArrayProperty>(NodeClass, TEXT("Path"));
		if (!PathProperty || !CastField<FStrProperty>(PathProperty->Inner))
		{
			return nullptr;
		}
		UEdGraphNode* Node = NewObject<UEdGraphNode>(Graph, NodeClass);
		Node->CreateNewGuid();
		Graph->Nodes.Add(Node);
		FScriptArrayHelper Helper(PathProperty, PathProperty->ContainerPtrToValuePtr<void>(Node));
		for (const FString& Segment : Path)
		{
			*reinterpret_cast<FString*>(Helper.GetRawPtr(Helper.AddValue())) = Segment;
		}
		return Node;
	}

	TSharedPtr<FJsonObject> UsagesParams(const FString& ClassName, const FString& Symbol, const FString& PathFilter)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("symbol"), Symbol);
		Params->SetStringField(TEXT("class_name"), ClassName);
		Params->SetStringField(TEXT("scope"), TEXT("all"));
		Params->SetStringField(TEXT("path_filter"), PathFilter);
		Params->SetBoolField(TEXT("deep_scan"), true);
		Params->SetNumberField(TEXT("max_blueprints"), 100);
		Params->SetNumberField(TEXT("not_scanned_limit"), 100);
		return Params;
	}

	TSharedPtr<FJsonObject> UsageFor(const TSharedPtr<FJsonObject>& Data, const FString& AssetPath)
	{
		for (const TSharedPtr<FJsonObject>& Usage : CortexIssue122ReflectTest::Objects(Data, TEXT("usages")))
		{
			if (Usage.IsValid() && Usage->GetStringField(TEXT("asset_path")) == AssetPath)
			{
				return Usage;
			}
		}
		return nullptr;
	}

	TArray<FString> ReferenceTypes(const TSharedPtr<FJsonObject>& Usage)
	{
		TArray<FString> Types;
		for (const TSharedPtr<FJsonObject>& Reference : CortexIssue122ReflectTest::Objects(Usage, TEXT("references")))
		{
			if (Reference.IsValid())
			{
				Types.Add(Reference->GetStringField(TEXT("type")));
			}
		}
		return Types;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectUsagesMemberOwnerTest,
	"Cortex.Reflect.Usages.MemberOwner",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectUsagesMemberOwnerTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FIssue338Fixture Fixture;

	UBlueprint* Owner = Fixture.MakeBlueprint(TEXT("BP_Issue338Owner"), AActor::StaticClass());
	if (!TestNotNull(TEXT("owner Blueprint"), Owner))
	{
		return false;
	}
	AddSelfVariable(Owner, TEXT("Health"));
	FKismetEditorUtilities::CompileBlueprint(Owner);

	// The shadow Blueprint is unrelated to the owner; only its cast to the owner makes it a candidate.
	UBlueprint* Shadow = Fixture.MakeBlueprint(TEXT("BP_Issue338Shadow"), AActor::StaticClass());
	UBlueprint* Child = Fixture.MakeBlueprint(TEXT("BP_Issue338Child"), Owner->GeneratedClass);
	if (!TestNotNull(TEXT("shadow Blueprint"), Shadow) || !TestNotNull(TEXT("child Blueprint"), Child))
	{
		return false;
	}
	AddSelfVariable(Shadow, TEXT("Health"));
	AddSelfVariableGet(Shadow, TEXT("Health"));
	FIssue338Fixture::AddCast(FIssue338Fixture::EventGraph(Shadow), Owner->GeneratedClass);
	FKismetEditorUtilities::CompileBlueprint(Shadow);

	AddSelfVariableGet(Child, TEXT("Health"));
	FKismetEditorUtilities::CompileBlueprint(Child);

	if (!TestTrue(TEXT("owner saved"), Fixture.SaveAsset(Owner))
		|| !TestTrue(TEXT("shadow saved"), Fixture.SaveAsset(Shadow))
		|| !TestTrue(TEXT("child saved"), Fixture.SaveAsset(Child)))
	{
		return false;
	}
	Fixture.RegisterSavedFiles();

	const FCortexCommandResult Result = CortexIssue122ReflectTest::Run(
		TEXT("find_usages"), UsagesParams(Owner->GetPathName(), TEXT("Health"), Fixture.Dir));
	if (!TestTrue(TEXT("find_usages succeeds"), Result.bSuccess))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> ShadowUsage = UsageFor(Result.Data, Shadow->GetPathName());
	if (TestNotNull(TEXT("the shadow Blueprint is a candidate through its cast to the queried class"), ShadowUsage.Get()))
	{
		const TArray<FString> Types = ReferenceTypes(ShadowUsage);
		TestTrue(TEXT("the cast to the queried class is reported"), Types.Contains(TEXT("cast")));
		TestFalse(TEXT("the shadow's own same-named variable is not a read of the queried symbol"),
			Types.Contains(TEXT("read")));
	}

	const TSharedPtr<FJsonObject> ChildUsage = UsageFor(Result.Data, Child->GetPathName());
	if (TestNotNull(TEXT("the derived Blueprint is scanned"), ChildUsage.Get()))
	{
		TestTrue(TEXT("the inherited variable get is a read of the queried symbol"),
			ReferenceTypes(ChildUsage).Contains(TEXT("read")));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectUsagesPropertyAccessTest,
	"Cortex.Reflect.Usages.PropertyAccess",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectUsagesPropertyAccessTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FIssue338Fixture Fixture;

	UBlueprint* Child = Fixture.MakeBlueprint(TEXT("BP_Issue338PAChild"), AActor::StaticClass());
	if (!TestNotNull(TEXT("child Blueprint"), Child))
	{
		return false;
	}
	// A property access path that calls a function and then reads a property of its result.
	const TArray<FString> Path = { TEXT("K2_GetActorLocation"), TEXT("X") };
	UEdGraphNode* const PropertyAccess = AddPropertyAccess(FIssue338Fixture::EventGraph(Child), Path);
	if (!TestNotNull(TEXT("the property access node is created"), PropertyAccess))
	{
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(Child);

	const FArrayProperty* PathProperty = FindFProperty<FArrayProperty>(PropertyAccess->GetClass(), TEXT("Path"));
	if (TestNotNull(TEXT("the property access node exposes its path"), PathProperty))
	{
		FScriptArrayHelper Helper(PathProperty, PathProperty->ContainerPtrToValuePtr<void>(PropertyAccess));
		TestEqual(TEXT("the property access path keeps both segments"), Helper.Num(), Path.Num());
	}
	TestNotNull(TEXT("the child skeleton carries the queried function"),
		Child->SkeletonGeneratedClass ? Child->SkeletonGeneratedClass->FindFunctionByName(TEXT("K2_GetActorLocation")) : nullptr);

	TArray<FName> ResolvedFunctions;
	const bool bPathResolved = CortexReflectNodeRefs::ForEachPropertyAccessFunction(
		PropertyAccess, [&ResolvedFunctions](const UFunction* Function) { ResolvedFunctions.Add(Function->GetFName()); });
	TestTrue(TEXT("the property access path resolves through the editor feature"), bPathResolved);
	TestTrue(TEXT("the resolved path names the queried function"),
		ResolvedFunctions.Contains(FName(TEXT("K2_GetActorLocation"))));

	if (!TestTrue(TEXT("child saved"), Fixture.SaveAsset(Child)))
	{
		return false;
	}
	Fixture.RegisterSavedFiles();

	const FCortexCommandResult Result = CortexIssue122ReflectTest::Run(
		TEXT("find_usages"), UsagesParams(TEXT("AActor"), TEXT("K2_GetActorLocation"), Fixture.Dir));
	if (!TestTrue(TEXT("find_usages succeeds"), Result.bSuccess))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> ChildUsage = UsageFor(Result.Data, Child->GetPathName());
	if (TestNotNull(TEXT("the property-access Blueprint is scanned"), ChildUsage.Get()))
	{
		TestTrue(TEXT("the property-access path is reported as a usage of the queried function"),
			ReferenceTypes(ChildUsage).Contains(TEXT("property_access")));
	}

	return true;
}
