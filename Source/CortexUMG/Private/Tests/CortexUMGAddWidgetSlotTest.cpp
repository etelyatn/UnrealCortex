// #299: umg.add_widget applies slot layout properties in the same call; refused maps leave no widget.

#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexUMGCommandHandler.h"
#include "CortexTypes.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/UserWidget.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "CortexUMGTestRetire.h"

namespace CortexIssue299AddWidgetSlot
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
			UPackage* Package = CreatePackage(*(TEXT("/Temp/CortexUMGAddWidgetSlot_") +
				FGuid::NewGuid().ToString(EGuidFormats::Digits)));
			UWidgetBlueprint* WBP = NewObject<UWidgetBlueprint>(
				Package, TEXT("WBP_AddWidgetSlot"), RF_Public | RF_Standalone | RF_Transactional);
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
		FCortexCommandResult Add(const FString& ClassName, const FString& Name,
			const FString& Parent = FString(), const TSharedPtr<FJsonObject>& Slot = nullptr)
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			Params->SetStringField(TEXT("widget_class"), ClassName);
			Params->SetStringField(TEXT("name"), Name);
			if (!Parent.IsEmpty())
			{
				Params->SetStringField(TEXT("parent_name"), Parent);
			}
			if (Slot.IsValid())
			{
				Params->SetObjectField(TEXT("slot"), Slot);
			}
			return Router.Execute(TEXT("umg.add_widget"), Params);
		}

		UWidget* Find(const FString& Name) const
		{
			return Blueprint.IsValid() ? Blueprint->WidgetTree->FindWidget(FName(*Name)) : nullptr;
		}
	};

	TSharedPtr<FJsonObject> FillOverlaySlot()
	{
		TSharedPtr<FJsonObject> Slot = MakeShared<FJsonObject>();
		Slot->SetStringField(TEXT("HorizontalAlignment"), TEXT("Fill"));
		Slot->SetStringField(TEXT("VerticalAlignment"), TEXT("Fill"));
		TSharedPtr<FJsonObject> Padding = MakeShared<FJsonObject>();
		Padding->SetNumberField(TEXT("Left"), 1.0);
		Padding->SetNumberField(TEXT("Top"), 2.0);
		Padding->SetNumberField(TEXT("Right"), 3.0);
		Padding->SetNumberField(TEXT("Bottom"), 4.0);
		Slot->SetObjectField(TEXT("Padding"), Padding);
		return Slot;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGAddWidgetSlotPropertiesTest,
	"Cortex.UMG.AddWidget.SlotProperties",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGAddWidgetSlotPropertiesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue299AddWidgetSlot;
	FFixture Fixture(*this);
	if (!TestTrue(TEXT("root"), Fixture.Add(TEXT("Overlay"), TEXT("Root")).bSuccess))
	{
		return false;
	}

	const FCortexCommandResult Result = Fixture.Add(TEXT("Image"), TEXT("Bg"), TEXT("Root"), FillOverlaySlot());
	if (!TestTrue(FString::Printf(TEXT("add with slot succeeds: [%s] %s"), *Result.ErrorCode, *Result.ErrorMessage),
		Result.bSuccess && Result.Data.IsValid()))
	{
		return false;
	}

	UWidget* Background = Fixture.Find(TEXT("Bg"));
	UOverlaySlot* Slot = Background ? Cast<UOverlaySlot>(Background->Slot) : nullptr;
	if (TestNotNull(TEXT("the child got an Overlay slot"), Slot))
	{
		TestEqual(TEXT("friendly Fill maps to HAlign_Fill"), Slot->GetHorizontalAlignment(), HAlign_Fill);
		TestEqual(TEXT("friendly Fill maps to VAlign_Fill"), Slot->GetVerticalAlignment(), VAlign_Fill);
		TestEqual(TEXT("padding"), Slot->GetPadding(), FMargin(1.0f, 2.0f, 3.0f, 4.0f));
	}

	const TSharedPtr<FJsonObject>* SlotSummary = nullptr;
	if (TestTrue(TEXT("response carries the slot summary"),
		Result.Data->TryGetObjectField(TEXT("slot"), SlotSummary) && SlotSummary->IsValid()))
	{
		TestEqual(TEXT("summary reports the applied alignment"),
			(*SlotSummary)->GetStringField(TEXT("horizontal_alignment")), FString(TEXT("HAlign_Fill")));
	}
	const TSharedPtr<FJsonObject>* SlotProperties = nullptr;
	if (TestTrue(TEXT("response carries slot_properties"),
		Result.Data->TryGetObjectField(TEXT("slot_properties"), SlotProperties) && SlotProperties->IsValid()))
	{
		TestEqual(TEXT("slot_properties names the applied enum"),
			(*SlotProperties)->GetStringField(TEXT("HorizontalAlignment")), FString(TEXT("HAlign_Fill")));
		const TSharedPtr<FJsonObject>* Padding = nullptr;
		if (TestTrue(TEXT("slot_properties carries Padding"),
			(*SlotProperties)->TryGetObjectField(TEXT("Padding"), Padding) && Padding->IsValid()))
		{
			TestEqual(TEXT("slot_properties padding left"), (*Padding)->GetNumberField(TEXT("Left")), 1.0);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGAddWidgetSlotRefusalsTest,
	"Cortex.UMG.AddWidget.SlotRefusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGAddWidgetSlotRefusalsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue299AddWidgetSlot;
	FFixture Fixture(*this);
	TestTrue(TEXT("root"), Fixture.Add(TEXT("Overlay"), TEXT("Root")).bSuccess);

	// A typo is refused before construction and names the accepted properties.
	TSharedPtr<FJsonObject> Typo = MakeShared<FJsonObject>();
	Typo->SetStringField(TEXT("HorizontalAlignmnet"), TEXT("Fill"));
	const FCortexCommandResult TypoResult = Fixture.Add(TEXT("Image"), TEXT("Typo"), TEXT("Root"), Typo);
	TestFalse(TEXT("an unknown slot property is refused"), TypoResult.bSuccess);
	TestEqual(TEXT("... as INVALID_FIELD"), TypoResult.ErrorCode, FString(CortexErrorCodes::InvalidField));
	TestTrue(TEXT("the refusal lists accepted properties"), TypoResult.ErrorMessage.Contains(TEXT("HorizontalAlignment")));
	TestNull(TEXT("no widget was constructed for the refused add"), Fixture.Find(TEXT("Typo")));
	TestTrue(TEXT("the refused name is reusable"),
		Fixture.Add(TEXT("TextBlock"), TEXT("Typo"), TEXT("Root")).bSuccess);

	TSharedPtr<FJsonObject> BadValue = MakeShared<FJsonObject>();
	BadValue->SetStringField(TEXT("HorizontalAlignment"), TEXT("Middle"));
	const FCortexCommandResult BadValueResult = Fixture.Add(TEXT("Image"), TEXT("BadValue"), TEXT("Root"), BadValue);
	TestFalse(TEXT("an undeclared alignment value is refused"), BadValueResult.bSuccess);
	TestEqual(TEXT("... as INVALID_PROPERTY_VALUE"), BadValueResult.ErrorCode,
		FString(CortexErrorCodes::InvalidPropertyValue));
	TestNull(TEXT("no widget was constructed for the bad value"), Fixture.Find(TEXT("BadValue")));

	TSharedPtr<FJsonObject> RootSlot = MakeShared<FJsonObject>();
	RootSlot->SetStringField(TEXT("HorizontalAlignment"), TEXT("Fill"));
	UPackage* SecondPackage = CreatePackage(*(TEXT("/Temp/CortexUMGAddWidgetSlotRoot_") +
		FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	TStrongObjectPtr<UWidgetBlueprint> Second(NewObject<UWidgetBlueprint>(
		SecondPackage, TEXT("WBP_AddWidgetSlotRoot"), RF_Public | RF_Standalone | RF_Transactional));
	Second->ParentClass = UUserWidget::StaticClass();
	Second->WidgetTree = NewObject<UWidgetTree>(Second.Get(), TEXT("WidgetTree"));
	TSharedPtr<FJsonObject> RootParams = MakeShared<FJsonObject>();
	RootParams->SetStringField(TEXT("asset_path"), Second->GetPathName());
	RootParams->SetStringField(TEXT("widget_class"), TEXT("Image"));
	RootParams->SetStringField(TEXT("name"), TEXT("RootImage"));
	RootParams->SetObjectField(TEXT("slot"), RootSlot);
	const FCortexCommandResult RootResult = Fixture.Router.Execute(TEXT("umg.add_widget"), RootParams);
	TestFalse(TEXT("slot properties without a parent are refused"), RootResult.bSuccess);
	TestEqual(TEXT("... as INVALID_FIELD"), RootResult.ErrorCode, FString(CortexErrorCodes::InvalidField));
	TestNull(TEXT("the root was not created"), Second->WidgetTree->RootWidget.Get());
	CortexUMGTest::Retire(Second);
	CortexUMGTest::Retire(SecondPackage);
	return true;
}
