#include "Operations/CortexAIAsset.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BehaviorTreeTypes.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTreeEditor.h"
#include "CortexAssetFingerprint.h"
#include "CortexAssetMutationGuard.h"
#include "CortexBatchMutation.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexSerializer.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Misc/PackageName.h"
#include "Serialization/ArchiveObjectCrc32.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectHash.h"

namespace
{
/** Runtime indices and resolved key ids are transient; hashing them would change the token on reload. */
class FCortexAIContentCrc : public FArchiveObjectCrc32
{
public:
	virtual bool ShouldSkipProperty(const FProperty* Property) const override
	{
		return Property->HasAnyPropertyFlags(CPF_Transient) || FArchiveObjectCrc32::ShouldSkipProperty(Property);
	}
};
}

FCortexCommandResult CortexAI::Fail(const FString& Code, const FString& Message, TSharedPtr<FJsonObject> Details)
{
	return FCortexCommandRouter::Error(Code, Message, MoveTemp(Details));
}

bool CortexAI::GetString(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, FString& Out, FCortexCommandResult& OutError)
{
	if (!Params.IsValid() || !Params->TryGetStringField(Field, Out) || Out.IsEmpty())
	{
		OutError = Fail(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Missing required param: %s"), Field));
		return false;
	}
	return true;
}

bool CortexAI::GetBool(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field)
{
	bool bValue = false;
	return Params.IsValid() && Params->TryGetBoolField(Field, bValue) && bValue;
}

UObject* CortexAI::LoadAsset(const TSharedPtr<FJsonObject>& Params, UClass* AssetClass, FCortexCommandResult& OutError)
{
	FString Path;
	if (!GetString(Params, TEXT("asset_path"), Path, OutError))
	{
		return nullptr;
	}
	UObject* Asset = nullptr;
	FString ResolvedPath;
	if (FCortexEditorUtils::FindAssetObject(Path, AssetClass, Asset, ResolvedPath) != FCortexEditorUtils::EAssetPathStatus::Found)
	{
		OutError = Fail(CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("%s not found: %s"), *AssetClass->GetName(), *Path));
		return nullptr;
	}
	return Asset;
}

FCortexCommandResult CortexAI::ListAssets(const TSharedPtr<FJsonObject>& Params, const UClass* AssetClass, const TCHAR* Field)
{
	FString PathFilter = TEXT("/Game");
	int32 Limit = 200;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("path_filter"), PathFilter);
		Params->TryGetNumberField(TEXT("limit"), Limit);
	}
	PathFilter = FCortexEditorUtils::NormalizeMountedContentPath(PathFilter);
	PathFilter.RemoveFromEnd(TEXT("/"));

	FARFilter Filter;
	Filter.ClassPaths.Add(AssetClass->GetClassPathName());
	Filter.bRecursiveClasses = true;
	Filter.PackagePaths.Add(FName(*PathFilter));
	Filter.bRecursivePaths = true;
	TArray<FAssetData> Assets;
	IAssetRegistry::GetChecked().GetAssets(Filter, Assets);
	Assets.Sort([](const FAssetData& A, const FAssetData& B) { return A.GetObjectPathString() < B.GetObjectPathString(); });

	const int32 Count = Limit > 0 ? FMath::Min(Limit, Assets.Num()) : Assets.Num();
	TArray<TSharedPtr<FJsonValue>> Entries;
	Entries.Reserve(Count);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("asset_path"), Assets[Index].GetObjectPathString());
		Entry->SetStringField(TEXT("name"), Assets[Index].AssetName.ToString());
		Entries.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(Field, Entries);
	Data->SetNumberField(TEXT("count"), Entries.Num());
	Data->SetNumberField(TEXT("total"), Assets.Num());
	Data->SetStringField(TEXT("path_filter"), PathFilter);
	return FCortexCommandRouter::Success(Data);
}

