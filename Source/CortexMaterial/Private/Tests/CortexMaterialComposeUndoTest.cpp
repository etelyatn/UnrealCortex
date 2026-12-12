// Issue 385: a material_compose-shaped batch is exactly one undo entry.

#include "Misc/AutomationTest.h"

#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "Misc/Guid.h"
#include "Modules/ModuleManager.h"
#include "UObject/Package.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace
{
	const TCHAR* MaterialCompose385Label = TEXT("Cortex: Compose Material \"M_Compose385\"");

	TSharedPtr<FJsonObject> MaterialCompose385Params(
		const FString& AssetPath, const FString& Label)
	{
		TArray<TSharedPtr<FJsonValue>> Commands;

		TSharedPtr<FJsonObject> AddConstant = MakeShared<FJsonObject>();
		AddConstant->SetStringField(TEXT("command"), TEXT("material.add_node"));
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			Params->SetStringField(TEXT("expression_class"), TEXT("Constant"));
			AddConstant->SetObjectField(TEXT("params"), Params);
		}
		Commands.Add(MakeShared<FJsonValueObject>(AddConstant));

		TSharedPtr<FJsonObject> AddMultiply = MakeShared<FJsonObject>();
		AddMultiply->SetStringField(TEXT("command"), TEXT("material.add_node"));
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			Params->SetStringField(TEXT("expression_class"), TEXT("Multiply"));
			AddMultiply->SetObjectField(TEXT("params"), Params);
		}
		Commands.Add(MakeShared<FJsonValueObject>(AddMultiply));

		TSharedPtr<FJsonObject> Connect = MakeShared<FJsonObject>();
		Connect->SetStringField(TEXT("command"), TEXT("material.connect"));
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			Params->SetStringField(TEXT("source_node"), TEXT("$steps[0].data.node_id"));
			Params->SetStringField(TEXT("source_output"), TEXT("0"));
			Params->SetStringField(TEXT("target_node"), TEXT("$steps[1].data.node_id"));
			Params->SetStringField(TEXT("target_input"), TEXT("A"));
			Connect->SetObjectField(TEXT("params"), Params);
		}
		Commands.Add(MakeShared<FJsonValueObject>(Connect));

		TSharedPtr<FJsonObject> AutoLayout = MakeShared<FJsonObject>();
		AutoLayout->SetStringField(TEXT("command"), TEXT("material.auto_layout"));
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			AutoLayout->SetObjectField(TEXT("params"), Params);
		}
		Commands.Add(MakeShared<FJsonValueObject>(AutoLayout));

		TSharedPtr<FJsonObject> Batch = MakeShared<FJsonObject>();
		Batch->SetArrayField(TEXT("commands"), Commands);
		Batch->SetBoolField(TEXT("stop_on_error"), true);
		Batch->SetStringField(TEXT("label"), Label);
		return Batch;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialComposeUndoTest,
	"Cortex.Material.Undo.ComposeBatch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexMaterialComposeUndoTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	if (GEditor == nullptr || GEditor->Trans == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Material Compose385 setup")));

	const FString Name = TEXT("M_Compose385_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	UPackage* Package = CreatePackage(*(TEXT("/Game/Temp/CortexMaterialCompose385/") + Name));
	UMaterial* Material = NewObject<UMaterial>(
		Package, *Name, RF_Public | RF_Standalone | RF_Transactional);
	Material->bEnableNewHLSLGenerator = false;
	UMaterialEditorOnlyData* Data = Material->GetEditorOnlyData();
	const FString AssetPath = Material->GetPathName();

	FCortexCommandRouter& Router =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore")).GetCommandRouter();
	const int32 Before = GEditor->Trans->GetQueueLength();

	const FCortexCommandResult BatchResult =
		Router.Execute(TEXT("batch"), MaterialCompose385Params(AssetPath, MaterialCompose385Label));
	TestTrue(TEXT("Compose-shaped material batch succeeds"), BatchResult.bSuccess);
	TestEqual(TEXT("The compose-shaped batch is exactly one undo entry"),
		GEditor->Trans->GetQueueLength(), Before + 1);
	TestEqual(TEXT("The undo entry carries the compose label"),
		GEditor->GetTransactionName().ToString(), FString(MaterialCompose385Label));
	TestEqual(TEXT("Both nodes were added"), Data->ExpressionCollection.Expressions.Num(), 2);

	TSharedPtr<FJsonObject> UndoParams = MakeShared<FJsonObject>();
	UndoParams->SetNumberField(TEXT("steps"), 1);
	const FCortexCommandResult UndoResult = Router.Execute(TEXT("core.undo"), UndoParams);
	TestTrue(TEXT("core.undo succeeds"), UndoResult.bSuccess);
	TestEqual(TEXT("One undo removes the composed graph"),
		Data->ExpressionCollection.Expressions.Num(), 0);
	TestNotNull(TEXT("The material asset itself survives undo"), Material);

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Material Compose385 cleanup")));
	Material->MarkAsGarbage();
	Package->SetDirtyFlag(false);
	Package->MarkAsGarbage();
	return true;
}
#endif
