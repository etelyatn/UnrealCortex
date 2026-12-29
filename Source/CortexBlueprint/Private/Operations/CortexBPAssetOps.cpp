#include "CortexBPAssetOps.h"
#include "Operations/CortexBPTypeUtils.h"
#include "Operations/CortexBPCompileSupport.h"
#include "CortexAssetFingerprint.h"
#include "CortexBatchMutation.h"
#include "CortexBlueprintModule.h"
#include "CortexEditorUtils.h"
#include "CortexAssetMutationGuard.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "CoreGlobals.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Blueprint/BlueprintSupport.h"
#include "UObject/SavePackage.h"
#include "Misc/PackageName.h"
#include "GameFramework/Actor.h"
#include "Components/ActorComponent.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Kismet2/CompilerResultsLog.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Variable.h"
#include "K2Node_Event.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "ScopedTransaction.h"
#include "UObject/UObjectGlobals.h"
#include "Misc/Paths.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Engine/LevelScriptBlueprint.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/UnrealType.h"

namespace CortexBPAssetOpsPrivate
{
FString NormalizeBlueprintContentPath(const FString& AssetPath)
{
	return FCortexEditorUtils::NormalizeMountedContentPath(AssetPath);
}

/** The name a reflected enum property holds, or empty when the property or its enum is absent. */
FString ReadReflectedEnumName(const UObject* Object, const TCHAR* PropertyName)
{
	const FEnumProperty* EnumProperty = Object != nullptr
		? CastField<FEnumProperty>(Object->GetClass()->FindPropertyByName(PropertyName)) : nullptr;
	if (EnumProperty == nullptr || EnumProperty->GetEnum() == nullptr || EnumProperty->GetUnderlyingProperty() == nullptr)
	{
		return FString();
	}
	return EnumProperty->GetEnum()->GetNameStringByValue(
		EnumProperty->GetUnderlyingProperty()->GetSignedIntPropertyValue(
			EnumProperty->ContainerPtrToValuePtr<void>(Object)));
}

/**
 * The UMG compiler's tick prediction for a Widget Blueprint, read from the same UWidgetBlueprint properties the
 * Asset Registry tags carry. graph_metrics.has_tick only measures Blueprint Tick events, so this is what makes a
 * native parent without DisableNativeTick (which starts per-frame ticking) visible to inspection.
 * Read-only: never compiles or dirties the asset; is_compiled already signals a stale value.
 */
void AppendWidgetTickInfo(const UBlueprint* Blueprint, const TSharedPtr<FJsonObject>& Info)
{
	if (!Info.IsValid() || !FCortexBPAssetOps::IsWidgetBlueprint(Blueprint))
	{
		return;
	}
	const FString Frequency = ReadReflectedEnumName(Blueprint, TEXT("TickFrequency"));
	if (!Frequency.IsEmpty())
	{
		Info->SetStringField(TEXT("tick_frequency"), Frequency);
	}
	const FString Prediction = ReadReflectedEnumName(Blueprint, TEXT("TickPrediction"));
	if (!Prediction.IsEmpty())
	{
		Info->SetStringField(TEXT("tick_prediction"), Prediction);
	}
	if (const FStrProperty* Reason = CastField<FStrProperty>(Blueprint->GetClass()->FindPropertyByName(TEXT("TickPredictionReason"))))
	{
		Info->SetStringField(TEXT("tick_prediction_reason"), Reason->GetPropertyValue_InContainer(Blueprint));
	}
}

/** Batch mode names each target in items; a top-level asset_path would be silently ignored. */
bool RejectMixedBatchAndSingleTarget(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
{
	if (Params.IsValid() && Params->HasField(TEXT("items")) && Params->HasField(TEXT("asset_path")))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("items and asset_path are mutually exclusive; batch items name target"));
		return true;
	}
	return false;
}

FString NormalizeBlueprintDirectoryPath(const FString& DirectoryPath)
{
	return FCortexEditorUtils::NormalizeMountedContentPath(DirectoryPath);
}

bool TryResolveLevelBlueprintMapPackagePath(const FString& AssetPath, FString& OutMapPackagePath)
{
	static const FString LevelBPPrefix = TEXT("__level_bp__:");
	if (!AssetPath.StartsWith(LevelBPPrefix))
	{
		return false;
	}

	OutMapPackagePath = FPackageName::ObjectPathToPackageName(
		NormalizeBlueprintContentPath(AssetPath.Mid(LevelBPPrefix.Len())));
	return true;
}

bool IsLevelBlueprintSyntheticPath(const FString& AssetPath)
{
	FString MapPackagePath;
	return TryResolveLevelBlueprintMapPackagePath(AssetPath, MapPackagePath);
}

bool TryResolveBlueprintPackageFilename(const FString& PackagePath, FString& OutFilename)
{
	return FPackageName::TryConvertLongPackageNameToFilename(
		PackagePath,
		OutFilename,
		FPackageName::GetAssetPackageExtension());
}

bool DoesBlueprintPackageExist(const FString& PackagePath)
{
	if (FindPackage(nullptr, *PackagePath) != nullptr)
	{
		return true;
	}

	FString PackageFilename;
	return TryResolveBlueprintPackageFilename(PackagePath, PackageFilename)
		&& FPackageName::DoesPackageExist(PackagePath);
}

bool ValidateRedirectorPackageSaveRequirements(const FString& SourcePackagePath, FString& OutError)
{
	FString RedirectorFilename;
	if (!TryResolveBlueprintPackageFilename(SourcePackagePath, RedirectorFilename))
	{
		OutError = FString::Printf(TEXT("Failed to resolve redirector package filename: %s"), *SourcePackagePath);
		return false;
	}

	const FString RedirectorDirectory = FPaths::GetPath(RedirectorFilename);
	if (!FPaths::DirectoryExists(RedirectorDirectory))
	{
		OutError = FString::Printf(TEXT("Redirector package directory does not exist: %s"), *RedirectorDirectory);
		return false;
	}

	return true;
}

bool EnsureRedirectorPackage(const FString& SourcePackagePath, UObject* DestinationObject, FString& OutError)
{
	if (!DestinationObject)
	{
		OutError = TEXT("Missing redirector destination object");
		return false;
	}

	const FString RedirectorName = FPackageName::GetShortName(SourcePackagePath);
	UPackage* RedirectorPackage = FindPackage(nullptr, *SourcePackagePath);
	if (!RedirectorPackage)
	{
		RedirectorPackage = CreatePackage(*SourcePackagePath);
	}

	if (!RedirectorPackage)
	{
		OutError = FString::Printf(TEXT("Failed to create redirector package: %s"), *SourcePackagePath);
		return false;
	}

	UObjectRedirector* Redirector = FindObject<UObjectRedirector>(RedirectorPackage, *RedirectorName);
	if (!Redirector)
	{
		Redirector = NewObject<UObjectRedirector>(
			RedirectorPackage,
			UObjectRedirector::StaticClass(),
			FName(*RedirectorName),
			RF_Public | RF_Standalone);
	}

	if (!Redirector)
	{
		OutError = FString::Printf(TEXT("Failed to create redirector asset: %s"), *SourcePackagePath);
		return false;
	}

	Redirector->DestinationObject = DestinationObject;
	RedirectorPackage->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Redirector);

	FString RedirectorFilename;
	if (!TryResolveBlueprintPackageFilename(SourcePackagePath, RedirectorFilename))
	{
		OutError = FString::Printf(TEXT("Failed to resolve redirector package filename: %s"), *SourcePackagePath);
		return false;
	}

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	if (!UPackage::SavePackage(RedirectorPackage, Redirector, *RedirectorFilename, SaveArgs))
	{
		OutError = FString::Printf(TEXT("Failed to save redirector package: %s"), *SourcePackagePath);
		return false;
	}

	return true;
}

bool ValidateReadableBlueprintPath(const FString& PackagePath, FString& OutError)
{
	if (PackagePath.IsEmpty())
	{
		OutError = TEXT("Blueprint list path is empty");
		return false;
	}

	if (!FPackageName::IsValidLongPackageName(PackagePath, true))
	{
		OutError = FString::Printf(TEXT("Invalid Blueprint list path: %s"), *PackagePath);
		return false;
	}

	FString PackageFilename;
	if (!FPackageName::TryConvertLongPackageNameToFilename(PackagePath, PackageFilename))
	{
		OutError = FString::Printf(TEXT("Blueprint list path is not under a mounted content root: %s"), *PackagePath);
		return false;
	}

	return true;
}

bool ValidateWritableBlueprintPath(const FString& PackagePath, FString& OutError)
{
	if (!FCortexEditorUtils::IsWritableMountedContentPath(PackagePath, OutError))
	{
		return false;
	}

	if (!FPackageName::IsValidLongPackageName(PackagePath))
	{
		OutError = FString::Printf(TEXT("Invalid Blueprint package path: %s"), *PackagePath);
		return false;
	}

	FString PackageFilename;
	if (!TryResolveBlueprintPackageFilename(PackagePath, PackageFilename))
	{
		OutError = FString::Printf(TEXT("Blueprint package path cannot be resolved to a writable filename: %s"), *PackagePath);
		return false;
	}

	return true;
}

