// qa.start_call_watch / qa.stop_call_watch: records calls of chosen UFunctions on live objects by routing the
// UFunction's native entry point through a recording thunk. The tests drive the real UFunction entry points
// (ProcessEvent and the script-VM native-call path) on fixture objects, so they need no PIE session.

#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexQACommandHandler.h"
#include "CortexQACallWatchTestTypes.h"
#include "CortexSerializer.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "UObject/Package.h"
#include "UObject/Stack.h"
#include "UObject/UnrealType.h"

namespace
{
	FCortexCommandResult CallWatchRunQA(const TCHAR* Command, const TSharedPtr<FJsonObject>& Params = nullptr)
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("qa"), TEXT("Cortex QA"), TEXT("1.0.1"), MakeShared<FCortexQACommandHandler>());
		return Router.Execute(Command, Params.IsValid() ? Params : MakeShared<FJsonObject>());
	}

	/** Best-effort stop so one failing test cannot leave the process-wide watch active for the next. */
	struct FCallWatchGuard
	{
		~FCallWatchGuard()
		{
			CallWatchRunQA(TEXT("qa.stop_call_watch"));
		}
	};

	TSharedPtr<FJsonObject> CallWatchParams(const UObject* TargetOrClass, const bool bIsClass, const TArray<FString>& Functions)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(bIsClass ? TEXT("class") : TEXT("object"), TargetOrClass->GetPathName());
		TArray<TSharedPtr<FJsonValue>> Names;
		for (const FString& Name : Functions)
		{
			Names.Add(MakeShared<FJsonValueString>(Name));
		}
		Params->SetArrayField(TEXT("functions"), Names);
		return Params;
	}

	UCortexQACallWatchProbe* CallWatchMakeProbe(const TCHAR* Name, UClass* Class = nullptr)
	{
		return NewObject<UCortexQACallWatchProbe>(GetTransientPackage(), Class != nullptr ? Class : UCortexQACallWatchProbe::StaticClass(), FName(Name), RF_Transient);
	}

	TArray<TSharedPtr<FJsonValue>> CallWatchCalls(const FCortexCommandResult& Result)
	{
		const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
		if (Result.Data.IsValid() && Result.Data->TryGetArrayField(TEXT("calls"), Array) && Array != nullptr)
		{
			return *Array;
		}
		return {};
	}

	FString CallWatchString(const TSharedPtr<FJsonValue>& Call, const TCHAR* Field)
	{
		FString Value;
		const TSharedPtr<FJsonObject> Object = Call.IsValid() ? Call->AsObject() : nullptr;
		if (Object.IsValid())
		{
			Object->TryGetStringField(Field, Value);
		}
		return Value;
	}

	TSharedPtr<FJsonObject> CallWatchArgs(const TSharedPtr<FJsonValue>& Call)
	{
		const TSharedPtr<FJsonObject> Object = Call.IsValid() ? Call->AsObject() : nullptr;
		const TSharedPtr<FJsonObject>* Args = nullptr;
		if (Object.IsValid() && Object->TryGetObjectField(TEXT("args"), Args) && Args != nullptr)
		{
			return *Args;
		}
		return nullptr;
	}

	double CallWatchNumber(const TSharedPtr<FJsonValue>& Call, const TCHAR* Field)
	{
		double Value = -1.0;
		const TSharedPtr<FJsonObject> Object = Call.IsValid() ? Call->AsObject() : nullptr;
		if (Object.IsValid())
		{
			Object->TryGetNumberField(Field, Value);
		}
		return Value;
	}

	struct FSetSizeParams
	{
		FVector2D NewSize;
	};

	struct FAddParams
	{
		int32 A;
		int32 B;
		int32 ReturnValue;
	};

	void CallWatchSetSize(UObject* Target, const FVector2D& Size)
	{
		FSetSizeParams Params{ Size };
		Target->ProcessEvent(Target->FindFunctionChecked(TEXT("SetSize")), &Params);
	}

	int32 CallWatchAdd(UObject* Target, const int32 A, const int32 B)
	{
		FAddParams Params{ A, B, 0 };
		Target->ProcessEvent(Target->FindFunctionChecked(TEXT("Add")), &Params);
		return Params.ReturnValue;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQACallWatchRecordsProcessEventCallsTest,
	"Cortex.QA.CallWatch.RecordsProcessEventCalls",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQACallWatchRecordsProcessEventCallsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCallWatchGuard Guard;
	UCortexQACallWatchProbe* Probe = CallWatchMakeProbe(TEXT("CallWatchProbeRecords"));

	// A call before the watch starts is not recorded.
	CallWatchSetSize(Probe, FVector2D(1.0, 1.0));

	const FCortexCommandResult Start = CallWatchRunQA(TEXT("qa.start_call_watch"), CallWatchParams(UCortexQACallWatchProbe::StaticClass(), true, { TEXT("SetSize"), TEXT("Add") }));
	TestTrue(FString::Printf(TEXT("start succeeds (%s: %s)"), *Start.ErrorCode, *Start.ErrorMessage), Start.bSuccess);

	CallWatchSetSize(Probe, FVector2D(10.0, 20.0));
	const int32 Sum = CallWatchAdd(Probe, 3, 4);
	Probe->Other();
	CallWatchSetSize(Probe, FVector2D(30.0, 40.0));

	const FCortexCommandResult Stop = CallWatchRunQA(TEXT("qa.stop_call_watch"));
	TestTrue(FString::Printf(TEXT("stop succeeds (%s: %s)"), *Stop.ErrorCode, *Stop.ErrorMessage), Stop.bSuccess);

	TestEqual(TEXT("the watched function still runs"), Probe->SetSizeCalls, 3);
	TestEqual(TEXT("the watched function still returns its value"), Sum, 7);
	TestEqual(TEXT("the watched function still receives its argument"), Probe->LastSize, FVector2D(30.0, 40.0));

	const TArray<TSharedPtr<FJsonValue>> Recorded = CallWatchCalls(Stop);
	if (TestEqual(TEXT("only the watched calls inside the window are recorded"), Recorded.Num(), 3))
	{
		TestEqual(TEXT("call 0 function"), CallWatchString(Recorded[0], TEXT("function")), FString(TEXT("SetSize")));
		TestEqual(TEXT("call 1 function"), CallWatchString(Recorded[1], TEXT("function")), FString(TEXT("Add")));
		TestEqual(TEXT("call 2 function"), CallWatchString(Recorded[2], TEXT("function")), FString(TEXT("SetSize")));
		TestEqual(TEXT("target is the object path"), CallWatchString(Recorded[0], TEXT("target")), Probe->GetPathName());
		TestEqual(TEXT("call order is sequential"), CallWatchNumber(Recorded[2], TEXT("order")), 2.0);
		TestTrue(TEXT("frame is relative to the start and not negative"), CallWatchNumber(Recorded[0], TEXT("frame")) >= 0.0);
		TestTrue(TEXT("time_seconds is relative to the start"), CallWatchNumber(Recorded[0], TEXT("time_seconds")) >= 0.0);

		const TSharedPtr<FJsonObject> FirstArgs = CallWatchArgs(Recorded[0]);
		if (TestTrue(TEXT("args object present"), FirstArgs.IsValid()))
		{
			const FStructProperty* SizeProperty = CastField<FStructProperty>(UCortexQACallWatchProbe::StaticClass()->FindFunctionByName(TEXT("SetSize"))->FindPropertyByName(TEXT("NewSize")));
			const FVector2D Expected(10.0, 20.0);
			const TSharedPtr<FJsonValue> ExpectedJson = FCortexSerializer::PropertyToJson(SizeProperty, &Expected);
			TestTrue(TEXT("struct argument serialized like the readbacks"), FirstArgs->HasField(TEXT("NewSize")) && FJsonValue::CompareEqual(*FirstArgs->GetField<EJson::None>(TEXT("NewSize")), *ExpectedJson));
		}
		const TSharedPtr<FJsonObject> AddArgs = CallWatchArgs(Recorded[1]);
		if (TestTrue(TEXT("add args object present"), AddArgs.IsValid()))
		{
			TestEqual(TEXT("A"), static_cast<int32>(AddArgs->GetNumberField(TEXT("A"))), 3);
			TestEqual(TEXT("B"), static_cast<int32>(AddArgs->GetNumberField(TEXT("B"))), 4);
		}
	}
	TestEqual(TEXT("dropped_count"), static_cast<int32>(Stop.Data->GetNumberField(TEXT("dropped_count"))), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQACallWatchRecordsScriptCallsTest,
	"Cortex.QA.CallWatch.RecordsScriptVmNativeCalls",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQACallWatchRecordsScriptCallsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCallWatchGuard Guard;
	UCortexQACallWatchProbe* Probe = CallWatchMakeProbe(TEXT("CallWatchProbeScript"));
	UFunction* Add = Probe->FindFunctionChecked(TEXT("Add"));
	UFunction* CallerFunction = Probe->FindFunctionChecked(TEXT("Other"));

	const FCortexCommandResult Start = CallWatchRunQA(TEXT("qa.start_call_watch"), CallWatchParams(Probe, false, { TEXT("Add") }));
	TestTrue(FString::Printf(TEXT("start succeeds (%s: %s)"), *Start.ErrorCode, *Start.ErrorMessage), Start.bSuccess);

	// Bytecode of the call site: two int literals as the argument expressions, then the end-of-parameters marker.
	TArray<uint8> Script;
	const auto AddInt = [&Script](const int32 Value)
	{
		Script.Add(EX_IntConst);
		const uint8* Bytes = reinterpret_cast<const uint8*>(&Value);
		Script.Append(Bytes, sizeof(int32));
	};
	AddInt(20);
	AddInt(22);
	Script.Add(EX_EndFunctionParms);
	Script.Add(EX_Nothing);

	FFrame CallerFrame(Probe, CallerFunction, nullptr);
	CallerFrame.Code = Script.GetData();
	const uint8* CodeStart = CallerFrame.Code;
	int32 Result = 0;
	Add->Invoke(Probe, CallerFrame, &Result);

	TestEqual(TEXT("the native function received the evaluated arguments"), Result, 42);
	TestEqual(TEXT("the call site's bytecode advanced past the end-of-parameters marker exactly once"), static_cast<int32>(CallerFrame.Code - CodeStart), Script.Num() - 1);

	const FCortexCommandResult Stop = CallWatchRunQA(TEXT("qa.stop_call_watch"));
	const TArray<TSharedPtr<FJsonValue>> Recorded = CallWatchCalls(Stop);
	if (TestEqual(TEXT("the script call is recorded once"), Recorded.Num(), 1))
	{
		const TSharedPtr<FJsonObject> Args = CallWatchArgs(Recorded[0]);
		if (TestTrue(TEXT("args present"), Args.IsValid()))
		{
			TestEqual(TEXT("A"), static_cast<int32>(Args->GetNumberField(TEXT("A"))), 20);
			TestEqual(TEXT("B"), static_cast<int32>(Args->GetNumberField(TEXT("B"))), 22);
		}
		TestEqual(TEXT("target is the callee, not the calling frame's object"), CallWatchString(Recorded[0], TEXT("target")), Probe->GetPathName());
		const TSharedPtr<FJsonObject>* Caller = nullptr;
		if (TestTrue(TEXT("a script caller is reported"), Recorded[0]->AsObject()->TryGetObjectField(TEXT("caller"), Caller) && Caller != nullptr))
		{
			TestEqual(TEXT("caller function"), (*Caller)->GetStringField(TEXT("function")), FString(TEXT("Other")));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQACallWatchFiltersTargetsTest,
	"Cortex.QA.CallWatch.FiltersByObjectAndClass",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQACallWatchFiltersTargetsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCallWatchGuard Guard;
	UCortexQACallWatchProbe* Base = CallWatchMakeProbe(TEXT("CallWatchFilterBase"));
	UCortexQACallWatchProbe* BaseTwo = CallWatchMakeProbe(TEXT("CallWatchFilterBaseTwo"));
	UCortexQACallWatchProbe* Child = CallWatchMakeProbe(TEXT("CallWatchFilterChild"), UCortexQACallWatchChildProbe::StaticClass());

	TestTrue(TEXT("object watch starts"), CallWatchRunQA(TEXT("qa.start_call_watch"), CallWatchParams(Base, false, { TEXT("SetSize") })).bSuccess);
	CallWatchSetSize(Base, FVector2D(1.0, 2.0));
	CallWatchSetSize(BaseTwo, FVector2D(3.0, 4.0));
	CallWatchSetSize(Child, FVector2D(5.0, 6.0));
	TArray<TSharedPtr<FJsonValue>> Recorded = CallWatchCalls(CallWatchRunQA(TEXT("qa.stop_call_watch")));
	if (TestEqual(TEXT("an object watch records only that object"), Recorded.Num(), 1))
	{
		TestEqual(TEXT("recorded target"), CallWatchString(Recorded[0], TEXT("target")), Base->GetPathName());
	}

	TestTrue(TEXT("class watch starts"), CallWatchRunQA(TEXT("qa.start_call_watch"), CallWatchParams(UCortexQACallWatchChildProbe::StaticClass(), true, { TEXT("SetSize") })).bSuccess);
	CallWatchSetSize(Base, FVector2D(1.0, 2.0));
	CallWatchSetSize(Child, FVector2D(5.0, 6.0));
	Recorded = CallWatchCalls(CallWatchRunQA(TEXT("qa.stop_call_watch")));
	if (TestEqual(TEXT("a class watch records instances of that class only"), Recorded.Num(), 1))
	{
		TestEqual(TEXT("recorded target"), CallWatchString(Recorded[0], TEXT("target")), Child->GetPathName());
	}

	TestTrue(TEXT("base class watch starts"), CallWatchRunQA(TEXT("qa.start_call_watch"), CallWatchParams(UCortexQACallWatchProbe::StaticClass(), true, { TEXT("SetSize") })).bSuccess);
	CallWatchSetSize(Base, FVector2D(1.0, 2.0));
	CallWatchSetSize(Child, FVector2D(5.0, 6.0));
	Recorded = CallWatchCalls(CallWatchRunQA(TEXT("qa.stop_call_watch")));
	TestEqual(TEXT("a class watch includes subclass instances"), Recorded.Num(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQACallWatchRestoresFunctionsTest,
	"Cortex.QA.CallWatch.RestoresFunctionsAndRefusesBadLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQACallWatchRestoresFunctionsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCallWatchGuard Guard;
	UCortexQACallWatchProbe* Probe = CallWatchMakeProbe(TEXT("CallWatchProbeLifecycle"));
	UFunction* SetSize = Probe->FindFunctionChecked(TEXT("SetSize"));
	const FNativeFuncPtr OriginalEntry = SetSize->GetNativeFunc();

	const FCortexCommandResult NoStop = CallWatchRunQA(TEXT("qa.stop_call_watch"));
	TestFalse(TEXT("stop without start fails"), NoStop.bSuccess);
	TestEqual(TEXT("stop without start code"), NoStop.ErrorCode, CortexErrorCodes::InvalidOperation);

	TestTrue(TEXT("start succeeds"), CallWatchRunQA(TEXT("qa.start_call_watch"), CallWatchParams(Probe, false, { TEXT("SetSize") })).bSuccess);
	TestTrue(TEXT("the entry point is replaced while watching"), SetSize->GetNativeFunc() != OriginalEntry);
	const FCortexCommandResult Second = CallWatchRunQA(TEXT("qa.start_call_watch"), CallWatchParams(Probe, false, { TEXT("SetSize") }));
	TestFalse(TEXT("a second start while active fails"), Second.bSuccess);
	TestEqual(TEXT("second start code"), Second.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestTrue(TEXT("stop succeeds"), CallWatchRunQA(TEXT("qa.stop_call_watch")).bSuccess);
	TestTrue(TEXT("the entry point is restored after stop"), SetSize->GetNativeFunc() == OriginalEntry);

	// Calls after stop reach the real function and nothing records them.
	CallWatchSetSize(Probe, FVector2D(7.0, 8.0));
	TestEqual(TEXT("the restored function still runs"), Probe->LastSize, FVector2D(7.0, 8.0));
	TestTrue(TEXT("restart works after stop"), CallWatchRunQA(TEXT("qa.start_call_watch"), CallWatchParams(Probe, false, { TEXT("SetSize") })).bSuccess);
	TestEqual(TEXT("a fresh watch starts empty"), CallWatchCalls(CallWatchRunQA(TEXT("qa.stop_call_watch"))).Num(), 0);
	TestTrue(TEXT("the entry point is restored after the second stop"), SetSize->GetNativeFunc() == OriginalEntry);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQACallWatchRefusesInvalidRequestsTest,
	"Cortex.QA.CallWatch.RefusesInvalidRequestsWithoutHooking",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQACallWatchRefusesInvalidRequestsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCallWatchGuard Guard;
	UCortexQACallWatchProbe* Probe = CallWatchMakeProbe(TEXT("CallWatchProbeInvalid"));
	UFunction* SetSize = Probe->FindFunctionChecked(TEXT("SetSize"));
	const FNativeFuncPtr OriginalEntry = SetSize->GetNativeFunc();

	const auto ExpectRefused = [this, Probe](const TCHAR* Label, const TSharedPtr<FJsonObject>& Params, const FString& ExpectedCode, const TCHAR* MessagePart)
	{
		const FCortexCommandResult Result = CallWatchRunQA(TEXT("qa.start_call_watch"), Params);
		TestFalse(FString::Printf(TEXT("%s is refused"), Label), Result.bSuccess);
		TestEqual(FString::Printf(TEXT("%s error code"), Label), Result.ErrorCode, ExpectedCode);
		TestTrue(FString::Printf(TEXT("%s message names the cause (%s)"), Label, *Result.ErrorMessage), Result.ErrorMessage.Contains(MessagePart));
	};

	TSharedPtr<FJsonObject> NoTarget = CallWatchParams(Probe, false, { TEXT("SetSize") });
	NoTarget->RemoveField(TEXT("object"));
	ExpectRefused(TEXT("missing target"), NoTarget, CortexErrorCodes::InvalidField, TEXT("class"));

	TSharedPtr<FJsonObject> Both = CallWatchParams(Probe, false, { TEXT("SetSize") });
	Both->SetStringField(TEXT("class"), UCortexQACallWatchProbe::StaticClass()->GetPathName());
	ExpectRefused(TEXT("class and object together"), Both, CortexErrorCodes::InvalidField, TEXT("exactly one"));

	TSharedPtr<FJsonObject> NoFunctions = CallWatchParams(Probe, false, {});
	ExpectRefused(TEXT("empty functions"), NoFunctions, CortexErrorCodes::InvalidField, TEXT("functions"));

	ExpectRefused(TEXT("unknown function"), CallWatchParams(Probe, false, { TEXT("SetSize"), TEXT("NoSuchFunction") }), CortexErrorCodes::ObjectNotFound, TEXT("NoSuchFunction"));
	ExpectRefused(TEXT("non-const reference parameter"), CallWatchParams(Probe, false, { TEXT("SetSize"), TEXT("WriteOut") }), CortexErrorCodes::UnsupportedOperation, TEXT("WriteOut"));

	TSharedPtr<FJsonObject> UnknownClass = MakeShared<FJsonObject>();
	UnknownClass->SetStringField(TEXT("class"), TEXT("/Script/Engine.NoSuchClassAnywhere"));
	TArray<TSharedPtr<FJsonValue>> UnknownClassFunctions;
	UnknownClassFunctions.Add(MakeShared<FJsonValueString>(TEXT("SetSize")));
	UnknownClass->SetArrayField(TEXT("functions"), UnknownClassFunctions);
	ExpectRefused(TEXT("unknown class"), UnknownClass, CortexErrorCodes::ObjectNotFound, TEXT("NoSuchClassAnywhere"));

	TSharedPtr<FJsonObject> BadMax = CallWatchParams(Probe, false, { TEXT("SetSize") });
	BadMax->SetNumberField(TEXT("max_events"), 0);
	ExpectRefused(TEXT("max_events 0"), BadMax, CortexErrorCodes::InvalidField, TEXT("max_events"));

	TestTrue(TEXT("a refused start hooks nothing (valid functions of the refused request stay untouched)"), SetSize->GetNativeFunc() == OriginalEntry);
	TestTrue(TEXT("a refused start leaves no watch active"), CallWatchRunQA(TEXT("qa.start_call_watch"), CallWatchParams(Probe, false, { TEXT("SetSize") })).bSuccess);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQACallWatchBoundsEventsTest,
	"Cortex.QA.CallWatch.BoundsEventsAndReportsLimits",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQACallWatchBoundsEventsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCallWatchGuard Guard;
	UCortexQACallWatchProbe* Probe = CallWatchMakeProbe(TEXT("CallWatchProbeBounds"));

	TSharedPtr<FJsonObject> Params = CallWatchParams(Probe, false, { TEXT("SetSize") });
	Params->SetNumberField(TEXT("max_events"), 2);
	const FCortexCommandResult Start = CallWatchRunQA(TEXT("qa.start_call_watch"), Params);
	TestTrue(TEXT("start succeeds"), Start.bSuccess);
	const TArray<TSharedPtr<FJsonValue>>* Watched = nullptr;
	if (TestTrue(TEXT("start reports the watched functions"), Start.Data.IsValid() && Start.Data->TryGetArrayField(TEXT("watching"), Watched) && Watched != nullptr))
	{
		TestEqual(TEXT("one watched function"), Watched->Num(), 1);
	}
	const TArray<TSharedPtr<FJsonValue>>* Limits = nullptr;
	TestTrue(TEXT("start reports what a watch cannot see"), Start.Data.IsValid() && Start.Data->TryGetArrayField(TEXT("limitations"), Limits) && Limits != nullptr && Limits->Num() > 0);

	for (int32 Index = 0; Index < 5; ++Index)
	{
		CallWatchSetSize(Probe, FVector2D(Index, Index));
	}
	const FCortexCommandResult Stop = CallWatchRunQA(TEXT("qa.stop_call_watch"));
	TestEqual(TEXT("events are capped"), CallWatchCalls(Stop).Num(), 2);
	TestEqual(TEXT("overflow is counted"), static_cast<int32>(Stop.Data->GetNumberField(TEXT("dropped_count"))), 3);
	return true;
}
