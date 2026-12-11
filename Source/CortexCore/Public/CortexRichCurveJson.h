#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

/**
 * Engine-independent rich-curve wire model shared by the Data (curve assets) and Blueprint (Timeline)
 * domains. Numeric mode values are the engine's ERichCurveInterpMode / ERichCurveTangentMode /
 * ERichCurveTangentWeightMode / ERichCurveExtrapolation values; the owning module converts to and
 * from FRichCurve so CortexCore adds no public Engine dependency.
 */
struct FCortexRichCurveKey
{
    double Time = 0.0;
    double Value = 0.0;
    double ArriveTangent = 0.0;
    double LeaveTangent = 0.0;
    double ArriveTangentWeight = 0.0;
    double LeaveTangentWeight = 0.0;
    int32 InterpMode = 0;
    int32 TangentMode = 0;
    int32 TangentWeightMode = 0;
};

struct FCortexRichCurveData
{
    /** Absent means "leave the curve's current default"; FRichCurve's MAX_flt sentinel is not a value. */
    bool bHasDefaultValue = false;
    double DefaultValue = 0.0;
    bool bHasPreInfinityExtrap = false;
    int32 PreInfinityExtrap = 0;
    bool bHasPostInfinityExtrap = false;
    int32 PostInfinityExtrap = 0;
    TArray<FCortexRichCurveKey> Keys;
};

/**
 * One JSON contract for FRichCurve key data:
 *
 *   { "name": "Float",
 *     "default_value": 0.0, "pre_infinity_extrap": "RCCE_Constant",
 *     "post_infinity_extrap": "RCCE_Constant",
 *     "key_count": 2, "returned_keys": 2, "keys_truncated": false,
 *     "keys": [ { "time": 0.0, "value": 1.0, "interp_mode": "RCIM_Cubic",
 *                 "tangent_mode": "RCTM_User", "tangent_weight_mode": "RCTWM_WeightedNone",
 *                 "arrive_tangent": 0.0, "leave_tangent": 1.0,
 *                 "arrive_tangent_weight": 0.0, "leave_tangent_weight": 0.0 } ] }
 *
 * `default_value` is omitted when the curve has the engine's "no default" sentinel. `RCTM_Auto`
 * tangents are engine-owned and re-derived on write; `RCTM_User`/`RCTM_Break` tangents are copied,
 * except that the engine zeroes a tangent shared with an `RCIM_Constant` neighbour. Enum fields
 * accept the UENUM name or that enum's own display name, case-insensitively. Omitted key modes
 * default to the caller's DefaultInterpMode, RCTM_Auto, and RCTWM_WeightedNone.
 */
namespace CortexRichCurveJson
{
    /** UENUM name for a mode value, e.g. "RCIM_Cubic"; empty for an unknown value. */
    CORTEXCORE_API FString InterpModeName(int32 Mode);
    CORTEXCORE_API FString TangentModeName(int32 Mode);
    CORTEXCORE_API FString TangentWeightModeName(int32 Mode);
    CORTEXCORE_API FString ExtrapolationName(int32 Mode);

    CORTEXCORE_API bool ParseInterpMode(const FString& Text, int32& OutMode, FString& OutError);
    CORTEXCORE_API bool ParseTangentMode(const FString& Text, int32& OutMode, FString& OutError);
    CORTEXCORE_API bool ParseTangentWeightMode(const FString& Text, int32& OutMode, FString& OutError);
    CORTEXCORE_API bool ParseExtrapolation(const FString& Text, int32& OutMode, FString& OutError);

    /**
     * Serialize one curve. MaxKeys > 0 emits only the first MaxKeys keys and reports the full
     * key_count with returned_keys and keys_truncated; 0 emits every key.
     */
    CORTEXCORE_API TSharedPtr<FJsonObject> SerializeCurve(
        const FCortexRichCurveData& Curve, const FString& ChannelName, int32 MaxKeys = 0);

    /** Serialize a key array (all fields); MaxKeys follows SerializeCurve's truncation rule. */
    CORTEXCORE_API TArray<TSharedPtr<FJsonValue>> SerializeKeys(
        const TArray<FCortexRichCurveKey>& Keys, int32 MaxKeys = 0);

    /**
     * Parse a curve object's optional default/extrapolation fields and required keys array.
     * Unknown object fields are ignored; malformed values are refused with a field-level message.
     */
    CORTEXCORE_API bool ParseCurve(
        const TSharedPtr<FJsonObject>& Object, FCortexRichCurveData& OutCurve, FString& OutError);

    /**
     * Parse a keys array into full key data. Every key object requires finite time and value;
     * optional tangents/weights must be finite. Times must be unique and, when bRequireSorted,
     * strictly increasing. Errors name the key index and field.
     */
    CORTEXCORE_API bool ParseKeys(
        const TArray<TSharedPtr<FJsonValue>>& Values,
        TArray<FCortexRichCurveKey>& OutKeys,
        int32 DefaultInterpMode,
        bool bRequireSorted,
        FString& OutError);

    /** Exact field comparison used to answer whether a write would change the curve. */
    CORTEXCORE_API bool CurvesEqual(const FCortexRichCurveData& A, const FCortexRichCurveData& B);
}
