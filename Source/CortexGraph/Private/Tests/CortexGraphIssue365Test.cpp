// Issue 365: graph commands accept the generated class path of the Blueprint asset they edit.

#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"

#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "CortexCommandRouter.h"
#include "CortexGraphCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "WidgetBlueprint.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphIssue365Test
{
	void Cleanup(UWidgetBlueprint* Blueprint)
	{
		if (GEditor && GEditor->Trans)
		{
			GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphIssue365Cleanup")));
		}
		if (Blueprint != nullptr)
		{
			UPackage* Package = Blueprint->GetOutermost();
			Blueprint->ClearFlags(RF_Standalone);
			CortexTest::Retire(Blueprint);
			if (Package != nullptr)
			{
				Package->ClearFlags(RF_Standalone);
				CortexTest::Retire(Package);
			}
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue365GeneratedClassPathTest,
	"Cortex.Graph.Issue365.GeneratedClassPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue365GeneratedClassPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue365Test;

	// The package's short name matches the asset name (one asset per package).
	UPackage* Package = CreatePackage(*FString::Printf(
		TEXT("/Game/Temp/GraphIssue365_%s/WBP_Issue365Context"),
		*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8)));
	UWidgetBlueprint* Blueprint = Cast<UWidgetBlueprint>(FKismetEditorUtilities::CreateBlueprint(
		UUserWidget::StaticClass(), Package, FName("WBP_Issue365Context"), BPTYPE_Normal,
		UWidgetBlueprint::StaticClass(), UWidgetBlueprintGeneratedClass::StaticClass()));
	if (!TestNotNull(TEXT("Widget Blueprint fixture created"), Blueprint) || Blueprint->GeneratedClass == nullptr)
	{
		Cleanup(Blueprint);
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	const FString AssetPath = Blueprint->GetPathName();
	const FString ClassPath = Blueprint->GeneratedClass->GetPathName();
	TestNotEqual(TEXT("the generated class path differs from the asset path"), ClassPath, AssetPath);

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"),
		MakeShared<FCortexGraphCommandHandler>());

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), ClassPath);
	const FCortexCommandResult Result = Router.Execute(TEXT("graph.get_authoring_context"), Params);

	TestTrue(*FString::Printf(TEXT("get_authoring_context accepts the generated class path (%s: %s)"),
		*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid());
	if (Result.bSuccess && Result.Data.IsValid())
	{
		TestEqual(TEXT("the response names the asset object path"),
			Result.Data->GetStringField(TEXT("asset_path")), AssetPath);
		TestEqual(TEXT("the response names the Widget Blueprint asset class"),
			Result.Data->GetStringField(TEXT("asset_class")), FString(TEXT("WidgetBlueprint")));
	}

	Cleanup(Blueprint);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
