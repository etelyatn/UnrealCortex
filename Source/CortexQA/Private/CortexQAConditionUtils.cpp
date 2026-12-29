#include "CortexQAConditionUtils.h"
#include "CortexEditorUtils.h"

#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "CortexPropertyUtils.h"
#include "CortexSerializer.h"
#include "CortexTypes.h"
#include "CortexQAUtils.h"
#include "Dom/JsonValue.h"
#include "GameFramework/Actor.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "Modules/ModuleManager.h"
#include "UObject/UObjectGlobals.h"

namespace
{
    TSharedPtr<FJsonValue> GetExpectedValue(const TSharedPtr<FJsonObject>& Params)
    {
        if (!Params.IsValid())
        {
            return nullptr;
        }
        return Params->TryGetField(TEXT("value"));
    }

    FCortexCommandResult Dispatch(const TCHAR* Command, const TSharedRef<FJsonObject>& Params)
    {
        return FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
            .GetCommandRouter()
            .Execute(Command, Params);
    }

    FCortexQAConditionEvalResult Invalid(const TCHAR* Message)
    {
        FCortexQAConditionEvalResult Result;
        Result.ErrorCode = CortexErrorCodes::InvalidCondition;
        Result.ErrorMessage = Message;
        return Result;
    }

    /** Another domain's refusal, such as an unknown widget class or a missing log reader. */
    FCortexQAConditionEvalResult Refused(const FCortexCommandResult& Command)
    {
        FCortexQAConditionEvalResult Result;
        Result.ErrorCode = Command.ErrorCode;
        Result.ErrorMessage = Command.ErrorMessage;
        return Result;
    }

    FCortexQAConditionEvalResult EvaluateLog(const TSharedPtr<FJsonObject>& Params)
    {
        FString Text;
        if (!Params->TryGetStringField(TEXT("text"), Text) || Text.IsEmpty())
        {
            return Invalid(TEXT("Missing required param: text"));
        }
        double SinceCursor = -1.0;
        if (!Params->TryGetNumberField(TEXT("since_cursor"), SinceCursor))
        {
            return Invalid(TEXT("Missing required param: since_cursor"));
        }

        const TSharedRef<FJsonObject> Query = MakeShared<FJsonObject>();
        Query->SetStringField(TEXT("contains"), Text);
        Query->SetNumberField(TEXT("since_cursor"), SinceCursor);
        Query->SetNumberField(TEXT("since_seconds"), -1);
        Query->SetNumberField(TEXT("limit"), 100);
        const FCortexCommandResult Logs = Dispatch(TEXT("editor.get_recent_logs"), Query);
        if (!Logs.bSuccess || !Logs.Data.IsValid())
        {
            return Refused(Logs);
        }

        FCortexQAConditionEvalResult Result;
        Result.bValid = true;
        Result.bLogLinesLost = Logs.Data->GetBoolField(TEXT("lost_before_cursor"));
        Result.NextLogCursor = static_cast<int64>(Logs.Data->GetNumberField(TEXT("next_cursor")));
        for (const TSharedPtr<FJsonValue>& Entry : Logs.Data->GetArrayField(TEXT("entries")))
        {
            const FString Message = Entry->AsObject()->GetStringField(TEXT("message"));
            // Cortex's own request and reply lines repeat the params, so they name the text themselves.
            if (!Message.StartsWith(TEXT("[Cortex] ")))
            {
                Result.bPassed = true;
                Result.ActualValue = MakeShared<FJsonValueString>(Message);
                break;
            }
        }
        return Result;
    }

    FCortexQAConditionEvalResult EvaluateWidget(const TSharedPtr<FJsonObject>& Params, bool bVisibleOnly)
    {
        const TSharedRef<FJsonObject> Query = MakeShared<FJsonObject>();
        bool bHasFilter = false;
        for (const TCHAR* Filter : { TEXT("name"), TEXT("class"), TEXT("text") })
        {
            FString Value;
            if (Params->TryGetStringField(Filter, Value) && !Value.IsEmpty())
            {
                Query->SetStringField(Filter, Value);
                bHasFilter = true;
            }
        }
        if (!bHasFilter)
        {
            return Invalid(TEXT("A widget condition needs at least one of: name, class, text"));
        }
        if (const TSharedPtr<FJsonValue> Player = Params->TryGetField(TEXT("player")))
        {
            Query->SetField(TEXT("player"), Player);
        }
        Query->SetBoolField(TEXT("visible_only"), bVisibleOnly);
        Query->SetNumberField(TEXT("limit"), 1);
        const FCortexCommandResult Found = Dispatch(TEXT("umg.find_live"), Query);
        if (!Found.bSuccess || !Found.Data.IsValid())
        {
            return Refused(Found);
        }

        const double Total = Found.Data->GetNumberField(TEXT("total"));
        FCortexQAConditionEvalResult Result;
        Result.bValid = true;
        Result.bPassed = Total > 0.0;
        Result.ActualValue = MakeShared<FJsonValueNumber>(Total);
        return Result;
    }
}

