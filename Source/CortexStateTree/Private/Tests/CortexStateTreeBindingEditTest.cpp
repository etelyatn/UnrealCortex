#include "Misc/AutomationTest.h"
#include "CortexSTCompat.h"
#include "CortexSTNodeLocator.h"
#include "CortexSTTypes.h"
#include "CortexStateTreeCommandHandler.h"
#include "CortexStateTreeMigrationFixture.h"
#include "Components/SceneComponent.h"
#include "Conditions/StateTreeCommonConditions.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "GameFramework/Actor.h"
#include "StateTree.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeExecutionContext.h"
#include "StateTreeState.h"
#include "UObject/Package.h"

#if CORTEXST_HAS_NODE_BINDINGS
namespace
{
const TCHAR* BindTaskPath = TEXT("/Script/CortexStateTree.CortexSTTestNativeTask");
const TCHAR* BindDelegateTaskPath = TEXT("/Script/CortexStateTree.CortexSTTestDelegateTask");

FString BindGuid(const FGuid& Guid)
{
	return Guid.ToString(EGuidFormats::DigitsWithHyphens);
}

TSharedPtr<FJsonObject> BindNodeSource(const FGuid& NodeId, const TCHAR* Path)
{
	TSharedPtr<FJsonObject> Source = MakeShared<FJsonObject>();
	Source->SetStringField(TEXT("kind"), TEXT("node"));
	Source->SetStringField(TEXT("node_id"), BindGuid(NodeId));
	Source->SetStringField(TEXT("property_path"), Path);
	return Source;
}

TSharedPtr<FJsonObject> BindSource(const TCHAR* Kind, const TCHAR* Path)
{
	TSharedPtr<FJsonObject> Source = MakeShared<FJsonObject>();
	Source->SetStringField(TEXT("kind"), Kind);
	Source->SetStringField(TEXT("property_path"), Path);
	return Source;
}

TSharedPtr<FJsonObject> BindContextSource(const TCHAR* ContextName, const TCHAR* Path)
{
	TSharedPtr<FJsonObject> Source = BindSource(TEXT("context"), Path);
	Source->SetStringField(TEXT("context_name"), ContextName);
	return Source;
}

TSharedPtr<FJsonObject> BindTarget(const FGuid& NodeId, const TCHAR* Path)
{
	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	Target->SetStringField(TEXT("node_id"), BindGuid(NodeId));
	Target->SetStringField(TEXT("property_path"), Path);
	return Target;
}

/** A disposable tree Root/{A,B}, driven through the public command handler. */
struct FBindTree
{
	FCortexStateTreeCommandHandler Handler;
	FString Folder = FString::Printf(TEXT("/Game/Temp/CortexIssue449_%s"), *CortexStateTreeTest::MakeSuffix());
	FString AssetPath = Folder / TEXT("ST_Binding");
	FCortexSTAssetContext Context;

	~FBindTree()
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

