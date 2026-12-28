// Issue 335 Blueprint readback gaps: graph_metrics must name the destination it followed through an
// ObjectRedirector, and FText readbacks (class defaults, snapshots, comparisons) must carry the localization
// identity (namespace/key for literals; table id/key for string tables) so an adoption can be verified.

#include "Misc/AutomationTest.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexBPCommandHandler.h"
#include "CortexBPEchoContractFixture.h"
#include "CortexBPSnapshotTestSupport.h"
#include "CortexGraphCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "HAL/FileManager.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#include "UObject/SavePackage.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexBPIssue335Test
{
	bool SaveAssetToDisk(UObject* Asset, FString& OutFilename)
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

	void RetireAsset(UObject* Asset)
	{
		if (Asset == nullptr)
		{
			return;
		}
		if (UBlueprint* Blueprint = Cast<UBlueprint>(Asset))
		{
			if (Blueprint->GeneratedClass != nullptr)
			{
				Blueprint->GeneratedClass->MarkAsGarbage();
			}
			if (Blueprint->SkeletonGeneratedClass != nullptr)
			{
				Blueprint->SkeletonGeneratedClass->MarkAsGarbage();
			}
		}
		UPackage* Package = Asset->GetOutermost();
		if (Package != nullptr)
		{
			Package->ClearDirtyFlag();
			Package->MarkAsGarbage();
		}
	}

	/** A redirector package at Dir/BP_Redirect that points at Destination, saved and registered. */
	UObjectRedirector* MakeSavedRedirector(
		const FString& Dir, const TCHAR* RedirectorName, UObject* Destination, FString& OutFilename)
	{
		const FString PackageName = FString::Printf(TEXT("%s/%s"), *Dir, RedirectorName);
		UPackage* Package = CreatePackage(*PackageName);
		if (Package == nullptr)
		{
			return nullptr;
		}
		UObjectRedirector* Redirector = NewObject<UObjectRedirector>(
			Package, UObjectRedirector::StaticClass(), FName(RedirectorName), RF_Public | RF_Standalone);
		if (Redirector == nullptr)
		{
			return nullptr;
		}
		Redirector->DestinationObject = Destination;
		Package->MarkPackageDirty();
		FAssetRegistryModule::AssetCreated(Redirector);
		if (!SaveAssetToDisk(Redirector, OutFilename))
		{
			return nullptr;
		}
		return Redirector;
	}

	UBlueprint* MakeDiskBlueprint(const FString& Dir, const TCHAR* Name, FString& OutFilename)
	{
		UPackage* Package = CreatePackage(*FString::Printf(TEXT("%s/%s"), *Dir, Name));
		if (Package == nullptr)
		{
			return nullptr;
		}
		UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
			AActor::StaticClass(), Package, FName(Name), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), NAME_None);
		if (Blueprint == nullptr)
		{
			return nullptr;
		}
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		if (!SaveAssetToDisk(Blueprint, OutFilename))
		{
			return nullptr;
		}
		return Blueprint;
	}

	UBlueprint* MakeTextBlueprint(const FString& Name)
	{
		return CortexBPSnapshotTestSupport::MakeBlueprint(Name, ACortexBPEchoContractActor::StaticClass());
	}

	FTextProperty* FindEchoTextProperty(const UBlueprint* Blueprint)
	{
		return Blueprint != nullptr && Blueprint->GeneratedClass != nullptr
			? FindFProperty<FTextProperty>(Blueprint->GeneratedClass, TEXT("EchoText"))
			: nullptr;
	}

	TSharedPtr<FJsonObject> FindSnapshotRecord(const TSharedPtr<FJsonObject>& Snapshot, const TCHAR* Section, const TCHAR* Key)
	{
		const TSharedPtr<FJsonObject>* Sections = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Records = nullptr;
		if (!Snapshot.IsValid() || !Snapshot->TryGetObjectField(TEXT("sections"), Sections) || Sections == nullptr
			|| !(*Sections)->TryGetArrayField(Section, Records) || Records == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Records)
		{
			const TSharedPtr<FJsonObject> Record = Value->AsObject();
			if (Record.IsValid() && Record->GetStringField(TEXT("key")) == Key)
			{
				return Record;
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> FindDifference(
		const TSharedPtr<FJsonObject>& Data, const TCHAR* Section, const TCHAR* Key)
	{
		const TArray<TSharedPtr<FJsonValue>>* Differences = nullptr;
		if (!Data.IsValid() || !Data->TryGetArrayField(TEXT("differences"), Differences) || Differences == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Differences)
		{
			const TSharedPtr<FJsonObject> Difference = Value->AsObject();
			if (Difference.IsValid()
				&& Difference->GetStringField(TEXT("section")) == Section
				&& Difference->GetStringField(TEXT("key")) == Key)
			{
				return Difference;
			}
		}
		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPGraphMetricsRedirectorTest,
	"Cortex.Blueprint.GraphMetricsRedirector",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPGraphMetricsRedirectorTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPIssue335Test;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexBPIssue335_%s"), *Suffix);
	FString TargetFilename;
	FString RedirectorFilename;
	UBlueprint* Target = MakeDiskBlueprint(Dir, TEXT("BP_Issue335RedirectTarget"), TargetFilename);
	if (!TestNotNull(TEXT("redirect target Blueprint created and saved"), Target))
	{
		return false;
	}
	const FString TargetObjectPath = Target->GetPathName();
	UObjectRedirector* Redirector = MakeSavedRedirector(Dir, TEXT("BP_Issue335RedirectStub"), Target, RedirectorFilename);
	if (!TestNotNull(TEXT("redirector created and saved"), Redirector))
	{
		RetireAsset(Target);
		IFileManager::Get().Delete(*TargetFilename, false, true, true);
		IFileManager::Get().DeleteDirectory(*FPaths::GetPath(TargetFilename), false, false);
		IAssetRegistry::GetChecked().ScanModifiedAssetFiles({TargetFilename});
		return false;
	}
	const FString RedirectorObjectPath = Redirector->GetPathName();
	IAssetRegistry::GetChecked().ScanFilesSynchronous({TargetFilename, RedirectorFilename}, true);

	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), RedirectorObjectPath);
	const FCortexCommandResult Result = Handler.Execute(TEXT("graph_metrics"), Params);

	TestTrue(*FString::Printf(TEXT("graph_metrics through a redirector succeeds (%s: %s)"),
		*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid());
	if (Result.bSuccess && Result.Data.IsValid())
	{
		FString ResolvedFrom;
		TestTrue(TEXT("graph_metrics names the redirector it followed"),
			Result.Data->TryGetStringField(TEXT("resolved_from_redirector"), ResolvedFrom));
		TestEqual(TEXT("resolved_from_redirector is the redirect destination"), ResolvedFrom, TargetObjectPath);
		TestEqual(TEXT("asset_path keeps the requested redirector path"),
			Result.Data->GetStringField(TEXT("asset_path")), RedirectorObjectPath);
	}

	// A package-only path (no .ObjectName suffix) resolves the same redirector through UE's load retry.
	TSharedPtr<FJsonObject> PackageParams = MakeShared<FJsonObject>();
	PackageParams->SetStringField(TEXT("asset_path"), Dir + TEXT("/BP_Issue335RedirectStub"));
	const FCortexCommandResult PackageResult = Handler.Execute(TEXT("graph_metrics"), PackageParams);
	TestTrue(*FString::Printf(TEXT("graph_metrics through a package-only redirector path succeeds (%s: %s)"),
		*PackageResult.ErrorCode, *PackageResult.ErrorMessage), PackageResult.bSuccess && PackageResult.Data.IsValid());
	if (PackageResult.bSuccess && PackageResult.Data.IsValid())
	{
		FString ResolvedFrom;
		TestTrue(TEXT("the package-only path still names the redirect destination"),
			PackageResult.Data->TryGetStringField(TEXT("resolved_from_redirector"), ResolvedFrom));
		TestEqual(TEXT("package-only destination matches"), ResolvedFrom, TargetObjectPath);
	}

	RetireAsset(Redirector);
	RetireAsset(Target);
	IFileManager::Get().Delete(*RedirectorFilename, false, true, true);
	IFileManager::Get().Delete(*TargetFilename, false, true, true);
	IFileManager::Get().DeleteDirectory(*FPaths::GetPath(TargetFilename), false, false);
	IAssetRegistry::GetChecked().ScanModifiedAssetFiles({TargetFilename, RedirectorFilename});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPReadRedirectorProvenanceTest,
	"Cortex.Blueprint.ReadRedirectorProvenance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPReadRedirectorProvenanceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPIssue335Test;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexBPIssue479_%s"), *Suffix);
	FString TargetFilename;
	FString RedirectorFilename;
	UBlueprint* Target = MakeDiskBlueprint(Dir, TEXT("BP_Issue479Target"), TargetFilename);
	if (!TestNotNull(TEXT("redirect target Blueprint created and saved"), Target))
	{
		return false;
	}
	const FString TargetObjectPath = Target->GetPathName();
	UObjectRedirector* Redirector = MakeSavedRedirector(Dir, TEXT("BP_Issue479Stub"), Target, RedirectorFilename);
	if (!TestNotNull(TEXT("redirector created and saved"), Redirector))
	{
		RetireAsset(Target);
		IFileManager::Get().Delete(*TargetFilename, false, true, true);
		IAssetRegistry::GetChecked().ScanModifiedAssetFiles({TargetFilename});
		return false;
	}
	const FString RedirectorPath = Redirector->GetPathName();
	IAssetRegistry::GetChecked().ScanFilesSynchronous({TargetFilename, RedirectorFilename}, true);

	FCortexBPCommandHandler Blueprints;
	FCortexGraphCommandHandler Graphs;
	auto Read = [this, &TargetObjectPath](ICortexDomainHandler& Handler, const TCHAR* Command,
		const TCHAR* PathParam, const FString& Path, const TCHAR* Field)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(PathParam, Path);
		const FCortexCommandResult Result = Handler.Execute(Command, Params);
		if (!TestTrue(FString::Printf(TEXT("%s reads %s (%s: %s)"), Command, *Path, *Result.ErrorCode, *Result.ErrorMessage),
			Result.bSuccess && Result.Data.IsValid()))
		{
			return;
		}
		FString Destination;
		if (Field == nullptr)
		{
			TestFalse(FString::Printf(TEXT("%s of the live asset reports no redirect"), Command),
				Result.Data->HasField(TEXT("resolved_from_redirector")));
			return;
		}
		Result.Data->TryGetStringField(Field, Destination);
		TestEqual(FString::Printf(TEXT("%s names the destination in %s"), Command, Field), Destination, TargetObjectPath);
	};

	const TCHAR* const Provenance = TEXT("resolved_from_redirector");
	Read(Blueprints, TEXT("get_info"), TEXT("asset_path"), RedirectorPath, Provenance);
	Read(Blueprints, TEXT("get_class_defaults"), TEXT("blueprint_path"), RedirectorPath, Provenance);
	Read(Graphs, TEXT("list_graphs"), TEXT("asset_path"), RedirectorPath, Provenance);
	Read(Graphs, TEXT("export_text"), TEXT("asset_path"), RedirectorPath, Provenance);
	Read(Blueprints, TEXT("get_info"), TEXT("asset_path"), TargetObjectPath, nullptr);
	Read(Graphs, TEXT("list_graphs"), TEXT("asset_path"), TargetObjectPath, nullptr);
	// The loaders also accept the generated-class form, so it follows the redirector too.
	Read(Blueprints, TEXT("get_info"), TEXT("asset_path"), RedirectorPath + TEXT("_C"), Provenance);
	Read(Graphs, TEXT("list_graphs"), TEXT("asset_path"), RedirectorPath + TEXT("_C"), Provenance);

	// blueprint_path is ignored when asset_path is present, so it must not be reported as followed.
	TSharedPtr<FJsonObject> Both = MakeShared<FJsonObject>();
	Both->SetStringField(TEXT("asset_path"), TargetObjectPath);
	Both->SetStringField(TEXT("blueprint_path"), RedirectorPath);
	const FCortexCommandResult BothRead = Blueprints.Execute(TEXT("get_class_defaults"), Both);
	if (TestTrue(TEXT("get_class_defaults reads asset_path"), BothRead.bSuccess && BothRead.Data.IsValid()))
	{
		TestFalse(TEXT("an ignored blueprint_path reports no redirect"), BothRead.Data->HasField(Provenance));
	}

	TSharedPtr<FJsonObject> Compare = MakeShared<FJsonObject>();
	Compare->SetStringField(TEXT("source_path"), TargetObjectPath);
	Compare->SetStringField(TEXT("target_path"), RedirectorPath);
	const FCortexCommandResult Compared = Blueprints.Execute(TEXT("compare_blueprints"), Compare);
	if (TestTrue(TEXT("compare_blueprints reads through a redirector"), Compared.bSuccess && Compared.Data.IsValid()))
	{
		FString Destination;
		Compared.Data->TryGetStringField(TEXT("target_resolved_from_redirector"), Destination);
		TestEqual(TEXT("the redirected side is named"), Destination, TargetObjectPath);
		TestFalse(TEXT("the live side reports no redirect"), Compared.Data->HasField(TEXT("source_resolved_from_redirector")));
	}

	RetireAsset(Redirector);
	RetireAsset(Target);
	IFileManager::Get().Delete(*RedirectorFilename, false, true, true);
	IFileManager::Get().Delete(*TargetFilename, false, true, true);
	IFileManager::Get().DeleteDirectory(*FPaths::GetPath(TargetFilename), false, false);
	IAssetRegistry::GetChecked().ScanModifiedAssetFiles({TargetFilename, RedirectorFilename});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPTextIdentityReadbackTest,
	"Cortex.Blueprint.TextIdentityReadback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPTextIdentityReadbackTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPIssue335Test;
	using namespace CortexBPSnapshotTestSupport;

	const FString Suffix = NewSuffix();
	UBlueprint* Blueprint = MakeTextBlueprint(FString::Printf(TEXT("CortexIssue335Text_%s"), *Suffix));
	if (!TestNotNull(TEXT("text Blueprint created"), Blueprint))
	{
		return false;
	}
	FTextProperty* TextProperty = FindEchoTextProperty(Blueprint);
	if (!TestNotNull(TEXT("EchoText property resolves"), TextProperty))
	{
		Retire(Blueprint);
		return false;
	}

	UObject* CDO = Blueprint->GeneratedClass->GetDefaultObject();
	const FString Namespace = TEXT("CortexIssue335");
	const FString FirstKey = TEXT("TextKeyOne");
	TextProperty->SetPropertyValue_InContainer(
		CDO, FText::ChangeKey(Namespace, FirstKey, FText::FromString(TEXT("Localized Value"))));

	FCortexBPCommandHandler Handler;
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Params->SetArrayField(TEXT("properties"), { MakeShared<FJsonValueString>(TEXT("EchoText")) });
		const FCortexCommandResult Result = Handler.Execute(TEXT("get_class_defaults"), Params);
		if (TestTrue(*FString::Printf(TEXT("get_class_defaults succeeds (%s: %s)"),
				*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid()))
		{
			const TSharedPtr<FJsonObject>* Properties = nullptr;
			const TSharedPtr<FJsonObject>* Record = nullptr;
			const TSharedPtr<FJsonObject>* Value = nullptr;
			if (TestTrue(TEXT("class defaults expose the selected property"),
					Result.Data->TryGetObjectField(TEXT("properties"), Properties) && Properties != nullptr)
				&& TestTrue(TEXT("the record exists"),
					(*Properties)->TryGetObjectField(TEXT("EchoText"), Record) && Record != nullptr)
				&& TestTrue(TEXT("the record carries a value"),
					(*Record)->TryGetObjectField(TEXT("value"), Value) && Value != nullptr))
			{
				TestEqual(TEXT("literal FText readback reports its namespace"),
					(*Value)->GetStringField(TEXT("namespace")), Namespace);
				TestEqual(TEXT("literal FText readback reports its key"),
					(*Value)->GetStringField(TEXT("key")), FirstKey);
				TestEqual(TEXT("literal FText readback keeps the display value"),
					(*Value)->GetStringField(TEXT("value")), FString(TEXT("Localized Value")));
			}
		}
	}

	const FString BeforePath = OutputPath(TEXT("identity_before"), Suffix);
	const FString AfterPath = OutputPath(TEXT("identity_after"), Suffix);
	const TArray<FString> Sections = { TEXT("cdo") };
	const FCortexCommandResult BeforeExport = Export(Blueprint->GetPathName(), BeforePath, &Sections);
	TestTrue(*FString::Printf(TEXT("before snapshot export (%s: %s)"),
		*BeforeExport.ErrorCode, *BeforeExport.ErrorMessage), BeforeExport.bSuccess);
	const TSharedPtr<FJsonObject> BeforeSnapshot = ReadJsonFile(BeforePath);
	const TSharedPtr<FJsonObject> BeforeRecord = FindSnapshotRecord(BeforeSnapshot, TEXT("cdo"), TEXT("EchoText"));
	if (TestNotNull(TEXT("the snapshot records EchoText"), BeforeRecord.Get()))
	{
		TestFalse(TEXT("a literal with a localization identity is not marked incomplete"),
			BeforeRecord->HasField(TEXT("incomplete")));
		const TSharedPtr<FJsonObject>* Value = nullptr;
		if (TestTrue(TEXT("the snapshot record carries a value"),
				BeforeRecord->TryGetObjectField(TEXT("value"), Value) && Value != nullptr))
		{
			TestEqual(TEXT("snapshot value reports its namespace"),
				(*Value)->GetStringField(TEXT("namespace")), Namespace);
			TestEqual(TEXT("snapshot value reports its key"),
				(*Value)->GetStringField(TEXT("key")), FirstKey);
		}
	}

	const FString SecondKey = TEXT("TEXTKEYONE");
	TextProperty->SetPropertyValue_InContainer(
		CDO, FText::ChangeKey(Namespace, SecondKey, FText::FromString(TEXT("Localized Value"))));
	const FCortexCommandResult AfterExport = Export(Blueprint->GetPathName(), AfterPath, &Sections);
	TestTrue(*FString::Printf(TEXT("after snapshot export (%s: %s)"),
		*AfterExport.ErrorCode, *AfterExport.ErrorMessage), AfterExport.bSuccess);

	TSharedPtr<FJsonObject> CompareParams = MakeShared<FJsonObject>();
	CompareParams->SetStringField(TEXT("before"), BeforePath);
	CompareParams->SetStringField(TEXT("after"), AfterPath);
	const FCortexCommandResult Compare = Handler.Execute(TEXT("compare_snapshots"), CompareParams);
	if (TestTrue(*FString::Printf(TEXT("compare_snapshots succeeds (%s: %s)"),
			*Compare.ErrorCode, *Compare.ErrorMessage), Compare.bSuccess && Compare.Data.IsValid()))
	{
		const TSharedPtr<FJsonObject> Difference = FindDifference(Compare.Data, TEXT("cdo"), TEXT("EchoText"));
		if (TestNotNull(TEXT("a key-only change is a reported difference"), Difference.Get()))
		{
			TestEqual(TEXT("the text change is classified as changed"),
				Difference->GetStringField(TEXT("kind")), FString(TEXT("changed")));
		}
	}

	IFileManager::Get().Delete(*BeforePath, false, true, true);
	IFileManager::Get().Delete(*AfterPath, false, true, true);
	Retire(Blueprint);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
