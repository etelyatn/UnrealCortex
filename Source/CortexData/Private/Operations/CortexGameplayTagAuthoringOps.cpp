// Issue 443: source-aware GameplayTag authoring operations for the data domain.

#include "Operations/CortexGameplayTagOps.h"

#include "AssetRegistry/AssetIdentifier.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexDataModule.h"
#include "CortexEditorUtils.h"
#include "CortexSettings.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/CompositeDataTable.h"
#include "Engine/DataTable.h"
#include "GameplayTagContainer.h"
#include "GameplayTagRedirectors.h"
#include "GameplayTagsManager.h"
#include "GameplayTagsSettings.h"
#include "CoreGlobals.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Change.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/ITransaction.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/StringOutputDevice.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	constexpr int32 MaxEmbeddedReferences = 100;
	constexpr int32 MaxEmbeddedTags = 100;
	constexpr int32 MaxEmbeddedRedirects = 100;
	constexpr int32 MaxEmbeddedChildren = 200;

	bool GPendingTagRefreshAfterUndoRedo = false;

	enum class ETagSourceKind : uint8
	{
		Ini,
		DataTable,
		Native
	};

	const TCHAR* KindToString(const ETagSourceKind Kind)
	{
		switch (Kind)
		{
		case ETagSourceKind::Ini:
			return TEXT("ini");
		case ETagSourceKind::DataTable:
			return TEXT("data_table");
		case ETagSourceKind::Native:
			return TEXT("native");
		default:
			return TEXT("ini");
		}
	}

	const TCHAR* KindSourceTypeToString(const EGameplayTagSourceType Type)
	{
		switch (Type)
		{
		case EGameplayTagSourceType::Native:
			return TEXT("native");
		case EGameplayTagSourceType::DefaultTagList:
			return TEXT("default_ini");
		case EGameplayTagSourceType::TagList:
			return TEXT("ini");
		case EGameplayTagSourceType::RestrictedTagList:
			return TEXT("restricted_ini");
		case EGameplayTagSourceType::DataTable:
			return TEXT("data_table");
		default:
			return TEXT("unknown");
		}
	}

	// ---------------------------------------------------------------------------------------
	// JSON parameter helpers (declared strings/booleans require exact JSON types)
	// ---------------------------------------------------------------------------------------

	bool TryReadJsonString(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, FString& OutValue)
	{
		if (!Object.IsValid())
		{
			return false;
		}
		const TSharedPtr<FJsonValue> Value = Object->TryGetField(Field);
		if (!Value.IsValid() || Value->Type != EJson::String)
		{
			return false;
		}
		OutValue = Value->AsString();
		return true;
	}

	bool TryReadJsonBool(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, bool& OutValue)
	{
		if (!Object.IsValid())
		{
			return false;
		}
		const TSharedPtr<FJsonValue> Value = Object->TryGetField(Field);
		if (!Value.IsValid() || Value->Type != EJson::Boolean)
		{
			return false;
		}
		OutValue = Value->AsBool();
		return true;
	}

	bool ReadStringParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		const bool bRequired,
		const bool bAllowEmpty,
		FString& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue.Reset();
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			if (bRequired)
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("Missing required param: %s"), Field));
				return false;
			}
			return true;
		}
		if (!TryReadJsonString(Params, Field, OutValue))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Parameter '%s' must be a string"), Field));
			return false;
		}
		if (!bAllowEmpty && OutValue.IsEmpty())
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Parameter '%s' cannot be empty"), Field));
			return false;
		}
		return true;
	}

	bool ReadBoolParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		const bool bDefault,
		bool& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue = bDefault;
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}
		if (!TryReadJsonBool(Params, Field, OutValue))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Parameter '%s' must be a boolean"), Field));
			return false;
		}
		return true;
	}

	// ---------------------------------------------------------------------------------------
	// Validation and path helpers
	// ---------------------------------------------------------------------------------------

	bool ValidateTagString(const FString& Tag, FString& OutError)
	{
		if (Tag.IsEmpty())
		{
			OutError = TEXT("Tag string is empty");
			return false;
		}
		if (Tag.Len() >= NAME_SIZE)
		{
			OutError = FString::Printf(TEXT("Tag exceeds the maximum FName length (%d characters)"), NAME_SIZE - 1);
			return false;
		}
		if (Tag.Equals(TEXT("None"), ESearchCase::IgnoreCase))
		{
			OutError = TEXT("Tag name 'None' is reserved");
			return false;
		}
		if (Tag.StartsWith(TEXT(".")) || Tag.EndsWith(TEXT(".")) || Tag.Contains(TEXT("..")))
		{
			OutError = FString::Printf(TEXT("Tag must be dot-separated non-empty segments: %s"), *Tag);
			return false;
		}
		if (FChar::IsWhitespace(Tag[0]) || FChar::IsWhitespace(Tag[Tag.Len() - 1]))
		{
			OutError = FString::Printf(TEXT("Tag must not start or end with whitespace: %s"), *Tag);
			return false;
		}
		for (const TCHAR Ch : Tag)
		{
			if (FChar::IsControl(Ch))
			{
				OutError = FString::Printf(TEXT("Tag contains a control character: %s"), *Tag);
				return false;
			}
		}
		TArray<FString> Segments;
		Tag.ParseIntoArray(Segments, TEXT("."), true);
		for (const FString& Segment : Segments)
		{
			if (Segment.IsEmpty())
			{
				OutError = FString::Printf(TEXT("Tag contains an empty segment: %s"), *Tag);
				return false;
			}
			if (Segment.Equals(TEXT("None"), ESearchCase::IgnoreCase))
			{
				OutError = FString::Printf(TEXT("Tag segment 'None' is reserved: %s"), *Tag);
				return false;
			}
		}
		FText EngineError;
		if (!UGameplayTagsManager::Get().IsValidGameplayTagString(Tag, &EngineError, nullptr))
		{
			OutError = EngineError.ToString();
			if (OutError.IsEmpty())
			{
				OutError = FString::Printf(TEXT("Invalid gameplay tag string: %s"), *Tag);
			}
			return false;
		}
		return true;
	}

	bool ValidateSourceName(const FString& Name, FString& OutError)
	{
		if (Name.IsEmpty())
		{
			OutError = TEXT("Source name is empty");
			return false;
		}
		if (Name.Len() >= NAME_SIZE)
		{
			OutError = FString::Printf(TEXT("Source name exceeds the maximum FName length (%d characters)"), NAME_SIZE - 1);
			return false;
		}
		if (Name.Equals(TEXT("None"), ESearchCase::IgnoreCase))
		{
			OutError = TEXT("Source name 'None' is reserved");
			return false;
		}
		return true;
	}

	FString NormalizeFullPath(const FString& Path)
	{
		return FPaths::ConvertRelativePathToFull(Path);
	}

	bool PathsEqual(const FString& A, const FString& B)
	{
		return NormalizeFullPath(A).Equals(NormalizeFullPath(B), ESearchCase::IgnoreCase);
	}

	FString GetDefaultSettingsConfigPath()
	{
		const UGameplayTagsSettings* Settings = GetDefault<UGameplayTagsSettings>();
		FString Path = Settings->ConfigFileName;
		if (Path.IsEmpty())
		{
			Path = Settings->GetDefaultConfigFilename();
		}
		return NormalizeFullPath(Path);
	}

	bool IsUnderConfigTagsDirectory(const FString& FullPath)
	{
		const FString TagsDir = NormalizeFullPath(FPaths::Combine(FPaths::ProjectConfigDir(), TEXT("Tags")));
		const FString Normalized = NormalizeFullPath(FullPath);
		return Normalized.StartsWith(TagsDir + TEXT("/"), ESearchCase::IgnoreCase)
			|| Normalized.StartsWith(TagsDir + TEXT("\\"), ESearchCase::IgnoreCase);
	}

	// ---------------------------------------------------------------------------------------
	// Tree snapshot and exact ownership
	// ---------------------------------------------------------------------------------------

	struct FTreeTagNode
	{
		FString Tag;
		FString ParentTag;
		TArray<FString> Children;
		bool bExplicit = false;
		bool bRestricted = false;
		bool bAllowNonRestrictedChildren = true;
		FString Comment;
		TArray<FName> SourceNames;
	};

	struct FTreeSnapshot
	{
		TMap<FName, FTreeTagNode> Nodes;

		const FTreeTagNode* Find(const FName& Tag) const
		{
			return Nodes.Find(Tag);
		}
	};

	void CollectTreeNode(const TSharedPtr<FGameplayTagNode>& Node, const FString& ParentTag, FTreeSnapshot& Snapshot)
	{
		if (!Node.IsValid())
		{
			return;
		}
		FTreeTagNode Entry;
		Entry.Tag = Node->GetCompleteTagString();
		Entry.ParentTag = ParentTag;
		Entry.bExplicit = Node->IsExplicitTag();
		Entry.bRestricted = Node->IsRestrictedGameplayTag();
		Entry.bAllowNonRestrictedChildren = Node->GetAllowNonRestrictedChildren();
		Entry.Comment = Node->GetDevComment();
		Entry.SourceNames = Node->GetAllSourceNames();
		for (const TSharedPtr<FGameplayTagNode>& Child : Node->GetChildTagNodes())
		{
			if (Child.IsValid())
			{
				Entry.Children.Add(Child->GetCompleteTagString());
				CollectTreeNode(Child, Entry.Tag, Snapshot);
			}
		}
		Snapshot.Nodes.Add(FName(*Entry.Tag), MoveTemp(Entry));
	}

	FTreeSnapshot BuildTreeSnapshot()
	{
		FTreeSnapshot Snapshot;
		TArray<TSharedPtr<FGameplayTagNode>> Roots;
		UGameplayTagsManager::Get().GetFilteredGameplayRootTags(TEXT(""), Roots);
		for (const TSharedPtr<FGameplayTagNode>& Root : Roots)
		{
			CollectTreeNode(Root, FString(), Snapshot);
		}
		return Snapshot;
	}

	TSet<FName> GetExplicitTagSet(const FTreeSnapshot& Snapshot)
	{
		TSet<FName> Set;
		for (const TPair<FName, FTreeTagNode>& Pair : Snapshot.Nodes)
		{
			if (Pair.Value.bExplicit)
			{
				Set.Add(Pair.Key);
			}
		}
		return Set;
	}

	TSet<FName> ExpandExplicitSetToFullNodes(const TSet<FName>& ExplicitSet)
	{
		TSet<FName> Nodes;
		for (const FName& Tag : ExplicitSet)
		{
			TArray<FString> Segments;
			Tag.ToString().ParseIntoArray(Segments, TEXT("."), true);
			FString Prefix;
			for (int32 Index = 0; Index < Segments.Num(); ++Index)
			{
				if (Index > 0)
				{
					Prefix += TEXT(".");
				}
				Prefix += Segments[Index];
				Nodes.Add(FName(*Prefix));
			}
		}
		return Nodes;
	}

	TArray<FName> SortedSetDifference(const TSet<FName>& A, const TSet<FName>& B)
	{
		TArray<FName> Result;
		for (const FName& Name : A)
		{
			if (!B.Contains(Name))
			{
				Result.Add(Name);
			}
		}
		Result.Sort([](const FName& L, const FName& R)
		{
			return L.ToString() < R.ToString();
		});
		return Result;
	}

	TArray<FString> BuildParentTagStrings(const FString& Tag)
	{
		TArray<FString> Parents;
		TArray<FString> Segments;
		Tag.ParseIntoArray(Segments, TEXT("."), true);
		FString Builder;
		for (int32 Index = 0; Index < Segments.Num() - 1; ++Index)
		{
			if (Index > 0)
			{
				Builder += TEXT(".");
			}
			Builder += Segments[Index];
			Parents.Add(Builder);
		}
		return Parents;
	}

	// ---------------------------------------------------------------------------------------
	// Source enumeration / active paths
	// ---------------------------------------------------------------------------------------

	struct FSourceRecord
	{
		FName SourceName;
		EGameplayTagSourceType SourceType = EGameplayTagSourceType::Invalid;
		ETagSourceKind Kind = ETagSourceKind::Ini;
		bool bRestricted = false;
		bool bActive = true;
		bool bAmbiguous = false;
		bool bWritable = false;
		bool bExactCount = true;
		FString Reason;
		FString Path;
		FString PackageFilename;
		UGameplayTagsList* TagList = nullptr;
		URestrictedGameplayTagsList* RestrictedList = nullptr;
		UDataTable* DataTable = nullptr;
		int32 TagCount = 0;
	};

	UDataTable* ResolveConfiguredTagTable(const FName& SourceName, FString& OutObjectPath, FString& OutPackageName, int32& OutMatchCount)
	{
		OutObjectPath.Reset();
		OutPackageName.Reset();
		OutMatchCount = 0;
		const UGameplayTagsSettings* Settings = GetDefault<UGameplayTagsSettings>();
		TArray<FSoftObjectPath> Matches;
		const FString SourceNameString = SourceName.ToString();
		for (const FSoftObjectPath& SoftPath : Settings->GameplayTagTableList)
		{
			if (SoftPath.GetLongPackageName() == SourceNameString)
			{
				Matches.Add(SoftPath);
			}
		}
		OutMatchCount = Matches.Num();
		if (Matches.Num() != 1)
		{
			OutObjectPath = SourceNameString;
			OutPackageName = SourceNameString;
			return nullptr;
		}
		OutObjectPath = Matches[0].ToString();
		OutPackageName = Matches[0].GetLongPackageName();
		if (!FindPackage(nullptr, *OutPackageName) && !FPackageName::DoesPackageExist(OutPackageName))
		{
			return nullptr;
		}
		UObject* Loaded = LoadObject<UDataTable>(nullptr, *OutObjectPath);
		return Cast<UDataTable>(Loaded);
	}

	void CollectActiveIniPaths(const FString& SourceName, const bool bRestricted, TArray<FString>& OutPaths)
	{
		OutPaths.Reset();
		UGameplayTagsManager& Manager = UGameplayTagsManager::Get();
		if (bRestricted)
		{
			TArray<FString> RestrictedFiles;
			Manager.GetRestrictedTagConfigFiles(RestrictedFiles);
			for (const FString& File : RestrictedFiles)
			{
				if (FPaths::GetCleanFilename(File) == SourceName)
				{
					OutPaths.AddUnique(NormalizeFullPath(File));
				}
			}
			return;
		}
		TArray<FString> Roots;
		Manager.GetTagSourceSearchPaths(Roots);
		for (const FString& Root : Roots)
		{
			TArray<FString> Files;
			IFileManager::Get().FindFilesRecursive(Files, *Root, *SourceName, true, false, true);
			for (const FString& File : Files)
			{
				OutPaths.AddUnique(NormalizeFullPath(File));
			}
		}
	}

	bool CheckDataTableSourceWritable(FSourceRecord& Rec)
	{
		if (Rec.DataTable == nullptr)
		{
			Rec.bWritable = false;
			Rec.Reason = Rec.bAmbiguous ? TEXT("multiple GameplayTagTableList entries match this source name")
				: TEXT("configured DataTable could not be loaded");
			return false;
		}
		if (Cast<UCompositeDataTable>(Rec.DataTable) != nullptr)
		{
			Rec.bWritable = false;
			Rec.Reason = TEXT("composite DataTables are read-only tag sources");
			return false;
		}
		const UScriptStruct* RowStruct = Rec.DataTable->GetRowStruct();
		if (RowStruct == nullptr || !RowStruct->IsChildOf(FGameplayTagTableRow::StaticStruct()))
		{
			Rec.bWritable = false;
			Rec.Reason = TEXT("DataTable row struct does not derive from FGameplayTagTableRow");
			return false;
		}
		UPackage* Package = Rec.DataTable->GetOutermost();
		const FString PackageName = Package != nullptr ? Package->GetName() : Rec.DataTable->GetOuter()->GetPathName();
		FString MountError;
		if (!FCortexEditorUtils::IsWritableMountedContentPath(PackageName, MountError))
		{
			Rec.bWritable = false;
			Rec.Reason = MountError;
			return false;
		}
		Rec.PackageFilename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
		if (!FPackageName::DoesPackageExist(PackageName) || !IFileManager::Get().FileExists(*Rec.PackageFilename))
		{
			Rec.bWritable = false;
			Rec.Reason = TEXT("DataTable package file does not exist on disk");
			return false;
		}
		if (IFileManager::Get().IsReadOnly(*Rec.PackageFilename))
		{
			Rec.bWritable = false;
			Rec.Reason = TEXT("DataTable package file is read-only");
			return false;
		}
		if (Package != nullptr && Package->IsDirty())
		{
			Rec.bWritable = false;
			Rec.Reason = TEXT("DataTable package has unsaved changes");
			return false;
		}
		Rec.bWritable = true;
		Rec.Reason.Reset();
		return true;
	}

	void CollectTableTagNames(const UDataTable* Table, TSet<FName>& OutTags)
	{
		if (Table == nullptr || Table->GetRowStruct() == nullptr
			|| !Table->GetRowStruct()->IsChildOf(FGameplayTagTableRow::StaticStruct()))
		{
			return;
		}
		for (const TPair<FName, uint8*>& Pair : Table->GetRowMap())
		{
			if (Pair.Value == nullptr)
			{
				continue;
			}
			const FGameplayTagTableRow* Row = reinterpret_cast<const FGameplayTagTableRow*>(Pair.Value);
			if (!Row->Tag.IsNone())
			{
				OutTags.Add(Row->Tag);
			}
		}
	}

	void CollectSourceExactTags(const FSourceRecord& Rec, TSet<FName>& OutTags)
	{
		if (Rec.Kind == ETagSourceKind::Ini)
		{
			if (Rec.bRestricted && Rec.RestrictedList != nullptr)
			{
				for (const FRestrictedGameplayTagTableRow& Row : Rec.RestrictedList->RestrictedGameplayTagList)
				{
					OutTags.Add(Row.Tag);
				}
			}
			else if (Rec.TagList != nullptr)
			{
				for (const FGameplayTagTableRow& Row : Rec.TagList->GameplayTagList)
				{
					OutTags.Add(Row.Tag);
				}
			}
		}
		else if (Rec.Kind == ETagSourceKind::DataTable && Rec.DataTable != nullptr)
		{
			CollectTableTagNames(Rec.DataTable, OutTags);
		}
	}

	TArray<FSourceRecord> EnumerateTagSources(const FTreeSnapshot& Snapshot)
	{
		UGameplayTagsManager& Manager = UGameplayTagsManager::Get();
		TArray<FSourceRecord> Out;
		const EGameplayTagSourceType Types[] = {
			EGameplayTagSourceType::Native,
			EGameplayTagSourceType::DefaultTagList,
			EGameplayTagSourceType::TagList,
			EGameplayTagSourceType::RestrictedTagList,
			EGameplayTagSourceType::DataTable
		};

		bool bHasDefaultSource = false;
		for (const EGameplayTagSourceType Type : Types)
		{
			TArray<const FGameplayTagSource*> Sources;
			Manager.FindTagSourcesWithType(Type, Sources);
			for (const FGameplayTagSource* Source : Sources)
			{
				if (Source == nullptr)
				{
					continue;
				}
				if (Type == EGameplayTagSourceType::DefaultTagList)
				{
					bHasDefaultSource = true;
				}
				FSourceRecord Rec;
				Rec.SourceName = Source->SourceName;
				Rec.SourceType = Source->SourceType;
				Rec.TagList = Source->SourceTagList;
				Rec.RestrictedList = Source->SourceRestrictedTagList;
				const FString SourceNameString = Source->SourceName.ToString();

				if (Type == EGameplayTagSourceType::Native)
				{
					Rec.Kind = ETagSourceKind::Native;
					Rec.bActive = true;
					Rec.bWritable = false;
					Rec.Reason = TEXT("native (C++) tags are defined in code and cannot be edited");
					Rec.bExactCount = false;
					Rec.Path.Reset();
				}
				else if (Type == EGameplayTagSourceType::DataTable)
				{
					Rec.Kind = ETagSourceKind::DataTable;
					FString ObjectPath;
					FString PackageName;
					int32 MatchCount = 0;
					UDataTable* Table = ResolveConfiguredTagTable(Source->SourceName, ObjectPath, PackageName, MatchCount);
					Rec.DataTable = Table;
					Rec.Path = ObjectPath.IsEmpty() ? SourceNameString : ObjectPath;
					Rec.bActive = MatchCount > 0;
					Rec.bAmbiguous = MatchCount > 1;
					if (MatchCount == 1)
					{
						CheckDataTableSourceWritable(Rec);
					}
					else if (MatchCount > 1)
					{
						Rec.bWritable = false;
						Rec.Reason = TEXT("multiple GameplayTagTableList entries match this source name");
					}
					else
					{
						Rec.bWritable = false;
						Rec.Reason = TEXT("not registered in GameplayTagTableList");
					}
				}
				else
				{
					Rec.Kind = ETagSourceKind::Ini;
					Rec.bRestricted = (Type == EGameplayTagSourceType::RestrictedTagList);
					if (Type == EGameplayTagSourceType::DefaultTagList)
					{
						const FString DefaultPath = GetDefaultSettingsConfigPath();
						Rec.Path = DefaultPath;
						Rec.bActive = true;
						Rec.bAmbiguous = false;
						if (Rec.TagList == nullptr)
						{
							Rec.TagList = GetMutableDefault<UGameplayTagsSettings>();
						}
					}
					else
					{
						TArray<FString> Paths;
						CollectActiveIniPaths(SourceNameString, Rec.bRestricted, Paths);
						if (Paths.Num() == 0)
						{
							Rec.bActive = false;
							Rec.Reason = TEXT("source is not in an active tag search path; retained redirects still apply");
							Rec.Path = Rec.TagList != nullptr ? NormalizeFullPath(Rec.TagList->ConfigFileName)
								: (Rec.RestrictedList != nullptr ? NormalizeFullPath(Rec.RestrictedList->ConfigFileName) : FString());
						}
						else if (Paths.Num() > 1)
						{
							Rec.bActive = true;
							Rec.bAmbiguous = true;
							Rec.Path = Paths[0];
						}
						else
						{
							Rec.Path = Paths[0];
						}
					}
					if (Rec.bActive)
					{
						if (Rec.bAmbiguous)
						{
							Rec.bWritable = false;
							Rec.Reason = TEXT("multiple active ini files share this source name");
						}
						else if (Rec.Path.IsEmpty())
						{
							Rec.bWritable = false;
							Rec.Reason = TEXT("source has no config file path");
						}
						else if (Rec.TagList == nullptr && Rec.RestrictedList == nullptr)
						{
							Rec.bWritable = false;
							Rec.Reason = TEXT("source has no editable tag list");
						}
						else if (Rec.SourceType == EGameplayTagSourceType::DefaultTagList)
						{
							Rec.bWritable = false;
							Rec.Reason = TEXT("DefaultGameplayTags.ini is loaded through merged config layers and is read-only for source-aware authoring; edit a Config/Tags/*.ini source instead");
						}
						else if (IFileManager::Get().FileExists(*Rec.Path) && IFileManager::Get().IsReadOnly(*Rec.Path))
						{
							Rec.bWritable = false;
							Rec.Reason = TEXT("config file is read-only");
						}
						else
						{
							Rec.bWritable = true;
						}
					}
				}
				Out.Add(MoveTemp(Rec));
			}
		}

		// UGameplayTagsSettings::GameplayTagRedirects is read by engine RefreshTagRedirects even when
		// ImportTagsFromConfig disables the default tag source; keep it in redirect/reference planning.
		if (!bHasDefaultSource)
		{
			const UGameplayTagsSettings* Settings = GetDefault<UGameplayTagsSettings>();
			if (Settings != nullptr && Settings->GameplayTagRedirects.Num() > 0)
			{
				FSourceRecord Rec;
				Rec.SourceName = FGameplayTagSource::GetDefaultName();
				Rec.SourceType = EGameplayTagSourceType::DefaultTagList;
				Rec.Kind = ETagSourceKind::Ini;
				Rec.TagList = const_cast<UGameplayTagsSettings*>(Settings);
				Rec.Path = GetDefaultSettingsConfigPath();
				Rec.bActive = false;
				Rec.bWritable = false;
				Rec.bExactCount = false;
				Rec.Reason = TEXT("default tag list import is disabled; retained redirects still apply");
				Out.Add(MoveTemp(Rec));
			}
		}

		// Compute writable exact tag definitions first (used to attribute native counts honestly).
		TSet<FName> WritableDefinedTags;
		for (const FSourceRecord& Rec : Out)
		{
			if (!Rec.bActive || !Rec.bWritable || Rec.Kind == ETagSourceKind::Native)
			{
				continue;
			}
			CollectSourceExactTags(Rec, WritableDefinedTags);
		}

		// Per-source tag counts.
		for (FSourceRecord& Rec : Out)
		{
			if (Rec.Kind == ETagSourceKind::Native)
			{
				int32 Count = 0;
				for (const TPair<FName, FTreeTagNode>& Pair : Snapshot.Nodes)
				{
					const FTreeTagNode& Node = Pair.Value;
					if (Node.bExplicit && Node.SourceNames.Contains(Rec.SourceName) && !WritableDefinedTags.Contains(Pair.Key))
					{
						++Count;
					}
				}
				Rec.TagCount = Count;
				Rec.bExactCount = false;
			}
			else
			{
				TSet<FName> Tags;
				CollectSourceExactTags(Rec, Tags);
				Rec.TagCount = Tags.Num();
				Rec.bExactCount = Rec.bActive && !Rec.bAmbiguous;
			}
		}

		return Out;
	}

	bool IsListableSource(const FSourceRecord& Rec, const FTreeSnapshot& Snapshot)
	{
		if (!Rec.bActive)
		{
			return false;
		}
		if (Rec.Kind == ETagSourceKind::Native)
		{
			for (const TPair<FName, FTreeTagNode>& Pair : Snapshot.Nodes)
			{
				if (Pair.Value.SourceNames.Contains(Rec.SourceName))
				{
					return true;
				}
			}
			return false;
		}
		return true;
	}

	int32 FindSourceIndexByName(const TArray<FSourceRecord>& Sources, const FString& Name)
	{
		const FName NameFName(*Name);
		for (int32 Index = 0; Index < Sources.Num(); ++Index)
		{
			if (Sources[Index].SourceName == NameFName)
			{
				return Index;
			}
		}
		return INDEX_NONE;
	}

	const FSourceRecord* FindSourceByName(const TArray<FSourceRecord>& Sources, const FName& Name)
	{
		for (const FSourceRecord& Rec : Sources)
		{
			if (Rec.SourceName == Name)
			{
				return &Rec;
			}
		}
		return nullptr;
	}

	struct FDefiningSources
	{
		TArray<FName> ExactSources;
		TArray<FName> ExactWritableSources;
		TArray<FName> NativeAttributed;
	};

	FDefiningSources CollectDefiningSources(const FName& TagName, const TArray<FSourceRecord>& Sources, const FTreeSnapshot& Snapshot)
	{
		FDefiningSources Result;
		for (const FSourceRecord& Rec : Sources)
		{
			if (!Rec.bActive || Rec.Kind == ETagSourceKind::Native)
			{
				continue;
			}
			TSet<FName> Tags;
			CollectSourceExactTags(Rec, Tags);
			if (Tags.Contains(TagName))
			{
				Result.ExactSources.Add(Rec.SourceName);
				if (Rec.bWritable)
				{
					Result.ExactWritableSources.Add(Rec.SourceName);
				}
			}
		}
		const FTreeTagNode* Node = Snapshot.Find(TagName);
		if (Node != nullptr && Node->bExplicit)
		{
			for (const FSourceRecord& Rec : Sources)
			{
				if (Rec.Kind == ETagSourceKind::Native && Rec.bActive && Node->SourceNames.Contains(Rec.SourceName))
				{
					Result.NativeAttributed.AddUnique(Rec.SourceName);
				}
			}
		}
		return Result;
	}

	TArray<TSharedPtr<FJsonValue>> StringNamesToJson(const TArray<FName>& Names)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		for (const FName& Name : Names)
		{
			Out.Add(MakeShared<FJsonValueString>(Name.ToString()));
		}
		return Out;
	}

	TArray<TSharedPtr<FJsonValue>> StringListToJson(const TArray<FString>& Values)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		for (const FString& Value : Values)
		{
			Out.Add(MakeShared<FJsonValueString>(Value));
		}
		return Out;
	}

	// ---------------------------------------------------------------------------------------
	// Redirects (public arrays only)
	// ---------------------------------------------------------------------------------------

	struct FRedirectRecord
	{
		int32 SourceIndex = INDEX_NONE;
		FGameplayTagRedirect Redirect;
	};

	TArray<FRedirectRecord> CollectActiveRedirects(const TArray<FSourceRecord>& Sources)
	{
		TArray<FRedirectRecord> Out;
		for (int32 Index = 0; Index < Sources.Num(); ++Index)
		{
			const FSourceRecord& Rec = Sources[Index];
			// Engine RefreshTagRedirects reads every retained TagList source, including sources whose
			// search path was removed and are no longer active for tags; match that input set.
			if (Rec.Kind != ETagSourceKind::Ini || Rec.TagList == nullptr)
			{
				continue;
			}
			if (Rec.SourceType != EGameplayTagSourceType::DefaultTagList && Rec.SourceType != EGameplayTagSourceType::TagList)
			{
				continue;
			}
			for (const FGameplayTagRedirect& Redirect : Rec.TagList->GameplayTagRedirects)
			{
				FRedirectRecord Record;
				Record.SourceIndex = Index;
				Record.Redirect = Redirect;
				Out.Add(Record);
			}
		}
		return Out;
	}

	void BuildAliasMap(const TArray<FRedirectRecord>& Redirects, TMultiMap<FName, FName>& OutAliasMap)
	{
		for (const FRedirectRecord& Record : Redirects)
		{
			OutAliasMap.Add(Record.Redirect.OldTagName, Record.Redirect.NewTagName);
		}
	}

	void AddTransitiveAliasNames(const TMultiMap<FName, FName>& AliasMap, TSet<FName>& InOutNames)
	{
		bool bChanged = true;
		while (bChanged)
		{
			bChanged = false;
			for (const auto& Pair : AliasMap)
			{
				if (InOutNames.Contains(Pair.Value) && !InOutNames.Contains(Pair.Key))
				{
					InOutNames.Add(Pair.Key);
					bChanged = true;
				}
			}
		}
	}

	// ---------------------------------------------------------------------------------------
	// Reference scan
	// ---------------------------------------------------------------------------------------

	struct FReferenceEntry
	{
		FString Asset;
		FString Package;
	};

	void CollectAssetReferences(const TArray<FName>& Names, TArray<FReferenceEntry>& OutEntries, int32& OutTotal, bool& bOutTruncated)
	{
		OutEntries.Reset();
		OutTotal = 0;
		bOutTruncated = false;
		IAssetRegistry* Registry = IAssetRegistry::Get();
		if (Registry == nullptr)
		{
			return;
		}
		TMap<FString, FString> Unique;
		for (const FName& Name : Names)
		{
			TArray<FAssetIdentifier> Referencers;
			Registry->GetReferencers(
				FAssetIdentifier(FGameplayTag::StaticStruct(), Name),
				Referencers,
				UE::AssetRegistry::EDependencyCategory::SearchableName);
			for (const FAssetIdentifier& Identifier : Referencers)
			{
				const FString Asset = Identifier.ToString();
				if (!Asset.IsEmpty())
				{
					Unique.Add(Asset, Identifier.PackageName.ToString());
				}
			}
		}
		TArray<FString> Keys;
		Unique.GetKeys(Keys);
		Keys.Sort();
		OutTotal = Keys.Num();
		const int32 Count = FMath::Min(Keys.Num(), MaxEmbeddedReferences);
		bOutTruncated = Keys.Num() > Count;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			FReferenceEntry Entry;
			Entry.Asset = Keys[Index];
			Entry.Package = Unique.FindRef(Keys[Index]);
			OutEntries.Add(MoveTemp(Entry));
		}
	}

	TArray<TSharedPtr<FJsonValue>> ReferencesToJson(const TArray<FReferenceEntry>& Entries)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		for (const FReferenceEntry& Entry : Entries)
		{
			TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("asset"), Entry.Asset);
			Obj->SetStringField(TEXT("package"), Entry.Package);
			Out.Add(MakeShared<FJsonValueObject>(Obj));
		}
		return Out;
	}

	bool IsRegistryGathering()
	{
		const IAssetRegistry* Registry = IAssetRegistry::Get();
		return Registry != nullptr && Registry->IsGathering();
	}

	// ---------------------------------------------------------------------------------------
	// Source info JSON
	// ---------------------------------------------------------------------------------------

	TSharedPtr<FJsonObject> MakeSourceJson(const FSourceRecord& Rec, const bool bIncludeCounts)
	{
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("name"), Rec.SourceName.ToString());
		Obj->SetStringField(TEXT("kind"), KindToString(Rec.Kind));
		Obj->SetStringField(TEXT("source_type"), KindSourceTypeToString(Rec.SourceType));
		Obj->SetStringField(TEXT("path"), Rec.Path);
		Obj->SetBoolField(TEXT("writable"), Rec.bWritable);
		if (!Rec.bWritable && !Rec.Reason.IsEmpty())
		{
			Obj->SetStringField(TEXT("reason"), Rec.Reason);
		}
		Obj->SetBoolField(TEXT("restricted"), Rec.bRestricted);
		if (bIncludeCounts)
		{
			Obj->SetNumberField(TEXT("tag_count"), Rec.TagCount);
			Obj->SetBoolField(TEXT("exact_count"), Rec.bExactCount);
		}
		return Obj;
	}

	// ---------------------------------------------------------------------------------------
	// Restricted hierarchy validation (mirrors engine ancestor loop)
	// ---------------------------------------------------------------------------------------

	bool ValidateRestrictedAncestors(
		const FString& Tag,
		const bool bRestricted,
		const TFunctionRef<const FTreeTagNode*(const FName&)>& LookupExplicitAncestor,
		FString& OutError)
	{
		TArray<FString> Segments;
		Tag.ParseIntoArray(Segments, TEXT("."), true);
		for (int32 Count = Segments.Num() - 1; Count >= 1; --Count)
		{
			TArray<FString> PrefixSegments;
			PrefixSegments.Append(Segments.GetData(), Count);
			const FString Ancestor = FString::Join(PrefixSegments, TEXT("."));
			const FTreeTagNode* Node = LookupExplicitAncestor(FName(*Ancestor));
			if (Node == nullptr || !Node->bExplicit)
			{
				continue;
			}
			if (bRestricted)
			{
				if (Node->bRestricted)
				{
					return true;
				}
				OutError = FString::Printf(
					TEXT("Restricted tag '%s' cannot be a child of non-restricted tag '%s'"),
					*Tag, *Ancestor);
				return false;
			}
			if (Node->bRestricted)
			{
				if (Node->bAllowNonRestrictedChildren)
				{
					return true;
				}
				OutError = FString::Printf(
					TEXT("Restricted tag '%s' does not allow non-restricted children (creating '%s')"),
					*Ancestor, *Tag);
				return false;
			}
		}
		return true;
	}

	bool ValidateRestrictedAgainstSnapshot(const FString& Tag, const bool bRestricted, const FTreeSnapshot& Snapshot, FString& OutError)
	{
		return ValidateRestrictedAncestors(
			Tag,
			bRestricted,
			[&Snapshot](const FName& Ancestor) { return Snapshot.Find(Ancestor); },
			OutError);
	}

	bool ValidateRestrictedAgainstDefs(
		const FString& Tag,
		const bool bRestricted,
		const TMap<FName, FTreeTagNode>& Defs,
		FString& OutError)
	{
		return ValidateRestrictedAncestors(
			Tag,
			bRestricted,
			[&Defs](const FName& Ancestor) { return Defs.Find(Ancestor); },
			OutError);
	}

	// ---------------------------------------------------------------------------------------
	// Writable source selection for existing tags
	// ---------------------------------------------------------------------------------------

	bool SelectWritableSourceForExistingTag(
		const FString& Tag,
		const FString& ExplicitSource,
		const TArray<FSourceRecord>& Sources,
		const FTreeSnapshot& Snapshot,
		int32& OutSourceIndex,
		FCortexCommandResult& OutError)
	{
		const FName TagFName(*Tag);
		const FDefiningSources Defs = CollectDefiningSources(TagFName, Sources, Snapshot);

		if (!ExplicitSource.IsEmpty())
		{
			FString SourceNameError;
			if (!ValidateSourceName(ExplicitSource, SourceNameError))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, SourceNameError);
				return false;
			}
			const int32 Index = FindSourceIndexByName(Sources, ExplicitSource);
			if (Index == INDEX_NONE || !Sources[Index].bActive)
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::TagSourceNotFound,
					FString::Printf(TEXT("Tag source '%s' is not found or not active"), *ExplicitSource));
				return false;
			}
			const FSourceRecord& Rec = Sources[Index];
			if (!Rec.bWritable)
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::TagSourceReadOnly,
					FString::Printf(TEXT("Tag source '%s' is read-only: %s"), *ExplicitSource, *Rec.Reason));
				return false;
			}
			if (!Defs.ExactSources.Contains(Rec.SourceName))
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("tag"), Tag);
				Details->SetArrayField(TEXT("defining_sources"), StringNamesToJson(Defs.ExactSources));
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::TagNotFound,
					FString::Printf(TEXT("Tag '%s' is not explicitly defined in source '%s'"), *Tag, *ExplicitSource),
					Details);
				return false;
			}
			OutSourceIndex = Index;
			return true;
		}

		if (Defs.ExactWritableSources.Num() == 1)
		{
			OutSourceIndex = FindSourceIndexByName(Sources, Defs.ExactWritableSources[0].ToString());
			return true;
		}
		if (Defs.ExactWritableSources.Num() > 1)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("tag"), Tag);
			Details->SetArrayField(TEXT("sources"), StringNamesToJson(Defs.ExactWritableSources));
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::AmbiguousTagSource,
				FString::Printf(TEXT("Tag '%s' is defined in multiple writable sources; pass source=<name>"), *Tag),
				Details);
			return false;
		}
		if (Defs.NativeAttributed.Num() > 0 || Defs.ExactSources.Num() > 0)
		{
			TArray<FName> ReadOnlyNames = Defs.ExactSources;
			ReadOnlyNames.Append(Defs.NativeAttributed);
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("tag"), Tag);
			Details->SetArrayField(TEXT("sources"), StringNamesToJson(ReadOnlyNames));
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::TagSourceReadOnly,
				FString::Printf(TEXT("Tag '%s' is only defined in read-only source(s): %s"), *Tag, *FString::JoinBy(ReadOnlyNames, TEXT(", "), [](const FName& Name) { return Name.ToString(); })),
				Details);
			return false;
		}
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::TagNotFound,
			FString::Printf(TEXT("Tag '%s' is not explicitly defined in any source"), *Tag));
		return false;
	}

	// ---------------------------------------------------------------------------------------
	// Ini transaction utilities
	// ---------------------------------------------------------------------------------------

	struct FIniListState
	{
		UObject* ConfigObject = nullptr;
		UGameplayTagsList* TagList = nullptr;
		URestrictedGameplayTagsList* RestrictedList = nullptr;
		FString FilePath;
		TArray<FGameplayTagTableRow> SavedRows;
		TArray<FRestrictedGameplayTagTableRow> SavedRestrictedRows;
		TArray<FGameplayTagRedirect> SavedRedirects;
		bool bFileExisted = false;
		bool bSnapshotReadable = true;
		FString SnapshotError;
		TArray<uint8> SavedBytes;
	};

	void CaptureIniState(FIniListState& State, UGameplayTagsList* TagList, URestrictedGameplayTagsList* RestrictedList, const FString& FilePath)
	{
		State.TagList = TagList;
		State.RestrictedList = RestrictedList;
		State.ConfigObject = TagList != nullptr ? static_cast<UObject*>(TagList) : static_cast<UObject*>(RestrictedList);
		State.FilePath = FilePath;
		State.bSnapshotReadable = true;
		State.SnapshotError.Reset();
		if (TagList != nullptr)
		{
			State.SavedRows = TagList->GameplayTagList;
			State.SavedRedirects = TagList->GameplayTagRedirects;
		}
		if (RestrictedList != nullptr)
		{
			State.SavedRestrictedRows = RestrictedList->RestrictedGameplayTagList;
		}
		State.bFileExisted = IFileManager::Get().FileExists(*FilePath);
		State.SavedBytes.Reset();
		if (State.bFileExisted)
		{
			if (!FFileHelper::LoadFileToArray(State.SavedBytes, *FilePath))
			{
				State.bSnapshotReadable = false;
				State.SnapshotError = FString::Printf(TEXT("Failed to read existing config file before edit: %s"), *FilePath);
			}
		}
	}

	bool EnsureIniStatesReadable(const TArray<FIniListState>& States, FString& OutError)
	{
		for (const FIniListState& State : States)
		{
			if (State.bFileExisted && !State.bSnapshotReadable)
			{
				OutError = State.SnapshotError.IsEmpty()
					? FString::Printf(TEXT("Failed to read existing config file before edit: %s"), *State.FilePath)
					: State.SnapshotError;
				return false;
			}
		}
		return true;
	}

	FIniListState* FindOrAddIniState(
		TArray<FIniListState>& States,
		UGameplayTagsList* TagList,
		URestrictedGameplayTagsList* RestrictedList,
		const FString& FilePath)
	{
		for (FIniListState& State : States)
		{
			if (State.TagList == TagList && State.RestrictedList == RestrictedList && PathsEqual(State.FilePath, FilePath))
			{
				return &State;
			}
		}
		FIniListState& State = States.AddDefaulted_GetRef();
		CaptureIniState(State, TagList, RestrictedList, FilePath);
		return &State;
	}

	const TCHAR* GetConfigSectionForList(const UObject* ConfigObject)
	{
		if (ConfigObject != nullptr && ConfigObject->IsA<UGameplayTagsSettings>())
		{
			return TEXT("/Script/GameplayTags.GameplayTagsSettings");
		}
		if (ConfigObject != nullptr && ConfigObject->IsA<URestrictedGameplayTagsList>())
		{
			return TEXT("/Script/GameplayTags.RestrictedGameplayTagsList");
		}
		return TEXT("/Script/GameplayTags.GameplayTagsList");
	}

	template <typename EntryType>
	bool ParseConfigEntries(const TArray<FString>& Entries, UScriptStruct* StructType, TArray<EntryType>& Out)
	{
		Out.Reset();
		for (const FString& Entry : Entries)
		{
			FStringOutputDevice Errors;
			EntryType Parsed{};
			StructType->ImportText(*Entry, &Parsed, nullptr, PPF_None, &Errors, StructType->GetName());
			if (!Errors.IsEmpty())
			{
				return false;
			}
			Out.Add(MoveTemp(Parsed));
		}
		return true;
	}

	bool ConfigEntryEquals(const FGameplayTagTableRow& A, const FGameplayTagTableRow& B)
	{
		// Engine operator== compares only Tag; disk verification must include the comment.
		return A.Tag == B.Tag && A.DevComment == B.DevComment;
	}

	bool ConfigEntryEquals(const FRestrictedGameplayTagTableRow& A, const FRestrictedGameplayTagTableRow& B)
	{
		return A.Tag == B.Tag && A.DevComment == B.DevComment
			&& A.bAllowNonRestrictedChildren == B.bAllowNonRestrictedChildren;
	}

	template <typename EntryType>
	bool ConfigEntryEquals(const EntryType& A, const EntryType& B)
	{
		return A == B;
	}

	template <typename EntryType>
	bool CompareConfigMultisets(const TArray<EntryType>& Expected, const TArray<EntryType>& Actual)
	{
		if (Expected.Num() != Actual.Num())
		{
			return false;
		}
		TArray<bool> Matched;
		Matched.Init(false, Actual.Num());
		for (const EntryType& ExpectedEntry : Expected)
		{
			bool bFound = false;
			for (int32 Index = 0; Index < Actual.Num(); ++Index)
			{
				if (!Matched[Index] && ConfigEntryEquals(ExpectedEntry, Actual[Index]))
				{
					Matched[Index] = true;
					bFound = true;
					break;
				}
			}
			if (!bFound)
			{
				return false;
			}
		}
		return true;
	}

	bool VerifyIniStateOnDisk(const FIniListState& State, FString& OutError)
	{
		if (!IFileManager::Get().FileExists(*State.FilePath))
		{
			OutError = FString::Printf(TEXT("Persisted config file is missing: %s"), *State.FilePath);
			return false;
		}
		// Fresh raw read: loose list writers emit repeated plain keys (Read stores duplicates and
		// combines them), while layer/default writers emit '+Key' operator lines (Read keeps '+' in
		// the key text). Collect both spellings without collapsing duplicate plain entries.
		FConfigFile DiskFile;
		DiskFile.Read(State.FilePath);
		const FString Section = GetConfigSectionForList(State.ConfigObject);
		auto ReadArrayEntries = [&DiskFile, &Section](const TCHAR* Key, TArray<FString>& OutEntries)
		{
			OutEntries.Reset();
			DiskFile.GetArray(*Section, Key, OutEntries);
			TArray<FString> PlusEntries;
			const FString PlusKey = FString(TEXT("+")) + Key;
			DiskFile.GetArray(*Section, *PlusKey, PlusEntries);
			for (const FString& Entry : PlusEntries)
			{
				OutEntries.Add(Entry);
			}
		};
		if (State.RestrictedList != nullptr)
		{
			TArray<FString> Entries;
			ReadArrayEntries(TEXT("RestrictedGameplayTagList"), Entries);
			TArray<FRestrictedGameplayTagTableRow> Parsed;
			if (!ParseConfigEntries(Entries, FRestrictedGameplayTagTableRow::StaticStruct(), Parsed)
				|| !CompareConfigMultisets(State.RestrictedList->RestrictedGameplayTagList, Parsed))
			{
				OutError = FString::Printf(TEXT("Persisted restricted tag rows in '%s' do not match expected state"), *State.FilePath);
				return false;
			}
			return true;
		}
		if (State.TagList != nullptr)
		{
			TArray<FString> RowEntries;
			ReadArrayEntries(TEXT("GameplayTagList"), RowEntries);
			TArray<FGameplayTagTableRow> ParsedRows;
			const bool bParsed = ParseConfigEntries(RowEntries, FGameplayTagTableRow::StaticStruct(), ParsedRows);
			if (!bParsed || !CompareConfigMultisets(State.TagList->GameplayTagList, ParsedRows))
			{
				OutError = FString::Printf(TEXT("Persisted tag rows in '%s' do not match expected state (section=%s entries=%d parsed=%d expected=%d firstEntry=%s parsedError=%d)"),
					*State.FilePath, *Section, RowEntries.Num(), ParsedRows.Num(), State.TagList->GameplayTagList.Num(),
					RowEntries.Num() > 0 ? *RowEntries[0] : TEXT(""), bParsed ? 0 : 1);
				return false;
			}
			TArray<FString> RedirectEntries;
			ReadArrayEntries(TEXT("GameplayTagRedirects"), RedirectEntries);
			TArray<FGameplayTagRedirect> ParsedRedirects;
			if (!ParseConfigEntries(RedirectEntries, FGameplayTagRedirect::StaticStruct(), ParsedRedirects)
				|| !CompareConfigMultisets(State.TagList->GameplayTagRedirects, ParsedRedirects))
			{
				OutError = FString::Printf(TEXT("Persisted tag redirects in '%s' do not match expected state"), *State.FilePath);
				return false;
			}
		}
		return true;
	}

	bool WriteIniState(FIniListState& State, FString& OutError)
	{
		if (State.ConfigObject == nullptr || State.FilePath.IsEmpty())
		{
			OutError = TEXT("Tag source has no editable config file");
			return false;
		}
		const FString Directory = FPaths::GetPath(State.FilePath);
		if (!Directory.IsEmpty() && !IFileManager::Get().DirectoryExists(*Directory))
		{
			IFileManager::Get().MakeDirectory(*Directory, true);
		}
		if (IFileManager::Get().FileExists(*State.FilePath) && IFileManager::Get().IsReadOnly(*State.FilePath))
		{
			OutError = FString::Printf(TEXT("Config file is read-only: %s"), *State.FilePath);
			return false;
		}
		if (!State.ConfigObject->TryUpdateDefaultConfigFile(State.FilePath))
		{
			OutError = FString::Printf(TEXT("Failed to write config file: %s"), *State.FilePath);
			return false;
		}
		return true;
	}

	bool WriteAllIniStates(TArray<FIniListState>& States, FString& OutError)
	{
		for (FIniListState& State : States)
		{
			if (!WriteIniState(State, OutError))
			{
				return false;
			}
		}
		for (const FIniListState& State : States)
		{
			if (!VerifyIniStateOnDisk(State, OutError))
			{
				return false;
			}
		}
		for (const FIniListState& State : States)
		{
			GConfig->LoadFile(FConfigCacheIni::NormalizeConfigIniPath(State.FilePath));
		}
		return true;
	}

	bool RestoreIniState(FIniListState& State, FString& OutError)
	{
		if (State.bFileExisted && !State.bSnapshotReadable)
		{
			OutError = State.SnapshotError.IsEmpty()
				? FString::Printf(TEXT("Refusing to restore unreadable config snapshot: %s"), *State.FilePath)
				: State.SnapshotError;
			return false;
		}
		if (State.TagList != nullptr)
		{
			State.TagList->GameplayTagList = State.SavedRows;
			State.TagList->GameplayTagRedirects = State.SavedRedirects;
		}
		if (State.RestrictedList != nullptr)
		{
			State.RestrictedList->RestrictedGameplayTagList = State.SavedRestrictedRows;
		}
		bool bRestored = true;
		if (State.bFileExisted)
		{
			TArray<uint8> CurrentBytes;
			const bool bAlreadyRestored = FFileHelper::LoadFileToArray(CurrentBytes, *State.FilePath)
				&& CurrentBytes == State.SavedBytes;
			if (!bAlreadyRestored)
			{
				if (!FFileHelper::SaveArrayToFile(State.SavedBytes, *State.FilePath))
				{
					OutError = FString::Printf(TEXT("Failed to restore config file: %s"), *State.FilePath);
					bRestored = false;
				}
				else
				{
					if (!FFileHelper::LoadFileToArray(CurrentBytes, *State.FilePath) || !(CurrentBytes == State.SavedBytes))
					{
						OutError = FString::Printf(TEXT("Restored config file bytes differ: %s"), *State.FilePath);
						bRestored = false;
					}
				}
			}
			GConfig->LoadFile(FConfigCacheIni::NormalizeConfigIniPath(State.FilePath));
		}
		else
		{
			IFileManager::Get().Delete(*State.FilePath, false, true);
			if (IFileManager::Get().FileExists(*State.FilePath))
			{
				OutError = FString::Printf(TEXT("Failed to remove newly created config file: %s"), *State.FilePath);
				bRestored = false;
			}
		}
		return bRestored;
	}

	FCortexCommandResult MakeWriteFailure(
		TArray<FIniListState>& States,
		const FString& ErrorCode,
		const FString& Message)
	{
		FString RestoreError;
		bool bRestored = true;
		for (FIniListState& State : States)
		{
			FString SingleError;
			if (!RestoreIniState(State, SingleError))
			{
				bRestored = false;
				RestoreError = SingleError;
			}
		}
		UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		if (!bRestored)
		{
			Details->SetBoolField(TEXT("rollback_incomplete"), true);
			if (!RestoreError.IsEmpty())
			{
				Details->SetStringField(TEXT("rollback_error"), RestoreError);
			}
		}
		return FCortexCommandRouter::Error(ErrorCode, Message, bRestored ? nullptr : Details);
	}

	// ---------------------------------------------------------------------------------------
	// DataTable transaction utilities
	// ---------------------------------------------------------------------------------------

	struct FTableSnapshotRow
	{
		FName RowName;
		uint8* Memory = nullptr;
	};

	struct FTableState
	{
		UDataTable* Table = nullptr;
		FString Filename;
		const UScriptStruct* RowStruct = nullptr;
		TArray<FTableSnapshotRow> Rows;
		bool bOriginalDirty = false;
	};

	// Command-pattern transaction record: undo/redo of a DataTable tag edit marks a refresh,
	// which the module's PostUndoRedo listener executes after the transaction has fully applied.
	class FCortexTagTableUndoRefreshChange : public FChange
	{
	public:
		virtual EChangeStyle GetChangeType() override { return EChangeStyle::CommandPattern; }
		virtual TUniquePtr<FChange> Execute(UObject* Object) override { return nullptr; }
		virtual void Apply(UObject* Object) override { FCortexDataGameplayTagOps::MarkTagTableUndoRedoRefreshPending(); }
		virtual void Revert(UObject* Object) override { FCortexDataGameplayTagOps::MarkTagTableUndoRedoRefreshPending(); }
		virtual FString ToString() const override { return TEXT("Cortex: refresh GameplayTag tree after DataTable tag edit"); }
	};

	void RecordTagTableUndoRefresh(UDataTable* Table)
	{
		if (GUndo != nullptr && Table != nullptr)
		{
			GUndo->StoreUndo(Table, MakeUnique<FCortexTagTableUndoRefreshChange>());
		}
	}

	void CaptureTableState(FTableState& State, UDataTable* Table, const FString& Filename)
	{
		State.Table = Table;
		State.Filename = Filename;
		State.RowStruct = Table != nullptr ? Table->GetRowStruct() : nullptr;
		UPackage* Package = Table != nullptr ? Table->GetOutermost() : nullptr;
		State.bOriginalDirty = Package != nullptr && Package->IsDirty();
		State.Rows.Reset();
		if (Table == nullptr || State.RowStruct == nullptr)
		{
			return;
		}
		for (const TPair<FName, uint8*>& Pair : Table->GetRowMap())
		{
			if (Pair.Value == nullptr)
			{
				continue;
			}
			FTableSnapshotRow& Row = State.Rows.AddDefaulted_GetRef();
			Row.RowName = Pair.Key;
			Row.Memory = static_cast<uint8*>(FMemory::Malloc(State.RowStruct->GetStructureSize()));
			State.RowStruct->InitializeStruct(Row.Memory);
			State.RowStruct->CopyScriptStruct(Row.Memory, Pair.Value);
		}
	}

	void FreeTableState(FTableState& State)
	{
		for (FTableSnapshotRow& Row : State.Rows)
		{
			if (Row.Memory != nullptr)
			{
				if (State.RowStruct != nullptr)
				{
					State.RowStruct->DestroyStruct(Row.Memory);
				}
				FMemory::Free(Row.Memory);
				Row.Memory = nullptr;
			}
		}
		State.Rows.Reset();
	}

	void AddTableRowCompat(UDataTable* Table, const FName& RowName, const uint8* RowMemory, const UScriptStruct* RowStruct)
	{
#if UE_VERSION_OLDER_THAN(5, 6, 0)
		(void)RowStruct;
		Table->AddRow(RowName, *reinterpret_cast<const FTableRowBase*>(RowMemory));
#else
		Table->AddRow(RowName, RowMemory, RowStruct);
#endif
	}

	void RestoreTableRows(FTableState& State)
	{
		if (State.Table == nullptr || State.RowStruct == nullptr)
		{
			return;
		}
		const TArray<FName> CurrentNames = State.Table->GetRowNames();
		for (const FName& Name : CurrentNames)
		{
			State.Table->RemoveRow(Name);
		}
		for (const FTableSnapshotRow& Row : State.Rows)
		{
			if (Row.Memory != nullptr)
			{
				AddTableRowCompat(State.Table, Row.RowName, Row.Memory, State.RowStruct);
			}
		}
		UPackage* Package = State.Table->GetOutermost();
		if (Package != nullptr)
		{
			Package->SetDirtyFlag(State.bOriginalDirty);
		}
		FCortexEditorUtils::NotifyAssetModified(State.Table);
	}

	bool SaveTableState(FTableState& State, FString& OutError)
	{
		if (State.Table == nullptr)
		{
			OutError = TEXT("DataTable source is unavailable");
			return false;
		}
		UPackage* Package = State.Table->GetOutermost();
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Package, State.Table, *State.Filename, SaveArgs))
		{
			OutError = FString::Printf(TEXT("Failed to save DataTable tag source: %s"), *State.Filename);
			return false;
		}
		if (IAssetRegistry* Registry = IAssetRegistry::Get())
		{
			Registry->ScanFilesSynchronous({ State.Filename }, true);
		}
		return true;
	}

	void AddTagRowToTable(UDataTable* Table, const FName& RowName, const FGameplayTagTableRow& RowData)
	{
		const UScriptStruct* RowStruct = Table->GetRowStruct();
		uint8* Memory = static_cast<uint8*>(FMemory::Malloc(RowStruct->GetStructureSize()));
		RowStruct->InitializeStruct(Memory);
		FGameplayTagTableRow* BaseRow = reinterpret_cast<FGameplayTagTableRow*>(Memory);
		BaseRow->Tag = RowData.Tag;
		BaseRow->DevComment = RowData.DevComment;
		AddTableRowCompat(Table, RowName, Memory, RowStruct);
		RowStruct->DestroyStruct(Memory);
		FMemory::Free(Memory);
	}

	TArray<FName> FindTableRowNamesByTag(UDataTable* Table, const FName& TagName)
	{
		TArray<FName> Out;
		if (Table == nullptr || Table->GetRowStruct() == nullptr
			|| !Table->GetRowStruct()->IsChildOf(FGameplayTagTableRow::StaticStruct()))
		{
			return Out;
		}
		for (const FName& RowName : Table->GetRowNames())
		{
			uint8* RowMemory = Table->FindRowUnchecked(RowName);
			if (RowMemory == nullptr)
			{
				continue;
			}
			const FGameplayTagTableRow* Row = reinterpret_cast<const FGameplayTagTableRow*>(RowMemory);
			if (Row->Tag == TagName)
			{
				Out.Add(RowName);
			}
		}
		return Out;
	}

	bool MakeUniqueTableRowName(UDataTable* Table, const FName& BaseName, FName& OutRowName)
	{
		if (Table->FindRowUnchecked(BaseName) == nullptr)
		{
			OutRowName = BaseName;
			return true;
		}
		const FString BaseString = BaseName.ToString();
		for (int32 Suffix = 2; Suffix < 10000; ++Suffix)
		{
			const FString Candidate = FString::Printf(TEXT("%s_%d"), *BaseString, Suffix);
			if (Candidate.Len() >= NAME_SIZE)
			{
				break;
			}
			const FName CandidateName(*Candidate);
			if (Table->FindRowUnchecked(CandidateName) == nullptr)
			{
				OutRowName = CandidateName;
				return true;
			}
		}
		return false;
	}

	// ---------------------------------------------------------------------------------------
	// Shared command helpers
	// ---------------------------------------------------------------------------------------

	bool ResolveNewFileTarget(
		const FString& Tag,
		const bool bRestricted,
		const TArray<FSourceRecord>& Sources,
		int32& OutSourceIndex,
		bool& bOutNewFile,
		FString& OutNewFilePath,
		FString& OutNewSourceName,
		FCortexCommandResult& OutError)
	{
		bOutNewFile = false;
		OutNewFilePath.Reset();
		OutNewSourceName.Reset();
		FString TargetIni;
		{
			const UCortexSettings* Settings = UCortexSettings::Get();
			FString BestMatch;
			FString BestIni;
			if (Settings != nullptr)
			{
				for (const auto& Pair : Settings->TagPrefixToIniFile)
				{
					if (Tag.StartsWith(Pair.Key) && Pair.Key.Len() > BestMatch.Len())
					{
						BestMatch = Pair.Key;
						BestIni = Pair.Value;
					}
				}
			}
			if (BestIni.IsEmpty())
			{
				TargetIni = FPaths::Combine(FPaths::ProjectConfigDir(), TEXT("Tags"), TEXT("GameplayTags.ini"));
			}
			else if (FPaths::IsRelative(BestIni))
			{
				TargetIni = FPaths::Combine(FPaths::ProjectConfigDir(), BestIni);
			}
			else
			{
				TargetIni = BestIni;
			}
			TargetIni = NormalizeFullPath(TargetIni);
		}

		int32 MatchIndex = INDEX_NONE;
		int32 MatchCount = 0;
		for (int32 Index = 0; Index < Sources.Num(); ++Index)
		{
			const FSourceRecord& Rec = Sources[Index];
			if (Rec.bActive && Rec.Kind == ETagSourceKind::Ini && !Rec.bAmbiguous && PathsEqual(Rec.Path, TargetIni))
			{
				MatchIndex = Index;
				++MatchCount;
			}
		}
		if (MatchCount == 1)
		{
			const FSourceRecord& Rec = Sources[MatchIndex];
			if (bRestricted && Rec.SourceType != EGameplayTagSourceType::RestrictedTagList)
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("Resolved source '%s' is not a restricted tag source; pass source=<restricted source>"), *Rec.SourceName.ToString()));
				return false;
			}
			if (!bRestricted && Rec.SourceType == EGameplayTagSourceType::RestrictedTagList)
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("Resolved source '%s' is a restricted tag source; pass restricted=true"), *Rec.SourceName.ToString()));
				return false;
			}
			if (!Rec.bWritable)
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::TagSourceReadOnly,
					FString::Printf(TEXT("Tag source '%s' is read-only: %s"), *Rec.SourceName.ToString(), *Rec.Reason));
				return false;
			}
			OutSourceIndex = MatchIndex;
			return true;
		}
		if (MatchCount > 1)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::AmbiguousTagSource,
				FString::Printf(TEXT("Multiple active tag sources write to '%s'; pass source=<name>"), *TargetIni));
			return false;
		}

		if (bRestricted)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::TagSourceNotFound,
				FString::Printf(TEXT("No registered restricted tag source writes to '%s'; configure RestrictedConfigFiles or pass source=<restricted source>"), *TargetIni));
			return false;
		}

		const FString DefaultPath = GetDefaultSettingsConfigPath();
		if (PathsEqual(TargetIni, DefaultPath))
		{
			const int32 DefaultIndex = FindSourceIndexByName(Sources, FGameplayTagSource::GetDefaultName().ToString());
			if (DefaultIndex == INDEX_NONE)
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::TagSourceNotFound,
					TEXT("Default GameplayTag settings source is not available"));
				return false;
			}
			if (!Sources[DefaultIndex].bWritable)
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::TagSourceReadOnly,
					FString::Printf(TEXT("Default GameplayTag source is read-only: %s"), *Sources[DefaultIndex].Reason));
				return false;
			}
			OutSourceIndex = DefaultIndex;
			return true;
		}

		if (IsUnderConfigTagsDirectory(TargetIni))
		{
			const FString CleanName = FPaths::GetCleanFilename(TargetIni);
			FString SourceNameError;
			if (!ValidateSourceName(CleanName, SourceNameError))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, SourceNameError);
				return false;
			}
			if (UGameplayTagsManager::Get().FindTagSource(FName(*CleanName)) != nullptr)
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("A tag source named '%s' already exists for another config file"), *CleanName));
				return false;
			}
			bOutNewFile = true;
			OutNewFilePath = TargetIni;
			OutNewSourceName = CleanName;
			return true;
		}

		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::TagSourceNotFound,
			FString::Printf(TEXT("No active tag source writes to '%s'; pass source=<name>"), *TargetIni));
		return false;
	}

}

