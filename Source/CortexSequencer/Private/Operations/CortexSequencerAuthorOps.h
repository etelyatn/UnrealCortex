#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

struct FCortexSequencerAuthorOps
{
	static FCortexCommandResult Create(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult AddBinding(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult AddTrack(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult AddSection(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetKeys(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult AddEventKey(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetRange(const TSharedPtr<FJsonObject>& Params);
};
