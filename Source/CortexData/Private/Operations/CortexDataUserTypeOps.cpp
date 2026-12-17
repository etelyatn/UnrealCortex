#include "Operations/CortexDataUserTypeOps.h"

#include "AssetRegistry/ARFilter.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexDataModule.h"
#include "CortexEditorUtils.h"
#include "CortexEngineCompat.h"
#include "CortexSafeFileContract.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/DataAsset.h"
#include "Engine/DataTable.h"
#include "Engine/UserDefinedEnum.h"
#include "HAL/FileManager.h"
#include "K2Node_SwitchEnum.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/EnumEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/StructureEditorUtils.h"
#include "Logging/TokenizedMessage.h"
#include "Misc/Change.h"
#include "Misc/ITransaction.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Operations/CortexDataStructResolver.h"
#include "Operations/CortexDataTypeReplacementOps.h"
#include "ScopedTransaction.h"
#include "StructUtils/UserDefinedStruct.h"
#include "UObject/EnumProperty.h"
#include "UObject/Package.h"
#include "UObject/PropertyIterator.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"
#include "UserDefinedStructure/UserDefinedStructEditorData.h"

namespace CortexDataUserTypePrivate
{
	constexpr int32 MaxUserEnumValues = 254;
	constexpr int32 MaxDependentsDiagnostics = 10;
	constexpr int32 MaxStructFieldNameLength = NAME_SIZE - 1 - 44; // "_<uint32>_<32 hex guid>"
	constexpr int32 MaxInlineReferencers = 100;
	constexpr int32 MaxInlineResponseChars = 30000;
#if WITH_DEV_AUTOMATION_TESTS
	bool GFailUpdateStructAfterMutationForTest = false;
#endif

	bool TryReadJsonString(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, FString& OutValue);

	// -----------------------------------------------------------------------
	// Result / JSON helpers
	// -----------------------------------------------------------------------

	FCortexCommandResult MakeInvalidField(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
	}