bool FCortexQAConditionUtils::IsGameIndependent(const FString& Type)
{
    return Type == TEXT("log_contains") || Type == TEXT("widget_exists")
        || Type == TEXT("widget_visible") || Type == TEXT("object_property");
}

TOptional<int64> FCortexQAConditionUtils::LatestLogCursor()
{
    const TSharedRef<FJsonObject> Query = MakeShared<FJsonObject>();
    Query->SetBoolField(TEXT("count_only"), true);
    Query->SetNumberField(TEXT("since_seconds"), -1);
    const FCortexCommandResult Logs = Dispatch(TEXT("editor.get_recent_logs"), Query);

    double Cursor = 0.0;
    if (!Logs.bSuccess || !Logs.Data.IsValid() || !Logs.Data->TryGetNumberField(TEXT("latest_cursor"), Cursor))
    {
        return NullOpt;
    }
    return static_cast<int64>(Cursor);
}

FCortexQAConditionEvalResult FCortexQAConditionUtils::Evaluate(UWorld* PIEWorld, const TSharedPtr<FJsonObject>& Params)
{
    FCortexQAConditionEvalResult Result;

    if (PIEWorld == nullptr)
    {
        Result.ErrorCode = CortexErrorCodes::PIENotActive;
        Result.ErrorMessage = TEXT("PIE is not running");
        return Result;
    }

    FString Type;
    if (!Params.IsValid() || !Params->TryGetStringField(TEXT("type"), Type) || Type.IsEmpty())
    {
        Result.ErrorCode = CortexErrorCodes::InvalidCondition;
        Result.ErrorMessage = TEXT("Missing required param: type");
        return Result;
    }

    if (Type == TEXT("delay"))
    {
        Result.bValid = true;
        Result.bPassed = true;
        Result.ActualValue = MakeJsonFromBool(true);
        return Result;
    }

    if (Type == TEXT("log_contains"))
    {
        return EvaluateLog(Params);
    }

    if (Type == TEXT("widget_exists") || Type == TEXT("widget_visible"))
    {
        return EvaluateWidget(Params, Type == TEXT("widget_visible"));
    }

    if (Type == TEXT("object_property"))
    {
        FString ObjectPath;
        if (!Params->TryGetStringField(TEXT("object_path"), ObjectPath) || ObjectPath.IsEmpty())
        {
            return Invalid(TEXT("Missing required param: object_path"));
        }
        FString PropertyPath;
        if (!Params->TryGetStringField(TEXT("property"), PropertyPath) || PropertyPath.IsEmpty())
        {
            return Invalid(TEXT("Missing required param: property"));
        }
        const TSharedPtr<FJsonValue> Expected = GetExpectedValue(Params);
        if (!Expected.IsValid())
        {
            return Invalid(TEXT("Missing required param: value"));
        }

        // Found, never loaded: a wait must not pull assets in, and a runtime object may not exist yet.
        UObject* Object = FindObject<UObject>(nullptr, *ObjectPath);
        if (!IsValid(Object))
        {
            Result.bValid = true;
            return Result;
        }

        FProperty* Property = nullptr;
        void* ValuePtr = nullptr;
        if (!FCortexPropertyUtils::ResolvePropertyPath(Object, PropertyPath, Property, ValuePtr))
        {
            Result.ErrorCode = CortexErrorCodes::PropertyNotFound;
            Result.ErrorMessage = FString::Printf(TEXT("Property path not found: %s"), *PropertyPath);
            return Result;
        }

        Result.bValid = true;
        Result.ActualValue = FCortexSerializer::PropertyToJson(Property, ValuePtr);
        Result.bPassed = CompareJsonValues(Result.ActualValue, Expected);
        return Result;
    }

    if (Type == TEXT("actor_visible") || Type == TEXT("actor_hidden") || Type == TEXT("actor_property"))
    {
        FString ActorId;
        if (!Params->TryGetStringField(TEXT("actor"), ActorId) || ActorId.IsEmpty())
        {
            Result.ErrorCode = CortexErrorCodes::InvalidCondition;
            Result.ErrorMessage = TEXT("Missing required param: actor");
            return Result;
        }

        FCortexCommandResult FindError;
        AActor* Actor = FCortexEditorUtils::FindActor(PIEWorld, ActorId, FindError);
        if (Actor == nullptr)
        {
            Result.ErrorCode = FindError.ErrorCode;
            Result.ErrorMessage = FindError.ErrorMessage;
            Result.ErrorDetails = FindError.ErrorDetails;
            return Result;
        }

        if (Type == TEXT("actor_visible"))
        {
            const bool bVisible = !Actor->IsHidden();
            Result.bValid = true;
            Result.bPassed = bVisible;
            Result.ActualValue = MakeJsonFromBool(bVisible);
            return Result;
        }

        if (Type == TEXT("actor_hidden"))
        {
            const bool bHidden = Actor->IsHidden();
            Result.bValid = true;
            Result.bPassed = bHidden;
            Result.ActualValue = MakeJsonFromBool(bHidden);
            return Result;
        }

        FString PropertyPath;
        if (!Params->TryGetStringField(TEXT("property"), PropertyPath) || PropertyPath.IsEmpty())
        {
            Result.ErrorCode = CortexErrorCodes::InvalidCondition;
            Result.ErrorMessage = TEXT("Missing required param: property");
            return Result;
        }

        FProperty* Property = nullptr;
        void* ValuePtr = nullptr;
        if (!FCortexPropertyUtils::ResolvePropertyPath(Actor, PropertyPath, Property, ValuePtr))
        {
            Result.ErrorCode = CortexErrorCodes::PropertyNotFound;
            Result.ErrorMessage = FString::Printf(TEXT("Property path not found: %s"), *PropertyPath);
            return Result;
        }

        const TSharedPtr<FJsonValue> Actual = FCortexSerializer::PropertyToJson(Property, ValuePtr);
        const TSharedPtr<FJsonValue> Expected = GetExpectedValue(Params);
        if (!Expected.IsValid())
        {
            Result.ErrorCode = CortexErrorCodes::InvalidCondition;
            Result.ErrorMessage = TEXT("Missing required param: value");
            return Result;
        }

        Result.bValid = true;
        Result.bPassed = CompareJsonValues(Actual, Expected);
        Result.ActualValue = Actual;
        return Result;
    }

    if (Type == TEXT("player_near"))
    {
        APawn* Pawn = FCortexQAUtils::GetPlayerPawn(PIEWorld);
        if (Pawn == nullptr)
        {
            Result.ErrorCode = CortexErrorCodes::ActorNotFound;
            Result.ErrorMessage = TEXT("No player pawn found");
            return Result;
        }

        FString ActorId;
        if (!Params->TryGetStringField(TEXT("actor"), ActorId) || ActorId.IsEmpty())
        {
            Result.ErrorCode = CortexErrorCodes::InvalidCondition;
            Result.ErrorMessage = TEXT("Missing required param: actor");
            return Result;
        }

        FCortexCommandResult FindError;
        AActor* Actor = FCortexEditorUtils::FindActor(PIEWorld, ActorId, FindError);
        if (Actor == nullptr)
        {
            Result.ErrorCode = FindError.ErrorCode;
            Result.ErrorMessage = FindError.ErrorMessage;
            Result.ErrorDetails = FindError.ErrorDetails;
            return Result;
        }

        double Threshold = 200.0;
        Params->TryGetNumberField(TEXT("distance"), Threshold);
        const double Distance = FVector::Dist(Pawn->GetActorLocation(), Actor->GetActorLocation());

        Result.bValid = true;
        Result.bPassed = Distance <= Threshold;
        Result.ActualValue = MakeJsonFromNumber(Distance);
        return Result;
    }

    if (Type == TEXT("player_stopped"))
    {
        APawn* Pawn = FCortexQAUtils::GetPlayerPawn(PIEWorld);
        if (Pawn == nullptr)
        {
            Result.ErrorCode = CortexErrorCodes::ActorNotFound;
            Result.ErrorMessage = TEXT("No player pawn found");
            return Result;
        }

        const double Speed = Pawn->GetVelocity().Size();
        Result.bValid = true;
        Result.bPassed = Speed <= 5.0;
        Result.ActualValue = MakeJsonFromNumber(Speed);
        return Result;
    }

    Result.ErrorCode = CortexErrorCodes::InvalidCondition;
    Result.ErrorMessage = FString::Printf(TEXT("Unsupported condition type: %s"), *Type);
    return Result;
}

