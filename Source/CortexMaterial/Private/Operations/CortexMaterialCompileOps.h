#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

/**
 * Synchronous shader compile for a material or material instance: builds the shader map the
 * renderer would request for the editor's active platform and scalability quality, blocks on the
 * shader compiler, and reports the compile status and diagnostics.
 */
class FCortexMaterialCompileOps
{
public:
	static FCortexCommandResult Compile(const TSharedPtr<FJsonObject>& Params);
};
