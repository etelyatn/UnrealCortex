#pragma once

#include "CoreMinimal.h"

class AActor;
class UWorld;

struct FCortexQAConditionEvalResult
{
    bool bValid = false;
    bool bPassed = false;
    TSharedPtr<FJsonValue> ActualValue;
    FString ErrorCode;
    FString ErrorMessage;
    TSharedPtr<FJsonObject> ErrorDetails;
    /** log_contains only: where the next poll continues reading. */
    TOptional<int64> NextLogCursor;
    /** log_contains only: captured lines after the cursor were evicted before they could be read. */
    bool bLogLinesLost = false;
};

class FCortexQAConditionUtils
{
public:
    static FCortexQAConditionEvalResult Evaluate(UWorld* PIEWorld, const TSharedPtr<FJsonObject>& Params);

    /** Conditions on the log, widgets or any object. They stay true to read while the game is paused. */
    static bool IsGameIndependent(const FString& Type);

    /** The newest captured log cursor, or unset when the log cannot be read. */
    static TOptional<int64> LatestLogCursor();

private:
    static bool CompareJsonValues(const TSharedPtr<FJsonValue>& A, const TSharedPtr<FJsonValue>& B);
    static TSharedPtr<FJsonValue> MakeJsonFromBool(bool Value);
    static TSharedPtr<FJsonValue> MakeJsonFromNumber(double Value);
    static TSharedPtr<FJsonValue> MakeJsonFromString(const FString& Value);
};