bool ValidateWritableLevelBlueprintPath(const FString& AssetPath, FString& OutError)
{
	FString MapPackagePath;
	if (!TryResolveLevelBlueprintMapPackagePath(AssetPath, MapPackagePath))
	{
		return false;
	}

	if (MapPackagePath.IsEmpty())
	{
		OutError = TEXT("Level Blueprint map path is empty");
		return false;
	}

	if (!FCortexEditorUtils::IsWritableMountedContentPath(MapPackagePath, OutError))
	{
		return false;
	}

	if (!FPackageName::IsValidLongPackageName(MapPackagePath))
	{
		OutError = FString::Printf(TEXT("Invalid Level Blueprint map package path: %s"), *MapPackagePath);
		return false;
	}

	FString MapFilename;
	if (!FPackageName::TryConvertLongPackageNameToFilename(MapPackagePath, MapFilename, FPackageName::GetMapPackageExtension()))
	{
		OutError = FString::Printf(TEXT("Level Blueprint map package path cannot be resolved to a writable filename: %s"), *MapPackagePath);
		return false;
	}

	return true;
}

bool ValidateWritableCompileTargetPath(const FString& AssetPath, FString& OutError)
{
	if (IsLevelBlueprintSyntheticPath(AssetPath))
	{
		return ValidateWritableLevelBlueprintPath(AssetPath, OutError);
	}

	return FCortexBPAssetOps::ValidateWritableBlueprintAssetPath(AssetPath, OutError);
}
}

UBlueprint* FCortexBPAssetOps::LoadBlueprint(const FString& AssetPath, FString& OutError)
{
	OutError.Reset();

	// Level Script Blueprint: synthetic path __level_bp__:/Game/Maps/MapName
	static const FString LevelBPPrefix = TEXT("__level_bp__:");
	if (AssetPath.StartsWith(LevelBPPrefix))
	{
		const FString MapPath = FPackageName::ObjectPathToPackageName(
			CortexBPAssetOpsPrivate::NormalizeBlueprintContentPath(AssetPath.Mid(LevelBPPrefix.Len())));

		// Use current editor world if it matches — avoids double-load
		UWorld* World = nullptr;
		if (GEditor)
		{
			UWorld* EditorWorld = GEditor->GetEditorWorldContext().World();
			if (EditorWorld && EditorWorld->GetOutermost()->GetName() == MapPath)
			{
				World = EditorWorld;
			}
		}

		if (!World)
		{
			UPackage* MapPackage = LoadPackage(nullptr, *MapPath, LOAD_None);
			if (!MapPackage)
			{
				OutError = FString::Printf(TEXT("Map package not found: %s"), *MapPath);
				return nullptr;
			}
			World = UWorld::FindWorldInPackage(MapPackage);
		}

		if (!World)
		{
			OutError = FString::Printf(TEXT("No world found in map package: %s"), *MapPath);
			return nullptr;
		}

		ULevelScriptBlueprint* LSB = World->PersistentLevel->GetLevelScriptBlueprint(/*bDontCreate=*/false);
		if (!LSB)
		{
			OutError = FString::Printf(TEXT("Failed to get Level Script Blueprint for: %s"), *MapPath);
			return nullptr;
		}

		return LSB;
	}

	// Package path, Blueprint object path and generated class path of the same asset are accepted.
	UObject* LoadedAsset = nullptr;
	FString ResolvedPath;
	const FCortexEditorUtils::EAssetPathStatus Status =
		FCortexEditorUtils::FindAssetObject(AssetPath, UBlueprint::StaticClass(), LoadedAsset, ResolvedPath);
	if (Status == FCortexEditorUtils::EAssetPathStatus::WrongClass)
	{
		OutError = FString::Printf(TEXT("Asset at path %s is not a Blueprint"), *AssetPath);
		return nullptr;
	}
	if (Status != FCortexEditorUtils::EAssetPathStatus::Found)
	{
		OutError = FString::Printf(
			TEXT("Blueprint not found at path: %s (accepted: package path, Blueprint object path, or generated class path)"),
			*AssetPath);
		return nullptr;
	}

	return Cast<UBlueprint>(LoadedAsset);
}

bool FCortexBPAssetOps::ValidateWritableBlueprintAssetPath(const FString& AssetPath, FString& OutError)
{
	const FString PackagePath = FPackageName::ObjectPathToPackageName(
		CortexBPAssetOpsPrivate::NormalizeBlueprintContentPath(AssetPath));
	return CortexBPAssetOpsPrivate::ValidateWritableBlueprintPath(PackagePath, OutError);
}

namespace
{
	/** Canonical Blueprint type vocabulary, in classification precedence order. */
	const TCHAR* const BlueprintTypeVocabulary[] =
	{
		TEXT("Interface"),
		TEXT("FunctionLibrary"),
		TEXT("MacroLibrary"),
		TEXT("AnimBlueprint"),
		TEXT("EditorUtility"),
		TEXT("Widget"),
		TEXT("Component"),
		TEXT("Actor"),
		TEXT("Object"),
		TEXT("Unknown"),
	};

	/** Facts shared by the loaded-Blueprint and Asset Registry classifiers. */
	struct FBlueprintClassifierInput
	{
		bool bInterface = false;
		bool bFunctionLibrary = false;
		bool bMacroLibrary = false;
		/** Class of the Blueprint asset itself (UBlueprint, UAnimBlueprint, ...); may be null when unresolved. */
		const UClass* AssetClass = nullptr;
		/** Immediate parent class; may be a Blueprint generated class or null when unresolved. */
		const UClass* ImmediateParent = nullptr;
		/** Nearest native ancestor; null when unresolved. */
		const UClass* NativeParent = nullptr;
	};

	/** Dynamic lookup by script path. Not cached: the owning module may load after the first call. */
	bool IsChildOfScriptClass(const UClass* Candidate, const TCHAR* ClassPath)
	{
		if (!Candidate)
		{
			return false;
		}
		const UClass* BaseClass = FindObject<UClass>(nullptr, ClassPath);
		return BaseClass && Candidate->IsChildOf(BaseClass);
	}

	FString ClassifyBlueprint(const FBlueprintClassifierInput& Input)
	{
		if (Input.bInterface)
		{
			return TEXT("Interface");
		}
		if (Input.bFunctionLibrary)
		{
			return TEXT("FunctionLibrary");
		}
		if (Input.bMacroLibrary)
		{
			return TEXT("MacroLibrary");
		}

		if (IsChildOfScriptClass(Input.AssetClass, TEXT("/Script/Engine.AnimBlueprint")))
		{
			return TEXT("AnimBlueprint");
		}

		// Native ancestry decides the remaining kinds; a Blueprint-only chain is covered by its native parent.
		const UClass* ParentForRules = Input.NativeParent ? Input.NativeParent : Input.ImmediateParent;

		if (IsChildOfScriptClass(Input.AssetClass, TEXT("/Script/Blutility.EditorUtilityBlueprint"))
			|| IsChildOfScriptClass(Input.AssetClass, TEXT("/Script/Blutility.EditorUtilityWidgetBlueprint"))
			|| IsChildOfScriptClass(ParentForRules, TEXT("/Script/Blutility.EditorUtilityObject"))
			|| IsChildOfScriptClass(ParentForRules, TEXT("/Script/Blutility.EditorUtilityActor"))
			|| IsChildOfScriptClass(ParentForRules, TEXT("/Script/Blutility.EditorUtilityWidget")))
		{
			return TEXT("EditorUtility");
		}

		if (!ParentForRules)
		{
			return TEXT("Unknown");
		}

		if (IsChildOfScriptClass(ParentForRules, TEXT("/Script/UMG.UserWidget")))
		{
			return TEXT("Widget");
		}
		if (ParentForRules->IsChildOf(UActorComponent::StaticClass()))
		{
			return TEXT("Component");
		}
		if (ParentForRules->IsChildOf(AActor::StaticClass()))
		{
			return TEXT("Actor");
		}
		return TEXT("Object");
	}

	/** Nearest native class at or above Class. */
	const UClass* FindNativeAncestor(const UClass* Class)
	{
		while (Class && !Class->IsNative())
		{
			Class = Class->GetSuperClass();
		}
		return Class;
	}

	/** Case-insensitive vocabulary lookup; returns false for values outside the vocabulary. */
	bool TryCanonicalizeBlueprintType(const FString& Value, FString& OutCanonical)
	{
		for (const TCHAR* Candidate : BlueprintTypeVocabulary)
		{
			if (Value.Equals(Candidate, ESearchCase::IgnoreCase))
			{
				OutCanonical = Candidate;
				return true;
			}
		}
		return false;
	}

	FString BlueprintTypeVocabularyList()
	{
		FString List;
		for (const TCHAR* Candidate : BlueprintTypeVocabulary)
		{
			if (!List.IsEmpty())
			{
				List += TEXT(", ");
			}
			List += Candidate;
		}
		return List;
	}

	/** Short display name of a class object path; Blueprint generated classes (non-/Script/) report the asset name without "_C". */
	FString ClassDisplayNameFromPath(const FString& ClassObjectPath)
	{
		FString Name = FPackageName::ObjectPathToObjectName(ClassObjectPath);
		if (Name.EndsWith(TEXT("_C")) && !ClassObjectPath.StartsWith(TEXT("/Script/")))
		{
			Name.LeftChopInline(2);
		}
		return Name;
	}
}

FString FCortexBPAssetOps::ParentClassDisplayName(const UClass* ParentClass)
{
	return ParentClass ? ClassDisplayNameFromPath(ParentClass->GetPathName()) : FString();
}

