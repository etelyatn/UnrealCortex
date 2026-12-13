#include "Calls/CortexQACallWatcher.h"

#include "CortexSerializer.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "UObject/Interface.h"
#include "UObject/Stack.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

namespace
{
	bool IsRecordedParameter(const FProperty* Property)
	{
		return Property->HasAnyPropertyFlags(CPF_Parm) && !Property->HasAnyPropertyFlags(CPF_ReturnParm);
	}

	/** Why this function cannot be hooked, or an empty string when it can. */
	FString UnsupportedReason(const UFunction* Function)
	{
		if (Function->GetOuterUClass()->IsChildOf(UInterface::StaticClass()))
		{
			return TEXT("it belongs to an interface; watch the implementing class's function instead");
		}
		if (Function->HasAnyFunctionFlags(FUNC_Delegate))
		{
			return TEXT("it is a delegate signature");
		}
		if (Function->HasMetaData(TEXT("CustomThunk")))
		{
			return TEXT("it uses a custom thunk that reads its arguments straight from the bytecode");
		}
		for (TFieldIterator<FProperty> It(Function); It; ++It)
		{
			if (IsRecordedParameter(*It) && It->HasAnyPropertyFlags(CPF_OutParm) && !It->HasAnyPropertyFlags(CPF_ConstParm))
			{
				return FString::Printf(TEXT("parameter '%s' is an output or non-const reference parameter"), *It->GetName());
			}
		}
		return FString();
	}
}

FCortexQACallWatcher& FCortexQACallWatcher::Get()
{
	static FCortexQACallWatcher Instance;
	return Instance;
}

bool FCortexQACallWatcher::Start(const FCortexQACallWatchRequest& Request, TArray<FCortexQAWatchedFunction>& OutWatched, FString& OutErrorCode, FString& OutError)
{
	const UClass* Class = Request.Class.Get();
	const UObject* Object = Request.Object.Get();
	const UClass* LookupClass = Class != nullptr ? Class : (Object != nullptr ? Object->GetClass() : nullptr);
	if (LookupClass == nullptr)
	{
		OutErrorCode = CortexErrorCodes::ObjectNotFound;
		OutError = TEXT("The class or object to watch is no longer valid");
		return false;
	}

	// Resolve and validate everything before the first function is patched, so a refusal changes nothing.
	TArray<UFunction*> Functions;
	for (const FName& Name : Request.FunctionNames)
	{
		UFunction* Function = LookupClass->FindFunctionByName(Name);
		if (Function == nullptr)
		{
			OutErrorCode = CortexErrorCodes::ObjectNotFound;
			OutError = FString::Printf(TEXT("Function '%s' not found on %s"), *Name.ToString(), *LookupClass->GetPathName());
			return false;
		}
		const FString Reason = UnsupportedReason(Function);
		if (!Reason.IsEmpty())
		{
			OutErrorCode = CortexErrorCodes::UnsupportedOperation;
			OutError = FString::Printf(TEXT("Cannot watch '%s': %s"), *Name.ToString(), *Reason);
			return false;
		}
		Functions.AddUnique(Function);

		if (Class != nullptr)
		{
			// A subclass override is its own UFunction; instances of the subclass never run the base one.
			TArray<UClass*> Derived;
			GetDerivedClasses(const_cast<UClass*>(Class), Derived, true);
			for (UClass* Sub : Derived)
			{
				UFunction* Override = Sub->FindFunctionByName(Name, EIncludeSuperFlag::ExcludeSuper);
				// Skeleton and reinstanced-away Blueprint classes never own live instances.
				if (Sub->HasAnyClassFlags(CLASS_NewerVersionExists) || Sub->GetName().StartsWith(TEXT("SKEL_")))
				{
					continue;
				}
				if (Override != nullptr && UnsupportedReason(Override).IsEmpty())
				{
					Functions.AddUnique(Override);
				}
			}
		}
	}

	FScopeLock ScopeLock(&Lock);
	if (bActive)
	{
		OutErrorCode = CortexErrorCodes::InvalidOperation;
		OutError = TEXT("A call watch is already active; call qa.stop_call_watch first");
		return false;
	}

	for (UFunction* Function : Functions)
	{
		Patch(Function);
		FCortexQAWatchedFunction& Watched = OutWatched.AddDefaulted_GetRef();
		Watched.Path = Function->GetPathName();
		Watched.bNative = Function->HasAnyFunctionFlags(FUNC_Native);
	}

	bActive = true;
	StartSeconds = FPlatformTime::Seconds();
	StartFrame = static_cast<int64>(GFrameCounter);
	DurationSeconds = Request.DurationSeconds;
	MaxEvents = Request.MaxEvents;
	DroppedCount = 0;
	NextOrder = 0;
	bWindowEnded = false;
	ClassFilter = Request.Class;
	ObjectFilter = Request.Object;
	Calls.Reset();
	return true;
}

