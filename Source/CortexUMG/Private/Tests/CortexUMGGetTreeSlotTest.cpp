// umg.get_tree reports `is_variable` and a typed `slot` summary per node, built by the same helper
// as umg.get_widget so the two reads cannot drift. `names_only` nodes carry neither field.

#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexUMGCommandHandler.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/UserWidget.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Widget.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "CortexUMGTestRetire.h"

namespace
{
	FString CompactJson(const TSharedPtr<FJsonObject>& Object)
	{
		FString Text;
		if (!Object.IsValid())
		{
			return TEXT("<null>");
		}
		TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text);
		FJsonSerializer::Serialize(Object.ToSharedRef(), Writer);
		return Text;
	}

	TSharedPtr<FJsonObject> FindNode(const TSharedPtr<FJsonObject>& Node, const FString& Name)
	{
		if (!Node.IsValid())
		{
			return nullptr;
		}
		FString NodeName;
		if (Node->TryGetStringField(TEXT("name"), NodeName) && NodeName == Name)
		{
			return Node;
		}
		const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
		if (Node->TryGetArrayField(TEXT("children"), Children))
		{
			for (const TSharedPtr<FJsonValue>& Child : *Children)
			{
				if (TSharedPtr<FJsonObject> Found = FindNode(Child->AsObject(), Name))
				{
					return Found;
				}
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> FindNullChild(const TSharedPtr<FJsonObject>& Node)
	{
		if (!Node.IsValid())
		{
			return nullptr;
		}
		bool bNull = false;
		if (Node->TryGetBoolField(TEXT("null"), bNull) && bNull)
		{
			return Node;
		}
		const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
		if (Node->TryGetArrayField(TEXT("children"), Children))
		{
			for (const TSharedPtr<FJsonValue>& Child : *Children)
			{
				if (TSharedPtr<FJsonObject> Found = FindNullChild(Child->AsObject()))
				{
					return Found;
				}
			}
		}
		return nullptr;
	}

	/** Simulates a lost embedded child: the panel slot stays, its Content is null. */
	bool NullSlotContent(UWidget* Widget)
	{
		if (Widget == nullptr || Widget->Slot == nullptr)
		{
			return false;
		}
		FObjectProperty* Content = FindFProperty<FObjectProperty>(Widget->Slot->GetClass(), TEXT("Content"));
		if (Content == nullptr)
		{
			return false;
		}
		Content->SetObjectPropertyValue_InContainer(Widget->Slot, nullptr);
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGGetTreeVariableAndSlotTest,
	"Cortex.UMG.GetTreeVariableAndSlot",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGGetTreeVariableAndSlotTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = CreatePackage(*(TEXT("/Temp/CortexUMGGetTreeSlot_") +
		FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	TStrongObjectPtr<UWidgetBlueprint> Blueprint(NewObject<UWidgetBlueprint>(
		Package, TEXT("WBP_CortexGetTreeSlot"), RF_Public | RF_Standalone | RF_Transactional));
	Blueprint->ParentClass = UUserWidget::StaticClass();
	Blueprint->WidgetTree = NewObject<UWidgetTree>(Blueprint.Get(), TEXT("WidgetTree"));
	const FString AssetPath = Blueprint->GetPathName();

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"),
		MakeShared<FCortexUMGCommandHandler>());

	auto AddWidget = [&](const FString& WidgetClass, const FString& Name, const FString& ParentName)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("widget_class"), WidgetClass);
		Params->SetStringField(TEXT("name"), Name);
		if (!ParentName.IsEmpty())
		{
			Params->SetStringField(TEXT("parent_name"), ParentName);
		}
		return Router.Execute(TEXT("umg.add_widget"), Params).bSuccess;
	};

	const bool bBuilt = AddWidget(TEXT("CanvasPanel"), TEXT("RootPanel"), FString()) &&
		AddWidget(TEXT("TextBlock"), TEXT("Title"), TEXT("RootPanel")) &&
		AddWidget(TEXT("VerticalBox"), TEXT("List"), TEXT("RootPanel")) &&
		AddWidget(TEXT("Image"), TEXT("Icon"), TEXT("List"));
	if (!TestTrue(TEXT("fixture tree built"), bBuilt))
	{
		return false;
	}

	UWidget* Title = Blueprint->WidgetTree->FindWidget(TEXT("Title"));
	UWidget* Icon = Blueprint->WidgetTree->FindWidget(TEXT("Icon"));
	if (!TestNotNull(TEXT("Title widget"), Title) || !TestNotNull(TEXT("Icon widget"), Icon))
	{
		return false;
	}
	Title->bIsVariable = true;
	Icon->bIsVariable = false;
	UCanvasPanelSlot* TitleSlot = Cast<UCanvasPanelSlot>(Title->Slot);
	if (!TestNotNull(TEXT("Title canvas slot"), TitleSlot))
	{
		return false;
	}
	TitleSlot->SetAnchors(FAnchors(0.25f, 0.5f, 0.75f, 1.0f));
	TitleSlot->SetOffsets(FMargin(4.0f, 8.0f, 16.0f, 32.0f));

	TSharedPtr<FJsonObject> TreeParams = MakeShared<FJsonObject>();
	TreeParams->SetStringField(TEXT("asset_path"), AssetPath);
	const FCortexCommandResult Tree = Router.Execute(TEXT("umg.get_tree"), TreeParams);
	if (!TestTrue(TEXT("get_tree succeeds"), Tree.bSuccess && Tree.Data.IsValid()))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> Root = Tree.Data->GetObjectField(TEXT("root"));
	const TSharedPtr<FJsonObject> TitleNode = FindNode(Root, TEXT("Title"));
	const TSharedPtr<FJsonObject> ListNode = FindNode(Root, TEXT("List"));
	const TSharedPtr<FJsonObject> IconNode = FindNode(Root, TEXT("Icon"));
	if (!TestTrue(TEXT("tree nodes found"), TitleNode.IsValid() && ListNode.IsValid() && IconNode.IsValid()))
	{
		return false;
	}

	bool bFlag = false;
	TestTrue(TEXT("Title carries is_variable"), TitleNode->TryGetBoolField(TEXT("is_variable"), bFlag));
	TestTrue(TEXT("Title is a variable"), bFlag);
	bFlag = true;
	TestTrue(TEXT("Icon carries is_variable"), IconNode->TryGetBoolField(TEXT("is_variable"), bFlag));
	TestFalse(TEXT("Icon is not a variable"), bFlag);

	TestFalse(TEXT("root has no slot"), Root->HasField(TEXT("slot")));

	const TSharedPtr<FJsonObject>* TitleSlotJson = nullptr;
	const TSharedPtr<FJsonObject>* IconSlotJson = nullptr;
	TestTrue(TEXT("Title carries slot"), TitleNode->TryGetObjectField(TEXT("slot"), TitleSlotJson));
	TestTrue(TEXT("Icon carries slot"), IconNode->TryGetObjectField(TEXT("slot"), IconSlotJson));
	if (TitleSlotJson && IconSlotJson)
	{
		FString SlotType;
		TestTrue(TEXT("Title slot declares type"), (*TitleSlotJson)->TryGetStringField(TEXT("type"), SlotType));
		TestEqual(TEXT("Title slot type"), SlotType, FString(TEXT("CanvasPanelSlot")));
		TestTrue(TEXT("Icon slot declares type"), (*IconSlotJson)->TryGetStringField(TEXT("type"), SlotType));
		TestEqual(TEXT("Icon slot type"), SlotType, FString(TEXT("VerticalBoxSlot")));

		// The canvas summary is the very object get_widget returns.
		TSharedPtr<FJsonObject> WidgetParams = MakeShared<FJsonObject>();
		WidgetParams->SetStringField(TEXT("asset_path"), AssetPath);
		WidgetParams->SetStringField(TEXT("widget_name"), TEXT("Title"));
		const FCortexCommandResult WidgetResult = Router.Execute(TEXT("umg.get_widget"), WidgetParams);
		const TSharedPtr<FJsonObject>* WidgetSlotJson = nullptr;
		if (TestTrue(TEXT("get_widget returns slot"),
			WidgetResult.bSuccess && WidgetResult.Data->TryGetObjectField(TEXT("slot"), WidgetSlotJson)))
		{
			TestEqual(TEXT("anchors match get_widget"),
				CompactJson((*TitleSlotJson)->GetObjectField(TEXT("anchors"))),
				CompactJson((*WidgetSlotJson)->GetObjectField(TEXT("anchors"))));
			TestEqual(TEXT("offsets match get_widget"),
				CompactJson((*TitleSlotJson)->GetObjectField(TEXT("offsets"))),
				CompactJson((*WidgetSlotJson)->GetObjectField(TEXT("offsets"))));
			TestEqual(TEXT("whole slot summary matches get_widget"),
				CompactJson(*TitleSlotJson), CompactJson(*WidgetSlotJson));
		}
		const TSharedPtr<FJsonObject>* Anchors = nullptr;
		TestTrue(TEXT("anchors reflect the fixture value"),
			(*TitleSlotJson)->TryGetObjectField(TEXT("anchors"), Anchors));
		if (Anchors)
		{
			double MinX = -1.0;
			(*Anchors)->GetObjectField(TEXT("min"))->TryGetNumberField(TEXT("x"), MinX);
			TestEqual(TEXT("anchor min.x"), MinX, 0.25);
		}
	}

	// names_only keeps hierarchy and names only.
	TreeParams->SetBoolField(TEXT("names_only"), true);
	const FCortexCommandResult Names = Router.Execute(TEXT("umg.get_tree"), TreeParams);
	if (TestTrue(TEXT("names_only get_tree succeeds"), Names.bSuccess && Names.Data.IsValid()))
	{
		const TSharedPtr<FJsonObject> NamesTitle =
			FindNode(Names.Data->GetObjectField(TEXT("root")), TEXT("Title"));
		if (TestTrue(TEXT("names_only Title found"), NamesTitle.IsValid()))
		{
			TestFalse(TEXT("names_only drops is_variable"), NamesTitle->HasField(TEXT("is_variable")));
			TestFalse(TEXT("names_only drops slot"), NamesTitle->HasField(TEXT("slot")));
		}
	}

	ResetLoaders(Package);
	Package->ClearDirtyFlag();
	Blueprint->ClearFlags(RF_Standalone);
	CortexUMGTest::Retire(Blueprint);
	CortexUMGTest::Retire(Package);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGGetTreeNullChildTest,
	"Cortex.UMG.GetTree.NullChild",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGGetTreeNullChildTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = CreatePackage(*(TEXT("/Temp/CortexUMGGetTreeNull_") +
		FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	TStrongObjectPtr<UWidgetBlueprint> Blueprint(NewObject<UWidgetBlueprint>(
		Package, TEXT("WBP_CortexGetTreeNull"), RF_Public | RF_Standalone | RF_Transactional));
	Blueprint->ParentClass = UUserWidget::StaticClass();
	Blueprint->WidgetTree = NewObject<UWidgetTree>(Blueprint.Get(), TEXT("WidgetTree"));
	const FString AssetPath = Blueprint->GetPathName();

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"),
		MakeShared<FCortexUMGCommandHandler>());

	auto AddWidget = [&](const FString& WidgetClass, const FString& Name, const FString& ParentName)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("widget_class"), WidgetClass);
		Params->SetStringField(TEXT("name"), Name);
		if (!ParentName.IsEmpty())
		{
			Params->SetStringField(TEXT("parent_name"), ParentName);
		}
		return Router.Execute(TEXT("umg.add_widget"), Params).bSuccess;
	};

	const bool bBuilt = AddWidget(TEXT("CanvasPanel"), TEXT("RootPanel"), FString()) &&
		AddWidget(TEXT("TextBlock"), TEXT("Kept"), TEXT("RootPanel")) &&
		AddWidget(TEXT("TextBlock"), TEXT("Lost"), TEXT("RootPanel"));
	if (!TestTrue(TEXT("fixture tree built"), bBuilt))
	{
		return false;
	}
	UWidget* Lost = Blueprint->WidgetTree->FindWidget(TEXT("Lost"));
	if (!TestTrue(TEXT("Lost child exists before it is nulled"), Lost != nullptr && NullSlotContent(Lost)))
	{
		return false;
	}

	TSharedPtr<FJsonObject> TreeParams = MakeShared<FJsonObject>();
	TreeParams->SetStringField(TEXT("asset_path"), AssetPath);
	const FCortexCommandResult Tree = Router.Execute(TEXT("umg.get_tree"), TreeParams);
	if (!TestTrue(TEXT("get_tree succeeds"), Tree.bSuccess && Tree.Data.IsValid()))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> Root = Tree.Data->GetObjectField(TEXT("root"));
	double ChildCount = -1.0;
	TestTrue(TEXT("root declares child_count"), Root->TryGetNumberField(TEXT("child_count"), ChildCount));
	TestEqual(TEXT("child_count includes the null slot"), ChildCount, 2.0);
	const TSharedPtr<FJsonObject> NullChild = FindNullChild(Root);
	if (TestNotNull(TEXT("the null child is listed"), NullChild.Get()))
	{
		TestTrue(TEXT("name is JSON null"), NullChild->HasTypedField<EJson::Null>(TEXT("name")));
		double SlotIndex = -1.0;
		TestTrue(TEXT("slot_index is reported"), NullChild->TryGetNumberField(TEXT("slot_index"), SlotIndex));
		TestEqual(TEXT("slot_index is the lost child position"), SlotIndex, 1.0);
		TestFalse(TEXT("a null entry carries no class"), NullChild->HasField(TEXT("class")));
	}
	double TotalWidgets = -1.0;
	double ReturnedWidgets = -1.0;
	TestTrue(TEXT("total_widgets is reported"), Tree.Data->TryGetNumberField(TEXT("total_widgets"), TotalWidgets));
	TestTrue(TEXT("returned_widgets is reported"), Tree.Data->TryGetNumberField(TEXT("returned_widgets"), ReturnedWidgets));
	TestEqual(TEXT("total_widgets counts the null slot"), TotalWidgets, 3.0);
	TestEqual(TEXT("returned_widgets counts the null slot"), ReturnedWidgets, 3.0);
	TestTrue(TEXT("the complete tree is not cut"),
		Tree.Data->GetBoolField(TEXT("tree_complete")));

	// names_only keeps the null marker: the reader must not hide a slot just because it is empty.
	TreeParams->SetBoolField(TEXT("names_only"), true);
	const FCortexCommandResult Names = Router.Execute(TEXT("umg.get_tree"), TreeParams);
	if (TestTrue(TEXT("names_only get_tree succeeds"), Names.bSuccess && Names.Data.IsValid()))
	{
		const TSharedPtr<FJsonObject> NamesNull = FindNullChild(Names.Data->GetObjectField(TEXT("root")));
		TestNotNull(TEXT("names_only lists the null child"), NamesNull.Get());
		double NamesReturned = -1.0;
		TestTrue(TEXT("names_only returned_widgets is reported"),
			Names.Data->TryGetNumberField(TEXT("returned_widgets"), NamesReturned));
		TestEqual(TEXT("names_only returned_widgets counts the null slot"), NamesReturned, 3.0);
	}

	ResetLoaders(Package);
	Package->ClearDirtyFlag();
	Blueprint->ClearFlags(RF_Standalone);
	CortexUMGTest::Retire(Blueprint);
	CortexUMGTest::Retire(Package);
	return true;
}
