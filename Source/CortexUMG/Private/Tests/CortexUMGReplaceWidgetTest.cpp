// #299: umg.replace_widget replaces a leaf in place and keeps the existing panel slot (layout) intact.

#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexUMGCommandHandler.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/UserWidget.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/TextBlock.h"
#include "Components/Image.h"
#include "Components/VerticalBox.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"

namespace CortexIssue299ReplaceWidget
{
	constexpr float Tolerance = 0.001f;

	struct FFixture
	{
		FAutomationTestBase& Test;
		TStrongObjectPtr<UWidgetBlueprint> Blueprint;
		FCortexCommandRouter Router;
		FString AssetPath;

		explicit FFixture(FAutomationTestBase& InTest)
			: Test(InTest)
		{
			UPackage* Package = CreatePackage(*(TEXT("/Temp/CortexUMGReplaceWidget_") +
				FGuid::NewGuid().ToString(EGuidFormats::Digits)));
			UWidgetBlueprint* WBP = NewObject<UWidgetBlueprint>(
				Package, TEXT("WBP_ReplaceWidget"), RF_Public | RF_Standalone | RF_Transactional);
			WBP->ParentClass = UUserWidget::StaticClass();
			WBP->WidgetTree = NewObject<UWidgetTree>(WBP, TEXT("WidgetTree"));
			Blueprint = TStrongObjectPtr<UWidgetBlueprint>(WBP);
			AssetPath = WBP->GetPathName();
			Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"),
				MakeShared<FCortexUMGCommandHandler>());
		}