	bool Build(FAutomationTestBase& Test, const FString& SchemaPath = CortexStateTreeTest::GetTestSchemaClassPath())
	{
		TSharedPtr<FJsonObject> Create = CortexStateTreeTest::Params();
		Create->SetStringField(TEXT("asset_path"), AssetPath);
		Create->SetStringField(TEXT("schema_class"), SchemaPath);
		Create->SetStringField(TEXT("root_name"), TEXT("Root"));
		FCortexCommandResult Error;
		if (!Test.TestTrue(TEXT("asset is created"), Handler.Execute(TEXT("create_asset"), Create).bSuccess)
			|| !Test.TestTrue(TEXT("asset loads"), CortexST::LoadAssetContext(AssetPath, Context, Error)))
		{
			return false;
		}
		for (const TCHAR* Name : { TEXT("A"), TEXT("B") })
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

	FGuid AddNode(FAutomationTestBase& Test, const TCHAR* Slot, const TCHAR* Class, const TCHAR* StatePath, const TCHAR* Name)
	{
		TSharedPtr<FJsonObject> Add = Params();
		Add->SetStringField(TEXT("slot"), Slot);
		Add->SetStringField(TEXT("class"), Class);
		if (StatePath != nullptr)
		{
			Add->SetStringField(TEXT("state_path"), StatePath);
		}
		Add->SetStringField(TEXT("name"), Name);
		const FCortexCommandResult Result = Handler.Execute(TEXT("add_node"), Add);
		FGuid Id;
		FString IdText;
		if (Result.bSuccess && Result.Data->TryGetStringField(TEXT("node_id"), IdText))
		{
			FGuid::Parse(IdText, Id);
		}
		Test.TestTrue(FString::Printf(TEXT("add_node %s succeeds (%s)"), Name, *Result.ErrorMessage), Id.IsValid());
		return Id;
	}

	FStateTreeEditorNode* Node(const FGuid& Id) const
	{
		FCortexSTNodeLocation Location;
		CortexST::FindEditorNode(Context, Id, Location);
		return Location.Node;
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

	FCortexCommandResult Bind(const TSharedPtr<FJsonObject>& Target, const TSharedPtr<FJsonObject>& Source, const bool bDryRun = false)
	{
		TSharedPtr<FJsonObject> Request = Params();
		Request->SetObjectField(TEXT("target"), Target);
		Request->SetObjectField(TEXT("source"), Source);
		if (bDryRun)
		{
			Request->SetBoolField(TEXT("dry_run"), true);
		}
		return Handler.Execute(TEXT("add_binding"), Request);
	}

	FCortexCommandResult Unbind(const FString& BindingId)
	{
		TSharedPtr<FJsonObject> Request = Params();
		Request->SetStringField(TEXT("binding_id"), BindingId);
		return Handler.Execute(TEXT("remove_binding"), Request);
	}

	FCortexCommandResult Compile()
	{
		return Handler.Execute(TEXT("compile"), Params());
	}

	int32 BindingCount() const
	{
		return CortexSTCompat::GetEditorBindingCount(*Context.EditorData);
	}

	FString Fingerprint() const
	{
		FString Text;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Text);
		FJsonSerializer::Serialize(CortexST::MakeFingerprint(Context.StateTree).ToSharedRef(), Writer);
		return Text;
	}
};

/** The bound call must succeed; returns its binding_id. */
FString BindOk(FAutomationTestBase& Test, const TCHAR* What, const FCortexCommandResult& Result)
{
	FString Id;
	if (Test.TestTrue(FString::Printf(TEXT("%s: add_binding succeeds (%s)"), What, *Result.ErrorMessage), Result.bSuccess))
	{
		Test.TestTrue(FString::Printf(TEXT("%s: binding_id is reported"), What), Result.Data->TryGetStringField(TEXT("binding_id"), Id) && !Id.IsEmpty());
		Test.TestTrue(FString::Printf(TEXT("%s: applied"), What), Result.Data->GetBoolField(TEXT("applied")));
	}
	return Id;
}

void BindRefused(FAutomationTestBase& Test, const TCHAR* What, const FCortexCommandResult& Result, const FString& Code, const TCHAR* Side = nullptr)
{
	Test.TestFalse(FString::Printf(TEXT("%s: refused"), What), Result.bSuccess);
	Test.TestEqual(FString::Printf(TEXT("%s: error code (%s)"), What, *Result.ErrorMessage), Result.ErrorCode, Code);
	if (Side != nullptr)
	{
		FString Actual;
		Test.TestTrue(FString::Printf(TEXT("%s: diagnostics name the side"), What),
			Result.ErrorDetails.IsValid() && Result.ErrorDetails->TryGetStringField(TEXT("side"), Actual) && Actual == Side);
	}
}

TArray<int32> BindRun(FBindTree& Tree, const FName ContextName, const FStateTreeDataView ContextData, UObject& Owner)
{
	CortexSTTest::GetEnterSink().Reset();
	FStateTreeInstanceData InstanceData;
	FStateTreeExecutionContext ExecutionContext(Owner, *Tree.Context.StateTree, InstanceData);
	if (!ContextName.IsNone())
	{
		ExecutionContext.SetContextDataByName(ContextName, ContextData);
	}
	ExecutionContext.Start();
	ExecutionContext.Stop();
	TArray<int32> Values;
	for (const FCortexSTTestEnterRecord& Record : CortexSTTest::GetEnterSink())
	{
		Values.Add(Record.Value);
	}
	return Values;
}

/** The first stored target path of get_node_bindings for one node, keyed "target_path" -> "source_path:kind:binding_id". */
TMap<FString, FString> BindReadTargets(FAutomationTestBase& Test, FCortexStateTreeCommandHandler& Handler, const FString& AssetPath, const FGuid& NodeId)
{
	TSharedPtr<FJsonObject> Request = CortexStateTreeTest::Params();
	Request->SetStringField(TEXT("asset_path"), AssetPath);
	Request->SetStringField(TEXT("node_id"), BindGuid(NodeId));
	const FCortexCommandResult Result = Handler.Execute(TEXT("get_node_bindings"), Request);
	TMap<FString, FString> Targets;
	if (!Test.TestTrue(TEXT("get_node_bindings succeeds"), Result.bSuccess))
	{
		return Targets;
	}
	for (const TSharedPtr<FJsonValue>& NodeValue : Result.Data->GetArrayField(TEXT("nodes")))
	{
		for (const TSharedPtr<FJsonValue>& Value : NodeValue->AsObject()->GetArrayField(TEXT("as_target")))
		{
			const TSharedPtr<FJsonObject> Binding = Value->AsObject();
			FString BindingId;
			FString Kind;
			Binding->TryGetStringField(TEXT("binding_id"), BindingId);
			Binding->TryGetStringField(TEXT("kind"), Kind);
			Targets.Add(
				Binding->GetObjectField(TEXT("target"))->GetStringField(TEXT("path")),
				FString::Printf(TEXT("%s|%s|%s"), *Binding->GetObjectField(TEXT("source"))->GetStringField(TEXT("path")), *Kind, *BindingId));
		}
	}
	return Targets;
}
}
#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeBindingContextTest,
	"Cortex.StateTree.Binding.Context",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeBindingContextTest::RunTest(const FString& Parameters)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	FCortexStateTreeCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = CortexStateTreeTest::Params();
	Params->SetStringField(TEXT("asset_path"), TEXT("/Game/Temp/NotUsed"));
	TestEqual(TEXT("older engines report NOT_AVAILABLE"), Handler.Execute(TEXT("add_binding"), Params).ErrorCode, CortexErrorCodes::NotAvailable);
	TestEqual(TEXT("older engines report NOT_AVAILABLE"), Handler.Execute(TEXT("remove_binding"), Params).ErrorCode, CortexErrorCodes::NotAvailable);
	return true;
#else
	FBindTree Tree;
	if (!Tree.Build(*this, TEXT("/Script/GameplayStateTreeModule.StateTreeComponentSchema")))
	{
		return false;
	}
	const FGuid Task = Tree.AddNode(*this, TEXT("task"), BindTaskPath, TEXT("Root/A"), TEXT("Task"));
	if (!Task.IsValid())
	{
		return false;
	}

	const FString CountId = BindOk(*this, TEXT("actor property"), Tree.Bind(BindTarget(Task, TEXT("Count")), BindContextSource(TEXT("Actor"), TEXT("InputPriority"))));
	// context_name may be omitted when the schema declares exactly one context struct.
	BindOk(*this, TEXT("component property"), Tree.Bind(BindTarget(Task, TEXT("Offset")), BindSource(TEXT("context"), TEXT("RootComponent.RelativeLocation"))));
	const FCortexCommandResult Compiled = Tree.Compile();
	TestTrue(FString::Printf(TEXT("the bound tree compiles (%s)"), *Compiled.ErrorMessage), Compiled.bSuccess && Tree.Context.StateTree->IsReadyToRun());

