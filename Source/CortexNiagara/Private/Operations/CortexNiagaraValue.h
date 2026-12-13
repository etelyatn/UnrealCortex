#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonValue.h"
#include "NiagaraExternalSystemEditorUtilities.h"
#include "NiagaraTypes.h"
#include "NiagaraVariant.h"

/**
 * Converts the JSON value forms accepted by the Niagara authoring commands (number, boolean, enum
 * entry name, two to four number array) to the engine's instanced value structs, and renders the
 * engine's local struct values back to JSON for readback.
 */
struct FCortexNiagaraValue
{
	/** Human-readable type name used in responses and errors. */
	static FString TypeName(const FNiagaraTypeDefinition& Type);

	/** Builds the value a module input write expects. Enums use FNiagaraExt_StackInputData_Enum. */
	static bool TryBuildStackInputValue(
		const FNiagaraTypeDefinition& Type,
		const TSharedPtr<FJsonValue>& Json,
		FNiagaraExt_StackInputValue& OutValue,
		FString& OutError);

	/** Builds the value a user parameter default expects. Enums use FNiagaraExt_VariableValue_Enum. */
	static bool TryBuildVariableValue(
		const FNiagaraTypeDefinition& Type,
		const TSharedPtr<FJsonValue>& Json,
		FNiagaraExt_VariableValue& OutValue,
		FString& OutError);

	/** Renders one local struct value (the concrete payload of an instanced value) as JSON. */
	static TSharedPtr<FJsonValue> LocalStructToJson(const UScriptStruct* Struct, const uint8* Data);

	/** Renders an instanced local value; returns nullptr when the variant holds no POD payload. */
	static TSharedPtr<FJsonValue> InstancedValueToJson(const FInstancedStruct& Value);

	/** Renders a parameter-store variant for a declared type (bytes, enum, object or data interface). */
	static TSharedPtr<FJsonValue> VariantToJson(const FNiagaraTypeDefinition& Type, const FNiagaraVariant& Variant);

	/** True when the struct is one of the scalar/vector types the JSON builder supports. */
	static bool IsSupportedStruct(const UScriptStruct* Struct);

	/** nil-severity compile-status name ("up_to_date", "error", ...). */
	static FString CompileStatusName(uint8 Status);

	/** Compile event severity name ("error", "warning", "log", "display"). */
	static FString EventSeverityName(uint8 Severity);

	/** Stack issue severity name ("error", "warning", "info", "none"). */
	static FString IssueSeverityName(uint8 Severity);
};
