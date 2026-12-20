// Issue 443: GameplayTag source-aware authoring commands.

#include "Misc/AutomationTest.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexCommandRouter.h"
#include "CortexDataCommandHandler.h"
#include "CortexGameplayTagAuthoringTestTypes.h"
#include "CortexSettings.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/DataTable.h"
#include "GameplayTagsManager.h"
#include "GameplayTagsSettings.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/App.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "NativeGameplayTags.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace CortexIssue443TagTest
{
	constexpr int32 MaxTestAssets = 8;

	inline TSharedPtr<FJsonObject> MakeObj()
	{
		return MakeShared<FJsonObject>();
	}

	inline TSharedPtr<FJsonObject> TagParams(const FString& Tag)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("tag"), Tag);
		return Params;
	}

	inline FCortexCommandResult ExecTag(FCortexCommandRouter& Router, const FString& Command, const TSharedPtr<FJsonObject>& Params = nullptr)
	{
		return Router.Execute(Command, Params.IsValid() ? Params : MakeShared<FJsonObject>());
	}

	inline FGameplayTag MakeRawTag(const FString& TagString)
	{
		FGameplayTag Result;
		FName TagName(*TagString);
		TArray<uint8> Bytes;
		{
			FMemoryWriter Writer(Bytes);
			Writer << TagName;
		}
		{
			FMemoryReader Reader(Bytes);
			Reader << Result;
		}
		return Result;
	}

	inline bool TryObject(const TSharedPtr<FJsonValue>& Value, TSharedPtr<FJsonObject>& OutObject)
	{
		const TSharedPtr<FJsonObject>* Object = nullptr;
		if (Value.IsValid() && Value->TryGetObject(Object) && Object != nullptr && Object->IsValid())
		{
			OutObject = *Object;
			return true;
		}
		return false;
	}

	inline bool FindSourceByPathSubstring(FCortexCommandRouter& Router, const FString& PathSubstring, TSharedPtr<FJsonObject>& OutSource)
	{
		const FCortexCommandResult Result = ExecTag(Router, TEXT("data.list_gameplay_tag_sources"));
		if (!Result.bSuccess || !Result.Data.IsValid())
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* Sources = nullptr;
		if (!Result.Data->TryGetArrayField(TEXT("sources"), Sources) || Sources == nullptr)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Sources)
		{
			TSharedPtr<FJsonObject> Entry;
			FString Kind;
			FString Path;
			if (TryObject(Value, Entry)
				&& Entry->TryGetStringField(TEXT("kind"), Kind) && Kind == TEXT("data_table")
				&& Entry->TryGetStringField(TEXT("path"), Path) && Path.Contains(PathSubstring))
			{
				OutSource = Entry;
				return true;
			}
		}
		return false;
	}

	inline bool TryGetUniqueSource(FCortexCommandRouter& Router, const FString& SourceName, TSharedPtr<FJsonObject>& OutSource, FCortexCommandResult& OutResult)
	{
		OutResult = ExecTag(Router, TEXT("data.list_gameplay_tag_sources"));
		if (!OutResult.bSuccess || !OutResult.Data.IsValid())
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* Sources = nullptr;
		if (!OutResult.Data->TryGetArrayField(TEXT("sources"), Sources) || Sources == nullptr)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Sources)
		{
			TSharedPtr<FJsonObject> Entry;
			FString Name;
			if (TryObject(Value, Entry)
				&& Entry->TryGetStringField(TEXT("name"), Name) && Name == SourceName)
			{
				OutSource = Entry;
				return true;
			}
		}
		return false;
	}

	inline bool SourceHasReferenceToAsset(const TSharedPtr<FJsonObject>& Data, const FString& ArrayKey, const FString& AssetSubstring)
	{
		if (!Data.IsValid())
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* References = nullptr;
		if (!Data->TryGetArrayField(ArrayKey, References) || References == nullptr)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *References)
		{
			TSharedPtr<FJsonObject> Entry;
			FString Asset;
			if (TryObject(Value, Entry)
				&& Entry->TryGetStringField(TEXT("asset"), Asset) && Asset.Contains(AssetSubstring))
			{
				return true;
			}
		}
		return false;
	}

	inline bool JsonArrayContainsString(const TSharedPtr<FJsonObject>& Object, const FString& Field, const FString& Expected)
	{
		if (!Object.IsValid())
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Object->TryGetArrayField(Field, Values) || Values == nullptr)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			FString Text;
			if (Value.IsValid() && Value->TryGetString(Text) && Text.Equals(Expected, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		return false;
	}

	inline bool FindTagEntry(FCortexCommandRouter& Router, const FString& Tag, TSharedPtr<FJsonObject>& OutEntry)
	{
		const FCortexCommandResult Result = ExecTag(Router, TEXT("data.list_gameplay_tags"));
		if (!Result.bSuccess || !Result.Data.IsValid())
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* Tags = nullptr;
		if (!Result.Data->TryGetArrayField(TEXT("tags"), Tags) || Tags == nullptr)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Tags)
		{
			TSharedPtr<FJsonObject> Entry;
			FString EntryTag;
			if (TryObject(Value, Entry)
				&& Entry->TryGetStringField(TEXT("tag"), EntryTag) && EntryTag.Equals(Tag, ESearchCase::IgnoreCase))
			{
				OutEntry = Entry;
				return true;
			}
		}
		return false;
	}

	struct FFixture
	{
		FString Suffix;
		FString TempRoot;
		FString SourceFile;
		FString SourceName;
		FString RootTag;
		FString ChildTag;
		FString RestrictedSourceName;
		FString RestrictedFile;
		FString RestrictedSeedTag;
		FString ContentDir;
		TArray<FSoftObjectPath> SavedTableList;
		TArray<FRestrictedConfigInfo> SavedRestricted;
		TMap<FString, FString> SavedPrefixMap;
		TArray<UObject*> CreatedAssets;
		TArray<FString> CreatedFiles;
		bool bInitialized = false;
		bool bRemovedSearchPath = false;

		FString MakeTag(const FString& Leaf) const
		{
			return FString::Printf(TEXT("Cortex.TagAuth.%s.%s"), *Suffix, *Leaf);
		}

		FString NewAssetName(const FString& Base) const
		{
			return FString::Printf(TEXT("%s_%s"), *Base, *Suffix);
		}

		FString AssetPackage(const FString& Name) const
		{
			return FString::Printf(TEXT("%s/%s"), *ContentDir, *Name);
		}

		void Init()
		{
			Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
			TempRoot = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("CortexGameplayTagAuthoring"), Suffix);
			SourceName = FString::Printf(TEXT("TagSource_%s.ini"), *Suffix);
			SourceFile = FPaths::Combine(TempRoot, SourceName);
			RootTag = MakeTag(TEXT("Root"));
			ChildTag = RootTag + TEXT(".Child");
			ContentDir = FString::Printf(TEXT("/Game/Temp/CortexTagAuthoringTest_%s"), *Suffix);

			IFileManager::Get().MakeDirectory(*TempRoot, true);

			const UGameplayTagsSettings* Settings = GetDefault<UGameplayTagsSettings>();
			SavedTableList = Settings->GameplayTagTableList;
			SavedRestricted = Settings->RestrictedConfigFiles;
			SavedPrefixMap = GetDefault<UCortexSettings>()->TagPrefixToIniFile;

			RestrictedSourceName = FString::Printf(TEXT("RestrictedSource_%s.ini"), *Suffix);
			RestrictedFile = FPaths::Combine(TempRoot, RestrictedSourceName);
			RestrictedSeedTag = MakeTag(TEXT("RestrictedSeed"));

			// Plain array keys (no '+' operator) so the standalone config read path loads rows.
			const FString Contents = FString::Printf(
				TEXT("[/Script/GameplayTags.GameplayTagsList]\n")
				TEXT("GameplayTagList=(Tag=\"%s\",DevComment=\"seed root\")\n")
				TEXT("GameplayTagList=(Tag=\"%s\",DevComment=\"seed child\")\n")
				TEXT("[/Script/GameplayTags.GameplayTagsSettings]\n")
				TEXT("RestrictedConfigFiles=(RestrictedConfigName=\"%s\",Owners=(\"CortexTest\"))\n"),
				*RootTag, *ChildTag, *RestrictedSourceName);
			FFileHelper::SaveStringToFile(Contents, *SourceFile);
			GConfig->LoadFile(FConfigCacheIni::NormalizeConfigIniPath(SourceFile));

			const FString RestrictedContents = FString::Printf(
				TEXT("[/Script/GameplayTags.RestrictedGameplayTagsList]\n")
				TEXT("RestrictedGameplayTagList=(Tag=\"%s\",DevComment=\"restricted seed\",bAllowNonRestrictedChildren=False)\n"),
				*RestrictedSeedTag);
			FFileHelper::SaveStringToFile(RestrictedContents, *RestrictedFile);
			GConfig->LoadFile(FConfigCacheIni::NormalizeConfigIniPath(RestrictedFile));

			bInitialized = true;
			UGameplayTagsManager& Manager = UGameplayTagsManager::Get();
			Manager.AddTagIniSearchPath(TempRoot);
			Manager.EditorRefreshGameplayTagTree();
		}

		void Cleanup()
		{
			if (!bInitialized)
			{
				return;
			}
			UGameplayTagsManager& Manager = UGameplayTagsManager::Get();
			// Clear read-only bits on temp files so deletion cannot fail on Windows.
			TArray<FString> Files;
			IFileManager::Get().FindFilesRecursive(Files, *TempRoot, TEXT("*"), true, false);
			for (const FString& File : Files)
			{
				FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*File, false);
			}
			IFileManager::Get().DeleteDirectory(*TempRoot, false, true);
			for (const FString& File : CreatedFiles)
			{
				FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*File, false);
				IFileManager::Get().Delete(*File, false, true);
			}
			for (UObject* Asset : CreatedAssets)
			{
				if (IsValid(Asset))
				{
					UPackage* Package = Asset->GetOutermost();
					Asset->MarkAsGarbage();
					if (Package != nullptr && Package != GetTransientPackage())
					{
						Package->MarkAsGarbage();
					}
				}
			}
			UGameplayTagsSettings* MutableSettings = GetMutableDefault<UGameplayTagsSettings>();
			MutableSettings->GameplayTagTableList = SavedTableList;
			MutableSettings->RestrictedConfigFiles = SavedRestricted;
			GetMutableDefault<UCortexSettings>()->TagPrefixToIniFile = SavedPrefixMap;
			bRemovedSearchPath = Manager.RemoveTagIniSearchPath(TempRoot);
			Manager.EditorRefreshGameplayTagTree();
			CreatedAssets.Reset();
			CreatedFiles.Reset();
			bInitialized = false;
		}

		UDataTable* CreateRowTableWithRawTag(const FString& AssetBase, const FString& RawTag)
		{
			const FString AssetName = NewAssetName(AssetBase);
			const FString PackageName = AssetPackage(AssetName);
			const FString ObjectName = AssetName;
			UPackage* Package = CreatePackage(*PackageName);
			UDataTable* Table = NewObject<UDataTable>(Package, FName(*ObjectName), RF_Public | RF_Standalone);
			if (Table == nullptr)
			{
				return nullptr;
			}
			Table->RowStruct = FCortexGameplayTagAuthoringTestRow::StaticStruct();
			FCortexGameplayTagAuthoringTestRow Row;
			Row.Tag = MakeRawTag(RawTag);
			Row.Note = TEXT("reference row");
			Table->AddRow(TEXT("Row1"), Row);

			const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
			Package->MarkPackageDirty();
			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			SaveArgs.SaveFlags = SAVE_NoError;
			if (!UPackage::SavePackage(Package, Table, *Filename, SaveArgs))
			{
				Table->MarkAsGarbage();
				Package->MarkAsGarbage();
				return nullptr;
			}
			if (IAssetRegistry* Registry = IAssetRegistry::Get())
			{
				Registry->ScanFilesSynchronous({ Filename }, true);
			}
			CreatedAssets.Add(Table);
			CreatedFiles.Add(Filename);
			return Table;
		}

		FString TablePath(const FString& AssetBase) const
		{
			const FString AssetName = NewAssetName(AssetBase);
			return FString::Printf(TEXT("%s/%s.%s"), *ContentDir, *AssetName, *AssetName);
		}

		FString CreateTagTableAsset(const FString& AssetBase, const TArray<FGameplayTagTableRow>& Rows)
		{
			const FString AssetName = NewAssetName(AssetBase);
			const FString PackageName = AssetPackage(AssetName);
			UPackage* Package = CreatePackage(*PackageName);
			UDataTable* Table = NewObject<UDataTable>(Package, FName(*AssetName), RF_Public | RF_Standalone);
			if (Table == nullptr)
			{
				return FString();
			}
			Table->RowStruct = FGameplayTagTableRow::StaticStruct();
			for (int32 Index = 0; Index < Rows.Num(); ++Index)
			{
				Table->AddRow(FName(*FString::Printf(TEXT("Row%d"), Index + 1)), Rows[Index]);
			}
			const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
			Package->MarkPackageDirty();
			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			SaveArgs.SaveFlags = SAVE_NoError;
			if (!UPackage::SavePackage(Package, Table, *Filename, SaveArgs))
			{
				Table->MarkAsGarbage();
				Package->MarkAsGarbage();
				return FString();
			}
			if (IAssetRegistry* Registry = IAssetRegistry::Get())
			{
				Registry->ScanFilesSynchronous({ Filename }, true);
			}
			CreatedAssets.Add(Table);
			CreatedFiles.Add(Filename);
			return PackageName;
		}
	};

	inline FCortexCommandRouter MakeRouter()
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(
			TEXT("data"),
			TEXT("Cortex Data"),
			TEXT("1.0.1"),
			MakeShared<FCortexDataCommandHandler>());
		return Router;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGameplayTagAuthoringSourcesAndGetTest,
	"Cortex.Data.GameplayTagAuthoring.SourcesAndGet",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexGameplayTagAuthoringSourcesAndGetTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue443TagTest;

	FFixture Fixture;
	Fixture.Init();
	FCortexCommandRouter Router = MakeRouter();

	// --- Source listing: temp ini source ---
	TSharedPtr<FJsonObject> TempSource;
	FCortexCommandResult ListResult;
	const bool bFoundTemp = TryGetUniqueSource(Router, Fixture.SourceName, TempSource, ListResult);
	TestTrue(TEXT("list_gameplay_tag_sources succeeds"), ListResult.bSuccess);
	TestTrue(TEXT("temp ini source listed"), bFoundTemp);
	if (bFoundTemp)
	{
		FString Kind;
		FString Path;
		bool bWritable = false;
		bool bRestricted = true;
		bool bExactCount = false;
		double TagCount = 0.0;
		TempSource->TryGetStringField(TEXT("kind"), Kind);
		TempSource->TryGetStringField(TEXT("path"), Path);
		TempSource->TryGetBoolField(TEXT("writable"), bWritable);
		TempSource->TryGetBoolField(TEXT("restricted"), bRestricted);
		TempSource->TryGetBoolField(TEXT("exact_count"), bExactCount);
		TempSource->TryGetNumberField(TEXT("tag_count"), TagCount);
		TestEqual(TEXT("ini source kind"), Kind, FString(TEXT("ini")));
		TestTrue(TEXT("ini source writable"), bWritable);
		TestFalse(TEXT("ini source not restricted"), bRestricted);
		TestTrue(TEXT("ini source exact count true"), bExactCount);
		TestEqual(TEXT("ini source tag count"), static_cast<int32>(TagCount), 2);
		TestTrue(TEXT("ini source path matches file"), Path.EndsWith(Fixture.SourceName));
	}

	// --- Scoped native tag source ---
	const FString NativeTagName = Fixture.MakeTag(TEXT("Native"));
	FNativeGameplayTag NativeTag(
		FName(TEXT("CortexSandbox")),
		FName(TEXT("CortexSandbox")),
		FName(*NativeTagName),
		TEXT("native test tag"),
		ENativeGameplayTagToken::PRIVATE_USE_MACRO_INSTEAD);
	UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();

	TSharedPtr<FJsonObject> NativeSource;
	FCortexCommandResult NativeListResult;
	const bool bFoundNative = TryGetUniqueSource(Router, TEXT("CortexSandbox"), NativeSource, NativeListResult);
	TestTrue(TEXT("native source listed"), bFoundNative);
	if (bFoundNative)
	{
		FString Kind;
		FString Reason;
		bool bWritable = true;
		bool bExactCount = true;
		double TagCount = 0.0;
		NativeSource->TryGetStringField(TEXT("kind"), Kind);
		NativeSource->TryGetStringField(TEXT("reason"), Reason);
		NativeSource->TryGetBoolField(TEXT("writable"), bWritable);
		NativeSource->TryGetBoolField(TEXT("exact_count"), bExactCount);
		NativeSource->TryGetNumberField(TEXT("tag_count"), TagCount);
		TestEqual(TEXT("native source kind"), Kind, FString(TEXT("native")));
		TestFalse(TEXT("native source read-only"), bWritable);
		TestFalse(TEXT("native source reason present"), Reason.IsEmpty());
		TestFalse(TEXT("native source count not exact"), bExactCount);
		TestTrue(TEXT("native source tag count includes scoped tag"), TagCount >= 1.0);
	}

	// Native source mutations refuse with a clear read-only error.
	{
		TSharedPtr<FJsonObject> AddNativeParams = TagParams(Fixture.MakeTag(TEXT("NativeBlocked")));
		AddNativeParams->SetStringField(TEXT("source"), TEXT("CortexSandbox"));
		const FCortexCommandResult Result = ExecTag(Router, TEXT("data.add_gameplay_tag"), AddNativeParams);
		TestFalse(TEXT("add into native source refuses"), Result.bSuccess);
		TestEqual(TEXT("add native error code"), Result.ErrorCode, FString(TEXT("TAG_SOURCE_READ_ONLY")));

		const FCortexCommandResult RemoveNative = ExecTag(Router, TEXT("data.remove_gameplay_tag"), TagParams(NativeTagName));
		TestFalse(TEXT("remove native tag refuses"), RemoveNative.bSuccess);
		TestEqual(TEXT("remove native error code"), RemoveNative.ErrorCode, FString(TEXT("TAG_SOURCE_READ_ONLY")));

		TSharedPtr<FJsonObject> RenameNativeParams = MakeObj();
		RenameNativeParams->SetStringField(TEXT("from"), NativeTagName);
		RenameNativeParams->SetStringField(TEXT("to"), Fixture.MakeTag(TEXT("NativeRenamed")));
		const FCortexCommandResult RenameNative = ExecTag(Router, TEXT("data.rename_gameplay_tag"), RenameNativeParams);
		TestFalse(TEXT("rename native tag refuses"), RenameNative.bSuccess);
		TestEqual(TEXT("rename native error code"), RenameNative.ErrorCode, FString(TEXT("TAG_SOURCE_READ_ONLY")));
	}

	// --- get_gameplay_tag details ---
	{
		const FCortexCommandResult RootResult = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(Fixture.RootTag));
		TestTrue(TEXT("get root tag succeeds"), RootResult.bSuccess);
		if (RootResult.bSuccess && RootResult.Data.IsValid())
		{
			FString Tag;
			FString Comment;
			FString Source;
			bool bExplicit = false;
			bool bRestricted = true;
			bool bRedirected = true;
			double ChildCount = 0.0;
			RootResult.Data->TryGetStringField(TEXT("tag"), Tag);
			RootResult.Data->TryGetStringField(TEXT("comment"), Comment);
			RootResult.Data->TryGetStringField(TEXT("source"), Source);
			RootResult.Data->TryGetBoolField(TEXT("explicit"), bExplicit);
			RootResult.Data->TryGetBoolField(TEXT("restricted"), bRestricted);
			RootResult.Data->TryGetBoolField(TEXT("redirected"), bRedirected);
			RootResult.Data->TryGetNumberField(TEXT("child_count"), ChildCount);
			TestEqual(TEXT("root tag canonical"), Tag, Fixture.RootTag);
			TestEqual(TEXT("root comment"), Comment, FString(TEXT("seed root")));
			TestTrue(TEXT("root explicit"), bExplicit);
			TestFalse(TEXT("root not restricted"), bRestricted);
			TestFalse(TEXT("root not redirected"), bRedirected);
			TestEqual(TEXT("root direct child count"), static_cast<int32>(ChildCount), 1);
			TestTrue(TEXT("root child listed"), JsonArrayContainsString(RootResult.Data, TEXT("child_tags"), Fixture.ChildTag));
			TestEqual(TEXT("root source"), Source, Fixture.SourceName);

			const TArray<TSharedPtr<FJsonValue>>* Sources = nullptr;
			TestTrue(TEXT("root sources array"), RootResult.Data->TryGetArrayField(TEXT("sources"), Sources));
			bool bFoundSourceDetails = false;
			if (Sources != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Value : *Sources)
				{
					TSharedPtr<FJsonObject> Entry;
					FString Name;
					bool bDefines = false;
					bool bExactOwnership = false;
					if (TryObject(Value, Entry)
						&& Entry->TryGetStringField(TEXT("name"), Name) && Name == Fixture.SourceName)
					{
						Entry->TryGetBoolField(TEXT("defines_explicitly"), bDefines);
						Entry->TryGetBoolField(TEXT("ownership_exact"), bExactOwnership);
						bFoundSourceDetails = true;
						TestTrue(TEXT("seed source defines root explicitly"), bDefines);
						TestTrue(TEXT("seed source ownership exact"), bExactOwnership);
					}
				}
			}
			TestTrue(TEXT("root source details include init source"), bFoundSourceDetails);
		}

		const FCortexCommandResult ChildResult = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(Fixture.ChildTag));
		TestTrue(TEXT("get child tag succeeds"), ChildResult.bSuccess);
		if (ChildResult.bSuccess && ChildResult.Data.IsValid())
		{
			TestTrue(TEXT("child parents include root"), JsonArrayContainsString(ChildResult.Data, TEXT("parent_tags"), Fixture.RootTag));
		}

		const FCortexCommandResult NativeResult = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(NativeTagName));
		TestTrue(TEXT("get native tag succeeds"), NativeResult.bSuccess);
		if (NativeResult.bSuccess && NativeResult.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Sources = nullptr;
			if (NativeResult.Data->TryGetArrayField(TEXT("sources"), Sources) && Sources != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Value : *Sources)
				{
					TSharedPtr<FJsonObject> Entry;
					FString Name;
					if (TryObject(Value, Entry)
						&& Entry->TryGetStringField(TEXT("name"), Name) && Name == TEXT("CortexSandbox"))
					{
						bool bExactOwnership = true;
						Entry->TryGetBoolField(TEXT("ownership_exact"), bExactOwnership);
						TestFalse(TEXT("native source ownership not exact"), bExactOwnership);
					}
				}
			}
		}
	}

	// --- Invalid tags and missing tags ---
	{
		const FString FileBefore = [&Fixture]()
		{
			FString Text;
			FFileHelper::LoadFileToString(Text, *Fixture.SourceFile);
			return Text;
		}();

		TArray<FString> InvalidTags;
		InvalidTags.Add(TEXT(""));
		InvalidTags.Add(TEXT(".A"));
		InvalidTags.Add(TEXT("A."));
		InvalidTags.Add(TEXT("A..B"));
		InvalidTags.Add(TEXT("None"));
		InvalidTags.Add(TEXT("A"));
		InvalidTags.Last() += FString::ChrN(1100, TEXT('x'));
		for (const FString& Invalid : InvalidTags)
		{
			const FCortexCommandResult GetResult = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(Invalid));
			TestFalse(FString::Printf(TEXT("get invalid tag '%s' refuses"), *Invalid.Left(24)), GetResult.bSuccess);
			TestEqual(FString::Printf(TEXT("get invalid tag '%s' code"), *Invalid.Left(24)), GetResult.ErrorCode, FString(TEXT("INVALID_TAG")));

			TSharedPtr<FJsonObject> AddParams = TagParams(Invalid);
			AddParams->SetStringField(TEXT("source"), Fixture.SourceName);
			const FCortexCommandResult AddResult = ExecTag(Router, TEXT("data.add_gameplay_tag"), AddParams);
			TestFalse(FString::Printf(TEXT("add invalid tag '%s' refuses"), *Invalid.Left(24)), AddResult.bSuccess);
			TestEqual(FString::Printf(TEXT("add invalid tag '%s' code"), *Invalid.Left(24)), AddResult.ErrorCode, FString(TEXT("INVALID_TAG")));
		}

		const FCortexCommandResult MissingResult = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(Fixture.MakeTag(TEXT("Missing"))));
		TestFalse(TEXT("get missing tag refuses"), MissingResult.bSuccess);
		TestEqual(TEXT("get missing tag code"), MissingResult.ErrorCode, FString(TEXT("TAG_NOT_FOUND")));

		FString FileAfter;
		FFileHelper::LoadFileToString(FileAfter, *Fixture.SourceFile);
		TestEqual(TEXT("invalid add attempts leave the ini unchanged"), FileAfter, FileBefore);
	}

	Fixture.Cleanup();
	TestTrue(TEXT("temp search path removed"), Fixture.bRemovedSearchPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGameplayTagAuthoringRoundTripTest,
	"Cortex.Data.GameplayTagAuthoring.AddRenameRemoveRoundTrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexGameplayTagAuthoringRoundTripTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue443TagTest;

	FFixture Fixture;
	Fixture.Init();
	FCortexCommandRouter Router = MakeRouter();

	const FString FreshTag = Fixture.MakeTag(TEXT("Fresh"));
	const FString RenamedTag = Fixture.MakeTag(TEXT("Renamed"));
	const FString RefAssetBase = TEXT("DT_TagRef");
	const FString RefAssetName = Fixture.NewAssetName(RefAssetBase);

	// DataTable row holds the raw tag before it is registered; saved so Asset Registry records a reference.
	UDataTable* RefTable = Fixture.CreateRowTableWithRawTag(RefAssetBase, FreshTag);
	TestTrue(TEXT("reference DataTable saved"), RefTable != nullptr);
	if (RefTable == nullptr)
	{
		Fixture.Cleanup();
		return false;
	}
	const FString TablePath = Fixture.TablePath(RefAssetBase);

	// Asset Registry has a searchable-name edge for the raw tag.
	{
		TArray<FAssetIdentifier> Referencers;
		if (IAssetRegistry* Registry = IAssetRegistry::Get())
		{
			Registry->GetReferencers(
				FAssetIdentifier(FGameplayTag::StaticStruct(), FName(*FreshTag)),
				Referencers,
				UE::AssetRegistry::EDependencyCategory::SearchableName);
		}
		TestTrue(TEXT("reference asset registered for the tag"), Referencers.Num() >= 1);
	}

	auto ResolveTags = [&Router, &TablePath](const FString& Tag) -> FCortexCommandResult
	{
		TSharedPtr<FJsonObject> Params = MakeObj();
		Params->SetStringField(TEXT("table_path"), TablePath);
		Params->SetStringField(TEXT("tag_field"), TEXT("Tag"));
		TArray<TSharedPtr<FJsonValue>> Tags;
		Tags.Add(MakeShared<FJsonValueString>(Tag));
		Params->SetArrayField(TEXT("tags"), Tags);
		return ExecTag(Router, TEXT("data.resolve_tags"), Params);
	};

	// Before add: unregistered tag does not resolve even though the row stores it.
	{
		const FCortexCommandResult Result = ResolveTags(FreshTag);
		TestTrue(TEXT("resolve_tags before add succeeds"), Result.bSuccess);
		double ResolvedCount = -1.0;
		if (Result.Data.IsValid())
		{
			Result.Data->TryGetNumberField(TEXT("resolved_count"), ResolvedCount);
		}
		TestEqual(TEXT("resolve_tags before add has no match"), static_cast<int32>(ResolvedCount), 0);
	}

	FString FileBefore;
	FFileHelper::LoadFileToString(FileBefore, *Fixture.SourceFile);

	// --- Add dry run / apply / duplicate ---
	{
		TSharedPtr<FJsonObject> Params = TagParams(FreshTag);
		Params->SetStringField(TEXT("source"), Fixture.SourceName);
		Params->SetStringField(TEXT("comment"), TEXT("fresh tag"));
		Params->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult DryResult = ExecTag(Router, TEXT("data.add_gameplay_tag"), Params);
		TestTrue(TEXT("add dry_run succeeds"), DryResult.bSuccess);
		if (DryResult.Data.IsValid())
		{
			bool bCreated = true;
			bool bWouldCreate = false;
			DryResult.Data->TryGetBoolField(TEXT("created"), bCreated);
			DryResult.Data->TryGetBoolField(TEXT("would_create"), bWouldCreate);
			TestFalse(TEXT("dry_run created false"), bCreated);
			TestTrue(TEXT("dry_run would_create true"), bWouldCreate);
		}
		const FCortexCommandResult StillInvalid = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(FreshTag));
		bool bValid = true;
		if (StillInvalid.Data.IsValid())
		{
			StillInvalid.Data->TryGetBoolField(TEXT("valid"), bValid);
		}
		TestFalse(TEXT("dry_run does not register tag"), bValid);

		FString FileAfterDry;
		FFileHelper::LoadFileToString(FileAfterDry, *Fixture.SourceFile);
		TestEqual(TEXT("dry_run leaves ini unchanged"), FileAfterDry, FileBefore);

		Params->SetBoolField(TEXT("dry_run"), false);
		const FCortexCommandResult AddResult = ExecTag(Router, TEXT("data.add_gameplay_tag"), Params);
		TestTrue(TEXT("add succeeds"), AddResult.bSuccess);
		if (AddResult.Data.IsValid())
		{
			bool bCreated = false;
			AddResult.Data->TryGetBoolField(TEXT("created"), bCreated);
			TestTrue(TEXT("add created true"), bCreated);
		}

		const FCortexCommandResult ValidateResult = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(FreshTag));
		bValid = false;
		if (ValidateResult.Data.IsValid())
		{
			ValidateResult.Data->TryGetBoolField(TEXT("valid"), bValid);
		}
		TestTrue(TEXT("added tag is valid live"), bValid);

		FString FileAfterAdd;
		FFileHelper::LoadFileToString(FileAfterAdd, *Fixture.SourceFile);
		TestTrue(TEXT("added row persisted to ini"), FileAfterAdd.Contains(FString::Printf(TEXT("Tag=\"%s\""), *FreshTag)));
		TestTrue(TEXT("added comment persisted to ini"), FileAfterAdd.Contains(TEXT("fresh tag")));

		const FCortexCommandResult DuplicateResult = ExecTag(Router, TEXT("data.add_gameplay_tag"), Params);
		TestFalse(TEXT("duplicate add refuses"), DuplicateResult.bSuccess);
		TestEqual(TEXT("duplicate add code"), DuplicateResult.ErrorCode, FString(TEXT("TAG_EXISTS")));
		TestTrue(TEXT("duplicate message names source"), DuplicateResult.ErrorMessage.Contains(Fixture.SourceName));
		bool bDetailsNameSource = false;
		if (DuplicateResult.ErrorDetails.IsValid())
		{
			bDetailsNameSource = JsonArrayContainsString(DuplicateResult.ErrorDetails, TEXT("sources"), Fixture.SourceName);
		}
		TestTrue(TEXT("duplicate details name source"), bDetailsNameSource);
	}

	// resolve_tags reflects the add on the same loaded row.
	{
		const FCortexCommandResult Result = ResolveTags(FreshTag);
		TestTrue(TEXT("resolve_tags after add succeeds"), Result.bSuccess);
		double ResolvedCount = -1.0;
		if (Result.Data.IsValid())
		{
			Result.Data->TryGetNumberField(TEXT("resolved_count"), ResolvedCount);
		}
		TestEqual(TEXT("resolve_tags after add matches row"), static_cast<int32>(ResolvedCount), 1);
	}

	// --- Comment editing ---
	{
		TSharedPtr<FJsonObject> CommentParams = TagParams(FreshTag);
		CommentParams->SetStringField(TEXT("comment"), TEXT("edited comment"));
		const FCortexCommandResult CommentResult = ExecTag(Router, TEXT("data.set_gameplay_tag_comment"), CommentParams);
		TestTrue(TEXT("set comment succeeds"), CommentResult.bSuccess);

		const FCortexCommandResult GetResult = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(FreshTag));
		FString Comment;
		if (GetResult.Data.IsValid())
		{
			GetResult.Data->TryGetStringField(TEXT("comment"), Comment);
		}
		TestEqual(TEXT("comment updated live"), Comment, FString(TEXT("edited comment")));
		FString FileText;
		FFileHelper::LoadFileToString(FileText, *Fixture.SourceFile);
		TestTrue(TEXT("comment persisted"), FileText.Contains(TEXT("edited comment")));
	}

	// --- Rename dry run / apply ---
	{
		TSharedPtr<FJsonObject> RenameParams = MakeObj();
		RenameParams->SetStringField(TEXT("from"), FreshTag);
		RenameParams->SetStringField(TEXT("to"), RenamedTag);
		RenameParams->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult DryRename = ExecTag(Router, TEXT("data.rename_gameplay_tag"), RenameParams);
		TestTrue(TEXT("rename dry_run succeeds"), DryRename.bSuccess);
		if (DryRename.Data.IsValid())
		{
			bool bRenamed = true;
			bool bWouldRename = false;
			bool bRedirectAdded = false;
			bool bReferencesRewritten = true;
			double ReferenceCount = 0.0;
			DryRename.Data->TryGetBoolField(TEXT("renamed"), bRenamed);
			DryRename.Data->TryGetBoolField(TEXT("would_rename"), bWouldRename);
			DryRename.Data->TryGetBoolField(TEXT("redirect_added"), bRedirectAdded);
			DryRename.Data->TryGetBoolField(TEXT("references_rewritten"), bReferencesRewritten);
			DryRename.Data->TryGetNumberField(TEXT("reference_count"), ReferenceCount);
			TestFalse(TEXT("dry rename renamed false"), bRenamed);
			TestTrue(TEXT("dry rename would_rename true"), bWouldRename);
			TestTrue(TEXT("dry rename plans redirect"), bRedirectAdded);
			TestFalse(TEXT("rename does not rewrite references"), bReferencesRewritten);
			TestTrue(TEXT("dry rename reports reference count"), ReferenceCount >= 1.0);
			TestTrue(TEXT("dry rename lists referencing asset"), SourceHasReferenceToAsset(DryRename.Data, TEXT("references"), RefAssetName));
		}

		RenameParams->SetBoolField(TEXT("dry_run"), false);
		const FCortexCommandResult RenameResult = ExecTag(Router, TEXT("data.rename_gameplay_tag"), RenameParams);
		TestTrue(TEXT("rename succeeds"), RenameResult.bSuccess);
		if (RenameResult.Data.IsValid())
		{
			bool bRenamed = false;
			bool bRedirectAdded = false;
			RenameResult.Data->TryGetBoolField(TEXT("renamed"), bRenamed);
			RenameResult.Data->TryGetBoolField(TEXT("redirect_added"), bRedirectAdded);
			TestTrue(TEXT("rename renamed true"), bRenamed);
			TestTrue(TEXT("rename added redirect"), bRedirectAdded);
			TestTrue(TEXT("rename lists referencing asset"), SourceHasReferenceToAsset(RenameResult.Data, TEXT("references"), RefAssetName));
		}

		// New name is live; old name redirects to new.
		const FCortexCommandResult ValidateNew = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(RenamedTag));
		bool bNewValid = false;
		if (ValidateNew.Data.IsValid())
		{
			ValidateNew.Data->TryGetBoolField(TEXT("valid"), bNewValid);
		}
		TestTrue(TEXT("renamed tag is valid"), bNewValid);

		const FCortexCommandResult ValidateOld = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(FreshTag));
		bool bOldValid = false;
		if (ValidateOld.Data.IsValid())
		{
			ValidateOld.Data->TryGetBoolField(TEXT("valid"), bOldValid);
		}
		TestTrue(TEXT("old name resolves through redirect"), bOldValid);

		TSharedPtr<FJsonObject> OldEntry;
		TestFalse(TEXT("old tag absent from tag tree"), FindTagEntry(Router, FreshTag, OldEntry));
		TSharedPtr<FJsonObject> NewEntry;
		TestTrue(TEXT("renamed tag present in tag tree"), FindTagEntry(Router, RenamedTag, NewEntry));

		const FCortexCommandResult OldGet = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(FreshTag));
		TestTrue(TEXT("get old name resolves via redirect"), OldGet.bSuccess);
		if (OldGet.bSuccess && OldGet.Data.IsValid())
		{
			FString CanonicalTag;
			bool bRedirected = false;
			OldGet.Data->TryGetStringField(TEXT("tag"), CanonicalTag);
			OldGet.Data->TryGetBoolField(TEXT("redirected"), bRedirected);
			TestEqual(TEXT("redirect resolves to renamed tag"), CanonicalTag, RenamedTag);
			TestTrue(TEXT("get reports redirected"), bRedirected);
		}
	}

	// resolve_tags reflects rename on the same loaded row (old stored name now resolves to new).
	{
		const FCortexCommandResult NewResult = ResolveTags(RenamedTag);
		double ResolvedCount = -1.0;
		if (NewResult.Data.IsValid())
		{
			NewResult.Data->TryGetNumberField(TEXT("resolved_count"), ResolvedCount);
		}
		TestEqual(TEXT("resolve_tags new name matches renamed row"), static_cast<int32>(ResolvedCount), 1);

		const FCortexCommandResult OldResult = ResolveTags(FreshTag);
		ResolvedCount = -1.0;
		if (OldResult.Data.IsValid())
		{
			OldResult.Data->TryGetNumberField(TEXT("resolved_count"), ResolvedCount);
		}
		TestEqual(TEXT("resolve_tags old name matches via redirect"), static_cast<int32>(ResolvedCount), 1);

		const TArray<TSharedPtr<FJsonValue>>* Resolved = nullptr;
		if (OldResult.Data.IsValid() && OldResult.Data->TryGetArrayField(TEXT("resolved"), Resolved) && Resolved != nullptr && Resolved->Num() == 1)
		{
			TSharedPtr<FJsonObject> Row;
			if (TryObject((*Resolved)[0], Row))
			{
				TestTrue(TEXT("matched_tags reports canonical renamed tag"), JsonArrayContainsString(Row, TEXT("matched_tags"), RenamedTag));
			}
		}
	}

	// --- Remove refusal while referenced, then forced removal ---
	{
		TSharedPtr<FJsonObject> RemoveParams = TagParams(RenamedTag);
		RemoveParams->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult DryRemove = ExecTag(Router, TEXT("data.remove_gameplay_tag"), RemoveParams);
		TestFalse(TEXT("remove dry_run refuses while referenced"), DryRemove.bSuccess);
		TestEqual(TEXT("remove refusal code"), DryRemove.ErrorCode, FString(TEXT("HAS_REFERENCES")));
		bool bDetailsReference = false;
		if (DryRemove.ErrorDetails.IsValid())
		{
			bDetailsReference = SourceHasReferenceToAsset(DryRemove.ErrorDetails, TEXT("referencers"), RefAssetName);
		}
		TestTrue(TEXT("remove refusal lists referencer"), bDetailsReference);

		RemoveParams->SetBoolField(TEXT("dry_run"), false);
		const FCortexCommandResult Refused = ExecTag(Router, TEXT("data.remove_gameplay_tag"), RemoveParams);
		TestFalse(TEXT("remove refuses while referenced"), Refused.bSuccess);
		TestEqual(TEXT("remove refusal code apply"), Refused.ErrorCode, FString(TEXT("HAS_REFERENCES")));

		RemoveParams->SetBoolField(TEXT("force"), true);
		const FCortexCommandResult Removed = ExecTag(Router, TEXT("data.remove_gameplay_tag"), RemoveParams);
		TestTrue(TEXT("forced remove succeeds"), Removed.bSuccess);
		if (Removed.Data.IsValid())
		{
			bool bRemoved = false;
			Removed.Data->TryGetBoolField(TEXT("removed"), bRemoved);
			TestTrue(TEXT("removed true"), bRemoved);
			TestTrue(TEXT("forced remove reports referencers"), SourceHasReferenceToAsset(Removed.Data, TEXT("referencers"), RefAssetName));
		}

		const FCortexCommandResult ValidateGone = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(RenamedTag));
		bool bGoneValid = true;
		if (ValidateGone.Data.IsValid())
		{
			ValidateGone.Data->TryGetBoolField(TEXT("valid"), bGoneValid);
		}
		TestFalse(TEXT("removed tag invalid"), bGoneValid);

		const FCortexCommandResult ValidateAliasGone = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(FreshTag));
		bool bAliasValid = true;
		if (ValidateAliasGone.Data.IsValid())
		{
			ValidateAliasGone.Data->TryGetBoolField(TEXT("valid"), bAliasValid);
		}
		TestFalse(TEXT("removed redirect alias invalid"), bAliasValid);

		FString FileText;
		FFileHelper::LoadFileToString(FileText, *Fixture.SourceFile);
		TestFalse(TEXT("removed row absent from ini"), FileText.Contains(FString::Printf(TEXT("Tag=\"%s\""), *RenamedTag)));
		TestFalse(TEXT("removed redirect absent from ini"), FileText.Contains(FString::Printf(TEXT("OldTagName=\"%s\""), *FreshTag)));

		const FCortexCommandResult ResolveGone = ResolveTags(RenamedTag);
		double ResolvedCount = -1.0;
		if (ResolveGone.Data.IsValid())
		{
			ResolveGone.Data->TryGetNumberField(TEXT("resolved_count"), ResolvedCount);
			TestTrue(TEXT("removed tag report unresolved"), JsonArrayContainsString(ResolveGone.Data, TEXT("unresolved_tags"), RenamedTag));
		}
		TestEqual(TEXT("resolve_tags after remove has no match"), static_cast<int32>(ResolvedCount), 0);

		const FCortexCommandResult ResolveAliasGone = ResolveTags(FreshTag);
		ResolvedCount = -1.0;
		if (ResolveAliasGone.Data.IsValid())
		{
			ResolveAliasGone.Data->TryGetNumberField(TEXT("resolved_count"), ResolvedCount);
		}
		TestEqual(TEXT("resolve_tags old alias after remove has no match"), static_cast<int32>(ResolvedCount), 0);
	}

	Fixture.Cleanup();
	TestTrue(TEXT("temp search path removed"), Fixture.bRemovedSearchPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGameplayTagAuthoringTableAndRestrictedTest,
	"Cortex.Data.GameplayTagAuthoring.TableAndRestrictedSources",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexGameplayTagAuthoringTableAndRestrictedTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue443TagTest;

	FFixture Fixture;
	Fixture.Init();
	FCortexCommandRouter Router = MakeRouter();
	UGameplayTagsManager& Manager = UGameplayTagsManager::Get();

	// --- Restricted ini source ---
	{
		TSharedPtr<FJsonObject> RestrictedSource;
		FCortexCommandResult ListResult;
		const bool bFoundRestricted = TryGetUniqueSource(Router, Fixture.RestrictedSourceName, RestrictedSource, ListResult);
		TestTrue(TEXT("restricted source listed"), bFoundRestricted);
		if (bFoundRestricted)
		{
			FString Kind;
			bool bRestricted = false;
			bool bWritable = false;
			bool bExactCount = false;
			double TagCount = 0.0;
			RestrictedSource->TryGetStringField(TEXT("kind"), Kind);
			RestrictedSource->TryGetBoolField(TEXT("restricted"), bRestricted);
			RestrictedSource->TryGetBoolField(TEXT("writable"), bWritable);
			RestrictedSource->TryGetBoolField(TEXT("exact_count"), bExactCount);
			RestrictedSource->TryGetNumberField(TEXT("tag_count"), TagCount);
			TestEqual(TEXT("restricted source kind"), Kind, FString(TEXT("ini")));
			TestTrue(TEXT("restricted source flagged restricted"), bRestricted);
			TestTrue(TEXT("restricted source writable"), bWritable);
			TestTrue(TEXT("restricted source exact count"), bExactCount);
			TestEqual(TEXT("restricted source seed tag count"), static_cast<int32>(TagCount), 1);
		}

		const FCortexCommandResult SeedGet = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(Fixture.RestrictedSeedTag));
		TestTrue(TEXT("restricted seed tag readable"), SeedGet.bSuccess);
		if (SeedGet.Data.IsValid())
		{
			bool bRestricted = false;
			SeedGet.Data->TryGetBoolField(TEXT("restricted"), bRestricted);
			TestTrue(TEXT("restricted seed tag flagged restricted"), bRestricted);
		}

		const FString RestrictedChild = Fixture.RestrictedSeedTag + TEXT(".Child");
		TSharedPtr<FJsonObject> AddParams = TagParams(RestrictedChild);
		AddParams->SetStringField(TEXT("source"), Fixture.RestrictedSourceName);
		AddParams->SetBoolField(TEXT("restricted"), true);
		AddParams->SetStringField(TEXT("comment"), TEXT("restricted child"));
		const FCortexCommandResult AddResult = ExecTag(Router, TEXT("data.add_gameplay_tag"), AddParams);
		TestTrue(TEXT("restricted child add succeeds"), AddResult.bSuccess);

		const FCortexCommandResult ValidateResult = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(RestrictedChild));
		bool bValid = false;
		if (ValidateResult.Data.IsValid())
		{
			ValidateResult.Data->TryGetBoolField(TEXT("valid"), bValid);
		}
		TestTrue(TEXT("restricted child valid"), bValid);

		// Restricted flag must match the source kind.
		{
			TSharedPtr<FJsonObject> WrongSource = TagParams(Fixture.MakeTag(TEXT("RestrictedMismatch")));
			WrongSource->SetStringField(TEXT("source"), Fixture.SourceName);
			WrongSource->SetBoolField(TEXT("restricted"), true);
			const FCortexCommandResult Result = ExecTag(Router, TEXT("data.add_gameplay_tag"), WrongSource);
			TestFalse(TEXT("restricted=true on normal ini source refuses"), Result.bSuccess);
			TestEqual(TEXT("restricted mismatch error"), Result.ErrorCode, FString(TEXT("INVALID_OPERATION")));

			TSharedPtr<FJsonObject> WrongRestricted = TagParams(Fixture.MakeTag(TEXT("NormalMismatch")));
			WrongRestricted->SetStringField(TEXT("source"), Fixture.RestrictedSourceName);
			const FCortexCommandResult Result2 = ExecTag(Router, TEXT("data.add_gameplay_tag"), WrongRestricted);
			TestFalse(TEXT("restricted=false on restricted source refuses"), Result2.bSuccess);
			TestEqual(TEXT("normal mismatch error"), Result2.ErrorCode, FString(TEXT("INVALID_OPERATION")));
		}

		// Restricted hierarchy rules.
		{
			TSharedPtr<FJsonObject> UnderNormal = TagParams(Fixture.RootTag + TEXT(".RestrictedChild"));
			UnderNormal->SetStringField(TEXT("source"), Fixture.RestrictedSourceName);
			UnderNormal->SetBoolField(TEXT("restricted"), true);
			const FCortexCommandResult Result = ExecTag(Router, TEXT("data.add_gameplay_tag"), UnderNormal);
			TestFalse(TEXT("restricted tag under non-restricted parent refuses"), Result.bSuccess);
			TestEqual(TEXT("restricted hierarchy error"), Result.ErrorCode, FString(TEXT("INVALID_OPERATION")));

			TSharedPtr<FJsonObject> UnderRestricted = TagParams(Fixture.RestrictedSeedTag + TEXT(".NormalChild"));
			UnderRestricted->SetStringField(TEXT("source"), Fixture.SourceName);
			const FCortexCommandResult Result2 = ExecTag(Router, TEXT("data.add_gameplay_tag"), UnderRestricted);
			TestFalse(TEXT("non-restricted child under restricted parent refuses"), Result2.bSuccess);
			TestEqual(TEXT("non-restricted hierarchy error"), Result2.ErrorCode, FString(TEXT("INVALID_OPERATION")));

			// Making an implicit parent explicit as restricted must also validate surviving children.
			const FString OrphanParent = Fixture.MakeTag(TEXT("OrphanParent"));
			const FString OrphanChild = OrphanParent + TEXT(".Leaf");
			TSharedPtr<FJsonObject> AddChild = TagParams(OrphanChild);
			AddChild->SetStringField(TEXT("source"), Fixture.SourceName);
			TestTrue(TEXT("ordinary descendant add succeeds"), ExecTag(Router, TEXT("data.add_gameplay_tag"), AddChild).bSuccess);
			TSharedPtr<FJsonObject> AddRestrictedParent = TagParams(OrphanParent);
			AddRestrictedParent->SetStringField(TEXT("source"), Fixture.RestrictedSourceName);
			AddRestrictedParent->SetBoolField(TEXT("restricted"), true);
			const FCortexCommandResult ParentResult = ExecTag(Router, TEXT("data.add_gameplay_tag"), AddRestrictedParent);
			TestFalse(TEXT("restricted parent over ordinary descendant refuses"), ParentResult.bSuccess);
			TestEqual(TEXT("descendant hierarchy error"), ParentResult.ErrorCode, FString(TEXT("INVALID_OPERATION")));
			TestTrue(TEXT("ordinary descendant cleanup succeeds"), ExecTag(Router, TEXT("data.remove_gameplay_tag"), TagParams(OrphanChild)).bSuccess);
		}

		TSharedPtr<FJsonObject> CommentParams = TagParams(RestrictedChild);
		CommentParams->SetStringField(TEXT("comment"), TEXT("restricted edited"));
		const FCortexCommandResult CommentResult = ExecTag(Router, TEXT("data.set_gameplay_tag_comment"), CommentParams);
		TestTrue(TEXT("restricted comment update succeeds"), CommentResult.bSuccess);

		const FCortexCommandResult RemoveResult = ExecTag(Router, TEXT("data.remove_gameplay_tag"), TagParams(RestrictedChild));
		TestTrue(TEXT("restricted remove succeeds"), RemoveResult.bSuccess);
		const FCortexCommandResult ValidateGone = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(RestrictedChild));
		bValid = true;
		if (ValidateGone.Data.IsValid())
		{
			ValidateGone.Data->TryGetBoolField(TEXT("valid"), bValid);
		}
		TestFalse(TEXT("restricted child removed"), bValid);
	}

	// --- DataTable tag source (mutating/undo case only in the isolated headless RunTests process) ---
	if (FApp::IsUnattended())
	{
		const FString TableTag1 = Fixture.MakeTag(TEXT("TableSeed"));
		const FString TableTag2 = Fixture.MakeTag(TEXT("TableEmpty"));
		const FString TableTagNew = Fixture.MakeTag(TEXT("TableNew"));
		const FString TableTagRenamed = Fixture.MakeTag(TEXT("TableRenamed"));
		const FString TableAssetBase = TEXT("DT_TagTable");
		const FString TableAssetName = Fixture.NewAssetName(TableAssetBase);

		TArray<FGameplayTagTableRow> Rows;
		Rows.Add(FGameplayTagTableRow(FName(*TableTag1), TEXT("table seed")));
		Rows.Add(FGameplayTagTableRow(FName(*TableTag2), TEXT("")));
		const FString PackageName = Fixture.CreateTagTableAsset(TableAssetBase, Rows);
		TestFalse(TEXT("tag table asset created"), PackageName.IsEmpty());
		UDataTable* Table = Fixture.CreatedAssets.Num() > 0 ? Cast<UDataTable>(Fixture.CreatedAssets.Last()) : nullptr;
		TestTrue(TEXT("tag table object available"), Table != nullptr);

		if (!PackageName.IsEmpty() && Table != nullptr)
		{
			UGameplayTagsSettings* Settings = GetMutableDefault<UGameplayTagsSettings>();
			Settings->GameplayTagTableList.Add(FSoftObjectPath(FString::Printf(TEXT("%s.%s"), *PackageName, *TableAssetName)));
			Manager.EditorRefreshGameplayTagTree();

			TSharedPtr<FJsonObject> TableSource;
			const bool bFoundTable = FindSourceByPathSubstring(Router, TableAssetName, TableSource);
			TestTrue(TEXT("data_table source listed"), bFoundTable);
			FString TableSourceName;
			if (bFoundTable)
			{
				FString Kind;
				bool bWritable = false;
				bool bExactCount = false;
				double TagCount = 0.0;
				TableSource->TryGetStringField(TEXT("name"), TableSourceName);
				TableSource->TryGetStringField(TEXT("kind"), Kind);
				TableSource->TryGetBoolField(TEXT("writable"), bWritable);
				TableSource->TryGetBoolField(TEXT("exact_count"), bExactCount);
				TableSource->TryGetNumberField(TEXT("tag_count"), TagCount);
				TestEqual(TEXT("data_table source kind"), Kind, FString(TEXT("data_table")));
				TestTrue(TEXT("data_table source writable"), bWritable);
				TestTrue(TEXT("data_table source exact count"), bExactCount);
				TestEqual(TEXT("data_table source seed tag count"), static_cast<int32>(TagCount), 2);
				TestFalse(TEXT("data_table source name present"), TableSourceName.IsEmpty());
			}

			const FCortexCommandResult GetSeed = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(TableTag1));
			TestTrue(TEXT("table seed tag readable"), GetSeed.bSuccess);
			if (GetSeed.Data.IsValid())
			{
				FString Comment;
				GetSeed.Data->TryGetStringField(TEXT("comment"), Comment);
				TestEqual(TEXT("table seed comment"), Comment, FString(TEXT("table seed")));
			}

			// Add tag into DataTable source.
			{
				TSharedPtr<FJsonObject> AddParams = TagParams(TableTagNew);
				AddParams->SetStringField(TEXT("source"), TableSourceName);
				AddParams->SetStringField(TEXT("comment"), TEXT("table added"));
				const FCortexCommandResult Result = ExecTag(Router, TEXT("data.add_gameplay_tag"), AddParams);
				TestTrue(TEXT("table tag add succeeds"), Result.bSuccess);
			}
			{
				const FCortexCommandResult ValidateResult = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(TableTagNew));
				bool bValid = false;
				if (ValidateResult.Data.IsValid())
				{
					ValidateResult.Data->TryGetBoolField(TEXT("valid"), bValid);
				}
				TestTrue(TEXT("table added tag valid"), bValid);
			}

			// Comment edit in DataTable source.
			{
				TSharedPtr<FJsonObject> CommentParams = TagParams(TableTag1);
				CommentParams->SetStringField(TEXT("comment"), TEXT("table edited"));
				CommentParams->SetStringField(TEXT("source"), TableSourceName);
				const FCortexCommandResult Result = ExecTag(Router, TEXT("data.set_gameplay_tag_comment"), CommentParams);
				TestTrue(TEXT("table comment update succeeds"), Result.bSuccess);

				const FCortexCommandResult GetResult = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(TableTag1));
				FString Comment;
				if (GetResult.Data.IsValid())
				{
					GetResult.Data->TryGetStringField(TEXT("comment"), Comment);
				}
				TestEqual(TEXT("table comment updated"), Comment, FString(TEXT("table edited")));
			}

			// Rename in DataTable source (no redirect capability).
			{
				TSharedPtr<FJsonObject> RenameParams = MakeObj();
				RenameParams->SetStringField(TEXT("from"), TableTagNew);
				RenameParams->SetStringField(TEXT("to"), TableTagRenamed);
				RenameParams->SetStringField(TEXT("source"), TableSourceName);
				const FCortexCommandResult Result = ExecTag(Router, TEXT("data.rename_gameplay_tag"), RenameParams);
				TestTrue(TEXT("table rename succeeds"), Result.bSuccess);
				if (Result.Data.IsValid())
				{
					bool bRedirectAdded = true;
					Result.Data->TryGetBoolField(TEXT("redirect_added"), bRedirectAdded);
					TestFalse(TEXT("table rename cannot add redirect"), bRedirectAdded);
				}
				const FCortexCommandResult ValidateNew = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(TableTagRenamed));
				bool bNewValid = false;
				if (ValidateNew.Data.IsValid())
				{
					ValidateNew.Data->TryGetBoolField(TEXT("valid"), bNewValid);
				}
				TestTrue(TEXT("table renamed tag valid"), bNewValid);
			}

			// Dirty package is not writable.
			{
				Table->MarkPackageDirty();
				TSharedPtr<FJsonObject> ConcreteSource;
				FCortexCommandResult ListResult;
				const bool bFound = TryGetUniqueSource(Router, TableSourceName, ConcreteSource, ListResult);
				TestTrue(TEXT("dirty table source still listed"), bFound);
				if (bFound)
				{
					bool bWritable = true;
					ConcreteSource->TryGetBoolField(TEXT("writable"), bWritable);
					TestFalse(TEXT("dirty table source not writable"), bWritable);
					FString Reason;
					ConcreteSource->TryGetStringField(TEXT("reason"), Reason);
					TestFalse(TEXT("dirty table reason present"), Reason.IsEmpty());
				}
				TSharedPtr<FJsonObject> AddParams = TagParams(Fixture.MakeTag(TEXT("TableDirtyBlocked")));
				AddParams->SetStringField(TEXT("source"), TableSourceName);
				const FCortexCommandResult Result = ExecTag(Router, TEXT("data.add_gameplay_tag"), AddParams);
				TestFalse(TEXT("add into dirty table refuses"), Result.bSuccess);
				TestEqual(TEXT("dirty table error code"), Result.ErrorCode, FString(TEXT("TAG_SOURCE_READ_ONLY")));
				Table->GetOutermost()->SetDirtyFlag(false);
			}

			// Remove from DataTable source.
			{
				const FCortexCommandResult Result = ExecTag(Router, TEXT("data.remove_gameplay_tag"), TagParams(TableTagRenamed));
				TestTrue(TEXT("table remove succeeds"), Result.bSuccess);
				const FCortexCommandResult ValidateGone = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(TableTagRenamed));
				bool bGoneValid = true;
				if (ValidateGone.Data.IsValid())
				{
					ValidateGone.Data->TryGetBoolField(TEXT("valid"), bGoneValid);
				}
				TestFalse(TEXT("table removed tag invalid"), bGoneValid);
			}

			// Undo/redo the table removal: the tag tree must refresh with the restorable row.
			// Only exercise the shared transactor in the isolated headless RunTests process;
			// interactive editor runs must not disturb the user's undo/redo history.
			if (FApp::IsUnattended() && GEditor != nullptr && GEditor->Trans != nullptr)
			{
				TestTrue(TEXT("undo table remove succeeds"), GEditor->UndoTransaction());
				bool bUndoRowRestored = false;
				for (const TPair<FName, uint8*>& Pair : Table->GetRowMap())
				{
					if (Pair.Value != nullptr && reinterpret_cast<const FGameplayTagTableRow*>(Pair.Value)->Tag == FName(*TableTagRenamed))
					{
						bUndoRowRestored = true;
						break;
					}
				}
				TestTrue(TEXT("undo restores table row object"), bUndoRowRestored);
				const FCortexCommandResult ValidateUndo = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(TableTagRenamed));
				bool bUndoValid = false;
				if (ValidateUndo.Data.IsValid())
				{
					ValidateUndo.Data->TryGetBoolField(TEXT("valid"), bUndoValid);
				}
				TestTrue(TEXT("undo restores table tag in tag tree"), bUndoValid);

				TestTrue(TEXT("redo table remove succeeds"), GEditor->RedoTransaction());
				const FCortexCommandResult ValidateRedo = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(TableTagRenamed));
				bool bRedoValid = true;
				if (ValidateRedo.Data.IsValid())
				{
					ValidateRedo.Data->TryGetBoolField(TEXT("valid"), bRedoValid);
				}
				TestFalse(TEXT("redo removes table tag from tag tree"), bRedoValid);
				// Leave the test transaction on the redo stack instead of clearing the editor's
				// shared undo history; the fixture cleanup deletes this temporary asset.
				TestTrue(TEXT("cleanup undo table redo succeeds"), GEditor->UndoTransaction());
			}
		}
	}
	else
	{
		AddInfo(TEXT("DataTable tag source mutation/undo case is skipped outside isolated headless RunTests"));
	}

	Fixture.Cleanup();
	TestTrue(TEXT("temp search path removed"), Fixture.bRemovedSearchPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGameplayTagAuthoringContractAndRollbackTest,
	"Cortex.Data.GameplayTagAuthoring.CommandContractAndRollback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexGameplayTagAuthoringContractAndRollbackTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue443TagTest;

	FFixture Fixture;
	Fixture.Init();
	FCortexCommandRouter Router = MakeRouter();
	UGameplayTagsManager& Manager = UGameplayTagsManager::Get();

	// --- Strict params and JSON types ---
	{
		TSharedPtr<FJsonObject> UnknownParam = TagParams(Fixture.MakeTag(TEXT("StrictUnknown")));
		UnknownParam->SetStringField(TEXT("bogus"), TEXT("x"));
		const FCortexCommandResult UnknownResult = ExecTag(Router, TEXT("data.add_gameplay_tag"), UnknownParam);
		TestFalse(TEXT("unknown param refused"), UnknownResult.bSuccess);
		TestEqual(TEXT("unknown param code"), UnknownResult.ErrorCode, FString(TEXT("INVALID_FIELD")));

		TSharedPtr<FJsonObject> WrongType = MakeObj();
		WrongType->SetNumberField(TEXT("tag"), 42);
		const FCortexCommandResult WrongTypeResult = ExecTag(Router, TEXT("data.get_gameplay_tag"), WrongType);
		TestFalse(TEXT("non-string tag refused"), WrongTypeResult.bSuccess);
		TestEqual(TEXT("non-string tag code"), WrongTypeResult.ErrorCode, FString(TEXT("INVALID_FIELD")));

		TSharedPtr<FJsonObject> WrongBool = TagParams(Fixture.MakeTag(TEXT("StrictBool")));
		WrongBool->SetStringField(TEXT("dry_run"), TEXT("true"));
		const FCortexCommandResult WrongBoolResult = ExecTag(Router, TEXT("data.add_gameplay_tag"), WrongBool);
		TestFalse(TEXT("string dry_run refused"), WrongBoolResult.bSuccess);
		TestEqual(TEXT("string dry_run code"), WrongBoolResult.ErrorCode, FString(TEXT("INVALID_FIELD")));

		const FCortexCommandResult MissingResult = ExecTag(Router, TEXT("data.remove_gameplay_tag"), MakeObj());
		TestFalse(TEXT("missing tag refused"), MissingResult.bSuccess);
		TestEqual(TEXT("missing tag code"), MissingResult.ErrorCode, FString(TEXT("INVALID_FIELD")));
	}

	// --- Read-only ini source: create a second source, set it read-only ---
	{
		const FString ReadOnlySourceName = FString::Printf(TEXT("ReadOnlySource_%s.ini"), *Fixture.Suffix);
		const FString ReadOnlyFile = FPaths::Combine(Fixture.TempRoot, ReadOnlySourceName);
		const FString ReadOnlyTag = Fixture.MakeTag(TEXT("ReadOnlySeed"));
		const FString Contents = FString::Printf(
			TEXT("[/Script/GameplayTags.GameplayTagsList]\n")
			TEXT("GameplayTagList=(Tag=\"%s\",DevComment=\"read only\")\n"),
			*ReadOnlyTag);
		FFileHelper::SaveStringToFile(Contents, *ReadOnlyFile);
		GConfig->LoadFile(FConfigCacheIni::NormalizeConfigIniPath(ReadOnlyFile));
		Manager.EditorRefreshGameplayTagTree();
		FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*ReadOnlyFile, true);

		TSharedPtr<FJsonObject> ReadOnlySource;
		FCortexCommandResult ListResult;
		const bool bFound = TryGetUniqueSource(Router, ReadOnlySourceName, ReadOnlySource, ListResult);
		TestTrue(TEXT("read-only source listed"), bFound);
		if (bFound)
		{
			bool bWritable = true;
			ReadOnlySource->TryGetBoolField(TEXT("writable"), bWritable);
			TestFalse(TEXT("read-only source not writable"), bWritable);
		}

		TSharedPtr<FJsonObject> AddParams = TagParams(Fixture.MakeTag(TEXT("ReadOnlyBlocked")));
		AddParams->SetStringField(TEXT("source"), ReadOnlySourceName);
		const FCortexCommandResult AddResult = ExecTag(Router, TEXT("data.add_gameplay_tag"), AddParams);
		TestFalse(TEXT("add into read-only source refuses"), AddResult.bSuccess);
		TestEqual(TEXT("read-only add code"), AddResult.ErrorCode, FString(TEXT("TAG_SOURCE_READ_ONLY")));

		const FCortexCommandResult RemoveResult = ExecTag(Router, TEXT("data.remove_gameplay_tag"), TagParams(ReadOnlyTag));
		TestFalse(TEXT("remove from read-only source refuses"), RemoveResult.bSuccess);
		TestEqual(TEXT("read-only remove code"), RemoveResult.ErrorCode, FString(TEXT("TAG_SOURCE_READ_ONLY")));

		FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*ReadOnlyFile, false);
	}

	// --- Post-preflight write failure proves rollback ---