bool FCortexQACallWatcher::Stop(FCortexQACallRecording& OutRecording)
{
	FScopeLock ScopeLock(&Lock);
	if (!bActive)
	{
		return false;
	}
	const double Elapsed = FPlatformTime::Seconds() - StartSeconds;
	OutRecording.ElapsedSeconds = Elapsed;
	OutRecording.bWindowEnded = bWindowEnded || (DurationSeconds > 0.0 && Elapsed > DurationSeconds);
	OutRecording.DroppedCount = DroppedCount;
	OutRecording.StartFrame = StartFrame;
	OutRecording.Calls = MoveTemp(Calls);
	bActive = false;
	UnpatchAllLocked();
	return true;
}

void FCortexQACallWatcher::Shutdown()
{
	FScopeLock ScopeLock(&Lock);
	bActive = false;
	Calls.Reset();
	UnpatchAllLocked();
}

void FCortexQACallWatcher::Patch(UFunction* Function)
{
	FHook& Hook = Hooks.FindOrAdd(Function);
	Hook.Function = Function;
	if (Hook.bPatched)
	{
		return;
	}
	Hook.Original = Function->GetNativeFunc();
#if UE_BLUEPRINT_EVENTGRAPH_FASTCALLS
	// ProcessEvent jumps straight into the event graph for stub events and never invokes the stub's entry point.
	Hook.SavedEventGraphFunction = Function->EventGraphFunction;
	Hook.SavedEventGraphCallOffset = Function->EventGraphCallOffset;
	Function->EventGraphFunction = nullptr;
#endif
	Function->SetNativeFunc(&FCortexQACallWatcher::RecordingThunk);
	Hook.bPatched = true;
}

void FCortexQACallWatcher::Unpatch(FHook& Hook)
{
	if (!Hook.bPatched)
	{
		return;
	}
	Hook.bPatched = false;
	if (UFunction* Function = Hook.Function.Get())
	{
		Function->SetNativeFunc(Hook.Original);
#if UE_BLUEPRINT_EVENTGRAPH_FASTCALLS
		Function->EventGraphFunction = Hook.SavedEventGraphFunction;
		Function->EventGraphCallOffset = Hook.SavedEventGraphCallOffset;
#endif
	}
}

void FCortexQACallWatcher::UnpatchAllLocked()
{
	for (TPair<UFunction*, FHook>& Pair : Hooks)
	{
		Unpatch(Pair.Value);
	}
}

bool FCortexQACallWatcher::Matches(const UObject* Target) const
{
	if (Target == nullptr)
	{
		return false;
	}
	if (const UObject* Object = ObjectFilter.Get())
	{
		return Target == Object;
	}
	const UClass* Class = ClassFilter.Get();
	return Class != nullptr && Target->IsA(Class);
}

void FCortexQACallWatcher::RecordingThunk(UObject* Context, FFrame& Stack, RESULT_DECL)
{
	Get().Invoke(Context, Stack, RESULT_PARAM);
}

