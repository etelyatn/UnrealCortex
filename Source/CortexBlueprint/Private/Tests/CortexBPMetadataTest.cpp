#include "Misc/AutomationTest.h"
#include "CortexBPCommandHandler.h"
#include "CortexCoreModule.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "Misc/Guid.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAssetHygieneMetadataTest,
	"Cortex.Blueprint.AssetHygiene.Metadata",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAssetHygieneMetadataTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexCoreAssetHygieneTest_BP_%s"), *Suffix);
	const FString Name = FString::Printf(TEXT("BP_Metadata_%s"), *Suffix);
	const FString AssetPath = Dir + TEXT("/") + Name;
	const FString ObjectPath = AssetPath + TEXT(".") + Name;

	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("name"), Name);
	CreateParams->SetStringField(TEXT("path"), Dir);
	CreateParams->SetStringField(TEXT("type"), TEXT("Actor"));
	if (!TestTrue(TEXT("Blueprint created"), Handler.Execute(TEXT("create"), CreateParams).bSuccess))
	{
		return false;
	}

	TSharedPtr<FJsonObject> DeleteParams = MakeShared<FJsonObject>();
	DeleteParams->SetStringField(TEXT("asset_path"), ObjectPath);
	ON_SCOPE_EXIT
	{
		Handler.Execute(TEXT("delete"), DeleteParams);
	};

	TSharedPtr<FJsonObject> SaveParams = MakeShared<FJsonObject>();
	SaveParams->SetStringField(TEXT("asset_path"), ObjectPath);
	TestTrue(TEXT("Blueprint saved"), Handler.Execute(TEXT("save"), SaveParams).bSuccess);

	FCortexCoreModule& CoreModule = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"));
	TSharedPtr<FJsonObject> MetaParams = MakeShared<FJsonObject>();
	MetaParams->SetStringField(TEXT("asset_path"), ObjectPath);
	const FCortexCommandResult Result = CoreModule.GetCommandRouter().Execute(TEXT("core.get_asset_metadata"), MetaParams);
	if (!TestTrue(TEXT("Blueprint metadata succeeds"), Result.bSuccess) || !TestTrue(TEXT("metadata data"), Result.Data.IsValid()))
	{
		return false;
	}
	const FString AssetClass = Result.Data->GetStringField(TEXT("asset_class"));
	TestTrue(TEXT("Blueprint asset class"), AssetClass.Contains(TEXT("Blueprint")));
	const TSharedPtr<FJsonObject>* Tags = nullptr;
	if (TestTrue(TEXT("tags present"), Result.Data->TryGetObjectField(TEXT("tags"), Tags) && Tags != nullptr))
	{
		FString GeneratedClass;
		FString ParentClass;
		TestTrue(TEXT("Blueprint generated class tag"), (*Tags)->TryGetStringField(TEXT("GeneratedClass"), GeneratedClass));
		TestFalse(TEXT("generated class tag non-empty"), GeneratedClass.IsEmpty());
		TestTrue(TEXT("Blueprint parent class tag"), (*Tags)->TryGetStringField(TEXT("ParentClass"), ParentClass));
		TestFalse(TEXT("parent class tag non-empty"), ParentClass.IsEmpty());
	}

	// Blueprint-specific writable metadata persists through save and reload.
	{
		const FString Description = TEXT("Cortex Blueprint metadata description");
		TSharedPtr<FJsonObject> SetTags = MakeShared<FJsonObject>();
		SetTags->SetStringField(TEXT("BlueprintDescription"), Description);
		TSharedPtr<FJsonObject> SetParams = MakeShared<FJsonObject>();
		SetParams->SetStringField(TEXT("asset_path"), ObjectPath);
		SetParams->SetObjectField(TEXT("tags"), SetTags);
		const FCortexCommandResult SetResult = CoreModule.GetCommandRouter().Execute(TEXT("core.set_asset_metadata"), SetParams);
		if (TestTrue(TEXT("Blueprint metadata set succeeds"), SetResult.bSuccess) && TestTrue(TEXT("Blueprint set data"), SetResult.Data.IsValid()))
		{
			TestTrue(TEXT("Blueprint metadata applied"), SetResult.Data->GetBoolField(TEXT("applied")));
		}

		TestTrue(TEXT("Blueprint save after metadata"), Handler.Execute(TEXT("save"), SaveParams).bSuccess);
		const FCortexCommandResult Reloaded = CoreModule.GetCommandRouter().Execute(TEXT("core.reload_asset"), SaveParams);
		TestTrue(TEXT("Blueprint reload after metadata"), Reloaded.bSuccess);

		const FCortexCommandResult AfterReload = CoreModule.GetCommandRouter().Execute(TEXT("core.get_asset_metadata"), MetaParams);
		if (TestTrue(TEXT("reloaded Blueprint metadata succeeds"), AfterReload.bSuccess) && TestTrue(TEXT("reloaded Blueprint data"), AfterReload.Data.IsValid()))
		{
			const TSharedPtr<FJsonObject>* ReloadedTags = nullptr;
			FString ReloadedDescription;
			if (TestTrue(TEXT("reloaded Blueprint tags"), AfterReload.Data->TryGetObjectField(TEXT("tags"), ReloadedTags) && ReloadedTags != nullptr))
			{
				TestTrue(TEXT("reloaded BlueprintDescription tag"), (*ReloadedTags)->TryGetStringField(TEXT("BlueprintDescription"), ReloadedDescription));
				TestEqual(TEXT("BlueprintDescription persisted through save+reload"), ReloadedDescription, Description);
			}
		}
	}

	return true;
}
