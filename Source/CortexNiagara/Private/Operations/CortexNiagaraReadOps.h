#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

/** Read-only niagara.* commands. */
struct FCortexNiagaraReadOps
{
	static FCortexCommandResult ListSystems(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetSystem(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetEmitter(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetCompileState(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult ListComponentVars(const TSharedPtr<FJsonObject>& Params);
};
