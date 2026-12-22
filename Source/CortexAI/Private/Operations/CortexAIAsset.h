#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

/** Shared parameter, asset, fingerprint and save handling of the `ai` commands. */
namespace CortexAI
{
	FCortexCommandResult Fail(const FString& Code, const FString& Message, TSharedPtr<FJsonObject> Details = nullptr);
	bool GetString(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, FString& Out, FCortexCommandResult& OutError);
	bool GetBool(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field);

	/** The asset at Params.asset_path, or null with ASSET_NOT_FOUND (also for another asset class). */
	UObject* LoadAsset(const TSharedPtr<FJsonObject>& Params, UClass* AssetClass, FCortexCommandResult& OutError);

	template <typename T>
	T* LoadAsset(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
	{
		return static_cast<T*>(LoadAsset(Params, T::StaticClass(), OutError));
	}

	/** Assets of a class under path_filter, sorted by object path, honoring limit. */
	FCortexCommandResult ListAssets(const TSharedPtr<FJsonObject>& Params, const UClass* AssetClass, const TCHAR* Field);

	/**
	 * A class of the Base family by class name, /Script/ path, Blueprint asset path or generated class path.
	 * Null when missing, deprecated, of another family or, unless allowed, abstract.
	 */
	UClass* ResolveClass(const FString& Name, const UClass* Base, bool bAllowAbstract = false);

	/** Object fingerprint plus a hash over the persistent state of the asset and its subobjects. */
	TSharedPtr<FJsonObject> MakeFingerprint(UObject* Asset);

	/** PIE, mutation block, writable root and expected_fingerprint checks of a write. */
	bool CheckWrite(UObject* Asset, const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError);

	bool SaveAsset(UObject* Asset, FCortexCommandResult& OutError);

	/**
	 * Rebuilds the key lists of open Behavior Tree / Blackboard editors. Their rows reference entries of
	 * UBlackboardData::Keys and do not observe changes made from outside the editor.
	 */
	void RefreshOpenBlackboardViews();

	/**
	 * Editable properties of a node that differ from its class default, with full values. Key selectors read
	 * as their key name. bInstanceEditableOnly limits the set to what set_node_properties accepts.
	 */
	TSharedRef<FJsonObject> EditedProperties(const UObject* Node, bool bInstanceEditableOnly);
}
