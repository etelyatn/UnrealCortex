#include "Misc/AutomationTest.h"
#include "Misc/EngineVersionComparison.h"
#include "CortexSTCompat.h"
#include "CortexSTNodeTypes.h"
#include "CortexSTTypes.h"
#include "CortexStateTreeCommandHandler.h"
#include "CortexStateTreeTestUtils.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/IConsoleManager.h"
#include "StateTree.h"
#include "StateTreeEditorData.h"
#include "StateTreeExecutionContext.h"
#include "StateTreeState.h"
#include "UObject/Package.h"

#if CORTEXST_HAS_NODE_BINDINGS
namespace
{
/** A disposable tree Root/{A,B,C} driven through the public command handler. */
struct FDepthTree
{
	FCortexStateTreeCommandHandler Handler;
	FString AssetPath = CortexStateTreeTest::MakeAssetPath(TEXT("ST_TransitionDepth"));
	FCortexSTAssetContext Context;

	~FDepthTree()
	{
		CortexStateTreeTest::DeleteIfLoaded(AssetPath);
	}

	TSharedPtr<FJsonObject> Params() const
	{
		TSharedPtr<FJsonObject> Result = CortexStateTreeTest::Params();
		Result->SetStringField(TEXT("asset_path"), AssetPath);
		if (Context.StateTree != nullptr)
		{
			Result->SetObjectField(TEXT("expected_fingerprint"), CortexST::MakeFingerprint(Context.StateTree));
		}
		return Result;
	}

	bool Build(FAutomationTestBase& Test)
	{
		TSharedPtr<FJsonObject> Create = CortexStateTreeTest::Params();
		Create->SetStringField(TEXT("asset_path"), AssetPath);
		Create->SetStringField(TEXT("schema_class"), CortexStateTreeTest::GetTestSchemaClassPath());
		Create->SetStringField(TEXT("root_name"), TEXT("Root"));
		FCortexCommandResult Error;
		if (!Test.TestTrue(TEXT("asset is created"), Handler.Execute(TEXT("create_asset"), Create).bSuccess)
			|| !Test.TestTrue(TEXT("asset loads"), CortexST::LoadAssetContext(AssetPath, Context, Error)))
		{
			return false;
		}
		for (const TCHAR* Name : { TEXT("A"), TEXT("B"), TEXT("C") })
		{
			TSharedPtr<FJsonObject> State = Params();
			State->SetStringField(TEXT("name"), Name);
			State->SetStringField(TEXT("parent_state_path"), TEXT("Root"));
			if (!Test.TestTrue(TEXT("state is added"), Handler.Execute(TEXT("add_state"), State).bSuccess))
			{
				return false;
			}
		}
		return true;
	}

	/** Adds a node to a state (StatePath) or a transition (TransitionId); returns its id. */
	FString AddNode(FAutomationTestBase& Test, const TCHAR* Slot, const TCHAR* Class, const TCHAR* StatePath, const FString& TransitionId = FString())
	{
		TSharedPtr<FJsonObject> Add = Params();
		Add->SetStringField(TEXT("slot"), Slot);
		Add->SetStringField(TEXT("class"), Class);
		if (StatePath != nullptr)
		{
			Add->SetStringField(TEXT("state_path"), StatePath);
		}
		if (!TransitionId.IsEmpty())
		{
			Add->SetStringField(TEXT("transition_id"), TransitionId);
		}
		const FCortexCommandResult Result = Handler.Execute(TEXT("add_node"), Add);
		FString Id;
		if (Result.bSuccess)
		{
			Result.Data->TryGetStringField(TEXT("node_id"), Id);
		}
		Test.TestFalse(FString::Printf(TEXT("add_node %s succeeds (%s)"), Class, *Result.ErrorMessage), Id.IsEmpty());
		return Id;
	}