// ===========================================================================================
// list_gameplay_tag_sources
// ===========================================================================================

FCortexCommandResult FCortexDataGameplayTagOps::ListGameplayTagSources(const TSharedPtr<FJsonObject>& Params)
{
	(void)Params;
	const FTreeSnapshot Snapshot = BuildTreeSnapshot();
	const TArray<FSourceRecord> Sources = EnumerateTagSources(Snapshot);

	TArray<const FSourceRecord*> Filtered;
	for (const FSourceRecord& Rec : Sources)
	{
		if (IsListableSource(Rec, Snapshot))
		{
			Filtered.Add(&Rec);
		}
	}
	Filtered.Sort([](const FSourceRecord& L, const FSourceRecord& R)
	{
		auto KindOrder = [](const ETagSourceKind Kind)
		{
			switch (Kind)
			{
			case ETagSourceKind::Ini:
				return 0;
			case ETagSourceKind::DataTable:
				return 1;
			case ETagSourceKind::Native:
				return 2;
			default:
				return 3;
			}
		};
		const int32 LOrder = KindOrder(L.Kind);
		const int32 ROrder = KindOrder(R.Kind);
		if (LOrder != ROrder)
		{
			return LOrder < ROrder;
		}
		return L.SourceName.ToString().Compare(R.SourceName.ToString(), ESearchCase::IgnoreCase) < 0;
	});

	TArray<TSharedPtr<FJsonValue>> SourceArray;
	for (const FSourceRecord* Rec : Filtered)
	{
		SourceArray.Add(MakeShared<FJsonValueObject>(MakeSourceJson(*Rec, true)));
	}
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("sources"), SourceArray);
	Data->SetNumberField(TEXT("count"), SourceArray.Num());
	return FCortexCommandRouter::Success(Data);
}

