#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexUMGCommandHandler.h"
#include "CortexUMGNonDefaultTestTypes.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/UserWidget.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Dom/JsonObject.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "CortexUMGTestRetire.h"

namespace
{
	TSharedPtr<FJsonObject> FindTreeNodeByName(const TSharedPtr<FJsonObject>& Node, const FString& Name)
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
				if (TSharedPtr<FJsonObject> Found = FindTreeNodeByName(Child->AsObject(), Name))
				{
					return Found;
				}
			}
		}
		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGNonDefaultPropertiesTest,
	"Cortex.UMG.NonDefaultProperties",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexUMGNonDefaultPropertiesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = CreatePackage(*(TEXT("/Temp/CortexUMGNonDefaultProps_") +
		FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	TStrongObjectPtr<UWidgetBlueprint> Blueprint(NewObject<UWidgetBlueprint>(
		Package, TEXT("WBP_NonDefaultProps"), RF_Public | RF_Standalone | RF_Transactional));
	Blueprint->ParentClass = UUserWidget::StaticClass();
	Blueprint->WidgetTree = NewObject<UWidgetTree>(Blueprint.Get(), TEXT("WidgetTree"));

	UCanvasPanel* Root = Blueprint->WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("Root"));
	Blueprint->WidgetTree->RootWidget = Root;

	// Default widget with no property changes
	UVerticalBox* DefaultBox = Blueprint->WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("DefaultBox"));
	Root->AddChild(DefaultBox);

	// SizeBox with active overrides, a zero-valued active override, and a cleared stale override
	USizeBox* SizedBox = Blueprint->WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("SizedBox"));
	SizedBox->SetWidthOverride(320.0f);
	SizedBox->SetMinDesiredHeight(48.0f);
	SizedBox->SetMaxDesiredWidth(0.0f);
	SizedBox->SetHeightOverride(999.0f);
	SizedBox->ClearHeightOverride();
	DefaultBox->AddChild(SizedBox);

	// TextBlock with WrapTextAt + AutoWrapText + Text
	UTextBlock* WrappedText = Blueprint->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("WrappedText"));
	WrappedText->SetText(FText::FromString(TEXT("Hello World")));
	WrappedText->SetAutoWrapText(true);
	WrappedText->SetWrapTextAt(250.0f);
	SizedBox->AddChild(WrappedText);

	const FString AssetPath = Blueprint->GetPathName();

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"), MakeShared<FCortexUMGCommandHandler>());

	// 1. get_widget on SizedBox reports only active overrides
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("widget_name"), TEXT("SizedBox"));
		const FCortexCommandResult Result = Router.Execute(TEXT("umg.get_widget"), Params);
		TestTrue(TEXT("get_widget SizedBox succeeds"), Result.bSuccess && Result.Data.IsValid());
		if (Result.Data.IsValid())
		{
			const TSharedPtr<FJsonObject>* Props = nullptr;
			if (TestTrue(TEXT("get_widget exposes non_default_properties"),
				Result.Data->TryGetObjectField(TEXT("non_default_properties"), Props) && Props != nullptr))
			{
				TestEqual(TEXT("WidthOverride"), (*Props)->GetNumberField(TEXT("WidthOverride")), 320.0);
				TestEqual(TEXT("MinDesiredHeight"), (*Props)->GetNumberField(TEXT("MinDesiredHeight")), 48.0);
				TestTrue(TEXT("zero-valued active MaxDesiredWidth included"), (*Props)->HasField(TEXT("MaxDesiredWidth")));
				TestEqual(TEXT("MaxDesiredWidth"), (*Props)->GetNumberField(TEXT("MaxDesiredWidth")), 0.0);
				TestFalse(TEXT("cleared stale HeightOverride excluded"), (*Props)->HasField(TEXT("HeightOverride")));
				TestFalse(TEXT("redundant bOverride_WidthOverride excluded"), (*Props)->HasField(TEXT("bOverride_WidthOverride")));
				TestFalse(TEXT("structural Slot excluded"), (*Props)->HasField(TEXT("Slot")));
				TestFalse(TEXT("bIsVariable excluded"), (*Props)->HasField(TEXT("bIsVariable")));
			}
		}
	}

	// 2. get_widget on DefaultBox has empty non_default_properties
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("widget_name"), TEXT("DefaultBox"));
		const FCortexCommandResult Result = Router.Execute(TEXT("umg.get_widget"), Params);
		TestTrue(TEXT("get_widget DefaultBox succeeds"), Result.bSuccess && Result.Data.IsValid());
		if (Result.Data.IsValid())
		{
			const TSharedPtr<FJsonObject>* Props = nullptr;
			if (TestTrue(TEXT("DefaultBox has non_default_properties object"),
				Result.Data->TryGetObjectField(TEXT("non_default_properties"), Props) && Props != nullptr))
			{
				TestEqual(TEXT("DefaultBox non_default_properties is empty"), (*Props)->Values.Num(), 0);
			}
		}
	}

	// 3. get_tree includes compact non_default_properties on SizedBox and WrappedText, omits on DefaultBox
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		const FCortexCommandResult Tree = Router.Execute(TEXT("umg.get_tree"), Params);
		TestTrue(TEXT("get_tree succeeds"), Tree.bSuccess && Tree.Data.IsValid());
		if (Tree.Data.IsValid())
		{
			const TSharedPtr<FJsonObject> RootJson = Tree.Data->GetObjectField(TEXT("root"));
			const TSharedPtr<FJsonObject> DefaultNode = FindTreeNodeByName(RootJson, TEXT("DefaultBox"));
			const TSharedPtr<FJsonObject> SizeNode = FindTreeNodeByName(RootJson, TEXT("SizedBox"));
			const TSharedPtr<FJsonObject> TextNode = FindTreeNodeByName(RootJson, TEXT("WrappedText"));

			if (TestNotNull(TEXT("DefaultBox node found"), DefaultNode.Get()))
			{
				TestFalse(TEXT("DefaultBox omits empty non_default_properties in get_tree"),
					DefaultNode->HasField(TEXT("non_default_properties")));
			}
			if (TestNotNull(TEXT("SizedBox node found"), SizeNode.Get()))
			{
				const TSharedPtr<FJsonObject>* Props = nullptr;
				if (TestTrue(TEXT("SizedBox node has non_default_properties"),
					SizeNode->TryGetObjectField(TEXT("non_default_properties"), Props) && Props != nullptr))
				{
					TestEqual(TEXT("tree WidthOverride"), (*Props)->GetNumberField(TEXT("WidthOverride")), 320.0);
					TestEqual(TEXT("tree MinDesiredHeight"), (*Props)->GetNumberField(TEXT("MinDesiredHeight")), 48.0);
					TestFalse(TEXT("tree cleared HeightOverride excluded"), (*Props)->HasField(TEXT("HeightOverride")));
				}
			}
			if (TestNotNull(TEXT("WrappedText node found"), TextNode.Get()))
			{
				const TSharedPtr<FJsonObject>* Props = nullptr;
				if (TestTrue(TEXT("WrappedText node has non_default_properties"),
					TextNode->TryGetObjectField(TEXT("non_default_properties"), Props) && Props != nullptr))
				{
					TestTrue(TEXT("tree AutoWrapText"), (*Props)->GetBoolField(TEXT("AutoWrapText")));
					TestEqual(TEXT("tree WrapTextAt"), (*Props)->GetNumberField(TEXT("WrapTextAt")), 250.0);
					TestFalse(TEXT("tree omits heavy Font struct"), (*Props)->HasField(TEXT("Font")));
				}
			}
		}

		// names_only omits non_default_properties
		Params->SetBoolField(TEXT("names_only"), true);
		const FCortexCommandResult NamesTree = Router.Execute(TEXT("umg.get_tree"), Params);
		if (TestTrue(TEXT("names_only get_tree succeeds"), NamesTree.bSuccess && NamesTree.Data.IsValid()))
		{
			const TSharedPtr<FJsonObject> SizeNode =
				FindTreeNodeByName(NamesTree.Data->GetObjectField(TEXT("root")), TEXT("SizedBox"));
			if (TestNotNull(TEXT("names_only SizedBox found"), SizeNode.Get()))
			{
				TestFalse(TEXT("names_only omits non_default_properties"),
					SizeNode->HasField(TEXT("non_default_properties")));
			}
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
	FCortexUMGNonDefaultContainerRefsExcludedTest,
	"Cortex.UMG.NonDefaultProperties.ContainerWidgetRefsExcluded",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexUMGNonDefaultContainerRefsExcludedTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = CreatePackage(*(TEXT("/Temp/CortexUMGNonDefaultContainers_") +
		FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	TStrongObjectPtr<UWidgetBlueprint> Blueprint(NewObject<UWidgetBlueprint>(
		Package, TEXT("WBP_NonDefaultContainers"), RF_Public | RF_Standalone | RF_Transactional));
	Blueprint->ParentClass = UUserWidget::StaticClass();
	Blueprint->WidgetTree = NewObject<UWidgetTree>(Blueprint.Get(), TEXT("WidgetTree"));

	UCanvasPanel* Root = Blueprint->WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("Root"));
	Blueprint->WidgetTree->RootWidget = Root;

	UCortexUMGNonDefaultContainerWidget* ContainerWidget =
		Blueprint->WidgetTree->ConstructWidget<UCortexUMGNonDefaultContainerWidget>(
			UCortexUMGNonDefaultContainerWidget::StaticClass(), TEXT("ContainerWidget"));
	UTextBlock* ReferencedText = Blueprint->WidgetTree->ConstructWidget<UTextBlock>(
		UTextBlock::StaticClass(), TEXT("ReferencedText"));
	ContainerWidget->WidgetArrayContainer.Refs.Add(ReferencedText);
	ContainerWidget->WidgetArrayContainer.RefMap.Add(TEXT("Primary"), ReferencedText);
	ContainerWidget->WidgetArrayContainer.RefSet.Add(ReferencedText);
	ContainerWidget->CustomScalar = 42.0f;
	Root->AddChild(ContainerWidget);
	Root->AddChild(ReferencedText);

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"), MakeShared<FCortexUMGCommandHandler>());

	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	GetParams->SetStringField(TEXT("widget_name"), TEXT("ContainerWidget"));
	const FCortexCommandResult GetRes = Router.Execute(TEXT("umg.get_widget"), GetParams);
	if (TestTrue(TEXT("get_widget on ContainerWidget succeeds"), GetRes.bSuccess && GetRes.Data.IsValid()))
	{
		const TSharedPtr<FJsonObject>* Props = nullptr;
		if (TestTrue(TEXT("non_default_properties object present"),
			GetRes.Data->TryGetObjectField(TEXT("non_default_properties"), Props) && Props != nullptr))
		{
			TestEqual(TEXT("CustomScalar included"), (*Props)->GetNumberField(TEXT("CustomScalar")), 42.0);
			TestFalse(TEXT("struct containing UWidget containers is excluded"),
				(*Props)->HasField(TEXT("WidgetArrayContainer")));
		}
	}

	ResetLoaders(Package);
	Package->ClearDirtyFlag();
	Blueprint->ClearFlags(RF_Standalone);
	CortexUMGTest::Retire(Blueprint);
	CortexUMGTest::Retire(Package);
	return true;
}