	const TMap<FString, FString> Targets = BindReadTargets(*this, Tree.Handler, Tree.AssetPath, Task);
	TestEqual(TEXT("readback of the actor binding"), Targets.FindRef(TEXT("Count")), FString::Printf(TEXT("InputPriority|context|%s"), *CountId));
	TestTrue(TEXT("readback of the component binding"), Targets.FindRef(TEXT("Offset")).StartsWith(TEXT("RootComponent.RelativeLocation|context|")));

	TSharedPtr<FJsonObject> Dump = CortexStateTreeTest::Params();
	Dump->SetStringField(TEXT("asset_path"), Tree.AssetPath);
	Dump->SetBoolField(TEXT("include_nodes"), true);
	const FCortexCommandResult Dumped = Tree.Handler.Execute(TEXT("dump_tree"), Dump);
	const TArray<TSharedPtr<FJsonValue>>* Listed = nullptr;
	if (TestTrue(TEXT("dump_tree lists bindings"), Dumped.bSuccess && Dumped.Data->TryGetArrayField(TEXT("bindings"), Listed)))
	{
		TestTrue(TEXT("dump_tree names the actor binding"), Listed->ContainsByPredicate([&CountId](const TSharedPtr<FJsonValue>& Value)
		{
			return Value->AsObject()->GetStringField(TEXT("binding_id")) == CountId;
		}));
	}

	// Runtime: the task reads whatever the context actor holds when it is entered.
	AActor* Actor = NewObject<AActor>(GetTransientPackage());
	Actor->SetRootComponent(NewObject<USceneComponent>(Actor));
	for (const int32 Priority : { 3, 11 })
	{
		Actor->InputPriority = Priority;
		const TArray<int32> Seen = BindRun(Tree, TEXT("Actor"), FStateTreeDataView(Actor), *Actor);
		TestTrue(FString::Printf(TEXT("the task receives the actor's value %d"), Priority), Seen.Num() > 0 && Seen[0] == Priority);
	}
	Actor->MarkAsGarbage();
	return true;
#endif
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeBindingSourcesTest,
	"Cortex.StateTree.Binding.Sources",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeBindingSourcesTest::RunTest(const FString& Parameters)
{
#if CORTEXST_HAS_NODE_BINDINGS
	FBindTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}
	const FGuid First = Tree.AddNode(*this, TEXT("task"), BindTaskPath, TEXT("Root/A"), TEXT("First"));
	const FGuid Second = Tree.AddNode(*this, TEXT("task"), BindTaskPath, TEXT("Root/A"), TEXT("Second"));
	const FGuid Condition = Tree.AddNode(*this, TEXT("enter_condition"), TEXT("/Script/StateTreeModule.StateTreeCompareEnumCondition"), TEXT("Root/B"), TEXT("IsStatus"));
	if (!First.IsValid() || !Second.IsValid() || !Condition.IsValid())
	{
		return false;
	}
	FInstancedPropertyBag& RootBag = const_cast<FInstancedPropertyBag&>(Tree.Context.EditorData->GetRootParametersPropertyBag());
	RootBag.AddProperty(TEXT("RootText"), EPropertyBagPropertyType::String);
	RootBag.AddProperty(TEXT("Status"), EPropertyBagPropertyType::Enum, StaticEnum<EStateTreeRunStatus>());
	Tree.State(TEXT("Root"))->Parameters.Parameters.AddProperty(TEXT("RootFlag"), EPropertyBagPropertyType::Bool);

	const FString Before = Tree.Fingerprint();
	const FCortexCommandResult Planned = Tree.Bind(BindTarget(Second, TEXT("Count")), BindNodeSource(First, TEXT("ResultOut")), /*bDryRun=*/true);
	if (TestTrue(FString::Printf(TEXT("dry run succeeds (%s)"), *Planned.ErrorMessage), Planned.bSuccess))
	{
		TestFalse(TEXT("dry run applies nothing"), Planned.Data->GetBoolField(TEXT("applied")));
		TestEqual(TEXT("dry run reports the source path"), Planned.Data->GetStringField(TEXT("source_path")), FString(TEXT("ResultOut")));
		TestEqual(TEXT("dry run reports the target path"), Planned.Data->GetStringField(TEXT("target_path")), FString(TEXT("Count")));
		TestTrue(TEXT("dry run reports the binding object"), Planned.Data->GetObjectField(TEXT("binding"))->GetObjectField(TEXT("source"))->GetBoolField(TEXT("resolved")));
		TestFalse(TEXT("binding never reallocates instance data"), Planned.Data->GetBoolField(TEXT("instance_data_reallocation")));
	}
	TestEqual(TEXT("dry run changes nothing"), Tree.Fingerprint(), Before);
	TestEqual(TEXT("dry run stores no binding"), Tree.BindingCount(), 0);