// ===========================================================================================
// get_gameplay_tag
// ===========================================================================================

FCortexCommandResult FCortexDataGameplayTagOps::GetGameplayTag(const TSharedPtr<FJsonObject>& Params)
{
	FString Tag;
	FCortexCommandResult ParamError;
	if (!ReadStringParam(Params, TEXT("tag"), true, true, Tag, ParamError))
	{
		return ParamError;
	}
	FString ValidationError;
	if (!ValidateTagString(Tag, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidTag, ValidationError);
	}

	const FTreeSnapshot Snapshot = BuildTreeSnapshot();
	const TArray<FSourceRecord> Sources = EnumerateTagSources(Snapshot);
	const FName RequestedFName(*Tag);

	const FTreeTagNode* Node = Snapshot.Find(RequestedFName);
	bool bRedirected = false;
	FString ResolvedTagString = Tag;
	if (Node == nullptr)
	{
		const FGameplayTag Resolved = UGameplayTagsManager::Get().RequestGameplayTag(RequestedFName, false);
		if (Resolved.IsValid() && !Resolved.GetTagName().IsNone())
		{
			ResolvedTagString = Resolved.ToString();
			Node = Snapshot.Find(FName(*ResolvedTagString));
			bRedirected = Node != nullptr && FName(*ResolvedTagString) != RequestedFName;
		}
		if (Node == nullptr)
		{
			const TArray<FRedirectRecord> Redirects = CollectActiveRedirects(Sources);
			for (const FRedirectRecord& Record : Redirects)
			{
				if (Record.Redirect.OldTagName == RequestedFName)
				{
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					Details->SetStringField(TEXT("tag"), Tag);
					Details->SetStringField(TEXT("redirect_target"), Record.Redirect.NewTagName.ToString());
					return FCortexCommandRouter::Error(
						CortexErrorCodes::TagNotFound,
						FString::Printf(TEXT("Tag '%s' redirects to missing tag '%s'"), *Tag, *Record.Redirect.NewTagName.ToString()),
						Details);
				}
			}
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TagNotFound,
				FString::Printf(TEXT("GameplayTag not found: %s"), *Tag));
		}
	}

	const FName CanonicalFName(*ResolvedTagString);
	const FDefiningSources Defs = CollectDefiningSources(CanonicalFName, Sources, Snapshot);

	TArray<TSharedPtr<FJsonValue>> SourcesArray;
	FString FirstExplicitSource;
	FString FirstAnySource;
	for (const FName& SourceName : Node->SourceNames)
	{
		const FSourceRecord* Rec = FindSourceByName(Sources, SourceName);
		if (Rec == nullptr)
		{
			continue;
		}
		if (FirstAnySource.IsEmpty())
		{
			FirstAnySource = Rec->SourceName.ToString();
		}
		TSharedPtr<FJsonObject> SourceJson = MakeSourceJson(*Rec, false);
		const bool bNative = Rec->Kind == ETagSourceKind::Native;
		const bool bDefines = bNative
			? Defs.NativeAttributed.Contains(Rec->SourceName)
			: Defs.ExactSources.Contains(Rec->SourceName);
		SourceJson->SetBoolField(TEXT("defines_explicitly"), bDefines && Node->bExplicit);
		SourceJson->SetBoolField(TEXT("ownership_exact"), !bNative);
		if (bDefines && FirstExplicitSource.IsEmpty())
		{
			FirstExplicitSource = Rec->SourceName.ToString();
		}
		SourcesArray.Add(MakeShared<FJsonValueObject>(SourceJson));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("tag"), Node->Tag);
	Data->SetStringField(TEXT("requested_tag"), Tag);
	Data->SetBoolField(TEXT("redirected"), bRedirected);
	Data->SetStringField(TEXT("comment"), Node->Comment);
	Data->SetBoolField(TEXT("explicit"), Node->bExplicit);
	Data->SetBoolField(TEXT("restricted"), Node->bRestricted);
	Data->SetBoolField(TEXT("allow_non_restricted_children"), Node->bAllowNonRestrictedChildren);
	Data->SetArrayField(TEXT("parent_tags"), StringListToJson(BuildParentTagStrings(Node->Tag)));
	const int32 ChildCount = Node->Children.Num();
	const int32 EmbeddedChildren = FMath::Min(ChildCount, MaxEmbeddedChildren);
	TArray<FString> ChildTags;
	for (int32 Index = 0; Index < EmbeddedChildren; ++Index)
	{
		ChildTags.Add(Node->Children[Index]);
	}
	Data->SetArrayField(TEXT("child_tags"), StringListToJson(ChildTags));
	Data->SetNumberField(TEXT("child_count"), ChildCount);
	Data->SetBoolField(TEXT("child_tags_truncated"), ChildCount > EmbeddedChildren);
	Data->SetArrayField(TEXT("sources"), SourcesArray);
	Data->SetStringField(TEXT("source"), !FirstExplicitSource.IsEmpty() ? FirstExplicitSource : FirstAnySource);
	return FCortexCommandRouter::Success(Data);
}

