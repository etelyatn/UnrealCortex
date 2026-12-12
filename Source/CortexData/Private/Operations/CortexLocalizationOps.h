
#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

class UStringTable;
class FCortexDataMutationHelpers;

class FCortexDataLocalizationOps
{
public:
	static FCortexCommandResult ListStringTables(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult CreateStringTable(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetTranslations(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetTranslation(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult UpdateStringTable(const TSharedPtr<FJsonObject>& Params);

private:
	friend class FCortexDataMutationHelpers;

	/** Load a StringTable by asset path, returns nullptr and sets OutError if not found */
	static UStringTable* LoadStringTable(const FString& TablePath, FCortexCommandResult& OutError);
};
