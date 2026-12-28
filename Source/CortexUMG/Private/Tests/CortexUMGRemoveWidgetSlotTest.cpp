// #299: umg.remove_widget reports the removed slot (index, parent, layout) so a caller can restore it.

#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexUMGCommandHandler.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/UserWidget.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "CortexUMGTestRetire.h"

namespace CortexIssue299RemoveWidgetSlot
{
	struct FFixture
	{
		FAutomationTestBase& Test;
		TStrongObjectPtr<UWidgetBlueprint> Blueprint;
		FCortexCommandRouter Router;
		FString AssetPath;

		explicit FFixture(FAutomationTestBase& InTest)
			: Test(InTest)
		{
			UPackage* Package = CreatePackage(*(TEXT("/Temp/CortexUMGRemoveWidgetSlot_") +
				FGuid::NewGuid().ToString(EGuidFormats::Digits)));
			UWidgetBlueprint* WBP = NewObject<UWidgetBlueprint>(
				Package, TEXT("WBP_RemoveWidgetSlot"), RF_Public | RF_Standalone | RF_Transactional);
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

		FCortexCommandResult AddWithSlot(const FString& ClassName, const FString& Name,
			const TSharedPtr<FJsonObject>& Slot)
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			Params->SetStringField(TEXT("widget_class"), ClassName);
			Params->SetStringField(TEXT("name"), Name);
			Params->SetStringField(TEXT("parent_name"), TEXT("Root"));
			Params->SetObjectField(TEXT("slot"), Slot);
			return Router.Execute(TEXT("umg.add_widget"), Params);
		}

