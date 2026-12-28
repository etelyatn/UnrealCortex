// Issue 365: UMG commands accept the generated class path of the Widget Blueprint asset they edit.

#include "Misc/AutomationTest.h"

#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "CortexCommandRouter.h"
#include "CortexUMGCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "WidgetBlueprint.h"
#include "CortexUMGTestRetire.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexUMGIssue365Test
{
	void Cleanup(UWidgetBlueprint* Blueprint)
	{
		if (GEditor && GEditor->Trans)
		{
			GEditor->Trans->Reset(FText::FromString(TEXT("CortexUMGIssue365Cleanup")));
		}
		if (Blueprint != nullptr)
		{
			UPackage* Package = Blueprint->GetOutermost();
			Blueprint->ClearFlags(RF_Standalone);
			CortexUMGTest::Retire(Blueprint);
			if (Package != nullptr)
			{
				Package->ClearFlags(RF_Standalone);
				CortexUMGTest::Retire(Package);
			}
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGIssue365GeneratedClassPathTest,
	"Cortex.UMG.Issue365.GeneratedClassPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGIssue365GeneratedClassPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexUMGIssue365Test;

	// The package's short name matches the asset name (one asset per package).
	UPackage* Package = CreatePackage(*FString::Printf(
		TEXT("/Game/Temp/UMGIssue365_%s/WBP_Issue365Tree"),
		*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8)));
	UWidgetBlueprint* Blueprint = Cast<UWidgetBlueprint>(FKismetEditorUtilities::CreateBlueprint(
		UUserWidget::StaticClass(), Package, FName("WBP_Issue365Tree"), BPTYPE_Normal,
		UWidgetBlueprint::StaticClass(), UWidgetBlueprintGeneratedClass::StaticClass()));
	if (!TestNotNull(TEXT("Widget Blueprint fixture created"), Blueprint) || Blueprint->GeneratedClass == nullptr)
	{
		Cleanup(Blueprint);
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	const FString ClassPath = Blueprint->GeneratedClass->GetPathName();
	TestNotEqual(TEXT("the generated class path differs from the asset path"),
		ClassPath, Blueprint->GetPathName());

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"),
		MakeShared<FCortexUMGCommandHandler>());

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), ClassPath);
	const FCortexCommandResult Result = Router.Execute(TEXT("umg.get_tree"), Params);

	TestTrue(*FString::Printf(TEXT("get_tree accepts the generated class path (%s: %s)"),
		*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid());
	if (Result.bSuccess && Result.Data.IsValid())
	{
		TestTrue(TEXT("the response reports the empty tree total"),
			Result.Data->HasField(TEXT("total_widgets")));
	}

	Cleanup(Blueprint);
	return true;
}

// ============================================================================
// widget_class accepts the generated class path of a Widget Blueprint.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGIssue365WidgetClassPathTest,
	"Cortex.UMG.Issue365.WidgetClassGeneratedClassPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGIssue365WidgetClassPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexUMGIssue365Test;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	UPackage* HostPackage = CreatePackage(*FString::Printf(
		TEXT("/Game/Temp/UMGIssue365Host_%s/WBP_Issue365Host"), *Suffix));
	UWidgetBlueprint* Host = Cast<UWidgetBlueprint>(FKismetEditorUtilities::CreateBlueprint(
		UUserWidget::StaticClass(), HostPackage, FName("WBP_Issue365Host"), BPTYPE_Normal,
		UWidgetBlueprint::StaticClass(), UWidgetBlueprintGeneratedClass::StaticClass()));

	UPackage* ChildPackage = CreatePackage(*FString::Printf(
		TEXT("/Game/Temp/UMGIssue365Child_%s/WBP_Issue365Child"), *Suffix));
	UWidgetBlueprint* Child = Cast<UWidgetBlueprint>(FKismetEditorUtilities::CreateBlueprint(
		UUserWidget::StaticClass(), ChildPackage, FName("WBP_Issue365Child"), BPTYPE_Normal,
		UWidgetBlueprint::StaticClass(), UWidgetBlueprintGeneratedClass::StaticClass()));

	if (!TestNotNull(TEXT("host Widget Blueprint created"), Host)
		|| !TestNotNull(TEXT("child Widget Blueprint created"), Child)
		|| !TestNotNull(TEXT("child generated class"), Child->GeneratedClass.Get()))
	{
		Cleanup(Child);
		Cleanup(Host);
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(Host);
	FKismetEditorUtilities::CompileBlueprint(Child);

	const FString ChildClassPath = Child->GeneratedClass->GetPathName();
	TestNotEqual(TEXT("the child generated class path differs from its asset path"),
		ChildClassPath, Child->GetPathName());

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"),
		MakeShared<FCortexUMGCommandHandler>());

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Host->GetPathName());
	Params->SetStringField(TEXT("widget_class"), ChildClassPath);
	Params->SetStringField(TEXT("name"), TEXT("ChildFromClass"));
	const FCortexCommandResult Result = Router.Execute(TEXT("umg.add_widget"), Params);

	TestTrue(*FString::Printf(TEXT("add_widget accepts the widget_class generated class path (%s: %s)"),
		*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess);
	if (Host->WidgetTree != nullptr && Host->WidgetTree->RootWidget != nullptr)
	{
		TestTrue(TEXT("the created root is the child's generated class"),
			Host->WidgetTree->RootWidget->GetClass() == Child->GeneratedClass.Get());
	}
	else
	{
		AddError(TEXT("add_widget created no root widget"));
	}

	Cleanup(Child);
	Cleanup(Host);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