bool FCortexQAConditionUtils::CompareJsonValues(const TSharedPtr<FJsonValue>& A, const TSharedPtr<FJsonValue>& B)
{
    if (!A.IsValid() || !B.IsValid())
    {
        return false;
    }

    if (A->Type != B->Type)
    {
        // Allow number comparisons across int/float encoded values.
        if (A->Type == EJson::Number && B->Type == EJson::Number)
        {
            return FMath::IsNearlyEqual(A->AsNumber(), B->AsNumber(), KINDA_SMALL_NUMBER);
        }
        return false;
    }

    switch (A->Type)
    {
    case EJson::Boolean:
        return A->AsBool() == B->AsBool();
    case EJson::Number:
        return FMath::IsNearlyEqual(A->AsNumber(), B->AsNumber(), KINDA_SMALL_NUMBER);
    case EJson::String:
        return A->AsString() == B->AsString();
    default:
        return FJsonValue::CompareEqual(*A, *B);
    }
}

TSharedPtr<FJsonValue> FCortexQAConditionUtils::MakeJsonFromBool(bool Value)
{
    return MakeShared<FJsonValueBoolean>(Value);
}

TSharedPtr<FJsonValue> FCortexQAConditionUtils::MakeJsonFromNumber(double Value)
{
    return MakeShared<FJsonValueNumber>(Value);
}

TSharedPtr<FJsonValue> FCortexQAConditionUtils::MakeJsonFromString(const FString& Value)
{
    return MakeShared<FJsonValueString>(Value);
}
