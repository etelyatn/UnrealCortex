#include "Operations/CortexMetaSoundAsset.h"

#include "CortexAssetFingerprint.h"
#include "CortexBatchMutation.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexMetaSoundErrorCodes.h"
#include "Operations/CortexMetaSoundTypes.h"
#include "MetasoundBuilderBase.h"
#include "MetasoundDocumentInterface.h"
#include "MetasoundEditorSubsystem.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace CortexMetaSound
{
	namespace
	{
		FCortexCommandResult MakeDetailsError(
			const FString& Code,
			const FString& Message,
			const TCHAR* Field,
			const FString& Value)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(Field, Value);
			return Error(Code, Message, Details);
		}

		const IMetaSoundDocumentInterface* GetDocumentInterface(const UObject* Asset)
		{
			return Asset != nullptr ? Cast<const IMetaSoundDocumentInterface>(Asset) : nullptr;
		}
	} // namespace

	bool ParseNewAssetPath(
		const FString& InPath,
		FAssetPath& OutPath,
		FCortexCommandResult& OutError)
	{
		const FString ObjectPath = FCortexEditorUtils::ResolveAssetObjectPath(InPath);
		if (ObjectPath.IsEmpty())
		{
			OutError = InvalidField(TEXT("asset_path is empty"));
			return false;
		}

		const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
		const FString ShortName = FPackageName::GetShortName(PackageName);
		bool bIsContentRoot = false;
		for (const FString& Root : FCortexEditorUtils::GetWritableMountedContentRoots())
		{
			if (PackageName.Equals(Root, ESearchCase::IgnoreCase))
			{
				bIsContentRoot = true;
				break;
			}
		}

		if (PackageName.IsEmpty()
			|| PackageName.EndsWith(TEXT("/"))
			|| ShortName.IsEmpty()
			|| bIsContentRoot
			|| !FPackageName::IsValidLongPackageName(PackageName))
		{
			OutError = InvalidValue(FString::Printf(TEXT("'%s' is not a valid asset package path"), *InPath));
			return false;
		}

		FString Filename;
		FString ValidationError;
		if (!FCortexEditorUtils::ValidateNewAssetPackageName(PackageName, Filename, ValidationError))
		{
			OutError = InvalidValue(ValidationError);
			return false;
		}

		if (FindPackage(nullptr, *PackageName) != nullptr || FPackageName::DoesPackageExist(PackageName))
		{
			OutError = MakeDetailsError(
				CortexErrorCodes::AssetAlreadyExists,
				FString::Printf(TEXT("An asset already exists at '%s'"), *PackageName),
				TEXT("asset_path"),
				PackageName);
			return false;
		}

		OutPath.PackageName = PackageName;
		OutPath.AssetName = FPackageName::GetShortName(PackageName);
		OutPath.PackagePath = FPackageName::GetLongPackagePath(PackageName);
		OutPath.ObjectPath = PackageName + TEXT(".") + OutPath.AssetName;
		return true;
	}

	bool LoadMetaSoundAsset(
		const FString& InPath,
		UObject*& OutAsset,
		FString& OutResolvedPath,
		FCortexCommandResult& OutError)
	{
		OutAsset = nullptr;
		OutResolvedPath.Reset();

		UObject* Asset = nullptr;
		const FCortexEditorUtils::EAssetPathStatus Status = FCortexEditorUtils::FindAssetObject(
			InPath, UObject::StaticClass(), Asset, OutResolvedPath);

		if (Status != FCortexEditorUtils::EAssetPathStatus::Found)
		{
			FString Message;
			switch (Status)
			{
			case FCortexEditorUtils::EAssetPathStatus::Empty:
			case FCortexEditorUtils::EAssetPathStatus::InvalidPackage:
				Message = FString::Printf(TEXT("'%s' is not a valid asset path"), *InPath);
				break;

			default:
				Message = FString::Printf(TEXT("No asset exists at '%s'"), *InPath);
				break;
			}

			OutError = MakeDetailsError(CortexErrorCodes::AssetNotFound, Message, TEXT("asset_path"), InPath);
			return false;
		}

		if (!IsSourceAsset(Asset) && !IsPatchAsset(Asset))
		{
			OutError = MakeDetailsError(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("'%s' is a %s; a MetaSound Source or Patch is required"),
					*OutResolvedPath, *Asset->GetClass()->GetName()),
				TEXT("asset_path"),
				OutResolvedPath);
			return false;
		}

		OutAsset = Asset;
		return true;
	}

	UMetaSoundBuilderBase* AcquireBuilder(UObject* Asset, FCortexCommandResult& OutError)
	{
		if (Asset == nullptr)
		{
			OutError = InvalidOperationError(TEXT("Cannot edit a null MetaSound asset"));
			return nullptr;
		}

		UMetaSoundEditorSubsystem& EditorSubsystem = UMetaSoundEditorSubsystem::GetChecked();
		TScriptInterface<IMetaSoundDocumentInterface> DocumentInterface(Asset);
		if (DocumentInterface.GetInterface() == nullptr)
		{
			OutError = Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("'%s' does not implement the MetaSound document interface"), *Asset->GetPathName()));
			return nullptr;
		}

		EMetaSoundBuilderResult BuilderResult = EMetaSoundBuilderResult::Failed;
		UMetaSoundBuilderBase* Builder = EditorSubsystem.FindOrBeginBuilding(DocumentInterface, BuilderResult);
		if (Builder == nullptr || BuilderResult != EMetaSoundBuilderResult::Succeeded)
		{
			OutError = Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Could not open an editor builder for '%s'"), *Asset->GetPathName()));
			return nullptr;
		}

		return Builder;
	}

	TSharedPtr<FJsonObject> MakeFingerprint(UObject* Asset)
	{
		const IMetaSoundDocumentInterface* DocumentInterface = GetDocumentInterface(Asset);
		if (DocumentInterface == nullptr)
		{
			return nullptr;
		}

		const uint32 ContentCrc = ComputeDocumentCrc(DocumentInterface->GetConstDocument());
		return MakeObjectAssetFingerprint(Asset, ContentCrc).ToJson();
	}

	bool CheckFingerprint(
		const TSharedPtr<FJsonObject>& Params,
		UObject* Asset,
		FCortexCommandResult& OutError)
	{
		const TSharedPtr<FJsonObject>* Expected = nullptr;
		if (!Params.IsValid()
			|| !Params->TryGetObjectField(TEXT("expected_fingerprint"), Expected)
			|| Expected == nullptr
			|| !Expected->IsValid())
		{
			OutError = Error(
				CortexErrorCodes::StalePrecondition,
				TEXT("expected_fingerprint is required; read it from metasound_cmd get_graph"));
			return false;
		}

		const TSharedPtr<FJsonObject> Current = MakeFingerprint(Asset);
		if (!Current.IsValid())
		{
			OutError = Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("Could not fingerprint the MetaSound asset"));
			return false;
		}

		if (!(*Expected)->HasTypedField<EJson::Number>(TEXT("compiled_signature_crc")))
		{
			OutError = Error(
				CortexErrorCodes::StalePrecondition,
				TEXT("expected_fingerprint must include compiled_signature_crc from metasound_cmd get_graph"));
			return false;
		}

		if (!FCortexBatchMutation::FingerprintsMatch(Current, *Expected))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetObjectField(TEXT("current_fingerprint"), Current);
			OutError = Error(
				CortexErrorCodes::StalePrecondition,
				TEXT("The MetaSound changed since the fingerprint was captured; re-read metasound_cmd get_graph"),
				Details);
			return false;
		}

		return true;
	}

	bool SaveAsset(
		UObject* Asset,
		TArray<FString>& OutSavedPackages,
		FCortexCommandResult& OutError)
	{
		OutSavedPackages.Reset();

		if (Asset == nullptr || Asset->GetPackage() == nullptr)
		{
			OutError = Error(CortexErrorCodes::InvalidOperation, TEXT("Cannot save a MetaSound without a package"));
			return false;
		}

		UPackage* Package = Asset->GetPackage();
		const FString PackageName = Package->GetName();
		FString PackageFilename;
		if (!FPackageName::DoesPackageExist(PackageName, &PackageFilename))
		{
			PackageFilename = FPackageName::LongPackageNameToFilename(
				PackageName, FPackageName::GetAssetPackageExtension());
		}

		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Package, Asset, *PackageFilename, SaveArgs))
		{
			OutError = Error(
				CortexErrorCodes::SaveFailed,
				FString::Printf(TEXT("Failed to save MetaSound package: %s"), *PackageName));
			return false;
		}

		OutSavedPackages.Add(PackageName);
		return true;
	}

	void NotifyMutation(UObject* Asset)
	{
		if (Asset != nullptr)
		{
			FCortexEditorUtils::NotifyAssetModified(Asset);
		}
	}

	const FMetasoundFrontendNode* ResolveNodeToken(
		const FMetasoundFrontendGraph& Graph,
		const FString& Token,
		FCortexCommandResult& OutError)
	{
		if (Token.IsEmpty())
		{
			OutError = InvalidField(TEXT("Node reference must not be empty"));
			return nullptr;
		}

		FGuid NodeGuid;
		if (FGuid::Parse(Token, NodeGuid))
		{
			if (const FMetasoundFrontendNode* Node = Graph.Nodes.FindByPredicate(
				[&NodeGuid](const FMetasoundFrontendNode& Candidate)
				{
					return Candidate.GetID() == NodeGuid;
				}))
			{
				return Node;
			}

			OutError = MakeDetailsError(
				CortexMetaSoundErrorCodes::NodeNotFound,
				FString::Printf(TEXT("No node with id '%s' exists on this page"), *Token),
				TEXT("node"),
				Token);
			return nullptr;
		}

		TArray<const FMetasoundFrontendNode*> Matches;
		for (const FMetasoundFrontendNode& Node : Graph.Nodes)
		{
			if (Node.Name.ToString().Equals(Token, ESearchCase::CaseSensitive))
			{
				Matches.Add(&Node);
			}
		}

		if (Matches.Num() == 1)
		{
			return Matches[0];
		}

		if (Matches.Num() > 1)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("node"), Token);
			Details->SetNumberField(TEXT("match_count"), Matches.Num());
			OutError = Error(
				CortexMetaSoundErrorCodes::AmbiguousNode,
				FString::Printf(TEXT("Node name '%s' matches %d nodes on this page; use the node id"),
					*Token, Matches.Num()),
				Details);
			return nullptr;
		}

		OutError = MakeDetailsError(
			CortexMetaSoundErrorCodes::NodeNotFound,
			FString::Printf(TEXT("No node with id or name '%s' exists on this page"), *Token),
			TEXT("node"),
			Token);
		return nullptr;
	}

	const FMetasoundFrontendNode* ResolveNodeRef(
		const FMetasoundFrontendGraph& Graph,
		const TSharedPtr<FJsonObject>& Ref,
		const TCHAR* FieldDescription,
		FCortexCommandResult& OutError)
	{
		FString Token;
		if (!Ref.IsValid() || !Ref->TryGetStringField(TEXT("node"), Token) || Token.IsEmpty())
		{
			OutError = InvalidField(FString::Printf(TEXT("%s needs a 'node' id or unique name"), FieldDescription));
			return nullptr;
		}

		return ResolveNodeToken(Graph, Token, OutError);
	}
} // namespace CortexMetaSound
