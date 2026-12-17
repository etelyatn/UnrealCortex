#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

/**
 * data user-defined struct (UDS) and enum (UDE) creation, inspection and editing commands (issue 444).
 */
class FCortexDataUserTypeOps
{
public:
	static FCortexCommandResult ListUserTypes(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult CreateUserStruct(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetUserStruct(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult UpdateUserStruct(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult CreateUserEnum(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetUserEnum(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult UpdateUserEnum(const TSharedPtr<FJsonObject>& Params);
#if WITH_DEV_AUTOMATION_TESTS
	static void SetFailUpdateStructAfterMutationForTest(bool bEnable);
#endif
};