// ===========================================================================================
// add_gameplay_tag
// ===========================================================================================

FCortexCommandResult FCortexDataGameplayTagOps::AddGameplayTag(const TSharedPtr<FJsonObject>& Params)
{
	FString Tag;
	FString Comment;
	FString ExplicitSource;
	bool bRestricted = false;
	bool bDryRun = false;
	FCortexCommandResult ParamError;
	if (!ReadStringParam(Params, TEXT("tag"), true, true, Tag, ParamError)
		|| !ReadStringParam(Params, TEXT("comment"), false, true, Comment, ParamError)
		|| !ReadStringParam(Params, TEXT("source"), false, false, ExplicitSource, ParamError)
		|| !ReadBoolParam(Params, TEXT("restricted"), false, bRestricted, ParamError)
		|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, ParamError))
	{
		return ParamError;
	}

	FString ValidationError;
	if (!ValidateTagString(Tag, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidTag, ValidationError);
	}

	const FTreeSnapshot Snapshot = BuildTreeSnapshot();
	TArray<FSourceRecord> Sources = EnumerateTagSources(Snapshot);
	const FName TagFName(*Tag);

	// Duplicate check: any explicit definition (including native).
	const FTreeTagNode* ExistingNode = Snapshot.Find(TagFName);
	if (ExistingNode != nullptr && ExistingNode->bExplicit)
	{
		const FDefiningSources Defs = CollectDefiningSources(TagFName, Sources, Snapshot);
		TArray<FName> OwnerNames = Defs.ExactSources;
		OwnerNames.Append(Defs.NativeAttributed);
		if (OwnerNames.Num() == 0)
		{
			OwnerNames = ExistingNode->SourceNames;
		}
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("tag"), Tag);
		Details->SetArrayField(TEXT("sources"), StringNamesToJson(OwnerNames));
		const FString OwnerList = OwnerNames.Num() > 0
			? FString::JoinBy(OwnerNames, TEXT(", "), [](const FName& Name) { return Name.ToString(); })
			: FString(TEXT("unknown"));
		return FCortexCommandRouter::Error(
			CortexErrorCodes::TagExists,
			FString::Printf(TEXT("GameplayTag '%s' already exists in source(s): %s"), *Tag, *OwnerList),
			Details);
	}

	// Resolve target source.
	int32 TargetSourceIndex = INDEX_NONE;
	bool bNewIniFile = false;
	FString NewIniFilePath;
	FString NewIniSourceName;
	ETagSourceKind TargetKind = ETagSourceKind::Ini;
	FString TargetPath;
	UGameplayTagsList* NewTagList = nullptr;
	TStrongObjectPtr<UGameplayTagsList> NewTagListHolder;

	if (!ExplicitSource.IsEmpty())
	{
		FString SourceNameError;
		if (!ValidateSourceName(ExplicitSource, SourceNameError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, SourceNameError);
		}
		const int32 Index = FindSourceIndexByName(Sources, ExplicitSource);
		if (Index == INDEX_NONE || !Sources[Index].bActive)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TagSourceNotFound,
				FString::Printf(TEXT("Tag source '%s' is not found or not active"), *ExplicitSource));
		}
		const FSourceRecord& Rec = Sources[Index];
		if (!Rec.bWritable)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TagSourceReadOnly,
				FString::Printf(TEXT("Tag source '%s' is read-only: %s"), *ExplicitSource, *Rec.Reason));
		}
		if (bRestricted && Rec.SourceType != EGameplayTagSourceType::RestrictedTagList)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Source '%s' is not a restricted tag source; restricted tags require a RestrictedConfigFiles source"), *ExplicitSource));
		}
		if (!bRestricted && Rec.SourceType == EGameplayTagSourceType::RestrictedTagList)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Source '%s' is a restricted tag source; pass restricted=true"), *ExplicitSource));
		}
		TargetSourceIndex = Index;
		TargetKind = Rec.Kind;
		TargetPath = Rec.Path;
	}
	else
	{
		FCortexCommandResult ResolveError;
		if (!ResolveNewFileTarget(Tag, bRestricted, Sources, TargetSourceIndex, bNewIniFile, NewIniFilePath, NewIniSourceName, ResolveError))
		{
			return ResolveError;
		}
		if (bNewIniFile)
		{
			TargetKind = ETagSourceKind::Ini;
			TargetPath = NewIniFilePath;
			NewTagList = NewObject<UGameplayTagsList>(GetTransientPackage(), NAME_None, RF_Transient);
			NewTagList->ConfigFileName = NewIniFilePath;
			NewTagListHolder.Reset(NewTagList);
		}
		else
		{
			const FSourceRecord& Rec = Sources[TargetSourceIndex];
			TargetKind = Rec.Kind;
			TargetPath = Rec.Path;
			if (bRestricted && Rec.SourceType != EGameplayTagSourceType::RestrictedTagList)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("Source '%s' is not a restricted tag source"), *Rec.SourceName.ToString()));
			}
			if (!bRestricted && Rec.SourceType == EGameplayTagSourceType::RestrictedTagList)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("Source '%s' is a restricted tag source; pass restricted=true"), *Rec.SourceName.ToString()));
			}
		}
	}

	// Restricted hierarchy rules mirror the engine ancestor loop.
	FString HierarchyError;
	if (!ValidateRestrictedAgainstSnapshot(Tag, bRestricted, Snapshot, HierarchyError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, HierarchyError);
	}
	// The new explicit definition can become a parent of existing explicit tags; validate
	// surviving descendants against the proposed hierarchy before any write.
	{
		TMap<FName, FTreeTagNode> ProposedDefs;
		for (const TPair<FName, FTreeTagNode>& Pair : Snapshot.Nodes)
		{
			if (Pair.Value.bExplicit)
			{
				ProposedDefs.Add(Pair.Key, Pair.Value);
			}
		}
		FTreeTagNode AddedDef;
		AddedDef.Tag = Tag;
		AddedDef.bExplicit = true;
		AddedDef.bRestricted = bRestricted;
		AddedDef.bAllowNonRestrictedChildren = !bRestricted;
		ProposedDefs.Add(TagFName, AddedDef);
		for (const TPair<FName, FTreeTagNode>& Pair : ProposedDefs)
		{
			const FString Candidate = Pair.Key.ToString();
			if (Pair.Key != TagFName && !Candidate.StartsWith(Tag + TEXT(".")))
			{
				continue;
			}
			if (!ValidateRestrictedAgainstDefs(Candidate, Pair.Value.bRestricted, ProposedDefs, HierarchyError))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, HierarchyError);
			}
		}
	}

	// Active alias cleanup (an alias with OldTagName == Tag masks the new definition).
	const TArray<FRedirectRecord> Redirects = CollectActiveRedirects(Sources);
	TArray<FRedirectRecord> AliasesToRemove;
	TArray<FGameplayTagRedirect> RemovedRedirects;
	for (const FRedirectRecord& Record : Redirects)
	{
		if (Record.Redirect.OldTagName == TagFName)
		{
			AliasesToRemove.Add(Record);
			RemovedRedirects.AddUnique(Record.Redirect);
			if (TargetKind == ETagSourceKind::DataTable)
			{
				const FSourceRecord& Owner = Sources[Record.SourceIndex];
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("An existing redirect '%s' -> '%s' in source '%s' masks this tag; remove it before adding a DataTable tag"),
						*Tag, *Record.Redirect.NewTagName.ToString(), *Owner.SourceName.ToString()));
			}
			if (!Sources[Record.SourceIndex].bWritable)
			{
				const FSourceRecord& Owner = Sources[Record.SourceIndex];
				return FCortexCommandRouter::Error(
					CortexErrorCodes::TagSourceReadOnly,
					FString::Printf(TEXT("An existing redirect in read-only source '%s' masks this tag: %s"), *Owner.SourceName.ToString(), *Owner.Reason));
			}
		}
	}

	auto BuildRedirectRemovedJson = [&RemovedRedirects]()
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		const int32 Count = FMath::Min(RemovedRedirects.Num(), MaxEmbeddedRedirects);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("old"), RemovedRedirects[Index].OldTagName.ToString());
			Obj->SetStringField(TEXT("new"), RemovedRedirects[Index].NewTagName.ToString());
			Out.Add(MakeShared<FJsonValueObject>(Obj));
		}
		return Out;
	};

	const FString ResponseSourceName = bNewIniFile ? NewIniSourceName : Sources[TargetSourceIndex].SourceName.ToString();

	if (bDryRun)
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("tag"), Tag);
		Data->SetStringField(TEXT("source"), ResponseSourceName);
		Data->SetStringField(TEXT("kind"), KindToString(TargetKind));
		Data->SetStringField(TEXT("path"), TargetPath);
		Data->SetStringField(TEXT("comment"), Comment);
		Data->SetBoolField(TEXT("restricted"), bRestricted);
		Data->SetBoolField(TEXT("dry_run"), true);
		Data->SetBoolField(TEXT("created"), false);
		Data->SetBoolField(TEXT("would_create"), true);
		Data->SetArrayField(TEXT("redirects_removed"), BuildRedirectRemovedJson());
		return FCortexCommandRouter::Success(Data);
	}

	auto VerifyAdded = [&Tag, &TagFName]()
	{
		const FTreeSnapshot After = BuildTreeSnapshot();
		const FTreeTagNode* AfterNode = After.Find(TagFName);
		if (AfterNode == nullptr || !AfterNode->bExplicit)
		{
			return false;
		}
		const FGameplayTag Resolved = UGameplayTagsManager::Get().RequestGameplayTag(TagFName, false);
		return Resolved.IsValid() && Resolved.GetTagName() == TagFName;
	};

	if (TargetKind == ETagSourceKind::DataTable)
	{
		FSourceRecord& TargetRec = Sources[TargetSourceIndex];
		FTableState TableState;
		CaptureTableState(TableState, TargetRec.DataTable, TargetRec.PackageFilename);
		FName RowName;
		if (!MakeUniqueTableRowName(TargetRec.DataTable, TagFName, RowName))
		{
			FreeTableState(TableState);
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Could not allocate a unique DataTable row name for '%s'"), *Tag));
		}
		TUniquePtr<FScopedTransaction> TableTransaction = MakeUnique<FScopedTransaction>(
			FText::FromString(FString::Printf(TEXT("Cortex: Add GameplayTag '%s'"), *Tag)));
		TargetRec.DataTable->SetFlags(RF_Transactional);
		TargetRec.DataTable->Modify();
		FGameplayTagTableRow RowData;
		RowData.Tag = TagFName;
		RowData.DevComment = Comment;
		AddTagRowToTable(TargetRec.DataTable, RowName, RowData);
		FCortexEditorUtils::NotifyAssetModified(TargetRec.DataTable);
		FString SaveError;
		if (!SaveTableState(TableState, SaveError))
		{
			RestoreTableRows(TableState);
			TableTransaction->Cancel();
			TableTransaction.Reset();
			FreeTableState(TableState);
			return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError);
		}
		UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
		if (!VerifyAdded())
		{
			RestoreTableRows(TableState);
			FString ResaveError;
			const bool bResaved = SaveTableState(TableState, ResaveError);
			TableTransaction->Cancel();
			TableTransaction.Reset();
			UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
			FreeTableState(TableState);
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			if (!bResaved)
			{
				Details->SetBoolField(TEXT("rollback_incomplete"), true);
				Details->SetStringField(TEXT("rollback_error"), ResaveError);
			}
			return FCortexCommandRouter::Error(
				CortexErrorCodes::SerializationError,
				FString::Printf(TEXT("Tag '%s' did not register after refresh"), *Tag),
				Details);
		}
		RecordTagTableUndoRefresh(TargetRec.DataTable);
		TableTransaction.Reset();
		FreeTableState(TableState);
	}
	else
	{
		TArray<FIniListState> States;
		UGameplayTagsList* TargetTagList = nullptr;
		URestrictedGameplayTagsList* TargetRestrictedList = nullptr;
		FString TargetFilePath;
		if (bNewIniFile)
		{
			TargetTagList = NewTagList;
			TargetFilePath = NewIniFilePath;
		}
		else
		{
			FSourceRecord& TargetRec = Sources[TargetSourceIndex];
			TargetTagList = TargetRec.TagList;
			TargetRestrictedList = TargetRec.RestrictedList;
			TargetFilePath = TargetRec.Path;
		}
		FindOrAddIniState(States, TargetTagList, TargetRestrictedList, TargetFilePath);
		for (const FRedirectRecord& Record : AliasesToRemove)
		{
			FSourceRecord& Owner = Sources[Record.SourceIndex];
			FindOrAddIniState(States, Owner.TagList, nullptr, Owner.Path);
		}
		FString SnapshotError;
		if (!EnsureIniStatesReadable(States, SnapshotError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SnapshotError);
		}

		// Mutate in-memory arrays after all snapshots are captured.
		if (TargetRestrictedList != nullptr)
		{
			TargetRestrictedList->RestrictedGameplayTagList.Add(FRestrictedGameplayTagTableRow(TagFName, Comment, false));
		}
		else if (TargetTagList != nullptr)
		{
			TargetTagList->GameplayTagList.Add(FGameplayTagTableRow(TagFName, Comment));
		}
		for (const FRedirectRecord& Record : AliasesToRemove)
		{
			FSourceRecord& Owner = Sources[Record.SourceIndex];
			if (Owner.TagList != nullptr)
			{
				Owner.TagList->GameplayTagRedirects.RemoveAll([&TagFName](const FGameplayTagRedirect& Redirect)
				{
					return Redirect.OldTagName == TagFName;
				});
			}
		}

		FString WriteError;
		if (!WriteAllIniStates(States, WriteError))
		{
			return MakeWriteFailure(States, CortexErrorCodes::SaveFailed, WriteError);
		}
		UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
		if (!VerifyAdded())
		{
			return MakeWriteFailure(
				States,
				CortexErrorCodes::SerializationError,
				FString::Printf(TEXT("Tag '%s' did not register after refresh"), *Tag));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("tag"), Tag);
		Data->SetStringField(TEXT("source"), ResponseSourceName);
		Data->SetStringField(TEXT("kind"), KindToString(TargetKind));
		Data->SetStringField(TEXT("path"), TargetPath);
		Data->SetStringField(TEXT("comment"), Comment);
		Data->SetBoolField(TEXT("restricted"), bRestricted);
		Data->SetBoolField(TEXT("dry_run"), false);
		Data->SetBoolField(TEXT("created"), true);
		Data->SetArrayField(TEXT("redirects_removed"), BuildRedirectRemovedJson());
		return FCortexCommandRouter::Success(Data);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("tag"), Tag);
	Data->SetStringField(TEXT("source"), ResponseSourceName);
	Data->SetStringField(TEXT("kind"), KindToString(TargetKind));
	Data->SetStringField(TEXT("path"), TargetPath);
	Data->SetStringField(TEXT("comment"), Comment);
	Data->SetBoolField(TEXT("restricted"), bRestricted);
	Data->SetBoolField(TEXT("dry_run"), false);
	Data->SetBoolField(TEXT("created"), true);
	Data->SetArrayField(TEXT("redirects_removed"), BuildRedirectRemovedJson());
	return FCortexCommandRouter::Success(Data);
}