#if PLATFORM_WINDOWS
	{
		FString BeforeText;
		FFileHelper::LoadFileToString(BeforeText, *Fixture.SourceFile);
		// An open reader without FILE_SHARE_WRITE allows our verification reads while blocking writes.
		FArchive* Lock = IFileManager::Get().CreateFileReader(*Fixture.SourceFile);
		if (Lock != nullptr)
		{
			const FString LockedTag = Fixture.MakeTag(TEXT("LockedWrite"));
			TSharedPtr<FJsonObject> AddParams = TagParams(LockedTag);
			AddParams->SetStringField(TEXT("source"), Fixture.SourceName);
			const FCortexCommandResult Result = ExecTag(Router, TEXT("data.add_gameplay_tag"), AddParams);
			TestFalse(TEXT("locked write fails"), Result.bSuccess);
			TestTrue(TEXT("locked write reports persistence failure"),
				Result.ErrorCode == FString(TEXT("SAVE_FAILED")) || Result.ErrorCode == FString(TEXT("SERIALIZATION_ERROR")));
			bool bRollbackIncomplete = false;
			if (Result.ErrorDetails.IsValid())
			{
				Result.ErrorDetails->TryGetBoolField(TEXT("rollback_incomplete"), bRollbackIncomplete);
			}
			TestFalse(TEXT("rollback completed"), bRollbackIncomplete);

			// Verification must compare the comment on disk, not only the tag name.
			TSharedPtr<FJsonObject> CommentParams = TagParams(Fixture.RootTag);
			CommentParams->SetStringField(TEXT("comment"), TEXT("locked comment"));
			CommentParams->SetStringField(TEXT("source"), Fixture.SourceName);
			const FCortexCommandResult CommentResult = ExecTag(Router, TEXT("data.set_gameplay_tag_comment"), CommentParams);
			TestFalse(TEXT("locked comment update fails"), CommentResult.bSuccess);
			TestEqual(TEXT("locked comment reports persistence failure"), CommentResult.ErrorCode, FString(TEXT("SAVE_FAILED")));
			bool bCommentRollbackIncomplete = false;
			if (CommentResult.ErrorDetails.IsValid())
			{
				CommentResult.ErrorDetails->TryGetBoolField(TEXT("rollback_incomplete"), bCommentRollbackIncomplete);
			}
			TestFalse(TEXT("comment rollback completed"), bCommentRollbackIncomplete);
			delete Lock;

			const FCortexCommandResult GetRootAfterLock = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(Fixture.RootTag));
			FString RootCommentAfterLock;
			if (GetRootAfterLock.Data.IsValid())
			{
				GetRootAfterLock.Data->TryGetStringField(TEXT("comment"), RootCommentAfterLock);
			}
			TestEqual(TEXT("failed comment write leaves seed comment"), RootCommentAfterLock, FString(TEXT("seed root")));

			const FCortexCommandResult ValidateLocked = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(LockedTag));
			bool bValid = true;
			if (ValidateLocked.Data.IsValid())
			{
				ValidateLocked.Data->TryGetBoolField(TEXT("valid"), bValid);
			}
			TestFalse(TEXT("locked tag not registered"), bValid);
			FString AfterText;
			FFileHelper::LoadFileToString(AfterText, *Fixture.SourceFile);
			TestEqual(TEXT("failed write leaves ini unchanged"), AfterText, BeforeText);
		}
		else
		{
			AddInfo(TEXT("Exclusive file writer unavailable - skipping write failure fixture"));
		}
	}