	FCortexCommandResult MakeInvalidOperation(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, Message);
	}

	FCortexCommandResult MakeAssetNotFound(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::AssetNotFound, Message);
	}

	FCortexCommandResult MakeCompileFailed(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::CompileFailed, Message);
	}

	FCortexCommandResult MakeSaveFailed(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, Message);
	}

	bool ParseOptionalOutPathParam(
		const TSharedPtr<FJsonObject>& Params,
		FString& OutOutPath,
		FCortexResolvedFilePath& OutResolvedPath,
		FCortexCommandResult& OutError)
	{
		OutOutPath.Reset();
		if (!Params.IsValid() || !Params->HasField(TEXT("out_path")))
		{
			return true;
		}
		FString RequestedPath;
		if (!TryReadJsonString(Params, TEXT("out_path"), RequestedPath) || RequestedPath.TrimStartAndEnd().IsEmpty())
		{
			OutError = MakeInvalidField(TEXT("out_path must be a non-empty string"));
			return false;
		}
		RequestedPath = RequestedPath.TrimStartAndEnd();
		if (!FPaths::GetExtension(RequestedPath).Equals(TEXT("json"), ESearchCase::IgnoreCase))
		{
			OutError = MakeInvalidField(TEXT("out_path must be a .json report file"));
			return false;
		}
		FString ErrorCode;
		FString ErrorMessage;
		FCortexResolvedFilePath Resolved;
		if (!FCortexSafeFileContract::ResolveWritePath(RequestedPath, Resolved, ErrorCode, ErrorMessage))
		{
			OutError = FCortexCommandRouter::Error(ErrorCode, ErrorMessage);
			return false;
		}
		FString SavedRoot = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir());
		FPaths::NormalizeFilename(SavedRoot);
		SavedRoot.RemoveFromEnd(TEXT("/"));
		FString OutFull = FPaths::ConvertRelativePathToFull(Resolved.AbsolutePath);
		FPaths::NormalizeFilename(OutFull);
		if (!OutFull.StartsWith(SavedRoot + TEXT("/"), ESearchCase::IgnoreCase))
		{
			OutError = MakeInvalidField(TEXT("out_path must be a .json report file under the project Saved directory"));
			return false;
		}
		OutOutPath = RequestedPath;
		OutResolvedPath = Resolved;
		return true;
	}

	bool TryWriteUserTypeReport(
		const FString& OutPath,
		const FCortexResolvedFilePath& ResolvedPath,
		const TSharedPtr<FJsonObject>& FullData,
		FString& OutWriteError)
	{
		if (OutPath.IsEmpty())
		{
			return false;
		}
		const FCortexJsonFileWriteResult Written = FCortexSafeFileContract::WriteJsonReportAtomic(ResolvedPath, FullData.ToSharedRef());
		if (!Written.bWritten)
		{
			OutWriteError = Written.ErrorMessage.IsEmpty() ? Written.ErrorCode : Written.ErrorMessage;
			return false;
		}
		FullData->SetStringField(TEXT("report_path"), OutPath);
		return true;
	}

	void BoundReferencersInOperations(
		TArray<TSharedPtr<FJsonValue>>& Operations,
		bool& bOutTruncated)
	{
		int32 Remaining = MaxInlineReferencers;
		for (const TSharedPtr<FJsonValue>& Value : Operations)
		{
			if (!Value.IsValid() || Value->Type != EJson::Object)
			{
				continue;
			}
			const TSharedPtr<FJsonObject> Operation = Value->AsObject();
			const TArray<TSharedPtr<FJsonValue>>* Referencers = nullptr;
			if (!Operation.IsValid() || !Operation->TryGetArrayField(TEXT("referencers"), Referencers) || Referencers == nullptr)
			{
				continue;
			}
			const int32 Total = Referencers->Num();
			const int32 Take = FMath::Min(Total, Remaining);
			TArray<TSharedPtr<FJsonValue>> Bounded(*Referencers);
			Bounded.SetNum(Take);
			Operation->SetArrayField(TEXT("referencers"), MoveTemp(Bounded));
			Operation->SetNumberField(TEXT("referencer_count"), Total);
			Operation->SetNumberField(TEXT("referencers_returned"), Take);
			Operation->SetBoolField(TEXT("referencers_truncated"), Take < Total);
			Remaining -= Take;
			if (Take < Total)
			{
				bOutTruncated = true;
			}
		}
	}

	int32 CountEmbeddedReferencers(const TArray<TSharedPtr<FJsonValue>>& Operations)
	{
		int32 Total = 0;
		for (const TSharedPtr<FJsonValue>& Value : Operations)
		{
			if (!Value.IsValid() || Value->Type != EJson::Object)
			{
				continue;
			}
			const TSharedPtr<FJsonObject> Operation = Value->AsObject();
			const TArray<TSharedPtr<FJsonValue>>* Referencers = nullptr;
			if (Operation.IsValid() && Operation->TryGetArrayField(TEXT("referencers"), Referencers) && Referencers != nullptr)
			{
				Total += Referencers->Num();
			}
		}
		return Total;
	}

	void FinalizeBoundedUserTypeResponse(
		const TSharedPtr<FJsonObject>& Data,
		TArray<TSharedPtr<FJsonValue>>& Operations,
		const FString& OutPath,
		const FCortexResolvedFilePath& ResolvedOutPath)
	{
		if (!OutPath.IsEmpty())
		{
			FString WriteError;
			if (TryWriteUserTypeReport(OutPath, ResolvedOutPath, Data, WriteError))
			{
				Data->SetStringField(TEXT("report_path"), OutPath);
			}
			else
			{
				Data->SetStringField(TEXT("report_write_error"), WriteError);
			}
		}
		else if (!Data->GetBoolField(TEXT("dry_run")))
		{
			const int32 EmbeddedCount = CountEmbeddedReferencers(Operations);
			const int32 FullChars = FCortexSafeFileContract::SerializeCanonicalJson(Data.ToSharedRef()).Len();
			if (EmbeddedCount > MaxInlineReferencers || FullChars > MaxInlineResponseChars)
			{
				const FString AssetName = FPaths::GetBaseFilename(Data->GetStringField(TEXT("asset_path")));
				const FString DefaultRelativePath = FString::Printf(
					TEXT("Saved/CortexUserTypes/%s_%s.json"),
					*AssetName,
					*FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(8));
				FCortexResolvedFilePath ResolvedDefaultPath;
				FString PathErrorCode;
				FString PathErrorMessage;
				if (FCortexSafeFileContract::ResolveWritePath(DefaultRelativePath, ResolvedDefaultPath, PathErrorCode, PathErrorMessage))
				{
					FString WriteError;
					if (TryWriteUserTypeReport(DefaultRelativePath, ResolvedDefaultPath, Data, WriteError))
					{
						Data->SetStringField(TEXT("report_path"), DefaultRelativePath);
					}
					else
					{
						Data->SetStringField(TEXT("report_write_error"), WriteError);
					}
				}
				else
				{
					Data->SetStringField(TEXT("report_write_error"), PathErrorMessage);
				}
			}
		}
		bool bTruncated = false;
		BoundReferencersInOperations(Operations, bTruncated);
		if (bTruncated)
		{
			Data->SetBoolField(TEXT("referencers_truncated"), true);
			Data->SetStringField(
				TEXT("referencers_hint"),
				TEXT("Response includes at most 100 referencers; pass out_path to write the complete referencer report."));
		}
	}

	TArray<TSharedPtr<FJsonValue>> StringsToJsonValues(const TArray<FString>& Strings)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Strings.Num());
		for (const FString& String : Strings)
		{
			Values.Add(MakeShared<FJsonValueString>(String));
		}
		return Values;
	}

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
		FString& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue.Reset();
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			if (bRequired)
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Missing required param: %s"), Field));
				return false;
			}
			return true;
		}
		if (!TryReadJsonString(Params, Field, OutValue))
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' must be a string"), Field));
			return false;
		}
		if (bRequired && OutValue.TrimStartAndEnd().IsEmpty())
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' cannot be empty"), Field));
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
			OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' must be a boolean"), Field));
			return false;
		}
		return true;
	}

	bool ReadStringArrayParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		TArray<FString>& OutValues,
		FCortexCommandResult& OutError)
	{
		OutValues.Reset();
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Params->TryGetArrayField(Field, Values) || Values == nullptr)
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' must be an array of strings"), Field));
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			FString String;
			if (!Value.IsValid() || Value->Type != EJson::String || Value->AsString().TrimStartAndEnd().IsEmpty())
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' entries must be non-empty strings"), Field));
				return false;
			}
			String = Value->AsString();
			OutValues.Add(String);
		}
		return true;
	}

	bool ReadStringMapParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		TArray<TPair<FString, FString>>& OutPairs,
		FCortexCommandResult& OutError)
	{
		OutPairs.Reset();
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}
		const TSharedPtr<FJsonObject>* Object = nullptr;
		if (!Params->TryGetObjectField(Field, Object) || Object == nullptr || !Object->IsValid())
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' must be an object of strings"), Field));
			return false;
		}
		TArray<FString> Keys;
		for (const auto& Pair : (*Object)->Values)
		{
			Keys.Add(CortexEngineCompat::JsonKeyToString(Pair.Key));
		}
		Keys.Sort();
		for (const FString& Key : Keys)
		{
			const TSharedPtr<FJsonValue> Value = (*Object)->TryGetField(Key);
			FString StringValue;
			if (Key.TrimStartAndEnd().IsEmpty() || !Value.IsValid() || Value->Type != EJson::String || Value->AsString().TrimStartAndEnd().IsEmpty())
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' must map non-empty names to non-empty strings"), Field));
				return false;
			}
			StringValue = Value->AsString();
			OutPairs.Emplace(Key, StringValue);
		}
		return true;
	}

	bool CheckNoUnknownObjectKeys(
		const TSharedPtr<FJsonObject>& Object,
		const TArray<FString>& AllowedKeys,
		const FString& Context,
		FCortexCommandResult& OutError)
	{
		for (const auto& Pair : Object->Values)
		{
			const FString Key = CortexEngineCompat::JsonKeyToString(Pair.Key);
			if (!AllowedKeys.Contains(Key))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("%s has unknown field '%s'"), *Context, *Key));
				return false;
			}
		}
		return true;
	}

	// -----------------------------------------------------------------------
	// Asset helpers
	// -----------------------------------------------------------------------

	bool LoadUserTypeObject(
		const FString& RawPath,
		FString& OutObjectPath,
		UObject*& OutObject,
		FCortexCommandResult& OutError)
	{
		OutObject = nullptr;
		OutObjectPath.Reset();
		const FString Trimmed = RawPath.TrimStartAndEnd();
		if (Trimmed.IsEmpty())
		{
			OutError = MakeInvalidField(TEXT("Parameter 'asset_path' cannot be empty"));
			return false;
		}

		const FString PackageName = FPackageName::ObjectPathToPackageName(Trimmed);
		if (!FPackageName::IsValidLongPackageName(PackageName))
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("'%s' is not a valid package or object path"), *Trimmed));
			return false;
		}

		const FString ObjectPath = Trimmed.Contains(TEXT("."))
			? Trimmed
			: FString::Printf(TEXT("%s.%s"), *PackageName, *FPackageName::GetShortName(PackageName));

		if (FindPackage(nullptr, *PackageName) == nullptr && !FPackageName::DoesPackageExist(PackageName))
		{
			OutError = MakeAssetNotFound(FString::Printf(TEXT("User-defined type asset not found: %s"), *Trimmed));
			return false;
		}

		UObject* Loaded = LoadObject<UObject>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (Loaded == nullptr)
		{
			OutError = MakeAssetNotFound(FString::Printf(TEXT("User-defined type asset not found: %s"), *Trimmed));
			return false;
		}

		OutObject = Loaded;
		OutObjectPath = Loaded->GetPathName();
		return true;
	}

	bool PrepareCreatePath(
		const FString& RawPath,
		FString& OutPackagePath,
		FString& OutObjectPath,
		FString& OutAssetName,
		FString& OutPackageFilename,
		FCortexCommandResult& OutError)
	{
		const FString Trimmed = RawPath.TrimStartAndEnd();
		if (Trimmed.IsEmpty())
		{
			OutError = MakeInvalidField(TEXT("Parameter 'asset_path' cannot be empty"));
			return false;
		}

		const FString PackagePath = FPackageName::ObjectPathToPackageName(Trimmed);
		const FString AssetName = FPackageName::GetShortName(PackagePath);
		if (Trimmed.Contains(TEXT(".")))
		{
			const FString RequestedObjectName = FPackageName::ObjectPathToObjectName(Trimmed);
			if (!RequestedObjectName.Equals(AssetName, ESearchCase::IgnoreCase))
			{
				OutError = MakeInvalidField(FString::Printf(
					TEXT("asset_path object name '%s' must match the package asset name '%s'"), *RequestedObjectName, *AssetName));
				return false;
			}
		}
		FString PackageFilename;
		FString PathError;
		if (!FCortexEditorUtils::ValidateNewAssetPackageName(PackagePath, PackageFilename, PathError))
		{
			OutError = MakeInvalidField(PathError);
			return false;
		}

		if (FindPackage(nullptr, *PackagePath) != nullptr || FPackageName::DoesPackageExist(PackagePath))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::AssetAlreadyExists,
				FString::Printf(TEXT("Asset already exists: %s"), *PackagePath));
			return false;
		}

		OutPackagePath = PackagePath;
		OutObjectPath = FString::Printf(TEXT("%s.%s"), *PackagePath, *AssetName);
		OutAssetName = AssetName;
		OutPackageFilename = PackageFilename;
		return true;
	}

	bool UserTypeSaveAssetPackage(UObject* Asset, FString& OutError)
	{
		if (Asset == nullptr)
		{
			OutError = TEXT("no asset to save");
			return false;
		}
		UPackage* Package = Asset->GetOutermost();
		Package->MarkPackageDirty();
		const FString PackageFilename = FPackageName::LongPackageNameToFilename(
			Package->GetName(), FPackageName::GetAssetPackageExtension());
		const FString Directory = FPaths::GetPath(PackageFilename);
		if (!FPaths::DirectoryExists(Directory))
		{
			IFileManager::Get().MakeDirectory(*Directory, true);
		}
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Package, Asset, *PackageFilename, SaveArgs))
		{
			OutError = FString::Printf(TEXT("Failed to save asset: %s"), *Package->GetName());
			return false;
		}
		// Keep the Asset Registry dependency graph current for commands that run immediately after a save.
		if (IAssetRegistry* Registry = IAssetRegistry::Get())
		{
			Registry->ScanFilesSynchronous({ PackageFilename }, true);
		}
		return true;
	}

	void DiscardCreatedObject(UObject* Asset, const FString& PackageFilename = FString())
	{
		if (Asset == nullptr)
		{
			return;
		}
		UPackage* Package = Asset->GetOutermost();
		if (UUserDefinedStruct* UserStruct = Cast<UUserDefinedStruct>(Asset))
		{
			if (UserStruct->EditorData)
			{
				UserStruct->EditorData->MarkAsGarbage();
			}
		}
		Asset->ClearFlags(RF_Public | RF_Standalone);
		Asset->MarkAsGarbage();
		if (Package != nullptr && Package != GetTransientPackage())
		{
			Package->ClearDirtyFlag();
			Package->MarkAsGarbage();
		}
		if (!PackageFilename.IsEmpty() && IFileManager::Get().FileExists(*PackageFilename))
		{
			IFileManager::Get().Delete(*PackageFilename, false, true, true);
		}
	}

	FString MakeProbePackageName(const TCHAR* Prefix)
	{
		return FString::Printf(TEXT("/Temp/%s_%s"), Prefix, *FGuid::NewGuid().ToString(EGuidFormats::Digits));
	}

	// -----------------------------------------------------------------------
	// Type parsing / formatting
	// -----------------------------------------------------------------------

	bool UserTypeSamePinType(const FEdGraphPinType& A, const FEdGraphPinType& B)
	{
		return A.PinCategory == B.PinCategory
			&& A.PinSubCategory == B.PinSubCategory
			&& A.PinSubCategoryObject.Get() == B.PinSubCategoryObject.Get()
			&& A.ContainerType == B.ContainerType
			&& A.PinValueType.TerminalCategory == B.PinValueType.TerminalCategory
			&& A.PinValueType.TerminalSubCategory == B.PinValueType.TerminalSubCategory
			&& A.PinValueType.TerminalSubCategoryObject.Get() == B.PinValueType.TerminalSubCategoryObject.Get();
	}

	bool ResolveClassByName(const FString& RawName, UClass*& OutClass, FString& OutError)
	{
		OutClass = nullptr;
		const FString Name = RawName.TrimStartAndEnd();
		if (Name.IsEmpty())
		{
			OutError = TEXT("class name is empty");
			return false;
		}

		if (Name.StartsWith(TEXT("/")))
		{
			const FString ObjectPath = Name.Contains(TEXT("."))
				? Name
				: FString::Printf(TEXT("%s.%s"), *Name, *FPackageName::GetShortName(Name));
			OutClass = FindObject<UClass>(nullptr, *ObjectPath);
			if (OutClass == nullptr)
			{
				const FString PackageName = FPackageName::ObjectPathToPackageName(Name);
				if (FPackageName::IsValidLongPackageName(PackageName)
					&& (FindPackage(nullptr, *PackageName) != nullptr || FPackageName::DoesPackageExist(PackageName)))
				{
					OutClass = LoadObject<UClass>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
				}
			}
		}
		else
		{
			OutClass = FindFirstObjectSafe<UClass>(*Name, EFindFirstObjectOptions::NativeFirst);
			if (OutClass == nullptr && Name.Len() > 1 && (Name[0] == TEXT('A') || Name[0] == TEXT('U')))
			{
				OutClass = FindFirstObjectSafe<UClass>(*Name.RightChop(1), EFindFirstObjectOptions::NativeFirst);
			}
			if (OutClass == nullptr)
			{
				OutClass = FindObject<UClass>(nullptr, *Name);
			}
		}

		if (OutClass == nullptr)
		{
			OutError = FString::Printf(TEXT("class not found: %s"), *RawName);
			return false;
		}
		return true;
	}

	bool ParseScalarOrNamedType(const FString& Text, FEdGraphPinType& OutType, FString& OutError)
	{
		const FString Lower = Text.ToLower();

		if (Lower == TEXT("bool") || Lower == TEXT("boolean"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
			return true;
		}
		if (Lower == TEXT("int") || Lower == TEXT("int32") || Lower == TEXT("integer"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Int;
			return true;
		}
		if (Lower == TEXT("int64") || Lower == TEXT("integer64"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Int64;
			return true;
		}
		if (Lower == TEXT("float") || Lower == TEXT("float32"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Real;
			OutType.PinSubCategory = UEdGraphSchema_K2::PC_Float;
			return true;
		}
		if (Lower == TEXT("double") || Lower == TEXT("float64"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Real;
			OutType.PinSubCategory = UEdGraphSchema_K2::PC_Double;
			return true;
		}
		if (Lower == TEXT("string") || Lower == TEXT("fstring"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_String;
			return true;
		}
		if (Lower == TEXT("text") || Lower == TEXT("ftext"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Text;
			return true;
		}
		if (Lower == TEXT("name") || Lower == TEXT("fname"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Name;
			return true;
		}

		if (Text.EndsWith(TEXT("*")))
		{
			const FString ClassName = Text.LeftChop(1).TrimStartAndEnd();
			UClass* Class = nullptr;
			FString ClassError;
			if (!ResolveClassByName(ClassName, Class, ClassError))
			{
				OutError = FString::Printf(TEXT("Unsupported member type '%s': %s"), *Text, *ClassError);
				return false;
			}
			if (!UEdGraphSchema_K2::IsAllowableBlueprintVariableType(Class))
			{
				OutError = FString::Printf(TEXT("Unsupported member type '%s': class '%s' is not allowed as a Blueprint variable type"), *Text, *Class->GetPathName());
				return false;
			}
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Object;
			OutType.PinSubCategoryObject = Class;
			return true;
		}

		const bool bSubclassPrefix = Text.StartsWith(TEXT("TSubclassOf<"), ESearchCase::IgnoreCase)
			|| Text.StartsWith(TEXT("class<"), ESearchCase::IgnoreCase);
		if (bSubclassPrefix)
		{
			const int32 OpenIndex = Text.Find(TEXT("<"));
			if (OpenIndex == INDEX_NONE || !Text.EndsWith(TEXT(">")))
			{
				OutError = FString::Printf(TEXT("Unsupported member type '%s': malformed class reference (expected TSubclassOf<Class>)"), *Text);
				return false;
			}
			const FString InnerName = Text.Mid(OpenIndex + 1, Text.Len() - OpenIndex - 2).TrimStartAndEnd();
			UClass* Class = nullptr;
			FString ClassError;
			if (!ResolveClassByName(InnerName, Class, ClassError))
			{
				OutError = FString::Printf(TEXT("Unsupported member type '%s': %s"), *Text, *ClassError);
				return false;
			}
			if (!UEdGraphSchema_K2::IsAllowableBlueprintVariableType(Class))
			{
				OutError = FString::Printf(TEXT("Unsupported member type '%s': class '%s' is not allowed as a Blueprint variable type"), *Text, *Class->GetPathName());
				return false;
			}
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Class;
			OutType.PinSubCategoryObject = Class;
			return true;
		}

		if (Text.Contains(TEXT("<")) || Text.Contains(TEXT(">")))
		{
			OutError = FString::Printf(TEXT("Unsupported member type '%s': only TArray<T> containers and TSubclassOf<T> class references are supported"), *Text);
			return false;
		}

		UEnum* Enum = nullptr;
		FString LookupError;
		if (CortexDataStructResolver::ResolveEnumByName(Text, Enum, LookupError))
		{
			if (!UEdGraphSchema_K2::IsAllowableBlueprintVariableType(Enum))
			{
				OutError = FString::Printf(TEXT("Unsupported member type '%s': enum '%s' is not allowed as a Blueprint variable type"), *Text, *Enum->GetPathName());
				return false;
			}
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Byte;
			OutType.PinSubCategoryObject = Enum;
			return true;
		}

		UScriptStruct* Struct = nullptr;
		if (CortexDataStructResolver::ResolveStructByName(Text, Struct, LookupError))
		{
			if (!UEdGraphSchema_K2::IsAllowableBlueprintVariableType(Struct))
			{
				OutError = FString::Printf(TEXT("Unsupported member type '%s': struct '%s' is not allowed as a Blueprint variable type"), *Text, *Struct->GetPathName());
				return false;
			}
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Struct;
			OutType.PinSubCategoryObject = Struct;
			return true;
		}

		OutError = FString::Printf(
			TEXT("Unsupported member type '%s': expected bool, int, int64, float, double, string, text, name, TArray<T>, a struct or enum name/asset path, Class* or TSubclassOf<Class>"),
			*Text);
		return false;
	}

	bool ParseTypeString(const FString& RawType, FEdGraphPinType& OutType, FString& OutError)
	{
		const FString Text = RawType.TrimStartAndEnd();
		if (Text.IsEmpty())
		{
			OutError = TEXT("Field type cannot be empty");
			return false;
		}

		if (Text.StartsWith(TEXT("TArray<"), ESearchCase::IgnoreCase) && Text.EndsWith(TEXT(">")))
		{
			const FString InnerText = Text.Mid(7, Text.Len() - 8).TrimStartAndEnd();
			if (InnerText.IsEmpty())
			{
				OutError = FString::Printf(TEXT("Unsupported member type '%s': empty array element type"), *Text);
				return false;
			}
			FEdGraphPinType InnerType;
			if (!ParseTypeString(InnerText, InnerType, OutError))
			{
				return false;
			}
			if (InnerType.ContainerType != EPinContainerType::None)
			{
				OutError = FString::Printf(TEXT("Unsupported member type '%s': nested containers are not supported"), *Text);
				return false;
			}
			OutType = InnerType;
			OutType.ContainerType = EPinContainerType::Array;
			return true;
		}

		return ParseScalarOrNamedType(Text, OutType, OutError);
	}

	FString FormatType(const FEdGraphPinType& Type)
	{
		const UObject* SubObject = Type.PinSubCategoryObject.Get();
		FString Base;
		if (Type.PinCategory == UEdGraphSchema_K2::PC_Boolean)
		{
			Base = TEXT("bool");
		}
		else if (Type.PinCategory == UEdGraphSchema_K2::PC_Int)
		{
			Base = TEXT("int");
		}
		else if (Type.PinCategory == UEdGraphSchema_K2::PC_Int64)
		{
			Base = TEXT("int64");
		}
		else if (Type.PinCategory == UEdGraphSchema_K2::PC_Real)
		{
			Base = (Type.PinSubCategory == UEdGraphSchema_K2::PC_Float) ? TEXT("float") : TEXT("double");
		}
		else if (Type.PinCategory == UEdGraphSchema_K2::PC_String)
		{
			Base = TEXT("string");
		}
		else if (Type.PinCategory == UEdGraphSchema_K2::PC_Text)
		{
			Base = TEXT("text");
		}
		else if (Type.PinCategory == UEdGraphSchema_K2::PC_Name)
		{
			Base = TEXT("name");
		}
		else if (Type.PinCategory == UEdGraphSchema_K2::PC_Struct)
		{
			if (const UScriptStruct* ScriptStruct = Cast<UScriptStruct>(SubObject))
			{
				Base = ScriptStruct->GetOutermost() && ScriptStruct->GetOutermost()->GetName().StartsWith(TEXT("/Script/"))
					? ScriptStruct->GetName()
					: ScriptStruct->GetPathName();
			}
			else
			{
				Base = TEXT("struct");
			}
		}
		else if (Type.PinCategory == UEdGraphSchema_K2::PC_Byte)
		{
			if (const UEnum* Enum = Cast<UEnum>(SubObject))
			{
				Base = Enum->GetOutermost() && Enum->GetOutermost()->GetName().StartsWith(TEXT("/Script/"))
					? Enum->GetName()
					: Enum->GetPathName();
			}
			else
			{
				Base = TEXT("byte");
			}
		}
		else if (Type.PinCategory == UEdGraphSchema_K2::PC_Object)
		{
			const UClass* Class = Cast<UClass>(SubObject);
			Base = FString::Printf(TEXT("%s*"), Class ? *Class->GetPathName() : TEXT("Object"));
		}
		else if (Type.PinCategory == UEdGraphSchema_K2::PC_Class)
		{
			const UClass* Class = Cast<UClass>(SubObject);
			Base = FString::Printf(TEXT("TSubclassOf<%s>"), Class ? *Class->GetPathName() : TEXT("Object"));
		}
		else
		{
			Base = Type.PinCategory.ToString();
		}

		switch (Type.ContainerType)
		{
		case EPinContainerType::Array:
			return FString::Printf(TEXT("TArray<%s>"), *Base);
		case EPinContainerType::Set:
			return FString::Printf(TEXT("TSet<%s>"), *Base);
		case EPinContainerType::Map:
		{
			const UObject* ValueSub = Type.PinValueType.TerminalSubCategoryObject.Get();
			const FString ValueBase = ValueSub ? ValueSub->GetPathName() : Type.PinValueType.TerminalCategory.ToString();
			return FString::Printf(TEXT("TMap<%s, %s>"), *Base, *ValueBase);
		}
		default:
			return Base;
		}
	}

	bool PinTypeReferencesObject(const FEdGraphPinType& Type, const UObject* Target)
	{
		return Target != nullptr
			&& (Type.PinSubCategoryObject.Get() == Target
				|| (Type.IsMap() && Type.PinValueType.TerminalSubCategoryObject.Get() == Target));
	}

	bool PinTypeReferencesEnum(const FEdGraphPinType& Type, const UEnum* Enum)
	{
		return PinTypeReferencesObject(Type, Enum);
	}

	// -----------------------------------------------------------------------
	// Struct field validation / application / reading
	// -----------------------------------------------------------------------

	struct FFieldSpec
	{
		FString Name;
		FString TypeText;
		FString Default;
		FString Tooltip;
		bool bHasDefault = false;
		bool bHasTooltip = false;
	};

	bool ValidateFieldName(const FString& Name, FString& OutError)
	{
		if (Name.IsEmpty())
		{
			OutError = TEXT("Field name cannot be empty");
			return false;
		}
		if (Name.StartsWith(TEXT("MemberVar_"), ESearchCase::IgnoreCase))
		{
			const FString Suffix = Name.RightChop(10);
			bool bAllDigits = !Suffix.IsEmpty();
			for (const TCHAR Character : Suffix)
			{
				if (!FChar::IsDigit(Character))
				{
					bAllDigits = false;
					break;
				}
			}
			if (bAllDigits)
			{
				OutError = FString::Printf(TEXT("Field name '%s' is reserved by the user-defined struct editor (MemberVar_<number>)"), *Name);
				return false;
			}
		}
		if (!FName::IsValidXName(Name, INVALID_OBJECTNAME_CHARACTERS))
		{
			OutError = FString::Printf(TEXT("Invalid field name '%s': use letters, digits and underscores (no spaces or punctuation)"), *Name);
			return false;
		}
		if (Name.Len() > MaxStructFieldNameLength)
		{
			OutError = FString::Printf(
				TEXT("Field name '%s' is too long: maximum %d characters (generated property names include a unique id and GUID)"),
				*Name, MaxStructFieldNameLength);
			return false;
		}
		return true;
	}

	bool ParseFieldSpecs(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		TArray<FFieldSpec>& OutSpecs,
		FCortexCommandResult& OutError)
	{
		OutSpecs.Reset();
		if (!Params.IsValid() || !Params->HasField(FieldName))
		{
			return true;
		}
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Params->TryGetArrayField(FieldName, Values) || Values == nullptr)
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' must be an array of field objects"), FieldName));
			return false;
		}
		const TArray<FString> AllowedKeys = { TEXT("name"), TEXT("type"), TEXT("default"), TEXT("tooltip") };
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			if (!Value.IsValid() || Value->Type != EJson::Object)
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' entries must be {name, type, default?, tooltip?} objects"), FieldName));
				return false;
			}
			const TSharedPtr<FJsonObject> Object = Value->AsObject();
			if (!CheckNoUnknownObjectKeys(Object, AllowedKeys, FString::Printf(TEXT("Parameter '%s' entry"), FieldName), OutError))
			{
				return false;
			}
			FFieldSpec Spec;
			if (!TryReadJsonString(Object, TEXT("name"), Spec.Name) || Spec.Name.IsEmpty())
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' entries require a non-empty 'name'"), FieldName));
				return false;
			}
			if (!TryReadJsonString(Object, TEXT("type"), Spec.TypeText) || Spec.TypeText.TrimStartAndEnd().IsEmpty())
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' field '%s' requires a non-empty 'type'"), FieldName, *Spec.Name));
				return false;
			}
			if (Object->HasField(TEXT("default")))
			{
				if (!TryReadJsonString(Object, TEXT("default"), Spec.Default))
				{
					OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' field '%s' default must be a string"), FieldName, *Spec.Name));
					return false;
				}
				Spec.bHasDefault = true;
			}
			if (Object->HasField(TEXT("tooltip")))
			{
				if (!TryReadJsonString(Object, TEXT("tooltip"), Spec.Tooltip))
				{
					OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' field '%s' tooltip must be a string"), FieldName, *Spec.Name));
					return false;
				}
				Spec.bHasTooltip = true;
			}
			OutSpecs.Add(MoveTemp(Spec));
		}
		return true;
	}

	/** Suppresses editor transaction recording while validating throwaway probe assets. */
	class FScopedProbeTransactionGuard
	{
	public:
		FScopedProbeTransactionGuard()
		{
			if (GEditor != nullptr)
			{
				SavedTrans = GEditor->Trans;
				GEditor->Trans = nullptr;
			}
		}

		~FScopedProbeTransactionGuard()
		{
			if (GEditor != nullptr)
			{
				GEditor->Trans = SavedTrans;
			}
		}

		FScopedProbeTransactionGuard(const FScopedProbeTransactionGuard&) = delete;
		FScopedProbeTransactionGuard& operator=(const FScopedProbeTransactionGuard&) = delete;

	private:
		UTransactor* SavedTrans = nullptr;
	};

	void ClearProbeTransactionalFlags(UObject* Asset)
	{
		if (Asset == nullptr)
		{
			return;
		}
		Asset->ClearFlags(RF_Transactional);
		if (const UUserDefinedStruct* UserStruct = Cast<UUserDefinedStruct>(Asset))
		{
			if (UserStruct->EditorData != nullptr)
			{
				UserStruct->EditorData->ClearFlags(RF_Transactional);
			}
		}
	}

	bool ValidateDefaultWithProbe(const FEdGraphPinType& PinType, const FString& Default, FString& OutError)
	{
		if (Default.IsEmpty())
		{
			return true;
		}

		FScopedProbeTransactionGuard ProbeGuard;
		const FString PackageName = MakeProbePackageName(TEXT("CortexUserTypeProbe"));
		UPackage* ProbePackage = CreatePackage(*PackageName);
		if (ProbePackage == nullptr)
		{
			OutError = TEXT("Failed to create a validation probe package");
			return false;
		}
		UUserDefinedStruct* Probe = FStructureEditorUtils::CreateUserDefinedStruct(
			ProbePackage,
			FName(*FString::Printf(TEXT("Probe_%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits))),
			RF_Public | RF_Standalone | RF_Transactional);
		if (Probe == nullptr)
		{
			ProbePackage->MarkAsGarbage();
			OutError = TEXT("User-defined struct creation is unavailable (FStructureEditorUtils::UserDefinedStructEnabled() is false)");
			return false;
		}
		ClearProbeTransactionalFlags(Probe);

		bool bValid = true;
		TArray<FStructVariableDescription>& Desc = FStructureEditorUtils::GetVarDesc(Probe);
		const FGuid Guid = Desc.Num() > 0 ? Desc[0].VarGuid : FGuid();
		if (Desc.Num() != 1 || !Guid.IsValid())
		{
			OutError = TEXT("Unexpected user-defined struct editor data on validation probe");
			bValid = false;
		}
		if (bValid)
		{
			if (!FStructureEditorUtils::CanHaveAMemberVariableOfType(Probe, PinType, &OutError))
			{
				bValid = false;
			}
		}
		if (bValid && !UserTypeSamePinType(Desc[0].ToPinType(), PinType))
		{
			if (!FStructureEditorUtils::ChangeVariableType(Probe, Guid, PinType) || Probe->Status == UDSS_Error)
			{
				OutError = Probe->ErrorMessage.IsEmpty() ? TEXT("type is not supported in a user-defined struct") : Probe->ErrorMessage;
				bValid = false;
			}
		}
		if (bValid)
		{
			if (!FStructureEditorUtils::ChangeVariableDefaultValue(Probe, Guid, Default))
			{
				const FStructVariableDescription* Updated = FStructureEditorUtils::GetVarDescByGuid(Probe, Guid);
				if (Updated == nullptr || Updated->DefaultValue != Default)
				{
					OutError = FString::Printf(TEXT("default value '%s' was rejected by the engine validator"), *Default);
					bValid = false;
				}
			}
			if (bValid && Probe->Status == UDSS_Error)
			{
				OutError = Probe->ErrorMessage.IsEmpty() ? TEXT("probe struct compile failed") : Probe->ErrorMessage;
				bValid = false;
			}
		}

		if (Probe->EditorData)
		{
			Probe->EditorData->MarkAsGarbage();
		}
		Probe->ClearFlags(RF_Public | RF_Standalone);
		Probe->MarkAsGarbage();
		ProbePackage->ClearDirtyFlag();
		ProbePackage->MarkAsGarbage();
		return bValid;
	}

	bool ApplyFieldDefaultAndTooltip(
		UUserDefinedStruct* Struct,
		const FGuid& Guid,
		const FFieldSpec& Spec,
		FCortexCommandResult& OutError)
	{
		if (Spec.bHasDefault && !Spec.Default.IsEmpty())
		{
			const FStructVariableDescription* Desc = FStructureEditorUtils::GetVarDescByGuid(Struct, Guid);
			const FString CurrentDefault = Desc ? Desc->DefaultValue : FString();
			if (CurrentDefault != Spec.Default)
			{
				if (!FStructureEditorUtils::ChangeVariableDefaultValue(Struct, Guid, Spec.Default))
				{
					OutError = MakeInvalidField(FString::Printf(TEXT("Invalid default value '%s' for field '%s'"), *Spec.Default, *Spec.Name));
					return false;
				}
				if (Struct->Status == UDSS_Error)
				{
					OutError = MakeCompileFailed(FString::Printf(TEXT("Struct compile failed after setting the default for field '%s': %s"), *Spec.Name, *Struct->ErrorMessage));
					return false;
				}
			}
		}
		if (Spec.bHasTooltip && !Spec.Tooltip.IsEmpty())
		{
			const FString CurrentTooltip = FStructureEditorUtils::GetVariableTooltip(Struct, Guid);
			if (CurrentTooltip != Spec.Tooltip)
			{
				if (!FStructureEditorUtils::ChangeVariableTooltip(Struct, Guid, Spec.Tooltip))
				{
					OutError = MakeInvalidOperation(FString::Printf(TEXT("Failed to set tooltip for field '%s'"), *Spec.Name));
					return false;
				}
			}
		}
		return true;
	}

	bool ValidateFieldSpecsPre(
		const TArray<FFieldSpec>& Specs,
		TArray<FEdGraphPinType>& OutPins,
		FCortexCommandResult& OutError)
	{
		OutPins.Reset();
		OutPins.Reserve(Specs.Num());
		TSet<FString> SeenLowerNames;
		for (const FFieldSpec& Spec : Specs)
		{
			FString NameError;
			if (!ValidateFieldName(Spec.Name, NameError))
			{
				OutError = MakeInvalidField(NameError);
				return false;
			}
			const FString LowerName = Spec.Name.ToLower();
			if (SeenLowerNames.Contains(LowerName))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Duplicate field name '%s'"), *Spec.Name));
				return false;
			}
			SeenLowerNames.Add(LowerName);

			FEdGraphPinType PinType;
			FString TypeError;
			if (!ParseTypeString(Spec.TypeText, PinType, TypeError))
			{
				OutError = MakeInvalidField(TypeError);
				return false;
			}
			if (Spec.bHasDefault && !Spec.Default.IsEmpty())
			{
				FString DefaultError;
				if (!ValidateDefaultWithProbe(PinType, Spec.Default, DefaultError))
				{
					OutError = MakeInvalidField(FString::Printf(
						TEXT("Invalid default value '%s' for field '%s' of type '%s': %s"),
						*Spec.Default, *Spec.Name, *Spec.TypeText, *DefaultError));
					return false;
				}
			}
			OutPins.Add(PinType);
		}
		return true;
	}

	bool BuildStructFields(
		UUserDefinedStruct* Struct,
		const TArray<FFieldSpec>& Specs,
		const TArray<FEdGraphPinType>& PinTypes,
		FCortexCommandResult& OutError)
	{
		if (Specs.Num() == 0)
		{
			return true;
		}
		if (PinTypes.Num() != Specs.Num())
		{
			OutError = MakeInvalidOperation(TEXT("Internal field type validation mismatch"));
			return false;
		}
		for (int32 Index = 0; Index < Specs.Num(); ++Index)
		{
			FString CanError;
			if (!FStructureEditorUtils::CanHaveAMemberVariableOfType(Struct, PinTypes[Index], &CanError))
			{
				OutError = MakeInvalidField(FString::Printf(
					TEXT("Field '%s' type '%s' cannot be used in struct '%s': %s"),
					*Specs[Index].Name, *Specs[Index].TypeText, *Struct->GetName(), *CanError));
				return false;
			}
		}

		TArray<FStructVariableDescription>& Desc = FStructureEditorUtils::GetVarDesc(Struct);
		if (Desc.Num() != 1)
		{
			OutError = MakeInvalidOperation(TEXT("Expected a freshly created user-defined struct with one default member"));
			return false;
		}

		const FGuid FirstGuid = Desc[0].VarGuid;
		if (!UserTypeSamePinType(Desc[0].ToPinType(), PinTypes[0]))
		{
			if (!FStructureEditorUtils::ChangeVariableType(Struct, FirstGuid, PinTypes[0]))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Field type '%s' is not supported for field '%s'"), *Specs[0].TypeText, *Specs[0].Name));
				return false;
			}
			if (Struct->Status == UDSS_Error)
			{
				OutError = MakeCompileFailed(FString::Printf(TEXT("Struct compile failed for field '%s': %s"), *Specs[0].Name, *Struct->ErrorMessage));
				return false;
			}
		}
		if (!FStructureEditorUtils::RenameVariable(Struct, FirstGuid, Specs[0].Name))
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("Failed to name field '%s'"), *Specs[0].Name));
			return false;
		}
		if (Struct->Status == UDSS_Error)
		{
			OutError = MakeCompileFailed(FString::Printf(TEXT("Struct compile failed for field '%s': %s"), *Specs[0].Name, *Struct->ErrorMessage));
			return false;
		}
		if (!ApplyFieldDefaultAndTooltip(Struct, FirstGuid, Specs[0], OutError))
		{
			return false;
		}

		for (int32 Index = 1; Index < Specs.Num(); ++Index)
		{
			if (!FStructureEditorUtils::AddVariable(Struct, PinTypes[Index]))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Failed to add field '%s' of type '%s'"), *Specs[Index].Name, *Specs[Index].TypeText));
				return false;
			}
			if (Struct->Status == UDSS_Error)
			{
				OutError = MakeCompileFailed(FString::Printf(TEXT("Struct compile failed for field '%s': %s"), *Specs[Index].Name, *Struct->ErrorMessage));
				return false;
			}
			const FGuid NewGuid = FStructureEditorUtils::GetVarDesc(Struct).Last().VarGuid;
			if (!FStructureEditorUtils::RenameVariable(Struct, NewGuid, Specs[Index].Name))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Failed to name field '%s'"), *Specs[Index].Name));
				return false;
			}
			if (Struct->Status == UDSS_Error)
			{
				OutError = MakeCompileFailed(FString::Printf(TEXT("Struct compile failed for field '%s': %s"), *Specs[Index].Name, *Struct->ErrorMessage));
				return false;
			}
			if (!ApplyFieldDefaultAndTooltip(Struct, NewGuid, Specs[Index], OutError))
			{
				return false;
			}
		}

		return true;
	}

	TArray<TSharedPtr<FJsonValue>> StructFieldsToJson(const UUserDefinedStruct* Struct)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		if (Struct == nullptr)
		{
			return Out;
		}
		for (const FStructVariableDescription& Var : FStructureEditorUtils::GetVarDesc(Struct))
		{
			const FEdGraphPinType PinType = Var.ToPinType();
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("name"), Var.FriendlyName);
			Entry->SetStringField(TEXT("property_name"), Var.VarName.ToString());
			Entry->SetStringField(TEXT("type"), FormatType(PinType));
			Entry->SetStringField(TEXT("guid"), Var.VarGuid.ToString());
			Entry->SetStringField(TEXT("default"), Var.DefaultValue);
			Entry->SetStringField(TEXT("tooltip"), Var.ToolTip);
			Entry->SetBoolField(TEXT("editable"), !Var.bDontEditOnInstance);
			Out.Add(MakeShared<FJsonValueObject>(Entry));
		}
		return Out;
	}

	FString StructStatusToString(const UUserDefinedStruct* Struct)
	{
		if (Struct == nullptr)
		{
			return TEXT("unknown");
		}
		switch (Struct->Status.GetValue())
		{
		case UDSS_UpToDate:
			return TEXT("up_to_date");
		case UDSS_Dirty:
			return TEXT("dirty");
		case UDSS_Error:
			return TEXT("error");
		case UDSS_Duplicate:
			return TEXT("duplicate");
		default:
			return TEXT("unknown");
		}
	}

	// -----------------------------------------------------------------------
	// Referencers / dependents
	// -----------------------------------------------------------------------

	struct FAffectedAsset
	{
		FString AssetPath;
		FString Kind;
		bool bRowStruct = false;
	};

	UObject* LoadAssetObjectForScan(const FString& ObjectPath);

	bool LoadedStructReferencesObject(const UUserDefinedStruct* Struct, const UObject* Target)
	{
		if (Struct == nullptr || Target == nullptr)
		{
			return false;
		}
		for (const FStructVariableDescription& Variable : FStructureEditorUtils::GetVarDesc(Struct))
		{
			if (PinTypeReferencesObject(Variable.ToPinType(), Target))
			{
				return true;
			}
		}
		return false;
	}

	bool BlueprintReferencesObject(UBlueprint* Blueprint, const UObject* Target)
	{
		if (Blueprint == nullptr || Target == nullptr)
		{
			return false;
		}
		for (const FBPVariableDescription& Variable : Blueprint->NewVariables)
		{
			if (PinTypeReferencesObject(Variable.VarType, Target))
			{
				return true;
			}
		}
		TArray<UEdGraph*> Graphs;
		Blueprint->GetAllGraphs(Graphs);
		for (const UEdGraph* Graph : Graphs)
		{
			if (Graph == nullptr)
			{
				continue;
			}
			for (const UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node == nullptr)
				{
					continue;
				}
				for (const UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin != nullptr && PinTypeReferencesObject(Pin->PinType, Target))
					{
						return true;
					}
				}
			}
		}
		return false;
	}

	bool PropertyReferencesObject(const FProperty* Property, const UObject* Target, TSet<const UScriptStruct*>& VisitedStructs)
	{
		if (Property == nullptr || Target == nullptr)
		{
			return false;
		}
		if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Property))
		{
			return EnumProp->GetEnum() == Target;
		}
		if (const FByteProperty* ByteProp = CastField<FByteProperty>(Property))
		{
			return ByteProp->GetIntPropertyEnum() == Target;
		}
		if (const FStructProperty* StructProp = CastField<FStructProperty>(Property))
		{
			if (StructProp->Struct == Target)
			{
				return true;
			}
			if (StructProp->Struct != nullptr && !VisitedStructs.Contains(StructProp->Struct))
			{
				VisitedStructs.Add(StructProp->Struct);
				for (TFieldIterator<FProperty> It(StructProp->Struct, EFieldIteratorFlags::ExcludeSuper); It; ++It)
				{
					if (PropertyReferencesObject(*It, Target, VisitedStructs))
					{
						return true;
					}
				}
			}
			return false;
		}
		if (const FObjectPropertyBase* ObjectProp = CastField<FObjectPropertyBase>(Property))
		{
			return ObjectProp->PropertyClass == Target;
		}
		if (const FArrayProperty* ArrayProp = CastField<FArrayProperty>(Property))
		{
			return PropertyReferencesObject(ArrayProp->Inner, Target, VisitedStructs);
		}
		if (const FSetProperty* SetProp = CastField<FSetProperty>(Property))
		{
			return PropertyReferencesObject(SetProp->ElementProp, Target, VisitedStructs);
		}
		if (const FMapProperty* MapProp = CastField<FMapProperty>(Property))
		{
			return PropertyReferencesObject(MapProp->KeyProp, Target, VisitedStructs)
				|| PropertyReferencesObject(MapProp->ValueProp, Target, VisitedStructs);
		}
		return false;
	}

	bool StructReferencesObject(const UScriptStruct* Struct, const UObject* Target)
	{
		if (Struct == nullptr || Target == nullptr)
		{
			return false;
		}
		if (Struct == Target)
		{
			return true;
		}
		TSet<const UScriptStruct*> VisitedStructs;
		VisitedStructs.Add(Struct);
		for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			if (PropertyReferencesObject(*It, Target, VisitedStructs))
			{
				return true;
			}
		}
		return false;
	}

	TArray<FAffectedAsset> CollectAffectedAssets(const FString& UserTypePath)
	{
		TArray<FAffectedAsset> Result;
		TSet<FString> VisitedPackages;
		TArray<FString> Queue;
		Queue.Add(UserTypePath);
		VisitedPackages.Add(FPackageName::ObjectPathToPackageName(UserTypePath));

		auto AddLoadedDataAssetInstances = [&](UBlueprint* Blueprint)
		{
			if (!IsValid(Blueprint) || Blueprint->GeneratedClass == nullptr)
			{
				return;
			}
			UClass* GeneratedClass = Blueprint->GeneratedClass.Get();
			if (!GeneratedClass->IsChildOf(UDataAsset::StaticClass()))
			{
				return;
			}
			for (TObjectIterator<UDataAsset> It; It; ++It)
			{
				UDataAsset* Instance = *It;
				if (!IsValid(Instance) || !Instance->IsA(GeneratedClass))
				{
					continue;
				}
				const FString InstancePath = Instance->GetPathName();
				const FString InstancePackage = FPackageName::ObjectPathToPackageName(InstancePath);
				if (VisitedPackages.Contains(InstancePackage))
				{
					continue;
				}
				VisitedPackages.Add(InstancePackage);
				FAffectedAsset Entry;
				Entry.AssetPath = InstancePath;
				Entry.Kind = TEXT("data_asset");
				Result.Add(Entry);
			}
		};

		// The Asset Registry only records saved dependencies; include in-memory types/blueprints that
		// reference any visited type (for example after update_user_struct with save=false), so
		// unsaved chains A -> B -> table/blueprint are traversed at every hop.
		auto AddLoadedReferencers = [&](const FString& CurrentPath)
		{
			UObject* CurrentObject = LoadAssetObjectForScan(CurrentPath);
			if (CurrentObject == nullptr)
			{
				return;
			}
			for (TObjectIterator<UUserDefinedStruct> It; It; ++It)
			{
				UUserDefinedStruct* LoadedStruct = *It;
				if (!IsValid(LoadedStruct) || LoadedStruct == CurrentObject
					|| LoadedStruct->GetOutermost() == nullptr
					|| LoadedStruct->GetOutermost() == GetTransientPackage()
					|| LoadedStruct->GetOutermost()->GetName().StartsWith(TEXT("/Temp/")))
				{
					continue;
				}
				if (!LoadedStructReferencesObject(LoadedStruct, CurrentObject))
				{
					continue;
				}
				const FString LoadedPath = LoadedStruct->GetPathName();
				const FString LoadedPackage = FPackageName::ObjectPathToPackageName(LoadedPath);
				if (VisitedPackages.Contains(LoadedPackage))
				{
					continue;
				}
				VisitedPackages.Add(LoadedPackage);
				FAffectedAsset Entry;
				Entry.AssetPath = LoadedPath;
				Entry.Kind = TEXT("struct");
				Result.Add(Entry);
				Queue.Add(LoadedPath);
			}
			for (TObjectIterator<UBlueprint> It; It; ++It)
			{
				UBlueprint* LoadedBlueprint = *It;
				if (!IsValid(LoadedBlueprint) || LoadedBlueprint == CurrentObject
					|| LoadedBlueprint->GetOutermost() == nullptr || !LoadedBlueprint->GetOutermost()->IsDirty())
				{
					continue;
				}
				if (!BlueprintReferencesObject(LoadedBlueprint, CurrentObject))
				{
					continue;
				}
				const FString LoadedPath = LoadedBlueprint->GetPathName();
				const FString LoadedPackage = FPackageName::ObjectPathToPackageName(LoadedPath);
				if (VisitedPackages.Contains(LoadedPackage))
				{
					continue;
				}
				VisitedPackages.Add(LoadedPackage);
				FAffectedAsset Entry;
				Entry.AssetPath = LoadedPath;
				Entry.Kind = TEXT("blueprint");
				Result.Add(Entry);
				Queue.Add(LoadedPath);
				AddLoadedDataAssetInstances(LoadedBlueprint);
			}
			for (TObjectIterator<UDataTable> It; It; ++It)
			{
				UDataTable* LoadedTable = *It;
				if (!IsValid(LoadedTable) || LoadedTable->GetOutermost() == nullptr
					|| LoadedTable->GetOutermost() == GetTransientPackage())
				{
					continue;
				}
				const UScriptStruct* RowStruct = LoadedTable->GetRowStruct();
				if (RowStruct == nullptr || !StructReferencesObject(RowStruct, CurrentObject))
				{
					continue;
				}
				const FString LoadedPath = LoadedTable->GetPathName();
				const FString LoadedPackage = FPackageName::ObjectPathToPackageName(LoadedPath);
				if (VisitedPackages.Contains(LoadedPackage))
				{
					continue;
				}
				VisitedPackages.Add(LoadedPackage);
				FAffectedAsset Entry;
				Entry.AssetPath = LoadedPath;
				Entry.Kind = TEXT("datatable");
				Entry.bRowStruct = static_cast<const UObject*>(RowStruct) == CurrentObject;
				Result.Add(Entry);
			}
		};

		AddLoadedReferencers(UserTypePath);

		int32 Guard = 0;
		while (Queue.Num() > 0 && Guard++ < 512)
		{
			const FString Current = Queue[0];
			Queue.RemoveAt(0);
			AddLoadedReferencers(Current);
			const TArray<FCortexDataTypeReplacementAsset> Direct = FCortexDataTypeReplacementOps::FindAffectedAssets(Current);
			for (const FCortexDataTypeReplacementAsset& Asset : Direct)
			{
				if (Asset.Path.IsEmpty())
				{
					continue;
				}
				const FString PackageName = FPackageName::ObjectPathToPackageName(Asset.Path);
				if (VisitedPackages.Contains(PackageName))
				{
					continue;
				}
				VisitedPackages.Add(PackageName);
				FAffectedAsset Entry;
				Entry.AssetPath = Asset.Path;
				Entry.Kind = Asset.Kind;
				Entry.bRowStruct = Asset.bRowStruct;
				Result.Add(Entry);
				if (Asset.Kind == TEXT("struct") || Asset.Kind == TEXT("enum"))
				{
					Queue.Add(Asset.Path);
				}
				else if (Asset.Kind == TEXT("blueprint"))
				{
					// Instances of a Blueprint DataAsset subclass that uses the type are affected even
					// though their package dependency points at the Blueprint class package.
					if (UBlueprint* Blueprint = Cast<UBlueprint>(LoadAssetObjectForScan(Asset.Path)))
					{
						AddLoadedDataAssetInstances(Blueprint);
						UClass* GeneratedClass = Blueprint->GeneratedClass ? Blueprint->GeneratedClass.Get() : nullptr;
						if (GeneratedClass != nullptr && GeneratedClass->IsChildOf(UDataAsset::StaticClass()))
						{
							FARFilter InstanceFilter;
							InstanceFilter.ClassPaths.Add(GeneratedClass->GetClassPathName());
							InstanceFilter.bRecursiveClasses = true;
							TArray<FAssetData> Instances;
							IAssetRegistry::GetChecked().GetAssets(InstanceFilter, Instances);
							for (const FAssetData& Instance : Instances)
							{
								const FString InstancePath = Instance.GetObjectPathString();
								const FString InstancePackage = FPackageName::ObjectPathToPackageName(InstancePath);
								if (VisitedPackages.Contains(InstancePackage))
								{
									continue;
								}
								VisitedPackages.Add(InstancePackage);
								FAffectedAsset InstanceEntry;
								InstanceEntry.AssetPath = InstancePath;
								InstanceEntry.Kind = TEXT("data_asset");
								Result.Add(InstanceEntry);
							}
						}
					}
				}
			}
		}

		Result.Sort([](const FAffectedAsset& A, const FAffectedAsset& B)
		{
			return A.AssetPath.Compare(B.AssetPath, ESearchCase::CaseSensitive) < 0;
		});
		return Result;
	}

	TArray<TSharedPtr<FJsonValue>> AffectedAssetsToJson(const TArray<FAffectedAsset>& Assets)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		Out.Reserve(Assets.Num());
		for (const FAffectedAsset& Asset : Assets)
		{
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("asset_path"), Asset.AssetPath);
			Entry->SetStringField(TEXT("kind"), Asset.Kind);
			Entry->SetBoolField(TEXT("row_struct"), Asset.bRowStruct);
			Out.Add(MakeShared<FJsonValueObject>(Entry));
		}
		return Out;
	}

	UObject* LoadAssetObjectForScan(const FString& ObjectPath)
	{
		if (ObjectPath.IsEmpty())
		{
			return nullptr;
		}
		const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
		if (!FPackageName::IsValidLongPackageName(PackageName))
		{
			return nullptr;
		}
		if (FindPackage(nullptr, *PackageName) == nullptr && !FPackageName::DoesPackageExist(PackageName))
		{
			return nullptr;
		}
		return LoadObject<UObject>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}

	FString BlueprintStatusToString(const EBlueprintStatus Status)
	{
		switch (Status)
		{
		case BS_UpToDate:
			return TEXT("up_to_date");
		case BS_UpToDateWithWarnings:
			return TEXT("up_to_date_with_warnings");
		case BS_Dirty:
			return TEXT("dirty");
		case BS_Error:
			return TEXT("error");
		case BS_BeingCreated:
			return TEXT("being_created");
		default:
			return TEXT("unknown");
		}
	}

	void RefreshDependents(
		const TArray<FAffectedAsset>& AffectedAssets,
		TArray<TSharedPtr<FJsonValue>>& OutDependents,
		TArray<TSharedPtr<FJsonValue>>& OutStale)
	{
		TArray<FString> StalePaths;
		for (const FAffectedAsset& Asset : AffectedAssets)
		{
			if (Asset.Kind != TEXT("blueprint"))
			{
				continue;
			}

			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("asset_path"), Asset.AssetPath);
			Entry->SetStringField(TEXT("kind"), TEXT("blueprint"));

			UBlueprint* Blueprint = Cast<UBlueprint>(LoadAssetObjectForScan(Asset.AssetPath));
			if (Blueprint == nullptr)
			{
				Entry->SetBoolField(TEXT("compiled"), false);
				Entry->SetStringField(TEXT("status"), TEXT("load_failed"));
				Entry->SetNumberField(TEXT("error_count"), 1);
				Entry->SetNumberField(TEXT("warning_count"), 0);
				TArray<TSharedPtr<FJsonValue>> Errors;
				Errors.Add(MakeShared<FJsonValueString>(TEXT("Failed to load Blueprint")));
				Entry->SetArrayField(TEXT("errors"), Errors);
				Entry->SetArrayField(TEXT("warnings"), TArray<TSharedPtr<FJsonValue>>());
				OutDependents.Add(MakeShared<FJsonValueObject>(Entry));
				StalePaths.Add(Asset.AssetPath);
				continue;
			}

			FCompilerResultsLog CompilerResults;
			CompilerResults.bSilentMode = true;
			CompilerResults.bAnnotateMentionedNodes = false;
			FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::SkipSave, &CompilerResults);

			TArray<FString> Errors;
			TArray<FString> Warnings;
			for (const TSharedRef<FTokenizedMessage>& Message : CompilerResults.Messages)
			{
				const EMessageSeverity::Type Severity = Message->GetSeverity();
				const FString Text = Message->ToText().ToString();
				if (Severity == EMessageSeverity::Error && Errors.Num() < MaxDependentsDiagnostics)
				{
					Errors.Add(Text);
				}
				else if (Severity == EMessageSeverity::Warning && Warnings.Num() < MaxDependentsDiagnostics)
				{
					Warnings.Add(Text);
				}
			}

			const int32 ErrorCount = CompilerResults.NumErrors;
			const int32 WarningCount = CompilerResults.NumWarnings;
			const FString Status = BlueprintStatusToString(Blueprint->Status.GetValue());
			const bool bCompiled = (Blueprint->Status == BS_UpToDate || Blueprint->Status == BS_UpToDateWithWarnings) && ErrorCount == 0;

			Entry->SetBoolField(TEXT("compiled"), bCompiled);
			Entry->SetStringField(TEXT("status"), Status);
			Entry->SetNumberField(TEXT("error_count"), ErrorCount);
			Entry->SetNumberField(TEXT("warning_count"), WarningCount);
			Entry->SetArrayField(TEXT("errors"), StringsToJsonValues(Errors));
			Entry->SetArrayField(TEXT("warnings"), StringsToJsonValues(Warnings));
			OutDependents.Add(MakeShared<FJsonValueObject>(Entry));
			if (!bCompiled)
			{
				StalePaths.Add(Asset.AssetPath);
			}
		}

		StalePaths.Sort();
		OutStale = StringsToJsonValues(StalePaths);
	}

	// -----------------------------------------------------------------------
	// Reflected enum value scanning / rewriting
	// -----------------------------------------------------------------------

	using FEnumPropertyVisitor = TFunctionRef<void(const FProperty* Property, void* ValuePtr, int64 Value, const FString& Path, bool bHashedKey)>;

	void VisitEnumProperties(
		const FProperty* Property,
		void* ValuePtr,
		const UEnum* TargetEnum,
		const FString& Path,
		const FEnumPropertyVisitor& OnEnum,
		const bool bHashedKey = false)
	{
		if (Property == nullptr || ValuePtr == nullptr)
		{
			return;
		}
		if (const FByteProperty* ByteProp = CastField<FByteProperty>(Property))
		{
			if (ByteProp->GetIntPropertyEnum() == TargetEnum)
			{
				const int64 Value = static_cast<int64>(ByteProp->GetUnsignedIntPropertyValue(ValuePtr));
				OnEnum(Property, ValuePtr, Value, Path, bHashedKey);
			}
			return;
		}
		if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Property))
		{
			if (EnumProp->GetEnum() == TargetEnum)
			{
				const FNumericProperty* Underlying = EnumProp->GetUnderlyingProperty();
				const int64 Value = Underlying ? Underlying->GetSignedIntPropertyValue(ValuePtr) : 0;
				OnEnum(Property, ValuePtr, Value, Path, bHashedKey);
			}
			return;
		}
		if (const FStructProperty* StructProp = CastField<FStructProperty>(Property))
		{
			if (StructProp->Struct == nullptr)
			{
				return;
			}
			for (TFieldIterator<FProperty> It(StructProp->Struct, EFieldIteratorFlags::ExcludeSuper); It; ++It)
			{
				FProperty* Child = *It;
				if (Child == nullptr)
				{
					continue;
				}
				const FString ChildPath = Path.IsEmpty() ? Child->GetName() : FString::Printf(TEXT("%s.%s"), *Path, *Child->GetName());
				VisitEnumProperties(Child, Child->ContainerPtrToValuePtr<void>(ValuePtr), TargetEnum, ChildPath, OnEnum, bHashedKey);
			}
			return;
		}
		if (const FArrayProperty* ArrayProp = CastField<FArrayProperty>(Property))
		{
			if (ArrayProp->Inner == nullptr)
			{
				return;
			}
			FScriptArrayHelper Helper(ArrayProp, ValuePtr);
			for (int32 Index = 0; Index < Helper.Num(); ++Index)
			{
				const FString ChildPath = FString::Printf(TEXT("%s[%d]"), *Path, Index);
				VisitEnumProperties(ArrayProp->Inner, Helper.GetRawPtr(Index), TargetEnum, ChildPath, OnEnum, bHashedKey);
			}
			return;
		}
		if (const FSetProperty* SetProp = CastField<FSetProperty>(Property))
		{
			if (SetProp->ElementProp == nullptr)
			{
				return;
			}
			FScriptSetHelper Helper(SetProp, ValuePtr);
			for (int32 Index = 0; Index < Helper.GetMaxIndex(); ++Index)
			{
				if (!Helper.IsValidIndex(Index))
				{
					continue;
				}
				const FString ChildPath = FString::Printf(TEXT("%s[%d]"), *Path, Index);
				VisitEnumProperties(SetProp->ElementProp, Helper.GetElementPtr(Index), TargetEnum, ChildPath, OnEnum, true);
			}
			return;
		}
		if (const FMapProperty* MapProp = CastField<FMapProperty>(Property))
		{
			if (MapProp->KeyProp == nullptr || MapProp->ValueProp == nullptr)
			{
				return;
			}
			FScriptMapHelper Helper(MapProp, ValuePtr);
			for (int32 Index = 0; Index < Helper.GetMaxIndex(); ++Index)
			{
				if (!Helper.IsValidIndex(Index))
				{
					continue;
				}
				const FString KeyPath = FString::Printf(TEXT("%s[%d].Key"), *Path, Index);
				const FString ValuePath = FString::Printf(TEXT("%s[%d].Value"), *Path, Index);
				VisitEnumProperties(MapProp->KeyProp, Helper.GetKeyPtr(Index), TargetEnum, KeyPath, OnEnum, true);
				VisitEnumProperties(MapProp->ValueProp, Helper.GetValuePtr(Index), TargetEnum, ValuePath, OnEnum, bHashedKey);
			}
			return;
		}
	}

	struct FEnumUsage
	{
		FString AssetPath;
		FString Kind;
		FString Category;
		int64 Value = 0;
		FString Variable;
		FString Graph;
		FString NodeClass;
		FString Pin;
		FString RowName;
		FString Property;
	};

	TSharedPtr<FJsonObject> EnumUsageToJson(const FEnumUsage& Usage)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("asset_path"), Usage.AssetPath);
		Entry->SetStringField(TEXT("kind"), Usage.Kind);
		Entry->SetStringField(TEXT("category"), Usage.Category);
		Entry->SetNumberField(TEXT("value"), static_cast<double>(Usage.Value));
		if (!Usage.Variable.IsEmpty())
		{
			Entry->SetStringField(TEXT("variable"), Usage.Variable);
		}
		if (!Usage.Graph.IsEmpty())
		{
			Entry->SetStringField(TEXT("graph"), Usage.Graph);
		}
		if (!Usage.NodeClass.IsEmpty())
		{
			Entry->SetStringField(TEXT("node_class"), Usage.NodeClass);
		}
		if (!Usage.Pin.IsEmpty())
		{
			Entry->SetStringField(TEXT("pin"), Usage.Pin);
		}
		if (!Usage.RowName.IsEmpty())
		{
			Entry->SetStringField(TEXT("row_name"), Usage.RowName);
		}
		if (!Usage.Property.IsEmpty())
		{
			Entry->SetStringField(TEXT("property"), Usage.Property);
		}
		return Entry;
	}

	void AppendUsageJson(const FEnumUsage& Usage, TArray<TSharedPtr<FJsonValue>>& Out, TArray<FString>& OutSortKeys)
	{
		TSharedPtr<FJsonObject> Json = EnumUsageToJson(Usage);
		Out.Add(MakeShared<FJsonValueObject>(Json));
		OutSortKeys.Add(FString::Printf(
			TEXT("%s\n%s\n%s\n%lld\n%s\n%s\n%s\n%s\n%s\n%s"),
			*Usage.AssetPath, *Usage.Kind, *Usage.Category, static_cast<long long>(Usage.Value),
			*Usage.Variable, *Usage.Graph, *Usage.Pin, *Usage.RowName, *Usage.Property, *Usage.NodeClass));
	}

	void ScanPropertyForEnumUsages(
		const FProperty* Property,
		void* ValuePtr,
		const UEnum* TargetEnum,
		const FString& PropertyPath,
		const FString& AssetPath,
		const FString& Kind,
		const FString& RowName,
		TArray<FEnumUsage>& Out)
	{
		const auto Visitor = [&](const FProperty* /*Property*/, void* /*ValuePtr*/, const int64 Value, const FString& Path, const bool /*bHashedKey*/)
		{
			FEnumUsage Usage;
			Usage.AssetPath = AssetPath;
			Usage.Kind = Kind;
			Usage.Category = (Kind == TEXT("datatable"))
				? TEXT("datatable_row")
				: (Kind == TEXT("struct") ? TEXT("struct_default") : TEXT("data_asset_property"));
			Usage.Value = Value;
			Usage.RowName = RowName;
			Usage.Property = Path;
			Out.Add(Usage);
		};
		VisitEnumProperties(Property, ValuePtr, TargetEnum, PropertyPath, Visitor);
	}

	void CollectEnumUsages(
		const UEnum* TargetEnum,
		const TArray<FAffectedAsset>& AffectedAssets,
		TArray<FEnumUsage>& OutUsages)
	{
		OutUsages.Reset();
		if (TargetEnum == nullptr)
		{
			return;
		}

		for (const FAffectedAsset& Asset : AffectedAssets)
		{
			if (Asset.Kind == TEXT("blueprint"))
			{
				UBlueprint* Blueprint = Cast<UBlueprint>(LoadAssetObjectForScan(Asset.AssetPath));
				if (Blueprint == nullptr)
				{
					continue;
				}

				// Compiled defaults live on the GeneratedClass (or Skeleton) CDO. Walk every reflected
				// property, including nested structs and inherited properties, so a struct member default
				// does not hide a usage. Uncompiled defaults remain token strings on the variable.
				UClass* OwningClass = Blueprint->GeneratedClass ? Blueprint->GeneratedClass.Get() : Blueprint->SkeletonGeneratedClass.Get();
				if (OwningClass != nullptr)
				{
					if (UObject* CDO = OwningClass->GetDefaultObject())
					{
						for (TFieldIterator<FProperty> It(OwningClass, EFieldIteratorFlags::IncludeSuper); It; ++It)
						{
							FProperty* Property = *It;
							if (Property == nullptr)
							{
								continue;
							}
							const FString PropertyName = Property->GetName();
							const auto Visitor = [&](const FProperty* /*Property*/, void* /*ValuePtr*/, const int64 Value, const FString& /*Path*/, const bool /*bHashedKey*/)
							{
								FEnumUsage Usage;
								Usage.AssetPath = Asset.AssetPath;
								Usage.Kind = TEXT("blueprint");
								Usage.Category = TEXT("blueprint_variable");
								Usage.Value = Value;
								Usage.Variable = PropertyName;
								OutUsages.Add(Usage);
							};
							VisitEnumProperties(Property, Property->ContainerPtrToValuePtr<void>(CDO), TargetEnum, PropertyName, Visitor);
						}
					}
				}

				for (const FBPVariableDescription& Variable : Blueprint->NewVariables)
				{
					if (!Variable.DefaultValue.IsEmpty())
					{
						const int32 Index = TargetEnum->GetIndexByNameString(Variable.DefaultValue);
						if (Index != INDEX_NONE)
						{
							const int64 Value = TargetEnum->GetValueByIndex(Index);
							FEnumUsage Usage;
							Usage.AssetPath = Asset.AssetPath;
							Usage.Kind = TEXT("blueprint");
							Usage.Category = TEXT("blueprint_variable");
							Usage.Value = Value;
							Usage.Variable = Variable.VarName.ToString();
							OutUsages.Add(Usage);
						}
					}
				}

				TArray<UEdGraph*> Graphs;
				Blueprint->GetAllGraphs(Graphs);
				for (UEdGraph* Graph : Graphs)
				{
					if (Graph == nullptr)
					{
						continue;
					}
					for (UEdGraphNode* Node : Graph->Nodes)
					{
						if (Node == nullptr)
						{
							continue;
						}
						if (const UK2Node_SwitchEnum* SwitchNode = Cast<UK2Node_SwitchEnum>(Node))
						{
							if (SwitchNode->GetEnum() == TargetEnum)
							{
								for (const UEdGraphPin* Pin : SwitchNode->Pins)
								{
									if (Pin == nullptr)
									{
										continue;
									}
									const int32 Index = TargetEnum->GetIndexByNameString(Pin->PinName.ToString());
									if (Index != INDEX_NONE)
									{
										FEnumUsage Usage;
										Usage.AssetPath = Asset.AssetPath;
										Usage.Kind = TEXT("blueprint");
										Usage.Category = TEXT("switch_enum_pin");
										Usage.Value = TargetEnum->GetValueByIndex(Index);
										Usage.Graph = Graph->GetName();
										Usage.NodeClass = Node->GetClass()->GetName();
										Usage.Pin = Pin->PinName.ToString();
										OutUsages.Add(Usage);
									}
								}
							}
						}

						for (const UEdGraphPin* Pin : Node->Pins)
						{
							if (Pin == nullptr || Pin->DefaultValue.IsEmpty() || !PinTypeReferencesEnum(Pin->PinType, TargetEnum))
							{
								continue;
							}
							const int32 Index = TargetEnum->GetIndexByNameString(Pin->DefaultValue);
							if (Index != INDEX_NONE)
							{
								FEnumUsage Usage;
								Usage.AssetPath = Asset.AssetPath;
								Usage.Kind = TEXT("blueprint");
								Usage.Category = TEXT("blueprint_pin");
								Usage.Value = TargetEnum->GetValueByIndex(Index);
								Usage.Graph = Graph->GetName();
								Usage.NodeClass = Node->GetClass()->GetName();
								Usage.Pin = Pin->PinName.ToString();
								OutUsages.Add(Usage);
							}
						}
					}
				}
			}
			else if (Asset.Kind == TEXT("datatable"))
			{
				UDataTable* Table = Cast<UDataTable>(LoadAssetObjectForScan(Asset.AssetPath));
				if (Table == nullptr || Table->GetRowStruct() == nullptr)
				{
					continue;
				}
				for (const TPair<FName, uint8*>& Row : Table->GetRowMap())
				{
					if (Row.Value == nullptr)
					{
						continue;
					}
					const auto Visitor = [&](const FProperty* /*Property*/, void* /*ValuePtr*/, const int64 Value, const FString& Path, const bool /*bHashedKey*/)
					{
						FEnumUsage Usage;
						Usage.AssetPath = Asset.AssetPath;
						Usage.Kind = TEXT("datatable");
						Usage.Category = TEXT("datatable_row");
						Usage.Value = Value;
						Usage.RowName = Row.Key.ToString();
						Usage.Property = Path;
						OutUsages.Add(Usage);
					};
					for (TFieldIterator<FProperty> It(Table->GetRowStruct(), EFieldIteratorFlags::ExcludeSuper); It; ++It)
					{
						FProperty* Property = *It;
						if (Property == nullptr)
						{
							continue;
						}
						VisitEnumProperties(Property, Property->ContainerPtrToValuePtr<void>(Row.Value), TargetEnum, Property->GetName(), Visitor);
					}
				}
			}
			else if (Asset.Kind == TEXT("struct"))
			{
				UUserDefinedStruct* StructAsset = Cast<UUserDefinedStruct>(LoadAssetObjectForScan(Asset.AssetPath));
				if (StructAsset == nullptr || StructAsset->Status != UDSS_UpToDate)
				{
					continue;
				}
				const uint8* DefaultData = StructAsset->GetDefaultInstance();
				if (DefaultData == nullptr)
				{
					continue;
				}
				for (TFieldIterator<FProperty> It(StructAsset, EFieldIteratorFlags::ExcludeSuper); It; ++It)
				{
					FProperty* Property = *It;
					if (Property == nullptr)
					{
						continue;
					}
					ScanPropertyForEnumUsages(
						Property,
						Property->ContainerPtrToValuePtr<void>(const_cast<uint8*>(DefaultData)),
						TargetEnum,
						Property->GetName(),
						Asset.AssetPath,
						TEXT("struct"),
						FString(),
						OutUsages);
				}
			}
			else if (Asset.Kind == TEXT("data_asset"))
			{
				UObject* AssetObject = LoadAssetObjectForScan(Asset.AssetPath);
				if (AssetObject == nullptr)
				{
					continue;
				}
				for (TFieldIterator<FProperty> It(AssetObject->GetClass(), EFieldIteratorFlags::IncludeSuper); It; ++It)
				{
					FProperty* Property = *It;
					if (Property == nullptr)
					{
						continue;
					}
					if (CastField<FObjectPropertyBase>(Property) != nullptr)
					{
						continue;
					}
					ScanPropertyForEnumUsages(
						Property,
						Property->ContainerPtrToValuePtr<void>(AssetObject),
						TargetEnum,
						Property->GetName(),
						Asset.AssetPath,
						TEXT("data_asset"),
						FString(),
						OutUsages);
				}
			}
		}

		OutUsages.Sort([](const FEnumUsage& A, const FEnumUsage& B)
		{
			return FString::Printf(
				TEXT("%s|%s|%s|%lld|%s|%s|%s|%s|%s|%s"),
				*A.AssetPath, *A.Category, *A.Kind, static_cast<long long>(A.Value),
				*A.Variable, *A.Graph, *A.Pin, *A.RowName, *A.Property, *A.NodeClass)
				.Compare(FString::Printf(
					TEXT("%s|%s|%s|%lld|%s|%s|%s|%s|%s|%s"),
					*B.AssetPath, *B.Category, *B.Kind, static_cast<long long>(B.Value),
					*B.Variable, *B.Graph, *B.Pin, *B.RowName, *B.Property, *B.NodeClass)) < 0;
		});
		// Collapse duplicate entries (e.g. a compiled CDO value plus a lingering default string).
		for (int32 Index = OutUsages.Num() - 1; Index > 0; --Index)
		{
			const FEnumUsage& A = OutUsages[Index - 1];
			const FEnumUsage& B = OutUsages[Index];
			if (A.AssetPath == B.AssetPath && A.Kind == B.Kind && A.Category == B.Category && A.Value == B.Value
				&& A.Variable == B.Variable && A.Graph == B.Graph && A.Pin == B.Pin
				&& A.RowName == B.RowName && A.Property == B.Property && A.NodeClass == B.NodeClass)
			{
				OutUsages.RemoveAt(Index);
			}
		}
	}

	// -----------------------------------------------------------------------
	// Enum value model / validation / application
	// -----------------------------------------------------------------------

	struct FEnumValueSpec
	{
		FString Name;
		FString DisplayName;
		bool bHasDisplayName = false;
	};

	bool ParseEnumValueSpecs(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		const bool bAllowStrings,
		TArray<FEnumValueSpec>& OutSpecs,
		FCortexCommandResult& OutError)
	{
		OutSpecs.Reset();
		if (!Params.IsValid() || !Params->HasField(FieldName))
		{
			return true;
		}
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Params->TryGetArrayField(FieldName, Values) || Values == nullptr)
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' must be an array of enum value objects"), FieldName));
			return false;
		}
		const TArray<FString> AllowedKeys = { TEXT("name"), TEXT("display_name") };
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			if (!Value.IsValid())
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' contains an empty value"), FieldName));
				return false;
			}
			if (bAllowStrings && Value->Type == EJson::String)
			{
				FEnumValueSpec Spec;
				Spec.Name = Value->AsString();
				if (Spec.Name.IsEmpty())
				{
					OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' value names cannot be empty"), FieldName));
					return false;
				}
				OutSpecs.Add(MoveTemp(Spec));
				continue;
			}
			if (Value->Type != EJson::Object)
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' entries must be {name, display_name?} objects"), FieldName));
				return false;
			}
			const TSharedPtr<FJsonObject> Object = Value->AsObject();
			if (!CheckNoUnknownObjectKeys(Object, AllowedKeys, FString::Printf(TEXT("Parameter '%s' entry"), FieldName), OutError))
			{
				return false;
			}
			FEnumValueSpec Spec;
			if (!TryReadJsonString(Object, TEXT("name"), Spec.Name) || Spec.Name.IsEmpty())
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' entries require a non-empty 'name'"), FieldName));
				return false;
			}
			if (Object->HasField(TEXT("display_name")))
			{
				if (!TryReadJsonString(Object, TEXT("display_name"), Spec.DisplayName) || Spec.DisplayName.TrimStartAndEnd().IsEmpty())
				{
					OutError = MakeInvalidField(FString::Printf(TEXT("Parameter '%s' value '%s' display_name must be a non-empty string"), FieldName, *Spec.Name));
					return false;
				}
				Spec.bHasDisplayName = true;
			}
			OutSpecs.Add(MoveTemp(Spec));
		}
		return true;
	}

	bool ValidateEnumTokenName(const FString& Name, FString& OutError)
	{
		if (Name.IsEmpty())
		{
			OutError = TEXT("Enum value name cannot be empty");
			return false;
		}
		if (!FName::IsValidXName(Name, INVALID_OBJECTNAME_CHARACTERS))
		{
			OutError = FString::Printf(TEXT("Invalid enum value name '%s': use letters, digits and underscores (no spaces or punctuation)"), *Name);
			return false;
		}
		if (Name.Len() >= NAME_SIZE)
		{
			OutError = FString::Printf(TEXT("Enum value name '%s' is too long: maximum %d characters"), *Name, NAME_SIZE - 1);
			return false;
		}
		return true;
	}

	bool ValidateNewEnumAssetNameLength(const FString& AssetName, FString& OutError)
	{
		if (AssetName.Len() >= NAME_SIZE)
		{
			OutError = FString::Printf(TEXT("Enum asset name '%s' is too long: maximum %d characters"), *AssetName, NAME_SIZE - 1);
			return false;
		}
		const FString InitialSentinelFullName = FString::Printf(TEXT("%s::%s_MAX"), *AssetName, *AssetName);
		if (InitialSentinelFullName.Len() >= NAME_SIZE)
		{
			OutError = FString::Printf(
				TEXT("Enum asset name '%s' is too long: maximum %d characters for the generated _MAX sentinel"),
				*AssetName, (NAME_SIZE - 7) / 2);
			return false;
		}
		return true;
	}

	bool ValidateEnumTokenLength(const UUserDefinedEnum* Enum, const FString& Token, FString& OutError)
	{
		if (Enum == nullptr)
		{
			return true;
		}
		const FString FullName = Enum->GenerateFullEnumName(*Token);
		if (FullName.Len() >= NAME_SIZE)
		{
			OutError = FString::Printf(
				TEXT("Enum value name '%s' is too long for enum '%s': maximum %d characters"),
				*Token, *Enum->GetName(), NAME_SIZE - 1 - (Enum->GetName().Len() + 2));
			return false;
		}
		return true;
	}

	bool ValidateEnumDisplayName(const FString& DisplayName, FString& OutError)
	{
		if (DisplayName.IsEmpty() || DisplayName.TrimStartAndEnd().IsEmpty() || DisplayName == TEXT("(INVALID)"))
		{
			OutError = FString::Printf(TEXT("Invalid enum display name '%s'"), *DisplayName);
			return false;
		}
		return true;
	}

	int32 UserTypeEnumValueCount(const UEnum* Enum)
	{
		int32 Count = Enum ? Enum->NumEnums() : 0;
		if (Count > 0 && Enum->GetNameStringByIndex(Count - 1).EndsWith(TEXT("_MAX")))
		{
			--Count;
		}
		return Count;
	}

	TArray<TSharedPtr<FJsonValue>> EnumValuesToJson(const UEnum* Enum)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		if (Enum == nullptr)
		{
			return Out;
		}
		const int32 Count = UserTypeEnumValueCount(Enum);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("name"), Enum->GetNameStringByIndex(Index));
			Entry->SetStringField(TEXT("display_name"), Enum->GetDisplayNameTextByIndex(Index).ToString());
			Entry->SetNumberField(TEXT("value"), static_cast<double>(Enum->GetValueByIndex(Index)));
			Entry->SetBoolField(TEXT("hidden"), Enum->HasMetaData(TEXT("Hidden"), Index));
			Out.Add(MakeShared<FJsonValueObject>(Entry));
		}
		return Out;
	}

	bool ApplyEnumDisplayNames(
		UUserDefinedEnum* Enum,
		const TArray<TPair<int32, FString>>& DesiredDisplays,
		FCortexCommandResult& OutError)
	{
		if (Enum == nullptr)
		{
			OutError = MakeInvalidOperation(TEXT("No enum asset to apply display names to"));
			return false;
		}
		const int32 Count = UserTypeEnumValueCount(Enum);
		const int32 AllCount = Enum->NumEnums();
		TArray<FString> Current;
		Current.Reserve(AllCount);
		for (int32 Index = 0; Index < AllCount; ++Index)
		{
			Current.Add(Enum->GetDisplayNameTextByIndex(Index).ToString());
		}
		TArray<FString> Final = Current;
		for (const TPair<int32, FString>& Pair : DesiredDisplays)
		{
			if (Pair.Key < 0 || Pair.Key >= Count)
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Enum value index %d is out of range"), Pair.Key));
				return false;
			}
			FString DisplayError;
			if (!ValidateEnumDisplayName(Pair.Value, DisplayError))
			{
				OutError = MakeInvalidField(DisplayError);
				return false;
			}
			Final[Pair.Key] = Pair.Value;
		}
		TSet<FString> Seen;
		for (const FString& Display : Final)
		{
			const FString Lower = Display.ToLower();
			if (Seen.Contains(Lower))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Enum display name '%s' already exists"), *Display));
				return false;
			}
			Seen.Add(Lower);
		}

		TArray<int32> Pending;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			if (!Current[Index].Equals(Final[Index], ESearchCase::CaseSensitive))
			{
				Pending.Add(Index);
			}
		}
		while (Pending.Num() > 0)
		{
			bool bApplied = false;
			for (int32 PendingIndex = 0; PendingIndex < Pending.Num(); ++PendingIndex)
			{
				const int32 Index = Pending[PendingIndex];
				const FString& Desired = Final[Index];
				bool bBlocked = false;
				for (int32 Other = 0; Other < AllCount; ++Other)
				{
					if (Other != Index && Current[Other].Equals(Desired, ESearchCase::IgnoreCase))
					{
						bBlocked = true;
						break;
					}
				}
				if (bBlocked)
				{
					continue;
				}
				if (!FEnumEditorUtils::SetEnumeratorDisplayName(Enum, Index, FText::FromString(Desired)))
				{
					OutError = MakeInvalidField(FString::Printf(TEXT("Failed to set enum display name '%s'"), *Desired));
					return false;
				}
				Current[Index] = Desired;
				Pending.RemoveAt(PendingIndex);
				bApplied = true;
				break;
			}
			if (bApplied)
			{
				continue;
			}

			// Break a swap cycle with a unique temporary display name; the final unique names were
			// already validated above, so the temporary name always succeeds and is replaced later.
			const int32 Index = Pending[0];
			FString Temporary;
			do
			{
				Temporary = FString::Printf(TEXT("CortexTemp_%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits));
			}
			while (Current.ContainsByPredicate([&Temporary](const FString& Name) { return Name.Equals(Temporary, ESearchCase::IgnoreCase); })
				|| Final.ContainsByPredicate([&Temporary](const FString& Name) { return Name.Equals(Temporary, ESearchCase::IgnoreCase); }));
			if (!FEnumEditorUtils::SetEnumeratorDisplayName(Enum, Index, FText::FromString(Temporary)))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Failed to stage enum display name for value index %d"), Index));
				return false;
			}
			Current[Index] = Temporary;
		}
		return true;
	}

	FString ComputeUserEnumPrefix(const TArray<FName>& PlannedFullNames, const FString& EnumName)
	{
		FString Prefix;
		if (PlannedFullNames.Num() > 0)
		{
			Prefix = PlannedFullNames[0].ToString();
			for (int32 Index = 1; Index < PlannedFullNames.Num(); ++Index)
			{
				const FString Item = PlannedFullNames[Index].ToString();
				int32 PrefixIdx = 0;
				while (PrefixIdx < Prefix.Len() && PrefixIdx < Item.Len() && Prefix[PrefixIdx] == Item[PrefixIdx])
				{
					++PrefixIdx;
				}
				Prefix.LeftInline(PrefixIdx, EAllowShrinking::No);
			}
			const int32 UnderscoreIdx = Prefix.Find(TEXT("_"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			if (UnderscoreIdx > 0)
			{
				Prefix.LeftInline(UnderscoreIdx, EAllowShrinking::No);
			}
			else
			{
				Prefix.Empty();
			}
		}
		return Prefix.IsEmpty() ? EnumName : Prefix;
	}

	bool ComputeUserEnumSentinelDisplay(
		const UUserDefinedEnum* Enum,
		const TArray<FName>& PlannedFullNames,
		FString& OutDisplay,
		bool& bOutTooLong)
	{
		bOutTooLong = false;
		if (Enum == nullptr)
		{
			return false;
		}
		const FString BasePrefix = ComputeUserEnumPrefix(PlannedFullNames, Enum->GetName());
		TSet<FName> PlannedSet;
		PlannedSet.Reserve(PlannedFullNames.Num());
		for (const FName& Name : PlannedFullNames)
		{
			PlannedSet.Add(Name);
		}
		const FName PackageName = Enum->GetPackage() != nullptr ? Enum->GetPackage()->GetFName() : NAME_None;
		for (int32 TryNum = 0; TryNum < 1024; ++TryNum)
		{
			const FString EnumPrefix = TryNum == 0
				? BasePrefix
				: FString::Printf(TEXT("%s_%d"), *BasePrefix, TryNum - 1);
			const FString MaxFullNameString = Enum->GenerateFullEnumName(*(EnumPrefix + TEXT("_MAX")));
			if (MaxFullNameString.Len() >= NAME_SIZE)
			{
				bOutTooLong = true;
				return false;
			}
			const FName MaxFullName(*MaxFullNameString);
			if (PlannedSet.Contains(MaxFullName))
			{
				continue;
			}
			UEnum* FoundEnum = nullptr;
			if (UEnum::LookupEnumName(PackageName, MaxFullName, EFindFirstObjectOptions::None, &FoundEnum) != INDEX_NONE
				&& FoundEnum != Enum)
			{
				continue;
			}
			FString ShortName = MaxFullNameString;
			const int32 ScopeIndex = ShortName.Find(TEXT("::"), ESearchCase::CaseSensitive);
			if (ScopeIndex != INDEX_NONE)
			{
				ShortName = ShortName.Mid(ScopeIndex + 2);
			}
			OutDisplay = FName::NameToDisplayString(ShortName, false);
			return true;
		}
		return false;
	}

	bool ComputeUserEnumSentinelOrError(
		const UUserDefinedEnum* Enum,
		const TArray<FName>& PlannedFullNames,
		FString& OutDisplay,
		FCortexCommandResult& OutError)
	{
		bool bTooLong = false;
		if (!ComputeUserEnumSentinelDisplay(Enum, PlannedFullNames, OutDisplay, bTooLong))
		{
			OutError = bTooLong
				? MakeInvalidField(TEXT("Generated enum sentinel name exceeds the FName length limit; shorten the enum name or value tokens"))
				: MakeInvalidOperation(TEXT("Unable to generate a unique sentinel name for this enum update"));
			return false;
		}
		return true;
	}

	bool SetEnumValueByte(const FProperty* Property, void* ValuePtr, int64 NewValue);

	struct FReflectedEnumCell
	{
		int64 Value = 0;
		bool bHashedKey = false;
	};

	using FReflectedObjectValues = TMap<FString, FReflectedEnumCell>;
	using FReflectedEnumSnapshot = TMap<FString, FReflectedObjectValues>;
	using FUdsDefaultEnumSnapshot = TMap<FString, FReflectedObjectValues>;

	UObject* ResolveReflectedSnapshotObject(const FString& ObjectPath)
	{
		if (ObjectPath.IsEmpty())
		{
			return nullptr;
		}
		if (ObjectPath.Contains(TEXT(".Default__")))
		{
			const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
			if (FPackageName::IsValidLongPackageName(PackageName))
			{
				const FString AssetPath = FString::Printf(TEXT("%s.%s"), *PackageName, *FPackageName::GetShortName(PackageName));
				if (UBlueprint* Blueprint = Cast<UBlueprint>(LoadAssetObjectForScan(AssetPath)))
				{
					if (Blueprint->GeneratedClass != nullptr)
					{
						return Blueprint->GeneratedClass->GetDefaultObject();
					}
				}
			}
		}
		if (UObject* Existing = FindObject<UObject>(nullptr, *ObjectPath))
		{
			if (IsValid(Existing))
			{
				return Existing;
			}
		}
		return LoadAssetObjectForScan(ObjectPath);
	}

	void CaptureReflectedEnumObject(
		UObject* Object,
		const UEnum* TargetEnum,
		TSet<FString>& CapturedPaths,
		FReflectedEnumSnapshot& OutValues)
	{
		if (!IsValid(Object) || Object == TargetEnum)
		{
			return;
		}
		const FString ObjectPath = Object->GetPathName();
		if (ObjectPath.IsEmpty() || CapturedPaths.Contains(ObjectPath))
		{
			return;
		}
		FReflectedObjectValues Values;
		const auto Visitor = [&](const FProperty* /*Property*/, void* /*ValuePtr*/, const int64 Value, const FString& Path, const bool bHashedKey)
		{
			FReflectedEnumCell Cell;
			Cell.Value = Value;
			Cell.bHashedKey = bHashedKey;
			Values.Add(Path, Cell);
		};
		for (TFieldIterator<FProperty> PropertyIt(Object->GetClass(), EFieldIteratorFlags::IncludeSuper); PropertyIt; ++PropertyIt)
		{
			const FProperty* Property = *PropertyIt;
			if (Property == nullptr)
			{
				continue;
			}
			VisitEnumProperties(Property, Property->ContainerPtrToValuePtr<void>(Object), TargetEnum, Property->GetName(), Visitor);
		}
		if (Values.Num() > 0)
		{
			CapturedPaths.Add(ObjectPath);
			OutValues.Add(ObjectPath, MoveTemp(Values));
		}
	}

	void CaptureReflectedEnumValues(const UEnum* TargetEnum, const TArray<FAffectedAsset>& AffectedAssets, FReflectedEnumSnapshot& OutValues)
	{
		OutValues.Reset();
		if (TargetEnum == nullptr)
		{
			return;
		}
		TSet<FString> CapturedPaths;

		// Include DataAsset instances and Blueprint CDOs from affected assets even when the enum is
		// nested inside containers/structs that the engine's direct-property class discovery misses.
		for (const FAffectedAsset& Asset : AffectedAssets)
		{
			if (Asset.AssetPath.IsEmpty())
			{
				continue;
			}
			if (Asset.Kind == TEXT("blueprint"))
			{
				if (UBlueprint* Blueprint = Cast<UBlueprint>(LoadAssetObjectForScan(Asset.AssetPath)))
				{
					if (Blueprint->GeneratedClass != nullptr)
					{
						CaptureReflectedEnumObject(Blueprint->GeneratedClass->GetDefaultObject(), TargetEnum, CapturedPaths, OutValues);
					}
				}
			}
			else if (Asset.Kind == TEXT("data_asset"))
			{
				CaptureReflectedEnumObject(LoadAssetObjectForScan(Asset.AssetPath), TargetEnum, CapturedPaths, OutValues);
			}
		}

		TSet<UClass*> ClassesToCheck;
		for (TPropertyIterator<FByteProperty> It; It; ++It)
		{
			const FByteProperty* Property = *It;
			if (Property != nullptr && Property->GetIntPropertyEnum() == TargetEnum)
			{
				if (UClass* OwnerClass = Property->GetOwnerClass())
				{
					ClassesToCheck.Add(OwnerClass);
				}
			}
		}
		for (TPropertyIterator<FEnumProperty> It; It; ++It)
		{
			const FEnumProperty* Property = *It;
			if (Property != nullptr && Property->GetEnum() == TargetEnum)
			{
				if (UClass* OwnerClass = Property->GetOwnerClass())
				{
					ClassesToCheck.Add(OwnerClass);
				}
			}
		}
		if (ClassesToCheck.Num() == 0)
		{
			return;
		}

		// Match BroadcastChanges' object set, including class default objects and loaded instances.
		for (FThreadSafeObjectIterator It; It; ++It)
		{
			UObject* Object = *It;
			if (!IsValid(Object) || Object == TargetEnum)
			{
				continue;
			}
			// The transient skeleton class CDO can share the generated class CDO path; only the
			// generated class (ClassGeneratedBy->GeneratedClass) is the live default object.
			if (const UBlueprintGeneratedClass* ObjectClass = Cast<UBlueprintGeneratedClass>(Object->GetClass()))
			{
				if (const UBlueprint* OwningBlueprint = Cast<UBlueprint>(ObjectClass->ClassGeneratedBy))
				{
					if (OwningBlueprint->GeneratedClass.Get() != ObjectClass)
					{
						continue;
					}
				}
			}
			bool bMatchesClass = false;
			for (UClass* Class : ClassesToCheck)
			{
				if (Class != nullptr && Object->IsA(Class))
				{
					bMatchesClass = true;
					break;
				}
			}
			if (!bMatchesClass)
			{
				continue;
			}
			CaptureReflectedEnumObject(Object, TargetEnum, CapturedPaths, OutValues);
		}
	}

	void RestoreReflectedEnumValues(const UEnum* TargetEnum, const FReflectedEnumSnapshot& Values)
	{
		if (TargetEnum == nullptr)
		{
			return;
		}
		for (const TPair<FString, FReflectedObjectValues>& ObjectEntry : Values)
		{
			UObject* Object = ResolveReflectedSnapshotObject(ObjectEntry.Key);
			if (!IsValid(Object))
			{
				continue;
			}
			bool bChanged = false;
			const auto Visitor = [&](const FProperty* Property, void* ValuePtr, const int64 CurrentValue, const FString& Path, const bool bHashedKey)
			{
				if (bHashedKey)
				{
					return;
				}
				if (const FReflectedEnumCell* Cell = ObjectEntry.Value.Find(Path))
				{
					if (Cell->bHashedKey)
					{
						return;
					}
					if (Cell->Value != CurrentValue && SetEnumValueByte(Property, ValuePtr, Cell->Value))
					{
						bChanged = true;
					}
				}
			};
			for (TFieldIterator<FProperty> PropertyIt(Object->GetClass(), EFieldIteratorFlags::IncludeSuper); PropertyIt; ++PropertyIt)
			{
				const FProperty* Property = *PropertyIt;
				if (Property == nullptr)
				{
					continue;
				}
				VisitEnumProperties(Property, Property->ContainerPtrToValuePtr<void>(Object), TargetEnum, Property->GetName(), Visitor);
			}
			if (bChanged)
			{
				Object->MarkPackageDirty();
			}
		}
	}

	bool ReadDirectEnumValue(const FProperty* Property, const void* ValuePtr, int64& OutValue)
	{
		if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Property))
		{
			if (const FNumericProperty* Underlying = EnumProp->GetUnderlyingProperty())
			{
				OutValue = Underlying->GetSignedIntPropertyValue(const_cast<void*>(ValuePtr));
				return true;
			}
		}
		if (const FByteProperty* ByteProp = CastField<FByteProperty>(Property))
		{
			OutValue = static_cast<int64>(ByteProp->GetUnsignedIntPropertyValue(const_cast<void*>(ValuePtr)));
			return true;
		}
		return false;
	}

	bool SyncUdsDefaultStringsForEnumFields(const UEnum* TargetEnum, UUserDefinedStruct* Struct)
	{
		if (TargetEnum == nullptr || !IsValid(Struct) || Struct->Status != UDSS_UpToDate)
		{
			return false;
		}
		const uint8* DefaultData = Struct->GetDefaultInstance();
		if (DefaultData == nullptr)
		{
			return false;
		}
		bool bChanged = false;
		for (FStructVariableDescription& Var : FStructureEditorUtils::GetVarDesc(Struct))
		{
			const FProperty* Property = FindFProperty<FProperty>(Struct, Var.VarName);
			if (Property == nullptr)
			{
				continue;
			}
			const FByteProperty* ByteProp = CastField<FByteProperty>(Property);
			const FEnumProperty* EnumProp = CastField<FEnumProperty>(Property);
			const bool bDirectEnum = (ByteProp != nullptr && ByteProp->GetIntPropertyEnum() == TargetEnum)
				|| (EnumProp != nullptr && EnumProp->GetEnum() == TargetEnum);
			if (!bDirectEnum)
			{
				continue;
			}
			int64 Value = 0;
			if (!ReadDirectEnumValue(Property, Property->ContainerPtrToValuePtr<void>(const_cast<uint8*>(DefaultData)), Value))
			{
				continue;
			}
			const int32 Index = TargetEnum->GetIndexByValue(Value);
			if (Index == INDEX_NONE)
			{
				continue;
			}
			// PropertyValueToString exports the _MAX sentinel as "(INVALID)", which the editor
			// cannot parse back when a struct default instance is recreated; the full enumerator
			// name is always parseable by UEnum::GetValueByName.
			const FString Token = TargetEnum->GetNameByIndex(Index).ToString();
			if (Var.DefaultValue != Token || Var.CurrentDefaultValue != Token)
			{
				Var.DefaultValue = Token;
				Var.CurrentDefaultValue = Token;
				bChanged = true;
			}
		}
		if (bChanged)
		{
			Struct->MarkPackageDirty();
		}
		return bChanged;
	}

	struct FUserEnumStateSnapshot
	{
		TArray<TPair<FName, int64>> FullNames;
		TMap<FName, FText> DisplayNames;
		FReflectedEnumSnapshot ReflectedValues;
		FUdsDefaultEnumSnapshot UdsDefaults;
	};

	void CaptureUdsDefaultEnumValues(
		const UEnum* TargetEnum,
		const TArray<FAffectedAsset>& AffectedAssets,
		FUdsDefaultEnumSnapshot& OutValues)
	{
		OutValues.Reset();
		if (TargetEnum == nullptr)
		{
			return;
		}
		for (const FAffectedAsset& Asset : AffectedAssets)
		{
			if (Asset.Kind != TEXT("struct"))
			{
				continue;
			}
			UUserDefinedStruct* Struct = Cast<UUserDefinedStruct>(LoadAssetObjectForScan(Asset.AssetPath));
			if (!IsValid(Struct) || Struct->Status != UDSS_UpToDate)
			{
				continue;
			}
			const uint8* DefaultData = Struct->GetDefaultInstance();
			if (DefaultData == nullptr)
			{
				continue;
			}
			FReflectedObjectValues Values;
			const auto Visitor = [&](const FProperty* /*Property*/, void* /*ValuePtr*/, const int64 Value, const FString& Path, const bool bHashedKey)
			{
				FReflectedEnumCell Cell;
				Cell.Value = Value;
				Cell.bHashedKey = bHashedKey;
				Values.Add(Path, Cell);
			};
			for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::ExcludeSuper); It; ++It)
			{
				const FProperty* Property = *It;
				if (Property == nullptr)
				{
					continue;
				}
				VisitEnumProperties(
					Property,
					Property->ContainerPtrToValuePtr<void>(const_cast<uint8*>(DefaultData)),
					TargetEnum,
					Property->GetName(),
					Visitor);
			}
			if (Values.Num() > 0)
			{
				OutValues.Add(Struct->GetPathName(), MoveTemp(Values));
			}
		}
	}

	void RefreshAffectedUdsDefaultStrings(const TArray<FAffectedAsset>& AffectedAssets)
	{
		for (const FAffectedAsset& Asset : AffectedAssets)
		{
			if (Asset.Kind != TEXT("struct"))
			{
				continue;
			}
			UUserDefinedStruct* Struct = Cast<UUserDefinedStruct>(LoadAssetObjectForScan(Asset.AssetPath));
			if (!IsValid(Struct) || Struct->Status != UDSS_UpToDate)
			{
				continue;
			}
			if (UUserDefinedStructEditorData* EditorData = Cast<UUserDefinedStructEditorData>(Struct->EditorData))
			{
				EditorData->RefreshValuesFromDefaultInstance();
			}
		}
	}

	void RestoreUdsDefaultEnumValues(const UEnum* TargetEnum, const FUdsDefaultEnumSnapshot& Values)
	{
		if (TargetEnum == nullptr)
		{
			return;
		}
		for (const TPair<FString, FReflectedObjectValues>& StructEntry : Values)
		{
			UUserDefinedStruct* Struct = Cast<UUserDefinedStruct>(LoadAssetObjectForScan(StructEntry.Key));
			if (!IsValid(Struct) || Struct->Status != UDSS_UpToDate)
			{
				continue;
			}
			uint8* DefaultData = const_cast<uint8*>(Struct->GetDefaultInstance());
			if (DefaultData == nullptr)
			{
				continue;
			}
			bool bChanged = false;
			const auto Visitor = [&](const FProperty* Property, void* ValuePtr, const int64 CurrentValue, const FString& Path, const bool bHashedKey)
			{
				if (bHashedKey)
				{
					return;
				}
				if (const FReflectedEnumCell* Cell = StructEntry.Value.Find(Path))
				{
					if (!Cell->bHashedKey && Cell->Value != CurrentValue && SetEnumValueByte(Property, ValuePtr, Cell->Value))
					{
						bChanged = true;
					}
				}
			};
			for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::ExcludeSuper); It; ++It)
			{
				const FProperty* Property = *It;
				if (Property == nullptr)
				{
					continue;
				}
				VisitEnumProperties(Property, Property->ContainerPtrToValuePtr<void>(DefaultData), TargetEnum, Property->GetName(), Visitor);
			}
			if (bChanged)
			{
				if (UUserDefinedStructEditorData* EditorData = Cast<UUserDefinedStructEditorData>(Struct->EditorData))
				{
					EditorData->RefreshValuesFromDefaultInstance();
				}
			}
			const bool bSynced = SyncUdsDefaultStringsForEnumFields(TargetEnum, Struct);
			if (bChanged || bSynced)
			{
				Struct->MarkPackageDirty();
			}
		}
	}

	FUserEnumStateSnapshot CaptureEnumState(const UUserDefinedEnum* Enum, const TArray<FAffectedAsset>& AffectedAssets)
	{
		FUserEnumStateSnapshot Snapshot;
		if (Enum == nullptr)
		{
			return Snapshot;
		}
		const int32 Count = UserTypeEnumValueCount(Enum);
		Snapshot.FullNames.Reserve(Count);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Snapshot.FullNames.Emplace(Enum->GetNameByIndex(Index), Enum->GetValueByIndex(Index));
		}
		Snapshot.DisplayNames = Enum->DisplayNameMap;
		CaptureReflectedEnumValues(Enum, AffectedAssets, Snapshot.ReflectedValues);
		CaptureUdsDefaultEnumValues(Enum, AffectedAssets, Snapshot.UdsDefaults);
		return Snapshot;
	}

	void RestoreEnumState(UUserDefinedEnum* Enum, const FUserEnumStateSnapshot& State)
	{
		if (Enum == nullptr)
		{
			return;
		}
		TArray<TPair<FName, int64>> Names = State.FullNames;
		Enum->SetEnums(Names, UEnum::ECppForm::Namespaced, UEnum::EUnderlyingType::uint8, EEnumFlags::None, UEnum::EAddMaxKeyIfMissing::Yes);
		Enum->DisplayNameMap = State.DisplayNames;
		FEnumEditorUtils::EnsureAllDisplayNamesExist(Enum);
		FEnumEditorUtils::PostEditUndo(Enum);
		RestoreReflectedEnumValues(Enum, State.ReflectedValues);
		RestoreUdsDefaultEnumValues(Enum, State.UdsDefaults);
		Enum->MarkPackageDirty();
	}

	/**
	 * UEnum transacts its Names through custom Serialize(), which core checks with
	 * check(NumValues == 0) when a transaction reloads it; a standard enum transaction record
	 * asserts on undo. This command change snapshots the enum names/values/display map and
	 * reflected UObject enum values instead.
	 */
	class FCortexUserEnumStateChange : public FCommandChange
	{
	public:
		FCortexUserEnumStateChange(FUserEnumStateSnapshot InBefore, FUserEnumStateSnapshot InAfter)
			: Before(MoveTemp(InBefore))
			, After(MoveTemp(InAfter))
		{
		}

		void Apply(UObject* Object) override
		{
			Restore(Object, After);
		}

		void Revert(UObject* Object) override
		{
			Restore(Object, Before);
		}

		FString ToString() const override
		{
			return TEXT("Cortex user enum state");
		}

	private:
		static void Restore(UObject* Object, const FUserEnumStateSnapshot& State)
		{
			RestoreEnumState(Cast<UUserDefinedEnum>(Object), State);
		}

		FUserEnumStateSnapshot Before;
		FUserEnumStateSnapshot After;
	};

	class FScopedUdsTransactionSuppression
	{
	public:
		explicit FScopedUdsTransactionSuppression(const TArray<FAffectedAsset>& AffectedAssets)
		{
			TSet<UObject*> Seen;
			for (const FAffectedAsset& Asset : AffectedAssets)
			{
				if (Asset.Kind != TEXT("struct"))
				{
					continue;
				}
				UUserDefinedStruct* Struct = Cast<UUserDefinedStruct>(LoadAssetObjectForScan(Asset.AssetPath));
				if (!IsValid(Struct))
				{
					continue;
				}
				Suppress(Struct, Seen);
				if (Struct->EditorData != nullptr)
				{
					Suppress(Struct->EditorData, Seen);
				}
			}
		}

		~FScopedUdsTransactionSuppression()
		{
			for (const TPair<TWeakObjectPtr<UObject>, bool>& Entry : Objects)
			{
				if (UObject* Object = Entry.Key.Get())
				{
					if (Entry.Value)
					{
						Object->SetFlags(RF_Transactional);
					}
				}
			}
		}

		FScopedUdsTransactionSuppression(const FScopedUdsTransactionSuppression&) = delete;
		FScopedUdsTransactionSuppression& operator=(const FScopedUdsTransactionSuppression&) = delete;

	private:
		void Suppress(UObject* Object, TSet<UObject*>& Seen)
		{
			if (Object == nullptr || Seen.Contains(Object))
			{
				return;
			}
			Seen.Add(Object);
			Objects.Emplace(TWeakObjectPtr<UObject>(Object), Object->HasAnyFlags(RF_Transactional));
			Object->ClearFlags(RF_Transactional);
		}

		TArray<TPair<TWeakObjectPtr<UObject>, bool>> Objects;
	};

	class FScopedEnumTransactionSuppression
	{
	public:
		explicit FScopedEnumTransactionSuppression(UEnum* InEnum)
			: Enum(InEnum)
		{
			if (Enum != nullptr)
			{
				bHadTransactional = Enum->HasAnyFlags(RF_Transactional);
				Enum->ClearFlags(RF_Transactional);
			}
		}

		~FScopedEnumTransactionSuppression()
		{
			if (Enum != nullptr && bHadTransactional)
			{
				Enum->SetFlags(RF_Transactional);
			}
		}

		FScopedEnumTransactionSuppression(const FScopedEnumTransactionSuppression&) = delete;
		FScopedEnumTransactionSuppression& operator=(const FScopedEnumTransactionSuppression&) = delete;

	private:
		UEnum* Enum = nullptr;
		bool bHadTransactional = false;
	};

	bool ValidateNewEnumSpecsPre(const TArray<FEnumValueSpec>& Specs, FCortexCommandResult& OutError)
	{
		if (Specs.Num() == 0)
		{
			OutError = MakeInvalidField(TEXT("Parameter 'values' must contain at least one value"));
			return false;
		}
		if (Specs.Num() > MaxUserEnumValues)
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("User-defined enums support at most %d values (got %d)"), MaxUserEnumValues, Specs.Num()));
			return false;
		}
		TSet<FString> SeenTokens;
		TSet<FString> SeenDisplays;
		for (const FEnumValueSpec& Spec : Specs)
		{
			FString NameError;
			if (!ValidateEnumTokenName(Spec.Name, NameError))
			{
				OutError = MakeInvalidField(NameError);
				return false;
			}
			const FString LowerToken = Spec.Name.ToLower();
			if (SeenTokens.Contains(LowerToken))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Duplicate enum value name '%s'"), *Spec.Name));
				return false;
			}
			SeenTokens.Add(LowerToken);
			const FString DisplayName = Spec.bHasDisplayName ? Spec.DisplayName : Spec.Name;
			FString DisplayError;
			if (!ValidateEnumDisplayName(DisplayName, DisplayError))
			{
				OutError = MakeInvalidField(DisplayError);
				return false;
			}
			const FString LowerDisplay = DisplayName.ToLower();
			if (SeenDisplays.Contains(LowerDisplay))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Duplicate enum display name '%s'"), *DisplayName));
				return false;
			}
			SeenDisplays.Add(LowerDisplay);
		}
		return true;
	}

	bool ApplyNewEnumValues(
		UUserDefinedEnum* Enum,
		const TArray<FEnumValueSpec>& Specs,
		FCortexCommandResult& OutError)
	{
		if (!ValidateNewEnumSpecsPre(Specs, OutError))
		{
			return false;
		}

		TArray<TPair<FName, int64>> Names;
		Names.Reserve(Specs.Num());
		TSet<FString> SeenTokens;
		TSet<FString> SeenDisplays;
		for (int32 Index = 0; Index < Specs.Num(); ++Index)
		{
			const FEnumValueSpec& Spec = Specs[Index];
			FString NameError;
			if (!ValidateEnumTokenName(Spec.Name, NameError))
			{
				OutError = MakeInvalidField(NameError);
				return false;
			}
			if (!ValidateEnumTokenLength(Enum, Spec.Name, NameError))
			{
				OutError = MakeInvalidField(NameError);
				return false;
			}
			if (!FEnumEditorUtils::IsProperNameForUserDefinedEnumerator(Enum, Spec.Name))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Invalid enum value name '%s': already in use or not a valid enumerator name"), *Spec.Name));
				return false;
			}
			const FString LowerToken = Spec.Name.ToLower();
			if (SeenTokens.Contains(LowerToken))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Duplicate enum value name '%s'"), *Spec.Name));
				return false;
			}
			SeenTokens.Add(LowerToken);

			const FString DisplayName = Spec.bHasDisplayName ? Spec.DisplayName : Spec.Name;
			FString DisplayError;
			if (!ValidateEnumDisplayName(DisplayName, DisplayError))
			{
				OutError = MakeInvalidField(DisplayError);
				return false;
			}
			const FString LowerDisplay = DisplayName.ToLower();
			if (SeenDisplays.Contains(LowerDisplay))
			{
				OutError = MakeInvalidField(FString::Printf(TEXT("Duplicate enum display name '%s'"), *DisplayName));
				return false;
			}
			SeenDisplays.Add(LowerDisplay);

			const FString FullName = Enum->GenerateFullEnumName(*Spec.Name);
			Names.Emplace(FName(*FullName), Index);
		}
		{
			TArray<FName> PlannedNames;
			PlannedNames.Reserve(Names.Num());
			for (const TPair<FName, int64>& Entry : Names)
			{
				PlannedNames.Add(Entry.Key);
			}
			FString SentinelDisplay;
			if (!ComputeUserEnumSentinelOrError(Enum, PlannedNames, SentinelDisplay, OutError))
			{
				return false;
			}
		}

		if (!Enum->SetEnums(Names, UEnum::ECppForm::Namespaced, UEnum::EUnderlyingType::uint8, EEnumFlags::None, UEnum::EAddMaxKeyIfMissing::Yes))
		{
			OutError = MakeInvalidOperation(TEXT("Failed to set enum values: enumerator name collides with the generated _MAX entry"));
			return false;
		}
		FEnumEditorUtils::EnsureAllDisplayNamesExist(Enum);
		TArray<TPair<int32, FString>> DesiredDisplays;
		DesiredDisplays.Reserve(Specs.Num());
		for (int32 Index = 0; Index < Specs.Num(); ++Index)
		{
			const FEnumValueSpec& Spec = Specs[Index];
			DesiredDisplays.Emplace(Index, Spec.bHasDisplayName ? Spec.DisplayName : Spec.Name);
		}
		if (!ApplyEnumDisplayNames(Enum, DesiredDisplays, OutError))
		{
			return false;
		}
		Enum->MarkPackageDirty();
		return true;
	}

	struct FEnumValueSnapshot
	{
		FString Name;
		FString DisplayName;
		int64 Value = 0;
		bool bHidden = false;
	};

	TArray<FEnumValueSnapshot> SnapshotEnumValues(const UEnum* Enum)
	{
		TArray<FEnumValueSnapshot> Out;
		const int32 Count = UserTypeEnumValueCount(Enum);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			FEnumValueSnapshot Value;
			Value.Name = Enum->GetNameStringByIndex(Index);
			Value.DisplayName = Enum->GetDisplayNameTextByIndex(Index).ToString();
			Value.Value = Enum->GetValueByIndex(Index);
			Value.bHidden = Enum->HasMetaData(TEXT("Hidden"), Index);
			Out.Add(MoveTemp(Value));
		}
		return Out;
	}

	int32 ResolveEnumValueKey(
		const TArray<FEnumValueSnapshot>& Values,
		const FString& Key,
		FString& OutError)
	{
		TArray<int32> TokenMatches;
		TArray<int32> DisplayMatches;
		for (int32 Index = 0; Index < Values.Num(); ++Index)
		{
			if (Values[Index].Name.Equals(Key, ESearchCase::IgnoreCase))
			{
				TokenMatches.AddUnique(Index);
			}
			if (Values[Index].DisplayName.Equals(Key, ESearchCase::IgnoreCase))
			{
				DisplayMatches.AddUnique(Index);
			}
		}
		const TArray<int32>& Matches = TokenMatches.Num() > 0 ? TokenMatches : DisplayMatches;
		if (Matches.Num() == 0)
		{
			OutError = FString::Printf(TEXT("Unknown enum value '%s'"), *Key);
			return INDEX_NONE;
		}
		if (Matches.Num() > 1)
		{
			OutError = FString::Printf(TEXT("Ambiguous enum value key '%s'"), *Key);
			return INDEX_NONE;
		}
		return Matches[0];
	}

	bool SetEnumValueByte(const FProperty* Property, void* ValuePtr, const int64 NewValue)
	{
		if (const FByteProperty* ByteProp = CastField<FByteProperty>(Property))
		{
			if (NewValue < 0 || NewValue > 255)
			{
				return false;
			}
			ByteProp->SetIntPropertyValue(ValuePtr, static_cast<uint64>(NewValue));
			return true;
		}
		if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Property))
		{
			if (const FNumericProperty* Underlying = EnumProp->GetUnderlyingProperty())
			{
				Underlying->SetIntPropertyValue(ValuePtr, NewValue);
				return true;
			}
		}
		return false;
	}

	int64 RemapDataTableEnumValue(
		const TMap<int64, int64>& OldToNewValues,
		const int64 OldValidCount,
		const int64 NewMaxValue,
		const int64 Value)
	{
		if (const int64* Mapped = OldToNewValues.Find(Value))
		{
			return *Mapped;
		}
		if (Value < 0 || Value >= OldValidCount)
		{
			return NewMaxValue;
		}
		return Value;
	}

	bool PreflightDataTableEnumRemap(
		const TArray<FAffectedAsset>& AffectedAssets,
		const UEnum* TargetEnum,
		const TMap<int64, int64>& OldToNewValues,
		const int64 OldValidCount,
		const int64 NewMaxValue,
		FString& OutError)
	{
		// Hashed containers (set elements, map keys) cannot be edited in place. Refuse any such
		// change before the first table or row is modified.
		for (const FAffectedAsset& Asset : AffectedAssets)
		{
			if (Asset.Kind != TEXT("datatable"))
			{
				continue;
			}
			UDataTable* Table = Cast<UDataTable>(LoadAssetObjectForScan(Asset.AssetPath));
			if (Table == nullptr || Table->GetRowStruct() == nullptr)
			{
				continue;
			}
			for (const TPair<FName, uint8*>& Row : Table->GetRowMap())
			{
				if (Row.Value == nullptr)
				{
					continue;
				}
				FString FoundError;
				const auto Preflight = [&](const FProperty* /*Property*/, void* /*ValuePtr*/, const int64 Value, const FString& Path, const bool bHashedKey)
				{
					if (bHashedKey && RemapDataTableEnumValue(OldToNewValues, OldValidCount, NewMaxValue, Value) != Value && FoundError.IsEmpty())
					{
						FoundError = FString::Printf(
							TEXT("Cannot remap enum value %lld in a set element or map key at DataTable %s row %s property %s"),
							static_cast<long long>(Value), *Asset.AssetPath, *Row.Key.ToString(), *Path);
					}
				};
				for (TFieldIterator<FProperty> It(Table->GetRowStruct(), EFieldIteratorFlags::ExcludeSuper); It; ++It)
				{
					FProperty* Property = *It;
					if (Property == nullptr)
					{
						continue;
					}
					VisitEnumProperties(Property, Property->ContainerPtrToValuePtr<void>(Row.Value), TargetEnum, Property->GetName(), Preflight);
				}
				if (!FoundError.IsEmpty())
				{
					OutError = FoundError;
					return false;
				}
			}
		}
		return true;
	}

	bool PreflightReflectedEnumRemap(
		const FReflectedEnumSnapshot& Before,
		const TMap<int64, int64>& OldToNewValues,
		const int64 OldValidCount,
		const int64 NewMaxValue,
		FString& OutError)
	{
		for (const TPair<FString, FReflectedObjectValues>& ObjectEntry : Before)
		{
			for (const TPair<FString, FReflectedEnumCell>& CellEntry : ObjectEntry.Value)
			{
				const FReflectedEnumCell& Cell = CellEntry.Value;
				if (!Cell.bHashedKey)
				{
					continue;
				}
				const int64 Mapped = RemapDataTableEnumValue(OldToNewValues, OldValidCount, NewMaxValue, Cell.Value);
				if (Mapped != Cell.Value)
				{
					OutError = FString::Printf(
						TEXT("Cannot remap enum value %lld in a reflected set element or map key at object %s property %s"),
						static_cast<long long>(Cell.Value), *ObjectEntry.Key, *CellEntry.Key);
					return false;
				}
			}
		}
		return true;
	}

	void ApplyReflectedEnumRemap(
		const UEnum* TargetEnum,
		const FReflectedEnumSnapshot& Before,
		const TMap<int64, int64>& OldToNewValues,
		const int64 OldValidCount,
		const int64 NewMaxValue)
	{
		if (TargetEnum == nullptr)
		{
			return;
		}
		for (const TPair<FString, FReflectedObjectValues>& ObjectEntry : Before)
		{
			UObject* Object = ResolveReflectedSnapshotObject(ObjectEntry.Key);
			if (!IsValid(Object))
			{
				continue;
			}
			bool bChanged = false;
			const auto Visitor = [&](const FProperty* Property, void* ValuePtr, const int64 CurrentValue, const FString& Path, const bool bHashedKey)
			{
				if (bHashedKey)
				{
					return;
				}
				if (const FReflectedEnumCell* Cell = ObjectEntry.Value.Find(Path))
				{
					if (Cell->bHashedKey)
					{
						return;
					}
					const int64 Desired = RemapDataTableEnumValue(OldToNewValues, OldValidCount, NewMaxValue, Cell->Value);
					if (Desired != CurrentValue && SetEnumValueByte(Property, ValuePtr, Desired))
					{
						bChanged = true;
					}
				}
			};
			for (TFieldIterator<FProperty> PropertyIt(Object->GetClass(), EFieldIteratorFlags::IncludeSuper); PropertyIt; ++PropertyIt)
			{
				const FProperty* Property = *PropertyIt;
				if (Property == nullptr)
				{
					continue;
				}
				VisitEnumProperties(Property, Property->ContainerPtrToValuePtr<void>(Object), TargetEnum, Property->GetName(), Visitor);
			}
			if (bChanged)
			{
				Object->MarkPackageDirty();
			}
		}
	}

	bool PreflightUdsDefaultEnumRemap(
		const FUdsDefaultEnumSnapshot& Before,
		const TMap<int64, int64>& OldToNewValues,
		const int64 OldValidCount,
		const int64 NewMaxValue,
		FString& OutError)
	{
		for (const TPair<FString, FReflectedObjectValues>& StructEntry : Before)
		{
			for (const TPair<FString, FReflectedEnumCell>& CellEntry : StructEntry.Value)
			{
				const FReflectedEnumCell& Cell = CellEntry.Value;
				const int64 Mapped = RemapDataTableEnumValue(OldToNewValues, OldValidCount, NewMaxValue, Cell.Value);
				if (Cell.bHashedKey && Mapped != Cell.Value)
				{
					OutError = FString::Printf(
						TEXT("Cannot remap enum value %lld in a user-defined struct default set element or map key at %s property %s"),
						static_cast<long long>(Cell.Value), *StructEntry.Key, *CellEntry.Key);
					return false;
				}
				if (Mapped == NewMaxValue)
				{
					OutError = FString::Printf(
						TEXT("Cannot remap enum value %lld in the user-defined struct default %s property %s to the _MAX sentinel: UDS defaults cannot persist the sentinel token; edit the struct default first"),
						static_cast<long long>(Cell.Value), *StructEntry.Key, *CellEntry.Key);
					return false;
				}
			}
		}
		return true;
	}

	void ApplyUdsDefaultEnumRemap(
		const UEnum* TargetEnum,
		const FUdsDefaultEnumSnapshot& Before,
		const TMap<int64, int64>& OldToNewValues,
		const int64 OldValidCount,
		const int64 NewMaxValue)
	{
		if (TargetEnum == nullptr)
		{
			return;
		}
		for (const TPair<FString, FReflectedObjectValues>& StructEntry : Before)
		{
			UUserDefinedStruct* Struct = Cast<UUserDefinedStruct>(LoadAssetObjectForScan(StructEntry.Key));
			if (!IsValid(Struct) || Struct->Status != UDSS_UpToDate)
			{
				continue;
			}
			uint8* DefaultData = const_cast<uint8*>(Struct->GetDefaultInstance());
			if (DefaultData == nullptr)
			{
				continue;
			}
			bool bChanged = false;
			const auto Visitor = [&](const FProperty* Property, void* ValuePtr, const int64 CurrentValue, const FString& Path, const bool bHashedKey)
			{
				if (bHashedKey)
				{
					return;
				}
				if (const FReflectedEnumCell* Cell = StructEntry.Value.Find(Path))
				{
					if (Cell->bHashedKey)
					{
						return;
					}
					const int64 Desired = RemapDataTableEnumValue(OldToNewValues, OldValidCount, NewMaxValue, Cell->Value);
					if (Desired != CurrentValue && SetEnumValueByte(Property, ValuePtr, Desired))
					{
						bChanged = true;
					}
				}
			};
			for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::ExcludeSuper); It; ++It)
			{
				const FProperty* Property = *It;
				if (Property == nullptr)
				{
					continue;
				}
				VisitEnumProperties(Property, Property->ContainerPtrToValuePtr<void>(DefaultData), TargetEnum, Property->GetName(), Visitor);
			}
			if (bChanged)
			{
				if (UUserDefinedStructEditorData* EditorData = Cast<UUserDefinedStructEditorData>(Struct->EditorData))
				{
					EditorData->RefreshValuesFromDefaultInstance();
				}
			}
			const bool bSynced = SyncUdsDefaultStringsForEnumFields(TargetEnum, Struct);
			if (bChanged || bSynced)
			{
				Struct->MarkPackageDirty();
			}
		}
	}

	using FDataTableEnumSnapshot = TMap<FName, TMap<FString, int64>>;

	/** Records the enum cells a forced removal/append rewrites in one DataTable. */
	class FCortexDataTableEnumStateChange : public FCommandChange
	{
	public:
		FCortexDataTableEnumStateChange(UEnum* InTargetEnum, FDataTableEnumSnapshot InBefore, FDataTableEnumSnapshot InAfter)
			: TargetEnum(InTargetEnum)
			, Before(MoveTemp(InBefore))
			, After(MoveTemp(InAfter))
		{
		}

		void Apply(UObject* Object) override
		{
			Restore(Object, After);
		}

		void Revert(UObject* Object) override
		{
			Restore(Object, Before);
		}

		FString ToString() const override
		{
			return TEXT("Cortex DataTable enum remap");
		}

	private:
		void Restore(UObject* Object, const FDataTableEnumSnapshot& State) const
		{
			UDataTable* Table = Cast<UDataTable>(Object);
			UEnum* Enum = TargetEnum.Get();
			if (Table == nullptr || Table->GetRowStruct() == nullptr || Enum == nullptr)
			{
				return;
			}
			bool bChanged = false;
			for (const TPair<FName, TMap<FString, int64>>& RowState : State)
			{
				uint8* Row = Table->GetRowMap().FindRef(RowState.Key);
				if (Row == nullptr)
				{
					continue;
				}
				const auto Visitor = [&](const FProperty* Property, void* ValuePtr, const int64 CurrentValue, const FString& Path, const bool bHashedKey)
				{
					if (bHashedKey)
					{
						return;
					}
					if (const int64* Desired = RowState.Value.Find(Path))
					{
						if (*Desired != CurrentValue && SetEnumValueByte(Property, ValuePtr, *Desired))
						{
							bChanged = true;
						}
					}
				};
				for (TFieldIterator<FProperty> It(Table->GetRowStruct(), EFieldIteratorFlags::ExcludeSuper); It; ++It)
				{
					const FProperty* Property = *It;
					if (Property == nullptr)
					{
						continue;
					}
					VisitEnumProperties(Property, Property->ContainerPtrToValuePtr<void>(Row), Enum, Property->GetName(), Visitor);
				}
			}
			if (bChanged)
			{
				Table->MarkPackageDirty();
				Table->HandleDataTableChanged();
			}
		}

		TWeakObjectPtr<UEnum> TargetEnum;
		FDataTableEnumSnapshot Before;
		FDataTableEnumSnapshot After;
	};

	bool RewriteDataTableEnumValues(
		const TArray<FAffectedAsset>& AffectedAssets,
		const UEnum* TargetEnum,
		const TMap<int64, int64>& OldToNewValues,
		const int64 OldValidCount,
		const int64 NewMaxValue,
		TArray<FString>& OutWarnings,
		TArray<TWeakObjectPtr<UDataTable>>& OutChangedTables,
		FString& OutError)
	{
		if (!PreflightDataTableEnumRemap(AffectedAssets, TargetEnum, OldToNewValues, OldValidCount, NewMaxValue, OutError))
		{
			return false;
		}

		auto RemapValue = [&](const int64 Value) -> int64
		{
			return RemapDataTableEnumValue(OldToNewValues, OldValidCount, NewMaxValue, Value);
		};

		for (const FAffectedAsset& Asset : AffectedAssets)
		{
			if (Asset.Kind != TEXT("datatable"))
			{
				continue;
			}
			UDataTable* Table = Cast<UDataTable>(LoadAssetObjectForScan(Asset.AssetPath));
			if (Table == nullptr || Table->GetRowStruct() == nullptr)
			{
				continue;
			}
			FDataTableEnumSnapshot Before;
			FDataTableEnumSnapshot After;
			for (const TPair<FName, uint8*>& Row : Table->GetRowMap())
			{
				if (Row.Value == nullptr)
				{
					continue;
				}
				const auto Visitor = [&](const FProperty* Property, void* ValuePtr, const int64 Value, const FString& Path, const bool bHashedKey)
				{
					const int64 NewValue = RemapValue(Value);
					if (NewValue == Value)
					{
						return;
					}
					if (bHashedKey)
					{
						OutWarnings.Add(FString::Printf(
							TEXT("DataTable %s row %s property %s: enum value %lld in a hashed container was not remapped"),
							*Asset.AssetPath, *Row.Key.ToString(), *Path, static_cast<long long>(Value)));
						return;
					}
					if (!SetEnumValueByte(Property, ValuePtr, NewValue))
					{
						OutWarnings.Add(FString::Printf(
							TEXT("DataTable %s row %s property %s: enum value %lld could not be remapped"),
							*Asset.AssetPath, *Row.Key.ToString(), *Path, static_cast<long long>(Value)));
						return;
					}
					Before.FindOrAdd(Row.Key).Add(Path, Value);
					After.FindOrAdd(Row.Key).Add(Path, NewValue);
				};
				for (TFieldIterator<FProperty> It(Table->GetRowStruct(), EFieldIteratorFlags::ExcludeSuper); It; ++It)
				{
					FProperty* Property = *It;
					if (Property == nullptr)
					{
						continue;
					}
					VisitEnumProperties(Property, Property->ContainerPtrToValuePtr<void>(Row.Value), TargetEnum, Property->GetName(), Visitor);
				}
			}
			if (After.Num() > 0)
			{
				if (GUndo != nullptr && TargetEnum != nullptr)
				{
					GUndo->StoreUndo(Table, MakeUnique<FCortexDataTableEnumStateChange>(
						const_cast<UEnum*>(TargetEnum), MoveTemp(Before), MoveTemp(After)));
				}
				Table->MarkPackageDirty();
				OutChangedTables.Add(Table);
			}
		}
		return true;
	}

}