// ===========================================================================================
// Internal helpers for rename/remove/comment responses
// ===========================================================================================

namespace
{
	struct FTagRenameMapping
	{
		FName Old;
		FName New;
		FString OldStr;
		FString NewStr;
		bool bRestricted = false;
		bool bAllowNonRestrictedChildren = true;
	};

	struct FAliasPlanEntry
	{
		int32 OwnerIndex = INDEX_NONE;
		FGameplayTagRedirect Redirect;
	};

	TArray<TSharedPtr<FJsonValue>> RedirectsToJson(const TArray<FAliasPlanEntry>& Entries)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		const int32 Count = FMath::Min(Entries.Num(), MaxEmbeddedRedirects);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("old"), Entries[Index].Redirect.OldTagName.ToString());
			Obj->SetStringField(TEXT("new"), Entries[Index].Redirect.NewTagName.ToString());
			Out.Add(MakeShared<FJsonValueObject>(Obj));
		}
		return Out;
	}

	TArray<TSharedPtr<FJsonValue>> RedirectListToJson(const TArray<FGameplayTagRedirect>& Entries)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		const int32 Count = FMath::Min(Entries.Num(), MaxEmbeddedRedirects);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("old"), Entries[Index].OldTagName.ToString());
			Obj->SetStringField(TEXT("new"), Entries[Index].NewTagName.ToString());
			Out.Add(MakeShared<FJsonValueObject>(Obj));
		}
		return Out;
	}

	void AddReferenceReportFields(
		const TSharedPtr<FJsonObject>& Data,
		const TArray<FReferenceEntry>& Entries,
		const int32 Total,
		const bool bTruncated,
		const bool bComplete)
	{
		Data->SetArrayField(TEXT("references"), ReferencesToJson(Entries));
		Data->SetNumberField(TEXT("reference_count"), Total);
		Data->SetBoolField(TEXT("references_truncated"), bTruncated);
		Data->SetBoolField(TEXT("references_complete"), bComplete);
		Data->SetBoolField(TEXT("references_rewritten"), false);
	}

	void AddReferencerReportFields(
		const TSharedPtr<FJsonObject>& Data,
		const TArray<FReferenceEntry>& Entries,
		const int32 Total,
		const bool bTruncated,
		const bool bComplete)
	{
		Data->SetArrayField(TEXT("referencers"), ReferencesToJson(Entries));
		Data->SetNumberField(TEXT("reference_count"), Total);
		Data->SetBoolField(TEXT("referencers_truncated"), bTruncated);
		Data->SetBoolField(TEXT("references_complete"), bComplete);
	}

	void FillTagChildFields(const TSharedPtr<FJsonObject>& Data, const FTreeTagNode& Node)
	{
		const int32 ChildCount = Node.Children.Num();
		const int32 Embedded = FMath::Min(ChildCount, MaxEmbeddedChildren);
		TArray<FString> ChildTags;
		for (int32 Index = 0; Index < Embedded; ++Index)
		{
			ChildTags.Add(Node.Children[Index]);
		}
		Data->SetArrayField(TEXT("child_tags"), StringListToJson(ChildTags));
		Data->SetNumberField(TEXT("child_count"), ChildCount);
		Data->SetBoolField(TEXT("child_tags_truncated"), ChildCount > Embedded);
	}

	FString JoinSourceNames(const TArray<FName>& Names)
	{
		return FString::JoinBy(Names, TEXT(", "), [](const FName& Name) { return Name.ToString(); });
	}

	bool VerifyTagNodeStateAfterRefresh(
		const FName& TagName,
		const bool bExpectExplicit,
		FString& OutEffectiveComment)
	{
		const FTreeSnapshot After = BuildTreeSnapshot();
		const FTreeTagNode* Node = After.Find(TagName);
		if (bExpectExplicit)
		{
			if (Node == nullptr || !Node->bExplicit)
			{
				return false;
			}
			OutEffectiveComment = Node->Comment;
			return true;
		}
		return Node == nullptr || !Node->bExplicit;
	}
}