	const FString NodeId = BindOk(*this, TEXT("node output"), Tree.Bind(BindTarget(Second, TEXT("Count")), BindNodeSource(First, TEXT("ResultOut"))));
	TSharedPtr<FJsonObject> StateSource = BindSource(TEXT("state_parameter"), TEXT("RootFlag"));
	StateSource->SetStringField(TEXT("state_path"), TEXT("Root"));
	BindOk(*this, TEXT("state parameter"), Tree.Bind(BindTarget(Second, TEXT("bFlag")), StateSource));
	BindOk(*this, TEXT("tree parameter"), Tree.Bind(BindTarget(Second, TEXT("Label")), BindSource(TEXT("tree_parameter"), TEXT("RootText"))));
	BindOk(*this, TEXT("enum parameter"), Tree.Bind(BindTarget(Condition, TEXT("Left")), BindSource(TEXT("tree_parameter"), TEXT("Status"))));
	const FStateTreeEditorNode* EnumNode = Tree.Node(Condition);
	TestTrue(TEXT("the enum condition takes the bound enum type (engine binding hook)"),
		EnumNode != nullptr && EnumNode->Instance.Get<FStateTreeCompareEnumConditionInstanceData>().Left.Enum == StaticEnum<EStateTreeRunStatus>());
	TestEqual(TEXT("four bindings are stored"), Tree.BindingCount(), 4);

	// Binding a bound target replaces the binding, as the editor does; its identity (the target) stays.
	const FCortexCommandResult Replaced = Tree.Bind(BindTarget(Second, TEXT("Count")), BindNodeSource(First, TEXT("Count")));
	if (TestTrue(FString::Printf(TEXT("rebinding succeeds (%s)"), *Replaced.ErrorMessage), Replaced.bSuccess))
	{
		TestEqual(TEXT("the id names the target"), Replaced.Data->GetStringField(TEXT("binding_id")), NodeId);
		TestTrue(TEXT("the replaced binding is reported"), Replaced.Data->HasTypedField<EJson::Object>(TEXT("replaced_binding")));
		TestEqual(TEXT("no binding is added"), Tree.BindingCount(), 4);
	}

	const TMap<FString, FString> Targets = BindReadTargets(*this, Tree.Handler, Tree.AssetPath, Second);
	TestEqual(TEXT("node source readback"), Targets.FindRef(TEXT("Count")), FString::Printf(TEXT("Count|node|%s"), *NodeId));
	TestTrue(TEXT("state parameter readback"), Targets.FindRef(TEXT("bFlag")).StartsWith(TEXT("RootFlag|state_parameter|")));
	TestTrue(TEXT("tree parameter readback"), Targets.FindRef(TEXT("Label")).StartsWith(TEXT("RootText|tree_parameter|")));

	const FCortexCommandResult Compiled = Tree.Compile();
	TestTrue(FString::Printf(TEXT("the bound tree compiles (%s)"), *Compiled.ErrorMessage), Compiled.bSuccess && Tree.Context.StateTree->IsReadyToRun());

	// The hook's instance change is part of the same undo step as the binding.
	BindOk(*this, TEXT("enum rebind"), Tree.Bind(BindTarget(Condition, TEXT("Right")), BindSource(TEXT("tree_parameter"), TEXT("Status"))));
	const FString EnumId = FString::Printf(TEXT("%s:Left"), *BindGuid(Condition));
	TestTrue(TEXT("the enum binding is removed"), Tree.Unbind(EnumId).bSuccess);
	EnumNode = Tree.Node(Condition);
	TestTrue(TEXT("removal resets the enum type"),
		EnumNode != nullptr && EnumNode->Instance.Get<FStateTreeCompareEnumConditionInstanceData>().Left.Enum == nullptr);
	TestTrue(TEXT("removal is one undo step"), GEditor->UndoTransaction());
	EnumNode = Tree.Node(Condition);
	TestTrue(TEXT("undo restores the enum type with the binding"),
		EnumNode != nullptr && EnumNode->Instance.Get<FStateTreeCompareEnumConditionInstanceData>().Left.Enum == StaticEnum<EStateTreeRunStatus>());
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeBindingRefusalsTest,
	"Cortex.StateTree.Binding.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeBindingRefusalsTest::RunTest(const FString& Parameters)
{
#if CORTEXST_HAS_NODE_BINDINGS
	FBindTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}
	const FGuid First = Tree.AddNode(*this, TEXT("task"), BindTaskPath, TEXT("Root/A"), TEXT("First"));
	const FGuid Second = Tree.AddNode(*this, TEXT("task"), BindTaskPath, TEXT("Root/A"), TEXT("Second"));
	if (!First.IsValid() || !Second.IsValid())
	{
		return false;
	}
	const FString Before = Tree.Fingerprint();
	const bool bDirtyBefore = Tree.Context.StateTree->GetOutermost()->IsDirty();