// ===========================================================================
// Public operations
// ===========================================================================

FCortexCommandResult FCortexDataUserTypeOps::ListUserTypes(const TSharedPtr<FJsonObject>& Params)
{
	using namespace CortexDataUserTypePrivate;

	FString Kind;
	FString PathFilter;
	FCortexCommandResult Error;
	if (!ReadStringParam(Params, TEXT("kind"), false, Kind, Error)
		|| !ReadStringParam(Params, TEXT("path_filter"), false, PathFilter, Error))
	{
		return Error;
	}

	const bool bWantStructs = Kind.IsEmpty() || Kind == TEXT("struct");
	const bool bWantEnums = Kind.IsEmpty() || Kind == TEXT("enum");
	if (!bWantStructs && !bWantEnums)
	{
		return MakeInvalidField(FString::Printf(TEXT("Parameter 'kind' must be 'struct' or 'enum' (got '%s')"), *Kind));
	}

	IAssetRegistry* Registry = IAssetRegistry::Get();
	if (Registry == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("AssetRegistry is not available"));
	}

	TArray<FAssetData> Assets;
	if (bWantStructs)
	{
		FARFilter Filter;
		Filter.ClassPaths.Add(UUserDefinedStruct::StaticClass()->GetClassPathName());
		Registry->GetAssets(Filter, Assets);
	}
	if (bWantEnums)
	{
		TArray<FAssetData> EnumAssets;
		FARFilter Filter;
		Filter.ClassPaths.Add(UUserDefinedEnum::StaticClass()->GetClassPathName());
		Registry->GetAssets(Filter, EnumAssets);
		Assets.Append(EnumAssets);
	}

	Assets.Sort([](const FAssetData& A, const FAssetData& B)
	{
		return A.GetObjectPathString().Compare(B.GetObjectPathString(), ESearchCase::CaseSensitive) < 0;
	});

	TArray<TSharedPtr<FJsonValue>> Entries;
	for (const FAssetData& Asset : Assets)
	{
		const FString AssetPath = Asset.GetObjectPathString();
		if (!PathFilter.IsEmpty() && !AssetPath.StartsWith(PathFilter))
		{
			continue;
		}
		const bool bIsStruct = Asset.AssetClassPath == UUserDefinedStruct::StaticClass()->GetClassPathName();
		const bool bIsEnum = Asset.AssetClassPath == UUserDefinedEnum::StaticClass()->GetClassPathName();
		if ((bIsStruct && !bWantStructs) || (bIsEnum && !bWantEnums))
		{
			continue;
		}

		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), Asset.AssetName.ToString());
		Entry->SetStringField(TEXT("asset_path"), AssetPath);
		Entry->SetStringField(TEXT("kind"), bIsStruct ? TEXT("struct") : TEXT("enum"));

		const FString PackageName = Asset.PackageName.ToString();
		bool bLoadedObject = false;
		if (FindPackage(nullptr, *PackageName) != nullptr || FPackageName::DoesPackageExist(PackageName))
		{
			UObject* Loaded = LoadObject<UObject>(nullptr, *AssetPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
			if (const UUserDefinedStruct* UserStruct = Cast<UUserDefinedStruct>(Loaded))
			{
				Entry->SetNumberField(TEXT("field_count"), FStructureEditorUtils::GetVarDesc(UserStruct).Num());
				Entry->SetBoolField(TEXT("is_blueprint"), UEdGraphSchema_K2::IsAllowableBlueprintVariableType(UserStruct));
				bLoadedObject = true;
			}
			else if (const UUserDefinedEnum* UserEnum = Cast<UUserDefinedEnum>(Loaded))
			{
				Entry->SetNumberField(TEXT("field_count"), UserTypeEnumValueCount(UserEnum));
				Entry->SetBoolField(TEXT("is_blueprint"), UEdGraphSchema_K2::IsAllowableBlueprintVariableType(UserEnum));
				bLoadedObject = true;
			}
		}
		if (!bLoadedObject)
		{
			Entry->SetBoolField(TEXT("is_blueprint"), false);
		}
		Entries.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("user_types"), Entries);
	Data->SetNumberField(TEXT("count"), Entries.Num());
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataUserTypeOps::CreateUserStruct(const TSharedPtr<FJsonObject>& Params)
{
	using namespace CortexDataUserTypePrivate;

	FString AssetPath;
	bool bDryRun = false;
	FCortexCommandResult Error;
	if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, Error)
		|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, Error))
	{
		return Error;
	}

	TArray<FFieldSpec> Specs;
	if (Params->HasField(TEXT("fields")) && !ParseFieldSpecs(Params, TEXT("fields"), Specs, Error))
	{
		return Error;
	}

	TArray<FEdGraphPinType> PrevalidatedPins;
	if (!ValidateFieldSpecsPre(Specs, PrevalidatedPins, Error))
	{
		return Error;
	}

	FString PackagePath;
	FString ObjectPath;
	FString AssetName;
	FString PackageFilename;
	if (!PrepareCreatePath(AssetPath, PackagePath, ObjectPath, AssetName, PackageFilename, Error))
	{
		return Error;
	}

	if (bDryRun)
	{
		FScopedProbeTransactionGuard ProbeGuard;
		const FString ProbePackageName = MakeProbePackageName(TEXT("CortexUserTypeStructProbe"));
		UPackage* ProbePackage = CreatePackage(*ProbePackageName);
		if (ProbePackage == nullptr)
		{
			return MakeInvalidOperation(TEXT("Failed to create a validation probe package"));
		}
		UUserDefinedStruct* Probe = FStructureEditorUtils::CreateUserDefinedStruct(
			ProbePackage, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
		if (Probe == nullptr)
		{
			ProbePackage->MarkAsGarbage();
			return MakeInvalidOperation(TEXT("User-defined struct creation is unavailable (FStructureEditorUtils::UserDefinedStructEnabled() is false)"));
		}
		ClearProbeTransactionalFlags(Probe);
		FCortexCommandResult ApplyError;
		const bool bApplied = BuildStructFields(Probe, Specs, PrevalidatedPins, ApplyError);
		const TArray<TSharedPtr<FJsonValue>> FieldsJson = StructFieldsToJson(Probe);
		DiscardCreatedObject(Probe);
		if (!bApplied)
		{
			return ApplyError;
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), ObjectPath);
		Data->SetStringField(TEXT("kind"), TEXT("struct"));
		Data->SetBoolField(TEXT("created"), false);
		Data->SetBoolField(TEXT("dry_run"), true);
		Data->SetBoolField(TEXT("would_create"), true);
		Data->SetArrayField(TEXT("fields"), FieldsJson);
		return FCortexCommandRouter::Success(Data);
	}

	FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("Cortex: Create User Struct %s"), *AssetName)));
	UPackage* Package = CreatePackage(*PackagePath);
	UUserDefinedStruct* NewStruct = FStructureEditorUtils::CreateUserDefinedStruct(
		Package, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
	if (NewStruct == nullptr)
	{
		if (Package != nullptr)
		{
			Package->MarkAsGarbage();
		}
		return MakeInvalidOperation(TEXT("User-defined struct creation is unavailable (FStructureEditorUtils::UserDefinedStructEnabled() is false)"));
	}

	FCortexCommandResult ApplyError;
	if (!BuildStructFields(NewStruct, Specs, PrevalidatedPins, ApplyError))
	{
		DiscardCreatedObject(NewStruct, PackageFilename);
		return ApplyError;
	}
	if (NewStruct->Status == UDSS_Error)
	{
		const FString Message = FString::Printf(TEXT("Struct compile failed: %s"), *NewStruct->ErrorMessage);
		DiscardCreatedObject(NewStruct, PackageFilename);
		return MakeCompileFailed(Message);
	}

	FAssetRegistryModule::AssetCreated(NewStruct);
	FString SaveError;
	if (!UserTypeSaveAssetPackage(NewStruct, SaveError))
	{
		DiscardCreatedObject(NewStruct, PackageFilename);
		return MakeSaveFailed(SaveError);
	}
	FCortexEditorUtils::NotifyAssetModified(NewStruct);

	UE_LOG(LogCortexData, Log, TEXT("Created user-defined struct: %s"), *NewStruct->GetPathName());

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), NewStruct->GetPathName());
	Data->SetStringField(TEXT("kind"), TEXT("struct"));
	Data->SetBoolField(TEXT("created"), true);
	Data->SetBoolField(TEXT("dry_run"), false);
	Data->SetBoolField(TEXT("would_create"), false);
	Data->SetArrayField(TEXT("fields"), StructFieldsToJson(NewStruct));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataUserTypeOps::GetUserStruct(const TSharedPtr<FJsonObject>& Params)
{
	using namespace CortexDataUserTypePrivate;

	FString AssetPath;
	FCortexCommandResult Error;
	if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, Error))
	{
		return Error;
	}

	FString ObjectPath;
	UObject* Object = nullptr;
	if (!LoadUserTypeObject(AssetPath, ObjectPath, Object, Error))
	{
		return Error;
	}
	UUserDefinedStruct* Struct = Cast<UUserDefinedStruct>(Object);
	if (Struct == nullptr)
	{
		return MakeInvalidOperation(FString::Printf(
			TEXT("Asset '%s' is not a user-defined struct (found %s)"), *ObjectPath, *Object->GetClass()->GetName()));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Struct->GetPathName());
	Data->SetStringField(TEXT("name"), Struct->GetName());
	Data->SetStringField(TEXT("kind"), TEXT("struct"));
	Data->SetStringField(TEXT("status"), StructStatusToString(Struct));
	const TArray<TSharedPtr<FJsonValue>> FieldsJson = StructFieldsToJson(Struct);
	Data->SetNumberField(TEXT("field_count"), FieldsJson.Num());
	Data->SetArrayField(TEXT("fields"), FieldsJson);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataUserTypeOps::UpdateUserStruct(const TSharedPtr<FJsonObject>& Params)
{
	using namespace CortexDataUserTypePrivate;

	FString AssetPath;
	bool bDryRun = false;
	bool bSave = true;
	FCortexCommandResult Error;
	if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, Error)
		|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, Error)
		|| !ReadBoolParam(Params, TEXT("save"), true, bSave, Error))
	{
		return Error;
	}
	FString OutPath;
	FCortexResolvedFilePath ResolvedOutPath;
	if (!ParseOptionalOutPathParam(Params, OutPath, ResolvedOutPath, Error))
	{
		return Error;
	}

	TArray<FFieldSpec> Adds;
	TArray<FString> RemoveNames;
	TArray<TPair<FString, FString>> RenamePairs;
	TArray<TPair<FString, FString>> ChangeTypePairs;
	if (!ParseFieldSpecs(Params, TEXT("add"), Adds, Error)
		|| !ReadStringArrayParam(Params, TEXT("remove"), RemoveNames, Error)
		|| !ReadStringMapParam(Params, TEXT("rename"), RenamePairs, Error)
		|| !ReadStringMapParam(Params, TEXT("change_type"), ChangeTypePairs, Error))
	{
		return Error;
	}
	if (Adds.Num() == 0 && RemoveNames.Num() == 0 && RenamePairs.Num() == 0 && ChangeTypePairs.Num() == 0)
	{
		return MakeInvalidField(TEXT("At least one of add, remove, rename or change_type is required"));
	}

	FString ObjectPath;
	UObject* Object = nullptr;
	if (!LoadUserTypeObject(AssetPath, ObjectPath, Object, Error))
	{
		return Error;
	}
	UUserDefinedStruct* Struct = Cast<UUserDefinedStruct>(Object);
	if (Struct == nullptr)
	{
		return MakeInvalidOperation(FString::Printf(
			TEXT("Asset '%s' is not a user-defined struct (found %s)"), *ObjectPath, *Object->GetClass()->GetName()));
	}

	if (Struct->Status == UDSS_Error)
	{
		return MakeCompileFailed(FString::Printf(
			TEXT("Struct '%s' is already in a compile error state: %s"), *Struct->GetName(), *Struct->ErrorMessage));
	}

	// Snapshot fields before the call.
	struct FFieldSnapshot
	{
		FString Name;
		FString PropertyName;
		FGuid Guid;
		FEdGraphPinType PinType;
		FString Default;
		FString Tooltip;
	};
	const TArray<FStructVariableDescription> OriginalVarDescriptions = FStructureEditorUtils::GetVarDesc(Struct);
	TArray<FFieldSnapshot> Snapshot;
	for (const FStructVariableDescription& Var : OriginalVarDescriptions)
	{
		FFieldSnapshot Entry;
		Entry.Name = Var.FriendlyName;
		Entry.PropertyName = Var.VarName.ToString();
		Entry.Guid = Var.VarGuid;
		Entry.PinType = Var.ToPinType();
		Entry.Default = Var.DefaultValue;
		Entry.Tooltip = Var.ToolTip;
		Snapshot.Add(MoveTemp(Entry));
	}

	auto FindSnapshotIndex = [&Snapshot](const FString& Name) -> int32
	{
		for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
		{
			if (Snapshot[Index].Name.Equals(Name, ESearchCase::IgnoreCase))
			{
				return Index;
			}
		}
		return INDEX_NONE;
	};

	enum class EFieldOp : uint8 { None, Remove, Rename, ChangeType };
	TArray<EFieldOp> FieldOps;
	FieldOps.Init(EFieldOp::None, Snapshot.Num());
	TArray<FString> RenameTargets;
	RenameTargets.Init(FString(), Snapshot.Num());
	TArray<FEdGraphPinType> ChangeTypePins;
	ChangeTypePins.SetNum(Snapshot.Num());

	TArray<int32> RemoveIndices;
	for (const FString& Name : RemoveNames)
	{
		const int32 Index = FindSnapshotIndex(Name);
		if (Index == INDEX_NONE)
		{
			return MakeInvalidField(FString::Printf(TEXT("Unknown struct field '%s' in remove"), *Name));
		}
		if (FieldOps[Index] != EFieldOp::None)
		{
			return MakeInvalidField(FString::Printf(TEXT("Field '%s' appears in more than one of remove, rename and change_type"), *Snapshot[Index].Name));
		}
		FieldOps[Index] = EFieldOp::Remove;
		RemoveIndices.Add(Index);
	}

	struct FAddPlan
	{
		FFieldSpec Spec;
		FEdGraphPinType PinType;
	};
	TArray<FAddPlan> AddPlans;
	TArray<FString> AddNameLowers;
	for (const FFieldSpec& Spec : Adds)
	{
		FString NameError;
		if (!ValidateFieldName(Spec.Name, NameError))
		{
			return MakeInvalidField(NameError);
		}
		const FString LowerName = Spec.Name.ToLower();
		if (AddNameLowers.Contains(LowerName))
		{
			return MakeInvalidField(FString::Printf(TEXT("Duplicate added field name '%s'"), *Spec.Name));
		}
		AddNameLowers.Add(LowerName);

		FEdGraphPinType PinType;
		FString TypeError;
		if (!ParseTypeString(Spec.TypeText, PinType, TypeError))
		{
			return MakeInvalidField(TypeError);
		}
		FString CanError;
		if (!FStructureEditorUtils::CanHaveAMemberVariableOfType(Struct, PinType, &CanError))
		{
			return MakeInvalidField(FString::Printf(
				TEXT("Field '%s' type '%s' cannot be used in struct '%s': %s"),
				*Spec.Name, *Spec.TypeText, *Struct->GetName(), *CanError));
		}
		if (Spec.bHasDefault && !Spec.Default.IsEmpty())
		{
			FString DefaultError;
			if (!ValidateDefaultWithProbe(PinType, Spec.Default, DefaultError))
			{
				return MakeInvalidField(FString::Printf(
					TEXT("Invalid default value '%s' for field '%s' of type '%s': %s"),
					*Spec.Default, *Spec.Name, *Spec.TypeText, *DefaultError));
			}
		}
		FAddPlan Plan;
		Plan.Spec = Spec;
		Plan.PinType = PinType;
		AddPlans.Add(MoveTemp(Plan));
	}

	for (const TPair<FString, FString>& Pair : RenamePairs)
	{
		const int32 Index = FindSnapshotIndex(Pair.Key);
		if (Index == INDEX_NONE)
		{
			return MakeInvalidField(FString::Printf(TEXT("Unknown struct field '%s' in rename"), *Pair.Key));
		}
		if (FieldOps[Index] != EFieldOp::None)
		{
			return MakeInvalidField(FString::Printf(TEXT("Field '%s' appears in more than one of remove, rename and change_type"), *Snapshot[Index].Name));
		}
		FString NameError;
		if (!ValidateFieldName(Pair.Value, NameError))
		{
			return MakeInvalidField(NameError);
		}
		if (Pair.Value.Equals(Snapshot[Index].Name, ESearchCase::CaseSensitive))
		{
			continue;
		}
		if (Pair.Value.Equals(Snapshot[Index].Name, ESearchCase::IgnoreCase))
		{
			return MakeInvalidField(FString::Printf(
				TEXT("Cannot rename field '%s' to case-only variant '%s': the engine rejects case-insensitive duplicate field names"),
				*Snapshot[Index].Name, *Pair.Value));
		}
		FieldOps[Index] = EFieldOp::Rename;
		RenameTargets[Index] = Pair.Value;
	}

	for (const TPair<FString, FString>& Pair : ChangeTypePairs)
	{
		const int32 Index = FindSnapshotIndex(Pair.Key);
		FEdGraphPinType PinType;
		FString TypeError;
		if (!ParseTypeString(Pair.Value, PinType, TypeError))
		{
			return MakeInvalidField(TypeError);
		}
		if (Index != INDEX_NONE)
		{
			if (FieldOps[Index] != EFieldOp::None)
			{
				return MakeInvalidField(FString::Printf(TEXT("Field '%s' appears in more than one of remove, rename and change_type"), *Snapshot[Index].Name));
			}
			FString CanError;
			if (!FStructureEditorUtils::CanHaveAMemberVariableOfType(Struct, PinType, &CanError))
			{
				return MakeInvalidField(FString::Printf(
					TEXT("Field '%s' type '%s' cannot be used in struct '%s': %s"),
					*Snapshot[Index].Name, *Pair.Value, *Struct->GetName(), *CanError));
			}
			FieldOps[Index] = EFieldOp::ChangeType;
			ChangeTypePins[Index] = PinType;
			continue;
		}
		// change_type may target a field added in this call: replace the add's type.
		const FString KeyLower = Pair.Key.ToLower();
		int32 AddIndex = INDEX_NONE;
		for (int32 Candidate = 0; Candidate < AddPlans.Num(); ++Candidate)
		{
			if (AddPlans[Candidate].Spec.Name.Equals(Pair.Key, ESearchCase::IgnoreCase))
			{
				AddIndex = Candidate;
				break;
			}
		}
		if (AddIndex == INDEX_NONE)
		{
			return MakeInvalidField(FString::Printf(TEXT("Unknown struct field '%s' in change_type"), *Pair.Key));
		}
		FString CanError;
		if (!FStructureEditorUtils::CanHaveAMemberVariableOfType(Struct, PinType, &CanError))
		{
			return MakeInvalidField(FString::Printf(
				TEXT("Field '%s' type '%s' cannot be used in struct '%s': %s"),
				*AddPlans[AddIndex].Spec.Name, *Pair.Value, *Struct->GetName(), *CanError));
		}
		AddPlans[AddIndex].Spec.TypeText = Pair.Value;
		AddPlans[AddIndex].PinType = PinType;
		// Re-validate the default with the overridden type.
		if (AddPlans[AddIndex].Spec.bHasDefault && !AddPlans[AddIndex].Spec.Default.IsEmpty())
		{
			FString DefaultError;
			if (!ValidateDefaultWithProbe(PinType, AddPlans[AddIndex].Spec.Default, DefaultError))
			{
				return MakeInvalidField(FString::Printf(
					TEXT("Invalid default value '%s' for field '%s' of type '%s': %s"),
					*AddPlans[AddIndex].Spec.Default, *AddPlans[AddIndex].Spec.Name, *Pair.Value, *DefaultError));
			}
		}
	}

	// Simulate the final name set and uniqueness/count rules.
	const bool bAllCurrentRemoved = RemoveIndices.Num() == Snapshot.Num();
	TArray<FString> FinalNames;
	for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
	{
		if (FieldOps[Index] == EFieldOp::Remove)
		{
			continue;
		}
		FinalNames.Add(FieldOps[Index] == EFieldOp::Rename ? RenameTargets[Index] : Snapshot[Index].Name);
	}
	for (const FAddPlan& Plan : AddPlans)
	{
		if (bAllCurrentRemoved)
		{
			for (const FFieldSnapshot& Existing : Snapshot)
			{
				if (Existing.Name.Equals(Plan.Spec.Name, ESearchCase::IgnoreCase))
				{
					return MakeInvalidField(FString::Printf(
						TEXT("Cannot remove every field and add a replacement with the same name '%s' in one call"), *Plan.Spec.Name));
				}
			}
		}
		FinalNames.Add(Plan.Spec.Name);
	}
	if (FinalNames.Num() == 0)
	{
		return MakeInvalidOperation(TEXT("Cannot remove the last field: a user-defined struct cannot be empty"));
	}
	{
		TSet<FString> SeenFinal;
		for (const FString& Name : FinalNames)
		{
			const FString Lower = Name.ToLower();
			if (SeenFinal.Contains(Lower))
			{
				return MakeInvalidField(FString::Printf(TEXT("Field name '%s' collides with another field after this update"), *Name));
			}
			SeenFinal.Add(Lower);
		}
	}

	if (!bAllCurrentRemoved)
	{
		// Remove first frees names; check each rename target is free at its turn (no swap/chain support).
		TSet<FString> ActiveNames;
		for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
		{
			if (FieldOps[Index] != EFieldOp::Remove)
			{
				ActiveNames.Add(Snapshot[Index].Name.ToLower());
			}
		}
		for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
		{
			if (FieldOps[Index] != EFieldOp::Rename)
			{
				continue;
			}
			const FString OldLower = Snapshot[Index].Name.ToLower();
			const FString NewLower = RenameTargets[Index].ToLower();
			if (NewLower != OldLower && ActiveNames.Contains(NewLower))
			{
				return MakeInvalidField(FString::Printf(
					TEXT("Cannot rename field '%s' to '%s': that name is still used by another field in the same update"),
					*Snapshot[Index].Name, *RenameTargets[Index]));
			}
			ActiveNames.Remove(OldLower);
			ActiveNames.Add(NewLower);
		}
		TSet<FString> ActiveLower = ActiveNames;
		for (const FAddPlan& Plan : AddPlans)
		{
			const FString Lower = Plan.Spec.Name.ToLower();
			if (ActiveLower.Contains(Lower))
			{
				return MakeInvalidField(FString::Printf(TEXT("Field '%s' already exists"), *Plan.Spec.Name));
			}
			ActiveLower.Add(Lower);
		}
	}

	const TArray<FAffectedAsset> AffectedAssets = CollectAffectedAssets(Struct->GetPathName());
	const TArray<TSharedPtr<FJsonValue>> AffectedJson = AffectedAssetsToJson(AffectedAssets);

	if (bDryRun)
	{
		TArray<TSharedPtr<FJsonValue>> PreviewOps;
		for (const int32 Index : RemoveIndices)
		{
			TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
			Op->SetStringField(TEXT("op"), TEXT("remove"));
			Op->SetStringField(TEXT("name"), Snapshot[Index].Name);
			Op->SetStringField(TEXT("guid"), Snapshot[Index].Guid.ToString());
			Op->SetArrayField(TEXT("referencers"), AffectedJson);
			PreviewOps.Add(MakeShared<FJsonValueObject>(Op));
		}
		for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
		{
			if (FieldOps[Index] != EFieldOp::Rename)
			{
				continue;
			}
			TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
			Op->SetStringField(TEXT("op"), TEXT("rename"));
			Op->SetStringField(TEXT("from"), Snapshot[Index].Name);
			Op->SetStringField(TEXT("to"), RenameTargets[Index]);
			Op->SetStringField(TEXT("guid"), Snapshot[Index].Guid.ToString());
			PreviewOps.Add(MakeShared<FJsonValueObject>(Op));
		}
		for (const FAddPlan& Plan : AddPlans)
		{
			TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
			Op->SetStringField(TEXT("op"), TEXT("add"));
			Op->SetStringField(TEXT("name"), Plan.Spec.Name);
			Op->SetStringField(TEXT("type"), FormatType(Plan.PinType));
			PreviewOps.Add(MakeShared<FJsonValueObject>(Op));
		}
		for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
		{
			if (FieldOps[Index] != EFieldOp::ChangeType || UserTypeSamePinType(Snapshot[Index].PinType, ChangeTypePins[Index]))
			{
				continue;
			}
			TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
			Op->SetStringField(TEXT("op"), TEXT("change_type"));
			Op->SetStringField(TEXT("name"), Snapshot[Index].Name);
			Op->SetStringField(TEXT("from_type"), FormatType(Snapshot[Index].PinType));
			Op->SetStringField(TEXT("to_type"), FormatType(ChangeTypePins[Index]));
			Op->SetStringField(TEXT("guid"), Snapshot[Index].Guid.ToString());
			PreviewOps.Add(MakeShared<FJsonValueObject>(Op));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), Struct->GetPathName());
		Data->SetStringField(TEXT("kind"), TEXT("struct"));
		Data->SetBoolField(TEXT("dry_run"), true);
		Data->SetBoolField(TEXT("applied"), false);
		Data->SetBoolField(TEXT("would_apply"), true);
		Data->SetBoolField(TEXT("saved"), false);
		Data->SetArrayField(TEXT("operations"), PreviewOps);
		Data->SetArrayField(TEXT("affected_assets"), AffectedJson);
		Data->SetArrayField(TEXT("dependents"), TArray<TSharedPtr<FJsonValue>>());
		Data->SetArrayField(TEXT("stale_dependents"), TArray<TSharedPtr<FJsonValue>>());
		Data->SetArrayField(TEXT("fields"), StructFieldsToJson(Struct));
		Data->SetArrayField(TEXT("warnings"), TArray<TSharedPtr<FJsonValue>>());
		FinalizeBoundedUserTypeResponse(Data, PreviewOps, OutPath, ResolvedOutPath);
		return FCortexCommandRouter::Success(Data);
	}

	TArray<TSharedPtr<FJsonValue>> OperationsJson;
	TArray<TSharedPtr<FJsonValue>> DependentsJson;
	TArray<TSharedPtr<FJsonValue>> StaleJson;
	TArray<FString> Warnings;

	struct FTableRowRollbackBackup
	{
		FName RowName;
		TArray<TPair<FString, FString>> FieldTexts;
	};

	struct FTableRollbackBackup
	{
		FString TablePath;
		TArray<FTableRowRollbackBackup> Rows;
	};

	struct FPropertyRollbackBackup
	{
		FString ObjectPath;
		FName PropertyName;
		FString ValueText;
	};

	struct FUdsStringsRollbackBackup
	{
		FString StructPath;
		TMap<FName, TPair<FString, FString>> Entries;
	};

	struct FStructUpdateRollbackSnapshot
	{
		TArray<FTableRollbackBackup> Tables;
		TArray<FPropertyRollbackBackup> Properties;
		TArray<FUdsStringsRollbackBackup> UdsStrings;
	};
	FStructUpdateRollbackSnapshot RollbackSnapshot;
	{
		TSet<FString> CapturedPropertyKeys;
		auto CaptureObjectProperties = [&](UObject* Object)
		{
			if (!IsValid(Object))
			{
				return;
			}
			for (TFieldIterator<FProperty> It(Object->GetClass(), EFieldIteratorFlags::IncludeSuper); It; ++It)
			{
				FProperty* Property = *It;
				if (Property == nullptr)
				{
					continue;
				}
				TSet<const UScriptStruct*> Visited;
				if (!PropertyReferencesObject(Property, Struct, Visited))
				{
					continue;
				}
				const FString Key = Object->GetPathName() + TEXT(":") + Property->GetName();
				if (CapturedPropertyKeys.Contains(Key))
				{
					continue;
				}
				CapturedPropertyKeys.Add(Key);
				FPropertyRollbackBackup Backup;
				Backup.ObjectPath = Object->GetPathName();
				Backup.PropertyName = Property->GetFName();
				Property->ExportTextItem_Direct(Backup.ValueText, Property->ContainerPtrToValuePtr<void>(Object), nullptr, Object, PPF_Copy | PPF_IncludeTransient);
				RollbackSnapshot.Properties.Add(MoveTemp(Backup));
			}
		};

		for (const FAffectedAsset& Asset : AffectedAssets)
		{
			if (Asset.Kind == TEXT("datatable"))
			{
				UDataTable* Table = Cast<UDataTable>(LoadAssetObjectForScan(Asset.AssetPath));
				UScriptStruct* TableRowStruct = Table != nullptr ? const_cast<UScriptStruct*>(Table->GetRowStruct()) : nullptr;
				if (Table == nullptr || TableRowStruct == nullptr || TableRowStruct->GetStructureSize() <= 0)
				{
					continue;
				}
				FTableRollbackBackup TableBackup;
				TableBackup.TablePath = Table->GetPathName();
				for (const TPair<FName, uint8*>& Row : Table->GetRowMap())
				{
					if (Row.Value == nullptr)
					{
						continue;
					}
					FTableRowRollbackBackup RowBackup;
					RowBackup.RowName = Row.Key;
					for (TFieldIterator<FProperty> It(TableRowStruct, EFieldIteratorFlags::IncludeSuper); It; ++It)
					{
						FProperty* Property = *It;
						if (Property == nullptr)
						{
							continue;
						}
						FString Text;
						Property->ExportTextItem_Direct(Text, Property->ContainerPtrToValuePtr<void>(Row.Value), nullptr, nullptr, PPF_Copy | PPF_IncludeTransient);
						RowBackup.FieldTexts.Add(TPair<FString, FString>(Property->GetName(), MoveTemp(Text)));
					}
					TableBackup.Rows.Add(MoveTemp(RowBackup));
				}
				RollbackSnapshot.Tables.Add(MoveTemp(TableBackup));
			}
			else if (Asset.Kind == TEXT("data_asset"))
			{
				CaptureObjectProperties(LoadAssetObjectForScan(Asset.AssetPath));
			}
			else if (Asset.Kind == TEXT("blueprint"))
			{
				if (UBlueprint* Blueprint = Cast<UBlueprint>(LoadAssetObjectForScan(Asset.AssetPath)))
				{
					if (Blueprint->GeneratedClass != nullptr)
					{
						CaptureObjectProperties(Blueprint->GeneratedClass->GetDefaultObject());
					}
				}
			}
			else if (Asset.Kind == TEXT("struct"))
			{
				UUserDefinedStruct* OtherStruct = Cast<UUserDefinedStruct>(LoadAssetObjectForScan(Asset.AssetPath));
				if (OtherStruct != nullptr && OtherStruct != Struct)
				{
					FUdsStringsRollbackBackup Backup;
					Backup.StructPath = OtherStruct->GetPathName();
					for (const FStructVariableDescription& Var : FStructureEditorUtils::GetVarDesc(OtherStruct))
					{
						Backup.Entries.Add(Var.VarName, TPair<FString, FString>(Var.DefaultValue, Var.CurrentDefaultValue));
					}
					RollbackSnapshot.UdsStrings.Add(MoveTemp(Backup));
				}
			}
		}
	}

	auto RestoreRollbackSnapshot = [&]() -> bool
	{
		bool bComplete = true;
		for (FUdsStringsRollbackBackup& Backup : RollbackSnapshot.UdsStrings)
		{
			UUserDefinedStruct* OtherStruct = Cast<UUserDefinedStruct>(LoadAssetObjectForScan(Backup.StructPath));
			if (!IsValid(OtherStruct))
			{
				continue;
			}
			bool bChanged = false;
			for (FStructVariableDescription& Var : FStructureEditorUtils::GetVarDesc(OtherStruct))
			{
				if (const TPair<FString, FString>* Saved = Backup.Entries.Find(Var.VarName))
				{
					if (Var.DefaultValue != Saved->Key || Var.CurrentDefaultValue != Saved->Value)
					{
						Var.DefaultValue = Saved->Key;
						Var.CurrentDefaultValue = Saved->Value;
						bChanged = true;
					}
				}
			}
			if (bChanged)
			{
				FStructureEditorUtils::ModifyStructData(OtherStruct);
				FStructureEditorUtils::OnStructureChanged(OtherStruct);
			}
		}
		for (FPropertyRollbackBackup& Backup : RollbackSnapshot.Properties)
		{
			UObject* Object = ResolveReflectedSnapshotObject(Backup.ObjectPath);
			if (!IsValid(Object))
			{
				continue;
			}
			FProperty* Property = FindFProperty<FProperty>(Object->GetClass(), Backup.PropertyName);
			if (Property == nullptr)
			{
				continue;
			}
			void* Dest = Property->ContainerPtrToValuePtr<void>(Object);
			Property->DestroyValue(Dest);
			Property->InitializeValue(Dest);
			if (Property->ImportText_Direct(*Backup.ValueText, Dest, Object, PPF_Copy | PPF_IncludeTransient) == nullptr)
			{
				bComplete = false;
			}
		}
		for (FTableRollbackBackup& Backup : RollbackSnapshot.Tables)
		{
			UDataTable* Table = Cast<UDataTable>(LoadAssetObjectForScan(Backup.TablePath));
			UScriptStruct* CurrentRowStruct = Table != nullptr ? const_cast<UScriptStruct*>(Table->GetRowStruct()) : nullptr;
			if (Table == nullptr || CurrentRowStruct == nullptr)
			{
				continue;
			}
			Table->EmptyTable();
			for (const FTableRowRollbackBackup& Row : Backup.Rows)
			{
				void* Temp = FMemory::Malloc(CurrentRowStruct->GetStructureSize(), CurrentRowStruct->GetMinAlignment());
				CurrentRowStruct->InitializeStruct(Temp);
				for (const TPair<FString, FString>& Field : Row.FieldTexts)
				{
					FProperty* Property = FindFProperty<FProperty>(CurrentRowStruct, FName(*Field.Key));
					if (Property == nullptr)
					{
						continue;
					}
					if (Property->ImportText_Direct(*Field.Value, Property->ContainerPtrToValuePtr<void>(Temp), nullptr, PPF_Copy | PPF_IncludeTransient) == nullptr)
					{
						bComplete = false;
					}
				}
				Table->AddRow(Row.RowName, static_cast<const uint8*>(Temp), CurrentRowStruct);
				CurrentRowStruct->DestroyStruct(Temp);
				FMemory::Free(Temp);
			}
			Table->HandleDataTableChanged();
		}
		return bComplete;
	};

	const bool bOuterTransaction = GEditor != nullptr && GEditor->IsTransactionActive();
	Struct->SetFlags(RF_Transactional);
	if (Struct->EditorData != nullptr)
	{
		Struct->EditorData->SetFlags(RF_Transactional);
	}
	TUniquePtr<FScopedTransaction> Transaction = MakeUnique<FScopedTransaction>(
		FText::FromString(FString::Printf(TEXT("Cortex: Update User Struct %s"), *Struct->GetName())));
	const FGuid TransactionId = (!bOuterTransaction && GEditor != nullptr && GEditor->Trans != nullptr)
		? GEditor->Trans->GetUndoContext(false).TransactionId
		: FGuid();

	auto FindDescGuid = [](const UUserDefinedStruct* TargetStruct, const FString& FriendlyName) -> FGuid
	{
		for (const FStructVariableDescription& Var : FStructureEditorUtils::GetVarDesc(TargetStruct))
		{
			if (Var.FriendlyName.Equals(FriendlyName, ESearchCase::CaseSensitive))
			{
				return Var.VarGuid;
			}
		}
		return FGuid();
	};

	auto ApplyAdd = [&](const FAddPlan& Plan) -> bool
	{
		if (!FStructureEditorUtils::AddVariable(Struct, Plan.PinType))
		{
			Error = MakeInvalidField(FString::Printf(TEXT("Failed to add field '%s'"), *Plan.Spec.Name));
			return false;
		}
		if (Struct->Status == UDSS_Error)
		{
			Error = MakeCompileFailed(FString::Printf(TEXT("Struct compile failed after adding field '%s': %s"), *Plan.Spec.Name, *Struct->ErrorMessage));
			return false;
		}
		const FGuid Guid = FStructureEditorUtils::GetVarDesc(Struct).Last().VarGuid;
		if (!FStructureEditorUtils::RenameVariable(Struct, Guid, Plan.Spec.Name))
		{
			Error = MakeInvalidOperation(FString::Printf(TEXT("Failed to name added field '%s'"), *Plan.Spec.Name));
			return false;
		}
		if (Struct->Status == UDSS_Error)
		{
			Error = MakeCompileFailed(FString::Printf(TEXT("Struct compile failed after naming field '%s': %s"), *Plan.Spec.Name, *Struct->ErrorMessage));
			return false;
		}
		if (!ApplyFieldDefaultAndTooltip(Struct, Guid, Plan.Spec, Error))
		{
			return false;
		}
		const FStructVariableDescription* Desc = FStructureEditorUtils::GetVarDescByGuid(Struct, Guid);
		TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
		Op->SetStringField(TEXT("op"), TEXT("add"));
		Op->SetStringField(TEXT("name"), Plan.Spec.Name);
		Op->SetStringField(TEXT("type"), FormatType(Plan.PinType));
		Op->SetStringField(TEXT("guid"), Guid.ToString());
		Op->SetStringField(TEXT("property_name"), Desc ? Desc->VarName.ToString() : FString());
		OperationsJson.Add(MakeShared<FJsonValueObject>(Op));
		return true;
	};

	auto ApplyRemove = [&](const int32 SnapshotIndex) -> bool
	{
		if (!FStructureEditorUtils::RemoveVariable(Struct, Snapshot[SnapshotIndex].Guid))
		{
			Error = MakeInvalidOperation(FString::Printf(TEXT("Failed to remove field '%s'"), *Snapshot[SnapshotIndex].Name));
			return false;
		}
		if (Struct->Status == UDSS_Error)
		{
			Error = MakeCompileFailed(FString::Printf(TEXT("Struct compile failed after removing field '%s': %s"), *Snapshot[SnapshotIndex].Name, *Struct->ErrorMessage));
			return false;
		}
		TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
		Op->SetStringField(TEXT("op"), TEXT("remove"));
		Op->SetStringField(TEXT("name"), Snapshot[SnapshotIndex].Name);
		Op->SetStringField(TEXT("guid"), Snapshot[SnapshotIndex].Guid.ToString());
		Op->SetArrayField(TEXT("referencers"), AffectedJson);
		OperationsJson.Add(MakeShared<FJsonValueObject>(Op));
		return true;
	};

	auto ApplyRename = [&](const int32 SnapshotIndex) -> bool
	{
		if (!FStructureEditorUtils::RenameVariable(Struct, Snapshot[SnapshotIndex].Guid, RenameTargets[SnapshotIndex]))
		{
			Error = MakeInvalidField(FString::Printf(TEXT("Failed to rename field '%s' to '%s'"), *Snapshot[SnapshotIndex].Name, *RenameTargets[SnapshotIndex]));
			return false;
		}
		if (Struct->Status == UDSS_Error)
		{
			Error = MakeCompileFailed(FString::Printf(TEXT("Struct compile failed after renaming field '%s': %s"), *Snapshot[SnapshotIndex].Name, *Struct->ErrorMessage));
			return false;
		}
		const FStructVariableDescription* Desc = FStructureEditorUtils::GetVarDescByGuid(Struct, Snapshot[SnapshotIndex].Guid);
		TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
		Op->SetStringField(TEXT("op"), TEXT("rename"));
		Op->SetStringField(TEXT("from"), Snapshot[SnapshotIndex].Name);
		Op->SetStringField(TEXT("to"), RenameTargets[SnapshotIndex]);
		Op->SetStringField(TEXT("guid"), Snapshot[SnapshotIndex].Guid.ToString());
		Op->SetStringField(TEXT("property_name"), Desc ? Desc->VarName.ToString() : FString());
		OperationsJson.Add(MakeShared<FJsonValueObject>(Op));
		return true;
	};

	auto ApplyChangeType = [&](const int32 SnapshotIndex) -> bool
	{
		if (UserTypeSamePinType(Snapshot[SnapshotIndex].PinType, ChangeTypePins[SnapshotIndex]))
		{
			return true;
		}
		if (!FStructureEditorUtils::ChangeVariableType(Struct, Snapshot[SnapshotIndex].Guid, ChangeTypePins[SnapshotIndex]))
		{
			Error = MakeInvalidField(FString::Printf(TEXT("Failed to change type of field '%s'"), *Snapshot[SnapshotIndex].Name));
			return false;
		}
		if (Struct->Status == UDSS_Error)
		{
			Error = MakeCompileFailed(FString::Printf(TEXT("Struct compile failed after changing type of field '%s': %s"), *Snapshot[SnapshotIndex].Name, *Struct->ErrorMessage));
			return false;
		}
		const FStructVariableDescription* Desc = FStructureEditorUtils::GetVarDescByGuid(Struct, Snapshot[SnapshotIndex].Guid);
		TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
		Op->SetStringField(TEXT("op"), TEXT("change_type"));
		Op->SetStringField(TEXT("name"), Snapshot[SnapshotIndex].Name);
		Op->SetStringField(TEXT("from_type"), FormatType(Snapshot[SnapshotIndex].PinType));
		Op->SetStringField(TEXT("to_type"), FormatType(ChangeTypePins[SnapshotIndex]));
		Op->SetStringField(TEXT("guid"), Snapshot[SnapshotIndex].Guid.ToString());
		Op->SetStringField(TEXT("property_name"), Desc ? Desc->VarName.ToString() : FString());
		Op->SetBoolField(TEXT("default_reset"), true);
		OperationsJson.Add(MakeShared<FJsonValueObject>(Op));
		return true;
	};

	auto RestoreStructDescriptions = [&]()
	{
		if (UUserDefinedStructEditorData* EditorData = Cast<UUserDefinedStructEditorData>(Struct->EditorData))
		{
			EditorData->VariablesDescriptions = OriginalVarDescriptions;
			FStructureEditorUtils::ModifyStructData(Struct);
			FStructureEditorUtils::OnStructureChanged(Struct);
			Struct->MarkPackageDirty();
		}
	};
	auto FailApply = [&](const FCortexCommandResult& Result)
	{
		bool bUndone = false;
		if (Transaction.IsValid())
		{
			Transaction.Reset();
			if (!bOuterTransaction && TransactionId.IsValid() && GEditor != nullptr && GEditor->Trans != nullptr
				&& GEditor->Trans->GetUndoContext(false).TransactionId == TransactionId)
			{
				bUndone = GEditor->UndoTransaction(/*bCanRedo=*/false);
			}
		}
		if (!bUndone)
		{
			RestoreStructDescriptions();
		}
		FCortexCommandResult FinalResult = Result;
		if (!RestoreRollbackSnapshot())
		{
			FinalResult.ErrorMessage = FString::Printf(
				TEXT("%s; dependent value rollback was incomplete"), *FinalResult.ErrorMessage);
		}
		return FinalResult;
	};
	if (bAllCurrentRemoved)
	{
		for (const FAddPlan& Plan : AddPlans)
		{
			if (!ApplyAdd(Plan))
			{
				return FailApply(Error);
			}
		}
		for (const int32 Index : RemoveIndices)
		{
			if (!ApplyRemove(Index))
			{
				return FailApply(Error);
			}
		}
	}
	else
	{
		for (const int32 Index : RemoveIndices)
		{
			if (!ApplyRemove(Index))
			{
				return FailApply(Error);
			}
		}
		for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
		{
			if (FieldOps[Index] == EFieldOp::Rename && !ApplyRename(Index))
			{
				return FailApply(Error);
			}
		}
		for (const FAddPlan& Plan : AddPlans)
		{
			if (!ApplyAdd(Plan))
			{
				return FailApply(Error);
			}
		}
		for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
		{
			if (FieldOps[Index] == EFieldOp::ChangeType && !ApplyChangeType(Index))
			{
				return FailApply(Error);
			}
		}
	}

