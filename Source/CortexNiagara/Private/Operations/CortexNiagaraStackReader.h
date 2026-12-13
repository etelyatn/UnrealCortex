#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "NiagaraExternalSystemEditorUtilities.h"

class UNiagaraSystem;
struct FNiagaraEmitterHandle;
struct FNiagaraTypeDefinition;
struct FInstancedStruct;

/** Bounds and filters for a bounded read. */
struct FCortexNiagaraReadLimits
{
	int32 ModuleLimit = 100;
	int32 InputLimit = 64;
	int32 EventLimit = 100;
	bool bWarnings = true;
	bool bErrors = true;
	bool bLog = false;
};

/**
 * View-model-free reads of a Niagara system: no FNiagaraExternalEditContext is constructed with a
 * system, so nothing requests a compile or reinitializes live components. Only the VM-free external
 * calls (GetUserVariables / GetSystemCompileState) are used, with a default context.
 */
struct FCortexNiagaraStackReader
{
	/** User parameters with namespaced names, types and default values. */
	static bool UserVariablesToJson(
		UNiagaraSystem* System,
		int32 Limit,
		TArray<TSharedPtr<FJsonValue>>& OutVariables,
		bool& bOutTruncated,
		FCortexCommandResult& OutError);

	/** Per-script last-compile status and attributed events. */
	static TSharedPtr<FJsonObject> CompileStateToJson(
		UNiagaraSystem* System,
		const FNiagaraExt_SystemCompileState& State,
		const FCortexNiagaraReadLimits& Limits,
		bool& bOutTruncated);

	/** Aggregate last-compile status without events. */
	static TSharedPtr<FJsonObject> CompileSummaryToJson(const FNiagaraExt_SystemCompileState& State);

	/** The emitter's four standard stacks with modules and input values. */
	static TArray<TSharedPtr<FJsonValue>> EmitterStacksToJson(
		UNiagaraSystem* System,
		const FNiagaraEmitterHandle& Handle,
		const FNiagaraExt_SystemCompileState* State,
		const FCortexNiagaraReadLimits& Limits,
		bool& bOutTruncated);

	/** Finds an emitter handle by name or id GUID; nullptr with the domain error on miss. */
	static FNiagaraEmitterHandle* FindEmitterHandle(
		UNiagaraSystem* System,
		const FString& Selector,
		FCortexCommandResult& OutError);

	/** Emitter identity, version, mode, sim target and renderer classes. */
	static TSharedPtr<FJsonObject> EmitterIdentityJson(UNiagaraSystem* System, const FNiagaraEmitterHandle& Handle);

	/** Renders an instanced variable value (user parameter default) as JSON. */
	static TSharedPtr<FJsonValue> VariableValueToJson(
		const FNiagaraTypeDefinition& Type,
		const FInstancedStruct& Value);

	/** Renders one resolved stack input value with its name, type and mode. */
	static TSharedPtr<FJsonObject> StackInputValueToJson(
		const FName& InputName,
		const FNiagaraTypeDefinition& InputType,
		const FNiagaraExt_StackInputValue& Value);

	/** "cpu" or "gpu". */
	static FString SimTargetName(ENiagaraSimTarget SimTarget);

	/** Maps a stack script name to the command usage token. */
	static const TCHAR* StackScriptName(const FName& ScriptName);

	/** Finds a module across the emitter's four stacks and returns its script stack. */
	static bool FindModuleNode(
		UNiagaraSystem* System,
		const FNiagaraEmitterHandle& Handle,
		const FString& ModuleName,
		FName& OutScriptName,
		FString& OutScriptPath,
		FCortexCommandResult& OutError);

	/** Resolves one module input's declared type through the read model. */
	static bool FindInputType(
		UNiagaraSystem* System,
		const FNiagaraEmitterHandle& Handle,
		const FName& ScriptName,
		const FName& ModuleName,
		const FString& InputName,
		FNiagaraTypeDefinition& OutType,
		FCortexCommandResult& OutError);

	/** Resolves one module input's declared type, current mode and static-switch flag. */
	static bool ReadInputState(
		UNiagaraSystem* System,
		const FNiagaraEmitterHandle& Handle,
		const FName& ScriptName,
		const FName& ModuleName,
		const FString& InputName,
		FNiagaraTypeDefinition& OutType,
		FString& OutMode,
		bool& bOutStaticSwitch,
		FCortexCommandResult& OutError);

	/** Maps a compile event node/pin to the calling module chain and pin, when resolvable. */
	static void ResolveEventAttribution(
		UNiagaraSystem* System,
		const FGuid& NodeGuid,
		const FGuid& PinGuid,
		FString& OutModule,
		FString& OutStackPath,
		FString& OutPinName,
		FString& OutInput);
};
