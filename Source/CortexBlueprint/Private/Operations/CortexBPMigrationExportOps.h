#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

/**
 * One-call migration analysis export. Enumerates Blueprints like blueprint.compile_all (folder or explicit list, types
 * filter from registry tags, level script Blueprints excluded) and analyses each one in-process with the builders behind
 * analyze_for_migration and graph_metrics. With out_path it writes a JSONL file (one row per Blueprint) plus an index
 * document; without it the same rows and index come back inline, bounded at 40000 characters. Read-only for assets:
 * nothing is saved, only the two report files are written in file mode.
 */
class FCortexBPMigrationExportOps
{
public:
	/**
	 * Params: path_prefix (string) or paths (array of asset paths) - exactly one; types (array, shared Blueprint type
	 * vocabulary, optional); sections (array of analyze_for_migration sections plus graph_metrics, optional, default all);
	 * out_path (string, optional; file mode writes the JSONL and index, inline mode returns assets and index).
	 */
	static FCortexCommandResult ExportMigrationAnalysis(const TSharedPtr<FJsonObject>& Params);
};
