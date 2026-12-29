#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

/** The short form of the errors and warnings logged after a point, for replies that must stay small. */
struct CORTEXCORE_API FCortexLogSummary
{
	/**
	 * Pages ReadPage (editor.get_recent_logs) from SinceCursor; -1 reads from the start of the buffer.
	 * Data: {errors, warnings, entries: newest distinct lines oldest first, cursor, lost?}. Returns the
	 * refusal of the first page that cannot be read.
	 */
	static FCortexCommandResult Read(
		TFunctionRef<FCortexCommandResult(const TSharedRef<FJsonObject>&)> ReadPage,
		int64 SinceCursor);
};