FString FCortexBPAssetOps::NativeParentClassName(const UClass* ParentClass)
{
	const UClass* Native = FindNativeAncestor(ParentClass);
	return Native ? Native->GetName() : FString();
}

FString FCortexBPAssetOps::ClassTagToObjectPath(const FString& TagValue)
{
	if (TagValue.IsEmpty() || TagValue == TEXT("None"))
	{
		return FString();
	}
	return FPackageName::ExportTextPathToObjectPath(TagValue);
}

FString FCortexBPAssetOps::DetermineBlueprintType(const UBlueprint* BP)
{
	if (!BP)
	{
		return TEXT("Unknown");
	}

	FBlueprintClassifierInput Input;
	Input.bInterface = BP->BlueprintType == BPTYPE_Interface;
	Input.bFunctionLibrary = BP->BlueprintType == BPTYPE_FunctionLibrary;
	Input.bMacroLibrary = BP->BlueprintType == BPTYPE_MacroLibrary;
	Input.AssetClass = BP->GetClass();
	Input.ImmediateParent = BP->ParentClass;
	Input.NativeParent = FindNativeAncestor(BP->ParentClass);
	return ClassifyBlueprint(Input);
}

bool FCortexBPAssetOps::IsWidgetBlueprint(const UBlueprint* Blueprint)
{
	static const UClass* WidgetBlueprintClass = FindObject<UClass>(nullptr, TEXT("/Script/UMGEditor.WidgetBlueprint"));
	return WidgetBlueprintClass != nullptr && Blueprint != nullptr && Blueprint->IsA(WidgetBlueprintClass);
}

namespace
{

	/** Helper: Determine parent class and blueprint class from type string */
	bool ResolveTypeToClasses(
		const FString& TypeStr,
		UClass*& OutParentClass,
		TSubclassOf<UBlueprint>& OutBlueprintClass,
		FString& OutError)
	{
		if (TypeStr == TEXT("Actor"))
		{
			OutParentClass = AActor::StaticClass();
			OutBlueprintClass = UBlueprint::StaticClass();
			return true;
		}

		if (TypeStr == TEXT("Component"))
		{
			OutParentClass = UActorComponent::StaticClass();
			OutBlueprintClass = UBlueprint::StaticClass();
			return true;
		}

		if (TypeStr == TEXT("Widget"))
		{
			// Use dynamic class resolution to avoid compile-time dependency on UMG
			static UClass* UserWidgetClass = FindObject<UClass>(nullptr, TEXT("/Script/UMG.UserWidget"));
			static UClass* WidgetBlueprintClass = FindObject<UClass>(nullptr, TEXT("/Script/UMGEditor.WidgetBlueprint"));
			if (!UserWidgetClass || !WidgetBlueprintClass)
			{
				OutError = TEXT("Widget Blueprint classes not available (UMG module not loaded)");
				return false;
			}
			OutParentClass = UserWidgetClass;
			OutBlueprintClass = WidgetBlueprintClass;
			return true;
		}

		if (TypeStr == TEXT("Interface"))
		{
			OutParentClass = UInterface::StaticClass();
			OutBlueprintClass = UBlueprint::StaticClass();
			return true;
		}

		if (TypeStr == TEXT("FunctionLibrary"))
		{
			OutParentClass = UBlueprintFunctionLibrary::StaticClass();
			OutBlueprintClass = UBlueprint::StaticClass();
			return true;
		}

		OutError = FString::Printf(TEXT("Invalid Blueprint type: %s (supported: Actor, Component, Widget, Interface, FunctionLibrary)"), *TypeStr);
		return false;
	}

	/** Per-row facts for blueprint.list, resolved from Asset Registry tags without loading the asset. */
	struct FBlueprintListRowInfo
	{
		FString Type;
		FString AssetClass;
		FString NativeParentClass;
		FString ParentClass;
		FString ParentClassPath;
	};

	FBlueprintListRowInfo DescribeBlueprintAssetData(const FAssetData& AssetData)
	{
		FBlueprintListRowInfo Row;
		Row.AssetClass = AssetData.AssetClassPath.GetAssetName().ToString();

		FString NativeParentTag;
		AssetData.GetTagValue(FBlueprintTags::NativeParentClassPath, NativeParentTag);
		FString ParentTag;
		AssetData.GetTagValue(FBlueprintTags::ParentClassPath, ParentTag);

		const FString NativeParentPath = FCortexBPAssetOps::ClassTagToObjectPath(NativeParentTag);
		// Older tag sets may only carry the native parent; treat it as the immediate parent then.
		const FString ParentTagPath = FCortexBPAssetOps::ClassTagToObjectPath(ParentTag);
		Row.ParentClassPath = ParentTagPath.IsEmpty() ? NativeParentPath : ParentTagPath;

		if (!NativeParentPath.IsEmpty())
		{
			Row.NativeParentClass = FPackageName::ObjectPathToObjectName(NativeParentPath);
		}
		if (!Row.ParentClassPath.IsEmpty())
		{
			Row.ParentClass = ClassDisplayNameFromPath(Row.ParentClassPath);
		}

		const FString BlueprintTypeTag = AssetData.GetTagValueRef<FString>(FBlueprintTags::BlueprintType);
		FBlueprintClassifierInput Input;
		Input.bInterface = BlueprintTypeTag == TEXT("BPType_Interface");
		Input.bFunctionLibrary = BlueprintTypeTag == TEXT("BPType_FunctionLibrary");
		Input.bMacroLibrary = BlueprintTypeTag == TEXT("BPType_MacroLibrary");
		Input.AssetClass = FindObject<UClass>(nullptr, *AssetData.AssetClassPath.ToString());
		// Native classes are always loaded in the editor, so these lookups do no disk I/O.
		Input.NativeParent = NativeParentPath.IsEmpty() ? nullptr : FindObject<UClass>(nullptr, *NativeParentPath);
		Input.ImmediateParent = Row.ParentClassPath.IsEmpty() ? nullptr : FindObject<UClass>(nullptr, *Row.ParentClassPath);
		Row.Type = ClassifyBlueprint(Input);
		return Row;
	}

	TSharedPtr<FJsonObject> CopyBlueprintAssetBatchJsonObject(const TSharedPtr<FJsonObject>& Source)
	{
		TSharedPtr<FJsonObject> Copy = MakeShared<FJsonObject>();
		if (!Source.IsValid())
		{
			return Copy;
		}

		for (const auto& Pair : Source->Values)
		{
			Copy->SetField(Pair.Key, Pair.Value);
		}

		return Copy;
	}

