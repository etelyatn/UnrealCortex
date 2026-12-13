#pragma once

#include "CoreMinimal.h"

/** Niagara-domain error codes that have no semantically exact CortexCore equivalent. */
namespace CortexNiagaraErrorCodes
{
	static const FString EmitterNotFound = TEXT("EMITTER_NOT_FOUND");
	static const FString EmitterAmbiguous = TEXT("EMITTER_AMBIGUOUS");
	static const FString ModuleNotFound = TEXT("MODULE_NOT_FOUND");
	static const FString InputNotFound = TEXT("INPUT_NOT_FOUND");
	static const FString InputNotLocal = TEXT("INPUT_NOT_LOCAL");
	static const FString UnsupportedValueType = TEXT("UNSUPPORTED_VALUE_TYPE");
	static const FString TemplateNotFound = TEXT("TEMPLATE_NOT_FOUND");
}
