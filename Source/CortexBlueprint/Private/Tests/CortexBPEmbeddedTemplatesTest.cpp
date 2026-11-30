#include "Misc/AutomationTest.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "CortexAdoptTestHelpers.h"
#include "CortexBPCommandHandler.h"
#include "CortexBPEmbeddedTestTypes.h"
#include "CortexBPReparentTestSupport.h"
#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraphSchema_K2.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Operations/CortexBPEmbeddedReloadObserver.h"
#include "Operations/CortexBPReparentOps.h"
#include "PackageTools.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"

namespace
{
	/** An inner Widget Blueprint embedded twice in an outer one. */
	struct FEmbeddedFixture
	{
		UBlueprint* Inner = nullptr;
		UBlueprint* Outer = nullptr;
		UWidgetTree* OuterTree = nullptr;

		bool IsValid() const { return Inner != nullptr && Outer != nullptr && OuterTree != nullptr; }

		UUserWidget* Instance(const TCHAR* Name) const
		{
			return Cast<UUserWidget>(OuterTree->FindWidget(FName(Name)));
		}
	};

	UBlueprint* MakeWidgetBlueprint(const TCHAR* Name, UClass* Parent)
	{
		UClass* WidgetBlueprintClass = FindObject<UClass>(nullptr, TEXT("/Script/UMGEditor.WidgetBlueprint"));
		return WidgetBlueprintClass != nullptr ? CortexAdoptTest::MakeBlueprint(Name, Parent, nullptr, WidgetBlueprintClass) : nullptr;
	}

	UWidgetTree* WidgetTreeOf(UBlueprint* WidgetBlueprint)
	{
		const FObjectProperty* Property = CastField<FObjectProperty>(WidgetBlueprint->GetClass()->FindPropertyByName(TEXT("WidgetTree")));
		return Property != nullptr ? Cast<UWidgetTree>(Property->GetObjectPropertyValue_InContainer(WidgetBlueprint)) : nullptr;
	}

