#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

/** core.import_files and core.reimport: asset files from disk into the project. */
class FCortexAssetImportOps
{
public:
	static FCortexCommandResult ImportFiles(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Reimport(const TSharedPtr<FJsonObject>& Params);

	/** Whether a logged warning or error belongs in a reply; the call stack dump of an engine ensure does not. */
	static bool IsReplyMessage(FName Category, const FString& Text);

	/** Adds an importer result message, dropping the logged lines that repeat it. */
	static void AddImporterMessage(TArray<FString>& Lines, const FString& Message);
};