	TArray<TSharedPtr<FJsonValue>> ToBlueprintAssetBatchJsonStringArray(const TArray<FString>& Values)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		Out.Reserve(Values.Num());
		for (const FString& Value : Values)
		{
			Out.Add(MakeShared<FJsonValueString>(Value));
		}
		return Out;
	}

	FCortexAssetFingerprint MakeBlueprintAssetFingerprint(const UBlueprint* Blueprint)
	{
		if (!Blueprint)
		{
			return MakeObjectAssetFingerprint(nullptr);
		}

		return MakeObjectAssetFingerprint(Blueprint, GetTypeHash(static_cast<uint32>(Blueprint->Status)));
	}

	TSharedPtr<FJsonObject> BuildBlueprintAssetBatchResponseData(const FCortexBatchMutationResult& BatchResult)
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("status"), BatchResult.Status);
		Data->SetArrayField(TEXT("written_targets"), ToBlueprintAssetBatchJsonStringArray(BatchResult.WrittenTargets));
		Data->SetArrayField(TEXT("unwritten_targets"), ToBlueprintAssetBatchJsonStringArray(BatchResult.UnwrittenTargets));

		TArray<TSharedPtr<FJsonValue>> PerItem;
		PerItem.Reserve(BatchResult.PerItem.Num());
		for (const FCortexBatchMutationItemResult& ItemResult : BatchResult.PerItem)
		{
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("target"), ItemResult.Target);
			Entry->SetBoolField(TEXT("success"), ItemResult.Result.bSuccess);
			if (ItemResult.Result.Data.IsValid())
			{
				Entry->SetObjectField(TEXT("data"), ItemResult.Result.Data);
			}
			if (!ItemResult.Result.ErrorCode.IsEmpty())
			{
				Entry->SetStringField(TEXT("error_code"), ItemResult.Result.ErrorCode);
			}
			if (!ItemResult.Result.ErrorMessage.IsEmpty())
			{
				Entry->SetStringField(TEXT("error_message"), ItemResult.Result.ErrorMessage);
			}
			PerItem.Add(MakeShared<FJsonValueObject>(Entry));
		}
		Data->SetArrayField(TEXT("per_item"), PerItem);
		return Data;
	}

	FCortexCommandResult MakeBlueprintAssetBatchCommandResult(const FCortexBatchMutationResult& BatchResult)
	{
		TSharedPtr<FJsonObject> Data = BuildBlueprintAssetBatchResponseData(BatchResult);
		if (BatchResult.Status == TEXT("committed"))
		{
			return FCortexCommandRouter::Success(Data);
		}

		return FCortexCommandRouter::Error(BatchResult.ErrorCode, BatchResult.ErrorMessage, Data);
	}

	FCortexBatchPreflightResult PreflightBatchCompileBlueprint(const FCortexBatchMutationItem& Item)
	{
		FString BlockReason;
		if (FCortexAssetMutationGuard::IsPathBlocked(Item.Target, BlockReason))
		{
			return FCortexBatchPreflightResult::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Asset is blocked after failed recovery: %s"), *BlockReason));
		}
		FString ValidationError;
		if (!CortexBPAssetOpsPrivate::ValidateWritableCompileTargetPath(Item.Target, ValidationError))
		{
			return FCortexBatchPreflightResult::Error(CortexErrorCodes::InvalidField, ValidationError);
		}

		FString LoadError;
		UBlueprint* Blueprint = FCortexBPAssetOps::LoadBlueprint(Item.Target, LoadError);
		if (!Blueprint)
		{
			return FCortexBatchPreflightResult::Error(CortexErrorCodes::BlueprintNotFound, LoadError);
		}
		if (FCortexAssetMutationGuard::IsBlocked(Blueprint, BlockReason))
		{
			return FCortexBatchPreflightResult::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Asset is blocked after failed recovery: %s"), *BlockReason));
		}

		return FCortexBatchPreflightResult::Success(MakeBlueprintAssetFingerprint(Blueprint).ToJson());
	}

	FCortexCommandResult CommitBatchCompileBlueprint(const FCortexBatchMutationItem& Item)
	{
		TSharedPtr<FJsonObject> ItemParams = CopyBlueprintAssetBatchJsonObject(Item.Params);
		ItemParams->SetStringField(TEXT("asset_path"), Item.Target);
		return FCortexBPAssetOps::Compile(ItemParams);
	}

	FCortexBatchPreflightResult PreflightBatchSaveBlueprint(const FCortexBatchMutationItem& Item)
	{
		FString BlockReason;
		if (FCortexAssetMutationGuard::IsPathBlocked(Item.Target, BlockReason))
		{
			return FCortexBatchPreflightResult::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Asset is blocked after failed recovery: %s"), *BlockReason));
		}
		FString ValidationError;
		if (!FCortexBPAssetOps::ValidateWritableBlueprintAssetPath(Item.Target, ValidationError))
		{
			return FCortexBatchPreflightResult::Error(CortexErrorCodes::InvalidField, ValidationError);
		}

		FString LoadError;
		UBlueprint* Blueprint = FCortexBPAssetOps::LoadBlueprint(Item.Target, LoadError);
		if (!Blueprint)
		{
			return FCortexBatchPreflightResult::Error(CortexErrorCodes::BlueprintNotFound, LoadError);
		}
		if (FCortexAssetMutationGuard::IsBlocked(Blueprint, BlockReason))
		{
			return FCortexBatchPreflightResult::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Asset is blocked after failed recovery: %s"), *BlockReason));
		}

		return FCortexBatchPreflightResult::Success(MakeBlueprintAssetFingerprint(Blueprint).ToJson());
	}

	FCortexCommandResult CommitBatchSaveBlueprint(const FCortexBatchMutationItem& Item)
	{
		TSharedPtr<FJsonObject> ItemParams = CopyBlueprintAssetBatchJsonObject(Item.Params);
		ItemParams->SetStringField(TEXT("asset_path"), Item.Target);
		return FCortexBPAssetOps::Save(ItemParams);
	}
}

FCortexCommandResult FCortexBPAssetOps::Create(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Result;

	// Validate params
	if (!Params.IsValid())
	{
		Result.bSuccess = false;
		Result.ErrorCode = CortexErrorCodes::InvalidField;
		Result.ErrorMessage = TEXT("Missing params object");
		return Result;
	}

	FString Name;
	if (!Params->TryGetStringField(TEXT("name"), Name) || Name.IsEmpty())
	{
		Result.bSuccess = false;
		Result.ErrorCode = CortexErrorCodes::InvalidField;
		Result.ErrorMessage = TEXT("Missing or empty 'name' field");
		return Result;
	}

	FString Path;
	if (!Params->TryGetStringField(TEXT("path"), Path) || Path.IsEmpty())
	{
		Result.bSuccess = false;
		Result.ErrorCode = CortexErrorCodes::InvalidField;
		Result.ErrorMessage = TEXT("Missing or empty 'path' field");
		return Result;
	}

	FString TypeStr;
	Params->TryGetStringField(TEXT("type"), TypeStr);

	FString ParentClassStr;
	Params->TryGetStringField(TEXT("parent_class"), ParentClassStr);

	UClass* ParentClass = nullptr;
	TSubclassOf<UBlueprint> BlueprintClass;

	if (!ParentClassStr.IsEmpty())
	{
		// Resolve custom parent class
		// Try full path first (e.g., "/Script/CortexSandbox.CortexBenchmarkActor")
		ParentClass = FindObject<UClass>(nullptr, *ParentClassStr);

		// Try short name lookup if full path didn't work
		if (!ParentClass)
		{
			ParentClass = FindFirstObject<UClass>(*ParentClassStr, EFindFirstObjectOptions::NativeFirst);
		}

		if (!ParentClass)
		{
			Result.bSuccess = false;
			Result.ErrorCode = CortexErrorCodes::InvalidParentClass;
			Result.ErrorMessage = FString::Printf(TEXT("Could not find class: %s"), *ParentClassStr);
			return Result;
		}

		// Determine correct BlueprintClass based on parent hierarchy
		static UClass* UserWidgetClass = FindObject<UClass>(nullptr, TEXT("/Script/UMG.UserWidget"));
		static UClass* WidgetBlueprintClass = FindObject<UClass>(nullptr, TEXT("/Script/UMGEditor.WidgetBlueprint"));
		if (UserWidgetClass && WidgetBlueprintClass && ParentClass->IsChildOf(UserWidgetClass))
		{
			BlueprintClass = WidgetBlueprintClass;
		}
		else
		{
			BlueprintClass = UBlueprint::StaticClass();
		}
	}
	else
	{
		// Existing behavior: require type param
		if (TypeStr.IsEmpty())
		{
			Result.bSuccess = false;
			Result.ErrorCode = CortexErrorCodes::InvalidField;
			Result.ErrorMessage = TEXT("Missing 'type' or 'parent_class' field");
			return Result;
		}

		FString TypeError;
		if (!ResolveTypeToClasses(TypeStr, ParentClass, BlueprintClass, TypeError))
		{
			Result.bSuccess = false;
			Result.ErrorCode = CortexErrorCodes::InvalidBlueprintType;
			Result.ErrorMessage = TypeError;
			return Result;
		}
	}

	const FString NormalizedDirectory = CortexBPAssetOpsPrivate::NormalizeBlueprintDirectoryPath(Path);
	if (NormalizedDirectory.IsEmpty())
	{
		Result.bSuccess = false;
		Result.ErrorCode = CortexErrorCodes::InvalidField;
		Result.ErrorMessage = TEXT("Blueprint destination path is empty");
		return Result;
	}

	const FString PackagePath = FString::Printf(TEXT("%s/%s"), *NormalizedDirectory, *Name);
	FString ValidationError;
	if (!CortexBPAssetOpsPrivate::ValidateWritableBlueprintPath(PackagePath, ValidationError))
	{
		Result.bSuccess = false;
		Result.ErrorCode = CortexErrorCodes::InvalidField;
		Result.ErrorMessage = ValidationError;
		return Result;
	}

	// Check if an asset of any class already holds the name (guard with FindPackage/DoesPackageExist to avoid warnings)
	const FString ExistingPkgName = FPackageName::ObjectPathToPackageName(PackagePath);
	const bool bPackageExists = CortexBPAssetOpsPrivate::DoesBlueprintPackageExist(ExistingPkgName);
	UObject* ExistingAsset = bPackageExists
		? LoadObject<UObject>(nullptr, *FString::Printf(TEXT("%s.%s"), *PackagePath, *Name))
		: nullptr;
	if (ExistingAsset)
	{
		Result.bSuccess = false;
		if (ExistingAsset->IsA<UBlueprint>())
		{
			Result.ErrorCode = CortexErrorCodes::BlueprintAlreadyExists;
			Result.ErrorMessage = FString::Printf(TEXT("Blueprint already exists at path: %s"), *PackagePath);
		}
		else
		{
			Result.ErrorCode = CortexErrorCodes::AssetAlreadyExists;
			Result.ErrorMessage = FString::Printf(TEXT("A %s asset already exists at path: %s"),
				*ExistingAsset->GetClass()->GetName(), *PackagePath);
		}
		return Result;
	}

	// Create the Blueprint with undo/redo support
	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Create Blueprint %s"), *Name)
	));

	UPackage* Package = CreatePackage(*PackagePath);
	if (!Package)
	{
		Result.bSuccess = false;
		Result.ErrorCode = CortexErrorCodes::SerializationError;
		Result.ErrorMessage = TEXT("Failed to create package");
		return Result;
	}

	EBlueprintType BPType = BPTYPE_Normal;
	if (!ParentClassStr.IsEmpty())
	{
		// When using custom parent_class, infer BPType from hierarchy
		if (ParentClass->IsChildOf(UInterface::StaticClass()))
		{
			BPType = BPTYPE_Interface;
		}
		else if (ParentClass->IsChildOf(UBlueprintFunctionLibrary::StaticClass()))
		{
			BPType = BPTYPE_FunctionLibrary;
		}
	}
	else
	{
		if (TypeStr == TEXT("Interface"))
		{
			BPType = BPTYPE_Interface;
		}
		else if (TypeStr == TEXT("FunctionLibrary"))
		{
			BPType = BPTYPE_FunctionLibrary;
		}
	}

	UBlueprint* NewBP = FKismetEditorUtilities::CreateBlueprint(
		ParentClass,
		Package,
		FName(*Name),
		BPType,
		BlueprintClass,
		UBlueprintGeneratedClass::StaticClass(),
		NAME_None
	);

	if (!NewBP)
	{
		Result.bSuccess = false;
		Result.ErrorCode = CortexErrorCodes::SerializationError;
		Result.ErrorMessage = TEXT("Failed to create Blueprint");
		return Result;
	}

	// Save the Blueprint to disk
	Package->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(NewBP);

	// Save the package
	FString PackageFilename;
	if (!CortexBPAssetOpsPrivate::TryResolveBlueprintPackageFilename(PackagePath, PackageFilename))
	{
		Result.bSuccess = false;
		Result.ErrorCode = CortexErrorCodes::SaveFailed;
		Result.ErrorMessage = FString::Printf(TEXT("Failed to resolve Blueprint package filename: %s"), *PackagePath);
		return Result;
	}

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	if (!UPackage::SavePackage(Package, NewBP, *PackageFilename, SaveArgs))
	{
		Result.bSuccess = false;
		Result.ErrorCode = CortexErrorCodes::SaveFailed;
		Result.ErrorMessage = FString::Printf(TEXT("Failed to save Blueprint package: %s"), *PackagePath);
		return Result;
	}

	// Return success with asset path
	Result.bSuccess = true;
	Result.Data = MakeShared<FJsonObject>();
	Result.Data->SetStringField(TEXT("asset_path"), PackagePath);
	// Infer type from the created Blueprint when type wasn't explicitly provided
	FString ResponseType = TypeStr;
	if (ResponseType.IsEmpty())
	{
		ResponseType = FCortexBPAssetOps::DetermineBlueprintType(NewBP);
	}
	Result.Data->SetStringField(TEXT("type"), ResponseType);
	Result.Data->SetStringField(TEXT("parent_class"), FCortexBPAssetOps::ParentClassDisplayName(ParentClass));
	Result.Data->SetBoolField(TEXT("created"), true);

	return Result;
}

