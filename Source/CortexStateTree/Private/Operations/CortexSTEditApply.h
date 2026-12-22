#pragma once

#include "CoreMinimal.h"
#include "CortexSTTypes.h"
#include "CortexTypes.h"
#include "Misc/Guid.h"

class FJsonObject;
class FJsonValue;
class UStateTreeState;

/** One transactional StateTree editor mutation of nodes or bindings. */
struct FCortexSTEdit
{
	FString Label;
	/** States whose content the mutation changes, for the transaction. */
	TArray<UStateTreeState*> States;
	TFunction<void()> Mutate;
	/** Bindings the mutation broke; a non-empty result rolls the call back. */
	TFunction<TArray<TSharedPtr<FJsonValue>>()> FindBrokenBindings;
	/** When valid, the readback checks that this node exists (or not) afterwards. */
	FGuid NodeId;
	bool bNodeExistsAfter = true;
	int32 NodeCountAfter = 0;
	int32 BindingCountAfter = 0;
	bool bChanges = true;
	bool bCompile = false;
	bool bSave = false;
};

namespace CortexSTEdit
{
/** Absent leaves OutValue false; present must be a boolean. */
bool ReadBool(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, bool& OutValue, FCortexCommandResult& OutError);

/** Absent leaves OutValue empty; present must be a non-empty string. */
bool ReadString(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, FString& OutValue, FCortexCommandResult& OutError);

/** asset_path, availability, quarantine, compile/save flags, load and the stale-write guard. */
bool Open(const TSharedPtr<FJsonObject>& Params, FCortexSTAssetContext& OutContext, FCortexSTEdit& OutEdit, FCortexCommandResult& OutError);

/**
 * Runs Edit.Mutate in one transaction, then compiles/saves as requested and fills Data's common fields. A failed phase restores
 * the node arrays and bindings, verifies them and quarantines the asset if that fails.
 */
FCortexCommandResult Apply(const FCortexSTAssetContext& Context, const FCortexSTEdit& Edit, const TSharedPtr<FJsonObject>& Data);

/** Response of a call that writes nothing (dry run or no-op). */
FCortexCommandResult Unapplied(const FCortexSTAssetContext& Context, const TSharedPtr<FJsonObject>& Data);
}
