#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class UCustomizableObject;
class UCustomizableObjectInstance;
class UEdGraph;
class UEdGraphNode;
class UObject;
class UPackage;

namespace CortexCO
{
	bool LoadCustomizableObject(
		const FString& AssetPath,
		UCustomizableObject*& OutObject,
		FString& OutErrorCode,
		FString& OutError);

	bool LoadInstance(
		const FString& AssetPath,
		UCustomizableObjectInstance*& OutInstance,
		FString& OutErrorCode,
		FString& OutError);

	UEdGraph* GetSourceGraph(UCustomizableObject* Object);

	/** Find the base Object node (reflected bIsBase) in the object's graph. */
	UEdGraphNode* FindBaseObjectNode(UCustomizableObject* Object);

	/** Read the base Object node's ParentObject via reflection. Returns false when no base node exists. */
	bool ReadParentObject(UCustomizableObject* Object, UCustomizableObject*& OutParent, bool& bOutHasBaseNode);

	/**
	 * Guarded parent-chain walk: never calls GetRootObject on an unvalidated chain.
	 * A root CO with no base node resolves to itself so compile can report compiler diagnostics.
	 * A child whose parent lacks a base node returns PARENT_GRAPH_INVALID.
	 */
	bool ResolveRootObjectGuarded(UCustomizableObject* Object, UCustomizableObject*& OutRoot, FString& OutError);

	bool IsMutableActive();

	/** Short UClass name used by get_graph/add_node. */
	FString GetNodeClassShortName(const UEdGraphNode* Node);

	/** Save the asset's package with SAVE_NoError; returns false and fills OutError on failure. */
	bool SaveAssetPackage(UObject* Asset, FString& OutError);

	void NotifyModified(UObject* Asset);

	/** Common param readers. */
	bool TryGetStringFieldOrError(
		const TSharedPtr<FJsonObject>& Params,
		const FString& Field,
		FString& OutValue,
		FString& OutError);

	FString FormatSecondsNow();

	/** Transaction helper with transaction-undo rollback and package dirty-state preservation. */
	class FCortexCOTransaction
	{
	public:
		FCortexCOTransaction(const FString& Title, const TArray<UObject*>& ObjectsToSnapshot);
		~FCortexCOTransaction();

		FCortexCOTransaction(const FCortexCOTransaction&) = delete;
		FCortexCOTransaction& operator=(const FCortexCOTransaction&) = delete;

		/** Commit the transaction normally. */
		void Commit();

		/** Cancel before any mutation happened. */
		void CancelNoMutation();

		/**
		 * Roll back a transaction after mutation: end it, undo with GEditor->UndoTransaction(false),
		 * and restore the snapshotted package dirty flags. Returns true when undo succeeded.
		 */
		bool Rollback();

		bool IsOpen() const { return Transaction != nullptr; }

	private:
		void SnapshotDirtyFlags(const TArray<UObject*>& ObjectsToSnapshot);
		void SnapshotPinNames(const TArray<UObject*>& ObjectsToSnapshot);
		void RestorePinNames();

		FScopedTransaction* Transaction = nullptr;
		TArray<TPair<TWeakObjectPtr<UPackage>, bool>> DirtyFlags;
		/** Name and type casing of a pin before the mutation. */
		struct FPinNaming
		{
			FName Name;
			FName Category;
			FName SubCategory;
		};
		TMap<TWeakObjectPtr<UObject>, TMap<FGuid, FPinNaming>> PinNamesByNode;
		bool bClosed = false;
	};
}