		FCortexCommandResult Run(const TCHAR* Command, const TMap<FString, FString>& Strings)
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			for (const TPair<FString, FString>& Pair : Strings)
			{
				Params->SetStringField(Pair.Key, Pair.Value);
			}
			return Router.Execute(FString::Printf(TEXT("umg.%s"), Command), Params);
		}

		FCortexCommandResult Replace(const FString& WidgetName, const FString& ClassName,
			const FString& NewName = FString(), const TOptional<bool>& KeepVariable = TOptional<bool>())
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			Params->SetStringField(TEXT("widget_name"), WidgetName);
			Params->SetStringField(TEXT("widget_class"), ClassName);
			if (!NewName.IsEmpty())
			{
				Params->SetStringField(TEXT("name"), NewName);
			}
			if (KeepVariable.IsSet())
			{
				Params->SetBoolField(TEXT("keep_variable"), KeepVariable.GetValue());
			}
			return Router.Execute(TEXT("umg.replace_widget"), Params);
		}

		UWidget* Find(const FString& Name) const
		{
			return Blueprint.IsValid() ? Blueprint->WidgetTree->FindWidget(FName(*Name)) : nullptr;
		}
	};

	bool BuildOverlayWithBackground(FFixture& Fixture)
	{
		if (!Fixture.Run(TEXT("add_widget"),
			{{TEXT("widget_class"), TEXT("Overlay")}, {TEXT("name"), TEXT("Root")}}).bSuccess)
		{
			return false;
		}
		if (!Fixture.Run(TEXT("add_widget"),
			{{TEXT("widget_class"), TEXT("TextBlock")}, {TEXT("name"), TEXT("Background")},
			 {TEXT("parent_name"), TEXT("Root")}}).bSuccess)
		{
			return false;
		}
		UWidget* Background = Fixture.Find(TEXT("Background"));
		UOverlaySlot* Slot = Background ? Cast<UOverlaySlot>(Background->Slot) : nullptr;
		if (!Slot)
		{
			return false;
		}
		Slot->SetPadding(FMargin(4.0f, 6.0f, 8.0f, 10.0f));
		Slot->SetHorizontalAlignment(HAlign_Fill);
		Slot->SetVerticalAlignment(VAlign_Fill);
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGReplaceWidgetInPlaceTest,
	"Cortex.UMG.ReplaceWidget.InPlace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGReplaceWidgetInPlaceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue299ReplaceWidget;
	FFixture Fixture(*this);
	if (!TestTrue(TEXT("fixture builds"), BuildOverlayWithBackground(Fixture)))
	{
		return false;
	}
	TSharedPtr<FJsonObject> VariableParams = MakeShared<FJsonObject>();
	VariableParams->SetStringField(TEXT("asset_path"), Fixture.AssetPath);
	VariableParams->SetStringField(TEXT("widget_name"), TEXT("Background"));
	VariableParams->SetBoolField(TEXT("is_variable"), true);
	TestTrue(TEXT("Background becomes a variable"),
		Fixture.Router.Execute(TEXT("umg.set_widget_variable"), VariableParams).bSuccess);
	FGuid OriginalGuid;
	const bool bHadGuid = Fixture.Blueprint->WidgetVariableNameToGuidMap.RemoveAndCopyValue(
		TEXT("Background"), OriginalGuid);
	Fixture.Blueprint->WidgetVariableNameToGuidMap.Add(TEXT("Background"), OriginalGuid);

	const FCortexCommandResult Result = Fixture.Replace(TEXT("Background"), TEXT("Image"), TEXT("NewBackground"));
	if (!TestTrue(FString::Printf(TEXT("replace succeeds: [%s] %s"), *Result.ErrorCode, *Result.ErrorMessage),
		Result.bSuccess && Result.Data.IsValid()))
	{
		return false;
	}

	TestTrue(TEXT("response reports replaced"), Result.Data->GetBoolField(TEXT("replaced")));
	TestEqual(TEXT("old widget name"), Result.Data->GetStringField(TEXT("widget_name")), FString(TEXT("Background")));
	TestEqual(TEXT("new name"), Result.Data->GetStringField(TEXT("name")), FString(TEXT("NewBackground")));
	TestEqual(TEXT("class"), Result.Data->GetStringField(TEXT("class")), FString(TEXT("Image")));
	TestEqual(TEXT("parent"), Result.Data->GetStringField(TEXT("parent")), FString(TEXT("Root")));
	TestEqual(TEXT("slot index"), Result.Data->GetIntegerField(TEXT("slot_index")), 0);
	TestTrue(TEXT("variable flag is preserved by default"), Result.Data->GetBoolField(TEXT("is_variable")));

	UWidget* Replacement = Fixture.Find(TEXT("NewBackground"));
	TestNotNull(TEXT("replacement exists"), Replacement);
	TestTrue(TEXT("replacement is an Image"), Replacement && Replacement->IsA<UImage>());
	TestNull(TEXT("old widget left the tree"), Fixture.Find(TEXT("Background")));
	UOverlay* Root = Cast<UOverlay>(Fixture.Blueprint->WidgetTree->RootWidget);
	TestNotNull(TEXT("root panel"), Root);
	TestEqual(TEXT("one child remains"), Root->GetChildrenCount(), 1);
	TestEqual(TEXT("replacement sits at the old index"), Root->GetChildIndex(Replacement), static_cast<int32>(0));

	UOverlaySlot* Slot = Replacement ? Cast<UOverlaySlot>(Replacement->Slot) : nullptr;
	if (TestNotNull(TEXT("replacement keeps an Overlay slot"), Slot))
	{
		TestEqual(TEXT("horizontal alignment preserved"), Slot->GetHorizontalAlignment(), HAlign_Fill);
		TestEqual(TEXT("vertical alignment preserved"), Slot->GetVerticalAlignment(), VAlign_Fill);
		const FMargin Padding = Slot->GetPadding();
		TestEqual(TEXT("padding left"), Padding.Left, 4.0f, Tolerance);
		TestEqual(TEXT("padding top"), Padding.Top, 6.0f, Tolerance);
		TestEqual(TEXT("padding right"), Padding.Right, 8.0f, Tolerance);
		TestEqual(TEXT("padding bottom"), Padding.Bottom, 10.0f, Tolerance);
	}

	const TSharedPtr<FJsonObject>* SlotJson = nullptr;
	if (TestTrue(TEXT("response carries the slot summary"),
		Result.Data->TryGetObjectField(TEXT("slot"), SlotJson) && SlotJson->IsValid()))
	{
		TestEqual(TEXT("summary horizontal alignment"),
			(*SlotJson)->GetStringField(TEXT("horizontal_alignment")), FString(TEXT("HAlign_Fill")));
		TestEqual(TEXT("summary vertical alignment"),
			(*SlotJson)->GetStringField(TEXT("vertical_alignment")), FString(TEXT("VAlign_Fill")));
	}
	const TSharedPtr<FJsonObject>* SlotProperties = nullptr;
	TestTrue(TEXT("response carries the full slot properties"),
		Result.Data->TryGetObjectField(TEXT("slot_properties"), SlotProperties) && SlotProperties->IsValid());

	FGuid ReplacementGuid;
	if (TestTrue(TEXT("variable identity moved to the new name"),
		Fixture.Blueprint->WidgetVariableNameToGuidMap.RemoveAndCopyValue(TEXT("NewBackground"), ReplacementGuid)))
	{
		TestEqual(TEXT("the same variable GUID is retained"), ReplacementGuid, OriginalGuid);
		TestFalse(TEXT("the old variable name is gone"),
			Fixture.Blueprint->WidgetVariableNameToGuidMap.Contains(TEXT("Background")));
	}
	TestTrue(TEXT("the fixture had a variable GUID"), bHadGuid);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGReplaceWidgetDefaultNameTest,
	"Cortex.UMG.ReplaceWidget.DefaultName",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGReplaceWidgetDefaultNameTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue299ReplaceWidget;
	FFixture Fixture(*this);
	if (!TestTrue(TEXT("fixture builds"), BuildOverlayWithBackground(Fixture)))
	{
		return false;
	}
	UWidget* Original = Fixture.Find(TEXT("Background"));
	const FCortexCommandResult Result = Fixture.Replace(TEXT("Background"), TEXT("Image"));
	TestTrue(TEXT("replace without a name succeeds"), Result.bSuccess && Result.Data.IsValid());
	if (!Result.bSuccess || !Result.Data.IsValid())
	{
		return false;
	}
	TestEqual(TEXT("the old name is kept"), Result.Data->GetStringField(TEXT("actual_name")), FString(TEXT("Background")));
	UWidget* Replacement = Fixture.Find(TEXT("Background"));
	TestNotNull(TEXT("replacement uses the old name"), Replacement);
	TestTrue(TEXT("replacement class"), Replacement && Replacement->IsA<UImage>());
	TestNotEqual(TEXT("old and new object differ"), Replacement, Original);
	TestEqual(TEXT("old object moved to transient"), static_cast<UObject*>(Original ? Original->GetOutermost() : nullptr), static_cast<UObject*>(GetTransientPackage()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGReplaceWidgetRefusalsTest,
	"Cortex.UMG.ReplaceWidget.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGReplaceWidgetRefusalsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue299ReplaceWidget;
	FFixture Fixture(*this);
	TestTrue(TEXT("root"), Fixture.Run(TEXT("add_widget"),
		{{TEXT("widget_class"), TEXT("VerticalBox")}, {TEXT("name"), TEXT("Box")}}).bSuccess);
	TestTrue(TEXT("child"), Fixture.Run(TEXT("add_widget"),
		{{TEXT("widget_class"), TEXT("TextBlock")}, {TEXT("name"), TEXT("Label")},
		 {TEXT("parent_name"), TEXT("Box")}}).bSuccess);

	UWidget* Box = Fixture.Find(TEXT("Box"));
	UWidget* Label = Fixture.Find(TEXT("Label"));
	const FCortexCommandResult WithChildren = Fixture.Replace(TEXT("Box"), TEXT("Image"));
	TestFalse(TEXT("replacing a panel with children is refused"), WithChildren.bSuccess);
	TestTrue(TEXT("the refusal names the children"),
		WithChildren.ErrorMessage.Contains(TEXT("child")));
	TestEqual(TEXT("the panel is untouched"), Fixture.Find(TEXT("Box")), Box);
	TestEqual(TEXT("its child is untouched"), Fixture.Find(TEXT("Label")), Label);

	const FCortexCommandResult Missing = Fixture.Replace(TEXT("NoSuchWidget"), TEXT("Image"));
	TestFalse(TEXT("an unknown widget is refused"), Missing.bSuccess);

	const FCortexCommandResult BadClass = Fixture.Replace(TEXT("Label"), TEXT("NotAWidgetClass"));
	TestFalse(TEXT("an unknown class is refused"), BadClass.bSuccess);

	const FCortexCommandResult Collision = Fixture.Replace(TEXT("Label"), TEXT("Image"), TEXT("Box"));
	TestFalse(TEXT("a name collision is refused"), Collision.bSuccess);
	TestEqual(TEXT("no replacement was created under the taken name"), Fixture.Find(TEXT("Box")), Box);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGReplaceWidgetUndoRedoTest,
	"Cortex.UMG.ReplaceWidget.UndoRedo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGReplaceWidgetUndoRedoTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (GEditor == nullptr || GEditor->Trans == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}
	using namespace CortexIssue299ReplaceWidget;
	FFixture Fixture(*this);
	if (!TestTrue(TEXT("fixture builds"), BuildOverlayWithBackground(Fixture)))
	{
		return false;
	}
	// Native post-undo fixup dereferences the generated class, so a transient fixture must compile once.
	FCompilerResultsLog Compile;
	FKismetEditorUtilities::CompileBlueprint(Fixture.Blueprint.Get(), EBlueprintCompileOptions::None, &Compile);
	if (!TestTrue(TEXT("the fixture compiles before undo"), Compile.NumErrors == 0))
	{
		return false;
	}
	TSharedPtr<FJsonObject> VariableParams = MakeShared<FJsonObject>();
	VariableParams->SetStringField(TEXT("asset_path"), Fixture.AssetPath);
	VariableParams->SetStringField(TEXT("widget_name"), TEXT("Background"));
	VariableParams->SetBoolField(TEXT("is_variable"), true);
	TestTrue(TEXT("Background becomes a variable"),
		Fixture.Router.Execute(TEXT("umg.set_widget_variable"), VariableParams).bSuccess);
	UWidget* Original = Fixture.Find(TEXT("Background"));
	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex UMG Replace Setup")));

	const FCortexCommandResult Result = Fixture.Replace(TEXT("Background"), TEXT("Image"), TEXT("NewBackground"));
	if (!TestTrue(TEXT("replace succeeds"), Result.bSuccess && Result.Data.IsValid()))
	{
		return false;
	}
	TestEqual(TEXT("the replace is its own transaction step"),
		GEditor->Trans->GetUndoContext(true).Title.ToString(), FString(TEXT("Cortex: Replace Widget Background")));
	FGuid OriginalGuid;
	{
		const bool bFound = Fixture.Blueprint->WidgetVariableNameToGuidMap.RemoveAndCopyValue(
			TEXT("NewBackground"), OriginalGuid);
		if (bFound)
		{
			Fixture.Blueprint->WidgetVariableNameToGuidMap.Add(TEXT("NewBackground"), OriginalGuid);
		}
		TestTrue(TEXT("the replacement has a variable GUID"), bFound);
	}
	TestNotNull(TEXT("the replacement exists before undo"), Fixture.Find(TEXT("NewBackground")));

	TestTrue(TEXT("undo replace"), GEditor->UndoTransaction());
	TestEqual(TEXT("undo restores the old object"), Fixture.Find(TEXT("Background")), Original);
	TestNull(TEXT("undo removes the replacement"), Fixture.Find(TEXT("NewBackground")));
	UOverlay* Root = Cast<UOverlay>(Fixture.Blueprint->WidgetTree->RootWidget);
	TestEqual(TEXT("undo restores the child count"), Root ? Root->GetChildrenCount() : -1, 1);
	TestEqual(TEXT("undo restores the old index"), Root && Original ? Root->GetChildIndex(Original) : -1, 0);
	UOverlaySlot* RestoredSlot = Original ? Cast<UOverlaySlot>(Original->Slot) : nullptr;
	if (TestNotNull(TEXT("undo restores the slot"), RestoredSlot))
	{
		TestEqual(TEXT("undo restores horizontal alignment"), RestoredSlot->GetHorizontalAlignment(), HAlign_Fill);
		TestEqual(TEXT("undo restores vertical alignment"), RestoredSlot->GetVerticalAlignment(), VAlign_Fill);
		TestEqual(TEXT("undo restores padding"), RestoredSlot->GetPadding(), FMargin(4.0f, 6.0f, 8.0f, 10.0f));
	}

	TestTrue(TEXT("redo replace"), GEditor->RedoTransaction());
	FGuid RedoneGuid;
	if (TestTrue(TEXT("redo restores the variable identity"),
		Fixture.Blueprint->WidgetVariableNameToGuidMap.RemoveAndCopyValue(TEXT("NewBackground"), RedoneGuid)))
	{
		TestEqual(TEXT("redo keeps the original variable GUID"), RedoneGuid, OriginalGuid);
		Fixture.Blueprint->WidgetVariableNameToGuidMap.Add(TEXT("NewBackground"), RedoneGuid);
	}
	UWidget* Redone = Fixture.Find(TEXT("NewBackground"));
	TestNotNull(TEXT("redo restores the replacement"), Redone);
	UOverlaySlot* RedoneSlot = Redone ? Cast<UOverlaySlot>(Redone->Slot) : nullptr;
	if (TestNotNull(TEXT("redo keeps the slot"), RedoneSlot))
	{
		TestEqual(TEXT("redo keeps horizontal alignment"), RedoneSlot->GetHorizontalAlignment(), HAlign_Fill);
		TestEqual(TEXT("redo keeps vertical alignment"), RedoneSlot->GetVerticalAlignment(), VAlign_Fill);
	}
	return true;
}