	/** add_transition from a state; Json holds every other param. */
	FCortexCommandResult Add(const TCHAR* SourcePath, const FString& Json)
	{
		TSharedPtr<FJsonObject> Request = Parse(Json);
		const TSharedPtr<FJsonObject> Base = Params();
		for (const auto& Entry : Base->Values)
		{
			Request->Values.Add(Entry.Key, Entry.Value);
		}
		Request->SetStringField(TEXT("source_state_path"), SourcePath);
		return Handler.Execute(TEXT("add_transition"), Request);
	}

	FCortexCommandResult Set(const FString& TransitionId, const FString& PropertiesJson)
	{
		TSharedPtr<FJsonObject> Request = Params();
		Request->SetStringField(TEXT("transition_id"), TransitionId);
		Request->SetObjectField(TEXT("properties"), Parse(PropertiesJson));
		return Handler.Execute(TEXT("set_transition_properties"), Request);
	}

	static TSharedPtr<FJsonObject> Parse(const FString& Json)
	{
		TSharedPtr<FJsonObject> Object;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		FJsonSerializer::Deserialize(Reader, Object);
		check(Object.IsValid());
		return Object;
	}

	UStateTreeState* State(const TCHAR* Path) const
	{
		TArray<FCortexSTStateRef> States;
		CortexST::CollectAllStates(Context, States);
		for (const FCortexSTStateRef& Ref : States)
		{
			if (Ref.Path == Path)
			{
				return Ref.State;
			}
		}
		return nullptr;
	}

	/** The dump_tree row of one transition. */
	TSharedPtr<FJsonObject> Dump(const FString& TransitionId)
	{
		TSharedPtr<FJsonObject> Request = Params();
		Request->SetBoolField(TEXT("include_nodes"), true);
		const FCortexCommandResult Result = Handler.Execute(TEXT("dump_tree"), Request);
		if (Result.bSuccess)
		{
			for (const TSharedPtr<FJsonValue>& StateValue : Result.Data->GetArrayField(TEXT("states")))
			{
				for (const TSharedPtr<FJsonValue>& Transition : StateValue->AsObject()->GetArrayField(TEXT("transitions")))
				{
					if (Transition->AsObject()->GetStringField(TEXT("id")) == TransitionId)
					{
						return Transition->AsObject();
					}
				}
			}
		}
		return MakeShared<FJsonObject>();
	}

	int32 TransitionCount(const TCHAR* Path) const
	{
		return State(Path)->Transitions.Num();
	}

	int32 BindingCount() const
	{
		return CortexSTCompat::GetEditorBindingCount(*Context.EditorData);
	}

