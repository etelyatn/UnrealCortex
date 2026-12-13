#include "Misc/AutomationTest.h"
#include "Misc/AssertionMacros.h"

#include "CortexAdoptTestHelpers.h"
#include "CortexBPAdoptTestTypes.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Operations/CortexBPAssetOps.h"
#include "Operations/CortexBPCompileSupport.h"
#include "UObject/UObjectIterator.h"

namespace
{
	/** Same keys and values `compile` produced before the extraction. */
	bool PayloadMatches(FAutomationTestBase& Test, const TCHAR* Label, const TSharedPtr<FJsonObject>& Payload, const FCortexBPCompileOutcome& Outcome, const FString& AssetPath)
	{
		if (!Test.TestTrue(FString::Printf(TEXT("%s payload"), Label), Payload.IsValid()))
		{
			return false;
		}
		FString AssetField;
		FString Status;
		FString Alias;
		double Errors = -1;
		double Warnings = -1;
		const TArray<TSharedPtr<FJsonValue>>* Diagnostics = nullptr;
		Test.TestTrue(TEXT("asset_path"), Payload->TryGetStringField(TEXT("asset_path"), AssetField));
		Test.TestEqual(TEXT("asset_path value"), AssetField, AssetPath);
		Test.TestTrue(TEXT("compile_status"), Payload->TryGetStringField(TEXT("compile_status"), Status));
		Test.TestTrue(TEXT("status"), Payload->TryGetStringField(TEXT("status"), Alias));
		Test.TestEqual(TEXT("status alias"), Alias, Status);
		Test.TestEqual(FString::Printf(TEXT("%s status"), Label), Status, Outcome.Status);
		Test.TestTrue(TEXT("error_count"), Payload->TryGetNumberField(TEXT("error_count"), Errors));
		Test.TestTrue(TEXT("warning_count"), Payload->TryGetNumberField(TEXT("warning_count"), Warnings));
		Test.TestEqual(TEXT("error_count value"), static_cast<int32>(Errors), Outcome.ErrorCount);
		Test.TestEqual(TEXT("warning_count value"), static_cast<int32>(Warnings), Outcome.WarningCount);
		Test.TestTrue(TEXT("diagnostics"), Payload->TryGetArrayField(TEXT("diagnostics"), Diagnostics));

		double EnsureCount = -1;
		const TArray<TSharedPtr<FJsonValue>>* Ensures = nullptr;
		Test.TestTrue(TEXT("ensure_count"), Payload->TryGetNumberField(TEXT("ensure_count"), EnsureCount));
		Test.TestTrue(TEXT("ensures"), Payload->TryGetArrayField(TEXT("ensures"), Ensures));
		if (Ensures != nullptr)
		{
			Test.TestEqual(TEXT("ensure_count matches ensures"), static_cast<int32>(EnsureCount), Ensures->Num());
		}
		return true;
	}

