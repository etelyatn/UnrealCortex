// umg.get_tree writes the complete tree document to out_path and returns only a summary;
// without out_path the existing inline response is unchanged.

#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexSafeFileContract.h"
#include "CortexTypes.h"
#include "CortexUMGCommandHandler.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "WidgetBlueprint.h"
#include "CortexUMGTestRetire.h"

namespace
{
	FString CanonicalJson(const TSharedPtr<FJsonObject>& Object)
	{
		return Object.IsValid()
			? FCortexSafeFileContract::SerializeCanonicalJson(Object.ToSharedRef())
			: FString();
	}

	TSharedPtr<FJsonObject> ParseJsonDocument(const FString& Text)
	{
		TSharedPtr<FJsonObject> Object;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		return FJsonSerializer::Deserialize(Reader, Object) ? Object : nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGGetTreeFileOutputTest,
	"Cortex.UMG.GetTree.FileOutput",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGGetTreeFileOutputTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	UPackage* Package = CreatePackage(*(TEXT("/Temp/CortexUMGGetTreeFile_") + Suffix));
	TStrongObjectPtr<UWidgetBlueprint> Blueprint(NewObject<UWidgetBlueprint>(
		Package, TEXT("WBP_CortexGetTreeFile"), RF_Public | RF_Standalone | RF_Transactional));
	if (!TestNotNull(TEXT("Widget Blueprint fixture"), Blueprint.Get()))
	{
		return false;
	}
	Blueprint->ParentClass = UUserWidget::StaticClass();
	Blueprint->WidgetTree = NewObject<UWidgetTree>(Blueprint.Get(), TEXT("WidgetTree"));
	const FString AssetPath = Blueprint->GetPathName();

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"),
		MakeShared<FCortexUMGCommandHandler>());

