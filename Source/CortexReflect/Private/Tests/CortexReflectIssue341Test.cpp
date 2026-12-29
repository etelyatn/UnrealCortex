#include "Misc/AutomationTest.h"

#include "CortexReflectCommandHandler.h"
#include "CortexReflectIssue341TestTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "CortexTestRetire.h"

/**
 * Issue 341 item 3: `SKEL_` and `REINST_` classes are editor internals (the skeleton half of every Blueprint and a
 * reinstancing stub). A Blueprint child is reported once, counted once, and the derived-class counts of
 * class_hierarchy and search agree.
 */
namespace CortexReflectIssue341Test
{
	struct FFixture
	{
		UPackage* Package = nullptr;
		UBlueprint* Child = nullptr;
	};

	bool Build(FAutomationTestBase& Test, FFixture& Out)
	{
		Out.Package = CreatePackage(TEXT("/Game/Temp/CortexReflectIssue341"));
		Out.Package->SetPackageFlags(PKG_PlayInEditor);
		Out.Child = FKismetEditorUtilities::CreateBlueprint(
			UCortexReflectIssue341Root::StaticClass(), Out.Package, TEXT("BP_Issue341Child"), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		if (!Test.TestNotNull(TEXT("the Blueprint child was created"), Out.Child))
		{
			return false;
		}
		// A compiled Blueprint keeps both its generated class and its SKEL_ skeleton class as derived classes, which is
		// the state the live editor reported the duplicate child and count from.
		FKismetEditorUtilities::CompileBlueprint(Out.Child);
		// The skeleton class is the second, editor-internal derived class the hierarchy used to report.
		return Test.TestNotNull(TEXT("the fixture has a skeleton class"), Out.Child->SkeletonGeneratedClass.Get());
	}

	void Release(FFixture& Fixture)
	{
		if (GEditor != nullptr && GEditor->Trans != nullptr)
		{
			GEditor->Trans->Reset(FText::FromString(TEXT("Retire issue 341 reflect fixture")));
		}
		if (Fixture.Child)
		{
			Fixture.Child->ClearFlags(RF_Standalone | RF_Public);
			CortexTest::Retire(Fixture.Child);
		}
		if (Fixture.Package)
		{
			Fixture.Package->ClearFlags(RF_Standalone);
			CortexTest::Retire(Fixture.Package);
		}
	}

	bool IsEditorInternalName(const FString& Name)
	{
		return Name.StartsWith(TEXT("SKEL_")) || Name.StartsWith(TEXT("REINST_"));
	}

	/** The result object whose `name` equals Name, or null. */
	TSharedPtr<FJsonObject> FindResultByName(const TSharedPtr<FJsonObject>& Data, const FString& Name)
	{
		const TArray<TSharedPtr<FJsonValue>>* Results = nullptr;
		if (!Data.IsValid() || !Data->TryGetArrayField(TEXT("results"), Results) || Results == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Results)
		{
			const TSharedPtr<FJsonObject>* Object = nullptr;
			FString ResultName;
			if (Value.IsValid() && Value->TryGetObject(Object) && Object != nullptr
				&& (*Object)->TryGetStringField(TEXT("name"), ResultName) && ResultName == Name)
			{
				return *Object;
			}
		}
		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue341HierarchyExcludesEditorInternalsTest,
	"Cortex.Reflect.Issue341.Hierarchy.ExcludesEditorInternals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectIssue341HierarchyExcludesEditorInternalsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexReflectIssue341Test;

	FFixture Fixture;
	if (!Build(*this, Fixture))
	{
		Release(Fixture);
		return false;
	}

	FCortexReflectCommandHandler Handler;

	// Fixture precondition: the editor really does expose the skeleton class next to the generated class as a direct
	// derived class of the root; that pair is the duplicate the report saw.
	{
		TArray<UClass*> DirectChildren;
		GetDerivedClasses(UCortexReflectIssue341Root::StaticClass(), DirectChildren, false);
		TArray<FString> Names;
		bool bHasSkeleton = false;
		for (UClass* Child : DirectChildren)
		{
			if (Child != nullptr)
			{
				const FString ChildName = Child->GetName();
				Names.Add(ChildName);
				bHasSkeleton |= ChildName.StartsWith(TEXT("SKEL_"));
			}
		}
		Names.Sort();
		TestTrue(FString::Printf(TEXT("the fixture derives a SKEL_ class from the root (actual: %s)"),
			*FString::Join(Names, TEXT(", "))), bHasSkeleton);
	}

	TSharedPtr<FJsonObject> HierarchyParams = MakeShared<FJsonObject>();
	HierarchyParams->SetStringField(TEXT("root"), TEXT("UCortexReflectIssue341Root"));
	HierarchyParams->SetNumberField(TEXT("depth"), 1);
	HierarchyParams->SetBoolField(TEXT("include_blueprint"), true);
	HierarchyParams->SetBoolField(TEXT("include_engine"), false);

	const FCortexCommandResult Hierarchy = Handler.Execute(TEXT("class_hierarchy"), HierarchyParams);
	if (TestTrue(FString::Printf(TEXT("class_hierarchy succeeds: %s"), *Hierarchy.ErrorMessage), Hierarchy.bSuccess))
	{
		const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
		if (TestTrue(TEXT("the tree has children"),
			Hierarchy.Data->TryGetArrayField(TEXT("children"), Children) && Children != nullptr))
		{
			TestEqual(TEXT("the single Blueprint child is listed exactly once"), Children->Num(), 1);
			if (Children->Num() > 0)
			{
				const TSharedPtr<FJsonObject> Child = (*Children)[0]->AsObject();
				if (TestTrue(TEXT("the child is an object"), Child.IsValid()))
				{
					const FString ChildName = Child->GetStringField(TEXT("name"));
					TestFalse(TEXT("the skeleton class is not listed"), IsEditorInternalName(ChildName));
					TestFalse(TEXT("a reinstancing stub is not listed"), ChildName.StartsWith(TEXT("REINST_")));
				}
			}
		}
		TestEqual(TEXT("blueprint_count counts the Blueprint once"),
			static_cast<int32>(Hierarchy.Data->GetNumberField(TEXT("blueprint_count"))), 1);
		TestEqual(TEXT("total_classes counts the root and the Blueprint once"),
			static_cast<int32>(Hierarchy.Data->GetNumberField(TEXT("total_classes"))), 2);
	}

	TSharedPtr<FJsonObject> SearchParams = MakeShared<FJsonObject>();
	SearchParams->SetStringField(TEXT("pattern"), TEXT("CortexReflectIssue341Root"));
	// The fixture class lives in this plugin module, which the search's project filter cannot resolve under the
	// automation process; the pattern is unique, so including engine classes cannot change the answer.
	SearchParams->SetBoolField(TEXT("include_engine"), true);
	const FCortexCommandResult Search = Handler.Execute(TEXT("search"), SearchParams);
	if (TestTrue(FString::Printf(TEXT("search succeeds: %s"), *Search.ErrorMessage), Search.bSuccess))
	{
		TArray<FString> ReturnedNames;
		const TArray<TSharedPtr<FJsonValue>>* Returned = nullptr;
		if (Search.Data.IsValid() && Search.Data->TryGetArrayField(TEXT("results"), Returned) && Returned != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Returned)
			{
				const TSharedPtr<FJsonObject>* Object = nullptr;
				FString ReturnedName;
				if (Value.IsValid() && Value->TryGetObject(Object) && Object != nullptr
					&& (*Object)->TryGetStringField(TEXT("name"), ReturnedName))
				{
					ReturnedNames.Add(ReturnedName);
				}
			}
		}
		// The displayed name keeps the C++ prefix (GetPrefixCPP + class name).
		const TSharedPtr<FJsonObject> Root = FindResultByName(Search.Data, TEXT("UCortexReflectIssue341Root"));
		if (TestTrue(FString::Printf(TEXT("the root class is found (returned %d: %s)"),
			ReturnedNames.Num(), *FString::Join(ReturnedNames, TEXT(", "))), Root.IsValid()))
		{
			TestEqual(TEXT("blueprint_children_count counts the Blueprint once"),
				static_cast<int32>(Root->GetNumberField(TEXT("blueprint_children_count"))), 1);
		}
	}

	// class_detail reports the same derived-class count and must not count the editor internals either.
	TSharedPtr<FJsonObject> DetailParams = MakeShared<FJsonObject>();
	DetailParams->SetStringField(TEXT("class_name"), TEXT("UCortexReflectIssue341Root"));
	const FCortexCommandResult Detail = Handler.Execute(TEXT("class_detail"), DetailParams);
	if (TestTrue(FString::Printf(TEXT("class_detail succeeds: %s"), *Detail.ErrorMessage), Detail.bSuccess))
	{
		TestEqual(TEXT("class_detail blueprint_children_count counts the Blueprint once"),
			static_cast<int32>(Detail.Data->GetNumberField(TEXT("blueprint_children_count"))), 1);
	}

	Release(Fixture);
	return true;
}