#if WITH_DEV_AUTOMATION_TESTS
	if (GFailUpdateStructAfterMutationForTest)
	{
		return FailApply(MakeInvalidOperation(TEXT("Test-injected late struct failure")));
	}
#endif
	if (Struct->Status == UDSS_Error)
	{
		return FailApply(MakeCompileFailed(FString::Printf(TEXT("Struct compile failed: %s"), *Struct->ErrorMessage)));
	}

	RefreshDependents(AffectedAssets, DependentsJson, StaleJson);

	FString SaveError;
	const bool bSaved = bSave ? UserTypeSaveAssetPackage(Struct, SaveError) : false;
	if (bSave && !bSaved)
	{
		return MakeSaveFailed(SaveError);
	}
	if (bSave)
	{
		FCortexEditorUtils::NotifyAssetModified(Struct);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Struct->GetPathName());
	Data->SetStringField(TEXT("kind"), TEXT("struct"));
	Data->SetBoolField(TEXT("dry_run"), false);
	Data->SetBoolField(TEXT("applied"), true);
	Data->SetBoolField(TEXT("would_apply"), false);
	Data->SetBoolField(TEXT("saved"), bSave && bSaved);
	Data->SetArrayField(TEXT("operations"), OperationsJson);
	Data->SetArrayField(TEXT("affected_assets"), AffectedJson);
	Data->SetArrayField(TEXT("dependents"), DependentsJson);
	Data->SetArrayField(TEXT("stale_dependents"), StaleJson);
	Data->SetArrayField(TEXT("fields"), StructFieldsToJson(Struct));
	Data->SetArrayField(TEXT("warnings"), StringsToJsonValues(Warnings));
	FinalizeBoundedUserTypeResponse(Data, OperationsJson, OutPath, ResolvedOutPath);
	return FCortexCommandRouter::Success(Data);
}