	FCortexCommandResult Compile()
	{
		return Handler.Execute(TEXT("compile"), Params());
	}
};

FString DepthId(FAutomationTestBase& Test, const TCHAR* What, const FCortexCommandResult& Result)
{
	FString Id;
	if (Test.TestTrue(FString::Printf(TEXT("%s succeeds (%s)"), What, *Result.ErrorMessage), Result.bSuccess))
	{
		Result.Data->TryGetStringField(TEXT("transition_id"), Id);
	}
	return Id;
}

/** The call must be refused with Code and leave fingerprint, transitions, bindings and the dirty flag alone. */
void DepthRefused(
	FAutomationTestBase& Test,
	const TCHAR* What,
	FDepthTree& Tree,
	TFunctionRef<FCortexCommandResult()> Call,
	const FString& Code = CortexErrorCodes::InvalidField)
{
	UPackage* Package = Tree.Context.StateTree->GetOutermost();
	Package->SetDirtyFlag(false);
	FString Before;
	FString After;
	const auto Snapshot = [&Tree](FString& Out)
	{
		TSharedPtr<FJsonObject> Request = Tree.Params();
		Request->SetBoolField(TEXT("include_nodes"), true);
		const FCortexCommandResult Dump = Tree.Handler.Execute(TEXT("dump_tree"), Request);
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
		FJsonSerializer::Serialize(Dump.Data.ToSharedRef(), Writer);
	};
	Snapshot(Before);
	const FCortexCommandResult Result = Call();
	Snapshot(After);
	Test.TestFalse(FString::Printf(TEXT("%s is refused"), What), Result.bSuccess);
	Test.TestEqual(FString::Printf(TEXT("%s error code (%s)"), What, *Result.ErrorMessage), Result.ErrorCode, Code);
	Test.TestEqual(FString::Printf(TEXT("%s leaves the tree alone"), What), After, Before);
	Test.TestFalse(FString::Printf(TEXT("%s leaves the package clean"), What), Package->IsDirty());
}

FString DepthTargetKind(const TSharedPtr<FJsonObject>& Transition)
{
	const TSharedPtr<FJsonObject>* Target = nullptr;
	return Transition->TryGetObjectField(TEXT("target"), Target) ? (*Target)->GetStringField(TEXT("kind")) : FString();
}

TSharedPtr<FJsonObject> DepthObject(const TSharedPtr<FJsonObject>& Transition, const TCHAR* Field)
{
	const TSharedPtr<FJsonObject>* Object = nullptr;
	return Transition->TryGetObjectField(Field, Object) ? *Object : MakeShared<FJsonObject>();
}

const TCHAR* const DepthGotoB = TEXT(R"("target":{"kind":"goto","state_path":"Root/B"})");
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeTransitionDepthTargetsTest,
	"Cortex.StateTree.TransitionDepth.ConditionsAndTargets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeTransitionDepthTargetsTest::RunTest(const FString& Parameters)
{
	FDepthTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}

	const FCortexCommandResult Added = Tree.Add(TEXT("Root/A"),
		FString::Printf(TEXT(R"({"trigger":"OnTick",%s,"enabled":false,"priority":"High"})"), DepthGotoB));
	const FString Id = DepthId(*this, TEXT("OnTick add"), Added);
	if (Id.IsEmpty())
	{
		return false;
	}
	const FString Condition = Tree.AddNode(*this, TEXT("transition_condition"), TEXT("/Script/CortexStateTree.CortexSTTestNativeCondition"), nullptr, Id);
	TSharedPtr<FJsonObject> Row = Tree.Dump(Id);
	TestFalse(TEXT("enabled:false is stored by add_transition"), Row->GetBoolField(TEXT("enabled")));
	TestEqual(TEXT("priority round-trips"), Row->GetStringField(TEXT("priority")), FString(TEXT("High")));
	TestEqual(TEXT("the target kind"), DepthTargetKind(Row), FString(TEXT("goto")));
	TestEqual(TEXT("the resolved target path"), DepthObject(Row, TEXT("target"))->GetStringField(TEXT("state_path")), FString(TEXT("Root/B")));
	const TArray<TSharedPtr<FJsonValue>>* Conditions = nullptr;
	if (TestTrue(TEXT("conditions are listed"), Row->TryGetArrayField(TEXT("conditions"), Conditions) && Conditions->Num() == 1))
	{
		TestEqual(TEXT("the condition is listed by node id"), (*Conditions)[0]->AsObject()->GetStringField(TEXT("id")), Condition);
	}
	const FCortexCommandResult Enabled = Tree.Set(Id, TEXT(R"({"enabled":true})"));
	TestTrue(TEXT("enabled round-trips"), Enabled.bSuccess && Tree.Dump(Id)->GetBoolField(TEXT("enabled")));
	const TSharedPtr<FJsonObject>* Readback = nullptr;
	TestTrue(TEXT("the mutation reply carries the transition with its conditions"),
		Enabled.bSuccess && Enabled.Data->TryGetObjectField(TEXT("transition"), Readback)
		&& (*Readback)->GetArrayField(TEXT("conditions")).Num() == 1);

