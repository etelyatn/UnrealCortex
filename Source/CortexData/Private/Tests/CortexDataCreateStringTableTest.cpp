#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexDataCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Internationalization/StringTable.h"
#include "Internationalization/StringTableCore.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/TextBuffer.h"
#include "ObjectTools.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	FString MakeStringTableCreateTestPath(const TCHAR* Prefix, const FString& Suffix)
	{
		return FString::Printf(TEXT("/Game/Temp/%s_%s"), Prefix, *Suffix);
	}

	FString MakeStringTableCreateObjectPath(const FString& PackagePath)
	{
		return FString::Printf(
			TEXT("%s.%s"),
			*PackagePath,
			*FPackageName::GetShortName(PackagePath));
	}

	/** Remove a StringTable created by a create-string-table test (disk first, then the object). */
	void CleanupStringTableCreateTestAsset(const FString& PackagePath)
	{
		const FString PkgName = FPackageName::ObjectPathToPackageName(PackagePath);
		const FString ObjectPath = MakeStringTableCreateObjectPath(PkgName);

		const bool bPackageLoaded = FindPackage(nullptr, *PkgName) != nullptr;
		const bool bPackageOnDisk = FPackageName::DoesPackageExist(PkgName);
		if (!bPackageLoaded && !bPackageOnDisk)
		{
			return;
		}

		const FString Filename = FPackageName::LongPackageNameToFilename(
			PkgName, FPackageName::GetAssetPackageExtension());

		UStringTable* Table = FindObject<UStringTable>(nullptr, *ObjectPath);
		if (Table == nullptr && bPackageOnDisk)
		{
			Table = LoadObject<UStringTable>(nullptr, *ObjectPath);
		}

		// Delete the file first to avoid asset-registry file-watcher races.
		if (FPlatformFileManager::Get().GetPlatformFile().FileExists(*Filename))
		{
			IFileManager::Get().Delete(*Filename);
		}

		if (Table != nullptr)
		{
			UTextBuffer* DeleteGuard = nullptr;
			if (UPackage* Package = Table->GetOutermost())
			{
				DeleteGuard = NewObject<UTextBuffer>(Package, TEXT("__CortexSTDeleteGuard__"), RF_Public);
			}

			TArray<UObject*> ToDelete;
			ToDelete.Add(Table);
			ObjectTools::ForceDeleteObjects(ToDelete, false);

			if (DeleteGuard != nullptr)
			{
				DeleteGuard->ClearFlags(RF_Public | RF_Standalone);
			}
		}
	}

	FCortexCommandResult CreateStringTableThroughHandler(
		FCortexDataCommandHandler& Handler,
		const FString& TablePath,
		const FString* Namespace)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("string_table_path"), TablePath);
		if (Namespace != nullptr)
		{
			Params->SetStringField(TEXT("namespace"), *Namespace);
		}
		return Handler.Execute(TEXT("create_string_table"), Params);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCreateStringTableBasicTest,
	"Cortex.Data.CreateStringTable.CreateBasic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCreateStringTableBasicTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString TestPath = MakeStringTableCreateTestPath(TEXT("CortexTest_ST_Basic"), Suffix);
	const FString FullObjectPath = MakeStringTableCreateObjectPath(TestPath);
	CleanupStringTableCreateTestAsset(TestPath);

	FCortexDataCommandHandler Handler;
	const FCortexCommandResult Result = CreateStringTableThroughHandler(Handler, TestPath, nullptr);

	TestTrue(TEXT("create_string_table should succeed"), Result.bSuccess);
	if (Result.bSuccess && Result.Data.IsValid())
	{
		FString ReturnedPath;
		Result.Data->TryGetStringField(TEXT("string_table_path"), ReturnedPath);
		TestEqual(TEXT("Response reports the full object path"), ReturnedPath, FullObjectPath);

		FString ReturnedNamespace;
		Result.Data->TryGetStringField(TEXT("namespace"), ReturnedNamespace);
		TestEqual(
			TEXT("An omitted namespace defaults to the asset name"),
			ReturnedNamespace,
			FPackageName::GetShortName(TestPath));

		bool bCreated = false;
		Result.Data->TryGetBoolField(TEXT("created"), bCreated);
		TestTrue(TEXT("created flag should be true"), bCreated);
	}

	// The asset loads back and carries the default namespace.
	UStringTable* LoadedTable = nullptr;
	if (FindPackage(nullptr, *TestPath) != nullptr || FPackageName::DoesPackageExist(TestPath))
	{
		LoadedTable = LoadObject<UStringTable>(nullptr, *FullObjectPath);
	}
	TestNotNull(TEXT("Asset should be loadable after create"), LoadedTable);
	if (LoadedTable != nullptr)
	{
		TestEqual(
			TEXT("The StringTable namespace is the asset name"),
			LoadedTable->GetStringTable()->GetNamespace(),
			FPackageName::GetShortName(TestPath));
	}

	const FString Filename = FPackageName::LongPackageNameToFilename(
		TestPath, FPackageName::GetAssetPackageExtension());
	TestTrue(
		TEXT("File should exist on disk"),
		FPlatformFileManager::Get().GetPlatformFile().FileExists(*Filename));

	// A data-only workflow can now start: the created table is visible to list_string_tables.
	const FCortexCommandResult ListResult = Handler.Execute(TEXT("list_string_tables"), MakeShared<FJsonObject>());
	TestTrue(TEXT("list_string_tables should succeed after create"), ListResult.bSuccess);
	if (ListResult.bSuccess && ListResult.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Tables = nullptr;
		TestTrue(
			TEXT("list_string_tables returns a string_tables array"),
			ListResult.Data->TryGetArrayField(TEXT("string_tables"), Tables) && Tables != nullptr);

		bool bFound = false;
		if (Tables != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Tables)
			{
				const TSharedPtr<FJsonObject>* Entry = nullptr;
				FString EntryPath;
				if (Value.IsValid() && Value->TryGetObject(Entry) && Entry != nullptr
					&& (*Entry)->TryGetStringField(TEXT("path"), EntryPath)
					&& EntryPath == FullObjectPath)
				{
					bFound = true;
					FString EntryNamespace;
					(*Entry)->TryGetStringField(TEXT("namespace"), EntryNamespace);
					TestEqual(
						TEXT("list_string_tables reports the created namespace"),
						EntryNamespace,
						FPackageName::GetShortName(TestPath));
					break;
				}
			}
		}
		TestTrue(TEXT("The created table is listed by list_string_tables"), bFound);
	}

	// Structured translation writes work on the created table without an editor detour.
	TSharedPtr<FJsonObject> SetParams = MakeShared<FJsonObject>();
	SetParams->SetStringField(TEXT("string_table_path"), FullObjectPath);
	SetParams->SetStringField(TEXT("key"), TEXT("greeting.hello"));
	SetParams->SetStringField(TEXT("text"), TEXT("Hello from create_string_table"));
	const FCortexCommandResult SetResult = Handler.Execute(TEXT("set_translation"), SetParams);
	TestTrue(TEXT("set_translation should succeed on the created table"), SetResult.bSuccess);

	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("string_table_path"), FullObjectPath);
	const FCortexCommandResult GetResult = Handler.Execute(TEXT("get_translations"), GetParams);
	TestTrue(TEXT("get_translations should succeed on the created table"), GetResult.bSuccess);
	if (GetResult.bSuccess && GetResult.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		TestTrue(
			TEXT("get_translations returns an entries array"),
			GetResult.Data->TryGetArrayField(TEXT("entries"), Entries) && Entries != nullptr);

		bool bFoundEntry = false;
		if (Entries != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Entries)
			{
				const TSharedPtr<FJsonObject>* Entry = nullptr;
				FString Key;
				if (Value.IsValid() && Value->TryGetObject(Entry) && Entry != nullptr
					&& (*Entry)->TryGetStringField(TEXT("key"), Key)
					&& Key == TEXT("greeting.hello"))
				{
					bFoundEntry = true;
					FString SourceString;
					(*Entry)->TryGetStringField(TEXT("source_string"), SourceString);
					TestEqual(
						TEXT("The written translation is readable"),
						SourceString,
						TEXT("Hello from create_string_table"));
					break;
				}
			}
		}
		TestTrue(TEXT("The translation written after create is readable"), bFoundEntry);
	}

	CleanupStringTableCreateTestAsset(TestPath);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCreateStringTableNamespaceTest,
	"Cortex.Data.CreateStringTable.CreateWithNamespace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCreateStringTableNamespaceTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString TestPath = MakeStringTableCreateTestPath(TEXT("CortexTest_ST_Namespace"), Suffix);
	const FString FullObjectPath = MakeStringTableCreateObjectPath(TestPath);
	const FString Namespace = FString::Printf(TEXT("CortexCreateStringTable_%s"), *Suffix);
	CleanupStringTableCreateTestAsset(TestPath);

	FCortexDataCommandHandler Handler;
	const FCortexCommandResult Result = CreateStringTableThroughHandler(Handler, TestPath, &Namespace);

	TestTrue(TEXT("create_string_table with a namespace should succeed"), Result.bSuccess);
	if (Result.bSuccess && Result.Data.IsValid())
	{
		FString ReturnedNamespace;
		Result.Data->TryGetStringField(TEXT("namespace"), ReturnedNamespace);
		TestEqual(TEXT("Response echoes the explicit namespace"), ReturnedNamespace, Namespace);
	}

	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("string_table_path"), FullObjectPath);
	const FCortexCommandResult GetResult = Handler.Execute(TEXT("get_translations"), GetParams);
	TestTrue(TEXT("get_translations should report the namespace"), GetResult.bSuccess);
	if (GetResult.bSuccess && GetResult.Data.IsValid())
	{
		FString LoadedNamespace;
		GetResult.Data->TryGetStringField(TEXT("namespace"), LoadedNamespace);
		TestEqual(TEXT("The asset stores the explicit namespace"), LoadedNamespace, Namespace);
	}

	CleanupStringTableCreateTestAsset(TestPath);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCreateStringTableDuplicateTest,
	"Cortex.Data.CreateStringTable.CreateDuplicatePath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCreateStringTableDuplicateTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString TestPath = MakeStringTableCreateTestPath(TEXT("CortexTest_ST_Duplicate"), Suffix);
	CleanupStringTableCreateTestAsset(TestPath);

	FCortexDataCommandHandler Handler;
	const FCortexCommandResult First = CreateStringTableThroughHandler(Handler, TestPath, nullptr);
	TestTrue(TEXT("First create should succeed"), First.bSuccess);

	const FCortexCommandResult Second = CreateStringTableThroughHandler(Handler, TestPath, nullptr);
	TestFalse(TEXT("Duplicate create should fail"), Second.bSuccess);
	TestEqual(TEXT("Duplicate refusal is ASSET_ALREADY_EXISTS"), Second.ErrorCode, CortexErrorCodes::AssetAlreadyExists);

	CleanupStringTableCreateTestAsset(TestPath);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCreateStringTableInvalidPathTest,
	"Cortex.Data.CreateStringTable.CreateInvalidPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCreateStringTableInvalidPathTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	FCortexDataCommandHandler Handler;

	const FString BareName = FString::Printf(TEXT("ST_NoRoot_%s"), *Suffix);
	const FCortexCommandResult BareResult = CreateStringTableThroughHandler(Handler, BareName, nullptr);
	TestFalse(TEXT("create_string_table refuses a path without a mount root"), BareResult.bSuccess);
	TestEqual(TEXT("No-root refusal is INVALID_FIELD"), BareResult.ErrorCode, CortexErrorCodes::InvalidField);
	TestNull(TEXT("No package is created for the bare name"), FindPackage(nullptr, *BareName));

	const FString RelativePath = FString::Printf(TEXT("Game/Temp/ST_NoRoot_%s"), *Suffix);
	const FCortexCommandResult RelativeResult = CreateStringTableThroughHandler(Handler, RelativePath, nullptr);
	TestFalse(TEXT("create_string_table refuses a relative path"), RelativeResult.bSuccess);
	TestEqual(TEXT("Relative refusal is INVALID_FIELD"), RelativeResult.ErrorCode, CortexErrorCodes::InvalidField);
	TestNull(TEXT("No package is created for the relative path"), FindPackage(nullptr, *RelativePath));

	const FString DoubleSlash = FString::Printf(TEXT("/Game/Temp//ST_DoubleSlash_%s"), *Suffix);
	const FCortexCommandResult DoubleSlashResult = CreateStringTableThroughHandler(Handler, DoubleSlash, nullptr);
	TestFalse(TEXT("create_string_table refuses a double slash"), DoubleSlashResult.bSuccess);
	TestEqual(TEXT("Double-slash refusal is INVALID_FIELD"), DoubleSlashResult.ErrorCode, CortexErrorCodes::InvalidField);

	const FString EnginePath = FString::Printf(TEXT("/Engine/CortexTest_ST_%s"), *Suffix);
	const FCortexCommandResult EngineResult = CreateStringTableThroughHandler(Handler, EnginePath, nullptr);
	TestFalse(TEXT("create_string_table refuses /Engine"), EngineResult.bSuccess);
	TestEqual(TEXT("Engine refusal is INVALID_FIELD"), EngineResult.ErrorCode, CortexErrorCodes::InvalidField);
	TestNull(TEXT("No package is created under /Engine"), FindPackage(nullptr, *EnginePath));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCreateStringTableEmptyNamespaceTest,
	"Cortex.Data.CreateStringTable.CreateEmptyNamespace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCreateStringTableEmptyNamespaceTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString TestPath = MakeStringTableCreateTestPath(TEXT("CortexTest_ST_EmptyNamespace"), Suffix);
	CleanupStringTableCreateTestAsset(TestPath);

	const FString EmptyNamespace;
	FCortexDataCommandHandler Handler;
	const FCortexCommandResult Result = CreateStringTableThroughHandler(Handler, TestPath, &EmptyNamespace);

	TestFalse(TEXT("An explicitly empty namespace is refused"), Result.bSuccess);
	TestEqual(TEXT("Empty namespace refusal is INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	TestNull(TEXT("No package is created for an empty namespace"), FindPackage(nullptr, *TestPath));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCreateStringTableMissingPathTest,
	"Cortex.Data.CreateStringTable.CreateMissingPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCreateStringTableMissingPathTest::RunTest(const FString& Parameters)
{
	FCortexDataCommandHandler Handler;
	const FCortexCommandResult Result = Handler.Execute(TEXT("create_string_table"), MakeShared<FJsonObject>());

	TestFalse(TEXT("create_string_table requires string_table_path"), Result.bSuccess);
	TestEqual(TEXT("Missing path refusal is INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCreateStringTableSaveFailureTest,
	"Cortex.Data.CreateStringTable.CreateSaveFailure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCreateStringTableSaveFailureTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString TestPath = MakeStringTableCreateTestPath(TEXT("CortexTest_ST_SaveFailure"), Suffix);
	const FString FullObjectPath = MakeStringTableCreateObjectPath(TestPath);
	CleanupStringTableCreateTestAsset(TestPath);

	IFileManager& FileManager = IFileManager::Get();
	IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
	const FString Filename = FPackageName::LongPackageNameToFilename(
		TestPath, FPackageName::GetAssetPackageExtension());

	// A read-only directory at the package filename is not a package, so the name stays free, but
	// SavePackage refuses to replace it. The engine logs one error and one warning per refusal.
	AddExpectedError(TEXT("as it is read only"), EAutomationExpectedErrorFlags::Contains, 1);
	AddExpectedMessage(TEXT("Error saving"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);

	TestTrue(TEXT("Blocking directory created"), FileManager.MakeDirectory(*Filename, true));
	TestTrue(TEXT("Blocking directory made read-only"), PlatformFile.SetReadOnly(*Filename, true));

	FCortexDataCommandHandler Handler;
	const FCortexCommandResult Result = CreateStringTableThroughHandler(Handler, TestPath, nullptr);
	TestFalse(TEXT("create_string_table reports the refused save"), Result.bSuccess);
	TestEqual(TEXT("create_string_table uses SAVE_FAILED"), Result.ErrorCode, CortexErrorCodes::SaveFailed);
	TestFalse(TEXT("create_string_table leaves no package on disk"), FPackageName::DoesPackageExist(TestPath));

	// The refused create leaves a transient object behind; drop it and the blocker.
	if (UObject* Asset = FindObject<UObject>(nullptr, *FullObjectPath))
	{
		UPackage* Package = Asset->GetPackage();
		Asset->ClearFlags(RF_Public | RF_Standalone);
		Asset->MarkAsGarbage();
		Package->SetDirtyFlag(false);
		Package->MarkAsGarbage();
	}

	PlatformFile.SetReadOnly(*Filename, false);
	FileManager.DeleteDirectory(*Filename, false, true);

	TArray<FString> TempFiles;
	FileManager.FindFiles(TempFiles, *(FPaths::ProjectSavedDir() / TEXT("*.tmp")), true, false);
	for (const FString& TempFile : TempFiles)
	{
		if (TempFile.Contains(TEXT("SaveFailure")))
		{
			FileManager.Delete(*(FPaths::ProjectSavedDir() / TempFile));
		}
	}

	return true;
}