	auto AddWidget = [&](const TCHAR* WidgetClass, const TCHAR* Name, const TCHAR* ParentName) -> bool
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("widget_class"), WidgetClass);
		Params->SetStringField(TEXT("name"), Name);
		if (ParentName != nullptr)
		{
			Params->SetStringField(TEXT("parent_name"), ParentName);
		}
		return Router.Execute(TEXT("umg.add_widget"), Params).bSuccess;
	};
	const bool bBuilt = AddWidget(TEXT("CanvasPanel"), TEXT("RootPanel"), nullptr)
		&& AddWidget(TEXT("TextBlock"), TEXT("Title"), TEXT("RootPanel"))
		&& AddWidget(TEXT("VerticalBox"), TEXT("List"), TEXT("RootPanel"))
		&& AddWidget(TEXT("Image"), TEXT("Icon"), TEXT("List"));
	if (!TestTrue(TEXT("fixture tree built"), bBuilt))
	{
		Blueprint->GetOutermost()->ClearDirtyFlag();
		CortexUMGTest::Retire(Blueprint);
		return false;
	}

	// The inline read is the document the file route must write.
	TSharedPtr<FJsonObject> InlineParams = MakeShared<FJsonObject>();
	InlineParams->SetStringField(TEXT("asset_path"), AssetPath);
	const FCortexCommandResult Inline = Router.Execute(TEXT("umg.get_tree"), InlineParams);
	if (!TestTrue(TEXT("inline get_tree succeeds"), Inline.bSuccess && Inline.Data.IsValid()))
	{
		Blueprint->GetOutermost()->ClearDirtyFlag();
		CortexUMGTest::Retire(Blueprint);
		return false;
	}
	const FString InlineCanonical = CanonicalJson(Inline.Data);

	const FString OutPath = FPaths::ConvertRelativePathToFull(FPaths::Combine(
		FPaths::ProjectSavedDir(), TEXT("Cortex287"),
		FString::Printf(TEXT("tree_%s.json"), *Suffix)));
	TSharedPtr<FJsonObject> FileParams = MakeShared<FJsonObject>();
	FileParams->SetStringField(TEXT("asset_path"), AssetPath);
	FileParams->SetStringField(TEXT("out_path"), OutPath);
	const FCortexCommandResult FileResult = Router.Execute(TEXT("umg.get_tree"), FileParams);
	if (!TestTrue(*FString::Printf(TEXT("file get_tree succeeds (%s: %s)"), *FileResult.ErrorCode, *FileResult.ErrorMessage),
		FileResult.bSuccess && FileResult.Data.IsValid()))
	{
		IFileManager::Get().Delete(*OutPath);
		Blueprint->GetOutermost()->ClearDirtyFlag();
		CortexUMGTest::Retire(Blueprint);
		return false;
	}

	TestEqual(TEXT("summary asset_path"), FileResult.Data->GetStringField(TEXT("asset_path")), AssetPath);
	TestEqual(TEXT("summary out_path"), FileResult.Data->GetStringField(TEXT("out_path")), OutPath);
	TestFalse(TEXT("summary carries no tree"), FileResult.Data->HasField(TEXT("root")));
	double Number = 0.0;
	TestTrue(TEXT("summary total_widgets"), FileResult.Data->TryGetNumberField(TEXT("total_widgets"), Number));
	TestEqual(TEXT("summary total_widgets value"), static_cast<int32>(Number), 4);
	TestTrue(TEXT("summary returned_widgets"), FileResult.Data->TryGetNumberField(TEXT("returned_widgets"), Number));
	TestEqual(TEXT("summary returned_widgets value"), static_cast<int32>(Number), 4);
	bool bComplete = false;
	TestTrue(TEXT("summary tree_complete"), FileResult.Data->TryGetBoolField(TEXT("tree_complete"), bComplete));
	TestTrue(TEXT("summary tree is complete"), bComplete);
	TestTrue(TEXT("summary bytes"), FileResult.Data->TryGetNumberField(TEXT("bytes"), Number));
	TestTrue(TEXT("summary bytes is positive"), Number > 0.0);

	FString FileText;
	if (TestTrue(TEXT("file written"), FFileHelper::LoadFileToString(FileText, *OutPath)))
	{
		const TSharedPtr<FJsonObject> FileJson = ParseJsonDocument(FileText);
		if (TestTrue(TEXT("file parses"), FileJson.IsValid()))
		{
			TestEqual(TEXT("file document equals the inline document"), CanonicalJson(FileJson), InlineCanonical);
			TestTrue(TEXT("file carries the fingerprint"), FileJson->HasField(TEXT("fingerprint")));
			TestTrue(TEXT("file carries the root"), FileJson->HasField(TEXT("root")));
		}
	}

	// An unusable out_path is refused before any asset work.
	const FString OutsidePath = FPaths::ConvertRelativePathToFull(FPaths::Combine(
		FPaths::ProjectDir(), TEXT("Source"),
		FString::Printf(TEXT("Cortex287TreeOutside_%s.json"), *Suffix)));
	TSharedPtr<FJsonObject> OutsideParams = MakeShared<FJsonObject>();
	OutsideParams->SetStringField(TEXT("asset_path"), AssetPath);
	OutsideParams->SetStringField(TEXT("out_path"), OutsidePath);
	const FCortexCommandResult Outside = Router.Execute(TEXT("umg.get_tree"), OutsideParams);
	TestFalse(TEXT("outside out_path refused"), Outside.bSuccess);
	TestEqual(TEXT("outside code"), Outside.ErrorCode, CortexErrorCodes::InvalidFilePath);
	TestFalse(TEXT("nothing written outside allowed roots"), IFileManager::Get().FileExists(*OutsidePath));

	// The path is resolved before the asset is loaded: a missing asset with a bad path is a path error.
	TSharedPtr<FJsonObject> MissingParams = MakeShared<FJsonObject>();
	MissingParams->SetStringField(TEXT("asset_path"), TEXT("/Game/Temp/WBP_CortexNoSuchAsset"));
	MissingParams->SetStringField(TEXT("out_path"), OutsidePath);
	const FCortexCommandResult Missing = Router.Execute(TEXT("umg.get_tree"), MissingParams);
	TestEqual(TEXT("bad path wins over a missing asset"), Missing.ErrorCode, CortexErrorCodes::InvalidFilePath);

	IFileManager::Get().Delete(*OutPath);
	Blueprint->GetOutermost()->ClearDirtyFlag();
	CortexUMGTest::Retire(Blueprint);
	return true;
}