	// Non-goto kinds need no state selector. A has the next sibling B, and Root/A has the parent Root.
	TArray<FString> Kinds = { TEXT("succeeded"), TEXT("failed"), TEXT("next_state") };
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	Kinds.Add(TEXT("parent"));
#endif
	for (const FString& Kind : Kinds)
	{
		const FString KindId = DepthId(*this, *Kind, Tree.Add(TEXT("Root/A"),
			FString::Printf(TEXT(R"({"trigger":"OnTick","target":{"kind":"%s"}})"), *Kind)));
		TestEqual(*FString::Printf(TEXT("%s is reported"), *Kind), DepthTargetKind(Tree.Dump(KindId)), Kind);
	}
	const FCortexCommandResult Retargeted = Tree.Set(Id, TEXT(R"({"target":{"kind":"failed"}})"));
	TestTrue(TEXT("a goto target becomes a terminal one"), Retargeted.bSuccess && DepthTargetKind(Tree.Dump(Id)) == TEXT("failed"));
	TestTrue(TEXT("and back to goto"), Tree.Set(Id, TEXT(R"({"target":{"kind":"goto","state_path":"Root/C"}})")).bSuccess
		&& Tree.Dump(Id)->GetStringField(TEXT("target_state_path")) == TEXT("Root/C"));

	const FCortexCommandResult Validated = Tree.Handler.Execute(TEXT("validate_asset"), Tree.Params());
	TestTrue(TEXT("validate succeeds"), Validated.bSuccess);
	const FCortexCommandResult Compiled = Tree.Compile();
	TestTrue(FString::Printf(TEXT("the tree compiles (%s)"), *Compiled.ErrorMessage), Compiled.bSuccess && Tree.Context.StateTree->IsReadyToRun());

