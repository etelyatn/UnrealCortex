// Issue 335 graph gap: an ObjectRedirector package that points at the edited Blueprint cannot call a removed
// event override, so remove_nodes must not list it as an unloaded referencer of that override.

#include "Misc/AutomationTest.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexCommandRouter.h"
#include "CortexGraphCommandHandler.h"
#include "CortexGraphIssue277TestTypes.h"
#include "CortexGraphTestContentRoot.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "Engine/Blueprint.h"
#include "HAL/FileManager.h"
#include "K2Node_Event.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "PackageTools.h"
#include "Misc/Paths.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphIssue335Test
{
	bool SaveGraphFixtureAsset(UObject* Asset, FString& OutFilename)
	{
		UPackage* Package = Asset != nullptr ? Asset->GetOutermost() : nullptr;
		if (Package == nullptr)
		{
			return false;
		}
		if (!FPackageName::TryConvertLongPackageNameToFilename(
				Package->GetName(), OutFilename, FPackageName::GetAssetPackageExtension()))
		{
			return false;
		}
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutFilename), true);
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		return UPackage::SavePackage(Package, Asset, *OutFilename, SaveArgs);
	}

	UObjectRedirector* MakeGraphFixtureRedirector(UObject* Destination, FString& OutFilename)
	{
		FString PackageName;
		UPackage* Package = CreateCortexGraphTestPackage(TEXT("BP_Issue335Redirector"), PackageName);
		if (Package == nullptr)
		{
			return nullptr;
		}
		UObjectRedirector* Redirector = NewObject<UObjectRedirector>(
			Package, UObjectRedirector::StaticClass(), FName(TEXT("BP_Issue335Redirector")), RF_Public | RF_Standalone);
		if (Redirector == nullptr)
		{
			return nullptr;
		}
		Redirector->DestinationObject = Destination;
		Package->MarkPackageDirty();
		FAssetRegistryModule::AssetCreated(Redirector);
		if (!SaveGraphFixtureAsset(Redirector, OutFilename))
		{
			return nullptr;
		}
		return Redirector;
	}

	TSharedPtr<FJsonObject> FindOverrideEntry(const TSharedPtr<FJsonObject>& Data, const TCHAR* FunctionName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Events = nullptr;
		if (!Data.IsValid() || !Data->TryGetArrayField(TEXT("override_events"), Events) || Events == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Events)
		{
			const TSharedPtr<FJsonObject> Entry = Value->AsObject();
			if (Entry.IsValid() && Entry->GetStringField(TEXT("function")) == FunctionName)
			{
				return Entry;
			}
		}
		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphRemoveNodesRedirectorReferencerTest,
	"Cortex.Graph.RemoveNodesRedirectorReferencer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphRemoveNodesRedirectorReferencerTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue335Test;
	using namespace CortexGraphIssue277Test;

	FString TargetFilename;
	FString RedirectorFilename;
	UPackage* TargetPackage = nullptr;
	UBlueprint* Target = CreateBlueprint(
		ACortexGraphIssue277Actor::StaticClass(), TEXT("BP_Issue335RedirectTarget"), TargetPackage);
	UEdGraph* EventGraph = Target != nullptr ? FBlueprintEditorUtils::FindEventGraph(Target) : nullptr;
	if (!TestNotNull(TEXT("target Blueprint created"), Target)
		|| !TestNotNull(TEXT("event graph exists"), EventGraph))
	{
		Cleanup(TargetPackage, Target);
		return false;
	}

	UClass* const FixtureClass = ACortexGraphIssue277Actor::StaticClass();
	int32 PosY = 0;
	UK2Node_Event* NativeEvent = FKismetEditorUtilities::AddDefaultEventNode(
		Target, EventGraph, FName(TEXT("NativeHook")), FixtureClass, PosY);
	if (!TestNotNull(TEXT("native override event added"), NativeEvent))
	{
		Cleanup(TargetPackage, Target);
		return false;
	}
	if (!TestTrue(TEXT("target Blueprint saved"), SaveGraphFixtureAsset(Target, TargetFilename)))
	{
		Cleanup(TargetPackage, Target);
		return false;
	}
	UObjectRedirector* Redirector = MakeGraphFixtureRedirector(Target, RedirectorFilename);
	if (!TestNotNull(TEXT("redirector saved"), Redirector))
	{
		Cleanup(TargetPackage, Target);
		IFileManager::Get().Delete(*TargetFilename, false, true, true);
		return false;
	}
	const FString RedirectorPackage = Redirector->GetOutermost()->GetName();
	const FString RedirectorObjectPath = Redirector->GetPathName();
	IAssetRegistry::GetChecked().ScanFilesSynchronous({TargetFilename, RedirectorFilename}, true);

	// The registry must see the redirector as a hard referencer, otherwise this test would pass trivially.
	TArray<FName> Referencers;
	IAssetRegistry::GetChecked().GetReferencers(
		Target->GetOutermost()->GetFName(), Referencers, UE::AssetRegistry::EDependencyCategory::Package);
	TestTrue(TEXT("the registry lists the redirector package as a target referencer"),
		Referencers.Contains(FName(*RedirectorPackage)));

	// An unloaded redirector package is exactly the case that used to appear in unloaded_referencers.
	Redirector->GetOutermost()->ClearDirtyFlag();
	TArray<UPackage*> RedirectorPackages = { Redirector->GetOutermost() };
	FText UnloadError;
	TestTrue(TEXT("the redirector package unloads"), UPackageTools::UnloadPackages(RedirectorPackages, UnloadError, true));
	TestNull(TEXT("the redirector is no longer resident"),
		FindObject<UObjectRedirector>(nullptr, *RedirectorObjectPath));

	FCortexCommandRouter Router;
	RegisterIssue277GraphDomain(Router);
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Target->GetPathName());
	Params->SetStringField(TEXT("graph_name"), EventGraph->GetName());
	Params->SetArrayField(TEXT("node_ids"), StringArray({NativeEvent->GetName()}));
	Params->SetBoolField(TEXT("dry_run"), true);

	const FCortexCommandResult Result = Router.Execute(TEXT("graph.remove_nodes"), Params);
	if (TestTrue(*FString::Printf(TEXT("remove_nodes preview succeeds (%s: %s)"),
			*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid()))
	{
		const TSharedPtr<FJsonObject> Entry = FindOverrideEntry(Result.Data, TEXT("NativeHook"));
		if (TestNotNull(TEXT("the removed override is reported"), Entry.Get()))
		{
			const TArray<TSharedPtr<FJsonValue>>* Unloaded = nullptr;
			if (TestTrue(TEXT("the override reports its unloaded referencers"),
					Entry->TryGetArrayField(TEXT("unloaded_referencers"), Unloaded) && Unloaded != nullptr))
			{
				for (const TSharedPtr<FJsonValue>& Value : *Unloaded)
				{
					TestFalse(*FString::Printf(TEXT("redirector package %s is not an unloaded caller"), *RedirectorPackage),
						Value->AsString() == RedirectorPackage);
				}
			}
		}
	}

	if (GEditor != nullptr && GEditor->Trans != nullptr)
	{
		GEditor->Trans->Reset(FText::FromString(TEXT("Issue335GraphFixtureCleanup")));
	}
	Cleanup(TargetPackage, Target);
	IFileManager::Get().Delete(*RedirectorFilename, false, true, true);
	IFileManager::Get().Delete(*TargetFilename, false, true, true);
	IFileManager::Get().DeleteDirectory(*FPaths::GetPath(TargetFilename), false, false);
	IAssetRegistry::GetChecked().ScanModifiedAssetFiles({TargetFilename, RedirectorFilename});
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
