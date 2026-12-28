// Issue 293: the remove_nodes override pre-flight must not attribute calls to the removed override that dispatch
// through another Blueprint's parent class, and it must not count the declaring engine package's referencers.

#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"

#include "AssetRegistry/IAssetRegistry.h"
#include "CortexGraphIssue277TestTypes.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CallParentFunction.h"
#include "K2Node_Event.h"
#include "K2Node_Self.h"
#include "K2Node_VariableGet.h"
#include "UObject/SavePackage.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphIssue293Test
{
	using namespace CortexGraphIssue277Test;

	/**
	 * Target (child of the native fixture actor) overrides NativeHook. Sibling is an unrelated child of the same
	 * fixture class and calls its own parent's NativeHook plus its own NativeHook; Subclass is a child of Target with a
	 * self-context call; Owner calls NativeHook through a reference typed as Target's class.
	 */
	struct FCallerScopeFixture
	{
		UPackage* TargetPackage = nullptr;
		UPackage* SiblingPackage = nullptr;
		UPackage* SubclassPackage = nullptr;
		UPackage* OwnerPackage = nullptr;
		UBlueprint* Target = nullptr;
		UBlueprint* Sibling = nullptr;
		UBlueprint* Subclass = nullptr;
		UBlueprint* Owner = nullptr;
		UEdGraph* TargetGraph = nullptr;
		UEdGraph* SiblingGraph = nullptr;
		UEdGraph* SubclassGraph = nullptr;
		UEdGraph* OwnerGraph = nullptr;
		UK2Node_Event* TargetEvent = nullptr;
		UK2Node_CallParentFunction* SiblingParentCall = nullptr;
		UK2Node_CallFunction* SiblingSelfCall = nullptr;
		UK2Node_CallFunction* SiblingTargetLinkedCall = nullptr;
		UK2Node_CallFunction* SubclassSelfCall = nullptr;
		UK2Node_CallFunction* SubclassSelfNodeCall = nullptr;
		UK2Node_CallFunction* OwnerTargetCall = nullptr;
		UK2Node_CallFunction* OwnerEditorCall = nullptr;
		UK2Node_CallFunction* OwnerAncestorLinkedCall = nullptr;
	};

	UK2Node_CallFunction* MakeSelfCall(UEdGraph* Graph, const FName FunctionName)
	{
		UK2Node_CallFunction* Call = NewObject<UK2Node_CallFunction>(Graph);
		Call->FunctionReference.SetSelfMember(FunctionName);
		Call->CreateNewGuid();
		Graph->AddNode(Call, false, false);
		Call->AllocateDefaultPins();
		return Call;
	}

	UK2Node_CallFunction* MakeCallThroughClass(UEdGraph* Graph, const FName FunctionName, UClass* TargetClass)
	{
		UK2Node_CallFunction* Call = NewObject<UK2Node_CallFunction>(Graph);
		Call->FunctionReference.SetExternalMember(FunctionName, TargetClass);
		Call->CreateNewGuid();
		Graph->AddNode(Call, false, false);
		Call->AllocateDefaultPins();
		return Call;
	}

	/** A Blueprint member variable of an object class, as the owner Blueprint's reference is authored. */
	void AddObjectVariable(UBlueprint* Blueprint, const TCHAR* Name, UClass* Class)
	{
		FEdGraphPinType Type;
		Type.PinCategory = UEdGraphSchema_K2::PC_Object;
		Type.PinSubCategoryObject = Class;
		FBlueprintEditorUtils::AddMemberVariable(Blueprint, FName(Name), Type);
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
	}

	/**
	 * The shape the Blueprint editor makes for an external call: the function reference names the declaring class,
	 * and the self pin is linked from a variable getter carrying the object's actual class.
	 */
	UK2Node_CallFunction* MakeEditorCall(UEdGraph* Graph, UFunction* Function, const TCHAR* VariableName)
	{
		UK2Node_VariableGet* Get = NewObject<UK2Node_VariableGet>(Graph);
		Get->VariableReference.SetSelfMember(FName(VariableName));
		Get->CreateNewGuid();
		Graph->AddNode(Get, false, false);
		Get->AllocateDefaultPins();

		UK2Node_CallFunction* Call = NewObject<UK2Node_CallFunction>(Graph);
		Call->SetFromFunction(Function);
		Call->CreateNewGuid();
		Graph->AddNode(Call, false, false);
		Call->AllocateDefaultPins();

		UEdGraphPin* const SelfPin = GetDefault<UEdGraphSchema_K2>()->FindSelfPin(*Call, EGPD_Input);
		UEdGraphPin* const ValuePin = Get->GetValuePin();
		if (SelfPin != nullptr && ValuePin != nullptr)
		{
			SelfPin->MakeLinkTo(ValuePin);
		}
		return Call;
	}

	/** The class of the pin linked into the call's self pin; null when it is unlinked or not an object class. */
	const UClass* LinkedSelfClass(const UK2Node_CallFunction* Call)
	{
		const UEdGraphPin* const SelfPin = GetDefault<UEdGraphSchema_K2>()->FindSelfPin(*Call, EGPD_Input);
		return SelfPin != nullptr && SelfPin->LinkedTo.Num() > 0 && SelfPin->LinkedTo[0] != nullptr
			? Cast<UClass>(SelfPin->LinkedTo[0]->PinType.PinSubCategoryObject.Get())
			: nullptr;
	}

	/** A call whose self pin is wired from an explicit Self node, as the editor allows for any call target. */
	UK2Node_CallFunction* MakeSelfNodeCall(UEdGraph* Graph, UFunction* Function)
	{
		UK2Node_Self* SelfNode = NewObject<UK2Node_Self>(Graph);
		SelfNode->CreateNewGuid();
		Graph->AddNode(SelfNode, false, false);
		SelfNode->AllocateDefaultPins();

		UK2Node_CallFunction* Call = NewObject<UK2Node_CallFunction>(Graph);
		Call->SetFromFunction(Function);
		Call->CreateNewGuid();
		Graph->AddNode(Call, false, false);
		Call->AllocateDefaultPins();

		UEdGraphPin* const SelfPin = GetDefault<UEdGraphSchema_K2>()->FindSelfPin(*Call, EGPD_Input);
		UEdGraphPin* const SelfOut = SelfNode->FindPin(UEdGraphSchema_K2::PN_Self);
		if (SelfPin != nullptr && SelfOut != nullptr)
		{
			SelfPin->MakeLinkTo(SelfOut);
		}
		return Call;
	}

	bool Build(FAutomationTestBase& Test, FCallerScopeFixture& Out)
	{
		Out.Target = CreateBlueprint(ACortexGraphIssue277Actor::StaticClass(), TEXT("BP_Issue293Target"), Out.TargetPackage);
		Out.Sibling = CreateBlueprint(ACortexGraphIssue277Actor::StaticClass(), TEXT("BP_Issue293Sibling"), Out.SiblingPackage);
		if (!Test.TestTrue(TEXT("fixture Blueprints created"), Out.Target != nullptr && Out.Sibling != nullptr)
			|| !Test.TestTrue(TEXT("the target has a generated class"), Out.Target && Out.Target->GeneratedClass != nullptr))
		{
			return false;
		}
		UClass* const TargetClass = Out.Target->GeneratedClass.Get();
		Out.Subclass = CreateBlueprint(TargetClass, TEXT("BP_Issue293Subclass"), Out.SubclassPackage);
		Out.Owner = CreateBlueprint(AActor::StaticClass(), TEXT("BP_Issue293Owner"), Out.OwnerPackage);
		if (!Test.TestTrue(TEXT("the subclass and owner fixtures are created"), Out.Subclass != nullptr && Out.Owner != nullptr))
		{
			return false;
		}
		// An owner holds the target through a reference typed as its class; the sibling is a child of the declaring
		// class and holds the target the same way, so its call reference is self-context.
		AddObjectVariable(Out.Owner, TEXT("TargetObject"), TargetClass);
		AddObjectVariable(Out.Owner, TEXT("FixtureObject"), ACortexGraphIssue277Actor::StaticClass());
		AddObjectVariable(Out.Sibling, TEXT("TargetObject"), TargetClass);
		Out.TargetGraph = FBlueprintEditorUtils::FindEventGraph(Out.Target);
		Out.SiblingGraph = FBlueprintEditorUtils::FindEventGraph(Out.Sibling);
		Out.SubclassGraph = FBlueprintEditorUtils::FindEventGraph(Out.Subclass);
		Out.OwnerGraph = FBlueprintEditorUtils::FindEventGraph(Out.Owner);
		if (!Test.TestTrue(TEXT("all event graphs exist"),
			Out.TargetGraph && Out.SiblingGraph && Out.SubclassGraph && Out.OwnerGraph))
		{
			return false;
		}

		UFunction* const NativeHook = ACortexGraphIssue277Actor::StaticClass()->FindFunctionByName(TEXT("NativeHook"));
		if (!Test.TestNotNull(TEXT("the fixture function resolves"), NativeHook))
		{
			return false;
		}
		int32 PosY = 0;
		Out.TargetEvent = FKismetEditorUtilities::AddDefaultEventNode(
			Out.Target, Out.TargetGraph, FName(TEXT("NativeHook")), ACortexGraphIssue277Actor::StaticClass(), PosY);

		// A call parent call in the sibling: its reference names the declaring class, its dispatch starts at the
		// sibling's own parent class (the same fixture class), so it can never enter the target's override.
		Out.SiblingParentCall = NewObject<UK2Node_CallParentFunction>(Out.SiblingGraph);
		Out.SiblingParentCall->SetFromFunction(NativeHook);
		Out.SiblingParentCall->CreateNewGuid();
		Out.SiblingGraph->AddNode(Out.SiblingParentCall, false, false);
		Out.SiblingParentCall->AllocateDefaultPins();

		Out.SiblingSelfCall = MakeSelfCall(Out.SiblingGraph, TEXT("NativeHook"));
		Out.SiblingTargetLinkedCall = MakeEditorCall(Out.SiblingGraph, NativeHook, TEXT("TargetObject"));
		Out.SubclassSelfCall = MakeSelfCall(Out.SubclassGraph, TEXT("NativeHook"));
		Out.SubclassSelfNodeCall = MakeSelfNodeCall(Out.SubclassGraph, NativeHook);
		Out.OwnerTargetCall = MakeCallThroughClass(Out.OwnerGraph, TEXT("NativeHook"), TargetClass);
		Out.OwnerEditorCall = MakeEditorCall(Out.OwnerGraph, NativeHook, TEXT("TargetObject"));
		Out.OwnerAncestorLinkedCall = MakeEditorCall(Out.OwnerGraph, NativeHook, TEXT("FixtureObject"));

		return Test.TestTrue(TEXT("the target override event exists and is an override"),
				Out.TargetEvent != nullptr && Out.TargetEvent->bOverrideFunction)
			&& Test.TestTrue(TEXT("fixture precondition: the parent call still carries the declaring class"),
				Out.SiblingParentCall->FunctionReference.GetMemberParentClass() == ACortexGraphIssue277Actor::StaticClass())
			&& Test.TestTrue(TEXT("fixture precondition: the editor-made owner call names the declaring class"),
				Out.OwnerEditorCall->FunctionReference.GetMemberParentClass() == ACortexGraphIssue277Actor::StaticClass())
			&& Test.TestTrue(TEXT("fixture precondition: the editor-made owner call is linked from a target-typed pin"),
				LinkedSelfClass(Out.OwnerEditorCall) == TargetClass)
			&& Test.TestTrue(TEXT("fixture precondition: the sibling-linked call is self-context"),
				Out.SiblingTargetLinkedCall->FunctionReference.IsSelfContext())
			&& Test.TestTrue(TEXT("fixture precondition: the sibling-linked call is linked from a target-typed pin"),
				LinkedSelfClass(Out.SiblingTargetLinkedCall) == TargetClass)
			&& Test.TestTrue(TEXT("fixture precondition: the owner ancestor call is external and declaring-class linked"),
				!Out.OwnerAncestorLinkedCall->FunctionReference.IsSelfContext()
				&& LinkedSelfClass(Out.OwnerAncestorLinkedCall) == ACortexGraphIssue277Actor::StaticClass())
			&& Test.TestTrue(TEXT("fixture precondition: the subclass self-node call is linked from a self pin"),
				[&Out]()
				{
					const UEdGraphPin* const SelfPin = GetDefault<UEdGraphSchema_K2>()->FindSelfPin(*Out.SubclassSelfNodeCall, EGPD_Input);
					return SelfPin != nullptr && SelfPin->LinkedTo.Num() == 1 && SelfPin->LinkedTo[0] != nullptr
						&& SelfPin->LinkedTo[0]->PinType.PinSubCategory == UEdGraphSchema_K2::PSC_Self;
				}());
	}

	void Release(FCallerScopeFixture& Fixture)
	{
		Cleanup(Fixture.TargetPackage, Fixture.Target);
		Cleanup(Fixture.SiblingPackage, Fixture.Sibling);
		Cleanup(Fixture.SubclassPackage, Fixture.Subclass);
		Cleanup(Fixture.OwnerPackage, Fixture.Owner);
	}

	/** A dry-run removal of one event; the override pre-flight is the same for preview and apply. */
	FCortexCommandResult Preview(FCortexCommandRouter& Router, const UBlueprint* Blueprint, const UEdGraph* Graph, const UEdGraphNode* Node)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Params->SetStringField(TEXT("graph_name"), Graph->GetName());
		Params->SetArrayField(TEXT("node_ids"), StringArray({ Node->GetName() }));
		Params->SetBoolField(TEXT("dry_run"), true);
		return Router.Execute(TEXT("graph.remove_nodes"), Params);
	}

	TSharedPtr<FJsonObject> FindEntry(const FCortexCommandResult& Result, const TCHAR* Function)
	{
		const TArray<TSharedPtr<FJsonValue>>* Events = nullptr;
		if (!Result.Data.IsValid() || !Result.Data->TryGetArrayField(TEXT("override_events"), Events) || Events == nullptr)
		{
			return nullptr;
		}
		return FindObjectByField(*Events, TEXT("function"), Function);
	}

	bool HasCaller(const TSharedPtr<FJsonObject>& Entry, const UEdGraphNode* Node)
	{
		const TArray<TSharedPtr<FJsonValue>>* Callers = nullptr;
		return Entry.IsValid() && Entry->TryGetArrayField(TEXT("blueprint_callers"), Callers) && Callers != nullptr
			&& FindObjectByField(*Callers, TEXT("node_guid"), Node->NodeGuid.ToString()).IsValid();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue293OverrideCallerScopeTest,
	"Cortex.Graph.Issue293.RemoveNodes.CallerScope",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue293OverrideCallerScopeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue293Test;

	FCallerScopeFixture Fixture;
	if (!Build(*this, Fixture))
	{
		Release(Fixture);
		return false;
	}
	FCortexCommandRouter Router;
	RegisterIssue277GraphDomain(Router);

	const FCortexCommandResult Result = Preview(Router, Fixture.Target, Fixture.TargetGraph, Fixture.TargetEvent);
	if (TestTrue(FString::Printf(TEXT("the preview succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		const TSharedPtr<FJsonObject> Entry = FindEntry(Result, TEXT("NativeHook"));
		if (TestTrue(TEXT("NativeHook is reported"), Entry.IsValid()))
		{
			TestFalse(TEXT("a sibling's Call Parent is not a caller of the removed override"),
				HasCaller(Entry, Fixture.SiblingParentCall));
			TestFalse(TEXT("a sibling's self-context call is not a caller of the removed override"),
				HasCaller(Entry, Fixture.SiblingSelfCall));
			TestTrue(TEXT("a subclass's self-context call is a caller"),
				HasCaller(Entry, Fixture.SubclassSelfCall));
			TestTrue(TEXT("a subclass's call linked from a Self node is a caller"),
				HasCaller(Entry, Fixture.SubclassSelfNodeCall));
			TestTrue(TEXT("an owner's call through the removed Blueprint's class is a caller"),
				HasCaller(Entry, Fixture.OwnerTargetCall));
			TestTrue(TEXT("an editor-made owner call through a target-typed variable is a caller"),
				HasCaller(Entry, Fixture.OwnerEditorCall));
			TestTrue(TEXT("a self-context call in a child of the declaring class linked to the target is a caller"),
				HasCaller(Entry, Fixture.SiblingTargetLinkedCall));
			TestFalse(TEXT("a linked call through a declaring-class-typed variable is not a caller"),
				HasCaller(Entry, Fixture.OwnerAncestorLinkedCall));
		}
	}

	Release(Fixture);
	return true;
}

/**
 * Every Widget Blueprint asset references the declaring /Script engine package, so walking the class chain for
 * referencers reports the whole unloaded widget corpus for an engine event. Only referencers of the removed
 * Blueprint's own package can contain a call dispatched to its class.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue293OverrideEngineReferencersTest,
	"Cortex.Graph.Issue293.RemoveNodes.EngineEventReferencers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue293OverrideEngineReferencersTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue277Test;
	using namespace CortexGraphIssue293Test;

	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CreateBlueprint(AActor::StaticClass(), TEXT("BP_Issue293EngineEvent"), Package);
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint)) { return false; }
	UEdGraph* EventGraph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
	int32 PosY = 0;
	UK2Node_Event* BeginPlay = EventGraph != nullptr
		? FKismetEditorUtilities::AddDefaultEventNode(Blueprint, EventGraph, FName(TEXT("ReceiveBeginPlay")), AActor::StaticClass(), PosY)
		: nullptr;
	if (!TestTrue(TEXT("the ReceiveBeginPlay override exists"), BeginPlay != nullptr && BeginPlay->bOverrideFunction))
	{
		Cleanup(Package, Blueprint);
		return false;
	}

	FCortexCommandRouter Router;
	RegisterIssue277GraphDomain(Router);
	const FCortexCommandResult Result = Preview(Router, Blueprint, EventGraph, BeginPlay);
	if (TestTrue(FString::Printf(TEXT("the preview succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		const TSharedPtr<FJsonObject> Entry = FindEntry(Result, TEXT("ReceiveBeginPlay"));
		if (TestTrue(TEXT("ReceiveBeginPlay is reported"), Entry.IsValid()))
		{
			TestTrue(TEXT("a native engine declaration is still reported"), Entry->GetBoolField(TEXT("native_declaration")));
			TestEqual(TEXT("declared_in is AActor"), Entry->GetStringField(TEXT("declared_in")), AActor::StaticClass()->GetPathName());
			TestEqual(TEXT("an unsaved Blueprint has no unloaded referencers"),
				static_cast<int32>(Entry->GetNumberField(TEXT("unloaded_referencer_count"))), 0);

			// The old chain walk also listed every unloaded referencer of /Script/Engine; this package has none.
			IAssetRegistry* const AssetRegistry = IAssetRegistry::Get();
			const bool bRegistryReady = AssetRegistry != nullptr && !AssetRegistry->IsLoadingAssets();
			TestEqual(TEXT("completeness is claimed when the Blueprint's package has no unloaded referencers"),
				Entry->GetBoolField(TEXT("blueprint_callers_complete")), bRegistryReady);

			const TArray<TSharedPtr<FJsonValue>>* Listed = nullptr;
			if (TestTrue(TEXT("unloaded_referencers is published"),
				Entry->TryGetArrayField(TEXT("unloaded_referencers"), Listed) && Listed != nullptr))
			{
				TestEqual(TEXT("the list is empty"), Listed->Num(), 0);
			}
		}
	}

	Cleanup(Package, Blueprint);
	return true;
}

/** Saves one test asset and returns its filename; fails the test when the save does not happen. */
bool SaveTestAsset(FAutomationTestBase& Test, UPackage* Package, UObject* Asset, const TCHAR* Label, FString& OutFilename)
{
	OutFilename = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	return Test.TestTrue(Label, UPackage::SavePackage(Package, Asset, *OutFilename, SaveArgs));
}

/**
 * A grandchild package imports only its direct parent's package, not the target package. A self call in the
 * grandchild dispatches through a subclass of the target, so completeness must account for derived Blueprint
 * packages and their referencers, not only the target package's direct referencers.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue293OverrideDerivedPackageTest,
	"Cortex.Graph.Issue293.RemoveNodes.DerivedPackageCompleteness",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue293OverrideDerivedPackageTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue277Test;
	using namespace CortexGraphIssue293Test;

	IAssetRegistry* const AssetRegistry = IAssetRegistry::Get();
	if (!TestNotNull(TEXT("the asset registry is available"), AssetRegistry)) { return false; }

	UPackage* TargetPackage = nullptr;
	UPackage* ChildPackage = nullptr;
	UPackage* GrandchildPackage = nullptr;
	UBlueprint* Target = nullptr;
	UBlueprint* Child = nullptr;
	UBlueprint* Grandchild = nullptr;
	FString OwnedTargetName;
	FString OwnedChildName;
	FString OwnedGrandchildName;

	auto CleanupAll = [&]()
	{
		if (Target != nullptr) { Cleanup(TargetPackage, Target); }
		if (Child != nullptr) { Cleanup(ChildPackage, Child); }
		if (Grandchild != nullptr)
		{
			Grandchild->ClearFlags(RF_Standalone | RF_Public);
			CortexTest::Retire(Grandchild);
			Grandchild = nullptr;
		}
		if (GrandchildPackage != nullptr)
		{
			GrandchildPackage->RemoveFromRoot();
			GrandchildPackage->ClearFlags(RF_Standalone);
			CortexTest::Retire(GrandchildPackage);
		}
		DeleteCortexGraphTestPackageFile(nullptr, OwnedTargetName);
		DeleteCortexGraphTestPackageFile(nullptr, OwnedChildName);
		DeleteCortexGraphTestPackageFile(nullptr, OwnedGrandchildName);
	};

	TargetPackage = CreateCortexGraphTestPackage(TEXT("BP_Issue293DerivedTarget"), OwnedTargetName);
	Target = FKismetEditorUtilities::CreateBlueprint(
		ACortexGraphIssue277Actor::StaticClass(), TargetPackage, FName(TEXT("BP_Issue293DerivedTarget")), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!TestNotNull(TEXT("target Blueprint created"), Target)) { CleanupAll(); return false; }
	UEdGraph* EventGraph = FBlueprintEditorUtils::FindEventGraph(Target);
	int32 PosY = 0;
	UK2Node_Event* Event = EventGraph != nullptr
		? FKismetEditorUtilities::AddDefaultEventNode(Target, EventGraph, FName(TEXT("NativeHook")), ACortexGraphIssue277Actor::StaticClass(), PosY)
		: nullptr;
	if (!TestNotNull(TEXT("the target override exists"), Event)) { CleanupAll(); return false; }
	FString TargetFilename;
	if (!SaveTestAsset(*this, TargetPackage, Target, TEXT("target saved"), TargetFilename)) { CleanupAll(); return false; }

	ChildPackage = CreateCortexGraphTestPackage(TEXT("BP_Issue293DerivedChild"), OwnedChildName);
	Child = FKismetEditorUtilities::CreateBlueprint(
		Target->GeneratedClass.Get(), ChildPackage, FName(TEXT("BP_Issue293DerivedChild")), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!TestNotNull(TEXT("child Blueprint created"), Child)) { CleanupAll(); return false; }
	FString ChildFilename;
	if (!SaveTestAsset(*this, ChildPackage, Child, TEXT("child saved"), ChildFilename)) { CleanupAll(); return false; }

	GrandchildPackage = CreateCortexGraphTestPackage(TEXT("BP_Issue293DerivedGrandchild"), OwnedGrandchildName);
	Grandchild = FKismetEditorUtilities::CreateBlueprint(
		Child->GeneratedClass.Get(), GrandchildPackage, FName(TEXT("BP_Issue293DerivedGrandchild")), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!TestNotNull(TEXT("grandchild Blueprint created"), Grandchild)) { CleanupAll(); return false; }
	UEdGraph* GrandchildGraph = FBlueprintEditorUtils::FindEventGraph(Grandchild);
	UK2Node_CallFunction* const GrandchildSelfCall = GrandchildGraph != nullptr
		? MakeSelfCall(GrandchildGraph, TEXT("NativeHook"))
		: nullptr;
	if (!TestNotNull(TEXT("the grandchild self call exists"), GrandchildSelfCall)) { CleanupAll(); return false; }
	FString GrandchildFilename;
	if (!SaveTestAsset(*this, GrandchildPackage, Grandchild, TEXT("grandchild saved"), GrandchildFilename)) { CleanupAll(); return false; }

	AssetRegistry->ScanFilesSynchronous(TArray<FString>{ TargetFilename, ChildFilename, GrandchildFilename }, true);

	const FTopLevelAssetPath TargetClassPath = Target->GeneratedClass->GetClassPathName();
	const FTopLevelAssetPath GrandchildClassPath = Grandchild->GeneratedClass->GetClassPathName();
	const FString GrandchildPackageName = GrandchildPackage->GetName();

	TSet<FTopLevelAssetPath> DerivedClassPaths;
	AssetRegistry->GetDerivedClassNames(TArray<FTopLevelAssetPath>{ TargetClassPath }, TSet<FTopLevelAssetPath>(), DerivedClassPaths);
	TestTrue(TEXT("the child is a registered derived class"), DerivedClassPaths.Contains(Child->GeneratedClass->GetClassPathName()));
	TestTrue(TEXT("the grandchild is a registered derived class"), DerivedClassPaths.Contains(GrandchildClassPath));

	TArray<FName> TargetReferencers;
	AssetRegistry->GetReferencers(TargetPackage->GetFName(), TargetReferencers, UE::AssetRegistry::EDependencyCategory::Package);
	TestTrue(TEXT("the direct child package references the target package"),
		TargetReferencers.Contains(FName(*ChildPackage->GetName())));
	TestFalse(TEXT("the grandchild package is not a direct referencer of the target package"),
		TargetReferencers.Contains(FName(*GrandchildPackageName)));

	// Keep the grandchild package resident while its Blueprint object is unloaded.
	GrandchildPackage->AddToRoot();
	if (GEditor && GEditor->Trans)
	{
		GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphIssue293DerivedPackage")));
	}
	Grandchild->ClearFlags(RF_Standalone | RF_Public);
	CortexTest::Retire(Grandchild);
	Grandchild = nullptr;
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);

	FCortexCommandRouter Router;
	RegisterIssue277GraphDomain(Router);
	const FCortexCommandResult Result = Preview(Router, Target, EventGraph, Event);
	if (TestTrue(FString::Printf(TEXT("the preview succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		const TSharedPtr<FJsonObject> Entry = FindEntry(Result, TEXT("NativeHook"));
		if (TestTrue(TEXT("NativeHook is reported"), Entry.IsValid()))
		{
			TestFalse(TEXT("an unloaded derived Blueprint prevents a completeness claim"),
				Entry->GetBoolField(TEXT("blueprint_callers_complete")));
			const TArray<TSharedPtr<FJsonValue>>* Listed = nullptr;
			bool bListed = false;
			if (Entry->TryGetArrayField(TEXT("unloaded_referencers"), Listed) && Listed != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Value : *Listed)
				{
					bListed |= Value.IsValid() && Value->AsString() == GrandchildPackageName;
				}
			}
			TestTrue(TEXT("the unloaded grandchild package is listed"), bListed);
		}
	}

	CleanupAll();
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
