// Regression coverage for issue #515: umg.duplicate_widget must keep the slot settings of the copied
// root and every descendant, and register each new widget so the next compile finds its GUID.

#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexUMGCommandHandler.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/UserWidget.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/TextBlock.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "KismetCompiler.h"
#include "UObject/Package.h"
#include "CortexUMGTestRetire.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGDuplicateWidgetSlotsAndGuidsTest,
	"Cortex.UMG.DuplicateWidget.KeepsSlotsAndRegistersGuids",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGDuplicateWidgetSlotsAndGuidsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = CreatePackage(*(TEXT("/Temp/CortexUMGDuplicate_")
		+ FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	UWidgetBlueprint* Blueprint = NewObject<UWidgetBlueprint>(
		Package, TEXT("WBP_Duplicate"), RF_Public | RF_Standalone | RF_Transactional);
	Blueprint->ParentClass = UUserWidget::StaticClass();
	Blueprint->WidgetTree = NewObject<UWidgetTree>(
		Blueprint, UWidgetTree::StaticClass(), TEXT("WidgetTree"), RF_Transactional);

	UWidgetTree* Tree = Blueprint->WidgetTree;
	UOverlay* Root = Tree->ConstructWidget<UOverlay>(UOverlay::StaticClass(), TEXT("Root"));
	Tree->RootWidget = Root;
	UHorizontalBox* Row = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("Row"));
	UOverlaySlot* RowSlot = Cast<UOverlaySlot>(Root->AddChild(Row));
	RowSlot->SetHorizontalAlignment(HAlign_Fill);
	RowSlot->SetVerticalAlignment(VAlign_Fill);
	RowSlot->SetPadding(FMargin(1.0f, 2.0f, 3.0f, 4.0f));
	UTextBlock* Label = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("Label"));
	UHorizontalBoxSlot* LabelSlot = Cast<UHorizontalBoxSlot>(Row->AddChild(Label));
	LabelSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	LabelSlot->SetPadding(FMargin(5.0f));
	LabelSlot->SetVerticalAlignment(VAlign_Bottom);

	FCompilerResultsLog Compile;
	FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::None, &Compile);
	TestEqual(TEXT("fixture compiles without errors"), Compile.NumErrors, 0);

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"),
		MakeShared<FCortexUMGCommandHandler>());
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Params->SetStringField(TEXT("widget_name"), TEXT("Row"));
	Params->SetStringField(TEXT("new_name"), TEXT("Copy"));
	const FCortexCommandResult Result = Router.Execute(TEXT("umg.duplicate_widget"), Params);
	TestTrue(TEXT("duplicate succeeds"), Result.bSuccess);

	UHorizontalBox* Copy = Cast<UHorizontalBox>(Tree->FindWidget(TEXT("Copy")));
	UTextBlock* CopyLabel = Cast<UTextBlock>(Tree->FindWidget(TEXT("Copy_Label")));
	if (TestNotNull(TEXT("root copy exists"), Copy) && TestNotNull(TEXT("child copy exists"), CopyLabel))
	{
		const UOverlaySlot* CopySlot = Cast<UOverlaySlot>(Copy->Slot);
		if (TestNotNull(TEXT("root copy has an overlay slot"), CopySlot))
		{
			TestEqual(TEXT("root copy horizontal alignment"), (int32)CopySlot->GetHorizontalAlignment(), (int32)HAlign_Fill);
			TestEqual(TEXT("root copy vertical alignment"), (int32)CopySlot->GetVerticalAlignment(), (int32)VAlign_Fill);
			TestTrue(TEXT("root copy padding"), CopySlot->GetPadding() == FMargin(1.0f, 2.0f, 3.0f, 4.0f));
			TestTrue(TEXT("root copy slot points at the copy"), CopySlot->Content == Copy && CopySlot->Parent == Root);
		}

		TestEqual(TEXT("root copy child count"), Copy->GetChildrenCount(), 1);
		const UHorizontalBoxSlot* CopyLabelSlot = Cast<UHorizontalBoxSlot>(CopyLabel->Slot);
		if (TestNotNull(TEXT("child copy has a box slot"), CopyLabelSlot))
		{
			TestEqual(TEXT("child copy size rule"), (int32)CopyLabelSlot->GetSize().SizeRule, (int32)ESlateSizeRule::Fill);
			TestEqual(TEXT("child copy vertical alignment"), (int32)CopyLabelSlot->GetVerticalAlignment(), (int32)VAlign_Bottom);
			TestTrue(TEXT("child copy padding"), CopyLabelSlot->GetPadding() == FMargin(5.0f));
			TestTrue(TEXT("child copy slot points at the copy"),
				CopyLabelSlot->Content == CopyLabel && CopyLabelSlot->Parent == Copy);
		}

		TestTrue(TEXT("source child keeps its slot"), Label->Slot == LabelSlot && LabelSlot->Parent == Row);
		TestEqual(TEXT("source child count"), Row->GetChildrenCount(), 1);
		TestTrue(TEXT("root copy has a GUID"), Blueprint->WidgetVariableNameToGuidMap.Contains(TEXT("Copy")));
		TestTrue(TEXT("child copy has a GUID"), Blueprint->WidgetVariableNameToGuidMap.Contains(TEXT("Copy_Label")));

		// The reported symptom: the first compile after duplicating raised an engine ensure.
		FCompilerResultsLog Recompile;
		FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::None, &Recompile);
		TestEqual(TEXT("compile after duplicate has no errors"), Recompile.NumErrors, 0);
	}

	if (GEditor != nullptr)
	{
		GEditor->ResetTransaction(FText::FromString(TEXT("Cortex UMG Duplicate Cleanup")));
	}
	CortexUMGTest::Retire(Blueprint);
	CortexUMGTest::Retire(Package);
	return true;
}
