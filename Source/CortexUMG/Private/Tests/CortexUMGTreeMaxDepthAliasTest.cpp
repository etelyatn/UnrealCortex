// #299: umg.get_tree accepts max_depth as an alias of depth.

#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexUMGCommandHandler.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/UserWidget.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "CortexUMGTestRetire.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGGetTreeMaxDepthAliasTest,
	"Cortex.UMG.GetTree.MaxDepthAlias",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGGetTreeMaxDepthAliasTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = CreatePackage(*(TEXT("/Temp/CortexUMGMaxDepthAlias_") +
		FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	TStrongObjectPtr<UWidgetBlueprint> Blueprint(NewObject<UWidgetBlueprint>(
		Package, TEXT("WBP_MaxDepthAlias"), RF_Public | RF_Standalone | RF_Transactional));
	Blueprint->ParentClass = UUserWidget::StaticClass();
	Blueprint->WidgetTree = NewObject<UWidgetTree>(Blueprint.Get(), TEXT("WidgetTree"));
	const FString AssetPath = Blueprint->GetPathName();

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"),
		MakeShared<FCortexUMGCommandHandler>());

	auto Add = [&Router, &AssetPath](const TCHAR* ClassName, const TCHAR* Name, const TCHAR* Parent)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("widget_class"), ClassName);
		Params->SetStringField(TEXT("name"), Name);
		if (Parent != nullptr)
		{
			Params->SetStringField(TEXT("parent_name"), Parent);
		}
		return Router.Execute(TEXT("umg.add_widget"), Params);
	};
	auto GetTree = [&Router, &AssetPath](TFunctionRef<void(TSharedPtr<FJsonObject>&)> Setup)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Setup(Params);
		return Router.Execute(TEXT("umg.get_tree"), Params);
	};

	if (!TestTrue(TEXT("root"), Add(TEXT("CanvasPanel"), TEXT("Root"), nullptr).bSuccess)
		|| !TestTrue(TEXT("child"), Add(TEXT("VerticalBox"), TEXT("Box"), TEXT("Root")).bSuccess)
		|| !TestTrue(TEXT("grandchild"), Add(TEXT("TextBlock"), TEXT("Label"), TEXT("Box")).bSuccess))
	{
		return false;
	}

	const FCortexCommandResult Alias = GetTree([](TSharedPtr<FJsonObject>& Params)
	{
		Params->SetNumberField(TEXT("max_depth"), 0);
	});
	if (!TestTrue(FString::Printf(TEXT("max_depth is accepted: [%s] %s"), *Alias.ErrorCode, *Alias.ErrorMessage),
		Alias.bSuccess && Alias.Data.IsValid()))
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* Root = nullptr;
	if (TestTrue(TEXT("root object"), Alias.Data->TryGetObjectField(TEXT("root"), Root) && Root->IsValid()))
	{
		TestTrue(TEXT("max_depth 0 cuts the children"), (*Root)->GetBoolField(TEXT("incomplete")));
		TestFalse(TEXT("no children array below the cut"), (*Root)->HasField(TEXT("children")));
	}

	const FCortexCommandResult ExplicitDepth = GetTree([](TSharedPtr<FJsonObject>& Params)
	{
		Params->SetNumberField(TEXT("depth"), 0);
	});
	TestTrue(TEXT("depth still works"), ExplicitDepth.bSuccess);

	const FCortexCommandResult Both = GetTree([](TSharedPtr<FJsonObject>& Params)
	{
		Params->SetNumberField(TEXT("depth"), 0);
		Params->SetNumberField(TEXT("max_depth"), 2);
	});
	if (TestTrue(TEXT("both names are accepted"), Both.bSuccess && Both.Data.IsValid()))
	{
		const TSharedPtr<FJsonObject>* BothRoot = nullptr;
		if (TestTrue(TEXT("both root object"),
			Both.Data->TryGetObjectField(TEXT("root"), BothRoot) && BothRoot->IsValid()))
		{
			TestTrue(TEXT("depth wins over max_depth"), (*BothRoot)->GetBoolField(TEXT("incomplete")));
		}
	}

	const FCortexCommandResult BadAlias = GetTree([](TSharedPtr<FJsonObject>& Params)
	{
		Params->SetStringField(TEXT("max_depth"), TEXT("deep"));
	});
	TestFalse(TEXT("a non-numeric max_depth is refused"), BadAlias.bSuccess);
	CortexUMGTest::Retire(Blueprint);
	CortexUMGTest::Retire(Package);
	return true;
}