	/** Inner (parent InnerParent) embedded as EmbA and EmbB in Outer, both compiled. */
	FEmbeddedFixture MakeFixture(UClass* InnerParent)
	{
		FEmbeddedFixture Fixture;
		Fixture.Inner = MakeWidgetBlueprint(TEXT("WBP_EmbInner"), InnerParent);
		Fixture.Outer = MakeWidgetBlueprint(TEXT("WBP_EmbOuter"), UUserWidget::StaticClass());
		Fixture.OuterTree = Fixture.Outer != nullptr ? WidgetTreeOf(Fixture.Outer) : nullptr;
		if (!Fixture.IsValid() || Fixture.Inner->GeneratedClass == nullptr)
		{
			return FEmbeddedFixture();
		}
		UCanvasPanel* Root = Fixture.OuterTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("RootCanvas"));
		Fixture.OuterTree->RootWidget = Root;
		UClass* InnerClass = Fixture.Inner->GeneratedClass;
		for (const TCHAR* Name : {TEXT("EmbA"), TEXT("EmbB")})
		{
			Root->AddChild(Fixture.OuterTree->ConstructWidget<UUserWidget>(InnerClass, FName(Name)));
		}
		FKismetEditorUtilities::CompileBlueprint(Fixture.Outer);
		return Fixture;
	}

	void DiscardFixture(const FEmbeddedFixture& Fixture)
	{
		CortexAdoptTest::Discard(Fixture.Outer);
		CortexAdoptTest::Discard(Fixture.Inner);
	}

	FString StringValue(const UObject* Object, const TCHAR* Property)
	{
		const FStrProperty* StrProperty = CastField<FStrProperty>(Object->GetClass()->FindPropertyByName(Property));
		return StrProperty != nullptr ? StrProperty->GetPropertyValue_InContainer(Object) : FString(TEXT("<missing>"));
	}

	int32 IntValue(const UObject* Object, const TCHAR* Property)
	{
		const FIntProperty* IntProperty = CastField<FIntProperty>(Object->GetClass()->FindPropertyByName(Property));
		return IntProperty != nullptr ? IntProperty->GetPropertyValue_InContainer(Object) : INDEX_NONE;
	}

	void SetInt(UObject* Object, const TCHAR* Property, int32 Value)
	{
		if (const FIntProperty* IntProperty = CastField<FIntProperty>(Object->GetClass()->FindPropertyByName(Property)))
		{
			IntProperty->SetPropertyValue_InContainer(Object, Value);
		}
	}

	TSharedPtr<FJsonObject> FindByField(const TSharedPtr<FJsonObject>& Data, const TCHAR* Array, const TCHAR* Field, const FString& Value)
	{
		const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
		if (Data.IsValid() && Data->TryGetArrayField(Array, Items) && Items != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Item : *Items)
			{
				const TSharedPtr<FJsonObject>* Object = nullptr;
				FString Found;
				if (Item->TryGetObject(Object) && Object != nullptr && (*Object)->TryGetStringField(Field, Found) && Found == Value)
				{
					return *Object;
				}
			}
		}
		return nullptr;
	}

	TArray<FString> PropertyNames(const TSharedPtr<FJsonObject>& Entry)
	{
		TArray<FString> Names;
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (Entry.IsValid() && Entry->TryGetArrayField(TEXT("properties"), Values) && Values != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				Names.Add(Value->AsString());
			}
		}
		return Names;
	}

	bool ReadBool(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		bool bValue = false;
		return Object.IsValid() && Object->TryGetBoolField(Field, bValue) && bValue;
	}

	/** Label and Gain change; OldOnly changes from its zero default (a default that moves away from zero must be seen too). */
	FCortexCommandResult SetDefaults(const UBlueprint* Inner, bool bResync, bool bCompile)
	{
		TSharedPtr<FJsonObject> Properties = MakeShared<FJsonObject>();
		Properties->SetStringField(TEXT("Label"), TEXT("new"));
		Properties->SetNumberField(TEXT("Gain"), 5);
		Properties->SetNumberField(TEXT("OldOnly"), 4);
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Inner->GetPathName());
		Params->SetObjectField(TEXT("properties"), Properties);
		Params->SetBoolField(TEXT("compile"), bCompile);
		Params->SetBoolField(TEXT("save"), false);
		if (bResync)
		{
			Params->SetBoolField(TEXT("resync_embedded"), true);
		}
		FCortexBPCommandHandler Handler;
		return Handler.Execute(TEXT("set_class_defaults"), Params);
	}

	void SetString(UObject* Object, const TCHAR* Property, const FString& Value)
	{
		if (const FStrProperty* StrProperty = CastField<FStrProperty>(Object->GetClass()->FindPropertyByName(Property)))
		{
			StrProperty->SetPropertyValue_InContainer(Object, Value);
		}
	}

	FString ReadString(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		FString Value;
		return Object.IsValid() && Object->TryGetStringField(Field, Value) ? Value : FString();
	}

	/** Inner has the instance-editable variable Score (default 1); outer embeds it twice. */
	FEmbeddedFixture MakeRenameFixture()
	{
		FEmbeddedFixture Fixture;
		Fixture.Inner = MakeWidgetBlueprint(TEXT("WBP_RenameInner285"), UUserWidget::StaticClass());
		if (Fixture.Inner == nullptr)
		{
			return FEmbeddedFixture();
		}
		CortexReparentTest::AddVariable(
			Fixture.Inner, TEXT("Score"), CortexReparentTest::MakePin(UEdGraphSchema_K2::PC_Int), TEXT("1"));
		FKismetEditorUtilities::CompileBlueprint(Fixture.Inner);
		Fixture.Outer = MakeWidgetBlueprint(TEXT("WBP_RenameOuter285"), UUserWidget::StaticClass());
		Fixture.OuterTree = Fixture.Outer != nullptr ? WidgetTreeOf(Fixture.Outer) : nullptr;
		if (!Fixture.IsValid() || Fixture.Inner->GeneratedClass == nullptr)
		{
			return FEmbeddedFixture();
		}
		UCanvasPanel* Root = Fixture.OuterTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("RootCanvas"));
		Fixture.OuterTree->RootWidget = Root;
		UClass* InnerClass = Fixture.Inner->GeneratedClass;
		for (const TCHAR* Name : {TEXT("EmbA"), TEXT("EmbB")})
		{
			Root->AddChild(Fixture.OuterTree->ConstructWidget<UUserWidget>(InnerClass, FName(Name)));
		}
		FKismetEditorUtilities::CompileBlueprint(Fixture.Outer);
		return Fixture;
	}

	/** Simulates a lost embedded child: the panel slot stays, its Content is null. */
	bool NullTemplateSlot(UUserWidget* Instance)
	{
		if (Instance == nullptr || Instance->Slot == nullptr)
		{
			return false;
		}
		FObjectProperty* Content = FindFProperty<FObjectProperty>(Instance->Slot->GetClass(), TEXT("Content"));
		if (Content == nullptr)
		{
			return false;
		}
		Content->SetObjectPropertyValue_InContainer(Instance->Slot, nullptr);
		return true;
	}

	bool SaveBlueprintPackage(UBlueprint* Blueprint, FString& OutFilename)
	{
		if (Blueprint == nullptr || Blueprint->GetPackage() == nullptr)
		{
			return false;
		}
		OutFilename = FPackageName::LongPackageNameToFilename(
			Blueprint->GetPackage()->GetName(), FPackageName::GetAssetPackageExtension());
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutFilename), true);
		FSavePackageArgs Args;
		Args.TopLevelFlags = RF_Public | RF_Standalone;
		Args.SaveFlags = SAVE_NoError;
		return UPackage::SavePackage(Blueprint->GetPackage(), Blueprint, *OutFilename, Args);
	}

	/** Test-only cleanup: a still-loaded package can keep the file handle open; never turn that into a suite warning. */
	void DeleteTestFileQuiet(const FString& Filename)
	{
		if (!Filename.IsEmpty())
		{
			IFileManager::Get().Delete(*Filename, /*bRequireExists=*/false, /*bEvenReadOnly=*/true, /*bQuiet=*/true);
		}
	}

	/** Releases the package file handle before a quiet delete so a task-owned fixture does not linger under Content/Temp. */
	void ResetAndDeleteTestPackage(const FString& PackageName, const FString& Filename)
	{
		if (!PackageName.IsEmpty())
		{
			if (UPackage* Package = FindPackage(nullptr, *PackageName))
			{
				ResetLoaders(Package);
			}
		}
		DeleteTestFileQuiet(Filename);
	}

	struct FPostRunHookScope
	{
		explicit FPostRunHookScope(TFunction<void(UBlueprint*)> Hook)
		{
			FCortexBPReparentOps::SetPostRunHookForTest(MoveTemp(Hook));
		}
		~FPostRunHookScope()
		{
			FCortexBPReparentOps::ClearPostRunHookForTest();
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPEmbeddedSetClassDefaultsReportsTest,
	"Cortex.Blueprint.EmbeddedTemplates.SetClassDefaultsReports",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPEmbeddedSetClassDefaultsReportsTest::RunTest(const FString& Parameters)
{
	const FEmbeddedFixture Fixture = MakeFixture(UCortexBPEmbeddedWidgetBase::StaticClass());
	if (!TestTrue(TEXT("Two-Widget-Blueprint fixture"), Fixture.IsValid()))
	{
		DiscardFixture(Fixture);
		return false;
	}
	UUserWidget* A = Fixture.Instance(TEXT("EmbA"));
	UUserWidget* B = Fixture.Instance(TEXT("EmbB"));
	if (!TestNotNull(TEXT("EmbA"), A) || !TestNotNull(TEXT("EmbB"), B))
	{
		DiscardFixture(Fixture);
		return false;
	}
	TestEqual(TEXT("The template starts with the native default"), StringValue(A, TEXT("Label")), FString(TEXT("native")));
	SetInt(B, TEXT("Gain"), 99); // an intentional override on one template

	const FCortexCommandResult Result = SetDefaults(Fixture.Inner, /*bResync=*/false, /*bCompile=*/false);
	if (TestTrue(TEXT("set_class_defaults succeeds"), Result.bSuccess) && Result.Data.IsValid())
	{
		const TSharedPtr<FJsonObject> EntryA = FindByField(Result.Data, TEXT("embedded_instances"), TEXT("widget_name"), TEXT("EmbA"));
		const TSharedPtr<FJsonObject> EntryB = FindByField(Result.Data, TEXT("embedded_instances"), TEXT("widget_name"), TEXT("EmbB"));
		if (TestNotNull(TEXT("EmbA is reported"), EntryA.Get()))
		{
			TestEqual(TEXT("asset_path"), EntryA->GetStringField(TEXT("asset_path")), Fixture.Outer->GetPathName());
			TestTrue(TEXT("Every default is stale on EmbA: defaults-only Label, instance-editable Gain, and OldOnly that moved away from zero"),
				PropertyNames(EntryA) == TArray<FString>({TEXT("Gain"), TEXT("Label"), TEXT("OldOnly")}));
			TestFalse(TEXT("Not resynced without the opt-in"), ReadBool(EntryA, TEXT("resynced")));
		}
		if (TestNotNull(TEXT("EmbB is reported"), EntryB.Get()))
		{
			TestTrue(TEXT("Label and OldOnly are stale on EmbB; its Gain override is not"), PropertyNames(EntryB) == TArray<FString>({TEXT("Label"), TEXT("OldOnly")}));
		}
	}
	TestEqual(TEXT("Without the opt-in the template keeps the old default"), StringValue(A, TEXT("Label")), FString(TEXT("native")));
	TestEqual(TEXT("Gain untouched"), IntValue(A, TEXT("Gain")), 1);
	TestEqual(TEXT("Override untouched"), IntValue(B, TEXT("Gain")), 99);

	// A Blueprint that is not a Widget Blueprint reports nothing.
	UBlueprint* Actor = CortexAdoptTest::MakeBlueprint(TEXT("EmbeddedPlainActor"), AActor::StaticClass());
	if (TestNotNull(TEXT("Actor Blueprint"), Actor))
	{
		TSharedPtr<FJsonObject> Properties = MakeShared<FJsonObject>();
		Properties->SetNumberField(TEXT("InitialLifeSpan"), 3);
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Actor->GetPathName());
		Params->SetObjectField(TEXT("properties"), Properties);
		Params->SetBoolField(TEXT("compile"), false);
		Params->SetBoolField(TEXT("save"), false);
		FCortexBPCommandHandler Handler;
		const FCortexCommandResult ActorResult = Handler.Execute(TEXT("set_class_defaults"), Params);
		if (TestTrue(TEXT("Actor set_class_defaults succeeds"), ActorResult.bSuccess) && ActorResult.Data.IsValid())
		{
			TestFalse(TEXT("No embedded_instances for a non-widget Blueprint"), ActorResult.Data->HasField(TEXT("embedded_instances")));
		}
		CortexAdoptTest::Discard(Actor);
	}

	DiscardFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPEmbeddedSetClassDefaultsResyncTest,
	"Cortex.Blueprint.EmbeddedTemplates.SetClassDefaultsResync",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPEmbeddedSetClassDefaultsResyncTest::RunTest(const FString& Parameters)
{
	const FEmbeddedFixture Fixture = MakeFixture(UCortexBPEmbeddedWidgetBase::StaticClass());
	if (!TestTrue(TEXT("Two-Widget-Blueprint fixture"), Fixture.IsValid()))
	{
		DiscardFixture(Fixture);
		return false;
	}
	UUserWidget* A = Fixture.Instance(TEXT("EmbA"));
	UUserWidget* B = Fixture.Instance(TEXT("EmbB"));
	if (!TestNotNull(TEXT("EmbA"), A) || !TestNotNull(TEXT("EmbB"), B))
	{
		DiscardFixture(Fixture);
		return false;
	}
	SetInt(B, TEXT("Gain"), 99);
	Fixture.Outer->GetOutermost()->ClearDirtyFlag();

	const FCortexCommandResult Result = SetDefaults(Fixture.Inner, /*bResync=*/true, /*bCompile=*/false);
	if (TestTrue(TEXT("set_class_defaults succeeds"), Result.bSuccess) && Result.Data.IsValid())
	{
		const TSharedPtr<FJsonObject> EntryA = FindByField(Result.Data, TEXT("embedded_instances"), TEXT("widget_name"), TEXT("EmbA"));
		const TSharedPtr<FJsonObject> EntryB = FindByField(Result.Data, TEXT("embedded_instances"), TEXT("widget_name"), TEXT("EmbB"));
		TestTrue(TEXT("EmbA resynced"), ReadBool(EntryA, TEXT("resynced")));
		TestTrue(TEXT("EmbB resynced"), ReadBool(EntryB, TEXT("resynced")));
	}

	// The engine details-panel rule: a value equal to the old default follows the new default, an override never does.
	TestEqual(TEXT("EmbA Label follows the new default"), StringValue(A, TEXT("Label")), FString(TEXT("new")));
	TestEqual(TEXT("EmbA Gain follows the new default"), IntValue(A, TEXT("Gain")), 5);
	TestEqual(TEXT("EmbB Label follows the new default"), StringValue(B, TEXT("Label")), FString(TEXT("new")));
	TestEqual(TEXT("EmbB's intentional Gain override survives"), IntValue(B, TEXT("Gain")), 99);
	TestEqual(TEXT("EmbA OldOnly follows the new default (moved away from zero)"), IntValue(A, TEXT("OldOnly")), 4);
	TestTrue(TEXT("The outer Widget Blueprint is marked modified"), Fixture.Outer->GetOutermost()->IsDirty());

	// A second call finds nothing left to resync.
	const FCortexCommandResult Again = SetDefaults(Fixture.Inner, /*bResync=*/true, /*bCompile=*/false);
	if (TestTrue(TEXT("Second set_class_defaults succeeds"), Again.bSuccess) && Again.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
		TestTrue(TEXT("embedded_instances is reported"), Again.Data->TryGetArrayField(TEXT("embedded_instances"), Items) && Items != nullptr);
		TestEqual(TEXT("Nothing is stale any more"), Items != nullptr ? Items->Num() : -1, 0);
	}

	DiscardFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPEmbeddedReparentDroppedOverridesTest,
	"Cortex.Blueprint.EmbeddedTemplates.ReparentDroppedOverrides",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPEmbeddedReparentDroppedOverridesTest::RunTest(const FString& Parameters)
{
	using namespace CortexReparentTest;

	const FEmbeddedFixture Fixture = MakeFixture(UCortexBPEmbeddedWidgetBase::StaticClass());
	if (!TestTrue(TEXT("Two-Widget-Blueprint fixture"), Fixture.IsValid()))
	{
		DiscardFixture(Fixture);
		return false;
	}
	UUserWidget* A = Fixture.Instance(TEXT("EmbA"));
	if (!TestNotNull(TEXT("EmbA"), A))
	{
		DiscardFixture(Fixture);
		return false;
	}
	// EmbA overrides a property the new parent does not declare (its class default is zero); EmbB keeps every default.
	SetInt(A, TEXT("OldOnly"), 7);

	TSharedPtr<FJsonObject> Params = ReparentParams(Fixture.Inner, UCortexBPEmbeddedWidgetOther::StaticClass()->GetPathName());
	Params->SetBoolField(TEXT("resync_embedded"), true);
	FCortexCommandResult Result;
	{
		// A delta-reinstancing compile already moves untouched templates to the new default, so a stale template is simulated: EmbA's Label is
		// put back to the old class default after the compile, which the report must find and the resync must repair.
		FPostRunHookScope Hook([&Fixture](UBlueprint*)
		{
			if (UUserWidget* Instance = Fixture.Instance(TEXT("EmbA")))
			{
				SetString(Instance, TEXT("Label"), TEXT("native"));
			}
		});
		Result = FCortexBPReparentOps::Execute(Params);
	}
	if (TestTrue(TEXT("Reparent succeeds"), Result.bSuccess) && Result.Data.IsValid())
	{
		const TSharedPtr<FJsonObject> Dropped = FindByField(Result.Data, TEXT("dropped_overrides"), TEXT("widget_name"), TEXT("EmbA"));
		if (TestNotNull(TEXT("EmbA's override of the dropped property is reported"), Dropped.Get()))
		{
			TestEqual(TEXT("asset_path"), Dropped->GetStringField(TEXT("asset_path")), Fixture.Outer->GetPathName());
			TestEqual(TEXT("property"), Dropped->GetStringField(TEXT("property")), FString(TEXT("OldOnly")));
			TestEqual(TEXT("instance_value"), Dropped->GetStringField(TEXT("instance_value")), FString(TEXT("7")));
		}
		TestNull(TEXT("EmbB has no override to drop"), FindByField(Result.Data, TEXT("dropped_overrides"), TEXT("widget_name"), TEXT("EmbB")).Get());

		const TSharedPtr<FJsonObject> Stale = FindByField(Result.Data, TEXT("embedded_instances"), TEXT("widget_name"), TEXT("EmbA"));
		if (TestNotNull(TEXT("The template left behind is reported in embedded_instances"), Stale.Get()))
		{
			TestTrue(TEXT("Label is listed"), PropertyNames(Stale).Contains(TEXT("Label")));
			TestTrue(TEXT("The opt-in resynced it"), ReadBool(Stale, TEXT("resynced")));
		}
	}
	TestTrue(TEXT("The Blueprint is reparented"), Fixture.Inner->ParentClass == UCortexBPEmbeddedWidgetOther::StaticClass());

	const UObject* Cdo = Fixture.Inner->GeneratedClass->GetDefaultObject();
	const FString ClassDefault = StringValue(Cdo, TEXT("Label"));
	TestNotEqual(TEXT("The new class default is not the old one"), ClassDefault, FString(TEXT("native")));
	for (const TCHAR* Name : {TEXT("EmbA"), TEXT("EmbB")})
	{
		if (const UUserWidget* Instance = Fixture.Instance(Name))
		{
			TestEqual(*FString::Printf(TEXT("%s Label equals the class default"), Name), StringValue(Instance, TEXT("Label")), ClassDefault);
		}
		else
		{
			AddError(FString::Printf(TEXT("%s is gone after the reparent"), Name));
		}
	}

	DiscardFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPEmbeddedSetClassDefaultsCompiledTest,
	"Cortex.Blueprint.EmbeddedTemplates.SetClassDefaultsCompiled",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPEmbeddedSetClassDefaultsCompiledTest::RunTest(const FString& Parameters)
{
	const FEmbeddedFixture Fixture = MakeFixture(UCortexBPEmbeddedWidgetBase::StaticClass());
	if (!TestTrue(TEXT("Two-Widget-Blueprint fixture"), Fixture.IsValid()))
	{
		DiscardFixture(Fixture);
		return false;
	}
	UUserWidget* B = Fixture.Instance(TEXT("EmbB"));
	if (!TestNotNull(TEXT("EmbB"), B))
	{
		DiscardFixture(Fixture);
		return false;
	}
	SetInt(B, TEXT("Gain"), 99);

	// The default path: compile:true. The compile reinstances the templates, so they are looked up again afterwards.
	const FCortexCommandResult Result = SetDefaults(Fixture.Inner, /*bResync=*/true, /*bCompile=*/true);
	if (TestTrue(TEXT("set_class_defaults with compile succeeds"), Result.bSuccess) && Result.Data.IsValid())
	{
		TestTrue(TEXT("The Blueprint compiled"), ReadBool(Result.Data, TEXT("compiled")));
		// The CDO is written before the compile, so the compile's delta reinstancing keeps the templates' old values: they are stale and reported.
		const TSharedPtr<FJsonObject> EntryA = FindByField(Result.Data, TEXT("embedded_instances"), TEXT("widget_name"), TEXT("EmbA"));
		if (TestNotNull(TEXT("EmbA is reported after a compiled set_class_defaults"), EntryA.Get()))
		{
			TestTrue(TEXT("EmbA resynced"), ReadBool(EntryA, TEXT("resynced")));
		}
	}
	const UUserWidget* A = Fixture.Instance(TEXT("EmbA"));
	B = Fixture.Instance(TEXT("EmbB"));
	if (TestNotNull(TEXT("EmbA after the compile"), A) && TestNotNull(TEXT("EmbB after the compile"), B))
	{
		TestEqual(TEXT("EmbA Label follows the new default"), StringValue(A, TEXT("Label")), FString(TEXT("new")));
		TestEqual(TEXT("EmbA Gain follows the new default"), IntValue(A, TEXT("Gain")), 5);
		TestEqual(TEXT("EmbA OldOnly follows the new default"), IntValue(A, TEXT("OldOnly")), 4);
		TestEqual(TEXT("EmbB Label follows the new default"), StringValue(B, TEXT("Label")), FString(TEXT("new")));
		TestEqual(TEXT("EmbB's intentional Gain override survives"), IntValue(B, TEXT("Gain")), 99);
	}

	DiscardFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPEmbeddedReparentPendingCompileTest,
	"Cortex.Blueprint.EmbeddedTemplates.ReparentPendingCompile",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPEmbeddedReparentPendingCompileTest::RunTest(const FString& Parameters)
{
	using namespace CortexReparentTest;

	const FEmbeddedFixture Fixture = MakeFixture(UCortexBPEmbeddedWidgetBase::StaticClass());
	if (!TestTrue(TEXT("Two-Widget-Blueprint fixture"), Fixture.IsValid()))
	{
		DiscardFixture(Fixture);
		return false;
	}
	UUserWidget* A = Fixture.Instance(TEXT("EmbA"));
	if (!TestNotNull(TEXT("EmbA"), A))
	{
		DiscardFixture(Fixture);
		return false;
	}
	SetInt(A, TEXT("OldOnly"), 7);

	// compile:false leaves the class as it was: the override would be lost silently at the next compile, so it is reported now.
	TSharedPtr<FJsonObject> Params = ReparentParams(Fixture.Inner, UCortexBPEmbeddedWidgetOther::StaticClass()->GetPathName());
	Params->SetBoolField(TEXT("compile"), false);
	const FCortexCommandResult Result = FCortexBPReparentOps::Execute(Params);
	if (TestTrue(TEXT("Reparent without compile succeeds"), Result.bSuccess) && Result.Data.IsValid())
	{
		TestTrue(TEXT("The response says the class is not recompiled"), ReadBool(Result.Data, TEXT("embedded_report_pending_compile")));
		TestFalse(TEXT("embedded_instances is not claimed"), Result.Data->HasField(TEXT("embedded_instances")));
		const TSharedPtr<FJsonObject> Dropped = FindByField(Result.Data, TEXT("dropped_overrides"), TEXT("widget_name"), TEXT("EmbA"));
		if (TestNotNull(TEXT("EmbA's override of the property the new parent lacks is reported"), Dropped.Get()))
		{
			TestEqual(TEXT("property"), Dropped->GetStringField(TEXT("property")), FString(TEXT("OldOnly")));
			TestEqual(TEXT("instance_value"), Dropped->GetStringField(TEXT("instance_value")), FString(TEXT("7")));
		}
	}

	DiscardFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPEmbeddedStaleOwnersTest,
	"Cortex.Blueprint.EmbeddedTemplates.StaleOwners",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPEmbeddedStaleOwnersTest::RunTest(const FString& Parameters)
{
	const FEmbeddedFixture Fixture = MakeFixture(UCortexBPEmbeddedWidgetBase::StaticClass());
	if (!TestTrue(TEXT("Two-Widget-Blueprint fixture"), Fixture.IsValid()))
	{
		DiscardFixture(Fixture);
		return false;
	}
	SetInt(Fixture.Instance(TEXT("EmbB")), TEXT("Gain"), 99);
	Fixture.Outer->GetOutermost()->ClearDirtyFlag();

	const FCortexCommandResult Result = SetDefaults(Fixture.Inner, /*bResync=*/false, /*bCompile=*/false);
	if (TestTrue(TEXT("set_class_defaults succeeds"), Result.bSuccess) && Result.Data.IsValid())
	{
		const TSharedPtr<FJsonObject> Owner =
			FindByField(Result.Data, TEXT("embedded_stale_owners"), TEXT("asset_path"), Fixture.Outer->GetPathName());
		if (TestNotNull(TEXT("The outer owner is listed"), Owner.Get()))
		{
			const TArray<TSharedPtr<FJsonValue>>* Widgets = nullptr;
			if (TestTrue(TEXT("widget_names is reported"), Owner->TryGetArrayField(TEXT("widget_names"), Widgets) && Widgets != nullptr))
			{
				TSet<FString> Names;
				for (const TSharedPtr<FJsonValue>& Value : *Widgets)
				{
					Names.Add(Value->AsString());
				}
				TestTrue(TEXT("EmbA is stale"), Names.Contains(TEXT("EmbA")));
				TestTrue(TEXT("EmbB is stale"), Names.Contains(TEXT("EmbB")));
			}
			const TArray<TSharedPtr<FJsonValue>>* NullWidgets = nullptr;
			if (Owner->TryGetArrayField(TEXT("null_widget_names"), NullWidgets) && NullWidgets != nullptr)
			{
				TestTrue(TEXT("No null widget is claimed"), NullWidgets->IsEmpty());
			}
		}

		const FString Instruction = ReadString(Result.Data, TEXT("embedded_instruction"));
		TestTrue(TEXT("The instruction tells how to repair the templates"), Instruction.Contains(TEXT("resync_embedded")));
		TestTrue(TEXT("The instruction requires a fresh Editor process"), Instruction.Contains(TEXT("fresh Editor process")));
		TestTrue(TEXT("The instruction forbids compiling and saving"), Instruction.Contains(TEXT("Do not compile")));

		const TArray<TSharedPtr<FJsonValue>>* Warnings = nullptr;
		bool bWarningNamesTheRisk = false;
		if (TestTrue(TEXT("warnings are reported"), Result.Data->TryGetArrayField(TEXT("warnings"), Warnings) && Warnings != nullptr))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Warnings)
			{
				bWarningNamesTheRisk |= Value->AsString().Contains(TEXT("fresh Editor process"));
			}
		}
		TestTrue(TEXT("A warning carries the instruction"), bWarningNamesTheRisk);
	}

	// The opt-in repairs every stale template, so no owner and no instruction remain.
	const FCortexCommandResult Resync = SetDefaults(Fixture.Inner, /*bResync=*/true, /*bCompile=*/false);
	if (TestTrue(TEXT("resync succeeds"), Resync.bSuccess) && Resync.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Owners = nullptr;
		TestTrue(TEXT("No stale owner remains after a resync"),
			Resync.Data->TryGetArrayField(TEXT("embedded_stale_owners"), Owners) && Owners != nullptr && Owners->IsEmpty());
		TestFalse(TEXT("No instruction remains after a resync"), Resync.Data->HasField(TEXT("embedded_instruction")));
	}

	DiscardFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPEmbeddedNullTemplateTest,
	"Cortex.Blueprint.EmbeddedTemplates.NullTemplate",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPEmbeddedNullTemplateTest::RunTest(const FString& Parameters)
{
	using namespace CortexReparentTest;

	const FEmbeddedFixture Fixture = MakeFixture(UCortexBPEmbeddedWidgetBase::StaticClass());
	if (!TestTrue(TEXT("Two-Widget-Blueprint fixture"), Fixture.IsValid()))
	{
		DiscardFixture(Fixture);
		return false;
	}

	TSharedPtr<FJsonObject> Params = ReparentParams(Fixture.Inner, UCortexBPEmbeddedWidgetOther::StaticClass()->GetPathName());
	FCortexCommandResult Result;
	{
		// The template is present when the command captures it and gone when the report runs: the class is current,
		// the embedded child is null in memory, and compiling or saving the outer in this session would persist that.
		FPostRunHookScope Hook([&Fixture](UBlueprint*)
		{
			NullTemplateSlot(Fixture.Instance(TEXT("EmbA")));
		});
		Result = FCortexBPReparentOps::Execute(Params);
	}
	if (TestTrue(TEXT("Reparent succeeds"), Result.bSuccess) && Result.Data.IsValid())
	{
		const TSharedPtr<FJsonObject> NullEntry =
			FindByField(Result.Data, TEXT("embedded_instances"), TEXT("widget_name"), TEXT("EmbA"));
		if (TestNotNull(TEXT("The null template is listed"), NullEntry.Get()))
		{
			TestTrue(TEXT("It carries the null marker"), ReadBool(NullEntry, TEXT("null")));
			TestTrue(TEXT("It has no properties"), PropertyNames(NullEntry).IsEmpty());
			TestFalse(TEXT("A null template cannot be resynced"), ReadBool(NullEntry, TEXT("resynced")));
		}

		const TSharedPtr<FJsonObject> Owner =
			FindByField(Result.Data, TEXT("embedded_stale_owners"), TEXT("asset_path"), Fixture.Outer->GetPathName());
		if (TestNotNull(TEXT("The owner is listed"), Owner.Get()))
		{
			const TArray<TSharedPtr<FJsonValue>>* NullWidgets = nullptr;
			if (Owner->TryGetArrayField(TEXT("null_widget_names"), NullWidgets) && NullWidgets != nullptr)
			{
				bool bNamesEmbA = false;
				for (const TSharedPtr<FJsonValue>& Value : *NullWidgets)
				{
					bNamesEmbA |= Value->AsString() == TEXT("EmbA");
				}
				TestTrue(TEXT("EmbA is named as null"), bNamesEmbA);
			}
		}

		const FString Instruction = ReadString(Result.Data, TEXT("embedded_instruction"));
		TestTrue(TEXT("The instruction requires a fresh Editor process"), Instruction.Contains(TEXT("fresh Editor process")));
		bool bWarningNamesTheRisk = false;
		for (const FString& Warning : Result.Warnings)
		{
			bWarningNamesTheRisk |= Warning.Contains(TEXT("fresh Editor process"));
		}
		TestTrue(TEXT("A warning carries the instruction"), bWarningNamesTheRisk);
	}

	DiscardFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRenameEmbeddedOverridesTest,
	"Cortex.Blueprint.RenameMember.EmbeddedOverrides",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRenameEmbeddedOverridesTest::RunTest(const FString& Parameters)
{
	const FEmbeddedFixture Fixture = MakeRenameFixture();
	if (!TestTrue(TEXT("Rename fixture"), Fixture.IsValid()))
	{
		DiscardFixture(Fixture);
		return false;
	}
	SetInt(Fixture.Instance(TEXT("EmbA")), TEXT("Score"), 7);
	Fixture.Inner->GetOutermost()->ClearDirtyFlag();
	Fixture.Outer->GetOutermost()->ClearDirtyFlag();

	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Fixture.Inner->GetPathName());
	Params->SetStringField(TEXT("kind"), TEXT("variable"));
	Params->SetStringField(TEXT("old"), TEXT("Score"));
	Params->SetStringField(TEXT("new"), TEXT("Points"));

	TSharedPtr<FJsonObject> DryParams = MakeShared<FJsonObject>(*Params);
	DryParams->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Dry = Handler.Execute(TEXT("rename_member"), DryParams);
	if (TestTrue(TEXT("dry run succeeds"), Dry.bSuccess) && Dry.Data.IsValid())
	{
		TestTrue(TEXT("dry run can apply"), Dry.Data->GetBoolField(TEXT("can_apply")));
		const TSharedPtr<FJsonObject> Override =
			FindByField(Dry.Data, TEXT("embedded_instance_overrides"), TEXT("widget_name"), TEXT("EmbA"));
		if (TestNotNull(TEXT("EmbA's override is reported"), Override.Get()))
		{
			TestEqual(TEXT("asset_path"), Override->GetStringField(TEXT("asset_path")), Fixture.Outer->GetPathName());
			TestEqual(TEXT("property is the old name"), Override->GetStringField(TEXT("property")), FString(TEXT("Score")));
		}
		TestNull(TEXT("EmbB has no override to report"),
			FindByField(Dry.Data, TEXT("embedded_instance_overrides"), TEXT("widget_name"), TEXT("EmbB")).Get());
		TestNotNull(TEXT("The owner is listed"),
			FindByField(Dry.Data, TEXT("embedded_stale_owners"), TEXT("asset_path"), Fixture.Outer->GetPathName()).Get());
		TestTrue(TEXT("The dry run tells the caller how to persist"),
			ReadString(Dry.Data, TEXT("embedded_instruction")).Contains(TEXT("persist_embedded")));
		TestFalse(TEXT("The dry run dirties nothing"), Fixture.Outer->GetOutermost()->IsDirty());
	}

	const FCortexCommandResult Apply = Handler.Execute(TEXT("rename_member"), Params);
	if (TestTrue(TEXT("rename succeeds"), Apply.bSuccess) && Apply.Data.IsValid())
	{
		TestTrue(TEXT("renamed"), Apply.Data->GetBoolField(TEXT("renamed")));
		const TSharedPtr<FJsonObject> Override =
			FindByField(Apply.Data, TEXT("embedded_instance_overrides"), TEXT("widget_name"), TEXT("EmbA"));
		TestNotNull(TEXT("The override is still reported after apply"), Override.Get());
		const FString AppliedInstruction = ReadString(Apply.Data, TEXT("embedded_instruction"));
		TestTrue(TEXT("The response tells the caller to save the owners"), AppliedInstruction.Contains(TEXT("Save them")));
		TestFalse(TEXT("The applied response does not suggest an impossible rerun"), AppliedInstruction.Contains(TEXT("rerun")));
		bool bWarningNamesTheRisk = false;
		for (const FString& Warning : Apply.Warnings)
		{
			bWarningNamesTheRisk |= Warning.Contains(TEXT("Save them"));
		}
		TestTrue(TEXT("A warning carries the instruction"), bWarningNamesTheRisk);
		TestFalse(TEXT("The rename does not dirty the outer package"), Fixture.Outer->GetOutermost()->IsDirty());
	}

	if (UUserWidget* RenamedA = Fixture.Instance(TEXT("EmbA")))
	{
		TestEqual(TEXT("The in-memory override follows the rename"), IntValue(RenamedA, TEXT("Points")), 7);
		TestNull(TEXT("The old property is gone"), FindFProperty<FProperty>(RenamedA->GetClass(), TEXT("Score")));
	}
	else
	{
		AddError(TEXT("EmbA is gone after the rename"));
	}

	DiscardFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRenameEmbeddedOverridesPersistTest,
	"Cortex.Blueprint.RenameMember.EmbeddedOverridesPersist",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRenameEmbeddedOverridesPersistTest::RunTest(const FString& Parameters)
{
	FEmbeddedFixture Fixture = MakeRenameFixture();
	if (!TestTrue(TEXT("Rename fixture"), Fixture.IsValid()))
	{
		DiscardFixture(Fixture);
		return false;
	}
	SetInt(Fixture.Instance(TEXT("EmbA")), TEXT("Score"), 7);

	FString InnerFile;
	FString OuterFile;
	const bool bSaved = TestTrue(TEXT("Inner saves before the rename"), SaveBlueprintPackage(Fixture.Inner, InnerFile))
		&& TestTrue(TEXT("Outer saves before the rename"), SaveBlueprintPackage(Fixture.Outer, OuterFile));
	if (!bSaved)
	{
		DiscardFixture(Fixture);
		return false;
	}
	const FString InnerPackageName = Fixture.Inner->GetPackage()->GetName();
	const FString OuterPackageName = Fixture.Outer->GetPackage()->GetName();
	ON_SCOPE_EXIT
	{
		ResetAndDeleteTestPackage(InnerPackageName, InnerFile);
		ResetAndDeleteTestPackage(OuterPackageName, OuterFile);
	};
	Fixture.Inner->GetOutermost()->ClearDirtyFlag();
	Fixture.Outer->GetOutermost()->ClearDirtyFlag();

	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Fixture.Inner->GetPathName());
	Params->SetStringField(TEXT("kind"), TEXT("variable"));
	Params->SetStringField(TEXT("old"), TEXT("Score"));
	Params->SetStringField(TEXT("new"), TEXT("Points"));
	Params->SetBoolField(TEXT("persist_embedded"), true);
	Params->SetBoolField(TEXT("save"), true);
	const FCortexCommandResult Result = Handler.Execute(TEXT("rename_member"), Params);
	if (TestTrue(TEXT("persisted rename succeeds"), Result.bSuccess) && Result.Data.IsValid())
	{
		TestTrue(TEXT("The response says the overrides were persisted"),
			Result.Data->GetBoolField(TEXT("embedded_persisted")));
		const TArray<TSharedPtr<FJsonValue>>* Saved = nullptr;
		bool bNamesOuter = false;
		if (Result.Data->TryGetArrayField(TEXT("embedded_saved_assets"), Saved) && Saved != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Saved)
			{
				bNamesOuter |= Value->AsString() == Fixture.Outer->GetPathName();
			}
		}
		TestTrue(TEXT("The outer package is saved"), bNamesOuter);
		TestFalse(TEXT("The saved outer is clean"), Fixture.Outer->GetOutermost()->IsDirty());
		TestFalse(TEXT("No pending instruction remains"), Result.Data->HasField(TEXT("embedded_instruction")));
	}

	const FString OuterAssetPath = Fixture.Outer->GetPathName();
	UPackage* OuterPackage = Fixture.Outer->GetPackage();
	Fixture.Outer = nullptr;
	Fixture.OuterTree = nullptr;
	if (!TestTrue(TEXT("Outer unloads for the cold read"), UPackageTools::UnloadPackages({OuterPackage})))
	{
		DiscardFixture(Fixture);
		return false;
	}

	UBlueprint* Reloaded = LoadObject<UBlueprint>(nullptr, *OuterAssetPath);
	if (!TestNotNull(TEXT("Outer reloads from disk"), Reloaded))
	{
		DiscardFixture(Fixture);
		return false;
	}
	UWidgetTree* ReloadedTree = WidgetTreeOf(Reloaded);
	UUserWidget* ReloadedA = ReloadedTree != nullptr ? Cast<UUserWidget>(ReloadedTree->FindWidget(TEXT("EmbA"))) : nullptr;
	if (TestNotNull(TEXT("EmbA reloads"), ReloadedA))
	{
		TestEqual(TEXT("The override survives a fresh process under the new name"), IntValue(ReloadedA, TEXT("Points")), 7);
		TestNull(TEXT("The old serialized property is gone"), FindFProperty<FProperty>(ReloadedA->GetClass(), TEXT("Score")));
	}
	CortexAdoptTest::Discard(Reloaded);
	DiscardFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPEmbeddedReloadNullOwnersTest,
	"Cortex.Blueprint.EmbeddedTemplates.ReloadRoute",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPEmbeddedReloadNullOwnersTest::RunTest(const FString& Parameters)
{
	FEmbeddedFixture Fixture = MakeFixture(UCortexBPEmbeddedWidgetBase::StaticClass());
	if (!TestTrue(TEXT("Two-Widget-Blueprint fixture"), Fixture.IsValid()))
	{
		DiscardFixture(Fixture);
		return false;
	}
	FString InnerFile;
	FString OuterFile;
	const bool bSaved = TestTrue(TEXT("Inner saves for reload"), SaveBlueprintPackage(Fixture.Inner, InnerFile))
		&& TestTrue(TEXT("Outer saves for reload"), SaveBlueprintPackage(Fixture.Outer, OuterFile));
	if (!bSaved)
	{
		DiscardFixture(Fixture);
		return false;
	}
	const FString InnerAssetPath = Fixture.Inner->GetPathName();
	const FString OuterAssetPath = Fixture.Outer->GetPathName();
	const FString InnerPackageName = Fixture.Inner->GetPackage()->GetName();
	const FString OuterPackageName = Fixture.Outer->GetPackage()->GetName();
	ON_SCOPE_EXIT
	{
		ResetAndDeleteTestPackage(InnerPackageName, InnerFile);
		ResetAndDeleteTestPackage(OuterPackageName, OuterFile);
	};
	Fixture.Inner->GetOutermost()->ClearDirtyFlag();
	Fixture.Outer->GetOutermost()->ClearDirtyFlag();

	IAssetRegistry& Registry = FAssetRegistryModule::GetRegistry();
	Registry.ScanPathsSynchronous(
		{Fixture.Inner->GetPackage()->GetName(), Fixture.Outer->GetPackage()->GetName()}, /*bForceRescan=*/true);

	FCortexCommandRouter& Router =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore")).GetCommandRouter();
	// The loaded outer's templates keep the old class alive, so the engine reports the failed purge while it
	// reinstances them. That is the exact condition this report exists for; it is not a test failure.
	AddExpectedMessage(TEXT("ReloadPackage failed to purge the old package"), ELogVerbosity::Warning,
		EAutomationExpectedMessageFlags::Contains, 1);
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Fixture.Inner->GetPathName());
	const FCortexCommandResult Result = Router.Execute(TEXT("core.reload_asset"), Params);
	if (!TestTrue(TEXT("core.reload_asset succeeds"), Result.bSuccess) || !Result.Data.IsValid())
	{
		DiscardFixture(Fixture);
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* Results = nullptr;
	const TSharedPtr<FJsonObject> Entry =
		Result.Data->TryGetArrayField(TEXT("results"), Results) && Results != nullptr && Results->Num() == 1
			? (*Results)[0]->AsObject() : nullptr;
	if (TestTrue(TEXT("The reload entry is reported"), Entry.IsValid()))
	{
		TestTrue(TEXT("The inner reloaded from disk"), Entry->GetBoolField(TEXT("reloaded")));

		// The engine may recompile the loaded owner during the reload (then every template is live and nothing is
		// reported) or leave its template null (then the owner must be listed with the fresh-process instruction).
		// Either way the response must never claim a null owner that is live.
		const TArray<TSharedPtr<FJsonValue>>* Owners = nullptr;
		const bool bHasOwners = Entry->TryGetArrayField(TEXT("embedded_owners"), Owners)
			&& Owners != nullptr && !Owners->IsEmpty();
		if (bHasOwners)
		{
			bool bWellFormed = true;
			for (const TSharedPtr<FJsonValue>& Value : *Owners)
			{
				const TSharedPtr<FJsonObject> Owner = Value->AsObject();
				bWellFormed &= Owner.IsValid()
					&& Owner->HasField(TEXT("asset_path"))
					&& Owner->HasField(TEXT("widget_name"))
					&& Owner->GetBoolField(TEXT("null"));
			}
			TestTrue(TEXT("Every reported owner is a null embedded child"), bWellFormed);
			TestTrue(TEXT("The response requires a fresh Editor process"),
				ReadString(Result.Data, TEXT("embedded_instruction")).Contains(TEXT("fresh Editor process")));
		}
		else
		{
			UBlueprint* ReloadedOuter = LoadObject<UBlueprint>(nullptr, *OuterAssetPath);
			UWidgetTree* ReloadedTree = ReloadedOuter != nullptr ? WidgetTreeOf(ReloadedOuter) : nullptr;
			TestNotNull(TEXT("No report means every embedded template is live: EmbA"), ReloadedTree != nullptr ? ReloadedTree->FindWidget(TEXT("EmbA")) : nullptr);
			TestNotNull(TEXT("No report means every embedded template is live: EmbB"), ReloadedTree != nullptr ? ReloadedTree->FindWidget(TEXT("EmbB")) : nullptr);
			TestFalse(TEXT("No instruction without a null owner"), Result.Data->HasField(TEXT("embedded_instruction")));
		}
	}

	// Reload replaced the inner class; re-resolve the fixture objects so retirement never touches a stale pointer.
	Fixture.Inner = LoadObject<UBlueprint>(nullptr, *InnerAssetPath);
	Fixture.Outer = LoadObject<UBlueprint>(nullptr, *OuterAssetPath);
	Fixture.OuterTree = Fixture.Outer != nullptr ? WidgetTreeOf(Fixture.Outer) : nullptr;
	DiscardFixture(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPEmbeddedReloadObserverNullTest,
	"Cortex.Blueprint.EmbeddedTemplates.ReloadObserverNull",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPEmbeddedReloadObserverNullTest::RunTest(const FString& Parameters)
{
	const FEmbeddedFixture Fixture = MakeFixture(UCortexBPEmbeddedWidgetBase::StaticClass());
	if (!TestTrue(TEXT("Two-Widget-Blueprint fixture"), Fixture.IsValid()))
	{
		DiscardFixture(Fixture);
		return false;
	}

	// A capture with every template still live reports nothing (no false positive).
	FCortexBPEmbeddedReloadObserver Clean;
	Clean.CaptureBeforeReload({Fixture.Inner->GetPathName()});
	TestNull(TEXT("No report when every embedded template is live"), Clean.BuildAfterReloadReport().Get());

	FCortexBPEmbeddedReloadObserver Observer;
	Observer.CaptureBeforeReload({Fixture.Inner->GetPathName()});
	if (!TestTrue(TEXT("EmbA is nulled after the capture"), NullTemplateSlot(Fixture.Instance(TEXT("EmbA")))))
	{
		DiscardFixture(Fixture);
		return false;
	}

	const TSharedPtr<FJsonObject> Report = Observer.BuildAfterReloadReport();
	if (TestNotNull(TEXT("The null template is reported"), Report.Get()))
	{
		const TArray<TSharedPtr<FJsonValue>>* Owners = nullptr;
		if (TestTrue(TEXT("owners is reported"),
			Report->TryGetArrayField(TEXT("owners"), Owners) && Owners != nullptr && Owners->Num() == 1))
		{
			const TSharedPtr<FJsonObject> Owner = (*Owners)[0]->AsObject();
			if (TestNotNull(TEXT("owner entry"), Owner.Get()))
			{
				TestEqual(TEXT("reloaded_asset"), Owner->GetStringField(TEXT("reloaded_asset")), Fixture.Inner->GetPathName());
				TestEqual(TEXT("asset_path"), Owner->GetStringField(TEXT("asset_path")), Fixture.Outer->GetPathName());
				TestEqual(TEXT("widget_name"), Owner->GetStringField(TEXT("widget_name")), FString(TEXT("EmbA")));
				TestTrue(TEXT("null marker"), Owner->GetBoolField(TEXT("null")));
			}
		}
		TestEqual(TEXT("null_count"), Report->GetNumberField(TEXT("null_count")), 1.0);
	}

	DiscardFixture(Fixture);
	return true;
}