	UBlueprint* MakeBrokenBlueprint()
	{
		UBlueprint* Blueprint = CortexAdoptTest::MakeBlueprint(TEXT("BP_CompileSupportBroken"), AActor::StaticClass());
		if (Blueprint == nullptr || Blueprint->UbergraphPages.Num() == 0)
		{
			return Blueprint;
		}
		UEdGraph* EventGraph = Blueprint->UbergraphPages[0];
		for (int32 Index = 0; Index < 2; ++Index)
		{
			UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(EventGraph);
			Event->CreateNewGuid();
			Event->CustomFunctionName = FName("DuplicateEventName");
			EventGraph->AddNode(Event, false, false);
			Event->AllocateDefaultPins();
		}
		FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
		return Blueprint;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPCompileSupportTest,
	"Cortex.Blueprint.CompileSupport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPCompileSupportTest::RunTest(const FString& Parameters)
{
	using namespace CortexAdoptTest;

	// Clean Blueprint: shape equals the `compile` command payload.
	UBlueprint* Clean = MakeBlueprint(TEXT("BP_CompileSupportClean"), AActor::StaticClass());
	if (TestNotNull(TEXT("Clean Blueprint"), Clean))
	{
		const bool bEnsureHandlerBeforeCompile = static_cast<bool>(GetEnsureHandler());
		FCortexBPCompileOutcome Outcome;
		FCortexBPCompileSupport::Compile(Clean, EBlueprintCompileOptions::None, Outcome);
		TestEqual(TEXT("Clean status"), Outcome.Status, FString(TEXT("success")));
		TestEqual(TEXT("Clean errors"), Outcome.ErrorCount, 0);
		TestEqual(TEXT("Clean warnings"), Outcome.WarningCount, 0);
		TestFalse(TEXT("Clean has no errors"), Outcome.HasErrors());
		TestEqual(TEXT("Clean compile restores the ensure handler"),
			static_cast<bool>(GetEnsureHandler()), bEnsureHandlerBeforeCompile);
		PayloadMatches(*this, TEXT("clean"), Outcome.ToPayload(Clean->GetPathName()), Outcome, Clean->GetPathName());

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Clean->GetPathName());
		const FCortexCommandResult Command = FCortexBPAssetOps::Compile(Params);
		TestTrue(TEXT("compile command succeeds"), Command.bSuccess);
		if (Command.Data.IsValid())
		{
			PayloadMatches(*this, TEXT("clean command"), Command.Data, Outcome, Clean->GetPathName());
		}
	}

	// Synchronous ensures during the compiler are reported separately from compiler counts.
	if (TestNotNull(TEXT("Ensure capture Blueprint"), Clean))
	{
		int32 PriorHandlerCalls = 0;
		TFunction<bool(const FEnsureHandlerArgs&)> PriorHandler = SetEnsureHandler(
			[&PriorHandlerCalls](const FEnsureHandlerArgs&) { ++PriorHandlerCalls; return true; });

		FCortexBPCompileSupport::SetCompileObserverForTest([](UBlueprint*, EBlueprintCompileOptions)
		{
			ensureAlwaysMsgf(false, TEXT("Cortex compile ensure capture marker"));
		});
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Clean->GetPathName());
		const FCortexCommandResult Command = FCortexBPAssetOps::Compile(Params);
		FCortexBPCompileSupport::ClearCompileObserverForTest();

		TestTrue(TEXT("ensure capture command succeeds"), Command.bSuccess);
		TestEqual(TEXT("compile chained the existing ensure handler"), PriorHandlerCalls, 1);
		if (TestTrue(TEXT("ensure capture data"), Command.Data.IsValid()))
		{
			double Errors = -1;
			double Warnings = -1;
			double EnsureCount = -1;
			const TArray<TSharedPtr<FJsonValue>>* Diagnostics = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Ensures = nullptr;
			TestTrue(TEXT("ensure capture error_count"),
				Command.Data->TryGetNumberField(TEXT("error_count"), Errors));
			TestEqual(TEXT("ensure capture keeps errors separate"), static_cast<int32>(Errors), 0);
			TestTrue(TEXT("ensure capture warning_count"),
				Command.Data->TryGetNumberField(TEXT("warning_count"), Warnings));
			TestEqual(TEXT("ensure capture keeps warnings separate"), static_cast<int32>(Warnings), 0);
			TestTrue(TEXT("ensure capture diagnostics"),
				Command.Data->TryGetArrayField(TEXT("diagnostics"), Diagnostics));
			TestEqual(TEXT("ensure capture keeps diagnostics empty"),
				Diagnostics ? Diagnostics->Num() : -1, 0);
			TestTrue(TEXT("ensure capture ensure_count"),
				Command.Data->TryGetNumberField(TEXT("ensure_count"), EnsureCount));
			TestEqual(TEXT("ensure capture counts the ensure"), static_cast<int32>(EnsureCount), 1);
			TestTrue(TEXT("ensure capture ensures array"),
				Command.Data->TryGetArrayField(TEXT("ensures"), Ensures));
			if (Ensures != nullptr && Ensures->Num() == 1)
			{
				const TSharedPtr<FJsonObject> Entry = (*Ensures)[0]->AsObject();
				FString Expression;
				FString Message;
				TestTrue(TEXT("ensure expression"),
					Entry.IsValid() && Entry->TryGetStringField(TEXT("expression"), Expression));
				TestEqual(TEXT("ensure expression value"), Expression, FString(TEXT("false")));
				TestTrue(TEXT("ensure message"),
					Entry.IsValid() && Entry->TryGetStringField(TEXT("message"), Message));
				TestTrue(TEXT("ensure message contains the marker"),
					Message.Contains(TEXT("Cortex compile ensure capture marker")));
			}
		}

		// The restored handler still controls a later ensure site.
		ensureAlwaysMsgf(false, TEXT("Cortex compile ensure restore marker"));
		TestEqual(TEXT("previous ensure handler remains installed"), PriorHandlerCalls, 2);
		SetEnsureHandler(MoveTemp(PriorHandler));
	}

