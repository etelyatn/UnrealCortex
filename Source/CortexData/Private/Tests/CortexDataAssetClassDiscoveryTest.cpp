#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexDataCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/DataAsset.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/TextBuffer.h"
#include "ObjectTools.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "CortexTestRetire.h"

namespace
{
	const TSharedPtr<FJsonObject>* FindClassDiscoveryEntry(
		const FCortexCommandResult& Result,
		const FString& ClassName)
	{
		if (!Result.bSuccess || !Result.Data.IsValid())
		{
			return nullptr;
		}

		const TArray<TSharedPtr<FJsonValue>>* Classes = nullptr;
		if (!Result.Data->TryGetArrayField(TEXT("classes"), Classes) || Classes == nullptr)
		{
			return nullptr;
		}

		for (const TSharedPtr<FJsonValue>& Value : *Classes)
		{
			const TSharedPtr<FJsonObject>* Entry = nullptr;
			FString EntryName;
			if (Value.IsValid() && Value->TryGetObject(Entry) && Entry != nullptr
				&& (*Entry)->TryGetStringField(TEXT("class_name"), EntryName)
				&& EntryName == ClassName)
			{
				return Entry;
			}
		}

		return nullptr;
	}

	int32 CountAbstractClassDiscoveryEntries(const FCortexCommandResult& Result)
	{
		const TArray<TSharedPtr<FJsonValue>>* Classes = nullptr;
		if (!Result.bSuccess || !Result.Data.IsValid()
			|| !Result.Data->TryGetArrayField(TEXT("classes"), Classes) || Classes == nullptr)
		{
			return INDEX_NONE;
		}

		int32 AbstractCount = 0;
		for (const TSharedPtr<FJsonValue>& Value : *Classes)
		{
			const TSharedPtr<FJsonObject>* Entry = nullptr;
			bool bAbstract = false;
			if (Value.IsValid() && Value->TryGetObject(Entry) && Entry != nullptr
				&& (*Entry)->TryGetBoolField(TEXT("abstract"), bAbstract) && bAbstract)
			{
				++AbstractCount;
			}
		}
		return AbstractCount;
	}