#else
	AddInfo(TEXT("File-sharing write-failure fixture is Windows-only - skipped"));
#endif

	// --- New source file creation under Config/Tags via prefix map ---
	{
		const FString Prefix = Fixture.MakeTag(TEXT("NewFilePrefix")) + TEXT(".");
		const FString RelativeIni = FString::Printf(TEXT("Tags/NewTagSource_%s.ini"), *Fixture.Suffix);
		const FString NewSourceName = FString::Printf(TEXT("NewTagSource_%s.ini"), *Fixture.Suffix);
		const FString FullIni = FPaths::Combine(FPaths::ProjectConfigDir(), RelativeIni);
		Fixture.CreatedFiles.Add(FullIni);
		GetMutableDefault<UCortexSettings>()->TagPrefixToIniFile.Add(Prefix, RelativeIni);

		const FString NewTag = Prefix + TEXT("Leaf");
		const FCortexCommandResult AddResult = ExecTag(Router, TEXT("data.add_gameplay_tag"), TagParams(NewTag));
		TestTrue(TEXT("new-file add succeeds"), AddResult.bSuccess);
		TestTrue(TEXT("new-file source created on disk"), IFileManager::Get().FileExists(*FullIni));

		const FCortexCommandResult ValidateResult = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(NewTag));
		bool bValid = false;
		if (ValidateResult.Data.IsValid())
		{
			ValidateResult.Data->TryGetBoolField(TEXT("valid"), bValid);
		}
		TestTrue(TEXT("new-file tag valid live"), bValid);

		TSharedPtr<FJsonObject> NewSource;
		FCortexCommandResult ListResult;
		const bool bFound = TryGetUniqueSource(Router, NewSourceName, NewSource, ListResult);
		TestTrue(TEXT("new-file source listed"), bFound);
		if (bFound)
		{
			double TagCount = 0.0;
			bool bWritable = false;
			NewSource->TryGetNumberField(TEXT("tag_count"), TagCount);
			NewSource->TryGetBoolField(TEXT("writable"), bWritable);
			TestEqual(TEXT("new-file source tag count"), static_cast<int32>(TagCount), 1);
			TestTrue(TEXT("new-file source writable"), bWritable);
		}
	}

	// --- Subtree rename force, overlap/conflict refusals, dry run ---
	{
		const FString SubTag = Fixture.MakeTag(TEXT("Sub"));
		const FString SubChild = SubTag + TEXT(".Leaf");
		const FString SubRenamed = Fixture.MakeTag(TEXT("SubRenamed"));
		{
			TSharedPtr<FJsonObject> Params = TagParams(SubTag);
			Params->SetStringField(TEXT("source"), Fixture.SourceName);
			TestTrue(TEXT("subtag add succeeds"), ExecTag(Router, TEXT("data.add_gameplay_tag"), Params).bSuccess);
			TSharedPtr<FJsonObject> ChildParams = TagParams(SubChild);
			ChildParams->SetStringField(TEXT("source"), Fixture.SourceName);
			TestTrue(TEXT("subtag child add succeeds"), ExecTag(Router, TEXT("data.add_gameplay_tag"), ChildParams).bSuccess);
		}
		{
			TSharedPtr<FJsonObject> RenameParams = MakeObj();
			RenameParams->SetStringField(TEXT("from"), SubTag);
			RenameParams->SetStringField(TEXT("to"), SubRenamed);
			const FCortexCommandResult Refused = ExecTag(Router, TEXT("data.rename_gameplay_tag"), RenameParams);
			TestFalse(TEXT("subtree rename without force refuses"), Refused.bSuccess);
			TestEqual(TEXT("subtree rename refusal code"), Refused.ErrorCode, FString(TEXT("INVALID_OPERATION")));

			RenameParams->SetBoolField(TEXT("force"), true);
			RenameParams->SetBoolField(TEXT("dry_run"), true);
			const FCortexCommandResult DryResult = ExecTag(Router, TEXT("data.rename_gameplay_tag"), RenameParams);
			TestTrue(TEXT("subtree rename dry_run succeeds"), DryResult.bSuccess);
			if (DryResult.Data.IsValid())
			{
				double RenamedCount = 0.0;
				DryResult.Data->TryGetNumberField(TEXT("renamed_count"), RenamedCount);
				TestEqual(TEXT("subtree rename count"), static_cast<int32>(RenamedCount), 2);
				bool bRenamed = true;
				DryResult.Data->TryGetBoolField(TEXT("renamed"), bRenamed);
				TestFalse(TEXT("dry run renamed false"), bRenamed);
			}

			RenameParams->SetBoolField(TEXT("dry_run"), false);
			const FCortexCommandResult Applied = ExecTag(Router, TEXT("data.rename_gameplay_tag"), RenameParams);
			TestTrue(TEXT("subtree rename apply succeeds"), Applied.bSuccess);

			const FCortexCommandResult ValidateRoot = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(SubRenamed));
			bool bValidRoot = false;
			if (ValidateRoot.Data.IsValid())
			{
				ValidateRoot.Data->TryGetBoolField(TEXT("valid"), bValidRoot);
			}
			TestTrue(TEXT("renamed subtree root valid"), bValidRoot);

			const FCortexCommandResult ValidateChild = ExecTag(Router, TEXT("data.validate_gameplay_tag"), TagParams(SubRenamed + TEXT(".Leaf")));
			bool bValidChild = false;
			if (ValidateChild.Data.IsValid())
			{
				ValidateChild.Data->TryGetBoolField(TEXT("valid"), bValidChild);
			}
			TestTrue(TEXT("renamed subtree child valid"), bValidChild);

			const FCortexCommandResult OldGet = ExecTag(Router, TEXT("data.get_gameplay_tag"), TagParams(SubTag));
			TestTrue(TEXT("subtree old name resolves via redirect"), OldGet.bSuccess);
		}

		// Target already exists -> TAG_EXISTS.
		{
			TSharedPtr<FJsonObject> RenameParams = MakeObj();
			RenameParams->SetStringField(TEXT("from"), SubRenamed + TEXT(".Leaf"));
			RenameParams->SetStringField(TEXT("to"), Fixture.RootTag);
			const FCortexCommandResult Result = ExecTag(Router, TEXT("data.rename_gameplay_tag"), RenameParams);
			TestFalse(TEXT("rename onto existing tag refuses"), Result.bSuccess);
			TestEqual(TEXT("rename onto existing code"), Result.ErrorCode, FString(TEXT("TAG_EXISTS")));
		}

		// Overlapping mapping (Foo.Bar -> Foo with child Foo.Bar.Bar -> Foo.Bar) refuses.
		{
			const FString Foo = Fixture.MakeTag(TEXT("Foo"));
			const FString FooBar = Foo + TEXT(".Bar");
			const FString FooBarBar = FooBar + TEXT(".Bar");
			for (const FString& TagToAdd : { Foo, FooBar, FooBarBar })
			{
				TSharedPtr<FJsonObject> Params = TagParams(TagToAdd);
				Params->SetStringField(TEXT("source"), Fixture.SourceName);
				TestTrue(TEXT("overlap fixture tag add succeeds"), ExecTag(Router, TEXT("data.add_gameplay_tag"), Params).bSuccess);
			}
			TSharedPtr<FJsonObject> RenameParams = MakeObj();
			RenameParams->SetStringField(TEXT("from"), FooBar);
			RenameParams->SetStringField(TEXT("to"), Foo);
			RenameParams->SetBoolField(TEXT("force"), true);
			const FCortexCommandResult Result = ExecTag(Router, TEXT("data.rename_gameplay_tag"), RenameParams);
			TestFalse(TEXT("overlapping rename refuses"), Result.bSuccess);
			TestEqual(TEXT("overlapping rename code"), Result.ErrorCode, FString(TEXT("INVALID_OPERATION")));
		}

		// Dry-run rename leaves file untouched.
		{
			const FString DryFrom = Fixture.MakeTag(TEXT("DryFrom"));
			const FString DryTo = Fixture.MakeTag(TEXT("DryTo"));
			TSharedPtr<FJsonObject> AddParams = TagParams(DryFrom);
			AddParams->SetStringField(TEXT("source"), Fixture.SourceName);
			TestTrue(TEXT("dry rename fixture add succeeds"), ExecTag(Router, TEXT("data.add_gameplay_tag"), AddParams).bSuccess);
			FString Before;
			FFileHelper::LoadFileToString(Before, *Fixture.SourceFile);
			TSharedPtr<FJsonObject> RenameParams = MakeObj();
			RenameParams->SetStringField(TEXT("from"), DryFrom);
			RenameParams->SetStringField(TEXT("to"), DryTo);
			RenameParams->SetBoolField(TEXT("dry_run"), true);
			const FCortexCommandResult Result = ExecTag(Router, TEXT("data.rename_gameplay_tag"), RenameParams);
			TestTrue(TEXT("rename dry_run succeeds"), Result.bSuccess);
			FString After;
			FFileHelper::LoadFileToString(After, *Fixture.SourceFile);
			TestEqual(TEXT("rename dry_run leaves ini unchanged"), After, Before);
		}
	}

	Fixture.Cleanup();
	TestTrue(TEXT("temp search path removed"), Fixture.bRemovedSearchPath);
	return true;
}
