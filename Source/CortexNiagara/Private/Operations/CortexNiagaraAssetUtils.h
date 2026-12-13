#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;
class UNiagaraEmitter;
class UNiagaraScript;
class UNiagaraSystem;
class UObject;

/** Options a guarded Niagara asset mutation reads from its command params. */
struct FCortexNiagaraMutationOptions
{
	TSharedPtr<FJsonObject> ExpectedFingerprint;
	bool bDryRun = false;
	bool bSave = false;
};

/** Asset resolution, fingerprint, save and response helpers shared by the Niagara read and author ops. */
struct FCortexNiagaraAssetUtils
{
	/** Loads a UNiagaraSystem named by asset_path (package path, object path or generated path). */
	static bool ResolveSystem(
		const TSharedPtr<FJsonObject>& Params,
		FString& OutAssetPath,
		UNiagaraSystem*& OutSystem,
		FCortexCommandResult& OutError);

	/** Loads any asset by path with the shared no-warning resolver. */
	static bool ResolveAsset(
		const FString& AssetPath,
		UClass* AssetClass,
		UObject*& OutObject,
		FString& OutResolvedPath,
		FCortexCommandResult& OutError);

	/** Resolves an emitter template path, or a short name under /Niagara/DefaultAssets/Templates/Emitters. */
	static bool ResolveEmitterTemplate(
		const FString& Template,
		UNiagaraEmitter*& OutEmitter,
		FString& OutResolvedPath,
		FCortexCommandResult& OutError);

	/** Resolves the optional system template; an empty string resolves to "no template" (true, null). */
	static bool ResolveSystemTemplate(
		const FString& Template,
		UNiagaraSystem*& OutSystem,
		FString& OutResolvedPath,
		FCortexCommandResult& OutError);

	/** Resolves a module script path, or a unique short name under /Niagara/Modules. */
	static bool ResolveModuleScript(
		const FString& Source,
		UNiagaraScript*& OutScript,
		FString& OutResolvedPath,
		FCortexCommandResult& OutError);

	/** Reads dry_run/save/compile and validates expected_fingerprint (required, CRC mandatory). */
	static bool PrepareMutation(
		UNiagaraSystem* System,
		const TSharedPtr<FJsonObject>& Params,
		FCortexNiagaraMutationOptions& OutOptions,
		FCortexCommandResult& OutError);

	/** Shared fingerprint plus the Niagara content CRC in compiled_signature_crc. */
	static TSharedPtr<FJsonObject> MakeFingerprint(UNiagaraSystem* System);

	/** CRC over handles, graph change IDs, rapid-iteration stores and exposed user parameter values. */
	static uint32 ComputeContentCrc(UNiagaraSystem* System);

	/** Saves the asset package; returns the saved package names. */
	static bool SaveAsset(UObject* Asset, TArray<FString>& OutSavedPackages, FCortexCommandResult& OutError);

	/** Refuses EDITOR_BUSY while a compile is outstanding so a save never blocks on compilation. */
	static bool CheckSaveReady(UNiagaraSystem* System, FCortexCommandResult& OutError);

	/** Converts the first FNiagaraExternalEditContext error into a command error. */
	static FCortexCommandResult ContextError(const FString& Operation, const TArray<FText>& Errors);

	/** Reads one optional boolean with a default; INVALID_FIELD on a wrong shape. */
	static bool ReadBool(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		bool bDefault,
		bool& OutValue,
		FCortexCommandResult& OutError);

	/** Reads one optional non-negative number with a default, clamped to [Min, Max]. */
	static bool ReadLimit(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		int32 Default,
		int32 Min,
		int32 Max,
		int32& OutValue,
		FCortexCommandResult& OutError);

	/** Builds the shared mutation response envelope. */
	static TSharedPtr<FJsonObject> MakeMutationResponse(
		UNiagaraSystem* System,
		const FString& AssetPath,
		const FString& Operation,
		const FCortexNiagaraMutationOptions& Options,
		bool bChanged,
		bool bDirtyBefore,
		const TArray<FString>& SavedPackages);
};