	BindRefused(*this, TEXT("unknown source property"), Tree.Bind(BindTarget(Second, TEXT("Count")), BindNodeSource(First, TEXT("Nope"))), CortexErrorCodes::InvalidPropertyPath, TEXT("source"));
	BindRefused(*this, TEXT("unknown target property"), Tree.Bind(BindTarget(Second, TEXT("Nope")), BindNodeSource(First, TEXT("ResultOut"))), CortexErrorCodes::InvalidPropertyPath, TEXT("target"));
	BindRefused(*this, TEXT("malformed path"), Tree.Bind(BindTarget(Second, TEXT("Values[")), BindNodeSource(First, TEXT("ResultOut"))), CortexErrorCodes::InvalidPropertyPath, TEXT("target"));
	BindRefused(*this, TEXT("type mismatch"), Tree.Bind(BindTarget(Second, TEXT("Label")), BindNodeSource(First, TEXT("Offset"))), CortexErrorCodes::TypeMismatch);
	BindRefused(*this, TEXT("output target"), Tree.Bind(BindTarget(Second, TEXT("ResultOut")), BindNodeSource(First, TEXT("ResultOut"))), CortexErrorCodes::InvalidOperation);
	BindRefused(*this, TEXT("source entered later"), Tree.Bind(BindTarget(First, TEXT("Count")), BindNodeSource(Second, TEXT("ResultOut"))), CortexErrorCodes::InvalidOperation, TEXT("source"));
	BindRefused(*this, TEXT("unknown source node"), Tree.Bind(BindTarget(Second, TEXT("Count")), BindNodeSource(FGuid::NewGuid(), TEXT("ResultOut"))), CortexErrorCodes::NodeNotFound);
	BindRefused(*this, TEXT("unknown context"), Tree.Bind(BindTarget(Second, TEXT("Count")), BindContextSource(TEXT("Actor"), TEXT("InputPriority"))), CortexErrorCodes::InvalidPropertyPath, TEXT("source"));
	BindRefused(*this, TEXT("unknown tree parameter"), Tree.Bind(BindTarget(Second, TEXT("Count")), BindSource(TEXT("tree_parameter"), TEXT("Nope"))), CortexErrorCodes::InvalidPropertyPath, TEXT("source"));
	BindRefused(*this, TEXT("state parameter without a state"), Tree.Bind(BindTarget(Second, TEXT("Count")), BindSource(TEXT("state_parameter"), TEXT("Nope"))), CortexErrorCodes::InvalidField);
	BindRefused(*this, TEXT("unknown source kind"), Tree.Bind(BindTarget(Second, TEXT("Count")), BindSource(TEXT("global"), TEXT("Nope"))), CortexErrorCodes::InvalidField);
	TSharedPtr<FJsonObject> Stray = BindNodeSource(First, TEXT("ResultOut"));
	Stray->SetStringField(TEXT("context_name"), TEXT("Actor"));
	BindRefused(*this, TEXT("selector of another kind"), Tree.Bind(BindTarget(Second, TEXT("Count")), Stray), CortexErrorCodes::InvalidField);
	BindRefused(*this, TEXT("malformed binding_id"), Tree.Unbind(TEXT("not-an-id")), CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> Stale = Tree.Params();
	TSharedPtr<FJsonObject> Fingerprint = CortexST::MakeFingerprint(Tree.Context.StateTree);
	Fingerprint->SetStringField(TEXT("package_saved_hash"), TEXT("stale"));
	Fingerprint->SetNumberField(TEXT("compiled_signature_crc"), 1);
	Stale->SetObjectField(TEXT("expected_fingerprint"), Fingerprint);
	Stale->SetObjectField(TEXT("target"), BindTarget(Second, TEXT("Count")));
	Stale->SetObjectField(TEXT("source"), BindNodeSource(First, TEXT("ResultOut")));
	BindRefused(*this, TEXT("stale fingerprint"), Tree.Handler.Execute(TEXT("add_binding"), Stale), CortexErrorCodes::StalePrecondition);

	TestEqual(TEXT("refusals change nothing"), Tree.Fingerprint(), Before);
	TestEqual(TEXT("refusals leave the dirty flag"), Tree.Context.StateTree->GetOutermost()->IsDirty(), bDirtyBefore);
	TestEqual(TEXT("refusals store no binding"), Tree.BindingCount(), 0);

	// The engine deletes one of two nested targets on load, so the second one is refused in both directions.
	BindOk(*this, TEXT("leaf"), Tree.Bind(BindTarget(Second, TEXT("Offset.X")), BindNodeSource(First, TEXT("Offset.Y"))));
	BindRefused(*this, TEXT("parent of a bound target"), Tree.Bind(BindTarget(Second, TEXT("Offset")), BindNodeSource(First, TEXT("Offset"))), CortexErrorCodes::InvalidOperation, TEXT("target"));
	Tree.Node(Second)->Instance.GetMutable<FCortexSTTestNativeTaskInstanceData>().Values = { 1 };
	BindOk(*this, TEXT("whole"), Tree.Bind(BindTarget(Second, TEXT("Values")), BindNodeSource(First, TEXT("Values"))));
	BindRefused(*this, TEXT("element of a bound array"), Tree.Bind(BindTarget(Second, TEXT("Values[0]")), BindNodeSource(First, TEXT("ResultOut"))), CortexErrorCodes::InvalidOperation, TEXT("target"));
	TestEqual(TEXT("only the accepted bindings are stored"), Tree.BindingCount(), 2);
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeBindingGuardsTest,
	"Cortex.StateTree.Binding.Guards",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** Inputs that would crash the editor, corrupt memory, or be accepted and then fail to compile. */
bool FCortexStateTreeBindingGuardsTest::RunTest(const FString& Parameters)
{
#if CORTEXST_HAS_NODE_BINDINGS
	FBindTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}
	const FGuid First = Tree.AddNode(*this, TEXT("task"), BindDelegateTaskPath, TEXT("Root/A"), TEXT("First"));
	const FGuid Second = Tree.AddNode(*this, TEXT("task"), BindDelegateTaskPath, TEXT("Root/A"), TEXT("Second"));
	if (!First.IsValid() || !Second.IsValid())
	{
		return false;
	}
	Tree.State(TEXT("Root"))->Parameters.Parameters.AddProperty(TEXT("Value"), EPropertyBagPropertyType::Int32);

	const auto FromNumber = [&Tree, &Second, &First](const TCHAR* TargetPath)
	{
		return Tree.Bind(BindTarget(Second, TargetPath), BindNodeSource(First, TEXT("Number")));
	};
	BindRefused(*this, TEXT("node-struct value source"), Tree.Bind(BindTarget(Second, TEXT("Number")), BindNodeSource(First, TEXT("Name"))), CortexErrorCodes::InvalidOperation, TEXT("source"));
	TSharedPtr<FJsonObject> EmptyState = BindSource(TEXT("state_parameter"), TEXT("Value"));
	EmptyState->SetStringField(TEXT("state_id"), FString());
	BindRefused(*this, TEXT("empty state selector"), Tree.Bind(BindTarget(Second, TEXT("Number")), EmptyState), CortexErrorCodes::InvalidField);
	TSharedPtr<FJsonObject> NullState = BindSource(TEXT("state_parameter"), TEXT("Value"));
	NullState->SetField(TEXT("state_path"), MakeShared<FJsonValueNull>());
	BindRefused(*this, TEXT("null state selector"), Tree.Bind(BindTarget(Second, TEXT("Number")), NullState), CortexErrorCodes::InvalidField);
	BindRefused(*this, TEXT("through a shared object"), FromNumber(TEXT("Neighbor.InputPriority")), CortexErrorCodes::InvalidOperation, TEXT("target"));
	BindRefused(*this, TEXT("indexed struct container"), FromNumber(TEXT("Container[0].X")), CortexErrorCodes::InvalidPropertyPath, TEXT("target"));
	BindRefused(*this, TEXT("into a struct container"), FromNumber(TEXT("Container.X")), CortexErrorCodes::InvalidPropertyPath, TEXT("target"));
	BindRefused(*this, TEXT("oversized segment"), FromNumber(*FString::ChrN(NAME_SIZE, TEXT('x'))), CortexErrorCodes::InvalidPropertyPath, TEXT("target"));
	BindRefused(*this, TEXT("non-numeric index"), FromNumber(TEXT("Samples[first]")), CortexErrorCodes::InvalidPropertyPath, TEXT("target"));
	BindRefused(*this, TEXT("trailing text"), FromNumber(TEXT("Samples[0]junk")), CortexErrorCodes::InvalidPropertyPath, TEXT("target"));
	BindRefused(*this, TEXT("index on a scalar"), FromNumber(TEXT("Number[0]")), CortexErrorCodes::InvalidPropertyPath, TEXT("target"));
	BindRefused(*this, TEXT("static array into a scalar"), Tree.Bind(BindTarget(Second, TEXT("Number")), BindNodeSource(First, TEXT("Samples"))), CortexErrorCodes::TypeMismatch);
	BindRefused(*this, TEXT("whole static array"), Tree.Bind(BindTarget(Second, TEXT("Samples")), BindNodeSource(First, TEXT("Samples"))), CortexErrorCodes::TypeMismatch);
	BindRefused(*this, TEXT("unindexed static array in a path"), FromNumber(TEXT("Points.X")), CortexErrorCodes::InvalidPropertyPath, TEXT("target"));

	FCortexSTTestDelegateTaskInstanceData& Data = Tree.Node(Second)->Instance.GetMutable<FCortexSTTestDelegateTaskInstanceData>();
	Data.Groups.SetNum(1);
	Data.LinkedTree = Tree.Context.StateTree;
	UCortexSTTestConfig* Config = NewObject<UCortexSTTestConfig>(Tree.State(TEXT("Root/A")), NAME_None, RF_Transactional);
	Config->Fallback = NewObject<UCortexSTTestConfig>(Tree.State(TEXT("Root/A")), NAME_None, RF_Transactional);
	Data.Config = Config;
	BindRefused(*this, TEXT("array of struct containers"), FromNumber(TEXT("Groups[0].X")), CortexErrorCodes::InvalidPropertyPath, TEXT("target"));
	BindRefused(*this, TEXT("redirected name into a container"), FromNumber(TEXT("LinkedTree.Items.X")), CortexErrorCodes::InvalidPropertyPath, TEXT("target"));
	BindRefused(*this, TEXT("shared object behind a repeated property"),
		Tree.Bind(BindTarget(Second, TEXT("Config.Fallback.Fallback")), BindNodeSource(First, TEXT("Config"))), CortexErrorCodes::InvalidOperation, TEXT("target"));
	TestEqual(TEXT("no refusal stores a binding"), Tree.BindingCount(), 0);

	BindOk(*this, TEXT("static array element"), Tree.Bind(BindTarget(Second, TEXT("Samples[1]")), BindNodeSource(First, TEXT("Samples[2]"))));
	BindOk(*this, TEXT("member of a set instanced object"), Tree.Bind(BindTarget(Second, TEXT("Config.Level")), BindNodeSource(First, TEXT("Number"))));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeBindingRemoveTest,
	"Cortex.StateTree.Binding.Remove",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeBindingRemoveTest::RunTest(const FString& Parameters)
{
#if CORTEXST_HAS_NODE_BINDINGS
	FBindTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}
	const FGuid First = Tree.AddNode(*this, TEXT("task"), BindTaskPath, TEXT("Root/A"), TEXT("First"));
	const FGuid Second = Tree.AddNode(*this, TEXT("task"), BindTaskPath, TEXT("Root/A"), TEXT("Second"));
	if (!First.IsValid() || !Second.IsValid())
	{
		return false;
	}
	Tree.Node(First)->Instance.GetMutable<FCortexSTTestNativeTaskInstanceData>().Count = 4;
	Tree.Node(Second)->Instance.GetMutable<FCortexSTTestNativeTaskInstanceData>().Count = 7;

	const FString Id = BindOk(*this, TEXT("bind"), Tree.Bind(BindTarget(Second, TEXT("Count")), BindNodeSource(First, TEXT("ResultOut"))));
	TestEqual(TEXT("one binding after add"), Tree.BindingCount(), 1);
	TestTrue(TEXT("add is one undo step"), GEditor->UndoTransaction());
	TestEqual(TEXT("undo removes the added binding"), Tree.BindingCount(), 0);
	TestTrue(TEXT("redo restores it"), GEditor->RedoTransaction() && Tree.BindingCount() == 1);

	TestTrue(TEXT("compiles bound"), Tree.Compile().bSuccess);
	TArray<int32> Seen = BindRun(Tree, NAME_None, FStateTreeDataView(), *GetTransientPackage());
	TestTrue(TEXT("the bound value reaches the task"), Seen == TArray<int32>({ 4, 8 }));

	const FString Bound = Tree.Fingerprint();
	TSharedPtr<FJsonObject> DryRun = Tree.Params();
	DryRun->SetStringField(TEXT("binding_id"), Id);
	DryRun->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Planned = Tree.Handler.Execute(TEXT("remove_binding"), DryRun);
	TestTrue(TEXT("dry run reports the removal"), Planned.bSuccess && !Planned.Data->GetBoolField(TEXT("applied")) && Planned.Data->GetBoolField(TEXT("removed")));
	TestEqual(TEXT("dry run changes nothing"), Tree.Fingerprint(), Bound);

	const FCortexCommandResult Removed = Tree.Unbind(Id);
	TestTrue(FString::Printf(TEXT("remove succeeds (%s)"), *Removed.ErrorMessage),
		Removed.bSuccess && Removed.Data->GetBoolField(TEXT("applied")) && Removed.Data->GetBoolField(TEXT("removed")));
	TestEqual(TEXT("no binding is left"), Tree.BindingCount(), 0);
	TestTrue(TEXT("compiles without it"), Tree.Compile().bSuccess);
	Seen = BindRun(Tree, NAME_None, FStateTreeDataView(), *GetTransientPackage());
	TestTrue(TEXT("the task falls back to its literal"), Seen == TArray<int32>({ 4, 7 }));

	const FCortexCommandResult Again = Tree.Unbind(Id);
	TestTrue(TEXT("removing an absent id is a no-op"),
		Again.bSuccess && !Again.Data->GetBoolField(TEXT("applied")) && !Again.Data->GetBoolField(TEXT("removed")));
	BindOk(*this, TEXT("bind again"), Tree.Bind(BindTarget(Second, TEXT("Count")), BindNodeSource(First, TEXT("ResultOut"))));
	const TSharedPtr<FJsonObject> Outdated = CortexST::MakeFingerprint(Tree.Context.StateTree);
	BindOk(*this, TEXT("second bind"), Tree.Bind(BindTarget(Second, TEXT("bFlag")), BindNodeSource(First, TEXT("bFlag"))));
	TSharedPtr<FJsonObject> Stale = Tree.Params();
	Stale->SetObjectField(TEXT("expected_fingerprint"), Outdated);
	Stale->SetStringField(TEXT("binding_id"), Id);
	BindRefused(*this, TEXT("stale remove"), Tree.Handler.Execute(TEXT("remove_binding"), Stale), CortexErrorCodes::StalePrecondition);
	TestEqual(TEXT("the stale call removes nothing"), Tree.BindingCount(), 2);

	// save:true still persists the package on a no-op removal, so a no-op last step of a sequence does not leave earlier
	// edits unsaved. Last: delete_asset removes the saved file again, and with it the tree this test works on.
	TestTrue(TEXT("remove before the no-op"), Tree.Unbind(Id).bSuccess);
	TSharedPtr<FJsonObject> SaveAgain = Tree.Params();
	SaveAgain->SetStringField(TEXT("binding_id"), Id);
	SaveAgain->SetBoolField(TEXT("save"), true);
	const FCortexCommandResult Saved = Tree.Handler.Execute(TEXT("remove_binding"), SaveAgain);
	TestTrue(FString::Printf(TEXT("a no-op removal honours save (%s)"), *Saved.ErrorMessage),
		Saved.bSuccess && Saved.Data->GetBoolField(TEXT("saved")) && !Saved.Data->GetBoolField(TEXT("applied")));
	TSharedPtr<FJsonObject> Delete = Tree.Params();
	Delete->SetBoolField(TEXT("force"), true);
	TestTrue(TEXT("the saved asset is deleted"), Tree.Handler.Execute(TEXT("delete_asset"), Delete).bSuccess);
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeBindingReplaceNodeTest,
	"Cortex.StateTree.Binding.ReplaceNode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeBindingReplaceNodeTest::RunTest(const FString& Parameters)
{
#if CORTEXST_HAS_NODE_BINDINGS
	CortexSTTest::FMigrationFixture Fixture;
	if (!Fixture.Build(*this, /*bCompile=*/false, {}, /*bCreateBindings=*/false))
	{
		return false;
	}
	const auto Add = [this, &Fixture](const FGuid& Target, const TCHAR* TargetPath, const FGuid& Source, const TCHAR* SourcePath)
	{
		TSharedPtr<FJsonObject> Request = Fixture.MutationParams();
		Request->SetObjectField(TEXT("target"), BindTarget(Target, TargetPath));
		Request->SetObjectField(TEXT("source"), BindNodeSource(Source, SourcePath));
		BindOk(*this, TargetPath, Fixture.Run(TEXT("add_binding"), Request));
	};
	Add(Fixture.BpTaskId, TEXT("Count"), Fixture.NativeAId, TEXT("ResultOut"));
	Add(Fixture.NativeBId, TEXT("Count"), Fixture.BpTaskId, TEXT("ResultOut"));

	TSharedPtr<FJsonObject> Replace = Fixture.MutationParams();
	Replace->SetStringField(TEXT("node_id"), BindGuid(Fixture.BpTaskId));
	Replace->SetStringField(TEXT("new_node_struct"), FCortexSTTestRenamedTask::StaticStruct()->GetPathName());
	TSharedPtr<FJsonObject> Map = MakeShared<FJsonObject>();
	Map->SetStringField(TEXT("Count"), TEXT("Amount"));
	Map->SetStringField(TEXT("ResultOut"), TEXT("Produced"));
	Replace->SetObjectField(TEXT("property_map"), Map);
	const FCortexCommandResult Replaced = Fixture.Run(TEXT("replace_node"), Replace);
	if (!TestTrue(FString::Printf(TEXT("replace_node succeeds (%s)"), *Replaced.ErrorMessage), Replaced.bSuccess))
	{
		return false;
	}
	TestTrue(TEXT("the added target binding is renamed"),
		BindReadTargets(*this, Fixture.Handler, Fixture.AssetPath, Fixture.BpTaskId).FindRef(TEXT("Amount")).StartsWith(TEXT("ResultOut|node|")));
	TestTrue(TEXT("the added source binding is renamed"),
		BindReadTargets(*this, Fixture.Handler, Fixture.AssetPath, Fixture.NativeBId).FindRef(TEXT("Count")).StartsWith(TEXT("Produced|node|")));
#endif
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeBindingDelegatesTest,
	"Cortex.StateTree.Binding.Delegates",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeBindingDelegatesTest::RunTest(const FString& Parameters)
{
#if CORTEXST_HAS_NODE_BINDINGS
	FBindTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}
	const FGuid First = Tree.AddNode(*this, TEXT("task"), BindDelegateTaskPath, TEXT("Root/A"), TEXT("First"));
	const FGuid Second = Tree.AddNode(*this, TEXT("task"), BindDelegateTaskPath, TEXT("Root/A"), TEXT("Second"));
	const FGuid Third = Tree.AddNode(*this, TEXT("task"), BindDelegateTaskPath, TEXT("Root/A"), TEXT("Third"));
	if (!First.IsValid() || !Second.IsValid() || !Third.IsValid())
	{
		return false;
	}
	TSharedPtr<FJsonObject> Add = Tree.Params();
	Add->SetStringField(TEXT("source_state_path"), TEXT("Root/A"));
	Add->SetStringField(TEXT("target_state_path"), TEXT("Root/B"));
	Add->SetStringField(TEXT("trigger"), TEXT("OnStateCompleted"));
	const FCortexCommandResult Added = Tree.Handler.Execute(TEXT("add_transition"), Add);
	FString TransitionId;
	if (!TestTrue(TEXT("transition is added"), Added.bSuccess && Added.Data->TryGetStringField(TEXT("transition_id"), TransitionId)))
	{
		return false;
	}
	TSharedPtr<FJsonObject> TransitionTarget = MakeShared<FJsonObject>();
	TransitionTarget->SetStringField(TEXT("transition_id"), TransitionId);
	TransitionTarget->SetStringField(TEXT("property_path"), TEXT("DelegateListener"));
	BindRefused(*this, TEXT("transition without OnDelegate"), Tree.Bind(TransitionTarget, BindNodeSource(First, TEXT("Fired"))), CortexErrorCodes::InvalidOperation);
	Tree.State(TEXT("Root/A"))->Transitions[0].Trigger = EStateTreeTransitionTrigger::OnDelegate;

	BindRefused(*this, TEXT("listener from a number"), Tree.Bind(BindTarget(Second, TEXT("Heard")), BindNodeSource(First, TEXT("Number"))), CortexErrorCodes::TypeMismatch);
	BindRefused(*this, TEXT("dispatcher into a number"), Tree.Bind(BindTarget(Second, TEXT("Number")), BindNodeSource(First, TEXT("Fired"))), CortexErrorCodes::TypeMismatch);
	BindRefused(*this, TEXT("member of a listener"), Tree.Bind(BindTarget(Second, TEXT("Heard.ID")), BindNodeSource(First, TEXT("Number"))), CortexErrorCodes::InvalidOperation, TEXT("target"));
	BindRefused(*this, TEXT("completion into a number"), Tree.Bind(BindTarget(Second, TEXT("Number")),
		[&First]() { TSharedPtr<FJsonObject> Source = BindNodeSource(First, TEXT("")); Source->RemoveField(TEXT("property_path")); Source->SetStringField(TEXT("completion"), TEXT("Succeeds")); return Source; }()),
		CortexErrorCodes::TypeMismatch);

	const FString ListenerId = BindOk(*this, TEXT("dispatcher to listener"), Tree.Bind(BindTarget(Second, TEXT("Heard")), BindNodeSource(First, TEXT("Fired"))));
	TSharedPtr<FJsonObject> Completion = BindNodeSource(First, TEXT(""));
	Completion->RemoveField(TEXT("property_path"));
	Completion->SetStringField(TEXT("completion"), TEXT("Succeeds"));
	BindOk(*this, TEXT("task completion to listener"), Tree.Bind(BindTarget(Third, TEXT("Heard")), Completion));
	const FString TransitionBindingId = BindOk(*this, TEXT("dispatcher to transition"), Tree.Bind(TransitionTarget, BindNodeSource(First, TEXT("Fired"))));

	BindOk(*this, TEXT("node struct dispatcher"), Tree.Bind(BindTarget(Third, TEXT("Heard")), BindNodeSource(Second, TEXT("NodeFired"))));
	BindOk(*this, TEXT("completion replaces the listener binding"), Tree.Bind(BindTarget(Third, TEXT("Heard")), Completion));
	TestEqual(TEXT("one binding per target"), Tree.BindingCount(), 3);

	const FCortexCommandResult Compiled = Tree.Compile();
	TestTrue(FString::Printf(TEXT("the delegate bindings compile (%s)"), *Compiled.ErrorMessage), Compiled.bSuccess && Tree.Context.StateTree->IsReadyToRun());
	TestTrue(TEXT("listener readback"), BindReadTargets(*this, Tree.Handler, Tree.AssetPath, Second).FindRef(TEXT("Heard")).EndsWith(ListenerId));

	const FCortexCommandResult Removed = Tree.Unbind(TransitionBindingId);
	TestTrue(FString::Printf(TEXT("the transition binding is removable (%s)"), *Removed.ErrorMessage), Removed.bSuccess && Removed.Data->GetBoolField(TEXT("removed")));
	TestEqual(TEXT("two bindings are left"), Tree.BindingCount(), 2);
#endif
	return true;
}