void FCortexQACallWatcher::Invoke(UObject* Context, FFrame& Stack, RESULT_DECL)
{
	UFunction* Function = Stack.CurrentNativeFunction;
	check(Function != nullptr);

	FNativeFuncPtr Original = nullptr;
	int32 Order = INDEX_NONE;
	double TimeSeconds = 0.0;
	// Stack is the callee's own frame for ProcessEvent and the calling script's frame for a script-VM native call.
	const bool bCallerFrame = Stack.Node != Function;
	UObject* Target = bCallerFrame ? Context : Stack.Object;
	{
		FScopeLock ScopeLock(&Lock);
		const FHook* Hook = Hooks.Find(Function);
		check(Hook != nullptr && Hook->Original != nullptr);
		Original = Hook->Original;
		if (bActive && IsInGameThread() && Matches(Target))
		{
			TimeSeconds = FPlatformTime::Seconds() - StartSeconds;
			if (DurationSeconds > 0.0 && TimeSeconds > DurationSeconds)
			{
				bWindowEnded = true;
			}
			else if (Calls.Num() >= MaxEvents)
			{
				++DroppedCount;
			}
			else
			{
				Order = NextOrder++;
				// Reserve the slot so a call made while this one is being serialized cannot exceed MaxEvents.
				Calls.AddDefaulted();
			}
		}
	}

	if (Order == INDEX_NONE)
	{
		Original(Context, Stack, RESULT_PARAM);
		return;
	}

	FCortexQARecordedCall Call;
	Call.Order = Order;
	Call.Function = Function->GetFName();
	Call.Target = Target->GetPathName();
	Call.TargetClass = Target->GetClass()->GetPathName();
	Call.TimeSeconds = TimeSeconds;
	if (const UWorld* World = Target->GetWorld())
	{
		Call.bHasWorld = true;
		Call.WorldTimeSeconds = World->GetTimeSeconds();
	}
	Call.Args = MakeShared<FJsonObject>();

	const auto SerializeArgs = [&Call, Function](const uint8* Parameters)
	{
		for (TFieldIterator<FProperty> It(Function); It; ++It)
		{
			if (IsRecordedParameter(*It))
			{
				const TSharedPtr<FJsonValue> Value = FCortexSerializer::PropertyToJson(*It, It->ContainerPtrToValuePtr<void>(Parameters));
				Call.Args->SetField(It->GetName(), Value.IsValid() ? Value : MakeShared<FJsonValueNull>());
			}
		}
	};

	if (!bCallerFrame)
	{
		// The parameters are already evaluated in the callee frame.
		SerializeArgs(Stack.Locals);
#if DO_BLUEPRINT_GUARD
		if (const FBlueprintContextTracker* Tracker = FBlueprintContextTracker::TryGet())
		{
			const TArrayView<const FFrame* const> ScriptStack = Tracker->GetCurrentScriptStack();
			for (int32 Index = ScriptStack.Num() - 1; Index >= 0; --Index)
			{
				const FFrame* Caller = ScriptStack[Index];
				if (Caller != nullptr && Caller->Node != Function && Caller->Object != nullptr)
				{
					Call.CallerObject = Caller->Object->GetPathName();
					Call.CallerFunction = Caller->Node != nullptr ? Caller->Node->GetName() : FString();
					break;
				}
			}
		}
#endif
		Call.Frame = static_cast<int64>(GFrameCounter) - StartFrame;
		{
			FScopeLock ScopeLock(&Lock);
			if (Calls.IsValidIndex(Order))
			{
				Calls[Order] = MoveTemp(Call);
			}
		}
		Original(Context, Stack, RESULT_PARAM);
		return;
	}

	// A script-VM call to a native function: the arguments are still bytecode in the caller's frame. Evaluate them
	// exactly once into a parameter buffer, then run the original thunk against that buffer as ProcessEvent does,
	// so an argument expression with side effects is not run a second time.
	if (Stack.Object != nullptr)
	{
		Call.CallerObject = Stack.Object->GetPathName();
	}
	Call.CallerFunction = Stack.Node != nullptr ? Stack.Node->GetName() : FString();

	uint8* Buffer = static_cast<uint8*>(FMemory::Malloc(FMath::Max<int32>(Function->ParmsSize, 1), FMath::Max<int32>(Function->GetMinAlignment(), 1)));
	FMemory::Memzero(Buffer, FMath::Max<int32>(Function->ParmsSize, 1));
	for (TFieldIterator<FProperty> It(Function); It; ++It)
	{
		if (IsRecordedParameter(*It))
		{
			It->InitializeValue_InContainer(Buffer);
		}
	}
	for (TFieldIterator<FProperty> It(Function); It; ++It)
	{
		if (!IsRecordedParameter(*It))
		{
			continue;
		}
		uint8* Address = It->ContainerPtrToValuePtr<uint8>(Buffer);
		if (const FBoolProperty* BoolProperty = CastField<FBoolProperty>(*It); BoolProperty != nullptr && It->ArrayDim == 1)
		{
			// The bytecode writes a plain bool; a packed bitfield bool must be set through its property.
			bool bValue = false;
			Stack.Step(Stack.Object, &bValue);
			BoolProperty->SetPropertyValue(Address, bValue);
		}
		else
		{
			Stack.Step(Stack.Object, Address);
		}
	}
	// Step over EX_EndFunctionParms, as P_FINISH does for the original thunk.
	Stack.Code++;

	SerializeArgs(Buffer);
	Call.Frame = static_cast<int64>(GFrameCounter) - StartFrame;
	{
		FScopeLock ScopeLock(&Lock);
		if (Calls.IsValidIndex(Order))
		{
			Calls[Order] = MoveTemp(Call);
		}
	}

	FFrame ParameterFrame(Context, Function, Buffer, &Stack, Function->ChildProperties);
	ParameterFrame.CurrentNativeFunction = Function;
	Original(Context, ParameterFrame, RESULT_PARAM);

	for (TFieldIterator<FProperty> It(Function); It; ++It)
	{
		if (IsRecordedParameter(*It))
		{
			It->DestroyValue_InContainer(Buffer);
		}
	}
	FMemory::Free(Buffer);
}