	const auto Refuse = [this, &Tree](const TCHAR* What, const TCHAR* Json)
	{
		DepthRefused(*this, What, Tree, [&Tree, Json]() { return Tree.Add(TEXT("Root/A"), Json); });
	};
	Refuse(TEXT("goto without a state"), TEXT(R"({"trigger":"OnTick","target":{"kind":"goto"}})"));
	Refuse(TEXT("succeeded with a state"), TEXT(R"({"trigger":"OnTick","target":{"kind":"succeeded","state_path":"Root/B"}})"));
	Refuse(TEXT("target and legacy target"), TEXT(R"({"trigger":"OnTick","target":{"kind":"failed"},"target_state_path":"Root/B"})"));
	Refuse(TEXT("no target at all"), TEXT(R"({"trigger":"OnTick"})"));
	Refuse(TEXT("unknown kind"), TEXT(R"({"trigger":"OnTick","target":{"kind":"sideways"}})"));
	Refuse(TEXT("completion to none"), TEXT(R"({"target":{"kind":"none"}})"));
	DepthRefused(*this, TEXT("unknown property"), Tree, [&Tree, &Id]() { return Tree.Set(Id, TEXT(R"({"priority":"Low","payload":1})")); });
	DepthRefused(*this, TEXT("a late failure keeps earlier fields unwritten"), Tree,
		[&Tree, &Id]() { return Tree.Set(Id, TEXT(R"({"priority":"Low","delay":{"duration":99}})")); });
	DepthRefused(*this, TEXT("a missing fingerprint"), Tree, [&Tree, &Id]()
	{
		TSharedPtr<FJsonObject> Request = CortexStateTreeTest::Params();
		Request->SetStringField(TEXT("asset_path"), Tree.AssetPath);
		Request->SetStringField(TEXT("transition_id"), Id);
		Request->SetObjectField(TEXT("properties"), FDepthTree::Parse(TEXT(R"({"priority":"Low"})")));
		return Tree.Handler.Execute(TEXT("set_transition_properties"), Request);
	}, TEXT("STALE_PRECONDITION"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeTransitionDepthDelayTest,
	"Cortex.StateTree.TransitionDepth.DelayAndReactivation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeTransitionDepthDelayTest::RunTest(const FString& Parameters)
{
	FDepthTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}
	const FString Id = DepthId(*this, TEXT("delayed add"), Tree.Add(TEXT("Root/A"),
		FString::Printf(TEXT(R"({"trigger":"OnTick",%s,"delay":{"duration":0.5}})"), DepthGotoB)));
	if (Id.IsEmpty())
	{
		return false;
	}
	TSharedPtr<FJsonObject> Delay = DepthObject(Tree.Dump(Id), TEXT("delay"));
	TestTrue(TEXT("a delay object enables the delay"), Delay->HasTypedField<EJson::Boolean>(TEXT("enabled")) && Delay->GetBoolField(TEXT("enabled")));
	TestEqual(TEXT("the duration is readable"), Delay->HasField(TEXT("duration")) ? Delay->GetNumberField(TEXT("duration")) : -1.0, 0.5);

	TestTrue(TEXT("variance is updated"), Tree.Set(Id, TEXT(R"({"delay":{"random_variance":0.25}})")).bSuccess);
	Delay = DepthObject(Tree.Dump(Id), TEXT("delay"));
	TestEqual(TEXT("the duration is kept"), Delay->GetNumberField(TEXT("duration")), 0.5);
	TestEqual(TEXT("the variance is stored"), Delay->GetNumberField(TEXT("random_variance")), 0.25);
	TestTrue(TEXT("the delayed tree compiles"), Tree.Compile().bSuccess);
	TestTrue(TEXT("the delay is disabled"), Tree.Set(Id, TEXT(R"({"delay":{"enabled":false}})")).bSuccess
		&& !DepthObject(Tree.Dump(Id), TEXT("delay"))->GetBoolField(TEXT("enabled")));

	TestTrue(TEXT("the delay is enabled again"), Tree.Set(Id, TEXT(R"({"delay":{"duration":2}})")).bSuccess);
	TestTrue(TEXT("switching to a completion trigger"), Tree.Set(Id, TEXT(R"({"trigger":"OnStateSucceeded"})")).bSuccess);
	TestFalse(TEXT("clears the delay as the editor does"), DepthObject(Tree.Dump(Id), TEXT("delay"))->GetBoolField(TEXT("enabled")));

	const auto RefuseSet = [this, &Tree, &Id](const TCHAR* What, const TCHAR* Json)
	{
		DepthRefused(*this, What, Tree, [&Tree, &Id, Json]() { return Tree.Set(Id, Json); });
	};
	RefuseSet(TEXT("delay on a completion transition"), TEXT(R"({"delay":{"duration":1}})"));
	RefuseSet(TEXT("negative duration"), TEXT(R"({"trigger":"OnTick","delay":{"duration":-1}})"));
	RefuseSet(TEXT("text duration"), TEXT(R"({"trigger":"OnTick","delay":{"duration":"1"}})"));
	RefuseSet(TEXT("unknown delay field"), TEXT(R"({"trigger":"OnTick","delay":{"seconds":1}})"));

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	TestTrue(TEXT("reactivation is set"), Tree.Set(Id, TEXT(R"({"reactivate_target_state":"ForceChanged"})")).bSuccess);
	FString Reactivation;
	Tree.Dump(Id)->TryGetStringField(TEXT("reactivate_target_state"), Reactivation);
	TestEqual(TEXT("reactivation reads back"), Reactivation, FString(TEXT("ForceChanged")));
	RefuseSet(TEXT("unknown reactivation"), TEXT(R"({"reactivate_target_state":"always"})"));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeTransitionDepthEventTest,
	"Cortex.StateTree.TransitionDepth.RequiredEvent",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeTransitionDepthEventTest::RunTest(const FString& Parameters)
{
	FDepthTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}
	const FString Id = DepthId(*this, TEXT("event add"), Tree.Add(TEXT("Root/A"), FString::Printf(
		TEXT(R"({"trigger":"OnEvent",%s,"required_event":{"payload_struct":"/Script/CoreUObject.Vector","consume_on_select":false}})"), DepthGotoB)));
	if (Id.IsEmpty())
	{
		return false;
	}
	const TSharedPtr<FJsonObject> Event = DepthObject(Tree.Dump(Id), TEXT("required_event"));
	FString Payload;
	Event->TryGetStringField(TEXT("payload_struct"), Payload);
	TestEqual(TEXT("the payload struct reads back"), Payload, FString(TEXT("/Script/CoreUObject.Vector")));
	bool bConsume = true;
	Event->TryGetBoolField(TEXT("consume_on_select"), bConsume);
	TestFalse(TEXT("the consume flag reads back"), bConsume);
	const FCortexCommandResult Compiled = Tree.Compile();
	TestTrue(FString::Printf(TEXT("the event tree compiles (%s)"), *Compiled.ErrorMessage), Compiled.bSuccess && Tree.Context.StateTree->IsReadyToRun());

	DepthRefused(*this, TEXT("unknown payload struct"), Tree,
		[&Tree, &Id]() { return Tree.Set(Id, TEXT(R"({"required_event":{"payload_struct":"/Script/CoreUObject.NoSuchStruct"}})")); });
	DepthRefused(*this, TEXT("event without tag or payload"), Tree,
		[&Tree, &Id]() { return Tree.Set(Id, TEXT(R"({"required_event":{"payload_struct":""}})")); });
	DepthRefused(*this, TEXT("required_event on OnTick"), Tree, [&Tree]() { return Tree.Add(TEXT("Root/A"),
		FString::Printf(TEXT(R"({"trigger":"OnTick",%s,"required_event":{"consume_on_select":true}})"), DepthGotoB)); });

	// A condition reading the event payload must survive: replacing the payload struct or leaving OnEvent would orphan it.
	const FString Condition = Tree.AddNode(*this, TEXT("transition_condition"), TEXT("/Script/StateTreeModule.StateTreeCompareFloatCondition"), nullptr, Id);
	FGuid ConditionId;
	FGuid::Parse(Condition, ConditionId);
	const FStateTreeTransition& Transition = Tree.State(TEXT("Root/A"))->Transitions[0];
	FPropertyBindingPath Source(Transition.GetEventID());
	FPropertyBindingPath Target(ConditionId);
	FPropertyBindingDataView EventView;
	if (!TestTrue(TEXT("paths parse"), Source.FromString(TEXT("Payload.X")) && Target.FromString(TEXT("Left")))
		|| !TestTrue(TEXT("the event is bindable"), Tree.Context.EditorData->GetBindingDataViewByID(Transition.GetEventID(), EventView))
		|| !TestTrue(TEXT("the payload path resolves"), Source.UpdateSegmentsFromValue(EventView)))
	{
		return false;
	}
	Tree.Context.EditorData->EditorBindings.AddStateTreeBinding(FStateTreePropertyPathBinding(Source, Target, false));
	TestTrue(TEXT("the bound tree compiles"), Tree.Compile().bSuccess);
	DepthRefused(*this, TEXT("payload struct swap under a binding"), Tree,
		[&Tree, &Id]() { return Tree.Set(Id, TEXT(R"({"required_event":{"payload_struct":"/Script/CoreUObject.Rotator"}})")); },
		CortexErrorCodes::InvalidOperation);
	DepthRefused(*this, TEXT("leaving OnEvent under a binding"), Tree,
		[&Tree, &Id]() { return Tree.Set(Id, TEXT(R"({"trigger":"OnTick"})")); },
		CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("the binding is kept"), Tree.BindingCount(), 1);
	TestTrue(TEXT("an unrelated edit still works"), Tree.Set(Id, TEXT(R"({"priority":"Low"})")).bSuccess);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeTransitionDepthDelegateTest,
	"Cortex.StateTree.TransitionDepth.DelegateFires",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeTransitionDepthDelegateTest::RunTest(const FString& Parameters)
{
	FDepthTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}
	const FString Broadcaster = Tree.AddNode(*this, TEXT("task"), TEXT("/Script/CortexStateTree.CortexSTTestBroadcastTask"), TEXT("Root/A"));
	Tree.AddNode(*this, TEXT("task"), TEXT("/Script/CortexStateTree.CortexSTTestBroadcastTask"), TEXT("Root/B"));
	const FString Listener = FString::Printf(TEXT(R"("delegate":{"kind":"node","node_id":"%s","property_path":"Fired"})"), *Broadcaster);
	const FString OnDelegate = FString::Printf(TEXT(R"({"trigger":"OnDelegate",%s})"), DepthGotoB);

	DepthRefused(*this, TEXT("OnDelegate without a listener"), Tree, [&Tree, &OnDelegate]() { return Tree.Add(TEXT("Root/A"), OnDelegate); });
	DepthRefused(*this, TEXT("a listener on OnTick"), Tree, [&Tree, &Listener]() { return Tree.Add(TEXT("Root/A"),
		FString::Printf(TEXT(R"({"trigger":"OnTick",%s,%s})"), DepthGotoB, *Listener)); });
	// The source is refused after the transition was written: the add must be taken back.
	DepthRefused(*this, TEXT("a listener that is no dispatcher"), Tree, [&Tree]() { return Tree.Add(TEXT("Root/A"),
		FString::Printf(TEXT(R"({"trigger":"OnDelegate",%s,"delegate":{"kind":"node","node_id":"%s","property_path":"Fired"}})"),
			DepthGotoB, *FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphens))); }, CortexErrorCodes::NodeNotFound);

	const FString Id = DepthId(*this, TEXT("OnDelegate add"), Tree.Add(TEXT("Root/A"),
		FString::Printf(TEXT(R"({"trigger":"OnDelegate",%s,%s})"), DepthGotoB, *Listener)));
	if (Id.IsEmpty())
	{
		return false;
	}
	TestEqual(TEXT("one listener binding"), Tree.BindingCount(), 1);
	FString SourcePath;
	DepthObject(Tree.Dump(Id), TEXT("delegate"))->TryGetStringField(TEXT("source_path"), SourcePath);
	TestEqual(TEXT("the listener reads back"), SourcePath, FString(TEXT("Fired")));
	TestTrue(TEXT("an edit keeps the stored listener"), Tree.Set(Id, TEXT(R"({"trigger":"OnDelegate","priority":"High"})")).bSuccess);
	TestTrue(TEXT("a new listener replaces it"), Tree.Set(Id, FString::Printf(TEXT("{%s}"), *Listener)).bSuccess && Tree.BindingCount() == 1);

	const FCortexCommandResult Compiled = Tree.Compile();
	if (!TestTrue(FString::Printf(TEXT("the delegate tree compiles (%s)"), *Compiled.ErrorMessage), Compiled.bSuccess && Tree.Context.StateTree->IsReadyToRun()))
	{
		return false;
	}
	FStateTreeInstanceData InstanceData;
	FStateTreeExecutionContext Execution(*GetTransientPackage(), *Tree.Context.StateTree, InstanceData);
	Execution.Start();
	TestTrue(TEXT("execution starts in A"), Execution.GetActiveStateNames().Contains(FName(TEXT("A"))));
	Execution.Tick(0.1f);
	Execution.Tick(0.1f);
	TestTrue(TEXT("the broadcast takes the transition to B"), Execution.GetActiveStateNames().Contains(FName(TEXT("B"))));
	Execution.Stop();

	TestTrue(TEXT("leaving OnDelegate keeps the stored listener"), Tree.Set(Id, TEXT(R"({"trigger":"OnTick"})")).bSuccess && Tree.BindingCount() == 1);
	TestTrue(TEXT("the tree still compiles with it"), Tree.Compile().bSuccess);

	TSharedPtr<FJsonObject> Unknown = Tree.Params();
	Unknown->SetStringField(TEXT("transition_id"), Id);
	TestTrue(TEXT("the transition is removed"), Tree.Handler.Execute(TEXT("remove_transition"), Unknown).bSuccess);
	TestEqual(TEXT("its listener binding goes with it"), Tree.BindingCount(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeTransitionDepthPayloadTest,
	"Cortex.StateTree.TransitionDepth.Payloads",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeTransitionDepthPayloadTest::RunTest(const FString& Parameters)
{
	FDepthTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}
	const FString Id = DepthId(*this, TEXT("add"), Tree.Add(TEXT("Root/A"), FString::Printf(TEXT(R"({"trigger":"OnTick",%s})"), DepthGotoB)));
#if UE_VERSION_OLDER_THAN(5, 9, 0)
	DepthRefused(*this, TEXT("payloads before 5.9"), Tree,
		[&Tree, &Id]() { return Tree.Set(Id, TEXT(R"({"payloads":[]})")); }, CortexErrorCodes::NotAvailable);
#else
	// The only payload structs in the engine are its test suite's; enable the StateTreeTestSuite module to exercise them.
	const TCHAR* const PayloadStruct = TEXT("/Script/StateTreeTestSuite.TestPayload_Int");
	if (CortexST::FindNodeStruct(PayloadStruct) == nullptr)
	{
		AddInfo(TEXT("skipped: StateTreeTestSuite payload structs are not loaded"));
		return true;
	}
	const FString Payloads = FString::Printf(TEXT(R"({"payloads":[{"struct":"%s","data":{"Value":7}}]})"), PayloadStruct);
	TestTrue(TEXT("payloads are set"), Tree.Set(Id, Payloads).bSuccess);
	const TArray<TSharedPtr<FJsonValue>>* Read = nullptr;
	const TSharedPtr<FJsonObject> Row = Tree.Dump(Id);
	if (TestTrue(TEXT("one payload reads back"), Row->TryGetArrayField(TEXT("payloads"), Read) && Read->Num() == 1))
	{
		TestEqual(TEXT("its value"), (*Read)[0]->AsObject()->GetObjectField(TEXT("data"))->GetNumberField(TEXT("Value")), 7.0);
	}
	const FCortexCommandResult Compiled = Tree.Compile();
	TestTrue(FString::Printf(TEXT("the payload tree compiles (%s)"), *Compiled.ErrorMessage), Compiled.bSuccess);

	const auto Refuse = [this, &Tree, &Id](const TCHAR* What, const FString& Json)
	{
		DepthRefused(*this, What, Tree, [&Tree, &Id, &Json]() { return Tree.Set(Id, Json); });
	};
	Refuse(TEXT("a struct that is no payload"), TEXT(R"({"payloads":[{"struct":"/Script/CoreUObject.Vector"}]})"));
	Refuse(TEXT("unknown data field"), FString::Printf(TEXT(R"({"payloads":[{"struct":"%s","data":{"Nope":1}}]})"), PayloadStruct));
	Refuse(TEXT("duplicate struct"), FString::Printf(TEXT(R"({"payloads":[{"struct":"%s"},{"struct":"%s"}]})"), PayloadStruct, PayloadStruct));
	Refuse(TEXT("instanced object payload"), TEXT(R"({"payloads":[{"struct":"/Script/StateTreeTestSuite.TestPayload_Instanced"}]})"));
	TestTrue(TEXT("an empty array clears"), Tree.Set(Id, TEXT(R"({"payloads":[]})")).bSuccess
		&& Tree.State(TEXT("Root/A"))->Transitions[0].Payloads.IsEmpty());
#endif
	return true;
}
#endif