UClass* CortexAI::ResolveClass(const FString& Name, const UClass* Base, bool bAllowAbstract)
{
	UClass* Found = nullptr;
	if (Name.StartsWith(TEXT("/Script/")))
	{
		Found = LoadObject<UClass>(nullptr, *Name, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	else if (Name.StartsWith(TEXT("/")))
	{
		FString BlueprintPath = Name;
		if (BlueprintPath.Contains(TEXT(".")))
		{
			BlueprintPath.RemoveFromEnd(TEXT("_C"), ESearchCase::CaseSensitive);
		}
		UObject* Blueprint = nullptr;
		FString ResolvedPath;
		if (FCortexEditorUtils::FindAssetObject(BlueprintPath, UBlueprint::StaticClass(), Blueprint, ResolvedPath)
			== FCortexEditorUtils::EAssetPathStatus::Found)
		{
			Found = CastChecked<UBlueprint>(Blueprint)->GeneratedClass;
		}
	}
	else
	{
		TArray<UClass*> Classes;
		GetDerivedClasses(Base, Classes);
		Classes.Add(const_cast<UClass*>(Base));
		for (UClass* Class : Classes)
		{
			if (Class->GetName() == Name || Class->GetName() == Name + TEXT("_C"))
			{
				Found = Class;
				break;
			}
		}
	}

	const bool bUsable = Found && Found->IsChildOf(Base)
		&& (bAllowAbstract || !Found->HasAnyClassFlags(CLASS_Abstract))
		&& !Found->HasAnyClassFlags(CLASS_Deprecated | CLASS_NewerVersionExists)
		&& !Found->GetName().StartsWith(TEXT("SKEL_")) && !Found->GetName().StartsWith(TEXT("REINST_"));
	return bUsable ? Found : nullptr;
}

TSharedPtr<FJsonObject> CortexAI::MakeFingerprint(UObject* Asset)
{
	TSharedPtr<FJsonObject> Fingerprint = MakeObjectAssetFingerprint(Asset).ToJson();
	Fingerprint->SetNumberField(TEXT("content_hash"), static_cast<double>(FCortexAIContentCrc().Crc32(Asset)));
	return Fingerprint;
}

bool CortexAI::CheckWrite(UObject* Asset, const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
{
	if (GEditor && GEditor->PlayWorld)
	{
		OutError = Fail(CortexErrorCodes::InvalidOperation, TEXT("Stop Play In Editor before changing AI assets"));
		return false;
	}
	FString Reason;
	if (FCortexAssetMutationGuard::IsBlocked(Asset, Reason))
	{
		OutError = Fail(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Asset is blocked by a previous failed operation: %s"), *Reason));
		return false;
	}
	if (!FCortexEditorUtils::IsWritableMountedContentPath(Asset->GetOutermost()->GetName(), Reason))
	{
		OutError = Fail(CortexErrorCodes::InvalidOperation, Reason);
		return false;
	}

	const TSharedPtr<FJsonObject>* Expected = nullptr;
	const bool bHasExpected = Params->TryGetObjectField(TEXT("expected_fingerprint"), Expected) && Expected && Expected->IsValid();
	if (!bHasExpected && GetBool(Params, TEXT("dry_run")) && !Params->HasField(TEXT("expected_fingerprint")))
	{
		return true;
	}
	const TSharedPtr<FJsonObject> Current = MakeFingerprint(Asset);
	if (!bHasExpected || !(*Expected)->HasTypedField<EJson::Number>(TEXT("content_hash"))
		|| !FCortexBatchMutation::FingerprintsMatch(Current, *Expected))
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetObjectField(TEXT("current_fingerprint"), Current);
		OutError = Fail(CortexErrorCodes::StalePrecondition,
			bHasExpected
				? TEXT("expected_fingerprint does not match the current asset")
				: TEXT("expected_fingerprint is required; read the asset or preview with dry_run first"),
			Details);
		return false;
	}
	return true;
}

bool CortexAI::SaveAsset(UObject* Asset, FCortexCommandResult& OutError)
{
	UPackage* Package = Asset->GetOutermost();
	FString Filename;
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	Args.SaveFlags = SAVE_NoError;
	if (!FPackageName::TryConvertLongPackageNameToFilename(Package->GetName(), Filename, FPackageName::GetAssetPackageExtension())
		|| !UPackage::SavePackage(Package, Asset, *Filename, Args))
	{
		OutError = Fail(CortexErrorCodes::SaveFailed,
			FString::Printf(TEXT("Change applied but the package could not be saved: %s"), *Package->GetName()));
		return false;
	}
	return true;
}

TSharedRef<FJsonObject> CortexAI::EditedProperties(const UObject* Node, bool bInstanceEditableOnly)
{
	const EPropertyFlags Excluded = CPF_Transient | (bInstanceEditableOnly ? CPF_EditConst | CPF_DisableEditOnInstance : CPF_None);
	const UObject* Default = Node->GetClass()->GetDefaultObject();
	TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
	for (TFieldIterator<FProperty> It(Node->GetClass()); It; ++It)
	{
		if (!It->HasAnyPropertyFlags(CPF_Edit) || It->HasAnyPropertyFlags(Excluded) || It->Identical_InContainer(Node, Default))
		{
			continue;
		}
		const void* Value = It->ContainerPtrToValuePtr<void>(Node);
		const FStructProperty* Struct = CastField<FStructProperty>(*It);
		if (Struct && Struct->Struct == FBlackboardKeySelector::StaticStruct())
		{
			Json->SetStringField(It->GetName(), static_cast<const FBlackboardKeySelector*>(Value)->SelectedKeyName.ToString());
		}
		else
		{
			Json->SetField(It->GetName(), FCortexSerializer::PropertyToJson(*It, Value));
		}
	}
	return Json;
}

void CortexAI::RefreshOpenBlackboardViews()
{
	UAssetEditorSubsystem* Editors = GEditor ? GEditor->GetEditorSubsystem<UAssetEditorSubsystem>() : nullptr;
	if (!Editors)
	{
		return;
	}
	for (UObject* Asset : Editors->GetAllEditedAssets())
	{
		if (!Asset->IsA<UBehaviorTree>() && !Asset->IsA<UBlackboardData>())
		{
			continue;
		}
		for (IAssetEditorInstance* Editor : Editors->FindEditorsForAsset(Asset))
		{
			if (Editor->GetEditorName() == TEXT("Behavior Tree"))
			{
				static_cast<FBehaviorTreeEditor*>(Editor)->HandleDebuggedBlackboardChanged(nullptr);
			}
		}
	}
}