	/** Delete a DataAsset created by a class-discovery test (disk first, then the object). */
	void CleanupClassDiscoveryDataAsset(const FString& PackagePath)
	{
		const FString PkgName = FPackageName::ObjectPathToPackageName(PackagePath);
		const FString ObjectPath = FString::Printf(
			TEXT("%s.%s"), *PkgName, *FPackageName::GetShortName(PkgName));

		const bool bPackageLoaded = FindPackage(nullptr, *PkgName) != nullptr;
		const bool bPackageOnDisk = FPackageName::DoesPackageExist(PkgName);
		if (!bPackageLoaded && !bPackageOnDisk)
		{
			return;
		}

		const FString Filename = FPackageName::LongPackageNameToFilename(
			PkgName, FPackageName::GetAssetPackageExtension());

		UDataAsset* Asset = FindObject<UDataAsset>(nullptr, *ObjectPath);
		if (Asset == nullptr && bPackageOnDisk)
		{
			Asset = LoadObject<UDataAsset>(nullptr, *ObjectPath);
		}

		if (FPlatformFileManager::Get().GetPlatformFile().FileExists(*Filename))
		{
			IFileManager::Get().Delete(*Filename);
		}

		if (Asset != nullptr)
		{
			UTextBuffer* DeleteGuard = nullptr;
			if (UPackage* Package = Asset->GetOutermost())
			{
				DeleteGuard = NewObject<UTextBuffer>(Package, TEXT("__CortexClassDiscoveryDeleteGuard__"), RF_Public);
			}

			TArray<UObject*> ToDelete;
			ToDelete.Add(Asset);
			ObjectTools::ForceDeleteObjects(ToDelete, false);

			if (DeleteGuard != nullptr)
			{
				DeleteGuard->ClearFlags(RF_Public | RF_Standalone);
			}
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexListDataAssetClassesDefaultTest,
	"Cortex.Data.DataAsset.ListClasses.ConcreteOnly",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexListDataAssetClassesDefaultTest::RunTest(const FString& Parameters)
{
	FCortexDataCommandHandler Handler;
	const FCortexCommandResult Result = Handler.Execute(
		TEXT("list_data_asset_classes"), MakeShared<FJsonObject>());

	TestTrue(TEXT("list_data_asset_classes should succeed"), Result.bSuccess);

	const TArray<TSharedPtr<FJsonValue>>* Classes = nullptr;
	TestTrue(
		TEXT("list_data_asset_classes returns a classes array"),
		Result.Data.IsValid() && Result.Data->TryGetArrayField(TEXT("classes"), Classes) && Classes != nullptr);

	int32 ReportedCount = INDEX_NONE;
	if (Result.Data.IsValid())
	{
		Result.Data->TryGetNumberField(TEXT("count"), ReportedCount);
	}
	TestEqual(
		TEXT("count equals the returned array length"),
		ReportedCount,
		Classes != nullptr ? Classes->Num() : 0);

	bool bEchoedIncludeAbstract = true;
	if (Result.Data.IsValid())
	{
		Result.Data->TryGetBoolField(TEXT("include_abstract"), bEchoedIncludeAbstract);
	}
	TestFalse(TEXT("include_abstract defaults to false"), bEchoedIncludeAbstract);

	const TSharedPtr<FJsonObject>* FixtureEntry =
		FindClassDiscoveryEntry(Result, TEXT("CortexTestDataAsset"));
	TestNotNull(TEXT("The concrete test DataAsset class is listed"), FixtureEntry);
	if (FixtureEntry != nullptr)
	{
		bool bAbstract = true;
		(*FixtureEntry)->TryGetBoolField(TEXT("abstract"), bAbstract);
		TestFalse(TEXT("The concrete fixture class is not abstract"), bAbstract);

		FString ClassPath;
		(*FixtureEntry)->TryGetStringField(TEXT("class_path"), ClassPath);
		TestEqual(
			TEXT("The class path is the full native class path"),
			ClassPath,
			FString(TEXT("/Script/CortexData.CortexTestDataAsset")));

		bool bBlueprint = true;
		(*FixtureEntry)->TryGetBoolField(TEXT("is_blueprint"), bBlueprint);
		TestFalse(TEXT("A native class is not a blueprint class"), bBlueprint);
	}

	TestNull(
		TEXT("The abstract UDataAsset base class is absent by default"),
		FindClassDiscoveryEntry(Result, TEXT("DataAsset")));
	TestEqual(
		TEXT("No abstract class is listed by default"),
		CountAbstractClassDiscoveryEntries(Result),
		0);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexListDataAssetClassesIncludeAbstractTest,
	"Cortex.Data.DataAsset.ListClasses.IncludeAbstract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexListDataAssetClassesIncludeAbstractTest::RunTest(const FString& Parameters)
{
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetBoolField(TEXT("include_abstract"), true);

	FCortexDataCommandHandler Handler;
	const FCortexCommandResult Result = Handler.Execute(TEXT("list_data_asset_classes"), Params);
	TestTrue(TEXT("list_data_asset_classes(include_abstract=true) should succeed"), Result.bSuccess);

	bool bEchoedIncludeAbstract = false;
	if (Result.Data.IsValid())
	{
		Result.Data->TryGetBoolField(TEXT("include_abstract"), bEchoedIncludeAbstract);
	}
	TestTrue(TEXT("include_abstract=true is echoed"), bEchoedIncludeAbstract);

	const TSharedPtr<FJsonObject>* BaseEntry = FindClassDiscoveryEntry(Result, TEXT("DataAsset"));
	TestNotNull(TEXT("The UDataAsset base class is listed when abstract classes are included"), BaseEntry);
	if (BaseEntry != nullptr)
	{
		bool bAbstract = false;
		(*BaseEntry)->TryGetBoolField(TEXT("abstract"), bAbstract);
		TestTrue(TEXT("The UDataAsset base class reports abstract=true"), bAbstract);

		FString ClassPath;
		(*BaseEntry)->TryGetStringField(TEXT("class_path"), ClassPath);
		TestEqual(
			TEXT("The base class path is the engine UDataAsset class"),
			ClassPath,
			FString(TEXT("/Script/Engine.DataAsset")));
	}

	TestNotNull(
		TEXT("The concrete fixture class is still listed"),
		FindClassDiscoveryEntry(Result, TEXT("CortexTestDataAsset")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexListDataAssetClassesPathFilterTest,
	"Cortex.Data.DataAsset.ListClasses.PathFilter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexListDataAssetClassesPathFilterTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("path_filter"), TEXT("/Script/CortexData"));

	FCortexDataCommandHandler Handler;
	const FCortexCommandResult Result = Handler.Execute(TEXT("list_data_asset_classes"), Params);
	TestTrue(TEXT("A class path filter should succeed"), Result.bSuccess);

	const TArray<TSharedPtr<FJsonValue>>* Classes = nullptr;
	TestTrue(
		TEXT("The filtered read returns a classes array"),
		Result.Data.IsValid() && Result.Data->TryGetArrayField(TEXT("classes"), Classes) && Classes != nullptr);

	bool bAllInsideFilter = true;
	if (Classes != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& Value : *Classes)
		{
			const TSharedPtr<FJsonObject>* Entry = nullptr;
			FString ClassPath;
			if (!Value.IsValid() || !Value->TryGetObject(Entry) || Entry == nullptr
				|| !(*Entry)->TryGetStringField(TEXT("class_path"), ClassPath)
				|| !ClassPath.StartsWith(TEXT("/Script/CortexData")))
			{
				bAllInsideFilter = false;
				break;
			}
		}
	}
	TestTrue(TEXT("Every filtered entry lives under the requested prefix"), bAllInsideFilter);
	TestNotNull(
		TEXT("The filter keeps the CortexData fixture class"),
		FindClassDiscoveryEntry(Result, TEXT("CortexTestDataAsset")));
	TestNull(
		TEXT("The filter excludes engine classes"),
		FindClassDiscoveryEntry(Result, TEXT("DataAsset")));

	TSharedPtr<FJsonObject> EmptyParams = MakeShared<FJsonObject>();
	EmptyParams->SetStringField(
		TEXT("path_filter"),
		FString::Printf(TEXT("/Script/CortexNoSuchModule_%s"), *Suffix));
	const FCortexCommandResult EmptyResult = Handler.Execute(TEXT("list_data_asset_classes"), EmptyParams);
	TestTrue(TEXT("An unmatched class path filter still succeeds"), EmptyResult.bSuccess);
	if (EmptyResult.bSuccess && EmptyResult.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* EmptyClasses = nullptr;
		EmptyResult.Data->TryGetArrayField(TEXT("classes"), EmptyClasses);
		TestEqual(
			TEXT("An unmatched prefix returns no classes"),
			EmptyClasses != nullptr ? EmptyClasses->Num() : -1,
			0);

		int32 EmptyCount = INDEX_NONE;
		EmptyResult.Data->TryGetNumberField(TEXT("count"), EmptyCount);
		TestEqual(TEXT("The empty result reports count=0"), EmptyCount, 0);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexListDataAssetClassesCreatableTest,
	"Cortex.Data.DataAsset.ListClasses.Creatable",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexListDataAssetClassesCreatableTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString AssetPath = FString::Printf(TEXT("/Game/Temp/CortexTest_ListClasses_%s"), *Suffix);
	CleanupClassDiscoveryDataAsset(AssetPath);

	FCortexDataCommandHandler Handler;
	const FCortexCommandResult ListResult = Handler.Execute(
		TEXT("list_data_asset_classes"), MakeShared<FJsonObject>());
	TestTrue(TEXT("list_data_asset_classes should succeed"), ListResult.bSuccess);

	const TSharedPtr<FJsonObject>* FixtureEntry =
		FindClassDiscoveryEntry(ListResult, TEXT("CortexTestDataAsset"));
	TestNotNull(TEXT("The fixture class is discoverable"), FixtureEntry);
	if (FixtureEntry == nullptr)
	{
		return true;
	}

	FString DiscoveredClassPath;
	(*FixtureEntry)->TryGetStringField(TEXT("class_path"), DiscoveredClassPath);
	TestFalse(TEXT("The discovered class path is non-empty"), DiscoveredClassPath.IsEmpty());

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("class_name"), DiscoveredClassPath);
	CreateParams->SetStringField(TEXT("asset_path"), AssetPath);
	const FCortexCommandResult CreateResult = Handler.Execute(TEXT("create_data_asset"), CreateParams);

	TestTrue(TEXT("A discovered class path can be instantiated"), CreateResult.bSuccess);
	if (CreateResult.bSuccess && CreateResult.Data.IsValid())
	{
		FString ReturnedClass;
		CreateResult.Data->TryGetStringField(TEXT("asset_class"), ReturnedClass);
		TestEqual(TEXT("The created asset uses the discovered class"), ReturnedClass, TEXT("CortexTestDataAsset"));
	}

	// The short name reported by the same entry is accepted too.
	const FString ShortNamePath = FString::Printf(TEXT("/Game/Temp/CortexTest_ListClassesShort_%s"), *Suffix);
	CleanupClassDiscoveryDataAsset(ShortNamePath);
	TSharedPtr<FJsonObject> ShortParams = MakeShared<FJsonObject>();
	ShortParams->SetStringField(TEXT("class_name"), TEXT("CortexTestDataAsset"));
	ShortParams->SetStringField(TEXT("asset_path"), ShortNamePath);
	const FCortexCommandResult ShortResult = Handler.Execute(TEXT("create_data_asset"), ShortParams);
	TestTrue(TEXT("The reported class_name is accepted by create_data_asset"), ShortResult.bSuccess);

	CleanupClassDiscoveryDataAsset(ShortNamePath);
	CleanupClassDiscoveryDataAsset(AssetPath);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexListDataAssetClassesBlueprintTest,
	"Cortex.Data.DataAsset.ListClasses.BlueprintSubclass",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexListDataAssetClassesBlueprintTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString PackagePath = FString::Printf(TEXT("/Game/Temp/CortexTest_BP_ClassDiscovery_%s"), *Suffix);
	const FString BlueprintName = FPackageName::GetShortName(PackagePath);

	// UDataAsset is not Blueprintable; UPrimaryDataAsset is, and it is still a UDataAsset subclass.
	UPackage* Package = CreatePackage(*PackagePath);
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		UPrimaryDataAsset::StaticClass(),
		Package,
		FName(*BlueprintName),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass());
	TestNotNull(TEXT("Blueprint DataAsset subclass created"), Blueprint);
	if (Blueprint == nullptr)
	{
		CortexTest::Retire(Package);
		return true;
	}

	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	UClass* GeneratedClass = Blueprint->GeneratedClass;
	TestNotNull(TEXT("Blueprint generated class exists"), GeneratedClass);
	if (GeneratedClass == nullptr)
	{
		CortexTest::Retire(Blueprint);
		CortexTest::Retire(Package);
		return true;
	}

	const FString GeneratedClassName = GeneratedClass->GetName();
	const FString GeneratedClassPath = GeneratedClass->GetClassPathName().ToString();
	TestTrue(TEXT("Generated class path is the _C class path"), GeneratedClassPath.EndsWith(TEXT("_C")));

	FCortexDataCommandHandler Handler;
	const FCortexCommandResult ListResult = Handler.Execute(
		TEXT("list_data_asset_classes"), MakeShared<FJsonObject>());
	TestTrue(TEXT("list_data_asset_classes should succeed"), ListResult.bSuccess);

	const TSharedPtr<FJsonObject>* Entry = FindClassDiscoveryEntry(ListResult, GeneratedClassName);
	TestNotNull(TEXT("The loaded Blueprint subclass is listed"), Entry);
	if (Entry != nullptr)
	{
		bool bBlueprint = false;
		(*Entry)->TryGetBoolField(TEXT("is_blueprint"), bBlueprint);
		TestTrue(TEXT("A generated Blueprint class reports is_blueprint=true"), bBlueprint);

		bool bAbstract = true;
		(*Entry)->TryGetBoolField(TEXT("abstract"), bAbstract);
		TestFalse(TEXT("A generated Blueprint class is concrete"), bAbstract);

		FString ListedClassPath;
		(*Entry)->TryGetStringField(TEXT("class_path"), ListedClassPath);
		TestEqual(TEXT("The listed path is the generated class path"), ListedClassPath, GeneratedClassPath);
	}

	// The listed Blueprint class path is exactly what create_data_asset accepts.
	const FString AssetPath = FString::Printf(TEXT("/Game/Temp/CortexTest_FromBlueprintClass_%s"), *Suffix);
	CleanupClassDiscoveryDataAsset(AssetPath);
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("class_name"), GeneratedClassPath);
	CreateParams->SetStringField(TEXT("asset_path"), AssetPath);
	const FCortexCommandResult CreateResult = Handler.Execute(TEXT("create_data_asset"), CreateParams);
	TestTrue(TEXT("create_data_asset accepts the listed Blueprint class path"), CreateResult.bSuccess);
	CleanupClassDiscoveryDataAsset(AssetPath);

	CortexTest::Retire(Blueprint);
	CortexTest::Retire(Package);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCreateDataAssetAbstractClassCandidatesTest,
	"Cortex.Data.DataAsset.CreateAbstractClassCandidates",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCreateDataAssetAbstractClassCandidatesTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString AssetPath = FString::Printf(TEXT("/Game/Temp/CortexTest_AbstractCandidates_%s"), *Suffix);
	CleanupClassDiscoveryDataAsset(AssetPath);

	FCortexDataCommandHandler Handler;

	// The refusal must suggest a class the caller can actually instantiate. Take the first
	// concrete class from the same public listing the refusal points at.
	FString ExpectedCandidate;
	const FCortexCommandResult ListResult = Handler.Execute(
		TEXT("list_data_asset_classes"), MakeShared<FJsonObject>());
	const TArray<TSharedPtr<FJsonValue>>* Classes = nullptr;
	if (ListResult.bSuccess && ListResult.Data.IsValid()
		&& ListResult.Data->TryGetArrayField(TEXT("classes"), Classes) && Classes != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& Value : *Classes)
		{
			const TSharedPtr<FJsonObject>* Entry = nullptr;
			if (Value.IsValid() && Value->TryGetObject(Entry) && Entry != nullptr)
			{
				(*Entry)->TryGetStringField(TEXT("class_name"), ExpectedCandidate);
				break;
			}
		}
	}
	TestFalse(TEXT("A concrete DataAsset class exists to suggest"), ExpectedCandidate.IsEmpty());

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("class_name"), TEXT("DataAsset"));
	Params->SetStringField(TEXT("asset_path"), AssetPath);

	const FCortexCommandResult Result = Handler.Execute(TEXT("create_data_asset"), Params);

	TestFalse(TEXT("Creating an abstract DataAsset is refused"), Result.bSuccess);
	TestEqual(TEXT("The refusal keeps INVALID_OPERATION"), Result.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestTrue(
		TEXT("The refusal names a concrete subclass"),
		!ExpectedCandidate.IsEmpty() && Result.ErrorMessage.Contains(ExpectedCandidate));
	TestTrue(
		TEXT("The refusal points at the discovery command"),
		Result.ErrorMessage.Contains(TEXT("list_data_asset_classes")));
	TestNull(
		TEXT("No package is created for the refused abstract class"),
		FindPackage(nullptr, *AssetPath));

	return true;
}
