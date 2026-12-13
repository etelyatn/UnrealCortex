#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

/** Mutating and compile-drive niagara.* commands. */
struct FCortexNiagaraAuthorOps
{
	static FCortexCommandResult CreateSystem(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult AddEmitter(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult AddModule(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetModuleInput(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetUserParameter(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Compile(
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback);
	static FCortexCommandResult SetComponentVar(const TSharedPtr<FJsonObject>& Params);
};
