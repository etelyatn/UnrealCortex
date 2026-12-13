#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "MetasoundFrontendDocument.h"

class UMetaSoundBuilderBase;
class UObject;

namespace CortexMetaSound
{
	struct FAssetPath
	{
		FString PackageName;
		FString AssetName;
		FString PackagePath;
		FString ObjectPath;
	};

	/** Validate a new asset path, split it, and refuse an existing package. */
	bool ParseNewAssetPath(
		const FString& InPath,
		FAssetPath& OutPath,
		FCortexCommandResult& OutError);

	/** Load a source or patch asset; wrong asset types are refused explicitly. */
	bool LoadMetaSoundAsset(
		const FString& InPath,
		UObject*& OutAsset,
		FString& OutResolvedPath,
		FCortexCommandResult& OutError);

	/** The asset's edit-time document builder (starts one when needed). */
	UMetaSoundBuilderBase* AcquireBuilder(UObject* Asset, FCortexCommandResult& OutError);

	/** Require expected_fingerprint, its content CRC, and a match with the current fingerprint. */
	bool CheckFingerprint(
		const TSharedPtr<FJsonObject>& Params,
		UObject* Asset,
		FCortexCommandResult& OutError);

	TSharedPtr<FJsonObject> MakeFingerprint(UObject* Asset);

	bool SaveAsset(
		UObject* Asset,
		TArray<FString>& OutSavedPackages,
		FCortexCommandResult& OutError);

	void NotifyMutation(UObject* Asset);

	/** Resolve a node reference object {node: guid-or-unique-name} inside a page graph. */
	const FMetasoundFrontendNode* ResolveNodeRef(
		const FMetasoundFrontendGraph& Graph,
		const TSharedPtr<FJsonObject>& Ref,
		const TCHAR* FieldDescription,
		FCortexCommandResult& OutError);

	/** Resolve a node by GUID string first, then by unique node name. Null with a refusal on failure. */
	const FMetasoundFrontendNode* ResolveNodeToken(
		const FMetasoundFrontendGraph& Graph,
		const FString& Token,
		FCortexCommandResult& OutError);
} // namespace CortexMetaSound
