#include "Operations/CortexQACallWatchOps.h"

#include "Calls/CortexQACallWatcher.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	constexpr int32 CallWatchDefaultMaxEvents = 1000;
	constexpr int32 CallWatchMaximumMaxEvents = 10000;
	constexpr double CallWatchMaximumDuration = 600.0;

	FCortexCommandResult CallWatchInvalidField(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
	}

	/** A present, non-null field; JSON null reads as absent so clients may pass explicit nulls. */
	TSharedPtr<FJsonValue> CallWatchPresentField(const TSharedPtr<FJsonObject>& Params, const TCHAR* Name)
	{
		const TSharedPtr<FJsonValue> Value = Params.IsValid() ? Params->TryGetField(Name) : nullptr;
		return (Value.IsValid() && !Value->IsNull()) ? Value : nullptr;
	}

	UClass* ResolveClass(const FString& Path)
	{
		if (UClass* Found = FindObject<UClass>(nullptr, *Path))
		{
			return Found;
		}
		// Native classes are always loaded; loading a missing one only logs a warning.
		if (Path.StartsWith(TEXT("/Script/")))
		{
			return nullptr;
		}
		const FString PackageName = FPackageName::ObjectPathToPackageName(Path);
		if (!FindPackage(nullptr, *PackageName) && !FPackageName::DoesPackageExist(PackageName))
		{
			return nullptr;
		}
		return LoadObject<UClass>(nullptr, *Path);
	}

	TSharedPtr<FJsonObject> CallToJson(const FCortexQARecordedCall& Call)
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetNumberField(TEXT("order"), Call.Order);
		Json->SetStringField(TEXT("function"), Call.Function.ToString());
		Json->SetStringField(TEXT("target"), Call.Target);
		Json->SetStringField(TEXT("target_class"), Call.TargetClass);
		Json->SetNumberField(TEXT("time_seconds"), Call.TimeSeconds);
		Json->SetNumberField(TEXT("frame"), static_cast<double>(Call.Frame));
		if (Call.bHasWorld)
		{
			Json->SetNumberField(TEXT("world_time_seconds"), Call.WorldTimeSeconds);
		}
		else
		{
			Json->SetField(TEXT("world_time_seconds"), MakeShared<FJsonValueNull>());
		}
		if (!Call.CallerObject.IsEmpty() || !Call.CallerFunction.IsEmpty())
		{
			TSharedPtr<FJsonObject> Caller = MakeShared<FJsonObject>();
			Caller->SetStringField(TEXT("object"), Call.CallerObject);
			Caller->SetStringField(TEXT("function"), Call.CallerFunction);
			Json->SetObjectField(TEXT("caller"), Caller);
		}
		else
		{
			Json->SetField(TEXT("caller"), MakeShared<FJsonValueNull>());
		}
		Json->SetObjectField(TEXT("args"), Call.Args.IsValid() ? Call.Args : MakeShared<FJsonObject>());
		return Json;
	}
}

