// Issue 385: a widget_compose-shaped batch is exactly one undo entry.

#include "Misc/AutomationTest.h"

#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "Modules/ModuleManager.h"
#include "UObject/Package.h"
#include "WidgetBlueprint.h"
#include "CortexUMGTestRetire.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace
{
	const TCHAR* WidgetCompose385Label = TEXT("Cortex: Compose Widget \"WBP_Compose385\"");

	TSharedPtr<FJsonObject> WidgetCompose385AddCommand(
		const FString& AssetPath,
		const FString& WidgetClass,
		const FString& WidgetName,
		const FString& ParentName)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("widget_class"), WidgetClass);
		Params->SetStringField(TEXT("name"), WidgetName);
		if (!ParentName.IsEmpty())
		{
			Params->SetStringField(TEXT("parent_name"), ParentName);
		}

		TSharedPtr<FJsonObject> Command = MakeShared<FJsonObject>();
		Command->SetStringField(TEXT("command"), TEXT("umg.add_widget"));
		Command->SetObjectField(TEXT("params"), Params);
		return Command;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGComposeUndoTest,
	"Cortex.UMG.Undo.ComposeBatch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGComposeUndoTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	if (GEditor == nullptr || GEditor->Trans == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex UMG Compose385 setup")));

	const FString Name = TEXT("WBP_Compose385_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	UPackage* Package = CreatePackage(*(TEXT("/Temp/") + Name));
	UWidgetBlueprint* Blueprint = NewObject<UWidgetBlueprint>(
		Package, *Name, RF_Public | RF_Standalone | RF_Transactional);
	Blueprint->ParentClass = UUserWidget::StaticClass();
	Blueprint->WidgetTree = NewObject<UWidgetTree>(Blueprint, TEXT("WidgetTree"));
	const FString AssetPath = Blueprint->GetPathName();

	TArray<TSharedPtr<FJsonValue>> Commands;
	Commands.Add(MakeShared<FJsonValueObject>(
		WidgetCompose385AddCommand(AssetPath, TEXT("CanvasPanel"), TEXT("Root"), TEXT(""))));
	Commands.Add(MakeShared<FJsonValueObject>(
		WidgetCompose385AddCommand(AssetPath, TEXT("TextBlock"), TEXT("Title"), TEXT("Root"))));

	TSharedPtr<FJsonObject> Batch = MakeShared<FJsonObject>();
	Batch->SetArrayField(TEXT("commands"), Commands);
	Batch->SetBoolField(TEXT("stop_on_error"), true);
	Batch->SetStringField(TEXT("label"), WidgetCompose385Label);

	FCortexCommandRouter& Router =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore")).GetCommandRouter();
	const int32 Before = GEditor->Trans->GetQueueLength();

	const FCortexCommandResult BatchResult = Router.Execute(TEXT("batch"), Batch);
	TestTrue(TEXT("Compose-shaped widget batch succeeds"), BatchResult.bSuccess);
	TestEqual(TEXT("The compose-shaped batch is exactly one undo entry"),
		GEditor->Trans->GetQueueLength(), Before + 1);
	TestEqual(TEXT("The undo entry carries the compose label"),
		GEditor->GetTransactionName().ToString(), FString(WidgetCompose385Label));
	TestNotNull(TEXT("The widget tree root was created"), Blueprint->WidgetTree->RootWidget.Get());

	// A transient Widget Blueprint must have a generated class before Kismet's post-undo fixup runs.
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	TestEqual(TEXT("Compile adds no undo entry"),
		GEditor->Trans->GetQueueLength(), Before + 1);

	TSharedPtr<FJsonObject> UndoParams = MakeShared<FJsonObject>();
	UndoParams->SetNumberField(TEXT("steps"), 1);
	const FCortexCommandResult UndoResult = Router.Execute(TEXT("core.undo"), UndoParams);
	TestTrue(TEXT("core.undo succeeds"), UndoResult.bSuccess);
	TestNull(TEXT("One undo removes the composed widget tree"), Blueprint->WidgetTree->RootWidget.Get());
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	TestNull(TEXT("Compile after undo keeps the reverted tree"), Blueprint->WidgetTree->RootWidget.Get());

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex UMG Compose385 cleanup")));
	CortexUMGTest::Retire(Blueprint);
	Package->SetDirtyFlag(false);
	CortexUMGTest::Retire(Package);
	return true;
}
#endif