FString FCortexBPAssetOps::DetermineBlueprintTypeFromAssetData(const FAssetData& AssetData)
{
	return DescribeBlueprintAssetData(AssetData).Type;
}

const TArray<FString>& FCortexBPAssetOps::GetBlueprintTypeNames()
{
	static const TArray<FString> Names = []()
	{
		TArray<FString> Result;
		for (const TCHAR* Name : BlueprintTypeVocabulary)
		{
			Result.Add(Name);
		}
		return Result;
	}();
	return Names;
}

FCortexCommandResult FCortexBPAssetOps::List(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Result;

	// Optional filters: path, type, exclude_types
	FString PathFilter;
	FString TypeFilter;
	TSet<FString> ExcludedTypes;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("path"), PathFilter);

		// An empty or null 'type' means "no type filter" (routed callers send type:"" / type:null for absent).
		const TSharedPtr<FJsonValue> TypeValue = Params->TryGetField(TEXT("type"));
		FString TypeText;
		const bool bTypeAbsent = !TypeValue.IsValid() || TypeValue->IsNull()
			|| (TypeValue->TryGetString(TypeText) && TypeText.IsEmpty());
		if (!bTypeAbsent && (!TypeValue->TryGetString(TypeText) || !TryCanonicalizeBlueprintType(TypeText, TypeFilter)))
		{
			Result.bSuccess = false;
			Result.ErrorCode = CortexErrorCodes::InvalidField;
			Result.ErrorMessage = FString::Printf(
				TEXT("Invalid 'type' filter: %s (supported, case-insensitive: %s)"),
				*TypeText, *BlueprintTypeVocabularyList());
			return Result;
		}

		if (Params->HasField(TEXT("exclude_types")))
		{
			const TArray<TSharedPtr<FJsonValue>>* ExcludeArray = nullptr;
			if (!Params->TryGetArrayField(TEXT("exclude_types"), ExcludeArray))
			{
				Result.bSuccess = false;
				Result.ErrorCode = CortexErrorCodes::InvalidField;
				Result.ErrorMessage = FString::Printf(
					TEXT("'exclude_types' must be an array of strings (supported, case-insensitive: %s)"),
					*BlueprintTypeVocabularyList());
				return Result;
			}
			for (const TSharedPtr<FJsonValue>& Entry : *ExcludeArray)
			{
				FString RawType;
				FString Canonical;
				if (!Entry.IsValid() || !Entry->TryGetString(RawType) || !TryCanonicalizeBlueprintType(RawType, Canonical))
				{
					Result.bSuccess = false;
					Result.ErrorCode = CortexErrorCodes::InvalidField;
					Result.ErrorMessage = FString::Printf(
						TEXT("Invalid 'exclude_types' entry: %s (supported, case-insensitive: %s)"),
						*RawType, *BlueprintTypeVocabularyList());
					return Result;
				}
				ExcludedTypes.Add(Canonical);
			}
		}
	}

	// An empty or null 'name_filter' means "no name filter"; otherwise it is a case-insensitive substring of the asset
	// name (issue 341: finding a Blueprint by name no longer needs a filesystem search or a loaded scope).
	FString NameFilter;
	if (Params.IsValid() && Params->HasField(TEXT("name_filter")))
	{
		const TSharedPtr<FJsonValue> NameFilterValue = Params->TryGetField(TEXT("name_filter"));
		if (NameFilterValue.IsValid() && !NameFilterValue->IsNull())
		{
			// A number or boolean converts to text, so the declared type is checked rather than coerced.
			if (NameFilterValue->Type != EJson::String)
			{
				Result.bSuccess = false;
				Result.ErrorCode = CortexErrorCodes::InvalidField;
				Result.ErrorMessage = TEXT("'name_filter' must be a string (case-insensitive substring of the Blueprint asset name)");
				return Result;
			}
			NameFilter = NameFilterValue->AsString();
		}
	}

	// Query AssetRegistry for all Blueprint assets
	FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry");
	IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();

	TArray<FAssetData> BlueprintAssets;
	FARFilter Filter;
	Filter.ClassPaths.Add(UBlueprint::StaticClass()->GetClassPathName());
	Filter.bRecursiveClasses = true;

	// Apply path filter if provided
	if (!PathFilter.IsEmpty())
	{
		PathFilter = CortexBPAssetOpsPrivate::NormalizeBlueprintDirectoryPath(PathFilter);
		FString ValidationError;
		if (!CortexBPAssetOpsPrivate::ValidateReadableBlueprintPath(PathFilter, ValidationError))
		{
			Result.bSuccess = false;
			Result.ErrorCode = CortexErrorCodes::InvalidField;
			Result.ErrorMessage = ValidationError;
			return Result;
		}

		Filter.PackagePaths.Add(FName(*PathFilter));
		Filter.bRecursivePaths = true;

		TArray<FString> PathsToScan;
		PathsToScan.Add(PathFilter);
		// No forced rescan: saved assets are already registered; only not-yet-scanned paths
		// need discovery (issue #224).
		AssetRegistry.ScanPathsSynchronous(PathsToScan, false);
	}

	AssetRegistry.GetAssets(Filter, BlueprintAssets);

	// Build result array
	TArray<TSharedPtr<FJsonValue>> BlueprintsArray;
	for (const FAssetData& AssetData : BlueprintAssets)
	{
		const FBlueprintListRowInfo RowInfo = DescribeBlueprintAssetData(AssetData);
		if ((!TypeFilter.IsEmpty() && RowInfo.Type != TypeFilter) || ExcludedTypes.Contains(RowInfo.Type))
		{
			continue;
		}
		if (!NameFilter.IsEmpty() && !AssetData.AssetName.ToString().Contains(NameFilter, ESearchCase::IgnoreCase))
		{
			continue;
		}

		TSharedPtr<FJsonObject> BPObj = MakeShared<FJsonObject>();
		BPObj->SetStringField(TEXT("asset_path"), AssetData.GetObjectPathString());
		BPObj->SetStringField(TEXT("name"), AssetData.AssetName.ToString());
		BPObj->SetStringField(TEXT("type"), RowInfo.Type);
		BPObj->SetStringField(TEXT("asset_class"), RowInfo.AssetClass);
		BPObj->SetStringField(TEXT("parent_class"), RowInfo.ParentClass);
		BPObj->SetStringField(TEXT("parent_class_path"), RowInfo.ParentClassPath);
		BPObj->SetStringField(TEXT("native_parent_class"), RowInfo.NativeParentClass);

		BlueprintsArray.Add(MakeShared<FJsonValueObject>(BPObj));
	}

	// Return success with blueprints array
	Result.bSuccess = true;
	Result.Data = MakeShared<FJsonObject>();
	Result.Data->SetArrayField(TEXT("blueprints"), BlueprintsArray);
	Result.Data->SetNumberField(TEXT("count"), BlueprintsArray.Num());

	return Result;
}