FCortexCommandResult FCortexQACallWatchOps::StartCallWatch(const TSharedPtr<FJsonObject>& Params)
{
	FCortexQACallWatchRequest Request;

	const TSharedPtr<FJsonValue> ClassValue = CallWatchPresentField(Params, TEXT("class"));
	const TSharedPtr<FJsonValue> ObjectValue = CallWatchPresentField(Params, TEXT("object"));
	if ((ClassValue.IsValid() ? 1 : 0) + (ObjectValue.IsValid() ? 1 : 0) != 1)
	{
		return CallWatchInvalidField(TEXT("Provide exactly one of class (class path) or object (object path)"));
	}

	const TSharedPtr<FJsonValue> FunctionsValue = CallWatchPresentField(Params, TEXT("functions"));
	const TArray<TSharedPtr<FJsonValue>>* FunctionsArray = nullptr;
	if (!FunctionsValue.IsValid() || !FunctionsValue->TryGetArray(FunctionsArray) || FunctionsArray == nullptr || FunctionsArray->Num() == 0)
	{
		return CallWatchInvalidField(TEXT("functions must be a non-empty array of function names"));
	}
	for (const TSharedPtr<FJsonValue>& Entry : *FunctionsArray)
	{
		FString Name;
		if (!Entry.IsValid() || !Entry->TryGetString(Name) || Name.IsEmpty())
		{
			return CallWatchInvalidField(TEXT("functions must be a non-empty array of function names"));
		}
		Request.FunctionNames.AddUnique(FName(*Name));
	}

	Request.MaxEvents = CallWatchDefaultMaxEvents;
	if (const TSharedPtr<FJsonValue> Value = CallWatchPresentField(Params, TEXT("duration")))
	{
		if (Value->Type != EJson::Number || !Value->TryGetNumber(Request.DurationSeconds)
			|| !FMath::IsFinite(Request.DurationSeconds) || Request.DurationSeconds <= 0.0 || Request.DurationSeconds > CallWatchMaximumDuration)
		{
			return CallWatchInvalidField(FString::Printf(TEXT("duration must be a finite number > 0 and <= %.0f seconds"), CallWatchMaximumDuration));
		}
	}
	if (const TSharedPtr<FJsonValue> Value = CallWatchPresentField(Params, TEXT("max_events")))
	{
		double Number = 0.0;
		if (Value->Type != EJson::Number || !Value->TryGetNumber(Number) || FMath::FloorToDouble(Number) != Number
			|| Number < 1.0 || Number > static_cast<double>(CallWatchMaximumMaxEvents))
		{
			return CallWatchInvalidField(FString::Printf(TEXT("max_events must be an integer from 1 to %d"), CallWatchMaximumMaxEvents));
		}
		Request.MaxEvents = static_cast<int32>(Number);
	}

	if (ClassValue.IsValid())
	{
		FString Path;
		if (!ClassValue->TryGetString(Path) || Path.IsEmpty())
		{
			return CallWatchInvalidField(TEXT("class must be a class path string"));
		}
		UClass* Class = ResolveClass(Path);
		if (Class == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::ObjectNotFound, FString::Printf(TEXT("Class not found: %s"), *Path));
		}
		Request.Class = Class;
	}
	else
	{
		FString Path;
		if (!ObjectValue->TryGetString(Path) || Path.IsEmpty())
		{
			return CallWatchInvalidField(TEXT("object must be an object path string"));
		}
		UObject* Object = StaticFindObject(UObject::StaticClass(), nullptr, *Path);
		if (Object == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::ObjectNotFound, FString::Printf(TEXT("Object not found: %s"), *Path));
		}
		Request.Object = Object;
	}

	TArray<FCortexQAWatchedFunction> Watched;
	FString ErrorCode;
	FString Error;
	if (!FCortexQACallWatcher::Get().Start(Request, Watched, ErrorCode, Error))
	{
		return FCortexCommandRouter::Error(ErrorCode, Error);
	}

	TArray<TSharedPtr<FJsonValue>> WatchedJson;
	for (const FCortexQAWatchedFunction& Function : Watched)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("function"), Function.Path);
		Entry->SetBoolField(TEXT("native"), Function.bNative);
		WatchedJson.Add(MakeShared<FJsonValueObject>(Entry));
	}
	TArray<TSharedPtr<FJsonValue>> Limitations;
	Limitations.Add(MakeShared<FJsonValueString>(TEXT("Recorded: calls that reach UFunction::Invoke, i.e. ProcessEvent (native code calling a UFUNCTION or a Blueprint event) and script-VM calls to native functions.")));
	Limitations.Add(MakeShared<FJsonValueString>(TEXT("Not recorded: a Blueprint function called from Blueprint script (it bypasses the UFunction entry point), a direct C++-to-C++ call, and calls made off the game thread.")));
	Limitations.Add(MakeShared<FJsonValueString>(TEXT("Not covered: subclasses compiled or loaded after the watch started.")));

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("watching_calls"), true);
	Data->SetArrayField(TEXT("watching"), WatchedJson);
	Data->SetNumberField(TEXT("duration"), Request.DurationSeconds);
	Data->SetNumberField(TEXT("max_events"), Request.MaxEvents);
	Data->SetArrayField(TEXT("limitations"), Limitations);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexQACallWatchOps::StopCallWatch(const TSharedPtr<FJsonObject>& Params)
{
	(void)Params;
	FCortexQACallRecording Recording;
	if (!FCortexQACallWatcher::Get().Stop(Recording))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("No call watch is active; call qa.start_call_watch first"));
	}

	TArray<TSharedPtr<FJsonValue>> Calls;
	Calls.Reserve(Recording.Calls.Num());
	for (const FCortexQARecordedCall& Call : Recording.Calls)
	{
		Calls.Add(MakeShared<FJsonValueObject>(CallToJson(Call)));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetNumberField(TEXT("count"), Calls.Num());
	Data->SetArrayField(TEXT("calls"), Calls);
	Data->SetNumberField(TEXT("dropped_count"), Recording.DroppedCount);
	Data->SetBoolField(TEXT("window_ended"), Recording.bWindowEnded);
	Data->SetNumberField(TEXT("elapsed_seconds"), Recording.ElapsedSeconds);
	Data->SetNumberField(TEXT("start_frame"), static_cast<double>(Recording.StartFrame));
	return FCortexCommandRouter::Success(Data);
}
