#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

class FJsonObject;

/** Round-trippable graph text front end over the graph patch coordinator. */
class FCortexGraphTextOps
{
public:
	static FCortexCommandResult ExportText(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult DiffText(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult ApplyText(const TSharedPtr<FJsonObject>& Params);
};
