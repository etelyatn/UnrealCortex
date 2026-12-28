// #299: umg.replace_widget replaces a leaf in place, keeps the old name and the existing panel slot.

#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexUMGCommandHandler.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/UserWidget.h"
#include "Components/NamedSlot.h"
#include "Tests/CortexUMGReplaceWidgetTestTypes.h"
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
#include "CortexUMGTestRetire.h"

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

		~FFixture()
		{
			if (Blueprint.IsValid())
			{
				if (UPackage* Package = Blueprint->GetPackage())
				{
					Package->ClearDirtyFlag();
				}
				CortexUMGTest::Retire(Blueprint);
				Blueprint.Reset();
			}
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
			const TOptional<bool>& KeepVariable = TOptional<bool>())
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			Params->SetStringField(TEXT("widget_name"), WidgetName);
			Params->SetStringField(TEXT("widget_class"), ClassName);
			if (KeepVariable.IsSet())
			{
				Params->SetBoolField(TEXT("keep_variable"), KeepVariable.GetValue());
			}
			return Router.Execute(TEXT("umg.replace_widget"), Params);
		}

		void MakeVariable(const FString& WidgetName)
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			Params->SetStringField(TEXT("widget_name"), WidgetName);
			Params->SetBoolField(TEXT("is_variable"), true);
			Router.Execute(TEXT("umg.set_widget_variable"), Params);
		}

		bool Compile(const TCHAR* What) const
		{
			FCompilerResultsLog Results;
			FKismetEditorUtilities::CompileBlueprint(
				Blueprint.Get(), EBlueprintCompileOptions::None, &Results);
			return Test.TestEqual(What, Results.NumErrors, 0);
		}

		UWidget* Find(const FString& Name) const
		{
			return Blueprint.IsValid() ? Blueprint->WidgetTree->FindWidget(FName(*Name)) : nullptr;
		}

		FGuid FindVariableGuid(const FString& Name, bool& bOutFound) const
		{
			FGuid Guid;
			bOutFound = Blueprint.IsValid()
				&& Blueprint->WidgetVariableNameToGuidMap.RemoveAndCopyValue(FName(*Name), Guid);
			if (bOutFound)
			{
				Blueprint->WidgetVariableNameToGuidMap.Add(FName(*Name), Guid);
			}
			return Guid;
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
	Fixture.MakeVariable(TEXT("Background"));
	bool bHadGuid = false;
	const FGuid OriginalGuid = Fixture.FindVariableGuid(TEXT("Background"), bHadGuid);
	UWidget* Original = Fixture.Find(TEXT("Background"));

	const FCortexCommandResult Result = Fixture.Replace(TEXT("Background"), TEXT("Image"));
	if (!TestTrue(FString::Printf(TEXT("replace succeeds: [%s] %s"), *Result.ErrorCode, *Result.ErrorMessage),
		Result.bSuccess && Result.Data.IsValid()))
	{
		return false;
	}

	TestTrue(TEXT("response reports replaced"), Result.Data->GetBoolField(TEXT("replaced")));
	TestEqual(TEXT("the old name is reported"), Result.Data->GetStringField(TEXT("widget_name")), FString(TEXT("Background")));
	TestEqual(TEXT("the inherited name is reported"), Result.Data->GetStringField(TEXT("name")), FString(TEXT("Background")));
	TestEqual(TEXT("actual name"), Result.Data->GetStringField(TEXT("actual_name")), FString(TEXT("Background")));
	TestEqual(TEXT("class"), Result.Data->GetStringField(TEXT("class")), FString(TEXT("Image")));
	TestEqual(TEXT("parent"), Result.Data->GetStringField(TEXT("parent")), FString(TEXT("Root")));
	TestEqual(TEXT("slot index"), Result.Data->GetIntegerField(TEXT("slot_index")), 0);
	TestTrue(TEXT("variable flag is preserved by default"), Result.Data->GetBoolField(TEXT("is_variable")));

	UWidget* Replacement = Fixture.Find(TEXT("Background"));
	TestNotNull(TEXT("replacement keeps the name"), Replacement);
	TestTrue(TEXT("replacement is an Image"), Replacement && Replacement->IsA<UImage>());
	TestNotEqual(TEXT("replacement is a new object"), Replacement, Original);
	TestEqual(TEXT("the old object moved to transient"),
		static_cast<UObject*>(Original ? Original->GetOutermost() : nullptr),
		static_cast<UObject*>(GetTransientPackage()));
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

	bool bHasGuid = false;
	const FGuid ReplacementGuid = Fixture.FindVariableGuid(TEXT("Background"), bHasGuid);
	TestTrue(TEXT("the fixture had a variable GUID"), bHadGuid);
	TestTrue(TEXT("the replacement inherited the identity entry"), bHasGuid);
	TestEqual(TEXT("the same variable GUID is retained"), ReplacementGuid, OriginalGuid);
	TestTrue(TEXT("the widget compiles after the replacement"), Fixture.Compile(TEXT("replace compiles without errors")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGReplaceWidgetRootTest,
	"Cortex.UMG.ReplaceWidget.Root",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGReplaceWidgetRootTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue299ReplaceWidget;
	FFixture Fixture(*this);
	if (!TestTrue(TEXT("root"), Fixture.Run(TEXT("add_widget"),
		{{TEXT("widget_class"), TEXT("CanvasPanel")}, {TEXT("name"), TEXT("Root")}}).bSuccess))
	{
		return false;
	}
	const FCortexCommandResult Result = Fixture.Replace(TEXT("Root"), TEXT("Overlay"));
	if (!TestTrue(TEXT("root replacement succeeds"), Result.bSuccess && Result.Data.IsValid()))
	{
		return false;
	}
	TestEqual(TEXT("parent is empty for a root"), Result.Data->GetStringField(TEXT("parent")), FString());
	TestTrue(TEXT("root has no slot index"), Result.Data->HasTypedField<EJson::Null>(TEXT("slot_index")));
	TestTrue(TEXT("root has no slot summary"), Result.Data->HasTypedField<EJson::Null>(TEXT("slot")));
	TestTrue(TEXT("root has no slot properties"), Result.Data->HasTypedField<EJson::Null>(TEXT("slot_properties")));
	UWidget* Replacement = Fixture.Blueprint->WidgetTree->RootWidget;
	TestTrue(TEXT("the root is the replacement"), Replacement && Replacement->IsA<UOverlay>());
	TestEqual(TEXT("the root name is kept"), Replacement ? Replacement->GetName() : FString(), FString(TEXT("Root")));
	TestTrue(TEXT("the widget compiles after the root replacement"), Fixture.Compile(TEXT("root replace compiles")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGReplaceWidgetKeepVariableTest,
	"Cortex.UMG.ReplaceWidget.KeepVariable",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGReplaceWidgetKeepVariableTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue299ReplaceWidget;
	FFixture Fixture(*this);
	if (!TestTrue(TEXT("fixture builds"), BuildOverlayWithBackground(Fixture)))
	{
		return false;
	}

	// A non-variable leaf becomes a variable on request; the compiler identity entry must exist either way.
	const FCortexCommandResult AsVariable = Fixture.Replace(TEXT("Background"), TEXT("Image"), true);
	if (TestTrue(TEXT("replace with keep_variable=true succeeds"), AsVariable.bSuccess && AsVariable.Data.IsValid()))
	{
		TestTrue(TEXT("response reports the variable flag"), AsVariable.Data->GetBoolField(TEXT("is_variable")));
	}
	UWidget* FirstReplacement = Fixture.Find(TEXT("Background"));
	TestTrue(TEXT("the replacement is a variable"), FirstReplacement && FirstReplacement->bIsVariable);
	TestTrue(TEXT("the variable has an identity entry"),
		Fixture.Blueprint->WidgetVariableNameToGuidMap.Contains(TEXT("Background")));
	TestTrue(TEXT("compiles as a variable"), Fixture.Compile(TEXT("variable replace compiles")));

	// Turning the flag off keeps the identity entry the compiler checks for every source widget.
	const FCortexCommandResult AsPlain = Fixture.Replace(TEXT("Background"), TEXT("TextBlock"), false);
	if (TestTrue(TEXT("replace with keep_variable=false succeeds"), AsPlain.bSuccess && AsPlain.Data.IsValid()))
	{
		TestFalse(TEXT("response reports the cleared variable flag"), AsPlain.Data->GetBoolField(TEXT("is_variable")));
	}
	UWidget* SecondReplacement = Fixture.Find(TEXT("Background"));
	TestTrue(TEXT("the replacement is not a variable"), SecondReplacement && !SecondReplacement->bIsVariable);
	TestTrue(TEXT("the compiler identity entry remains"),
		Fixture.Blueprint->WidgetVariableNameToGuidMap.Contains(TEXT("Background")));
	TestTrue(TEXT("compiles as a plain widget"), Fixture.Compile(TEXT("plain replace compiles")));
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
		{{TEXT("widget_class"), TEXT("Overlay")}, {TEXT("name"), TEXT("Root")}}).bSuccess);
	UOverlay* Root = Cast<UOverlay>(Fixture.Blueprint->WidgetTree->RootWidget);
	if (!TestNotNull(TEXT("root panel"), Root))
	{
		return false;
	}

	// A panel child is a subtree and must be refused.
	TestTrue(TEXT("child"), Fixture.Run(TEXT("add_widget"),
		{{TEXT("widget_class"), TEXT("VerticalBox")}, {TEXT("name"), TEXT("Box")},
		 {TEXT("parent_name"), TEXT("Root")}}).bSuccess);
	TestTrue(TEXT("grandchild"), Fixture.Run(TEXT("add_widget"),
		{{TEXT("widget_class"), TEXT("TextBlock")}, {TEXT("name"), TEXT("Label")},
		 {TEXT("parent_name"), TEXT("Box")}}).bSuccess);
	UWidget* Box = Fixture.Find(TEXT("Box"));
	UWidget* Label = Fixture.Find(TEXT("Label"));
	const FCortexCommandResult WithChildren = Fixture.Replace(TEXT("Box"), TEXT("Image"));
	TestFalse(TEXT("replacing a panel with children is refused"), WithChildren.bSuccess);
	TestEqual(TEXT("the refusal is INVALID_OPERATION"), WithChildren.ErrorCode,
		FString(CortexErrorCodes::InvalidOperation));
	TestTrue(TEXT("the refusal names the children"), WithChildren.ErrorMessage.Contains(TEXT("1 child")));
	TestEqual(TEXT("the panel is untouched"), Fixture.Find(TEXT("Box")), Box);
	TestEqual(TEXT("its child is untouched"), Fixture.Find(TEXT("Label")), Label);

	// Named-slot content on a user-widget instance is also tree content, not a leaf.
	UCortexUMGTestNamedSlotHost* Host = NewObject<UCortexUMGTestNamedSlotHost>(
		Fixture.Blueprint->WidgetTree, TEXT("Host"), RF_Transactional);
	Host->WidgetTree = NewObject<UWidgetTree>(Host, TEXT("HostTree"));
	UNamedSlot* NamedSlot = Host->WidgetTree->ConstructWidget<UNamedSlot>(
		UNamedSlot::StaticClass(), TEXT("Body"));
	Host->WidgetTree->RootWidget = NamedSlot;
	UTextBlock* BodyText = Host->WidgetTree->ConstructWidget<UTextBlock>(
		UTextBlock::StaticClass(), TEXT("BodyText"));
	NamedSlot->AddChild(BodyText);
	Host->SetContentForSlot(TEXT("Body"), BodyText);
	Root->AddChild(Host);
	const FCortexCommandResult WithNamedSlot = Fixture.Replace(TEXT("Host"), TEXT("Image"));
	TestFalse(TEXT("replacing a widget with named-slot content is refused"), WithNamedSlot.bSuccess);
	TestEqual(TEXT("the named-slot refusal is INVALID_OPERATION"), WithNamedSlot.ErrorCode,
		FString(CortexErrorCodes::InvalidOperation));
	TestTrue(TEXT("the named-slot refusal names the content"), WithNamedSlot.ErrorMessage.Contains(TEXT("child")));
	TestEqual(TEXT("the host is untouched"), Fixture.Find(TEXT("Host")), static_cast<UWidget*>(Host));

	const FCortexCommandResult Missing = Fixture.Replace(TEXT("NoSuchWidget"), TEXT("Image"));
	TestFalse(TEXT("an unknown widget is refused"), Missing.bSuccess);

	const FCortexCommandResult BadClass = Fixture.Replace(TEXT("Label"), TEXT("NotAWidgetClass"));
	TestFalse(TEXT("an unknown class is refused"), BadClass.bSuccess);

	// The replacement inherits the old name; a rename is umg.rename_widget's job, not a replace option.
	TSharedPtr<FJsonObject> RenameParams = MakeShared<FJsonObject>();
	RenameParams->SetStringField(TEXT("asset_path"), Fixture.AssetPath);
	RenameParams->SetStringField(TEXT("widget_name"), TEXT("Label"));
	RenameParams->SetStringField(TEXT("widget_class"), TEXT("Image"));
	RenameParams->SetStringField(TEXT("name"), TEXT("Renamed"));
	const FCortexCommandResult ExplicitName = Fixture.Router.Execute(TEXT("umg.replace_widget"), RenameParams);
	TestFalse(TEXT("a name parameter is not part of replace_widget"), ExplicitName.bSuccess);
	TestEqual(TEXT("... as an unknown param"), ExplicitName.ErrorCode,
		FString(CortexErrorCodes::InvalidField));
	TestEqual(TEXT("the widget is untouched"), Fixture.Find(TEXT("Label")), Label);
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
	Fixture.MakeVariable(TEXT("Background"));
	// Native post-undo fixup dereferences the generated class, so a transient fixture must compile once.
	if (!Fixture.Compile(TEXT("the fixture compiles before undo")))
	{
		return false;
	}
	bool bHadGuid = false;
	const FGuid OriginalGuid = Fixture.FindVariableGuid(TEXT("Background"), bHadGuid);
	UWidget* Original = Fixture.Find(TEXT("Background"));
	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex UMG Replace Setup")));

	const FCortexCommandResult Result = Fixture.Replace(TEXT("Background"), TEXT("Image"));
	if (!TestTrue(TEXT("replace succeeds"), Result.bSuccess && Result.Data.IsValid()))
	{
		return false;
	}
	TestEqual(TEXT("the replace is its own transaction step"),
		GEditor->Trans->GetUndoContext(true).Title.ToString(), FString(TEXT("Cortex: Replace Widget Background")));
	UWidget* Replacement = Fixture.Find(TEXT("Background"));
	TestTrue(TEXT("the replacement is an Image"), Replacement && Replacement->IsA<UImage>());
	TestNotEqual(TEXT("the replacement is a new object"), Replacement, Original);
	TestTrue(TEXT("the replacement compiles"), Fixture.Compile(TEXT("replace compiles before undo")));

	TestTrue(TEXT("undo replace"), GEditor->UndoTransaction());
	TestEqual(TEXT("undo restores the old object"), Fixture.Find(TEXT("Background")), Original);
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
	bool bUndoGuidFound = false;
	TestEqual(TEXT("undo restores the variable GUID"),
		Fixture.FindVariableGuid(TEXT("Background"), bUndoGuidFound), OriginalGuid);
	TestTrue(TEXT("undo keeps the identity entry"), bUndoGuidFound);
	TestTrue(TEXT("the restored state compiles"), Fixture.Compile(TEXT("replace compiles after undo")));

	TestTrue(TEXT("redo replace"), GEditor->RedoTransaction());
	UWidget* Redone = Fixture.Find(TEXT("Background"));
	TestTrue(TEXT("redo restores the replacement"), Redone && Redone->IsA<UImage>());
	UOverlaySlot* RedoneSlot = Redone ? Cast<UOverlaySlot>(Redone->Slot) : nullptr;
	if (TestNotNull(TEXT("redo keeps the slot"), RedoneSlot))
	{
		TestEqual(TEXT("redo keeps horizontal alignment"), RedoneSlot->GetHorizontalAlignment(), HAlign_Fill);
		TestEqual(TEXT("redo keeps vertical alignment"), RedoneSlot->GetVerticalAlignment(), VAlign_Fill);
	}
	bool bRedoGuidFound = false;
	TestEqual(TEXT("redo keeps the variable GUID"),
		Fixture.FindVariableGuid(TEXT("Background"), bRedoGuidFound), OriginalGuid);
	TestTrue(TEXT("redo keeps the identity entry"), bRedoGuidFound);
	TestTrue(TEXT("the redone replacement compiles"), Fixture.Compile(TEXT("replace compiles after redo")));
	return true;
}