// ===========================================================================================
// set_gameplay_tag_comment
// ===========================================================================================

FCortexCommandResult FCortexDataGameplayTagOps::SetGameplayTagComment(const TSharedPtr<FJsonObject>& Params)
{
	FString Tag;
	FString Comment;
	FString ExplicitSource;
	FCortexCommandResult ParamError;
	if (!ReadStringParam(Params, TEXT("tag"), true, true, Tag, ParamError)
		|| !ReadStringParam(Params, TEXT("comment"), true, true, Comment, ParamError)
		|| !ReadStringParam(Params, TEXT("source"), false, false, ExplicitSource, ParamError))
	{
		return ParamError;
	}
	FString ValidationError;
	if (!ValidateTagString(Tag, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidTag, ValidationError);
	}

	const FTreeSnapshot Snapshot = BuildTreeSnapshot();
	const TArray<FSourceRecord> Sources = EnumerateTagSources(Snapshot);
	int32 SourceIndex = INDEX_NONE;
	FCortexCommandResult SelectError;
	if (!SelectWritableSourceForExistingTag(Tag, ExplicitSource, Sources, Snapshot, SourceIndex, SelectError))
	{
		return SelectError;
	}
	const FSourceRecord& Rec = Sources[SourceIndex];
	const FName TagFName(*Tag);

	if (Rec.Kind == ETagSourceKind::DataTable)
	{
		FTableState TableState;
		CaptureTableState(TableState, Rec.DataTable, Rec.PackageFilename);
		const TArray<FName> RowNames = FindTableRowNamesByTag(Rec.DataTable, TagFName);
		if (RowNames.Num() == 0)
		{
			FreeTableState(TableState);
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TagNotFound,
				FString::Printf(TEXT("Tag '%s' has no matching row in source '%s'"), *Tag, *Rec.SourceName.ToString()));
		}
		TUniquePtr<FScopedTransaction> TableTransaction = MakeUnique<FScopedTransaction>(
			FText::FromString(FString::Printf(TEXT("Cortex: Set GameplayTag Comment '%s'"), *Tag)));
		Rec.DataTable->SetFlags(RF_Transactional);
		Rec.DataTable->Modify();
		for (const FName& RowName : RowNames)
		{
			uint8* RowMemory = Rec.DataTable->FindRowUnchecked(RowName);
			if (RowMemory != nullptr)
			{
				reinterpret_cast<FGameplayTagTableRow*>(RowMemory)->DevComment = Comment;
			}
		}
		FCortexEditorUtils::NotifyAssetModified(Rec.DataTable);
		FString SaveError;
		if (!SaveTableState(TableState, SaveError))
		{
			RestoreTableRows(TableState);
			TableTransaction->Cancel();
			TableTransaction.Reset();
			FreeTableState(TableState);
			return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError);
		}
		UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
		FString EffectiveComment;
		if (!VerifyTagNodeStateAfterRefresh(TagFName, true, EffectiveComment))
		{
			RestoreTableRows(TableState);
			FString ResaveError;
			const bool bResaved = SaveTableState(TableState, ResaveError);
			TableTransaction->Cancel();
			TableTransaction.Reset();
			UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
			FreeTableState(TableState);
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			if (!bResaved)
			{
				Details->SetBoolField(TEXT("rollback_incomplete"), true);
				Details->SetStringField(TEXT("rollback_error"), ResaveError);
			}
			return FCortexCommandRouter::Error(
				CortexErrorCodes::SerializationError,
				FString::Printf(TEXT("Comment update for '%s' could not be verified after refresh"), *Tag),
				Details);
		}
		RecordTagTableUndoRefresh(Rec.DataTable);
		TableTransaction.Reset();
		FreeTableState(TableState);
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("tag"), Tag);
		Data->SetStringField(TEXT("source"), Rec.SourceName.ToString());
		Data->SetStringField(TEXT("kind"), KindToString(Rec.Kind));
		Data->SetStringField(TEXT("path"), Rec.Path);
		Data->SetStringField(TEXT("comment"), Comment);
		Data->SetStringField(TEXT("effective_comment"), EffectiveComment);
		return FCortexCommandRouter::Success(Data);
	}

	TArray<FIniListState> States;
	FindOrAddIniState(States, Rec.TagList, Rec.RestrictedList, Rec.Path);
	FString SnapshotError;
	if (!EnsureIniStatesReadable(States, SnapshotError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SnapshotError);
	}
	bool bChanged = false;
	if (Rec.bRestricted && Rec.RestrictedList != nullptr)
	{
		for (FRestrictedGameplayTagTableRow& Row : Rec.RestrictedList->RestrictedGameplayTagList)
		{
			if (Row.Tag == TagFName)
			{
				Row.DevComment = Comment;
				bChanged = true;
			}
		}
	}
	else if (Rec.TagList != nullptr)
	{
		for (FGameplayTagTableRow& Row : Rec.TagList->GameplayTagList)
		{
			if (Row.Tag == TagFName)
			{
				Row.DevComment = Comment;
				bChanged = true;
			}
		}
	}
	if (!bChanged)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::TagNotFound,
			FString::Printf(TEXT("Tag '%s' has no matching row in source '%s'"), *Tag, *Rec.SourceName.ToString()));
	}

	FString WriteError;
	if (!WriteAllIniStates(States, WriteError))
	{
		return MakeWriteFailure(States, CortexErrorCodes::SaveFailed, WriteError);
	}
	UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
	FString EffectiveComment;
	if (!VerifyTagNodeStateAfterRefresh(TagFName, true, EffectiveComment))
	{
		return MakeWriteFailure(
			States,
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Comment update for '%s' could not be verified after refresh"), *Tag));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("tag"), Tag);
	Data->SetStringField(TEXT("source"), Rec.SourceName.ToString());
	Data->SetStringField(TEXT("kind"), KindToString(Rec.Kind));
	Data->SetStringField(TEXT("path"), Rec.Path);
	Data->SetStringField(TEXT("comment"), Comment);
	Data->SetStringField(TEXT("effective_comment"), EffectiveComment);
	return FCortexCommandRouter::Success(Data);
}

// ===========================================================================================
// rename_gameplay_tag
// ===========================================================================================

FCortexCommandResult FCortexDataGameplayTagOps::RenameGameplayTag(const TSharedPtr<FJsonObject>& Params)
{
	FString From;
	FString To;
	FString ExplicitSource;
	bool bDryRun = false;
	bool bForce = false;
	FCortexCommandResult ParamError;
	if (!ReadStringParam(Params, TEXT("from"), true, true, From, ParamError)
		|| !ReadStringParam(Params, TEXT("to"), true, true, To, ParamError)
		|| !ReadStringParam(Params, TEXT("source"), false, false, ExplicitSource, ParamError)
		|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, ParamError)
		|| !ReadBoolParam(Params, TEXT("force"), false, bForce, ParamError))
	{
		return ParamError;
	}

	FString ValidationError;
	if (!ValidateTagString(From, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidTag, ValidationError);
	}
	if (!ValidateTagString(To, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidTag, ValidationError);
	}
	const FName FromFName(*From);
	const FName ToFName(*To);
	if (FromFName == ToFName)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Cannot rename '%s' to the same name"), *From));
	}
	if (To.StartsWith(From + TEXT("."), ESearchCase::IgnoreCase))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Cannot rename '%s' under itself ('%s')"), *From, *To));
	}

	const FTreeSnapshot Snapshot = BuildTreeSnapshot();
	TArray<FSourceRecord> Sources = EnumerateTagSources(Snapshot);
	const FTreeTagNode* FromNode = Snapshot.Find(FromFName);
	if (FromNode == nullptr || !FromNode->bExplicit)
	{
		if (FromNode != nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TagNotFound,
				FString::Printf(TEXT("Tag '%s' is not explicitly defined (implicit parent)"), *From));
		}
		const FGameplayTag Resolved = UGameplayTagsManager::Get().RequestGameplayTag(FromFName, false);
		if (Resolved.IsValid() && Resolved.GetTagName() != FromFName)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TagNotFound,
				FString::Printf(TEXT("Tag '%s' is a redirect to '%s'; rename the target tag instead"), *From, *Resolved.ToString()));
		}
		return FCortexCommandRouter::Error(
			CortexErrorCodes::TagNotFound,
			FString::Printf(TEXT("GameplayTag not found: %s"), *From));
	}

	int32 SourceIndex = INDEX_NONE;
	FCortexCommandResult SelectError;
	if (!SelectWritableSourceForExistingTag(From, ExplicitSource, Sources, Snapshot, SourceIndex, SelectError))
	{
		return SelectError;
	}
	const FSourceRecord& Rec = Sources[SourceIndex];
	const FDefiningSources Defs = CollectDefiningSources(FromFName, Sources, Snapshot);

	TArray<FName> OtherDefining;
	for (const FName& Name : Defs.ExactSources)
	{
		if (Name != Rec.SourceName)
		{
			OtherDefining.Add(Name);
		}
	}
	if (OtherDefining.Num() > 0)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("tag"), From);
		Details->SetArrayField(TEXT("sources"), StringNamesToJson(OtherDefining));
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Tag '%s' is also defined by other source(s): %s; resolve the conflict before renaming"),
				*From, *JoinSourceNames(OtherDefining)),
			Details);
	}
	if (Defs.NativeAttributed.Num() > 0)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("tag"), From);
		Details->SetArrayField(TEXT("native_sources"), StringNamesToJson(Defs.NativeAttributed));
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Cannot safely rename '%s': native source(s) %s may also define it and exact native ownership cannot be resolved"),
				*From, *JoinSourceNames(Defs.NativeAttributed)),
			Details);
	}

	// Explicit descendants of From.
	struct FDescendantDef
	{
		FString Tag;
		FTreeTagNode Node;
	};
	TArray<FDescendantDef> Descendants;
	const FString DotPrefix = From + TEXT(".");
	for (const TPair<FName, FTreeTagNode>& Pair : Snapshot.Nodes)
	{
		if (Pair.Value.bExplicit && Pair.Value.Tag.StartsWith(DotPrefix, ESearchCase::IgnoreCase))
		{
			FDescendantDef Desc;
			Desc.Tag = Pair.Value.Tag;
			Desc.Node = Pair.Value;
			Descendants.Add(Desc);
		}
	}
	Descendants.Sort([](const FDescendantDef& L, const FDescendantDef& R)
	{
		return L.Tag < R.Tag;
	});

	for (const FDescendantDef& Desc : Descendants)
	{
		const FDefiningSources DescDefs = CollectDefiningSources(FName(*Desc.Tag), Sources, Snapshot);
		if (!DescDefs.ExactSources.Contains(Rec.SourceName) || DescDefs.ExactSources.Num() != 1
			|| DescDefs.NativeAttributed.Num() > 0)
		{
			TArray<FName> DescOwners = DescDefs.ExactSources;
			DescOwners.Append(DescDefs.NativeAttributed);
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("tag"), From);
			Details->SetStringField(TEXT("descendant"), Desc.Tag);
			Details->SetArrayField(TEXT("sources"), StringNamesToJson(DescOwners));
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Descendant '%s' of '%s' is not exclusively defined by source '%s'"),
					*Desc.Tag, *From, *Rec.SourceName.ToString()),
				Details);
		}
	}
	if (Descendants.Num() > 0 && !bForce)
	{
		TArray<TSharedPtr<FJsonValue>> ChildArray;
		for (const FString& Child : FromNode->Children)
		{
			ChildArray.Add(MakeShared<FJsonValueString>(Child));
		}
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("tag"), From);
		Details->SetArrayField(TEXT("children"), ChildArray);
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Tag '%s' has %d explicit descendant tag(s); pass force=true to rename the subtree"),
				*From, Descendants.Num()),
			Details);
	}

	TArray<FTagRenameMapping> Mappings;
	{
		FTagRenameMapping RootMapping;
		RootMapping.Old = FromFName;
		RootMapping.New = ToFName;
		RootMapping.OldStr = From;
		RootMapping.NewStr = To;
		RootMapping.bRestricted = FromNode->bRestricted;
		RootMapping.bAllowNonRestrictedChildren = FromNode->bAllowNonRestrictedChildren;
		Mappings.Add(MoveTemp(RootMapping));
	}
	for (const FDescendantDef& Desc : Descendants)
	{
		const FString Suffix = Desc.Tag.RightChop(From.Len());
		const FString NewTagString = To + Suffix;
		FString NewTagError;
		if (!ValidateTagString(NewTagString, NewTagError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidTag, NewTagError);
		}
		FTagRenameMapping Mapping;
		Mapping.Old = FName(*Desc.Tag);
		Mapping.New = FName(*NewTagString);
		Mapping.OldStr = Desc.Tag;
		Mapping.NewStr = NewTagString;
		Mapping.bRestricted = Desc.Node.bRestricted;
		Mapping.bAllowNonRestrictedChildren = Desc.Node.bAllowNonRestrictedChildren;
		Mappings.Add(MoveTemp(Mapping));
	}

	TSet<FName> OldNames;
	TSet<FName> NewNames;
	TMap<FName, FName> OldToNew;
	for (const FTagRenameMapping& Mapping : Mappings)
	{
		if (OldNames.Contains(Mapping.New))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Rename mapping overlaps: '%s' is both an old and a new tag name"), *Mapping.NewStr));
		}
		if (NewNames.Contains(Mapping.New))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Rename mapping produces duplicate target '%s'"), *Mapping.NewStr));
		}
		OldNames.Add(Mapping.Old);
		NewNames.Add(Mapping.New);
		OldToNew.Add(Mapping.Old, Mapping.New);
	}
	for (const FTagRenameMapping& Mapping : Mappings)
	{
		if (OldNames.Contains(Mapping.New))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Rename mapping overlaps: '%s' is both an old and a new tag name"), *Mapping.NewStr));
		}
	}

	for (const FTagRenameMapping& Mapping : Mappings)
	{
		const FTreeTagNode* Existing = Snapshot.Find(Mapping.New);
		if (Existing != nullptr && Existing->bExplicit)
		{
			const FDefiningSources TargetDefs = CollectDefiningSources(Mapping.New, Sources, Snapshot);
			TArray<FName> OwnerNames = TargetDefs.ExactSources;
			OwnerNames.Append(TargetDefs.NativeAttributed);
			if (OwnerNames.Num() == 0)
			{
				OwnerNames = Existing->SourceNames;
			}
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("tag"), Mapping.NewStr);
			Details->SetArrayField(TEXT("sources"), StringNamesToJson(OwnerNames));
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TagExists,
				FString::Printf(TEXT("Target tag '%s' already exists in source(s): %s"),
					*Mapping.NewStr, *JoinSourceNames(OwnerNames)),
				Details);
		}
	}

	// Simulated final explicit set and restricted hierarchy.
	TSet<FName> FinalExplicit = GetExplicitTagSet(Snapshot);
	TMap<FName, FTreeTagNode> FinalDefs;
	for (const TPair<FName, FTreeTagNode>& Pair : Snapshot.Nodes)
	{
		if (Pair.Value.bExplicit)
		{
			FinalDefs.Add(Pair.Key, Pair.Value);
		}
	}
	for (const FTagRenameMapping& Mapping : Mappings)
	{
		FinalExplicit.Remove(Mapping.Old);
		FinalExplicit.Add(Mapping.New);
		const FTreeTagNode* OldNode = Snapshot.Find(Mapping.Old);
		if (OldNode != nullptr)
		{
			FTreeTagNode Moved = *OldNode;
			Moved.Tag = Mapping.NewStr;
			FinalDefs.Remove(Mapping.Old);
			FinalDefs.Add(Mapping.New, MoveTemp(Moved));
		}
	}
	for (const FTagRenameMapping& Mapping : Mappings)
	{
		FString HierarchyError;
		if (!ValidateRestrictedAgainstDefs(Mapping.NewStr, Mapping.bRestricted, FinalDefs, HierarchyError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, HierarchyError);
		}
	}
	// A renamed definition can become an explicit parent of surviving explicit tags; validate
	// every tag whose path now falls under a target name against the proposed hierarchy.
	for (const TPair<FName, FTreeTagNode>& Pair : FinalDefs)
	{
		const FString Candidate = Pair.Key.ToString();
		bool bUnderNewTarget = false;
		for (const FTagRenameMapping& Mapping : Mappings)
		{
			if (Pair.Key == Mapping.New || Candidate.StartsWith(Mapping.NewStr + TEXT(".")))
			{
				bUnderNewTarget = true;
				break;
			}
		}
		if (!bUnderNewTarget)
		{
			continue;
		}
		FString HierarchyError;
		if (!ValidateRestrictedAgainstDefs(Candidate, Pair.Value.bRestricted, FinalDefs, HierarchyError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, HierarchyError);
		}
	}

	TSet<FName> CurrentNodes;
	for (const TPair<FName, FTreeTagNode>& Pair : Snapshot.Nodes)
	{
		CurrentNodes.Add(Pair.Key);
	}
	const TSet<FName> FinalNodes = ExpandExplicitSetToFullNodes(FinalExplicit);
	const TArray<FName> DisappearingNames = SortedSetDifference(CurrentNodes, FinalNodes);

	const bool bRedirectCapable = Rec.SourceType == EGameplayTagSourceType::DefaultTagList
		|| (Rec.SourceType == EGameplayTagSourceType::TagList && Rec.TagList != nullptr);
	const TArray<FRedirectRecord> Redirects = CollectActiveRedirects(Sources);
	TMultiMap<FName, FName> AliasMap;
	BuildAliasMap(Redirects, AliasMap);

	auto EvaluateAliasPlan = [&](const FRedirectRecord& Record, bool& bOutRemove, bool& bOutChanged, FName& OutNewTarget)
	{
		const FName Old = Record.Redirect.OldTagName;
		const FName New = Record.Redirect.NewTagName;
		bOutRemove = false;
		bOutChanged = false;
		OutNewTarget = New;
		if (NewNames.Contains(Old))
		{
			bOutRemove = true;
			bOutChanged = true;
		}
		else if (OldToNew.Contains(Old))
		{
			if (bRedirectCapable)
			{
				bOutRemove = true;
				bOutChanged = true;
			}
			else
			{
				OutNewTarget = OldToNew[Old];
				bOutChanged = OutNewTarget != New;
			}
		}
		else if (OldToNew.Contains(New))
		{
			OutNewTarget = OldToNew[New];
			bOutChanged = OutNewTarget != New;
		}
	};

	TSet<FName> ScanTargets;
	for (const FName& Name : DisappearingNames)
	{
		ScanTargets.Add(Name);
	}
	// Redirects whose target/removal changes alter resolution for assets saved with the alias name.
	for (const FRedirectRecord& Record : Redirects)
	{
		bool bRemove = false;
		bool bChanged = false;
		FName NewTarget;
		EvaluateAliasPlan(Record, bRemove, bChanged, NewTarget);
		if (bChanged)
		{
			ScanTargets.Add(Record.Redirect.OldTagName);
		}
	}
	AddTransitiveAliasNames(AliasMap, ScanTargets);
	TArray<FName> ScanNames = ScanTargets.Array();
	ScanNames.Sort([](const FName& L, const FName& R) { return L.ToString() < R.ToString(); });
	TArray<FReferenceEntry> ReferenceEntries;
	int32 ReferenceTotal = 0;
	bool bReferencesTruncated = false;
	CollectAssetReferences(ScanNames, ReferenceEntries, ReferenceTotal, bReferencesTruncated);
	const bool bGathering = IsRegistryGathering();
	const bool bReferencesComplete = !bGathering;

	if (!bRedirectCapable && !bForce)
	{
		if (ReferenceTotal > 0)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("tag"), From);
			Details->SetArrayField(TEXT("disappearing_tags"), StringNamesToJson(DisappearingNames));
			Details->SetArrayField(TEXT("referencers"), ReferencesToJson(ReferenceEntries));
			Details->SetNumberField(TEXT("reference_count"), ReferenceTotal);
			Details->SetBoolField(TEXT("referencers_truncated"), bReferencesTruncated);
			return FCortexCommandRouter::Error(
				CortexErrorCodes::HasReferences,
				FString::Printf(TEXT("Tag '%s' is referenced by %d asset(s); source '%s' cannot leave a redirect, pass force=true or fix references first"),
					*From, ReferenceTotal, *Rec.SourceName.ToString()),
				Details);
		}
		if (bGathering)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::EditorNotReady,
				TEXT("Asset registry is still gathering assets; retry the rename after it completes"));
		}
	}

	// Alias plan.
	TArray<FAliasPlanEntry> FinalAliases;
	TArray<FAliasPlanEntry> AliasesToVerify;
	TArray<FGameplayTagRedirect> RemovedAliases;
	TArray<FAliasPlanEntry> AddedAliases;
	TSet<int32> TouchedOwners;
	for (const FRedirectRecord& Record : Redirects)
	{
		const FName Old = Record.Redirect.OldTagName;
		bool bRemove = false;
		bool bChanged = false;
		FName NewTarget;
		EvaluateAliasPlan(Record, bRemove, bChanged, NewTarget);
		if (bChanged)
		{
			const FSourceRecord& Owner = Sources[Record.SourceIndex];
			if (!Owner.bWritable)
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("source"), Owner.SourceName.ToString());
				return FCortexCommandRouter::Error(
					CortexErrorCodes::TagSourceReadOnly,
					FString::Printf(TEXT("Redirect in source '%s' must be updated but the source is read-only: %s"),
						*Owner.SourceName.ToString(), *Owner.Reason),
					Details);
			}
			TouchedOwners.Add(Record.SourceIndex);
			RemovedAliases.AddUnique(Record.Redirect);
		}
		if (!bRemove)
		{
			FAliasPlanEntry Entry;
			Entry.OwnerIndex = Record.SourceIndex;
			Entry.Redirect.OldTagName = Old;
			Entry.Redirect.NewTagName = NewTarget;
			if (bChanged)
			{
				AliasesToVerify.Add(Entry);
			}
			FinalAliases.Add(MoveTemp(Entry));
		}
	}
	if (bRedirectCapable)
	{
		if (Rec.TagList == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Redirect owner list is unavailable"));
		}
		TouchedOwners.Add(SourceIndex);
		for (const FTagRenameMapping& Mapping : Mappings)
		{
			FAliasPlanEntry Entry;
			Entry.OwnerIndex = SourceIndex;
			Entry.Redirect.OldTagName = Mapping.Old;
			Entry.Redirect.NewTagName = Mapping.New;
			FinalAliases.Add(Entry);
			AddedAliases.Add(Entry);
			AliasesToVerify.Add(Entry);
		}
	}
	{
		TMap<FName, FName> AliasTargets;
		for (const FAliasPlanEntry& Entry : FinalAliases)
		{
			if (const FName* ExistingTarget = AliasTargets.Find(Entry.Redirect.OldTagName))
			{
				if (*ExistingTarget != Entry.Redirect.NewTagName)
				{
					return FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidOperation,
						FString::Printf(TEXT("Conflicting redirects for '%s' ('%s' vs '%s')"),
							*Entry.Redirect.OldTagName.ToString(), *ExistingTarget->ToString(), *Entry.Redirect.NewTagName.ToString()));
				}
			}
			else
			{
				AliasTargets.Add(Entry.Redirect.OldTagName, Entry.Redirect.NewTagName);
			}
		}
	}

	if (Rec.Kind == ETagSourceKind::DataTable && TouchedOwners.Num() > 0)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("Renaming this DataTable tag would also rewrite redirects in ini source(s), which cannot be undone with the DataTable edit; update or remove those redirects first"));
	}

	auto BuildRenameResponse = [&](const bool bApplied) -> TSharedPtr<FJsonObject>
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("from"), From);
		Data->SetStringField(TEXT("to"), To);
		Data->SetStringField(TEXT("source"), Rec.SourceName.ToString());
		Data->SetStringField(TEXT("kind"), KindToString(Rec.Kind));
		Data->SetStringField(TEXT("path"), Rec.Path);
		Data->SetBoolField(TEXT("dry_run"), !bApplied);
		Data->SetBoolField(TEXT("renamed"), bApplied);
		Data->SetBoolField(TEXT("would_rename"), !bApplied);
		TArray<TSharedPtr<FJsonValue>> RenamedTags;
		const int32 Mapped = FMath::Min(Mappings.Num(), MaxEmbeddedTags);
		for (int32 Index = 0; Index < Mapped; ++Index)
		{
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("from"), Mappings[Index].OldStr);
			Entry->SetStringField(TEXT("to"), Mappings[Index].NewStr);
			RenamedTags.Add(MakeShared<FJsonValueObject>(Entry));
		}
		Data->SetArrayField(TEXT("renamed_tags"), RenamedTags);
		Data->SetNumberField(TEXT("renamed_count"), Mappings.Num());
		Data->SetBoolField(TEXT("renamed_tags_truncated"), Mappings.Num() > Mapped);
		AddReferenceReportFields(Data, ReferenceEntries, ReferenceTotal, bReferencesTruncated, bReferencesComplete);
		Data->SetBoolField(TEXT("redirect_added"), bRedirectCapable);
		Data->SetArrayField(TEXT("redirects"), RedirectsToJson(AddedAliases));
		Data->SetArrayField(TEXT("redirects_removed"), RedirectListToJson(RemovedAliases));
		Data->SetArrayField(TEXT("disappearing_tags"), StringNamesToJson(DisappearingNames));
		return Data;
	};

	if (bDryRun)
	{
		return FCortexCommandRouter::Success(BuildRenameResponse(false));
	}

	// Pre-verify all mapping rows exist in the selected source / table before mutating anything.
	if (Rec.Kind == ETagSourceKind::DataTable)
	{
		if (Rec.DataTable == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::TagSourceNotFound, TEXT("DataTable source is unavailable"));
		}
		for (const FTagRenameMapping& Mapping : Mappings)
		{
			if (FindTableRowNamesByTag(Rec.DataTable, Mapping.Old).Num() == 0)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::TagNotFound,
					FString::Printf(TEXT("Tag '%s' has no matching row in source '%s'"), *Mapping.OldStr, *Rec.SourceName.ToString()));
			}
		}
	}
	else
	{
		for (const FTagRenameMapping& Mapping : Mappings)
		{
			bool bFoundRow = false;
			if (Rec.bRestricted && Rec.RestrictedList != nullptr)
			{
				for (const FRestrictedGameplayTagTableRow& Row : Rec.RestrictedList->RestrictedGameplayTagList)
				{
					if (Row.Tag == Mapping.Old)
					{
						bFoundRow = true;
						break;
					}
				}
			}
			else if (Rec.TagList != nullptr)
			{
				for (const FGameplayTagTableRow& Row : Rec.TagList->GameplayTagList)
				{
					if (Row.Tag == Mapping.Old)
					{
						bFoundRow = true;
						break;
					}
				}
			}
			if (!bFoundRow)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::TagNotFound,
					FString::Printf(TEXT("Tag '%s' has no matching row in source '%s'"), *Mapping.OldStr, *Rec.SourceName.ToString()));
			}
		}
	}

	const bool bTableTarget = Rec.Kind == ETagSourceKind::DataTable;
	FTableState TableState;
	if (bTableTarget)
	{
		CaptureTableState(TableState, Rec.DataTable, Rec.PackageFilename);
		TouchedOwners.Remove(SourceIndex);
	}

	// Capture all ini states before mutating any array.
	TArray<FIniListState> States;
	TSet<int32> IniTouchedOwners = TouchedOwners;
	if (!bTableTarget)
	{
		IniTouchedOwners.Add(SourceIndex);
	}
	for (const int32 OwnerIndex : IniTouchedOwners)
	{
		FSourceRecord& Owner = Sources[OwnerIndex];
		FindOrAddIniState(States, Owner.TagList, Owner.RestrictedList, Owner.Path);
	}
	FString SnapshotError;
	if (!EnsureIniStatesReadable(States, SnapshotError))
	{
		FreeTableState(TableState);
		return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SnapshotError);
	}

	// Mutate target rows.
	TUniquePtr<FScopedTransaction> TableTransaction;
	if (bTableTarget)
	{
		TableTransaction = MakeUnique<FScopedTransaction>(
			FText::FromString(FString::Printf(TEXT("Cortex: Rename GameplayTag '%s' to '%s'"), *From, *To)));
		Rec.DataTable->SetFlags(RF_Transactional);
		Rec.DataTable->Modify();
		for (const FTagRenameMapping& Mapping : Mappings)
		{
			const TArray<FName> RowNames = FindTableRowNamesByTag(Rec.DataTable, Mapping.Old);
			for (const FName& RowName : RowNames)
			{
				uint8* RowMemory = Rec.DataTable->FindRowUnchecked(RowName);
				if (RowMemory != nullptr)
				{
					reinterpret_cast<FGameplayTagTableRow*>(RowMemory)->Tag = Mapping.New;
				}
			}
		}
		FCortexEditorUtils::NotifyAssetModified(Rec.DataTable);
	}
	else
	{
		if (Rec.bRestricted && Rec.RestrictedList != nullptr)
		{
			for (FRestrictedGameplayTagTableRow& Row : Rec.RestrictedList->RestrictedGameplayTagList)
			{
				if (const FName* NewName = OldToNew.Find(Row.Tag))
				{
					Row.Tag = *NewName;
				}
			}
		}
		else if (Rec.TagList != nullptr)
		{
			for (FGameplayTagTableRow& Row : Rec.TagList->GameplayTagList)
			{
				if (const FName* NewName = OldToNew.Find(Row.Tag))
				{
					Row.Tag = *NewName;
				}
			}
		}
	}
	// Mutate redirect arrays.
	for (const int32 OwnerIndex : TouchedOwners)
	{
		FSourceRecord& Owner = Sources[OwnerIndex];
		if (Owner.TagList != nullptr)
		{
			Owner.TagList->GameplayTagRedirects.Reset();
			for (const FAliasPlanEntry& Entry : FinalAliases)
			{
				if (Entry.OwnerIndex == OwnerIndex)
				{
					Owner.TagList->GameplayTagRedirects.Add(Entry.Redirect);
				}
			}
		}
	}

	auto VerifyRename = [&]() -> bool
	{
		const FTreeSnapshot After = BuildTreeSnapshot();
		for (const FTagRenameMapping& Mapping : Mappings)
		{
			const FTreeTagNode* NewNode = After.Find(Mapping.New);
			if (NewNode == nullptr || !NewNode->bExplicit)
			{
				return false;
			}
			const FGameplayTag ResolvedNew = UGameplayTagsManager::Get().RequestGameplayTag(Mapping.New, false);
			if (!ResolvedNew.IsValid() || ResolvedNew.GetTagName() != Mapping.New)
			{
				return false;
			}
			const FTreeTagNode* OldNode = After.Find(Mapping.Old);
			if (OldNode != nullptr && OldNode->bExplicit)
			{
				return false;
			}
			if (bRedirectCapable)
			{
				const FGameplayTag ResolvedOld = UGameplayTagsManager::Get().RequestGameplayTag(Mapping.Old, false);
				if (!ResolvedOld.IsValid() || ResolvedOld.GetTagName() != Mapping.New)
				{
					return false;
				}
			}
			FString HierarchyError;
			if (!ValidateRestrictedAgainstSnapshot(Mapping.NewStr, Mapping.bRestricted, After, HierarchyError))
			{
				return false;
			}
		}
		for (const FAliasPlanEntry& Entry : AliasesToVerify)
		{
			const FGameplayTag Resolved = UGameplayTagsManager::Get().RequestGameplayTag(Entry.Redirect.OldTagName, false);
			if (!Resolved.IsValid() || Resolved.GetTagName() != Entry.Redirect.NewTagName)
			{
				return false;
			}
		}
		return true;
	};

	auto RollbackRename = [&]() -> bool
	{
		bool bAllOk = true;
		if (bTableTarget)
		{
			RestoreTableRows(TableState);
			FString ResaveError;
			if (!SaveTableState(TableState, ResaveError))
			{
				bAllOk = false;
			}
			if (TableTransaction.IsValid())
			{
				TableTransaction->Cancel();
				TableTransaction.Reset();
			}
		}
		FString RestoreError;
		for (FIniListState& State : States)
		{
			FString SingleError;
			if (!RestoreIniState(State, SingleError))
			{
				bAllOk = false;
				RestoreError = SingleError;
			}
		}
		UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
		return bAllOk;
	};

	FString WriteError;
	if (States.Num() > 0 && !WriteAllIniStates(States, WriteError))
	{
		const bool bRestored = RollbackRename();
		FreeTableState(TableState);
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		if (!bRestored)
		{
			Details->SetBoolField(TEXT("rollback_incomplete"), true);
		}
		return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, WriteError, bRestored ? nullptr : Details);
	}
	if (bTableTarget)
	{
		FString SaveError;
		if (!SaveTableState(TableState, SaveError))
		{
			const bool bRestored = RollbackRename();
			FreeTableState(TableState);
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			if (!bRestored)
			{
				Details->SetBoolField(TEXT("rollback_incomplete"), true);
			}
			return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError, bRestored ? nullptr : Details);
		}
	}
	UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
	if (!VerifyRename())
	{
		const bool bRolledBack = RollbackRename();
		FreeTableState(TableState);
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		if (!bRolledBack)
		{
			Details->SetBoolField(TEXT("rollback_incomplete"), true);
		}
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Rename '%s' -> '%s' could not be verified after refresh"), *From, *To),
			bRolledBack ? nullptr : Details);
	}
	if (TableTransaction.IsValid())
	{
		RecordTagTableUndoRefresh(Rec.DataTable);
		TableTransaction.Reset();
	}
	FreeTableState(TableState);
	return FCortexCommandRouter::Success(BuildRenameResponse(true));
}