	// Error Blueprint: same counts through the command, COMPILE_FAILED with the payload as details.
	UBlueprint* Broken = MakeBrokenBlueprint();
	if (TestNotNull(TEXT("Broken Blueprint"), Broken))
	{
		FCortexBPCompileOutcome Outcome;
		FCortexBPCompileSupport::Compile(Broken, EBlueprintCompileOptions::None, Outcome);
		TestEqual(TEXT("Error status"), Outcome.Status, FString(TEXT("error")));
		TestTrue(TEXT("Error counted"), Outcome.HasErrors());
		TestTrue(TEXT("Diagnostics reported"), Outcome.Diagnostics.Num() > 0);

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Broken->GetPathName());
		const FCortexCommandResult Command = FCortexBPAssetOps::Compile(Params);
		TestFalse(TEXT("compile command fails"), Command.bSuccess);
		TestEqual(TEXT("compile command code"), Command.ErrorCode, CortexErrorCodes::CompileFailed);
		if (TestTrue(TEXT("compile command details"), Command.ErrorDetails.IsValid()))
		{
			PayloadMatches(*this, TEXT("error command"), Command.ErrorDetails, Outcome, Broken->GetPathName());
			const TArray<TSharedPtr<FJsonValue>>* Diagnostics = nullptr;
			if (Command.ErrorDetails->TryGetArrayField(TEXT("diagnostics"), Diagnostics) && Diagnostics->Num() > 0)
			{
				const TSharedPtr<FJsonObject> First = (*Diagnostics)[0]->AsObject();
				for (const TCHAR* Key : { TEXT("graph"), TEXT("node_id"), TEXT("node_class"), TEXT("node_name"), TEXT("severity"), TEXT("message") })
				{
					TestTrue(FString::Printf(TEXT("diagnostic field %s"), Key), First.IsValid() && First->HasField(Key));
				}
			}
		}
	}

	// Warning Blueprint: a reachable call to a deprecated engine function produces a compile warning.
	UBlueprint* Warn = MakeBlueprint(TEXT("BP_CompileSupportWarn"), AActor::StaticClass());
	bool bWarningFound = false;
	if (TestNotNull(TEXT("Warning Blueprint"), Warn) && TestTrue(TEXT("Event graph"), Warn->UbergraphPages.Num() > 0))
	{
		UEdGraph* EventGraph = Warn->UbergraphPages[0];
		UK2Node_CustomEvent* Entry = NewObject<UK2Node_CustomEvent>(EventGraph);
		Entry->CreateNewGuid();
		Entry->CustomFunctionName = FName("WarnEntry");
		EventGraph->AddNode(Entry, false, false);
		Entry->AllocateDefaultPins();

		TArray<UFunction*> Candidates;
		for (TObjectIterator<UFunction> It; It; ++It)
		{
			UFunction* Function = *It;
			UClass* Owner = Function ? Function->GetOwnerClass() : nullptr;
			if (Function && IsValid(Function) && Owner && IsValid(Owner) && Owner->IsNative()
				&& Function->HasAllFunctionFlags(FUNC_BlueprintCallable)
				&& Function->HasMetaData(TEXT("DeprecatedFunction"))
				&& ((Function->HasAllFunctionFlags(FUNC_Static) && Owner->IsChildOf(UBlueprintFunctionLibrary::StaticClass()))
					|| (!Function->HasAnyFunctionFlags(FUNC_Static) && Owner->IsChildOf(AActor::StaticClass())))
				&& !Owner->GetOutermost()->GetName().Contains(TEXT("Cortex")))
			{
				Candidates.Add(Function);
			}
		}
		Candidates.Sort([](const UFunction& A, const UFunction& B) { return A.GetPathName() < B.GetPathName(); });
		for (UFunction* Candidate : Candidates)
		{
			UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(EventGraph);
			Node->CreateNewGuid();
			Node->SetFromFunction(Candidate);
			EventGraph->AddNode(Node, false, false);
			Node->AllocateDefaultPins();
			// Only nodes reachable from an event are compiled and validated.
			Entry->FindPinChecked(UEdGraphSchema_K2::PN_Then)->BreakAllPinLinks();
			Entry->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(Node->GetExecPin());
			FBlueprintEditorUtils::MarkBlueprintAsModified(Warn);

			FCortexBPCompileOutcome Outcome;
			FCortexBPCompileSupport::Compile(Warn, EBlueprintCompileOptions::None, Outcome);
			if (Outcome.Status == TEXT("warning") && Outcome.ErrorCount == 0 && Outcome.WarningCount > 0)
			{
				bWarningFound = true;
				PayloadMatches(*this, TEXT("warning"), Outcome.ToPayload(Warn->GetPathName()), Outcome, Warn->GetPathName());

				TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
				Params->SetStringField(TEXT("asset_path"), Warn->GetPathName());
				const FCortexCommandResult Command = FCortexBPAssetOps::Compile(Params);
				TestTrue(TEXT("compile command succeeds on a warning"), Command.bSuccess);
				if (Command.Data.IsValid())
				{
					PayloadMatches(*this, TEXT("warning command"), Command.Data, Outcome, Warn->GetPathName());
				}
				break;
			}
			Entry->FindPinChecked(UEdGraphSchema_K2::PN_Then)->BreakAllPinLinks();
			EventGraph->RemoveNode(Node);
			Node->MarkAsGarbage();
		}
	}
	TestTrue(TEXT("A warning-producing Blueprint was built from a deprecated engine callable"), bWarningFound);

	// A pending reparent compiles with the delta flags for every caller, so the native parent's default wins (C4).
	UBlueprint* Pending = MakeBlueprint(TEXT("BP_CompileSupportPending"), AActor::StaticClass());
	if (TestNotNull(TEXT("Pending Blueprint"), Pending))
	{
		const float OldDefault = CastChecked<AActor>(Pending->GeneratedClass->GetDefaultObject())->InitialLifeSpan;
		TestNotEqual(TEXT("Native parent default differs from the old CDO"), OldDefault, ACortexBPAdoptParent::StaticClass()->GetDefaultObject<AActor>()->InitialLifeSpan);
		Pending->ParentClass = ACortexBPAdoptParent::StaticClass(); // pending: the generated class still derives from AActor

		TArray<EBlueprintCompileOptions> Seen;
		FCortexBPCompileSupport::SetCompileObserverForTest([&Seen](UBlueprint*, EBlueprintCompileOptions Options) { Seen.Add(Options); });
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Pending->GetPathName());
		const FCortexCommandResult Command = FCortexBPAssetOps::Compile(Params);
		FCortexBPCompileSupport::ClearCompileObserverForTest();
		TestTrue(TEXT("compile command succeeds"), Command.bSuccess);
		if (TestEqual(TEXT("One compile"), Seen.Num(), 1))
		{
			TestTrue(TEXT("Delta serialization flag added"), EnumHasAllFlags(Seen[0], EBlueprintCompileOptions::UseDeltaSerializationDuringReinstancing));
			TestTrue(TEXT("Defaults-detection skip flag added"), EnumHasAllFlags(Seen[0], EBlueprintCompileOptions::SkipNewVariableDefaultsDetection));
		}
		TestTrue(TEXT("Generated class now derives from the new parent"), Pending->GeneratedClass->GetSuperClass() == ACortexBPAdoptParent::StaticClass());
		TestEqual(TEXT("Native parent default wins in the CDO"),
			CastChecked<AActor>(Pending->GeneratedClass->GetDefaultObject())->InitialLifeSpan,
			ACortexBPAdoptParent::StaticClass()->GetDefaultObject<AActor>()->InitialLifeSpan);
	}

	// Requested options reach the engine call.
	UBlueprint* Delta = MakeBlueprint(TEXT("BP_CompileSupportDelta"), AActor::StaticClass());
	if (TestNotNull(TEXT("Delta Blueprint"), Delta))
	{
		TArray<EBlueprintCompileOptions> Seen;
		FCortexBPCompileSupport::SetCompileObserverForTest([&Seen](UBlueprint*, EBlueprintCompileOptions Options) { Seen.Add(Options); });
		const EBlueprintCompileOptions Requested = EBlueprintCompileOptions::UseDeltaSerializationDuringReinstancing
			| EBlueprintCompileOptions::SkipNewVariableDefaultsDetection;
		FCortexBPCompileOutcome Outcome;
		FCortexBPCompileSupport::Compile(Delta, Requested, Outcome);
		FCortexBPCompileSupport::ClearCompileObserverForTest();
		TestEqual(TEXT("One compile observed"), Seen.Num(), 1);
		if (Seen.Num() == 1)
		{
			TestTrue(TEXT("Requested options forwarded"), EnumHasAllFlags(Seen[0], Requested));
		}
		TestEqual(TEXT("Delta compile is clean"), Outcome.Status, FString(TEXT("success")));
	}

	for (UBlueprint* Blueprint : { Clean, Broken, Warn, Delta, Pending })
	{
		Discard(Blueprint);
	}
	return true;
}