FCortexCommandResult FCortexBPAssetOps::GetInfo(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Result;

	// Validate params
	if (!Params.IsValid())
	{
		Result.bSuccess = false;
		Result.ErrorCode = CortexErrorCodes::InvalidField;
		Result.ErrorMessage = TEXT("Missing params object");
		return Result;
	}

	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
	{
		Result.bSuccess = false;
		Result.ErrorCode = CortexErrorCodes::InvalidField;
		Result.ErrorMessage = TEXT("Missing or empty 'asset_path' field");
		return Result;
	}

	// Parse compact flag (default true — omit empty arrays and source field)
	bool bCompact = true;
	Params->TryGetBoolField(TEXT("compact"), bCompact);
	// Inherited functions are opt-in (issue #225): the default read lists the Blueprint's own
	// callables only, so a parent-heavy class no longer dominates the response.
	bool bIncludeInherited = false;
	Params->TryGetBoolField(TEXT("include_inherited"), bIncludeInherited);

	// Load Blueprint
	FString LoadError;
	UBlueprint* BP = LoadBlueprint(AssetPath, LoadError);
	if (!BP)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, LoadError);
	}

	// Build info object
	TSharedPtr<FJsonObject> InfoObj = MakeShared<FJsonObject>();

	// Basic info
	InfoObj->SetStringField(TEXT("name"), BP->GetName());
	InfoObj->SetStringField(TEXT("asset_path"), AssetPath);

	// Determine type using shared helper
	FString Type = FCortexBPAssetOps::DetermineBlueprintType(BP);
	InfoObj->SetStringField(TEXT("type"), Type);

	// Parent class
	if (BP->ParentClass)
	{
		InfoObj->SetStringField(TEXT("parent_class"), FCortexBPAssetOps::ParentClassDisplayName(BP->ParentClass));
		InfoObj->SetStringField(TEXT("native_parent_class"), FCortexBPAssetOps::NativeParentClassName(BP->ParentClass));
	}

	// Compilation status
	bool bIsCompiled = (BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings);
	InfoObj->SetBoolField(TEXT("is_compiled"), bIsCompiled);

	// Widget Blueprints: the UMG compiler's tick prediction (same values as the Asset Registry tags).
	CortexBPAssetOpsPrivate::AppendWidgetTickInfo(BP, InfoObj);

	// Variables
	TArray<TSharedPtr<FJsonValue>> VariablesArray;
	for (FBPVariableDescription& Variable : BP->NewVariables)
	{
		TSharedPtr<FJsonObject> VarObj = MakeShared<FJsonObject>();
		VarObj->SetStringField(TEXT("name"), Variable.VarName.ToString());
		VarObj->SetStringField(TEXT("type"), CortexBPTypeUtils::FriendlyTypeName(Variable.VarType));

		// Add default value if available
		if (!Variable.DefaultValue.IsEmpty())
		{
			VarObj->SetStringField(TEXT("default_value"), Variable.DefaultValue);
		}

		// Add exposure status
		const bool bIsExposed = CortexBPTypeUtils::IsInstanceEditable(Variable.PropertyFlags);
		VarObj->SetBoolField(TEXT("is_exposed"), bIsExposed);

		// Add category if set
		if (!Variable.Category.IsEmpty())
		{
			VarObj->SetStringField(TEXT("category"), Variable.Category.ToString());
		}

		VariablesArray.Add(MakeShared<FJsonValueObject>(VarObj));
	}
	InfoObj->SetArrayField(TEXT("variables"), VariablesArray);

	// Functions (use Blueprint->FunctionGraphs instead of GetAllGraphs)
	TArray<TSharedPtr<FJsonValue>> FunctionsArray;
	for (UEdGraph* Graph : BP->FunctionGraphs)
	{
		if (!Graph)
		{
			continue;
		}

		TSharedPtr<FJsonObject> FuncObj = MakeShared<FJsonObject>();
		FuncObj->SetStringField(TEXT("name"), Graph->GetName());

		// Serialize inputs from entry node's UserDefinedPins
		TArray<TSharedPtr<FJsonValue>> InputsArr;
		TArray<TSharedPtr<FJsonValue>> OutputsArr;

		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (UK2Node_FunctionEntry* Entry = Cast<UK2Node_FunctionEntry>(Node))
			{
				for (const TSharedPtr<FUserPinInfo>& Pin : Entry->UserDefinedPins)
				{
					TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
					P->SetStringField(TEXT("name"), Pin->PinName.ToString());
					P->SetStringField(TEXT("type"), CortexBPTypeUtils::FriendlyTypeName(Pin->PinType));
					InputsArr.Add(MakeShared<FJsonValueObject>(P));
				}
			}
			else if (UK2Node_FunctionResult* ResultNode = Cast<UK2Node_FunctionResult>(Node))
			{
				for (const TSharedPtr<FUserPinInfo>& Pin : ResultNode->UserDefinedPins)
				{
					TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
					P->SetStringField(TEXT("name"), Pin->PinName.ToString());
					P->SetStringField(TEXT("type"), CortexBPTypeUtils::FriendlyTypeName(Pin->PinType));
					OutputsArr.Add(MakeShared<FJsonValueObject>(P));
				}
			}
		}

		if (!bCompact || InputsArr.Num() > 0)
		{
			FuncObj->SetArrayField(TEXT("inputs"), InputsArr);
		}
		if (!bCompact || OutputsArr.Num() > 0)
		{
			FuncObj->SetArrayField(TEXT("outputs"), OutputsArr);
		}
		if (!bCompact || bIncludeInherited)
		{
			FuncObj->SetStringField(TEXT("source"), TEXT("blueprint"));
		}

		FunctionsArray.Add(MakeShared<FJsonValueObject>(FuncObj));
	}



	if (bIncludeInherited && BP->ParentClass)
	{
		// Collect names of Blueprint-defined functions to avoid duplicates
		TSet<FName> BlueprintFunctionNames;
		for (UEdGraph* Graph : BP->FunctionGraphs)
		{
			if (Graph)
			{
				BlueprintFunctionNames.Add(Graph->GetFName());
			}
		}

		for (TFieldIterator<UFunction> It(BP->ParentClass, EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			UFunction* Func = *It;
			if (!Func->HasAnyFunctionFlags(FUNC_BlueprintCallable | FUNC_BlueprintEvent | FUNC_BlueprintPure))
			{
				continue;
			}
			// Skip static functions — they are library utilities, not instance methods
			if (Func->HasAnyFunctionFlags(FUNC_Static))
			{
				continue;
			}
			// Skip functions defined on UObject base class (engine internals)
			if (Func->GetOuterUClass() == UObject::StaticClass())
			{
				continue;
			}
			if (BlueprintFunctionNames.Contains(Func->GetFName()))
			{
				continue; // Blueprint override already included
			}

			TSharedPtr<FJsonObject> FuncObj = MakeShared<FJsonObject>();
			FuncObj->SetStringField(TEXT("name"), Func->GetName());

			TArray<TSharedPtr<FJsonValue>> InputsArr;
			TArray<TSharedPtr<FJsonValue>> OutputsArr;

			for (TFieldIterator<FProperty> ParamIt(Func); ParamIt && (ParamIt->PropertyFlags & CPF_Parm); ++ParamIt)
			{
				FProperty* Param = *ParamIt;
				TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
				P->SetStringField(TEXT("name"), Param->GetName());
				FString TypeStr;
				FEdGraphPinType PinType;
				if (UEdGraphSchema_K2::StaticClass()->GetDefaultObject<UEdGraphSchema_K2>()->ConvertPropertyToPinType(Param, PinType))
				{
					TypeStr = CortexBPTypeUtils::FriendlyTypeName(PinType);
				}
				else
				{
					TypeStr = Param->GetCPPType();
				}
				P->SetStringField(TEXT("type"), TypeStr);

				if (Param->HasAnyPropertyFlags(CPF_ReturnParm | CPF_OutParm))
				{
					OutputsArr.Add(MakeShared<FJsonValueObject>(P));
				}
				else
				{
					InputsArr.Add(MakeShared<FJsonValueObject>(P));
				}
			}

			if (!bCompact || InputsArr.Num() > 0)
			{
				FuncObj->SetArrayField(TEXT("inputs"), InputsArr);
			}
			if (!bCompact || OutputsArr.Num() > 0)
			{
				FuncObj->SetArrayField(TEXT("outputs"), OutputsArr);
			}
			if (!bCompact || bIncludeInherited)
			{
				FuncObj->SetStringField(TEXT("source"), TEXT("inherited"));
			}
			FunctionsArray.Add(MakeShared<FJsonValueObject>(FuncObj));
		}
	}

	InfoObj->SetArrayField(TEXT("functions"), FunctionsArray);

	// Graphs (all graphs with node counts)
	TArray<TSharedPtr<FJsonValue>> GraphsArray;
	TArray<UEdGraph*> AllGraphs;
	BP->GetAllGraphs(AllGraphs);

	for (UEdGraph* Graph : AllGraphs)
	{
		if (Graph)
		{
			TSharedPtr<FJsonObject> GraphObj = MakeShared<FJsonObject>();
			GraphObj->SetStringField(TEXT("name"), Graph->GetName());
			GraphObj->SetNumberField(TEXT("node_count"), Graph->Nodes.Num());
			GraphsArray.Add(MakeShared<FJsonValueObject>(GraphObj));
		}
	}
	InfoObj->SetArrayField(TEXT("graphs"), GraphsArray);

	// Interfaces this Blueprint itself implements (#277); interfaces inherited from the parent are not listed.
	TArray<TSharedPtr<FJsonValue>> InterfacesArray;
	for (const FBPInterfaceDescription& Description : BP->ImplementedInterfaces)
	{
		if (Description.Interface == nullptr)
		{
			continue;
		}
		const UBlueprintGeneratedClass* const InterfaceBlueprintClass = Cast<UBlueprintGeneratedClass>(Description.Interface.Get());
		const UBlueprint* const InterfaceBlueprint = InterfaceBlueprintClass != nullptr
			? Cast<UBlueprint>(InterfaceBlueprintClass->ClassGeneratedBy) : nullptr;
		TSharedPtr<FJsonObject> InterfaceObj = MakeShared<FJsonObject>();
		InterfaceObj->SetStringField(TEXT("name"), InterfaceBlueprint != nullptr ? InterfaceBlueprint->GetName() : Description.Interface->GetName());
		InterfaceObj->SetStringField(TEXT("path"), InterfaceBlueprint != nullptr ? InterfaceBlueprint->GetPathName() : Description.Interface->GetPathName());
		InterfaceObj->SetBoolField(TEXT("is_blueprint"), InterfaceBlueprintClass != nullptr);
		TArray<TSharedPtr<FJsonValue>> ImplementationGraphs;
		for (const UEdGraph* Graph : Description.Graphs)
		{
			if (Graph != nullptr)
			{
				ImplementationGraphs.Add(MakeShared<FJsonValueString>(Graph->GetName()));
			}
		}
		InterfaceObj->SetArrayField(TEXT("implementation_graphs"), ImplementationGraphs);
		InterfacesArray.Add(MakeShared<FJsonValueObject>(InterfaceObj));
	}
	InfoObj->SetArrayField(TEXT("interfaces"), InterfacesArray);
	// Return success
	Result.bSuccess = true;
	Result.Data = InfoObj;

	return Result;
}