// ===========================================================================================
// remove_gameplay_tag
// ===========================================================================================

FCortexCommandResult FCortexDataGameplayTagOps::RemoveGameplayTag(const TSharedPtr<FJsonObject>& Params)
{
	FString Tag;
	FString ExplicitSource;
	bool bDryRun = false;
	bool bForce = false;
	FCortexCommandResult ParamError;
	if (!ReadStringParam(Params, TEXT("tag"), true, true, Tag, ParamError)
		|| !ReadStringParam(Params, TEXT("source"), false, false, ExplicitSource, ParamError)
		|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, ParamError)
		|| !ReadBoolParam(Params, TEXT("force"), false, bForce, ParamError))
	{
		return ParamError;
	}
	FString ValidationError;
	if (!ValidateTagString(Tag, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidTag, ValidationError);
	}

	const FTreeSnapshot Snapshot = BuildTreeSnapshot();
	TArray<FSourceRecord> Sources = EnumerateTagSources(Snapshot);
	const FName TagFName(*Tag);
	const FTreeTagNode* Node = Snapshot.Find(TagFName);
	if (Node == nullptr || !Node->bExplicit)
	{
		if (Node != nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TagNotFound,
				FString::Printf(TEXT("Tag '%s' is not explicitly defined (implicit parent of child tags)"), *Tag));
		}
		const FGameplayTag Resolved = UGameplayTagsManager::Get().RequestGameplayTag(TagFName, false);
		if (Resolved.IsValid() && Resolved.GetTagName() != TagFName)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("tag"), Tag);
			Details->SetStringField(TEXT("redirect_target"), Resolved.ToString());
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TagNotFound,
				FString::Printf(TEXT("Tag '%s' is a redirect to '%s'; remove the target tag instead"), *Tag, *Resolved.ToString()),
				Details);
		}
		return FCortexCommandRouter::Error(
			CortexErrorCodes::TagNotFound,
			FString::Printf(TEXT("GameplayTag not found: %s"), *Tag));
	}

	int32 SourceIndex = INDEX_NONE;
	FCortexCommandResult SelectError;
	if (!SelectWritableSourceForExistingTag(Tag, ExplicitSource, Sources, Snapshot, SourceIndex, SelectError))
	{
		return SelectError;
	}
	const FSourceRecord& Rec = Sources[SourceIndex];
	const FDefiningSources Defs = CollectDefiningSources(TagFName, Sources, Snapshot);

	TArray<FName> OtherExact;
	for (const FName& Name : Defs.ExactSources)
	{
		if (Name != Rec.SourceName)
		{
			OtherExact.Add(Name);
		}
	}
	const TArray<FName>& NativeAttributed = Defs.NativeAttributed;
	const bool bNativeUncertain = NativeAttributed.Num() > 0;
	const bool bTagDisappears = OtherExact.Num() == 0 && NativeAttributed.Num() == 0;

	TSet<FName> FinalExplicit = GetExplicitTagSet(Snapshot);
	if (bTagDisappears)
	{
		FinalExplicit.Remove(TagFName);
	}
	TSet<FName> CurrentNodes;
	for (const TPair<FName, FTreeTagNode>& Pair : Snapshot.Nodes)
	{
		CurrentNodes.Add(Pair.Key);
	}
	const TSet<FName> FinalNodes = ExpandExplicitSetToFullNodes(FinalExplicit);
	const TArray<FName> DisappearingNames = SortedSetDifference(CurrentNodes, FinalNodes);

	const TArray<FRedirectRecord> Redirects = CollectActiveRedirects(Sources);
	TMultiMap<FName, FName> AliasMap;
	BuildAliasMap(Redirects, AliasMap);

	TSet<FName> GateTargets;
	for (const FName& Name : DisappearingNames)
	{
		GateTargets.Add(Name);
	}
	AddTransitiveAliasNames(AliasMap, GateTargets);
	TArray<FName> GateNames = GateTargets.Array();
	GateNames.Sort([](const FName& L, const FName& R) { return L.ToString() < R.ToString(); });
	TArray<FReferenceEntry> GateEntries;
	int32 GateTotal = 0;
	bool bGateTruncated = false;
	CollectAssetReferences(GateNames, GateEntries, GateTotal, bGateTruncated);

	TSet<FName> ReportTargets = GateTargets;
	ReportTargets.Add(TagFName);
	TArray<FName> ReportNames = ReportTargets.Array();
	ReportNames.Sort([](const FName& L, const FName& R) { return L.ToString() < R.ToString(); });
	TArray<FReferenceEntry> ReportEntries;
	int32 ReportTotal = 0;
	bool bReportTruncated = false;
	CollectAssetReferences(ReportNames, ReportEntries, ReportTotal, bReportTruncated);

	const bool bGathering = IsRegistryGathering();
	const bool bReferencesComplete = !bGathering;

	if (bTagDisappears && !bForce)
	{
		if (GateTotal > 0)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("tag"), Tag);
			Details->SetArrayField(TEXT("disappearing_tags"), StringNamesToJson(DisappearingNames));
			Details->SetArrayField(TEXT("referencers"), ReferencesToJson(ReportEntries));
			Details->SetNumberField(TEXT("reference_count"), ReportTotal);
			Details->SetBoolField(TEXT("referencers_truncated"), bReportTruncated);
			return FCortexCommandRouter::Error(
				CortexErrorCodes::HasReferences,
				FString::Printf(TEXT("GameplayTag '%s' is referenced by %d asset(s); pass force=true to remove anyway"), *Tag, GateTotal),
				Details);
		}
		if (bGathering)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::EditorNotReady,
				TEXT("Asset registry is still gathering assets; retry the removal after it completes"));
		}
	}

	// Redirect cleanup only for disappearing names.
	TArray<FAliasPlanEntry> FinalAliases;
	TArray<FGameplayTagRedirect> RedirectsRemoved;
	TSet<int32> TouchedOwners;
	if (bTagDisappears)
	{
		TSet<FName> AliasTargets;
		for (const FName& Name : DisappearingNames)
		{
			AliasTargets.Add(Name);
		}
		AddTransitiveAliasNames(AliasMap, AliasTargets);
		for (const FRedirectRecord& Record : Redirects)
		{
			const bool bTouchesRemoved = AliasTargets.Contains(Record.Redirect.OldTagName)
				|| AliasTargets.Contains(Record.Redirect.NewTagName);
			if (!bTouchesRemoved)
			{
				FAliasPlanEntry Entry;
				Entry.OwnerIndex = Record.SourceIndex;
				Entry.Redirect = Record.Redirect;
				FinalAliases.Add(Entry);
				continue;
			}
			const FSourceRecord& Owner = Sources[Record.SourceIndex];
			if (!Owner.bWritable)
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("source"), Owner.SourceName.ToString());
				return FCortexCommandRouter::Error(
					CortexErrorCodes::TagSourceReadOnly,
					FString::Printf(TEXT("Redirect in source '%s' must be removed but the source is read-only: %s"),
						*Owner.SourceName.ToString(), *Owner.Reason),
					Details);
			}
			TouchedOwners.Add(Record.SourceIndex);
			RedirectsRemoved.Add(Record.Redirect);
		}
	}

	if (Rec.Kind == ETagSourceKind::DataTable && RedirectsRemoved.Num() > 0)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("Removing this DataTable tag would also edit redirects in ini source(s), which cannot be undone with the DataTable edit; remove those redirects first"));
	}

	TArray<TSharedPtr<FJsonValue>> ChildArrayJson;
	for (int32 Index = 0; Index < FMath::Min(Node->Children.Num(), MaxEmbeddedChildren); ++Index)
	{
		ChildArrayJson.Add(MakeShared<FJsonValueString>(Node->Children[Index]));
	}
	const bool bImplicitAfterRemoval = Node->Children.Num() > 0;

	// Removing an explicit restricted parent can expose descendants to a stricter surviving
	// ancestor (or remove the last restricted ancestor). Validate surviving definitions first.
	if (bTagDisappears)
	{
		TMap<FName, FTreeTagNode> FinalDefs;
		for (const TPair<FName, FTreeTagNode>& Pair : Snapshot.Nodes)
		{
			if (Pair.Value.bExplicit && Pair.Key != TagFName)
			{
				FinalDefs.Add(Pair.Key, Pair.Value);
			}
		}
		const FString TagPrefix = Tag + TEXT(".");
		for (const TPair<FName, FTreeTagNode>& Pair : Snapshot.Nodes)
		{
			if (Pair.Key == TagFName || !Pair.Value.bExplicit || !Pair.Key.ToString().StartsWith(TagPrefix))
			{
				continue;
			}
			FString HierarchyError;
			if (!ValidateRestrictedAgainstDefs(Pair.Key.ToString(), Pair.Value.bRestricted, FinalDefs, HierarchyError))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, HierarchyError);
			}
		}
	}

	auto BuildRemoveResponse = [&](const bool bApplied, const TArray<FName>& StillDefined) -> TSharedPtr<FJsonObject>
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("tag"), Tag);
		Data->SetStringField(TEXT("source"), Rec.SourceName.ToString());
		Data->SetStringField(TEXT("kind"), KindToString(Rec.Kind));
		Data->SetStringField(TEXT("path"), Rec.Path);
		Data->SetBoolField(TEXT("dry_run"), !bApplied);
		Data->SetBoolField(TEXT("removed"), bApplied);
		Data->SetBoolField(TEXT("would_remove"), !bApplied);
		AddReferencerReportFields(Data, ReportEntries, ReportTotal, bReportTruncated, bReferencesComplete);
		Data->SetArrayField(TEXT("disappearing_tags"), StringNamesToJson(DisappearingNames));
		Data->SetArrayField(TEXT("still_defined_by"), StringNamesToJson(StillDefined));
		Data->SetBoolField(TEXT("native_ownership_uncertain"), bNativeUncertain);
		Data->SetArrayField(TEXT("child_tags"), ChildArrayJson);
		Data->SetNumberField(TEXT("child_count"), Node->Children.Num());
		Data->SetBoolField(TEXT("child_tags_truncated"), Node->Children.Num() > FMath::Min(Node->Children.Num(), MaxEmbeddedChildren));
		Data->SetBoolField(TEXT("implicit_after_removal"), bImplicitAfterRemoval);
		Data->SetArrayField(TEXT("redirects_removed"), RedirectListToJson(RedirectsRemoved));
		return Data;
	};

	if (bDryRun)
	{
		TArray<FName> DryStillDefined = OtherExact;
		DryStillDefined.Append(NativeAttributed);
		return FCortexCommandRouter::Success(BuildRemoveResponse(false, DryStillDefined));
	}

	const bool bTableTarget = Rec.Kind == ETagSourceKind::DataTable;
	FTableState TableState;
	if (bTableTarget)
	{
		if (Rec.DataTable == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::TagSourceNotFound, TEXT("DataTable source is unavailable"));
		}
		if (FindTableRowNamesByTag(Rec.DataTable, TagFName).Num() == 0)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TagNotFound,
				FString::Printf(TEXT("Tag '%s' has no matching row in source '%s'"), *Tag, *Rec.SourceName.ToString()));
		}
		CaptureTableState(TableState, Rec.DataTable, Rec.PackageFilename);
		TouchedOwners.Remove(SourceIndex);
	}
	else
	{
		bool bFoundRow = false;
		if (Rec.bRestricted && Rec.RestrictedList != nullptr)
		{
			for (const FRestrictedGameplayTagTableRow& Row : Rec.RestrictedList->RestrictedGameplayTagList)
			{
				if (Row.Tag == TagFName)
				{
					bFoundRow = true;
					break;
				}
			}
		}
		else if (Rec.TagList != nullptr)
		{
			for (const FGameplayTagTableRow& Row : Rec.TagList->GameplayTagList)
			{
				if (Row.Tag == TagFName)
				{
					bFoundRow = true;
					break;
				}
			}
		}
		if (!bFoundRow)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TagNotFound,
				FString::Printf(TEXT("Tag '%s' has no matching row in source '%s'"), *Tag, *Rec.SourceName.ToString()));
		}
	}

	TArray<FIniListState> States;
	TSet<int32> IniTouchedOwners = TouchedOwners;
	if (!bTableTarget)
	{
		IniTouchedOwners.Add(SourceIndex);
	}
	for (const int32 OwnerIndex : IniTouchedOwners)
	{
		FSourceRecord& Owner = Sources[OwnerIndex];
		FindOrAddIniState(States, Owner.TagList, Owner.RestrictedList, Owner.Path);
	}
	FString SnapshotError;
	if (!EnsureIniStatesReadable(States, SnapshotError))
	{
		FreeTableState(TableState);
		return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SnapshotError);
	}

	// Mutate target rows.
	TUniquePtr<FScopedTransaction> TableTransaction;
	if (bTableTarget)
	{
		TableTransaction = MakeUnique<FScopedTransaction>(
			FText::FromString(FString::Printf(TEXT("Cortex: Remove GameplayTag '%s'"), *Tag)));
		Rec.DataTable->SetFlags(RF_Transactional);
		Rec.DataTable->Modify();
		const TArray<FName> RowNames = FindTableRowNamesByTag(Rec.DataTable, TagFName);
		for (const FName& RowName : RowNames)
		{
			Rec.DataTable->RemoveRow(RowName);
		}
		FCortexEditorUtils::NotifyAssetModified(Rec.DataTable);
	}
	else
	{
		if (Rec.bRestricted && Rec.RestrictedList != nullptr)
		{
			Rec.RestrictedList->RestrictedGameplayTagList.RemoveAll([&TagFName](const FRestrictedGameplayTagTableRow& Row)
			{
				return Row.Tag == TagFName;
			});
		}
		else if (Rec.TagList != nullptr)
		{
			Rec.TagList->GameplayTagList.RemoveAll([&TagFName](const FGameplayTagTableRow& Row)
			{
				return Row.Tag == TagFName;
			});
		}
	}
	for (const int32 OwnerIndex : TouchedOwners)
	{
		FSourceRecord& Owner = Sources[OwnerIndex];
		if (Owner.TagList != nullptr)
		{
			Owner.TagList->GameplayTagRedirects.Reset();
			for (const FAliasPlanEntry& Entry : FinalAliases)
			{
				if (Entry.OwnerIndex == OwnerIndex)
				{
					Owner.TagList->GameplayTagRedirects.Add(Entry.Redirect);
				}
			}
		}
	}

	auto VerifyRemove = [&]() -> bool
	{
		const FTreeSnapshot After = BuildTreeSnapshot();
		for (const FName& Name : DisappearingNames)
		{
			if (After.Nodes.Contains(Name))
			{
				return false;
			}
		}
		// Selected source must no longer list the tag row.
		TArray<FSourceRecord> AfterSources = EnumerateTagSources(After);
		const int32 AfterIndex = FindSourceIndexByName(AfterSources, Rec.SourceName.ToString());
		if (AfterIndex != INDEX_NONE)
		{
			TSet<FName> SourceTags;
			CollectSourceExactTags(AfterSources[AfterIndex], SourceTags);
			if (SourceTags.Contains(TagFName))
			{
				return false;
			}
		}
		// Removed aliases must be gone from active redirects.
		const TArray<FRedirectRecord> AfterRedirects = CollectActiveRedirects(AfterSources);
		TMultiMap<FName, FName> AfterAliasMap;
		BuildAliasMap(AfterRedirects, AfterAliasMap);
		for (const FGameplayTagRedirect& Removed : RedirectsRemoved)
		{
			TArray<FName> Targets;
			AfterAliasMap.MultiFind(Removed.OldTagName, Targets);
			for (const FName& Target : Targets)
			{
				if (Target == Removed.NewTagName)
				{
					return false;
				}
			}
		}
		if (bTagDisappears && !bNativeUncertain)
		{
			const FTreeTagNode* AfterNode = After.Find(TagFName);
			if (AfterNode != nullptr && AfterNode->bExplicit)
			{
				return false;
			}
		}
		return true;
	};

	auto RollbackRemove = [&]() -> bool
	{
		bool bAllOk = true;
		if (bTableTarget)
		{
			RestoreTableRows(TableState);
			FString ResaveError;
			if (!SaveTableState(TableState, ResaveError))
			{
				bAllOk = false;
			}
			if (TableTransaction.IsValid())
			{
				TableTransaction->Cancel();
				TableTransaction.Reset();
			}
		}
		for (FIniListState& State : States)
		{
			FString SingleError;
			if (!RestoreIniState(State, SingleError))
			{
				bAllOk = false;
			}
		}
		UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
		return bAllOk;
	};

	FString WriteError;
	if (States.Num() > 0 && !WriteAllIniStates(States, WriteError))
	{
		const bool bRestored = RollbackRemove();
		FreeTableState(TableState);
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		if (!bRestored)
		{
			Details->SetBoolField(TEXT("rollback_incomplete"), true);
		}
		return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, WriteError, bRestored ? nullptr : Details);
	}
	if (bTableTarget)
	{
		FString SaveError;
		if (!SaveTableState(TableState, SaveError))
		{
			const bool bRestored = RollbackRemove();
			FreeTableState(TableState);
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			if (!bRestored)
			{
				Details->SetBoolField(TEXT("rollback_incomplete"), true);
			}
			return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError, bRestored ? nullptr : Details);
		}
	}
	UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
	if (!VerifyRemove())
	{
		const bool bRolledBack = RollbackRemove();
		FreeTableState(TableState);
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		if (!bRolledBack)
		{
			Details->SetBoolField(TEXT("rollback_incomplete"), true);
		}
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Removal of '%s' could not be verified after refresh"), *Tag),
			bRolledBack ? nullptr : Details);
	}
	if (TableTransaction.IsValid())
	{
		RecordTagTableUndoRefresh(Rec.DataTable);
		TableTransaction.Reset();
	}
	FreeTableState(TableState);

	// Post-refresh remaining definitions for reporting.
	const FTreeSnapshot After = BuildTreeSnapshot();
	TArray<FSourceRecord> AfterSources = EnumerateTagSources(After);
	const FDefiningSources DefsAfter = CollectDefiningSources(TagFName, AfterSources, After);
	TArray<FName> StillDefined = DefsAfter.ExactSources;
	StillDefined.Append(DefsAfter.NativeAttributed);
	return FCortexCommandRouter::Success(BuildRemoveResponse(true, StillDefined));
}

void FCortexDataGameplayTagOps::MarkTagTableUndoRedoRefreshPending()
{
	GPendingTagRefreshAfterUndoRedo = true;
}

void FCortexDataGameplayTagOps::HandleEditorPostUndoRedo()
{
	if (GPendingTagRefreshAfterUndoRedo)
	{
		GPendingTagRefreshAfterUndoRedo = false;
		UGameplayTagsManager::Get().EditorRefreshGameplayTagTree();
	}
}
