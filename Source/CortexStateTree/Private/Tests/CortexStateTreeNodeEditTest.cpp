#include "Misc/AutomationTest.h"
#include "CortexSTCompat.h"
#include "CortexSTNodeLocator.h"
#include "CortexSTTypes.h"
#include "CortexStateTreeCommandHandler.h"
#include "CortexStateTreeMigrationFixture.h"
#include "Blueprint/StateTreeConditionBlueprintBase.h"
#include "Blueprint/StateTreeEvaluatorBlueprintBase.h"
#include "Blueprint/StateTreeTaskBlueprintBase.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "StateTree.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeState.h"
#include "UObject/Package.h"

#if CORTEXST_HAS_NODE_BINDINGS
namespace
{
using CortexSTTest::FMigrationFixture;

const TCHAR* NodeEditTaskPath = TEXT("/Script/CortexStateTree.CortexSTTestNativeTask");
const TCHAR* NodeEditConditionPath = TEXT("/Script/CortexStateTree.CortexSTTestNativeCondition");
const TCHAR* NodeEditEvaluatorPath = TEXT("/Script/CortexStateTree.CortexSTTestNativeEvaluator");
const TCHAR* NodeEditContextTaskPath = TEXT("/Script/CortexStateTree.CortexSTTestContextTask");
const TCHAR* NodeEditConsiderationPath = TEXT("/Script/StateTreeModule.StateTreeConstantConsideration");

/** A disposable asset with states Root/A and Root/B and one transition A -> B, driven only through the public command handler. */
struct FNodeEditTree
{
	FCortexStateTreeCommandHandler Handler;
	FString Folder = FString::Printf(TEXT("/Game/Temp/CortexIssue447_%s"), *CortexStateTreeTest::MakeSuffix());
	FString AssetPath = Folder / TEXT("ST_NodeEdit");
	FCortexSTAssetContext Context;
	FString TransitionId;
	TArray<FString> ExtraAssets;