FCortexCommandResult FCortexBPAssetOps::Delete(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: asset_path")
		);
	}

	bool bForce = false;
	Params->TryGetBoolField(TEXT("force"), bForce);

	FString ValidationError;
	if (!ValidateWritableBlueprintAssetPath(AssetPath, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
	}

	// Load blueprint
	FString LoadError;
	UBlueprint* Blueprint = LoadBlueprint(AssetPath, LoadError);
	if (Blueprint == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::BlueprintNotFound,
			LoadError
		);
	}

	// LoadBlueprint resolves through a UObjectRedirector, so the loaded Blueprint can live in a
	// different package than the requested one. The mount check above only validated the redirector's
	// own path, so deleting here would delete the redirector's destination under the wrong guards.
	const FString RequestedPackageName = FPackageName::ObjectPathToPackageName(
		CortexBPAssetOpsPrivate::NormalizeBlueprintContentPath(AssetPath));
	const FString LoadedBlueprintPackage = Blueprint->GetOutermost()->GetName();
	if (!LoadedBlueprintPackage.Equals(RequestedPackageName, ESearchCase::IgnoreCase))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(
				TEXT("'%s' is a redirector to '%s'. Delete the destination by its own path."),
				*RequestedPackageName,
				*LoadedBlueprintPackage));
	}

	// Check for references unless force is true
	if (!bForce)
	{
		IAssetRegistry& AssetRegistry =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();

		TArray<FAssetIdentifier> Referencers;
		AssetRegistry.GetReferencers(
			FAssetIdentifier(Blueprint->GetOutermost()->GetFName()),
			Referencers
		);
		for (const FName& Referencer : FCortexEditorUtils::GetUnsavedReferencers({Blueprint->GetOutermost()->GetFName()}))
		{
			Referencers.AddUnique(FAssetIdentifier(Referencer));
		}

		if (Referencers.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> RefArray;
			for (const FAssetIdentifier& Ref : Referencers)
			{
				RefArray.Add(MakeShared<FJsonValueString>(Ref.ToString()));
			}
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetArrayField(TEXT("references"), RefArray);

			return FCortexCommandRouter::Error(
				CortexErrorCodes::HasReferences,
				FString::Printf(TEXT("Blueprint has %d references. Use force=true to delete anyway."),
					Referencers.Num()),
				Details
			);
		}
	}

	// Delete the asset in memory first: the shared helper removes the package file only for assets the
	// editor actually deleted, so an engine refusal (for example an open editor veto) cannot leave the
	// object loaded with its file already gone.
	TArray<UObject*> ObjectsToDelete;
	ObjectsToDelete.Add(Blueprint);
	const TArray<FString> DeleteErrors = FCortexEditorUtils::DeleteLoadedAssets(ObjectsToDelete);
	if (DeleteErrors.Num() > 0 && !DeleteErrors[0].IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			DeleteErrors[0]
		);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("deleted"), true);
	Data->SetStringField(TEXT("asset_path"), AssetPath);

	UE_LOG(LogCortexBlueprint, Log, TEXT("Deleted Blueprint: %s"), *AssetPath);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexBPAssetOps::Duplicate(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FString NewName;

	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath)
		|| !Params->TryGetStringField(TEXT("new_name"), NewName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: asset_path, new_name")
		);
	}

	// Load source blueprint
	FString LoadError;
	UBlueprint* SourceBP = LoadBlueprint(AssetPath, LoadError);
	if (SourceBP == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::BlueprintNotFound,
			LoadError
		);
	}

	// Determine destination path
	FString NewPath;
	Params->TryGetStringField(TEXT("new_path"), NewPath);
	if (NewPath.IsEmpty())
	{
		// Default to same directory as source
		NewPath = FPackageName::GetLongPackagePath(SourceBP->GetOutermost()->GetName());
	}

	NewPath = CortexBPAssetOpsPrivate::NormalizeBlueprintDirectoryPath(NewPath);
	const FString NewPackagePath = FString::Printf(TEXT("%s/%s"), *NewPath, *NewName);

	FString ValidationError;
	if (!CortexBPAssetOpsPrivate::ValidateWritableBlueprintPath(NewPackagePath, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
	}

	// Check if an asset of any class already holds the destination name
	if (CortexBPAssetOpsPrivate::DoesBlueprintPackageExist(NewPackagePath))
	{
		UObject* ExistingAsset = LoadObject<UObject>(nullptr, *FString::Printf(TEXT("%s.%s"), *NewPackagePath, *NewName));
		if (ExistingAsset != nullptr)
		{
			const bool bIsBlueprint = ExistingAsset->IsA<UBlueprint>();
			return FCortexCommandRouter::Error(
				bIsBlueprint ? CortexErrorCodes::BlueprintAlreadyExists : CortexErrorCodes::AssetAlreadyExists,
				FString::Printf(TEXT("Asset already exists: %s (%s)"), *NewPackagePath, *ExistingAsset->GetClass()->GetName())
			);
		}
	}

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex:Duplicate Blueprint %s"), *NewName)
	));

	// Create destination package
	UPackage* NewPackage = CreatePackage(*NewPackagePath);

	// Duplicate the object
	UBlueprint* NewBP = Cast<UBlueprint>(
		StaticDuplicateObject(SourceBP, NewPackage, FName(*NewName))
	);

	if (NewBP == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			TEXT("Failed to duplicate Blueprint")
		);
	}

	FAssetRegistryModule::AssetCreated(NewBP);
	NewPackage->MarkPackageDirty();

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("source"), AssetPath);
	Data->SetStringField(TEXT("new_asset_path"), NewPackagePath);
	Data->SetBoolField(TEXT("duplicated"), true);

	UE_LOG(LogCortexBlueprint, Log, TEXT("Duplicated %s -> %s"), *AssetPath, *NewPackagePath);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexBPAssetOps::Compile(const TSharedPtr<FJsonObject>& Params, const bool bSkipGarbageCollection)
{
	if (Params.IsValid() && Params->HasField(TEXT("items")))
	{
		FCortexCommandResult MixedModeError;
		if (CortexBPAssetOpsPrivate::RejectMixedBatchAndSingleTarget(Params, MixedModeError))
		{
			return MixedModeError;
		}
		FCortexBatchMutationRequest Request;
		FCortexCommandResult ParseError;
		if (!FCortexBatchMutation::ParseRequest(Params, TEXT("asset_path"), Request, ParseError))
		{
			return ParseError;
		}

		return MakeBlueprintAssetBatchCommandResult(FCortexBatchMutation::Run(
			Request,
			PreflightBatchCompileBlueprint,
			CommitBatchCompileBlueprint));
	}

	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: asset_path")
		);
	}

	FString ValidationError;
	if (!CortexBPAssetOpsPrivate::ValidateWritableCompileTargetPath(AssetPath, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
	}

	// Load blueprint
	FString LoadError;
	UBlueprint* Blueprint = LoadBlueprint(AssetPath, LoadError);
	if (Blueprint == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::BlueprintNotFound,
			LoadError
		);
	}

	const EBlueprintCompileOptions CompileOptions = (bSkipGarbageCollection || Blueprint->IsA<ULevelScriptBlueprint>())
		? EBlueprintCompileOptions::SkipGarbageCollection
		: EBlueprintCompileOptions::None;
	FCortexBPCompileOutcome Outcome;
	FCortexBPCompileSupport::Compile(Blueprint, CompileOptions, Outcome);

	if (Outcome.HasErrors())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::CompileFailed,
			FString::Printf(TEXT("Blueprint compilation failed with %d errors"), Outcome.ErrorCount),
			Outcome.ToPayload(AssetPath));
	}

	UE_LOG(LogCortexBlueprint, Log, TEXT("Compiled Blueprint: %s"), *AssetPath);

	return FCortexCommandRouter::Success(Outcome.ToPayload(AssetPath));
}