		UWidget* Find(const FString& Name) const
		{
			return Blueprint.IsValid() ? Blueprint->WidgetTree->FindWidget(FName(*Name)) : nullptr;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGRemoveWidgetSlotCanvasRoundTripTest,
	"Cortex.UMG.RemoveWidget.SlotReportCanvasRoundTrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGRemoveWidgetSlotCanvasRoundTripTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue299RemoveWidgetSlot;
	FFixture Fixture(*this);
	if (!TestTrue(TEXT("root"), Fixture.Run(TEXT("add_widget"),
		{{TEXT("widget_class"), TEXT("CanvasPanel")}, {TEXT("name"), TEXT("Root")}}).bSuccess))
	{
		return false;
	}
	if (!TestTrue(TEXT("child"), Fixture.Run(TEXT("add_widget"),
		{{TEXT("widget_class"), TEXT("TextBlock")}, {TEXT("name"), TEXT("Child")},
		 {TEXT("parent_name"), TEXT("Root")}}).bSuccess))
	{
		return false;
	}
	UWidget* Child = Fixture.Find(TEXT("Child"));
	UCanvasPanelSlot* Slot = Child ? Cast<UCanvasPanelSlot>(Child->Slot) : nullptr;
	if (!TestNotNull(TEXT("canvas slot"), Slot))
	{
		return false;
	}
	Slot->SetAnchors(FAnchors(0.25f, 0.5f, 0.75f, 1.0f));
	Slot->SetOffsets(FMargin(4.0f, 8.0f, 16.0f, 32.0f));
	Slot->SetAlignment(FVector2D(0.5f, 0.25f));
	Slot->SetZOrder(7);
	Slot->SetAutoSize(false);

	const FCortexCommandResult Removed = Fixture.Run(TEXT("remove_widget"), {{TEXT("widget_name"), TEXT("Child")}});
	if (!TestTrue(FString::Printf(TEXT("remove succeeds: [%s] %s"), *Removed.ErrorCode, *Removed.ErrorMessage),
		Removed.bSuccess && Removed.Data.IsValid()))
	{
		return false;
	}
	TestNull(TEXT("the child is gone"), Fixture.Find(TEXT("Child")));
	TestEqual(TEXT("parent is reported"), Removed.Data->GetStringField(TEXT("parent")), FString(TEXT("Root")));
	TestEqual(TEXT("slot_index is reported"), Removed.Data->GetIntegerField(TEXT("slot_index")), 0);

	const TSharedPtr<FJsonObject>* Summary = nullptr;
	if (TestTrue(TEXT("slot summary is reported"),
		Removed.Data->TryGetObjectField(TEXT("slot"), Summary) && Summary->IsValid()))
	{
		TestEqual(TEXT("summary type"), (*Summary)->GetStringField(TEXT("type")), FString(TEXT("CanvasPanelSlot")));
		TestEqual(TEXT("summary z order"), (*Summary)->GetIntegerField(TEXT("z_order")), 7);
		const TSharedPtr<FJsonObject>* Anchors = nullptr;
		if (TestTrue(TEXT("summary anchors"), (*Summary)->TryGetObjectField(TEXT("anchors"), Anchors) && Anchors->IsValid()))
		{
			TestEqual(TEXT("anchor min.x"), (*Anchors)->GetObjectField(TEXT("min"))->GetNumberField(TEXT("x")), 0.25);
		}
	}
	const TSharedPtr<FJsonObject>* Properties = nullptr;
	if (!TestTrue(TEXT("full slot properties are reported"),
		Removed.Data->TryGetObjectField(TEXT("slot_properties"), Properties) && Properties->IsValid()))
	{
		return false;
	}
	TestEqual(TEXT("ZOrder is preserved in the snapshot"), (*Properties)->GetIntegerField(TEXT("ZOrder")), 7);
	const TSharedPtr<FJsonObject>* Layout = nullptr;
	TestTrue(TEXT("LayoutData is in the snapshot"),
		(*Properties)->TryGetObjectField(TEXT("LayoutData"), Layout) && Layout->IsValid());
	if (Layout)
	{
		const TSharedPtr<FJsonObject>* SerializedAnchors = nullptr;
		if (TestTrue(TEXT("anchors are in the snapshot"),
			(*Layout)
				->TryGetObjectField(TEXT("Anchors"), SerializedAnchors) && SerializedAnchors->IsValid()))
		{
			TestEqual(TEXT("snapshot anchor min.x"),
				(*SerializedAnchors)->GetObjectField(TEXT("Minimum"))->GetNumberField(TEXT("X")), 0.25);
		}
	}

	// The reported snapshot restores the layout on a different widget class.
	const FCortexCommandResult Restored = Fixture.AddWithSlot(TEXT("Image"), TEXT("Restored"), *Properties);
	if (!TestTrue(FString::Printf(TEXT("re-add with the reported slot succeeds: [%s] %s"), *Restored.ErrorCode,
		*Restored.ErrorMessage), Restored.bSuccess))
	{
		return false;
	}
	UWidget* RestoredWidget = Fixture.Find(TEXT("Restored"));
	UCanvasPanelSlot* RestoredSlot = RestoredWidget ? Cast<UCanvasPanelSlot>(RestoredWidget->Slot) : nullptr;
	if (TestNotNull(TEXT("the restored slot exists"), RestoredSlot))
	{
		TestEqual(TEXT("restored anchors"), RestoredSlot->GetAnchors(), FAnchors(0.25f, 0.5f, 0.75f, 1.0f));
		TestEqual(TEXT("restored offsets"), RestoredSlot->GetOffsets(), FMargin(4.0f, 8.0f, 16.0f, 32.0f));
		TestEqual(TEXT("restored alignment"), RestoredSlot->GetAlignment(), FVector2D(0.5f, 0.25f));
		TestEqual(TEXT("restored z order"), RestoredSlot->GetZOrder(), 7);
		TestFalse(TEXT("restored auto size"), RestoredSlot->GetAutoSize());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGRemoveWidgetSlotOverlayReportTest,
	"Cortex.UMG.RemoveWidget.SlotReportOverlay",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGRemoveWidgetSlotOverlayReportTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue299RemoveWidgetSlot;
	FFixture Fixture(*this);
	if (!TestTrue(TEXT("root"), Fixture.Run(TEXT("add_widget"),
		{{TEXT("widget_class"), TEXT("Overlay")}, {TEXT("name"), TEXT("Root")}}).bSuccess))
	{
		return false;
	}
	if (!TestTrue(TEXT("child"), Fixture.Run(TEXT("add_widget"),
		{{TEXT("widget_class"), TEXT("TextBlock")}, {TEXT("name"), TEXT("Child")},
		 {TEXT("parent_name"), TEXT("Root")}}).bSuccess))
	{
		return false;
	}
	UWidget* Child = Fixture.Find(TEXT("Child"));
	UOverlaySlot* Slot = Child ? Cast<UOverlaySlot>(Child->Slot) : nullptr;
	if (!TestNotNull(TEXT("overlay slot"), Slot))
	{
		return false;
	}
	Slot->SetHorizontalAlignment(HAlign_Fill);
	Slot->SetVerticalAlignment(VAlign_Fill);
	Slot->SetPadding(FMargin(4.0f, 6.0f, 8.0f, 10.0f));

	const FCortexCommandResult Removed = Fixture.Run(TEXT("remove_widget"), {{TEXT("widget_name"), TEXT("Child")}});
	if (!TestTrue(TEXT("remove succeeds"), Removed.bSuccess && Removed.Data.IsValid()))
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* Summary = nullptr;
	if (TestTrue(TEXT("slot summary"),
		Removed.Data->TryGetObjectField(TEXT("slot"), Summary) && Summary->IsValid()))
	{
		TestEqual(TEXT("summary horizontal alignment"),
			(*Summary)->GetStringField(TEXT("horizontal_alignment")), FString(TEXT("HAlign_Fill")));
		TestEqual(TEXT("summary vertical alignment"),
			(*Summary)->GetStringField(TEXT("vertical_alignment")), FString(TEXT("VAlign_Fill")));
		TestEqual(TEXT("summary padding left"),
			(*Summary)->GetObjectField(TEXT("padding"))->GetNumberField(TEXT("left")), 4.0);
	}
	const TSharedPtr<FJsonObject>* Properties = nullptr;
	if (TestTrue(TEXT("full slot properties"),
		Removed.Data->TryGetObjectField(TEXT("slot_properties"), Properties) && Properties->IsValid()))
	{
		TestEqual(TEXT("snapshot horizontal alignment"),
			(*Properties)->GetStringField(TEXT("HorizontalAlignment")), FString(TEXT("HAlign_Fill")));
	}

	// Removing the root reports no slot.
	const FCortexCommandResult RootRemoved = Fixture.Run(TEXT("remove_widget"), {{TEXT("widget_name"), TEXT("Root")}});
	if (TestTrue(TEXT("root removal succeeds"), RootRemoved.bSuccess && RootRemoved.Data.IsValid()))
	{
		TestEqual(TEXT("root has no parent"), RootRemoved.Data->GetStringField(TEXT("parent")), FString());
		TestTrue(TEXT("root slot is null"), RootRemoved.Data->HasTypedField<EJson::Null>(TEXT("slot")));
		TestTrue(TEXT("root slot_index is null"),
			RootRemoved.Data->HasTypedField<EJson::Null>(TEXT("slot_index")));
		TestTrue(TEXT("root slot_properties is null"),
			RootRemoved.Data->HasTypedField<EJson::Null>(TEXT("slot_properties")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGRemoveWidgetSlotBoxSizeRoundTripTest,
	"Cortex.UMG.RemoveWidget.SlotReportBoxSize",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGRemoveWidgetSlotBoxSizeRoundTripTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue299RemoveWidgetSlot;
	FFixture Fixture(*this);
	if (!TestTrue(TEXT("root"), Fixture.Run(TEXT("add_widget"),
		{{TEXT("widget_class"), TEXT("VerticalBox")}, {TEXT("name"), TEXT("Root")}}).bSuccess))
	{
		return false;
	}
	if (!TestTrue(TEXT("child"), Fixture.Run(TEXT("add_widget"),
		{{TEXT("widget_class"), TEXT("TextBlock")}, {TEXT("name"), TEXT("Child")},
		 {TEXT("parent_name"), TEXT("Root")}}).bSuccess))
	{
		return false;
	}
	UWidget* Child = Fixture.Find(TEXT("Child"));
	UVerticalBoxSlot* Slot = Child ? Cast<UVerticalBoxSlot>(Child->Slot) : nullptr;
	if (!TestNotNull(TEXT("vertical box slot"), Slot))
	{
		return false;
	}
	FSlateChildSize Size;
	Size.Value = 2.0f;
	Size.SizeRule = ESlateSizeRule::Fill;
	Slot->SetSize(Size);
	Slot->SetPadding(FMargin(3.0f, 4.0f, 5.0f, 6.0f));

	const FCortexCommandResult Removed = Fixture.Run(TEXT("remove_widget"), {{TEXT("widget_name"), TEXT("Child")}});
	if (!TestTrue(TEXT("remove succeeds"), Removed.bSuccess && Removed.Data.IsValid()))
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* Summary = nullptr;
	if (TestTrue(TEXT("slot summary"),
		Removed.Data->TryGetObjectField(TEXT("slot"), Summary) && Summary->IsValid()))
	{
		const TSharedPtr<FJsonObject>* SizeJson = nullptr;
		if (TestTrue(TEXT("summary size"),
			(*Summary)->TryGetObjectField(TEXT("size"), SizeJson) && SizeJson->IsValid()))
		{
			TestEqual(TEXT("summary size rule"), (*SizeJson)->GetStringField(TEXT("SizeRule")), FString(TEXT("Fill")));
			TestEqual(TEXT("summary size value"), (*SizeJson)->GetNumberField(TEXT("Value")), 2.0);
		}
	}
	const TSharedPtr<FJsonObject>* Properties = nullptr;
	if (!TestTrue(TEXT("full slot properties"),
		Removed.Data->TryGetObjectField(TEXT("slot_properties"), Properties) && Properties->IsValid()))
	{
		return false;
	}
	const FCortexCommandResult Restored = Fixture.AddWithSlot(TEXT("Image"), TEXT("Restored"), *Properties);
	if (!TestTrue(TEXT("re-add with the reported box slot succeeds"), Restored.bSuccess))
	{
		return false;
	}
	UWidget* RestoredWidget = Fixture.Find(TEXT("Restored"));
	UVerticalBoxSlot* RestoredSlot = RestoredWidget ? Cast<UVerticalBoxSlot>(RestoredWidget->Slot) : nullptr;
	if (TestNotNull(TEXT("restored box slot"), RestoredSlot))
	{
		TestEqual(TEXT("restored size rule"), RestoredSlot->GetSize().SizeRule, ESlateSizeRule::Fill);
		TestEqual(TEXT("restored size value"), RestoredSlot->GetSize().Value, 2.0f);
		TestEqual(TEXT("restored padding"), RestoredSlot->GetPadding(), FMargin(3.0f, 4.0f, 5.0f, 6.0f));
	}
	return true;
}