	~FNodeEditTree()
	{
		CortexStateTreeTest::DeleteIfLoaded(AssetPath);
		for (const FString& Extra : ExtraAssets)
		{
			CortexStateTreeTest::DeleteIfLoaded(Extra);
		}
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

	FCortexCommandResult Run(const TCHAR* Command, const TSharedPtr<FJsonObject>& InParams)
	{
		return Handler.Execute(Command, InParams);
	}

	bool Build(FAutomationTestBase& Test, const FString& SchemaPath = CortexStateTreeTest::GetTestSchemaClassPath())
	{
		TSharedPtr<FJsonObject> Create = CortexStateTreeTest::Params();
		Create->SetStringField(TEXT("asset_path"), AssetPath);
		Create->SetStringField(TEXT("schema_class"), SchemaPath);
		Create->SetStringField(TEXT("root_name"), TEXT("Root"));
		FCortexCommandResult Error;
		if (!Test.TestTrue(TEXT("asset is created"), Run(TEXT("create_asset"), Create).bSuccess)
			|| !Test.TestTrue(TEXT("asset loads"), CortexST::LoadAssetContext(AssetPath, Context, Error)))
		{
			return false;
		}
		for (const TCHAR* Name : { TEXT("A"), TEXT("B") })
		{
			TSharedPtr<FJsonObject> State = Params();
			State->SetStringField(TEXT("name"), Name);
			State->SetStringField(TEXT("parent_state_path"), TEXT("Root"));
			if (!Test.TestTrue(TEXT("state is added"), Run(TEXT("add_state"), State).bSuccess))
			{
				return false;
			}
		}
		TSharedPtr<FJsonObject> Transition = Params();
		Transition->SetStringField(TEXT("source_state_path"), TEXT("Root/A"));
		Transition->SetStringField(TEXT("target_state_path"), TEXT("Root/B"));
		Transition->SetStringField(TEXT("trigger"), TEXT("OnStateCompleted"));
		const FCortexCommandResult Added = Run(TEXT("add_transition"), Transition);
		return Test.TestTrue(TEXT("transition is added"), Added.bSuccess)
			&& Test.TestTrue(TEXT("transition id"), Added.Data->TryGetStringField(TEXT("transition_id"), TransitionId));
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

	TSharedPtr<FJsonObject> AddParams(const TCHAR* Slot, const FString& Class, const TCHAR* StatePath = nullptr) const
	{
		TSharedPtr<FJsonObject> Result = Params();
		Result->SetStringField(TEXT("slot"), Slot);
		Result->SetStringField(TEXT("class"), Class);
		if (StatePath != nullptr)
		{
			Result->SetStringField(TEXT("state_path"), StatePath);
		}
		return Result;
	}

	/** add_node that must succeed; returns the new node ID (invalid on failure). */
	FGuid Add(FAutomationTestBase& Test, const TSharedPtr<FJsonObject>& InParams)
	{
		const FString What = InParams->GetStringField(TEXT("slot"));
		const FCortexCommandResult Result = Run(TEXT("add_node"), InParams);
		FGuid Id;
		FString IdText;
		Test.TestTrue(FString::Printf(TEXT("add_node %s succeeds (%s)"), *What, *Result.ErrorMessage), Result.bSuccess);
		if (Result.bSuccess && Result.Data->TryGetStringField(TEXT("node_id"), IdText))
		{
			FGuid::Parse(IdText, Id);
		}
		Test.TestTrue(FString::Printf(TEXT("add_node %s returns a node_id"), *What), Id.IsValid());
		return Id;
	}

	TSharedPtr<FJsonObject> NodeParams(const FGuid& NodeId) const
	{
		TSharedPtr<FJsonObject> Result = Params();
		Result->SetStringField(TEXT("node_id"), NodeId.ToString(EGuidFormats::DigitsWithHyphens));
		return Result;
	}

	int32 NodeCount() const
	{
		TArray<FCortexSTNodeLocation> Nodes;
		CortexST::CollectEditorNodes(Context, Nodes);
		return Nodes.Num();
	}

	uint32 ContentHash() const
	{
		return CortexSTCompat::GetEditorContentHash(Context.StateTree);
	}

	FCortexCommandResult Compile()
	{
		return Run(TEXT("compile"), Params());
	}
};

bool NodeEditHasId(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, const FGuid& NodeId)
{
	const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
	if (!Object.IsValid() || !Object->TryGetArrayField(Field, Values))
	{
		return false;
	}
	return Values->ContainsByPredicate([&NodeId](const TSharedPtr<FJsonValue>& Value)
	{
		return Value->AsObject()->GetStringField(TEXT("id")) == NodeId.ToString(EGuidFormats::DigitsWithHyphens);
	});
}

TSharedPtr<FJsonObject> NodeEditDumpState(const TSharedPtr<FJsonObject>& Dump, const TCHAR* Path)
{
	for (const TSharedPtr<FJsonValue>& Value : Dump->GetArrayField(TEXT("states")))
	{
		if (Value->AsObject()->GetStringField(TEXT("path")) == Path)
		{
			return Value->AsObject();
		}
	}
	return nullptr;
}

/** Names of the compiled tasks of one compiled state, in runtime order. */
TArray<FName> NodeEditCompiledTasks(const UStateTree& StateTree, const FName StateName)
{
	TArray<FName> Names;
	for (const FCompactStateTreeState& State : StateTree.GetStates())
	{
		if (State.Name == StateName)
		{
			for (int32 Index = 0; Index < State.TasksNum; ++Index)
			{
				Names.Add(StateTree.GetNodes()[State.TasksBegin + Index].Get<const FStateTreeNodeBase>().Name);
			}
		}
	}
	return Names;
}

int32 NodeEditBindingCount(const FCortexSTAssetContext& Context)
{
	return CortexSTCompat::GetEditorBindingCount(*Context.EditorData);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeNodeEditBuildTest,
	"Cortex.StateTree.NodeEdit.BuildFromScratch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexStateTreeNodeEditBuildTest::RunTest(const FString& Parameters)
{
	FNodeEditTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}

	TSharedPtr<FJsonObject> TaskParams = Tree.AddParams(TEXT("task"), NodeEditTaskPath, TEXT("Root/A"));
	TaskParams->SetStringField(TEXT("name"), TEXT("First"));
	const FGuid Task = Tree.Add(*this, TaskParams);

	TSharedPtr<FJsonObject> Values = MakeShared<FJsonObject>();
	Values->SetNumberField(TEXT("Count"), 7);
	TSharedPtr<FJsonObject> SetParams = Tree.NodeParams(Task);
	SetParams->SetObjectField(TEXT("properties"), Values);
	TestTrue(TEXT("set_node_properties accepts the returned id"), Tree.Run(TEXT("set_node_properties"), SetParams).bSuccess);

	const FGuid Enter = Tree.Add(*this, Tree.AddParams(TEXT("enter_condition"), NodeEditConditionPath, TEXT("Root/A")));
	const FGuid Consideration = Tree.Add(*this, Tree.AddParams(TEXT("consideration"), NodeEditConsiderationPath, TEXT("Root/B")));
	TSharedPtr<FJsonObject> TransitionParams = Tree.AddParams(TEXT("transition_condition"), NodeEditConditionPath);
	TransitionParams->SetStringField(TEXT("transition_id"), Tree.TransitionId);
	const FGuid TransitionCondition = Tree.Add(*this, TransitionParams);
	const FGuid Global = Tree.Add(*this, Tree.AddParams(TEXT("global_task"), NodeEditTaskPath));
	const FGuid Evaluator = Tree.Add(*this, Tree.AddParams(TEXT("evaluator"), NodeEditEvaluatorPath));

	TSharedPtr<FJsonObject> DumpParams = Tree.Params();
	DumpParams->SetBoolField(TEXT("include_nodes"), true);
	const FCortexCommandResult Dump = Tree.Run(TEXT("dump_tree"), DumpParams);
	if (!TestTrue(TEXT("dump_tree succeeds"), Dump.bSuccess))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> StateA = NodeEditDumpState(Dump.Data, TEXT("Root/A"));
	const TSharedPtr<FJsonObject> StateB = NodeEditDumpState(Dump.Data, TEXT("Root/B"));
	TestTrue(TEXT("task listed under A"), NodeEditHasId(StateA, TEXT("nodes"), Task));
	TestTrue(TEXT("enter condition listed under A"), NodeEditHasId(StateA, TEXT("nodes"), Enter));
	TestTrue(TEXT("consideration listed under B"), NodeEditHasId(StateB, TEXT("nodes"), Consideration));
	const TArray<TSharedPtr<FJsonValue>>& Transitions = StateA->GetArrayField(TEXT("transitions"));
	TestTrue(TEXT("transition condition listed under its transition"),
		Transitions.Num() == 1 && NodeEditHasId(Transitions[0]->AsObject(), TEXT("conditions"), TransitionCondition));
	TestTrue(TEXT("global task listed"), NodeEditHasId(Dump.Data, TEXT("global_tasks"), Global));
	TestTrue(TEXT("evaluator listed"), NodeEditHasId(Dump.Data, TEXT("evaluators"), Evaluator));

	const FCortexCommandResult Compiled = Tree.Compile();
	TestTrue(FString::Printf(TEXT("the composed tree compiles (%s)"), *Compiled.ErrorMessage), Compiled.bSuccess);

	// An edit that is not compiled here has to leave the tree marked stale, so PIE recompiles it instead of running the old one.
	TestFalse(TEXT("compiled tree is clean"), Tree.Context.StateTree->IsEditorDataDirty());
	Tree.Add(*this, Tree.AddParams(TEXT("task"), NodeEditTaskPath, TEXT("Root/B")));
	TestTrue(TEXT("uncompiled node edit marks the tree stale"), Tree.Context.StateTree->IsEditorDataDirty());

	// A Blueprint skeleton class is transient: a node referencing it would lose its class on save.
	const UBlueprint* Skeleton = CortexSTTest::MakeTaskBlueprint(Tree.Folder, TEXT("BP_Skel"), UStateTreeTaskBlueprintBase::StaticClass(), {});
	Tree.ExtraAssets.Add(Tree.Folder / TEXT("BP_Skel"));
	const FCortexCommandResult Skel = Tree.Run(TEXT("add_node"),
		Tree.AddParams(TEXT("task"), Skeleton->SkeletonGeneratedClass->GetPathName(), TEXT("Root/A")));
	TestEqual(TEXT("skeleton class is refused"), Skel.ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> RemoveParams = Tree.NodeParams(Task);
	RemoveParams->SetBoolField(TEXT("compile"), true);
	const FCortexCommandResult Removed = Tree.Run(TEXT("remove_node"), RemoveParams);
	TestTrue(FString::Printf(TEXT("remove_node with compile succeeds (%s)"), *Removed.ErrorMessage), Removed.bSuccess);
	FCortexSTNodeLocation Location;
	TestFalse(TEXT("removed node is gone"), CortexST::FindEditorNode(Tree.Context, Task, Location));
	TestTrue(TEXT("tree is ready to run"), Tree.Context.StateTree->IsReadyToRun());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeNodeEditBlueprintTest,
	"Cortex.StateTree.NodeEdit.BlueprintNodes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexStateTreeNodeEditBlueprintTest::RunTest(const FString& Parameters)
{
	FNodeEditTree Tree;
	const TArray<CortexSTTest::FBlueprintVariable> Variables = {
		{ FName(TEXT("Count")), UEdGraphSchema_K2::PC_Int, FString(), FString(), true } };
	const auto MakeClass = [this, &Tree, &Variables](const TCHAR* Name, UClass* Parent) -> FString
	{
		UBlueprint* Blueprint = CortexSTTest::MakeTaskBlueprint(Tree.Folder, Name, Parent, Variables);
		Tree.ExtraAssets.Add(Tree.Folder / Name);
		if (!TestTrue(TEXT("Blueprint class is created"), Blueprint != nullptr && Blueprint->GeneratedClass != nullptr))
		{
			return FString();
		}
		return Blueprint->GeneratedClass->GetPathName();
	};
	const FString TaskClass = MakeClass(TEXT("BP_Task"), UStateTreeTaskBlueprintBase::StaticClass());
	const FString ConditionClass = MakeClass(TEXT("BP_Condition"), UStateTreeConditionBlueprintBase::StaticClass());
	const FString EvaluatorClass = MakeClass(TEXT("BP_Evaluator"), UStateTreeEvaluatorBlueprintBase::StaticClass());
	if (!Tree.Build(*this))
	{
		return false;
	}

	const FGuid Task = Tree.Add(*this, Tree.AddParams(TEXT("task"), TaskClass, TEXT("Root/A")));
	TSharedPtr<FJsonObject> TransitionParams = Tree.AddParams(TEXT("transition_condition"), ConditionClass);
	TransitionParams->SetStringField(TEXT("transition_id"), Tree.TransitionId);
	const FGuid Condition = Tree.Add(*this, TransitionParams);
	const FGuid Evaluator = Tree.Add(*this, Tree.AddParams(TEXT("evaluator"), EvaluatorClass));

	struct FExpected
	{
		FGuid Id;
		FString Class;
		const UObject* Outer;
	};
	for (const FExpected& Expected : {
		FExpected{ Task, TaskClass, Tree.State(TEXT("Root/A")) },
		FExpected{ Condition, ConditionClass, Tree.State(TEXT("Root/A")) },
		FExpected{ Evaluator, EvaluatorClass, Tree.Context.EditorData } })
	{
		FCortexSTNodeLocation Location;
		if (!TestTrue(TEXT("node is found"), CortexST::FindEditorNode(Tree.Context, Expected.Id, Location)))
		{
			return false;
		}
		const UObject* Instance = Location.Node->InstanceObject;
		if (!TestNotNull(TEXT("wrapper has an instance object"), Instance))
		{
			return false;
		}
		TestEqual(TEXT("instance class"), Instance->GetClass()->GetPathName(), Expected.Class);
		TestTrue(TEXT("instance outer is the node owner"), Instance->GetOuter() == Expected.Outer);

		TSharedPtr<FJsonObject> Values = MakeShared<FJsonObject>();
		Values->SetNumberField(TEXT("Count"), 3);
		TSharedPtr<FJsonObject> SetParams = Tree.NodeParams(Expected.Id);
		SetParams->SetObjectField(TEXT("properties"), Values);
		TestTrue(TEXT("Blueprint node value is editable"), Tree.Run(TEXT("set_node_properties"), SetParams).bSuccess);
	}
	const FCortexCommandResult Compiled = Tree.Compile();
	TestTrue(FString::Printf(TEXT("Blueprint nodes compile (%s)"), *Compiled.ErrorMessage), Compiled.bSuccess);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeNodeEditRemoveTest,
	"Cortex.StateTree.NodeEdit.Remove",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexStateTreeNodeEditRemoveTest::RunTest(const FString& Parameters)
{
	// NativeA.ResultOut -> BP_T.Count, BP_T.ResultOut -> NativeB.Count
	FMigrationFixture Fixture;
	if (!Fixture.Build(*this, /*bCompile=*/true))
	{
		return false;
	}
	const auto RemoveParams = [&Fixture](const FGuid& NodeId)
	{
		TSharedPtr<FJsonObject> Params = Fixture.MutationParams();
		Params->SetStringField(TEXT("node_id"), NodeId.ToString(EGuidFormats::DigitsWithHyphens));
		return Params;
	};

	const uint32 Before = CortexSTCompat::GetEditorContentHash(Fixture.Context.StateTree);
	TSharedPtr<FJsonObject> DryRun = RemoveParams(Fixture.NativeAId);
	DryRun->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Planned = Fixture.Run(TEXT("remove_node"), DryRun);
	if (!TestTrue(FString::Printf(TEXT("dry run succeeds (%s)"), *Planned.ErrorMessage), Planned.bSuccess))
	{
		return false;
	}
	TestEqual(TEXT("dry run reports the binding it would remove"), Planned.Data->GetArrayField(TEXT("removed_bindings")).Num(), 1);
	TestEqual(TEXT("dry run changes nothing"), CortexSTCompat::GetEditorContentHash(Fixture.Context.StateTree), Before);

	TSharedPtr<FJsonObject> Apply = RemoveParams(Fixture.NativeAId);
	Apply->SetBoolField(TEXT("compile"), true);
	const FCortexCommandResult Removed = Fixture.Run(TEXT("remove_node"), Apply);
	TestTrue(FString::Printf(TEXT("remove succeeds (%s)"), *Removed.ErrorMessage), Removed.bSuccess);
	TestNull(TEXT("node is removed"), Fixture.NodePtr(Fixture.NativeAId));
	TestEqual(TEXT("only the removed node's binding is gone"), NodeEditBindingCount(Fixture.Context), 1);

	TestTrue(TEXT("undo succeeds"), GEditor->UndoTransaction());
	TestNotNull(TEXT("undo restores the node"), Fixture.NodePtr(Fixture.NativeAId));
	TestEqual(TEXT("undo restores the binding"), NodeEditBindingCount(Fixture.Context), 2);

	const FCortexCommandResult Middle = Fixture.Run(TEXT("remove_node"), RemoveParams(Fixture.BpTaskId));
	TestTrue(FString::Printf(TEXT("removing a bound source and target succeeds (%s)"), *Middle.ErrorMessage), Middle.bSuccess);
	TestEqual(TEXT("both bindings of the node are removed"), NodeEditBindingCount(Fixture.Context), 0);
	if (Middle.bSuccess)
	{
		TestEqual(TEXT("both removals are reported"), Middle.Data->GetArrayField(TEXT("removed_bindings")).Num(), 2);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeNodeEditMoveTest,
	"Cortex.StateTree.NodeEdit.Move",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexStateTreeNodeEditMoveTest::RunTest(const FString& Parameters)
{
	{
		FNodeEditTree Tree;
		if (!Tree.Build(*this))
		{
			return false;
		}
		TSharedPtr<FJsonObject> FirstParams = Tree.AddParams(TEXT("task"), NodeEditTaskPath, TEXT("Root/A"));
		FirstParams->SetStringField(TEXT("name"), TEXT("First"));
		Tree.Add(*this, FirstParams);
		TSharedPtr<FJsonObject> SecondParams = Tree.AddParams(TEXT("task"), NodeEditTaskPath, TEXT("Root/A"));
		SecondParams->SetStringField(TEXT("name"), TEXT("Second"));
		const FGuid Second = Tree.Add(*this, SecondParams);

		TSharedPtr<FJsonObject> Reorder = Tree.NodeParams(Second);
		Reorder->SetNumberField(TEXT("index"), 0);
		Reorder->SetBoolField(TEXT("compile"), true);
		const FCortexCommandResult Reordered = Tree.Run(TEXT("move_node"), Reorder);
		TestTrue(FString::Printf(TEXT("reorder succeeds (%s)"), *Reordered.ErrorMessage), Reordered.bSuccess);
		TestEqual(TEXT("compiled order follows the editor order"), NodeEditCompiledTasks(*Tree.Context.StateTree, TEXT("A")),
			TArray<FName>{ TEXT("Second"), TEXT("First") });

		TSharedPtr<FJsonObject> ToState = Tree.NodeParams(Second);
		ToState->SetStringField(TEXT("new_state_path"), TEXT("Root/B"));
		ToState->SetBoolField(TEXT("compile"), true);
		const FCortexCommandResult Moved = Tree.Run(TEXT("move_node"), ToState);
		TestTrue(FString::Printf(TEXT("cross-state move succeeds (%s)"), *Moved.ErrorMessage), Moved.bSuccess);
		TestEqual(TEXT("compiled tasks of B"), NodeEditCompiledTasks(*Tree.Context.StateTree, TEXT("B")), TArray<FName>{ TEXT("Second") });

		TSharedPtr<FJsonObject> ToGlobal = Tree.NodeParams(Second);
		ToGlobal->SetStringField(TEXT("new_slot"), TEXT("global_task"));
		TestTrue(TEXT("task moves to global_task"), Tree.Run(TEXT("move_node"), ToGlobal).bSuccess);
		FCortexSTNodeLocation Location;
		TestTrue(TEXT("node keeps its id"), CortexST::FindEditorNode(Tree.Context, Second, Location)
			&& Location.Slot == ECortexSTNodeSlot::GlobalTask);

		TSharedPtr<FJsonObject> Incompatible = Tree.NodeParams(Second);
		Incompatible->SetStringField(TEXT("new_slot"), TEXT("evaluator"));
		const FCortexCommandResult Refused = Tree.Run(TEXT("move_node"), Incompatible);
		TestFalse(TEXT("a task cannot become an evaluator"), Refused.bSuccess);
		TestEqual(TEXT("incompatible slot code"), Refused.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Cross-owner move of an instance object with bindings.
	FMigrationFixture Fixture;
	if (!Fixture.Build(*this, /*bCompile=*/true))
	{
		return false;
	}
	const auto MoveParams = [&Fixture](const FGuid& NodeId)
	{
		TSharedPtr<FJsonObject> Params = Fixture.MutationParams();
		Params->SetStringField(TEXT("node_id"), NodeId.ToString(EGuidFormats::DigitsWithHyphens));
		return Params;
	};

	const uint32 Before = CortexSTCompat::GetEditorContentHash(Fixture.Context.StateTree);
	TSharedPtr<FJsonObject> Break = MoveParams(Fixture.NativeAId);
	Break->SetNumberField(TEXT("index"), 1);
	const FCortexCommandResult Broken = Fixture.Run(TEXT("move_node"), Break);
	TestFalse(TEXT("moving a binding source behind its target is refused"), Broken.bSuccess);
	TestEqual(TEXT("broken binding code"), Broken.ErrorCode, CortexErrorCodes::VerificationFailed);
	TestEqual(TEXT("refused move leaves the content unchanged"), CortexSTCompat::GetEditorContentHash(Fixture.Context.StateTree), Before);

	// BP_T (bound from NativeA in A, bound to NativeB in B) moves to the front of B: A still precedes it.
	TSharedPtr<FJsonObject> Across = MoveParams(Fixture.BpTaskId);
	Across->SetStringField(TEXT("new_state_id"), Fixture.StateBId.ToString(EGuidFormats::DigitsWithHyphens));
	Across->SetNumberField(TEXT("index"), 0);
	Across->SetBoolField(TEXT("compile"), true);
	const FCortexCommandResult Moved = Fixture.Run(TEXT("move_node"), Across);
	TestTrue(FString::Printf(TEXT("cross-state move of a bound Blueprint task succeeds (%s)"), *Moved.ErrorMessage), Moved.bSuccess);
	const FStateTreeEditorNode* Node = Fixture.NodePtr(Fixture.BpTaskId);
	TestTrue(TEXT("instance object is outered to the new state"),
		Node != nullptr && Node->InstanceObject != nullptr && Node->InstanceObject->GetOuter() == Fixture.StateB());
	TestEqual(TEXT("bindings survive the move"), NodeEditBindingCount(Fixture.Context), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeNodeEditRefusalTest,
	"Cortex.StateTree.NodeEdit.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexStateTreeNodeEditRefusalTest::RunTest(const FString& Parameters)
{
	FNodeEditTree Tree;
	if (!Tree.Build(*this))
	{
		return false;
	}
	TSharedPtr<FJsonObject> Group = Tree.Params();
	Group->SetStringField(TEXT("name"), TEXT("Group"));
	Group->SetStringField(TEXT("parent_state_path"), TEXT("Root"));
	Group->SetStringField(TEXT("type"), TEXT("Group"));
	TestTrue(TEXT("group state is added"), Tree.Run(TEXT("add_state"), Group).bSuccess);
	const uint32 Hash = Tree.ContentHash();
	const auto Refuse = [this, &Tree, Hash](const TCHAR* What, const TSharedPtr<FJsonObject>& Params, const FString& Code)
	{
		const FCortexCommandResult Result = Tree.Run(TEXT("add_node"), Params);
		TestFalse(What, Result.bSuccess);
		TestEqual(FString::Printf(TEXT("%s: code"), What), Result.ErrorCode, Code);
		TestEqual(FString::Printf(TEXT("%s: nothing changed"), What), Tree.ContentHash(), Hash);
	};

	TSharedPtr<FJsonObject> Stale = Tree.AddParams(TEXT("task"), NodeEditTaskPath, TEXT("Root/A"));
	Stale->GetObjectField(TEXT("expected_fingerprint"))->SetNumberField(TEXT("editor_content_hash"), 1);
	Refuse(TEXT("stale fingerprint"), Stale, CortexErrorCodes::StalePrecondition);
	Refuse(TEXT("condition as task"), Tree.AddParams(TEXT("task"), NodeEditConditionPath, TEXT("Root/A")), CortexErrorCodes::InvalidField);
	Refuse(TEXT("state slot without a state"), Tree.AddParams(TEXT("task"), NodeEditTaskPath), CortexErrorCodes::InvalidField);
	Refuse(TEXT("global slot with a state"), Tree.AddParams(TEXT("global_task"), NodeEditTaskPath, TEXT("Root/A")), CortexErrorCodes::InvalidField);
	Refuse(TEXT("single_task under a multi-task schema"), Tree.AddParams(TEXT("single_task"), NodeEditTaskPath, TEXT("Root/A")), CortexErrorCodes::InvalidOperation);
	Refuse(TEXT("unknown class"), Tree.AddParams(TEXT("task"), TEXT("/Game/Temp/Nope.Nope_C"), TEXT("Root/A")), CortexErrorCodes::InvalidField);
	Refuse(TEXT("base struct without instance data"),
		Tree.AddParams(TEXT("task"), TEXT("/Script/StateTreeModule.StateTreeTaskCommonBase"), TEXT("Root/A")), CortexErrorCodes::InvalidField);
	Refuse(TEXT("task on a group state"), Tree.AddParams(TEXT("task"), NodeEditTaskPath, TEXT("Root/Group")), CortexErrorCodes::InvalidOperation);
	TSharedPtr<FJsonObject> OutOfRange = Tree.AddParams(TEXT("task"), NodeEditTaskPath, TEXT("Root/A"));
	OutOfRange->SetNumberField(TEXT("index"), 1);
	Refuse(TEXT("index out of range"), OutOfRange, CortexErrorCodes::InvalidField);

	const bool bWasDirty = Tree.Context.StateTree->GetOutermost()->IsDirty();
	TSharedPtr<FJsonObject> DryRun = Tree.AddParams(TEXT("task"), NodeEditTaskPath, TEXT("Root/A"));
	DryRun->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Planned = Tree.Run(TEXT("add_node"), DryRun);
	TestTrue(FString::Printf(TEXT("dry run succeeds (%s)"), *Planned.ErrorMessage), Planned.bSuccess);
	TestEqual(TEXT("dry run changes nothing"), Tree.ContentHash(), Hash);
	TestEqual(TEXT("dry run keeps the dirty flag"), Tree.Context.StateTree->GetOutermost()->IsDirty(), bWasDirty);

	// The context task needs a schema context the test schema does not provide: a real compile failure.
	AddExpectedError(TEXT("Failed to compile"), EAutomationExpectedErrorFlags::Contains, 0);
	AddExpectedError(TEXT("context"), EAutomationExpectedErrorFlags::Contains, 0);
	TSharedPtr<FJsonObject> Failing = Tree.AddParams(TEXT("task"), NodeEditContextTaskPath, TEXT("Root/A"));
	Failing->SetBoolField(TEXT("compile"), true);
	const FCortexCommandResult Rolled = Tree.Run(TEXT("add_node"), Failing);
	TestEqual(TEXT("compile failure code"), Rolled.ErrorCode, CortexErrorCodes::CompileFailed);
	TestEqual(TEXT("compile failure keeps the content"), Tree.ContentHash(), Hash);
	const TSharedPtr<FJsonObject>* CompileDetails = nullptr;
	if (TestTrue(TEXT("compile details are returned"),
		Rolled.ErrorDetails.IsValid() && Rolled.ErrorDetails->TryGetObjectField(TEXT("compile"), CompileDetails)))
	{
		TestEqual(TEXT("compile fingerprint describes the restored content"),
			(*CompileDetails)->GetObjectField(TEXT("fingerprint"))->GetNumberField(TEXT("editor_content_hash")),
			static_cast<double>(Hash));
	}
	TestEqual(TEXT("compile failure leaves no node"), Tree.NodeCount(), 0);
	TestEqual(TEXT("compile failure keeps the dirty flag"), Tree.Context.StateTree->GetOutermost()->IsDirty(), bWasDirty);

	FNodeEditTree Restricted;
	if (!Restricted.Build(*this, TEXT("/Script/CortexStateTree.CortexStateTreeRestrictedSchema")))
	{
		return false;
	}
	const auto RefuseRestricted = [this, &Restricted](const TCHAR* What, const TSharedPtr<FJsonObject>& Params, const FString& Code)
	{
		const FCortexCommandResult Result = Restricted.Run(TEXT("add_node"), Params);
		TestFalse(What, Result.bSuccess);
		TestEqual(FString::Printf(TEXT("%s: code"), What), Result.ErrorCode, Code);
	};
	RefuseRestricted(TEXT("task under a single-task schema"),
		Restricted.AddParams(TEXT("task"), NodeEditTaskPath, TEXT("Root/A")), CortexErrorCodes::InvalidOperation);
	RefuseRestricted(TEXT("evaluator the schema disallows"),
		Restricted.AddParams(TEXT("evaluator"), NodeEditEvaluatorPath), CortexErrorCodes::InvalidOperation);
	TSharedPtr<FJsonObject> Single = Restricted.AddParams(TEXT("single_task"), NodeEditTaskPath, TEXT("Root/A"));
	Single->SetBoolField(TEXT("compile"), true);
	const FGuid SingleId = Restricted.Add(*this, Single);
	FCortexSTNodeLocation Location;
	TestTrue(TEXT("single task survives compile and is named after its state"),
		CortexST::FindEditorNode(Restricted.Context, SingleId, Location) && Location.Node->GetName() == FName(TEXT("A")));
	RefuseRestricted(TEXT("occupied single_task"),
		Restricted.AddParams(TEXT("single_task"), NodeEditTaskPath, TEXT("Root/A")), CortexErrorCodes::InvalidOperation);

	// Stored content the compile would silently delete: the call is refused before compiling and the content stays.
	FStateTreeEditorNode& Stray = Restricted.Context.EditorData->Evaluators.AddDefaulted_GetRef();
	Stray.Node.InitializeAs<FCortexSTTestNativeEvaluator>();
	Stray.ID = FGuid::NewGuid();
	Stray.Instance.InitializeAs<FCortexSTTestEvaluatorInstanceData>();
	const FGuid StrayId = Stray.ID;
	TSharedPtr<FJsonObject> Blocked = Restricted.AddParams(TEXT("single_task"), NodeEditTaskPath, TEXT("Root/B"));
	Blocked->SetBoolField(TEXT("compile"), true);
	const int32 CountBefore = Restricted.NodeCount();
	RefuseRestricted(TEXT("compile that would discard content"), Blocked, CortexErrorCodes::VerificationFailed);
	TestEqual(TEXT("nothing added or discarded"), Restricted.NodeCount(), CountBefore);
	TestTrue(TEXT("the disallowed evaluator is still stored"),
		CortexST::FindEditorNode(Restricted.Context, StrayId, Location));
	return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeNodeEditDescribeClassTest,
	"Cortex.StateTree.NodeEdit.DescribeClass",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexStateTreeNodeEditDescribeClassTest::RunTest(const FString& Parameters)
{
	FNodeEditTree Tree;
	UBlueprint* Blueprint = CortexSTTest::MakeTaskBlueprint(Tree.Folder, TEXT("BP_Task"), UStateTreeTaskBlueprintBase::StaticClass(),
		{ { FName(TEXT("Delay")), UEdGraphSchema_K2::PC_Int, FString(), FString(), true } });
	Tree.ExtraAssets.Add(Tree.Folder / TEXT("BP_Task"));
	if (!TestTrue(TEXT("Blueprint class is created"), Blueprint != nullptr && Blueprint->GeneratedClass != nullptr)
		|| !Tree.Build(*this))
	{
		return false;
	}

	const auto Describe = [&Tree](const TCHAR* Slot, const FString& Class, const FString& Schema, const FString& Asset)
	{
		TSharedPtr<FJsonObject> Params = CortexStateTreeTest::Params();
		Params->SetStringField(TEXT("slot"), Slot);
		Params->SetStringField(TEXT("class"), Class);
		if (Class.IsEmpty())
		{
			Params->RemoveField(TEXT("class"));
		}
		if (!Schema.IsEmpty())
		{
			Params->SetStringField(TEXT("schema_class"), Schema);
		}
		if (!Asset.IsEmpty())
		{
			Params->SetStringField(TEXT("asset_path"), Asset);
		}
		return Tree.Run(TEXT("describe_node_class"), Params);
	};
	const auto HasName = [](const FCortexCommandResult& Result, const TCHAR* Field, const TCHAR* Name)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		return Result.Data.IsValid() && Result.Data->TryGetArrayField(Field, Values)
			&& Values->ContainsByPredicate([Name](const TSharedPtr<FJsonValue>& Value) { return Value->AsString() == Name; });
	};
	const FString Schema = CortexStateTreeTest::GetTestSchemaClassPath();
	const uint32 Before = Tree.ContentHash();
	const bool bWasDirty = Tree.Context.StateTree->GetOutermost()->IsDirty();

	const FCortexCommandResult Native = Describe(TEXT("task"), NodeEditTaskPath, Schema, FString());
	TestTrue(FString::Printf(TEXT("native task is described from a schema class (%s)"), *Native.ErrorMessage), Native.bSuccess);
	TestTrue(TEXT("instance properties are listed"), HasName(Native, TEXT("instance_properties"), TEXT("Count")));

	const FCortexCommandResult ByAsset = Describe(TEXT("enter_condition"), NodeEditConditionPath, FString(), Tree.AssetPath);
	TestTrue(FString::Printf(TEXT("condition is described from an asset (%s)"), *ByAsset.ErrorMessage), ByAsset.bSuccess);

	const FCortexCommandResult Scripted = Describe(TEXT("global_task"), Blueprint->GeneratedClass->GetPathName(), Schema, FString());
	TestTrue(FString::Printf(TEXT("Blueprint task is described (%s)"), *Scripted.ErrorMessage), Scripted.bSuccess);
	TestTrue(TEXT("Blueprint variables are listed"), HasName(Scripted, TEXT("instance_properties"), TEXT("Delay")));
	TestEqual(TEXT("describing changes nothing"), Tree.ContentHash(), Before);
	TestEqual(TEXT("describing does not dirty the asset"), Tree.Context.StateTree->GetOutermost()->IsDirty(), bWasDirty);

	// The same input is refused with the same error as add_node, which shares the type rules.
	const auto SameAsAdd = [this, &Tree, &Describe, &Schema](const TCHAR* Slot, const FString& Class)
	{
		const FCortexCommandResult Described = Describe(Slot, Class, Schema, FString());
		const FCortexCommandResult Added = Tree.Run(TEXT("add_node"), Tree.AddParams(Slot, Class, TEXT("Root/A")));
		TestFalse(FString::Printf(TEXT("describe refuses %s in %s"), *Class, Slot), Described.bSuccess);
		TestEqual(TEXT("same code as add_node"), Described.ErrorCode, Added.ErrorCode);
		TestEqual(TEXT("same message as add_node"), Described.ErrorMessage, Added.ErrorMessage);
	};
	SameAsAdd(TEXT("task"), TEXT("/Script/CortexStateTree.NoSuchTask"));
	SameAsAdd(TEXT("task"), NodeEditConditionPath);

	TestEqual(TEXT("a slot the schema disallows is refused"),
		Describe(TEXT("evaluator"), NodeEditEvaluatorPath,
			TEXT("/Script/CortexStateTree.CortexStateTreeRestrictedSchema"), FString()).ErrorCode,
		CortexErrorCodes::InvalidOperation);
	TestTrue(TEXT("a slot can be checked without a class"),
		Describe(TEXT("evaluator"), FString(), Schema, FString()).bSuccess);
	TestEqual(TEXT("a disallowed slot is refused without a class"),
		Describe(TEXT("evaluator"), FString(), TEXT("/Script/CortexStateTree.CortexStateTreeRestrictedSchema"), FString()).ErrorCode,
		CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("both schema_class and asset_path are refused"),
		Describe(TEXT("task"), NodeEditTaskPath, Schema, Tree.AssetPath).ErrorCode, CortexErrorCodes::InvalidField);
	TestEqual(TEXT("neither schema_class nor asset_path is refused"),
		Describe(TEXT("task"), NodeEditTaskPath, FString(), FString()).ErrorCode, CortexErrorCodes::InvalidField);
	TestFalse(TEXT("an unknown schema is refused"),
		Describe(TEXT("task"), NodeEditTaskPath, TEXT("/Script/NoSuchModule.NoSuchSchema"), FString()).bSuccess);
	return true;
}
#endif