FCortexCommandResult FCortexBPAssetOps::Save(const TSharedPtr<FJsonObject>& Params)
{
	if (Params.IsValid() && Params->HasField(TEXT("items")))
	{
		FCortexCommandResult MixedModeError;
		if (CortexBPAssetOpsPrivate::RejectMixedBatchAndSingleTarget(Params, MixedModeError))
		{
			return MixedModeError;
		}
		FCortexBatchMutationRequest Request;
		FCortexCommandResult ParseError;
		if (!FCortexBatchMutation::ParseRequest(Params, TEXT("asset_path"), Request, ParseError))
		{
			return ParseError;
		}

		return MakeBlueprintAssetBatchCommandResult(FCortexBatchMutation::Run(
			Request,
			PreflightBatchSaveBlueprint,
			CommitBatchSaveBlueprint));
	}

	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: asset_path")
		);
	}

	// Level Script Blueprints are saved via save_level, not bp.save
	if (AssetPath.StartsWith(TEXT("__level_bp__:")))
	{
		const FString MapPath = AssetPath.Mid(FCString::Strlen(TEXT("__level_bp__:")));
		return FCortexCommandRouter::Error(
			TEXT("LevelBlueprintSaveError"),
			FString::Printf(
				TEXT("Use save_level with '%s' to persist Level Blueprint changes — bp.save does not apply to Level Script Blueprints"),
				*MapPath)
		);
	}

	FString ValidationError;
	if (!ValidateWritableBlueprintAssetPath(AssetPath, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
	}

	// Load blueprint
	FString LoadError;
	UBlueprint* Blueprint = LoadBlueprint(AssetPath, LoadError);
	if (Blueprint == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::BlueprintNotFound,
			LoadError
		);
	}

	UPackage* Package = Blueprint->GetOutermost();
	FString PackageFilename;
	if (!CortexBPAssetOpsPrivate::TryResolveBlueprintPackageFilename(Package->GetName(), PackageFilename))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SaveFailed,
			FString::Printf(TEXT("Failed to resolve Blueprint package filename: %s"), *Package->GetName())
		);
	}

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	bool bSaved = UPackage::SavePackage(Package, Blueprint, *PackageFilename, SaveArgs);

	if (!bSaved)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SaveFailed,
			FString::Printf(TEXT("Failed to save Blueprint: %s"), *AssetPath)
		);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("saved"), true);
	Data->SetStringField(TEXT("asset_path"), AssetPath);

	UE_LOG(LogCortexBlueprint, Log, TEXT("Saved Blueprint: %s"), *AssetPath);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexBPAssetOps::Rename(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing params object")
		);
	}

	FString SourcePath;
	FString DestPath;
	if (!Params->TryGetStringField(TEXT("source_path"), SourcePath) || SourcePath.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: source_path")
		);
	}
	if (!Params->TryGetStringField(TEXT("dest_path"), DestPath) || DestPath.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: dest_path")
		);
	}

	// Normalize destination to object path form while preserving explicit mounted roots.
	const FString NormalizedDestPath = CortexBPAssetOpsPrivate::NormalizeBlueprintContentPath(DestPath);

	if (SourcePath == NormalizedDestPath)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("source_path and dest_path must be different")
		);
	}

	FString ValidationError;
	if (!ValidateWritableBlueprintAssetPath(SourcePath, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
	}

	const FString SourcePackagePath = FPackageName::ObjectPathToPackageName(
		CortexBPAssetOpsPrivate::NormalizeBlueprintContentPath(SourcePath));
	const FString DestPackagePath = FPackageName::ObjectPathToPackageName(NormalizedDestPath);
	if (!CortexBPAssetOpsPrivate::ValidateWritableBlueprintPath(DestPackagePath, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
	}

	FString RedirectorPreflightError;
	if (!CortexBPAssetOpsPrivate::ValidateRedirectorPackageSaveRequirements(SourcePackagePath, RedirectorPreflightError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, RedirectorPreflightError);
	}

	FString LoadError;
	UBlueprint* SourceBlueprint = LoadBlueprint(SourcePath, LoadError);
	if (!SourceBlueprint)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, LoadError);
	}

	const FString DestAssetName = FPackageName::GetShortName(DestPackagePath);
	const FString DestFolderPath = FPackageName::GetLongPackagePath(DestPackagePath);

	if (DestAssetName.IsEmpty() || DestFolderPath.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Invalid destination path: %s"), *NormalizedDestPath)
		);
	}

	// Allow rename when the destination package only contains an in-memory redirector
	// (created by a prior rename in the same session). Block only on real assets.
	UPackage* ExistingDestPkg = FindPackage(nullptr, *DestPackagePath);
	const bool bDestHasRealAsset = ExistingDestPkg
		? (FindObject<UObjectRedirector>(ExistingDestPkg, *DestAssetName) == nullptr)
		: CortexBPAssetOpsPrivate::DoesBlueprintPackageExist(DestPackagePath);
	if (bDestHasRealAsset)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::BlueprintAlreadyExists,
			FString::Printf(TEXT("Blueprint already exists at destination: %s"), *NormalizedDestPath)
		);
	}

	// In MCP context, IAssetTools::RenameAssets shows a blocking dialog when level packages
	// (placed instances) reference the Blueprint. Filter to only world/map package referencers.
	IAssetRegistry& AssetRegistry =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	TArray<FAssetIdentifier> Referencers;
	AssetRegistry.GetReferencers(FAssetIdentifier(SourceBlueprint->GetOutermost()->GetFName()), Referencers);

	TArray<FString> LevelReferencers;
	for (const FAssetIdentifier& Ref : Referencers)
	{
		TArray<FAssetData> RefAssets;
		FARFilter RefFilter;
		RefFilter.PackageNames.Add(Ref.PackageName);
		AssetRegistry.GetAssets(RefFilter, RefAssets);
		for (const FAssetData& RefAsset : RefAssets)
		{
			if (RefAsset.AssetClassPath == UWorld::StaticClass()->GetClassPathName())
			{
				LevelReferencers.Add(Ref.PackageName.ToString());
			}
		}
	}

	if (LevelReferencers.Num() > 0)
	{
		TArray<TSharedPtr<FJsonValue>> RefArray;
		RefArray.Reserve(LevelReferencers.Num());
		for (const FString& Ref : LevelReferencers)
		{
			RefArray.Add(MakeShared<FJsonValueString>(Ref));
		}
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetArrayField(TEXT("level_references"), RefArray);
		return FCortexCommandRouter::Error(
			CortexErrorCodes::HasReferences,
			FString::Printf(TEXT("Rename blocked: Blueprint is placed in %d level(s). Fix up level placements before renaming."), LevelReferencers.Num()),
			Details
		);
	}

	FAssetToolsModule& AssetToolsModule =
		FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools");
	TArray<FAssetRenameData> RenameAssets;
	RenameAssets.Emplace(SourceBlueprint, DestFolderPath, DestAssetName);

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Rename Blueprint %s"), *SourceBlueprint->GetName())
	));
	// Suppress interactive dialogs (e.g., CDO soft-reference warning) in live editor MCP sessions.
	// GIsRunningUnattendedScript is checked by FMessageDialog::Open() — when true it returns
	// the caller's default value instead of showing a blocking dialog.
	// Tests are unaffected: NullRHI causes CanAddModalWindow() to return false before this check.
	TGuardValue<bool> SuppressDialogs(GIsRunningUnattendedScript, true);
	const bool bRenamed = AssetToolsModule.Get().RenameAssets(RenameAssets);
	if (!bRenamed)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Failed to rename Blueprint from %s to %s"), *SourcePath, *NormalizedDestPath)
		);
	}

	// Keep registry state current for callers that immediately fix up the in-memory
	// redirector created by RenameAssets.
	AssetRegistry.Tick(0.0f);

	FString RedirectorError;
	if (!CortexBPAssetOpsPrivate::EnsureRedirectorPackage(SourcePackagePath, SourceBlueprint, RedirectorError))
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("old_path"), SourcePath);
		Data->SetStringField(TEXT("new_path"), NormalizedDestPath);
		Data->SetBoolField(TEXT("renamed"), true);
		Data->SetBoolField(TEXT("redirector_created"), false);
		Data->SetBoolField(TEXT("partial_success"), true);
		Data->SetStringField(TEXT("redirector_error"), RedirectorError);

		FCortexCommandResult PartialResult = FCortexCommandRouter::Success(Data);
		PartialResult.Warnings.Add(FString::Printf(
			TEXT("Blueprint was renamed to %s, but redirector creation failed: %s"),
			*NormalizedDestPath,
			*RedirectorError));
		return PartialResult;
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("old_path"), SourcePath);
	Data->SetStringField(TEXT("new_path"), NormalizedDestPath);
	Data->SetBoolField(TEXT("renamed"), true);
	Data->SetBoolField(TEXT("redirector_created"), true);
	Data->SetBoolField(TEXT("partial_success"), false);

	return FCortexCommandRouter::Success(Data);
}