#if WITH_DEV_AUTOMATION_TESTS
void FCortexDataUserTypeOps::SetFailUpdateStructAfterMutationForTest(const bool bEnable)
{
	CortexDataUserTypePrivate::GFailUpdateStructAfterMutationForTest = bEnable;
}
#endif

FCortexCommandResult FCortexDataUserTypeOps::CreateUserEnum(const TSharedPtr<FJsonObject>& Params)
{
	using namespace CortexDataUserTypePrivate;

	FString AssetPath;
	bool bDryRun = false;
	FCortexCommandResult Error;
	if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, Error)
		|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, Error))
	{
		return Error;
	}

	if (!Params->HasField(TEXT("values")))
	{
		return MakeInvalidField(TEXT("Missing required param: values"));
	}
	TArray<FEnumValueSpec> Specs;
	if (!ParseEnumValueSpecs(Params, TEXT("values"), false, Specs, Error))
	{
		return Error;
	}
	if (!ValidateNewEnumSpecsPre(Specs, Error))
	{
		return Error;
	}

	FString PackagePath;
	FString ObjectPath;
	FString AssetName;
	FString PackageFilename;
	if (!PrepareCreatePath(AssetPath, PackagePath, ObjectPath, AssetName, PackageFilename, Error))
	{
		return Error;
	}
	FString EnumNameError;
	if (!ValidateNewEnumAssetNameLength(AssetName, EnumNameError))
	{
		return MakeInvalidField(EnumNameError);
	}

	if (bDryRun)
	{
		FScopedProbeTransactionGuard ProbeGuard;
		const FString ProbePackageName = MakeProbePackageName(TEXT("CortexUserTypeEnumProbe"));
		UPackage* ProbePackage = CreatePackage(*ProbePackageName);
		if (ProbePackage == nullptr)
		{
			return MakeInvalidOperation(TEXT("Failed to create a validation probe package"));
		}
		UEnum* Created = FEnumEditorUtils::CreateUserDefinedEnum(
			ProbePackage, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
		UUserDefinedEnum* Probe = Cast<UUserDefinedEnum>(Created);
		if (Probe == nullptr)
		{
			if (Created)
			{
				Created->MarkAsGarbage();
			}
			ProbePackage->MarkAsGarbage();
			return MakeInvalidOperation(TEXT("Failed to create a user-defined enum validation probe"));
		}
		ClearProbeTransactionalFlags(Probe);
		FCortexCommandResult ApplyError;
		const bool bApplied = ApplyNewEnumValues(Probe, Specs, ApplyError);
		const TArray<TSharedPtr<FJsonValue>> ValuesJson = EnumValuesToJson(Probe);
		DiscardCreatedObject(Probe);
		if (!bApplied)
		{
			return ApplyError;
		}
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), ObjectPath);
		Data->SetStringField(TEXT("kind"), TEXT("enum"));
		Data->SetBoolField(TEXT("created"), false);
		Data->SetBoolField(TEXT("dry_run"), true);
		Data->SetBoolField(TEXT("would_create"), true);
		Data->SetArrayField(TEXT("values"), ValuesJson);
		return FCortexCommandRouter::Success(Data);
	}

	FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("Cortex: Create User Enum %s"), *AssetName)));
	UPackage* Package = CreatePackage(*PackagePath);
	// Creation starts without RF_Transactional so display-name setters cannot create a standard
	// UEnum transaction record (UEnum::Serialize asserts on transaction reload); the flag is
	// restored after the mutation block and the creation transaction has no enum record.
	UEnum* Created = FEnumEditorUtils::CreateUserDefinedEnum(
		Package, FName(*AssetName), RF_Public | RF_Standalone);
	UUserDefinedEnum* NewEnum = Cast<UUserDefinedEnum>(Created);
	if (NewEnum == nullptr)
	{
		if (Created)
		{
			Created->MarkAsGarbage();
		}
		if (Package)
		{
			Package->MarkAsGarbage();
		}
		return MakeInvalidOperation(TEXT("Failed to create a user-defined enum asset"));
	}

	FCortexCommandResult ApplyError;
	bool bApplied = false;
	{
		FScopedEnumTransactionSuppression EnumFlagGuard(NewEnum);
		bApplied = ApplyNewEnumValues(NewEnum, Specs, ApplyError);
	}
	if (!bApplied)
	{
		Transaction.Cancel();
		DiscardCreatedObject(NewEnum, PackageFilename);
		return ApplyError;
	}
	NewEnum->SetFlags(RF_Transactional);

	FAssetRegistryModule::AssetCreated(NewEnum);
	FString SaveError;
	if (!UserTypeSaveAssetPackage(NewEnum, SaveError))
	{
		Transaction.Cancel();
		DiscardCreatedObject(NewEnum, PackageFilename);
		return MakeSaveFailed(SaveError);
	}
	FCortexEditorUtils::NotifyAssetModified(NewEnum);

	UE_LOG(LogCortexData, Log, TEXT("Created user-defined enum: %s"), *NewEnum->GetPathName());

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), NewEnum->GetPathName());
	Data->SetStringField(TEXT("kind"), TEXT("enum"));
	Data->SetBoolField(TEXT("created"), true);
	Data->SetBoolField(TEXT("dry_run"), false);
	Data->SetBoolField(TEXT("would_create"), false);
	Data->SetArrayField(TEXT("values"), EnumValuesToJson(NewEnum));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataUserTypeOps::GetUserEnum(const TSharedPtr<FJsonObject>& Params)
{
	using namespace CortexDataUserTypePrivate;

	FString AssetPath;
	FCortexCommandResult Error;
	if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, Error))
	{
		return Error;
	}

	FString ObjectPath;
	UObject* Object = nullptr;
	if (!LoadUserTypeObject(AssetPath, ObjectPath, Object, Error))
	{
		return Error;
	}
	UUserDefinedEnum* Enum = Cast<UUserDefinedEnum>(Object);
	if (Enum == nullptr)
	{
		return MakeInvalidOperation(FString::Printf(
			TEXT("Asset '%s' is not a user-defined enum (found %s)"), *ObjectPath, *Object->GetClass()->GetName()));
	}

	const TArray<TSharedPtr<FJsonValue>> ValuesJson = EnumValuesToJson(Enum);
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Enum->GetPathName());
	Data->SetStringField(TEXT("name"), Enum->GetName());
	Data->SetStringField(TEXT("kind"), TEXT("enum"));
	Data->SetNumberField(TEXT("value_count"), ValuesJson.Num());
	Data->SetArrayField(TEXT("values"), ValuesJson);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataUserTypeOps::UpdateUserEnum(const TSharedPtr<FJsonObject>& Params)
{
	using namespace CortexDataUserTypePrivate;

	FString AssetPath;
	bool bDryRun = false;
	bool bSave = true;
	bool bForce = false;
	FCortexCommandResult Error;
	if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, Error)
		|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, Error)
		|| !ReadBoolParam(Params, TEXT("save"), true, bSave, Error)
		|| !ReadBoolParam(Params, TEXT("force"), false, bForce, Error))
	{
		return Error;
	}
	FString OutPath;
	FCortexResolvedFilePath ResolvedOutPath;
	if (!ParseOptionalOutPathParam(Params, OutPath, ResolvedOutPath, Error))
	{
		return Error;
	}

	TArray<FEnumValueSpec> AddSpecs;
	TArray<TPair<FString, FString>> RenamePairs;
	TArray<FString> RemoveNames;
	if (!ParseEnumValueSpecs(Params, TEXT("add"), true, AddSpecs, Error)
		|| !ReadStringMapParam(Params, TEXT("rename"), RenamePairs, Error)
		|| !ReadStringArrayParam(Params, TEXT("remove"), RemoveNames, Error))
	{
		return Error;
	}
	if (AddSpecs.Num() == 0 && RenamePairs.Num() == 0 && RemoveNames.Num() == 0)
	{
		return MakeInvalidField(TEXT("At least one of add, rename or remove is required"));
	}

	FString ObjectPath;
	UObject* Object = nullptr;
	if (!LoadUserTypeObject(AssetPath, ObjectPath, Object, Error))
	{
		return Error;
	}
	UUserDefinedEnum* Enum = Cast<UUserDefinedEnum>(Object);
	if (Enum == nullptr)
	{
		return MakeInvalidOperation(FString::Printf(
			TEXT("Asset '%s' is not a user-defined enum (found %s)"), *ObjectPath, *Object->GetClass()->GetName()));
	}

	const TArray<FEnumValueSnapshot> Snapshot = SnapshotEnumValues(Enum);

	enum class EEnumOpKind : uint8 { None, Rename, Remove };
	TArray<EEnumOpKind> ValueOps;
	ValueOps.Init(EEnumOpKind::None, Snapshot.Num());
	TArray<FString> RenameDisplays;
	RenameDisplays.Init(FString(), Snapshot.Num());

	TArray<int32> RemoveIndices;
	for (const FString& Key : RemoveNames)
	{
		FString KeyError;
		const int32 Index = ResolveEnumValueKey(Snapshot, Key, KeyError);
		if (Index == INDEX_NONE)
		{
			return MakeInvalidField(KeyError);
		}
		if (ValueOps[Index] != EEnumOpKind::None)
		{
			return MakeInvalidField(FString::Printf(TEXT("Enum value '%s' appears in more than one of rename and remove"), *Snapshot[Index].Name));
		}
		ValueOps[Index] = EEnumOpKind::Remove;
		RemoveIndices.Add(Index);
	}

	for (const TPair<FString, FString>& Pair : RenamePairs)
	{
		FString KeyError;
		const int32 Index = ResolveEnumValueKey(Snapshot, Pair.Key, KeyError);
		if (Index == INDEX_NONE)
		{
			return MakeInvalidField(KeyError);
		}
		if (ValueOps[Index] != EEnumOpKind::None)
		{
			return MakeInvalidField(FString::Printf(TEXT("Enum value '%s' appears in more than one of rename and remove"), *Snapshot[Index].Name));
		}
		FString DisplayError;
		if (!ValidateEnumDisplayName(Pair.Value, DisplayError))
		{
			return MakeInvalidField(DisplayError);
		}
		if (Pair.Value.Equals(Snapshot[Index].DisplayName, ESearchCase::CaseSensitive))
		{
			continue;
		}
		ValueOps[Index] = EEnumOpKind::Rename;
		RenameDisplays[Index] = Pair.Value;
	}

	// Validate adds, renames and count against the apply order (adds, then renames, then removals) and
	// the engine's case-insensitive display-name uniqueness rule in SetEnumeratorDisplayName.
	const int32 IntermediateCount = Snapshot.Num() + AddSpecs.Num();
	if (IntermediateCount > MaxUserEnumValues)
	{
		return MakeInvalidField(FString::Printf(
			TEXT("Applying %d addition(s) before removals would exceed the %d-value limit (current values: %d); remove values in a separate update first"),
			AddSpecs.Num(), MaxUserEnumValues, Snapshot.Num()));
	}
	const int32 FinalCount = Snapshot.Num() - RemoveIndices.Num() + AddSpecs.Num();
	if (FinalCount < 1)
	{
		return MakeInvalidOperation(TEXT("Cannot remove every enum value"));
	}
	if (FinalCount > MaxUserEnumValues)
	{
		return MakeInvalidField(FString::Printf(TEXT("User-defined enums support at most %d values (would be %d)"), MaxUserEnumValues, FinalCount));
	}
	{
		TSet<FString> ExistingTokens;
		TSet<FString> TakenDisplays;
		for (const FEnumValueSnapshot& Value : Snapshot)
		{
			ExistingTokens.Add(Value.Name.ToLower());
			TakenDisplays.Add(Value.DisplayName.ToLower());
		}
		if (Enum->NumEnums() > Snapshot.Num())
		{
			TakenDisplays.Add(Enum->GetDisplayNameTextByIndex(Enum->NumEnums() - 1).ToString().ToLower());
		}
		TSet<FString> AddedTokens;
		for (const FEnumValueSpec& Spec : AddSpecs)
		{
			FString NameError;
			if (!ValidateEnumTokenName(Spec.Name, NameError))
			{
				return MakeInvalidField(NameError);
			}
			if (!ValidateEnumTokenLength(Enum, Spec.Name, NameError))
			{
				return MakeInvalidField(NameError);
			}
			if (!FEnumEditorUtils::IsProperNameForUserDefinedEnumerator(Enum, Spec.Name))
			{
				return MakeInvalidField(FString::Printf(TEXT("Invalid enum value name '%s': already in use or not a valid enumerator name"), *Spec.Name));
			}
			const FString LowerToken = Spec.Name.ToLower();
			if (ExistingTokens.Contains(LowerToken))
			{
				return MakeInvalidField(FString::Printf(TEXT("Enum value name '%s' already exists"), *Spec.Name));
			}
			if (AddedTokens.Contains(LowerToken))
			{
				return MakeInvalidField(FString::Printf(TEXT("Duplicate added enum value name '%s'"), *Spec.Name));
			}
			AddedTokens.Add(LowerToken);
			const FString Display = Spec.bHasDisplayName ? Spec.DisplayName : Spec.Name;
			FString DisplayError;
			if (!ValidateEnumDisplayName(Display, DisplayError))
			{
				return MakeInvalidField(DisplayError);
			}
			const FString LowerDisplay = Display.ToLower();
			if (TakenDisplays.Contains(LowerDisplay))
			{
				return MakeInvalidField(FString::Printf(TEXT("Enum display name '%s' already exists"), *Display));
			}
			TakenDisplays.Add(LowerDisplay);
		}
		for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
		{
			if (ValueOps[Index] != EEnumOpKind::Rename)
			{
				continue;
			}
			const FString& NewDisplay = RenameDisplays[Index];
			TakenDisplays.Remove(Snapshot[Index].DisplayName.ToLower());
			const FString LowerNewDisplay = NewDisplay.ToLower();
			if (TakenDisplays.Contains(LowerNewDisplay))
			{
				return MakeInvalidField(FString::Printf(TEXT("Enum display name '%s' already exists"), *NewDisplay));
			}
			TakenDisplays.Add(LowerNewDisplay);
		}
		{
			TArray<FName> AddedFullNames;
			AddedFullNames.Reserve(AddSpecs.Num());
			for (const FEnumValueSpec& Spec : AddSpecs)
			{
				AddedFullNames.Add(FName(*Enum->GenerateFullEnumName(*Spec.Name)));
			}

			// ApplyEnumDisplayNames runs after additions and before removals, so validate that
			// intermediate shape; then also validate the final surviving shape.
			TArray<FName> ApplyStageNames;
			ApplyStageNames.Reserve(Snapshot.Num() + AddedFullNames.Num());
			for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
			{
				ApplyStageNames.Add(Enum->GetNameByIndex(Index));
			}
			ApplyStageNames.Append(AddedFullNames);

			TArray<FName> FinalNames;
			FinalNames.Reserve(FinalCount);
			for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
			{
				if (ValueOps[Index] != EEnumOpKind::Remove)
				{
					FinalNames.Add(Enum->GetNameByIndex(Index));
				}
			}
			FinalNames.Append(AddedFullNames);

			FString ApplySentinelDisplay;
			FString FinalSentinelDisplay;
			if (!ComputeUserEnumSentinelOrError(Enum, ApplyStageNames, ApplySentinelDisplay, Error)
				|| !ComputeUserEnumSentinelOrError(Enum, FinalNames, FinalSentinelDisplay, Error))
			{
				return Error;
			}
			// Simulate every descending removal stage so an intermediate sentinel name can never
			// exceed the FName limit after the target was already mutated.
			{
				TArray<FName> StageNames = ApplyStageNames;
				TArray<int32> DescendingRemoves = RemoveIndices;
				DescendingRemoves.Sort([](const int32 A, const int32 B) { return A > B; });
				for (const int32 RemoveIndex : DescendingRemoves)
				{
					if (StageNames.IsValidIndex(RemoveIndex))
					{
						StageNames.RemoveAt(RemoveIndex);
					}
					FString StageSentinelDisplay;
					if (!ComputeUserEnumSentinelOrError(Enum, StageNames, StageSentinelDisplay, Error))
					{
						return Error;
					}
				}
			}
			auto FindSentinelCollision = [&](const FString& Display, const bool bCheckFinal, FString& OutSentinel) -> bool
			{
				const FString LowerDisplay = Display.ToLower();
				if (LowerDisplay == ApplySentinelDisplay.ToLower())
				{
					OutSentinel = ApplySentinelDisplay;
					return true;
				}
				if (bCheckFinal && LowerDisplay == FinalSentinelDisplay.ToLower())
				{
					OutSentinel = FinalSentinelDisplay;
					return true;
				}
				return false;
			};
			for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
			{
				const FString& Display = ValueOps[Index] == EEnumOpKind::Rename ? RenameDisplays[Index] : Snapshot[Index].DisplayName;
				FString CollisionSentinel;
				if (FindSentinelCollision(Display, ValueOps[Index] != EEnumOpKind::Remove, CollisionSentinel))
				{
					return MakeInvalidField(FString::Printf(
						TEXT("Enum display name '%s' is reserved for the enum sentinel"), *CollisionSentinel));
				}
			}
			for (const FEnumValueSpec& Spec : AddSpecs)
			{
				const FString Display = Spec.bHasDisplayName ? Spec.DisplayName : Spec.Name;
				FString CollisionSentinel;
				if (FindSentinelCollision(Display, true, CollisionSentinel))
				{
					return MakeInvalidField(FString::Printf(
						TEXT("Enum display name '%s' is reserved for the enum sentinel"), *CollisionSentinel));
				}
			}
		}
	}

	// Compute final ordering / values and renumbering.
	struct FFinalEnumValue
	{
		FString Name;
		FString DisplayName;
		int64 Value = 0;
		bool bHidden = false;
		int64 OldValue = INDEX_NONE;
		int32 OldIndex = INDEX_NONE;
	};
	TArray<FFinalEnumValue> FinalValues;
	TArray<TSharedPtr<FJsonValue>> RenumberedJson;
	TSet<int64> ChangedOldValues;
	for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
	{
		if (ValueOps[Index] == EEnumOpKind::Remove)
		{
			ChangedOldValues.Add(Snapshot[Index].Value);
			continue;
		}
		FFinalEnumValue Value;
		Value.Name = Snapshot[Index].Name;
		Value.DisplayName = ValueOps[Index] == EEnumOpKind::Rename ? RenameDisplays[Index] : Snapshot[Index].DisplayName;
		Value.Value = FinalValues.Num();
		Value.bHidden = Snapshot[Index].bHidden;
		Value.OldValue = Snapshot[Index].Value;
		Value.OldIndex = Index;
		if (Value.OldValue != Value.Value)
		{
			ChangedOldValues.Add(Value.OldValue);
			TSharedRef<FJsonObject> RenumberEntry = MakeShared<FJsonObject>();
			RenumberEntry->SetStringField(TEXT("name"), Value.Name);
			RenumberEntry->SetNumberField(TEXT("old_value"), static_cast<double>(Value.OldValue));
			RenumberEntry->SetNumberField(TEXT("new_value"), static_cast<double>(Value.Value));
			RenumberedJson.Add(MakeShared<FJsonValueObject>(RenumberEntry));
		}
		FinalValues.Add(MoveTemp(Value));
	}
	for (const FEnumValueSpec& Spec : AddSpecs)
	{
		FFinalEnumValue Value;
		Value.Name = Spec.Name;
		Value.DisplayName = Spec.bHasDisplayName ? Spec.DisplayName : Spec.Name;
		Value.Value = FinalValues.Num();
		Value.bHidden = false;
		FinalValues.Add(MoveTemp(Value));
	}

	TArray<TSharedPtr<FJsonValue>> FinalValuesJson;
	for (const FFinalEnumValue& Value : FinalValues)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), Value.Name);
		Entry->SetStringField(TEXT("display_name"), Value.DisplayName);
		Entry->SetNumberField(TEXT("value"), static_cast<double>(Value.Value));
		Entry->SetBoolField(TEXT("hidden"), Value.bHidden);
		FinalValuesJson.Add(MakeShared<FJsonValueObject>(Entry));
	}

	const TArray<FAffectedAsset> AffectedAssets = CollectAffectedAssets(Enum->GetPathName());
	const TArray<TSharedPtr<FJsonValue>> AffectedJson = AffectedAssetsToJson(AffectedAssets);

	TArray<FEnumUsage> AllUsages;
	const bool bNeedsRenameUsages = ValueOps.Contains(EEnumOpKind::Rename);
	if (RemoveIndices.Num() > 0 || bNeedsRenameUsages)
	{
		CollectEnumUsages(Enum, AffectedAssets, AllUsages);
	}

	// Filter usages by value.
	auto UsagesForValues = [&AllUsages](const TSet<int64>& Values) -> TArray<TSharedPtr<FJsonValue>>
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		TArray<FString> Keys;
		for (const FEnumUsage& Usage : AllUsages)
		{
			if (Values.Contains(Usage.Value))
			{
				AppendUsageJson(Usage, Out, Keys);
			}
		}
		return Out;
	};

	const TArray<TSharedPtr<FJsonValue>> ChangedUsageJson = UsagesForValues(ChangedOldValues);
	if (RemoveIndices.Num() > 0 && !bForce && ChangedUsageJson.Num() > 0)
	{
		TArray<FString> RemovedValueNames;
		for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
		{
			if (ValueOps[Index] == EEnumOpKind::Remove)
			{
				RemovedValueNames.Add(Snapshot[Index].Name);
			}
		}
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("asset_path"), Enum->GetPathName());
		Details->SetArrayField(TEXT("removed_values"), StringsToJsonValues(RemovedValueNames));
		Details->SetArrayField(TEXT("renumbering"), RenumberedJson);
		Details->SetArrayField(TEXT("referencers"), ChangedUsageJson);
		Details->SetNumberField(TEXT("usage_count"), ChangedUsageJson.Num());
		return FCortexCommandRouter::Error(
			CortexErrorCodes::HasReferences,
			FString::Printf(
				TEXT("Cannot remove enum value(s) %s: %d reference(s) use values whose meaning changes; pass force=true to remove and remap"),
				*FString::Join(RemovedValueNames, TEXT(", ")),
				ChangedUsageJson.Num()),
			Details);
	}

	auto BuildOperationJsonForValue = [&](const int32 SnapshotIndex, const bool bIncludeDetails) -> TSharedPtr<FJsonObject>
	{
		if (ValueOps[SnapshotIndex] == EEnumOpKind::Remove)
		{
			TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
			Op->SetStringField(TEXT("op"), TEXT("remove"));
			Op->SetStringField(TEXT("name"), Snapshot[SnapshotIndex].Name);
			Op->SetNumberField(TEXT("value"), static_cast<double>(Snapshot[SnapshotIndex].Value));
			Op->SetArrayField(TEXT("renumbered"), RenumberedJson);
			if (bIncludeDetails)
			{
				Op->SetArrayField(TEXT("referencers"), ChangedUsageJson);
			}
			return Op;
		}
		if (ValueOps[SnapshotIndex] == EEnumOpKind::Rename)
		{
			TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
			Op->SetStringField(TEXT("op"), TEXT("rename"));
			Op->SetStringField(TEXT("name"), Snapshot[SnapshotIndex].Name);
			Op->SetStringField(TEXT("old_display_name"), Snapshot[SnapshotIndex].DisplayName);
			Op->SetStringField(TEXT("new_display_name"), RenameDisplays[SnapshotIndex]);
			if (bIncludeDetails)
			{
				Op->SetArrayField(TEXT("referencers"), UsagesForValues(TSet<int64>{ Snapshot[SnapshotIndex].Value }));
			}
			return Op;
		}
		return nullptr;
	};

	// Compute the row remap plan and validate hashed container constraints before preview so dry_run
	// reports the same refusal as apply.
	const int64 NewMaxValue = FinalValues.Num();
	TMap<int64, int64> OldToNew;
	for (const FFinalEnumValue& Value : FinalValues)
	{
		if (Value.OldIndex != INDEX_NONE && Value.OldValue != Value.Value)
		{
			OldToNew.Add(Value.OldValue, Value.Value);
		}
	}
	for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
	{
		if (ValueOps[Index] == EEnumOpKind::Remove)
		{
			OldToNew.Add(Snapshot[Index].Value, NewMaxValue);
		}
	}
	const bool bRewriteRows = AddSpecs.Num() > 0 || (RemoveIndices.Num() > 0 && bForce);
	const bool bRemapsValues = AddSpecs.Num() > 0 || RemoveIndices.Num() > 0;
	const FUserEnumStateSnapshot EnumStateBefore = CaptureEnumState(Enum, AffectedAssets);
	if (bRemapsValues)
	{
		FString PreflightError;
		if (!PreflightDataTableEnumRemap(AffectedAssets, Enum, OldToNew, Snapshot.Num(), NewMaxValue, PreflightError))
		{
			return MakeInvalidOperation(PreflightError);
		}
		if (!PreflightReflectedEnumRemap(EnumStateBefore.ReflectedValues, OldToNew, Snapshot.Num(), NewMaxValue, PreflightError))
		{
			return MakeInvalidOperation(PreflightError);
		}
		if (!PreflightUdsDefaultEnumRemap(EnumStateBefore.UdsDefaults, OldToNew, Snapshot.Num(), NewMaxValue, PreflightError))
		{
			return MakeInvalidOperation(PreflightError);
		}
	}

	TArray<TSharedPtr<FJsonValue>> PreviewOps;
	for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
	{
		if (ValueOps[Index] != EEnumOpKind::None)
		{
			if (TSharedPtr<FJsonObject> Op = BuildOperationJsonForValue(Index, true))
			{
				PreviewOps.Add(MakeShared<FJsonValueObject>(Op.ToSharedRef()));
			}
		}
	}
	{
		int64 NextValue = FinalValues.Num() - AddSpecs.Num();
		for (const FEnumValueSpec& Spec : AddSpecs)
		{
			TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
			Op->SetStringField(TEXT("op"), TEXT("add"));
			Op->SetStringField(TEXT("name"), Spec.Name);
			Op->SetStringField(TEXT("display_name"), Spec.bHasDisplayName ? Spec.DisplayName : Spec.Name);
			Op->SetNumberField(TEXT("value"), static_cast<double>(NextValue++));
			PreviewOps.Add(MakeShared<FJsonValueObject>(Op));
		}
	}

	if (bDryRun)
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), Enum->GetPathName());
		Data->SetStringField(TEXT("kind"), TEXT("enum"));
		Data->SetBoolField(TEXT("dry_run"), true);
		Data->SetBoolField(TEXT("applied"), false);
		Data->SetBoolField(TEXT("would_apply"), true);
		Data->SetBoolField(TEXT("saved"), false);
		Data->SetArrayField(TEXT("operations"), PreviewOps);
		Data->SetArrayField(TEXT("affected_assets"), AffectedJson);
		Data->SetArrayField(TEXT("dependents"), TArray<TSharedPtr<FJsonValue>>());
		Data->SetArrayField(TEXT("stale_dependents"), TArray<TSharedPtr<FJsonValue>>());
		Data->SetArrayField(TEXT("values"), FinalValuesJson);
		Data->SetArrayField(TEXT("warnings"), TArray<TSharedPtr<FJsonValue>>());
		FinalizeBoundedUserTypeResponse(Data, PreviewOps, OutPath, ResolvedOutPath);
		return FCortexCommandRouter::Success(Data);
	}

	TArray<FString> Warnings;
	TArray<TSharedPtr<FJsonValue>> OperationsJson;
	TArray<TSharedPtr<FJsonValue>> DependentsJson;
	TArray<TSharedPtr<FJsonValue>> StaleJson;
	TArray<TWeakObjectPtr<UDataTable>> ChangedTables;

	// Standard transaction serialization of UUserDefinedEnum asserts when loading its Names; record
	// the enum state as a custom change instead and suppress UEnum::Modify capture for this scope.
	FScopedEnumTransactionSuppression EnumFlagGuard(Enum);
	const FScopedUdsTransactionSuppression UdsFlagGuard(AffectedAssets);
	FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("Cortex: Update User Enum %s"), *Enum->GetName())));
	auto FailApply = [&](const FCortexCommandResult& Result)
	{
		RestoreEnumState(Enum, EnumStateBefore);
		Transaction.Cancel();
		return Result;
	};

	TArray<FName> ExistingFullNames;
	ExistingFullNames.Reserve(Snapshot.Num());
	for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
	{
		ExistingFullNames.Add(Enum->GetNameByIndex(Index));
	}

	// Adds: let the engine's own add path run so BroadcastChanges resolves old _MAX values to the new
	// _MAX (data resolution is skipped by SetEnumeratorDisplayName), then replace the generated
	// temporary tokens with the requested tokens while keeping the sequential values.
	if (AddSpecs.Num() > 0)
	{
		RefreshAffectedUdsDefaultStrings(AffectedAssets);
		for (int32 AddIndex = 0; AddIndex < AddSpecs.Num(); ++AddIndex)
		{
			FEnumEditorUtils::AddNewEnumeratorForUserDefinedEnum(Enum);
		}
		TArray<TPair<FName, int64>> Names;
		Names.Reserve(Snapshot.Num() + AddSpecs.Num());
		int64 NextValue = 0;
		for (const FName& FullName : ExistingFullNames)
		{
			Names.Emplace(FullName, NextValue++);
		}
		for (const FEnumValueSpec& Spec : AddSpecs)
		{
			const FString FullName = Enum->GenerateFullEnumName(*Spec.Name);
			Names.Emplace(FName(*FullName), NextValue++);
		}
		Enum->Modify();
		if (!Enum->SetEnums(Names, UEnum::ECppForm::Namespaced, UEnum::EUnderlyingType::uint8, EEnumFlags::None, UEnum::EAddMaxKeyIfMissing::Yes))
		{
			return FailApply(MakeInvalidOperation(TEXT("Failed to append enum values: enumerator name collides with the generated _MAX entry")));
		}
		FEnumEditorUtils::EnsureAllDisplayNamesExist(Enum);
		Enum->MarkPackageDirty();
	}

	// Apply final display names (renames and additions) in an order that never collides with an
	// intermediate name; removed values keep their old display names until removal below.
	{
		TArray<TPair<int32, FString>> DesiredDisplays;
		DesiredDisplays.Reserve(Snapshot.Num() + AddSpecs.Num());
		for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
		{
			if (ValueOps[Index] == EEnumOpKind::Remove)
			{
				continue;
			}
			DesiredDisplays.Emplace(Index, ValueOps[Index] == EEnumOpKind::Rename ? RenameDisplays[Index] : Snapshot[Index].DisplayName);
		}
		for (int32 AddIndex = 0; AddIndex < AddSpecs.Num(); ++AddIndex)
		{
			const FEnumValueSpec& Spec = AddSpecs[AddIndex];
			DesiredDisplays.Emplace(Snapshot.Num() + AddIndex, Spec.bHasDisplayName ? Spec.DisplayName : Spec.Name);
		}
		FCortexCommandResult DisplayError;
		if (!ApplyEnumDisplayNames(Enum, DesiredDisplays, DisplayError))
		{
			return FailApply(DisplayError);
		}
		Enum->MarkPackageDirty();
	}

	// DataTable rows use old numeric values until this point; rewrite them after all validation and
	// enum-shaping steps that can fail, but before removal BroadcastChanges.
	if (bRewriteRows)
	{
		FString RewriteError;
		if (!RewriteDataTableEnumValues(AffectedAssets, Enum, OldToNew, Snapshot.Num(), NewMaxValue, Warnings, ChangedTables, RewriteError))
		{
			return FailApply(MakeInvalidOperation(RewriteError));
		}
		if (RemoveIndices.Num() > 0 && bForce)
		{
			Warnings.Add(TEXT("Forced enum removal: DataTable rows using removed values were set to the _MAX value; rows using renumbered surviving values were updated."));
		}
	}

	// Removes: descending original indices so earlier indices stay valid; the engine remaps UObject
	// properties/UDS defaults through BroadcastChanges (removed values map to _MAX).
	{
		TArray<int32> DescendingRemoves = RemoveIndices;
		DescendingRemoves.Sort([](const int32 A, const int32 B) { return A > B; });
		if (RemoveIndices.Num() > 0)
		{
			RefreshAffectedUdsDefaultStrings(AffectedAssets);
		}
		for (const int32 Index : DescendingRemoves)
		{
			FEnumEditorUtils::RemoveEnumeratorFromUserDefinedEnum(Enum, Index);
			Enum->MarkPackageDirty();
		}
	}

	// Explicitly remap reflected cells from the before-snapshot because the engine BroadcastChanges
	// path only covers direct enum properties, not arrays/maps/structs.
	if (bRemapsValues)
	{
		ApplyReflectedEnumRemap(Enum, EnumStateBefore.ReflectedValues, OldToNew, Snapshot.Num(), NewMaxValue);
		ApplyUdsDefaultEnumRemap(Enum, EnumStateBefore.UdsDefaults, OldToNew, Snapshot.Num(), NewMaxValue);
	}
	for (const TWeakObjectPtr<UDataTable>& ChangedTable : ChangedTables)
	{
		if (UDataTable* Table = ChangedTable.Get())
		{
			Table->HandleDataTableChanged();
		}
	}

	// Capture reflected values before dependent Blueprint compilation may reinstance CDOs and
	// DataAsset instances; the path-keyed snapshot resolves the live objects on undo/redo.
	if (GUndo != nullptr)
	{
		GUndo->StoreUndo(Enum, MakeUnique<FCortexUserEnumStateChange>(EnumStateBefore, CaptureEnumState(Enum, AffectedAssets)));
	}

	// Build applied operations in a deterministic order: removes, renames, adds.
	for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
	{
		if (ValueOps[Index] == EEnumOpKind::Remove)
		{
			if (TSharedPtr<FJsonObject> Op = BuildOperationJsonForValue(Index, true))
			{
				OperationsJson.Add(MakeShared<FJsonValueObject>(Op.ToSharedRef()));
			}
		}
	}
	for (int32 Index = 0; Index < Snapshot.Num(); ++Index)
	{
		if (ValueOps[Index] == EEnumOpKind::Rename)
		{
			if (TSharedPtr<FJsonObject> Op = BuildOperationJsonForValue(Index, true))
			{
				OperationsJson.Add(MakeShared<FJsonValueObject>(Op.ToSharedRef()));
			}
		}
	}
	{
		int64 NextValue = UserTypeEnumValueCount(Enum) - AddSpecs.Num();
		for (const FEnumValueSpec& Spec : AddSpecs)
		{
			TSharedRef<FJsonObject> Op = MakeShared<FJsonObject>();
			Op->SetStringField(TEXT("op"), TEXT("add"));
			Op->SetStringField(TEXT("name"), Spec.Name);
			Op->SetStringField(TEXT("display_name"), Spec.bHasDisplayName ? Spec.DisplayName : Spec.Name);
			Op->SetNumberField(TEXT("value"), static_cast<double>(NextValue++));
			OperationsJson.Add(MakeShared<FJsonValueObject>(Op));
		}
	}

	RefreshDependents(AffectedAssets, DependentsJson, StaleJson);

	FString SaveError;
	const bool bSaved = bSave ? UserTypeSaveAssetPackage(Enum, SaveError) : false;
	if (bSave && !bSaved)
	{
		return MakeSaveFailed(SaveError);
	}
	if (bSave)
	{
		FCortexEditorUtils::NotifyAssetModified(Enum);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Enum->GetPathName());
	Data->SetStringField(TEXT("kind"), TEXT("enum"));
	Data->SetBoolField(TEXT("dry_run"), false);
	Data->SetBoolField(TEXT("applied"), true);
	Data->SetBoolField(TEXT("would_apply"), false);
	Data->SetBoolField(TEXT("saved"), bSave && bSaved);
	Data->SetArrayField(TEXT("operations"), OperationsJson);
	Data->SetArrayField(TEXT("affected_assets"), AffectedJson);
	Data->SetArrayField(TEXT("dependents"), DependentsJson);
	Data->SetArrayField(TEXT("stale_dependents"), StaleJson);
	Data->SetArrayField(TEXT("values"), EnumValuesToJson(Enum));
	Data->SetArrayField(TEXT("warnings"), StringsToJsonValues(Warnings));
	FinalizeBoundedUserTypeResponse(Data, OperationsJson, OutPath, ResolvedOutPath);
	return FCortexCommandRouter::Success(Data);
}
