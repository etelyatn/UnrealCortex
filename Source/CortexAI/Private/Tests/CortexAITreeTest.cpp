#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "BehaviorTree/BTCompositeNode.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/BTTaskNode.h"
#include "BehaviorTree/BehaviorTreeTypes.h"
#include "BehaviorTree/Composites/BTComposite_Selector.h"
#include "BehaviorTree/Composites/BTComposite_Sequence.h"
#include "BehaviorTree/Decorators/BTDecorator_Cooldown.h"
#include "BehaviorTree/Decorators/BTDecorator_ForceSuccess.h"
#include "BehaviorTree/Tasks/BTTask_BlueprintBase.h"
#include "BehaviorTree/Tasks/BTTask_MoveTo.h"
#include "BehaviorTree/Tasks/BTTask_Wait.h"
#include "BehaviorTreeGraph.h"
#include "EdGraphSchema_BehaviorTree.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Tests/CortexAITestUtils.h"

namespace CortexAITreeTests
{
	using namespace CortexAITest;

	struct FAdded
	{
		FString Id;
		FCortexCommandResult Result;
	};

	TSharedPtr<FJsonObject> NodeParams(FFixture& Fixture, const UBehaviorTree* Tree, const FString& NodeId)
	{
		TSharedPtr<FJsonObject> Result = Fixture.WriteParams(Tree);
		Result->SetStringField(TEXT("node"), NodeId);
		return Result;
	}

	TSharedPtr<FJsonObject> AddParams(
		FFixture& Fixture, const UBehaviorTree* Tree, const FString& Parent, const TCHAR* Kind, const FString& Class,
		const TSharedPtr<FJsonObject>& Properties = nullptr, int32 Index = INDEX_NONE)
	{
		TSharedPtr<FJsonObject> Result = Fixture.WriteParams(Tree);
		Result->SetStringField(TEXT("parent"), Parent);
		Result->SetStringField(TEXT("kind"), Kind);
		Result->SetStringField(TEXT("class"), Class);
		if (Properties.IsValid())
		{
			Result->SetObjectField(TEXT("properties"), Properties);
		}
		if (Index != INDEX_NONE)
		{
			Result->SetNumberField(TEXT("index"), Index);
		}
		return Result;
	}

	FAdded Add(
		FAutomationTestBase& Test, FFixture& Fixture, const UBehaviorTree* Tree, const FString& Parent, const TCHAR* Kind,
		const FString& Class, const TSharedPtr<FJsonObject>& Properties = nullptr, int32 Index = INDEX_NONE)
	{
		FAdded Added;
		Added.Result = Fixture.Run(TEXT("add_node"), AddParams(Fixture, Tree, Parent, Kind, Class, Properties, Index));
		Test.TestTrue(FString::Printf(TEXT("add %s %s: %s"), Kind, *Class, *Added.Result.ErrorMessage), Added.Result.bSuccess);
		Added.Id = String(Added.Result.Data, TEXT("node_id"));
		return Added;
	}

	TSharedPtr<FJsonObject> Props(std::initializer_list<TPair<const TCHAR*, const TCHAR*>> Values)
	{
		TSharedPtr<FJsonObject> Result = Params();
		for (const TPair<const TCHAR*, const TCHAR*>& Value : Values)
		{
			Result->SetStringField(Value.Key, Value.Value);
		}
		return Result;
	}

	/** Node names of a composite's children in runtime execution order. */
	FString ChildNames(const UBTCompositeNode* Composite)
	{
		TArray<FString> Names;
		if (Composite)
		{
			for (const FBTCompositeChild& Child : Composite->Children)
			{
				const UBTNode* Node = Child.ChildTask ? static_cast<const UBTNode*>(Child.ChildTask) : Child.ChildComposite;
				Names.Add(Node ? Node->NodeName : TEXT("<null>"));
			}
		}
		return FString::Join(Names, TEXT(","));
	}

	TSharedPtr<FJsonObject> ReadTree(FFixture& Fixture, const UBehaviorTree* Tree)
	{
		return Fixture.Run(TEXT("get_tree"), AssetParams(Tree->GetPathName())).Data;
	}

	double ContentHash(FFixture& Fixture, const UBehaviorTree* Tree)
	{
		double Value = 0.0;
		const TSharedPtr<FJsonObject> Fingerprint = Fixture.Fingerprint(Tree);
		if (Fingerprint.IsValid())
		{
			Fingerprint->TryGetNumberField(TEXT("content_hash"), Value);
		}
		return Value;
	}

	UBehaviorTree* NewTree(FFixture& Fixture, const TCHAR* Name, UBlackboardData* Blackboard)
	{
		UBehaviorTree* Tree = Fixture.NewAsset<UBehaviorTree>(Name);
		Tree->BlackboardAsset = Blackboard;
		return Tree;
	}

	UBlackboardData* NewBlackboard(FFixture& Fixture)
	{
		UBlackboardData* Blackboard = Fixture.NewAsset<UBlackboardData>(TEXT("BB_Test"));
		FFixture::AddActorKey(Blackboard, TEXT("Target"));
		FFixture::AddKey<UBlackboardKeyType_Bool>(Blackboard, TEXT("Flag"));
		return Blackboard;
	}

	UBlueprint* NewTaskBlueprint(FFixture& Fixture)
	{
		const FString PackageName = Fixture.Root / TEXT("BTT_UseKey");
		UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
			UBTTask_BlueprintBase::StaticClass(), CreatePackage(*PackageName), TEXT("BTT_UseKey"),
			BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		FEdGraphPinType PinType;
		PinType.PinCategory = UEdGraphSchema_K2::PC_Struct;
		PinType.PinSubCategoryObject = FBlackboardKeySelector::StaticStruct();
		FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("SubjectKey"), PinType);
		FBlueprintEditorUtils::SetBlueprintOnlyEditableFlag(Blueprint, TEXT("SubjectKey"), false);
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		Fixture.Track(Blueprint);
		// A tree saved against an unsaved class loses that node on reload.
		FFixture::Save(Blueprint);
		return Blueprint;
	}

	uint8 ByteValue(const UObject* Object, const TCHAR* Name)
	{
		const FByteProperty* Property = FindFProperty<FByteProperty>(Object->GetClass(), Name);
		return Property ? Property->GetPropertyValue_InContainer(Object) : 255;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAITreeAuthorTest,
	"Cortex.AI.Tree.AuthorFromEmpty",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAITreeAuthorTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAITreeTests;
	FFixture Fixture;
	Fixture.NewAsset<UBlackboardData>(TEXT("BB_Decoy"));
	UBlackboardData* Blackboard = NewBlackboard(Fixture);
	UBehaviorTree* Tree = NewTree(Fixture, TEXT("BT_Author"), Blackboard);
	const FString TreePath = Tree->GetPathName();

	const TSharedPtr<FJsonObject> Empty = ReadTree(Fixture, Tree);
	TestFalse(TEXT("fresh tree has no graph"), Bool(Empty, TEXT("has_graph")));
	TestEqual(TEXT("fresh tree has no nodes"), Int(Empty, TEXT("node_count")), 0);

	const FString Selector = Add(*this, Fixture, Tree, TEXT("root"), TEXT("composite"), TEXT("BTComposite_Selector")).Id;
	TestTrue(TEXT("graph creation keeps the blackboard"), Tree->BlackboardAsset == Blackboard);
	const FString Sequence = Add(*this, Fixture, Tree, Selector, TEXT("composite"), TEXT("BTComposite_Sequence")).Id;
	TSharedPtr<FJsonObject> MoveProperties = Props({ {TEXT("BlackboardKey"), TEXT("Target")} });
	MoveProperties->SetNumberField(TEXT("AcceptableRadius"), 120);
	const FString MoveTo = Add(*this, Fixture, Tree, Sequence, TEXT("task"), TEXT("BTTask_MoveTo"), MoveProperties).Id;
	const FString Decorator = Add(*this, Fixture, Tree, Sequence, TEXT("decorator"), TEXT("BTDecorator_Blackboard"),
		Props({ {TEXT("BlackboardKey"), TEXT("Flag")}, {TEXT("BasicOperation"), TEXT("NotSet")}, {TEXT("FlowAbortMode"), TEXT("Self")} })).Id;
	const FString Service = Add(*this, Fixture, Tree, Sequence, TEXT("service"), TEXT("BTService_DefaultFocus"), Props({ {TEXT("BlackboardKey"), TEXT("Target")} })).Id;

	const FCortexCommandResult Validation = Fixture.Run(TEXT("validate"), AssetParams(TreePath));
	TestTrue(TEXT("validate: valid"), Bool(Validation.Data, TEXT("valid")));
	TestTrue(TEXT("validate: compiled"), Bool(Validation.Data, TEXT("compiled")));

	if (!TestTrue(TEXT("runtime root is the selector"), Tree->RootNode && Tree->RootNode->IsA<UBTComposite_Selector>())
		|| !TestEqual(TEXT("one runtime child"), Tree->RootNode->Children.Num(), 1))
	{
		return true;
	}
	const FBTCompositeChild& Branch = Tree->RootNode->Children[0];
	if (!TestTrue(TEXT("child is the sequence"), Branch.ChildComposite && Branch.ChildComposite->IsA<UBTComposite_Sequence>()))
	{
		return true;
	}
	if (TestEqual(TEXT("one runtime decorator"), Branch.Decorators.Num(), 1))
	{
		TestEqual(TEXT("decorator operation follows BasicOperation"),
			static_cast<int32>(ByteValue(Branch.Decorators[0], TEXT("OperationType"))), static_cast<int32>(EBasicKeyOperation::NotSet));
		TestEqual(TEXT("abort mode"), static_cast<int32>(Branch.Decorators[0]->GetFlowAbortMode()), static_cast<int32>(EBTFlowAbortMode::Self));
	}
	TestEqual(TEXT("one runtime service"), Branch.ChildComposite->Services.Num(), 1);
	const UBTTask_MoveTo* MoveTask = Branch.ChildComposite->Children.Num() == 1
		? Cast<UBTTask_MoveTo>(Branch.ChildComposite->Children[0].ChildTask.Get()) : nullptr;
	if (TestNotNull(TEXT("runtime MoveTo"), MoveTask))
	{
		const FStructProperty* Property = FindFProperty<FStructProperty>(UBTTask_MoveTo::StaticClass(), TEXT("BlackboardKey"));
		const FBlackboardKeySelector* KeySelector = Property->ContainerPtrToValuePtr<FBlackboardKeySelector>(MoveTask);
		TestEqual(TEXT("selected key"), KeySelector->SelectedKeyName, FName(TEXT("Target")));
		TestTrue(TEXT("key id resolved"), KeySelector->IsSet());
	}

	const TSharedPtr<FJsonObject> Read = ReadTree(Fixture, Tree);
	TestEqual(TEXT("blackboard path"), String(Read, TEXT("blackboard")), Blackboard->GetPathName());
	TestEqual(TEXT("node count"), Int(Read, TEXT("node_count")), 5);
	const TSharedPtr<FJsonObject> RootJson = Object(Read, TEXT("root"));
	TestEqual(TEXT("root id"), String(RootJson, TEXT("node_id")), Selector);
	TestEqual(TEXT("root class"), String(RootJson, TEXT("class")), TEXT("BTComposite_Selector"));
	const TArray<TSharedPtr<FJsonObject>> Children = Objects(RootJson, TEXT("children"));
	if (!TestEqual(TEXT("hierarchy child"), Children.Num(), 1))
	{
		return true;
	}
	TestEqual(TEXT("sequence id"), String(Children[0], TEXT("node_id")), Sequence);
	const TArray<TSharedPtr<FJsonObject>> Decorators = Objects(Children[0], TEXT("decorators"));
	const TArray<TSharedPtr<FJsonObject>> Services = Objects(Children[0], TEXT("services"));
	const TArray<TSharedPtr<FJsonObject>> Tasks = Objects(Children[0], TEXT("children"));
	TestTrue(TEXT("decorator listed"), Decorators.Num() == 1 && String(Decorators[0], TEXT("node_id")) == Decorator);
	TestTrue(TEXT("service listed"), Services.Num() == 1 && String(Services[0], TEXT("node_id")) == Service);
	if (TestTrue(TEXT("task listed"), Tasks.Num() == 1 && String(Tasks[0], TEXT("node_id")) == MoveTo))
	{
		TestEqual(TEXT("node type"), String(Tasks[0], TEXT("node_type")), TEXT("task"));
		const TArray<TSharedPtr<FJsonObject>> Keys = Objects(Tasks[0], TEXT("blackboard_keys"));
		TestTrue(TEXT("key reference reported"), Keys.Num() == 1
			&& String(Keys[0], TEXT("property")) == TEXT("BlackboardKey") && String(Keys[0], TEXT("key")) == TEXT("Target"));

		const TSharedPtr<FJsonObject> Properties = Object(Tasks[0], TEXT("properties"));
		TestEqual(TEXT("key selector reads as its key name"), String(Properties, TEXT("BlackboardKey")), TEXT("Target"));
		const TSharedPtr<FJsonObject> Radius = Object(Properties, TEXT("AcceptableRadius"));
		TestTrue(TEXT("struct values are readable"), Radius.IsValid() && Radius->GetNumberField(TEXT("DefaultValue")) == 120.0);
		TestTrue(TEXT("only editable properties"), Properties.IsValid()
			&& !Properties->HasField(TEXT("TreeAsset")) && !Properties->HasField(TEXT("ParentNode")));

		TSharedPtr<FJsonObject> RoundTrip = NodeParams(Fixture, Tree, MoveTo);
		RoundTrip->SetObjectField(TEXT("properties"), Properties);
		RoundTrip->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Accepted = Fixture.Run(TEXT("set_node_properties"), RoundTrip);
		TestTrue(TEXT("read properties are writable: ") + Accepted.ErrorMessage, Accepted.bSuccess);
	}

	TSharedPtr<FJsonObject> Narrow = AssetParams(TreePath);
	Narrow->SetStringField(TEXT("node"), Sequence);
	Narrow->SetBoolField(TEXT("include_properties"), false);
	const FCortexCommandResult Subtree = Fixture.Run(TEXT("get_tree"), Narrow);
	const TSharedPtr<FJsonObject> SubtreeRoot = Object(Subtree.Data, TEXT("root"));
	TestEqual(TEXT("subtree starts at the node"), String(SubtreeRoot, TEXT("node_id")), Sequence);
	TestEqual(TEXT("subtree node count"), Int(Subtree.Data, TEXT("node_count")), 4);
	TestTrue(TEXT("properties omitted"), SubtreeRoot.IsValid() && !SubtreeRoot->HasField(TEXT("properties")));
	Narrow->SetStringField(TEXT("node"), TEXT("00000000-0000-0000-0000-000000000001"));
	TestEqual(TEXT("unknown subtree"), Fixture.Run(TEXT("get_tree"), Narrow).ErrorCode, CortexErrorCodes::NodeNotFound);

	TSharedPtr<FJsonObject> Touch = NodeParams(Fixture, Tree, Sequence);
	Touch->SetObjectField(TEXT("properties"), Props({ {TEXT("NodeName"), TEXT("Sequence")} }));
	const TSharedPtr<FJsonObject> Echo = Object(Fixture.Run(TEXT("set_node_properties"), Touch).Data, TEXT("node"));
	TestTrue(TEXT("write readback omits the subtree"), Echo.IsValid() && !Echo->HasField(TEXT("children")));

	const UBlueprint* TaskBlueprint = NewTaskBlueprint(Fixture);
	Add(*this, Fixture, Tree, Sequence, TEXT("task"), TaskBlueprint->GetPathName(), Props({ {TEXT("SubjectKey"), TEXT("Target")} }));
	const FCortexCommandResult BlueprintValidation = Fixture.Run(TEXT("validate"), AssetParams(TreePath));
	TestTrue(TEXT("validate with Blueprint task"), Bool(BlueprintValidation.Data, TEXT("valid")) && Bool(BlueprintValidation.Data, TEXT("compiled")));
	const UBTCompositeNode* RuntimeSequence = Tree->RootNode->Children[0].ChildComposite;
	TestTrue(TEXT("runtime Blueprint task"), RuntimeSequence->Children.Num() == 2
		&& RuntimeSequence->Children[1].ChildTask && RuntimeSequence->Children[1].ChildTask->GetClass() == TaskBlueprint->GeneratedClass);

	TSharedPtr<FJsonObject> Rename = NodeParams(Fixture, Tree, Sequence);
	Rename->SetObjectField(TEXT("properties"), Props({ {TEXT("NodeName"), TEXT("Chase")} }));
	Rename->SetBoolField(TEXT("save"), true);
	const FCortexCommandResult Saved = Fixture.Run(TEXT("set_node_properties"), Rename);
	TestTrue(TEXT("saved: ") + Saved.ErrorMessage, Saved.bSuccess && Bool(Saved.Data, TEXT("saved")));

	const double HashBeforeReload = ContentHash(Fixture, Tree);
	const FString PackageName = Tree->GetOutermost()->GetName();
	if (!TestTrue(TEXT("unloaded"), FFixture::Unload({ PackageName })))
	{
		return true;
	}
	UBehaviorTree* Reloaded = LoadObject<UBehaviorTree>(nullptr, *TreePath);
	if (!TestNotNull(TEXT("reloaded"), Reloaded))
	{
		return true;
	}
	const TSharedPtr<FJsonObject> ReloadedRead = ReadTree(Fixture, Reloaded);
	TestEqual(TEXT("node count after reload"), Int(ReloadedRead, TEXT("node_count")), 6);
	TestEqual(TEXT("ids survive reload"), String(Object(ReloadedRead, TEXT("root")), TEXT("node_id")), Selector);
	TestEqual(TEXT("content hash survives reload"), ContentHash(Fixture, Reloaded), HashBeforeReload);
	TestEqual(TEXT("name persisted"), ChildNames(Reloaded->RootNode), TEXT("Chase"));
	TestTrue(TEXT("Blueprint task persisted"), Reloaded->RootNode && Reloaded->RootNode->Children.Num() == 1
		&& Reloaded->RootNode->Children[0].ChildComposite->Children.Num() == 2
		&& Reloaded->RootNode->Children[0].ChildComposite->Children[1].ChildTask);

	const FCortexCommandResult Listed = Fixture.Run(TEXT("list_trees"), [&Fixture]()
	{
		TSharedPtr<FJsonObject> Result = Params();
		Result->SetStringField(TEXT("path_filter"), Fixture.Root);
		return Result;
	}());
	const TArray<TSharedPtr<FJsonObject>> Trees = Objects(Listed.Data, TEXT("trees"));
	TestTrue(TEXT("listed"), Trees.Num() == 1 && String(Trees[0], TEXT("asset_path")) == TreePath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAITreeMoveRemoveTest,
	"Cortex.AI.Tree.MoveRemoveUndo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAITreeMoveRemoveTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAITreeTests;
	FFixture Fixture;
	UBehaviorTree* Tree = NewTree(Fixture, TEXT("BT_Move"), NewBlackboard(Fixture));

	const FString Root = Add(*this, Fixture, Tree, TEXT("root"), TEXT("composite"), TEXT("BTComposite_Sequence")).Id;
	auto AddWait = [&](const FString& Parent, const TCHAR* Name, int32 Index = INDEX_NONE)
	{
		return Add(*this, Fixture, Tree, Parent, TEXT("task"), TEXT("BTTask_Wait"), Props({ {TEXT("NodeName"), Name} }), Index).Id;
	};
	auto Move = [&](const FString& Node, const FString& Parent, int32 Index = INDEX_NONE)
	{
		TSharedPtr<FJsonObject> Result = NodeParams(Fixture, Tree, Node);
		Result->SetStringField(TEXT("new_parent"), Parent);
		if (Index != INDEX_NONE)
		{
			Result->SetNumberField(TEXT("index"), Index);
		}
		return Fixture.Run(TEXT("move_node"), Result);
	};
	const FString A = AddWait(Root, TEXT("A"));
	const FString B = AddWait(Root, TEXT("B"));
	const FString C = AddWait(Root, TEXT("C"));
	TestEqual(TEXT("append order"), ChildNames(Tree->RootNode), TEXT("A,B,C"));

	const FCortexCommandResult Reorder = Move(C, Root, 0);
	TestTrue(TEXT("reorder: ") + Reorder.ErrorMessage, Reorder.bSuccess);
	TestEqual(TEXT("reordered"), ChildNames(Tree->RootNode), TEXT("C,A,B"));
	TestTrue(TEXT("undo reorder"), GEditor->UndoTransaction());
	TestEqual(TEXT("undo restores order"), ChildNames(Tree->RootNode), TEXT("A,B,C"));

	AddWait(Root, TEXT("D"), 1);
	TestEqual(TEXT("insert in the middle"), ChildNames(Tree->RootNode), TEXT("A,D,B,C"));

	const FString Sub = Add(*this, Fixture, Tree, Root, TEXT("composite"), TEXT("BTComposite_Selector"), Props({ {TEXT("NodeName"), TEXT("Sub")} })).Id;
	TestTrue(TEXT("move into subtree"), Move(A, Sub).bSuccess);
	TestEqual(TEXT("left the root"), ChildNames(Tree->RootNode), TEXT("D,B,C,Sub"));
	const FString Inner = Add(*this, Fixture, Tree, Sub, TEXT("composite"), TEXT("BTComposite_Sequence"), Props({ {TEXT("NodeName"), TEXT("Inner")} })).Id;
	TestEqual(TEXT("cycle refused"), Move(Sub, Inner).ErrorCode, CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("root composite cannot move"), Move(Root, Sub).ErrorCode, CortexErrorCodes::InvalidOperation);

	const FCortexCommandResult Removed = Fixture.Run(TEXT("remove_node"), NodeParams(Fixture, Tree, Sub));
	TestTrue(TEXT("remove subtree: ") + Removed.ErrorMessage, Removed.bSuccess);
	const TArray<TSharedPtr<FJsonValue>>* RemovedIds = nullptr;
	TestTrue(TEXT("removed ids cover the subtree"), Removed.Data.IsValid()
		&& Removed.Data->TryGetArrayField(TEXT("removed_node_ids"), RemovedIds) && RemovedIds->Num() == 3);
	TestEqual(TEXT("subtree gone"), ChildNames(Tree->RootNode), TEXT("D,B,C"));
	TestTrue(TEXT("undo remove"), GEditor->UndoTransaction());
	TestEqual(TEXT("undo restores subtree"), ChildNames(Tree->RootNode), TEXT("D,B,C,Sub"));
	TestEqual(TEXT("restored grandchildren"), ChildNames(Tree->RootNode->Children[3].ChildComposite), TEXT("A,Inner"));

	const FString Cooldown = Add(*this, Fixture, Tree, B, TEXT("decorator"), TEXT("BTDecorator_Cooldown")).Id;
	const FString Force = Add(*this, Fixture, Tree, B, TEXT("decorator"), TEXT("BTDecorator_ForceSuccess")).Id;
	TestTrue(TEXT("reorder decorators"), Move(Force, B, 0).bSuccess);
	const TArray<TObjectPtr<UBTDecorator>>& OnB = Tree->RootNode->Children[1].Decorators;
	TestTrue(TEXT("decorator order"), OnB.Num() == 2 && OnB[0]->IsA<UBTDecorator_ForceSuccess>() && OnB[1]->IsA<UBTDecorator_Cooldown>());
	TestTrue(TEXT("move decorator to another node"), Move(Cooldown, C).bSuccess);
	TestEqual(TEXT("left B"), Tree->RootNode->Children[1].Decorators.Num(), 1);
	TestTrue(TEXT("arrived on C"), Tree->RootNode->Children[2].Decorators.Num() == 1
		&& Tree->RootNode->Children[2].Decorators[0]->IsA<UBTDecorator_Cooldown>());
	TestEqual(TEXT("task cannot host a child"), Move(B, C).ErrorCode, CortexErrorCodes::InvalidOperation);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAITreeSimpleParallelTest,
	"Cortex.AI.Tree.SimpleParallel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAITreeSimpleParallelTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAITreeTests;
	FFixture Fixture;
	UBehaviorTree* Tree = NewTree(Fixture, TEXT("BT_Parallel"), NewBlackboard(Fixture));
	const FString TreePath = Tree->GetPathName();

	const FString Parallel = Add(*this, Fixture, Tree, TEXT("root"), TEXT("composite"), TEXT("BTComposite_SimpleParallel")).Id;
	TestFalse(TEXT("empty parallel is invalid"), Bool(Fixture.Run(TEXT("validate"), AssetParams(TreePath)).Data, TEXT("valid")));

	TestEqual(TEXT("main slot takes tasks only"),
		Fixture.Run(TEXT("add_node"), AddParams(Fixture, Tree, Parallel, TEXT("composite"), TEXT("BTComposite_Sequence"), nullptr, 0)).ErrorCode,
		CortexErrorCodes::InvalidOperation);
	const FString Main = Add(*this, Fixture, Tree, Parallel, TEXT("task"), TEXT("BTTask_Wait"), Props({ {TEXT("NodeName"), TEXT("Main")} }), 0).Id;
	Add(*this, Fixture, Tree, Parallel, TEXT("composite"), TEXT("BTComposite_Sequence"), Props({ {TEXT("NodeName"), TEXT("Background")} }), 1);
	TestEqual(TEXT("main then background"), ChildNames(Tree->RootNode), TEXT("Main,Background"));
	TestEqual(TEXT("third branch refused"),
		Fixture.Run(TEXT("add_node"), AddParams(Fixture, Tree, Parallel, TEXT("task"), TEXT("BTTask_Wait"))).ErrorCode,
		CortexErrorCodes::InvalidOperation);
	TestTrue(TEXT("complete parallel is valid"), Bool(Fixture.Run(TEXT("validate"), AssetParams(TreePath)).Data, TEXT("valid")));

	TestTrue(TEXT("remove main"), Fixture.Run(TEXT("remove_node"), NodeParams(Fixture, Tree, Main)).bSuccess);
	TestFalse(TEXT("missing main task is invalid"), Bool(Fixture.Run(TEXT("validate"), AssetParams(TreePath)).Data, TEXT("valid")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAITreeRefusalTest,
	"Cortex.AI.Tree.GuardsAndRefusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAITreeRefusalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAITreeTests;
	FFixture Fixture;
	UBlackboardData* Blackboard = NewBlackboard(Fixture);
	UBehaviorTree* Tree = NewTree(Fixture, TEXT("BT_Refuse"), Blackboard);
	const FString TreePath = Tree->GetPathName();

	const FString Root = Add(*this, Fixture, Tree, TEXT("root"), TEXT("composite"), TEXT("BTComposite_Selector")).Id;
	const FString Branch = Add(*this, Fixture, Tree, Root, TEXT("composite"), TEXT("BTComposite_Sequence")).Id;
	const FString Wait = Add(*this, Fixture, Tree, Root, TEXT("task"), TEXT("BTTask_Wait"), Props({ {TEXT("NodeName"), TEXT("Wait")} })).Id;

	struct FWrite
	{
		const TCHAR* Command;
		TFunction<TSharedPtr<FJsonObject>()> Make;
	};
	const TArray<FWrite> Writes = {
		{ TEXT("add_node"), [&] { return AddParams(Fixture, Tree, Root, TEXT("task"), TEXT("BTTask_Wait")); } },
		{ TEXT("remove_node"), [&] { return NodeParams(Fixture, Tree, Wait); } },
		{ TEXT("move_node"), [&]
			{
				TSharedPtr<FJsonObject> Result = NodeParams(Fixture, Tree, Wait);
				Result->SetStringField(TEXT("new_parent"), Branch);
				return Result;
			} },
		{ TEXT("set_node_properties"), [&]
			{
				TSharedPtr<FJsonObject> Result = NodeParams(Fixture, Tree, Wait);
				Result->SetObjectField(TEXT("properties"), Props({ {TEXT("NodeName"), TEXT("Renamed")} }));
				return Result;
			} },
	};
	const double Hash = ContentHash(Fixture, Tree);
	for (const FWrite& Write : Writes)
	{
		TSharedPtr<FJsonObject> Missing = Write.Make();
		Missing->RemoveField(TEXT("expected_fingerprint"));
		TestEqual(FString::Printf(TEXT("%s requires a fingerprint"), Write.Command),
			Fixture.Run(Write.Command, Missing).ErrorCode, CortexErrorCodes::StalePrecondition);

		TSharedPtr<FJsonObject> Stale = Write.Make();
		TSharedPtr<FJsonObject> Token = MakeShared<FJsonObject>(*Object(Stale, TEXT("expected_fingerprint")));
		Token->SetNumberField(TEXT("content_hash"), Hash + 1);
		Stale->SetObjectField(TEXT("expected_fingerprint"), Token);
		TestEqual(FString::Printf(TEXT("%s refuses a stale fingerprint"), Write.Command),
			Fixture.Run(Write.Command, Stale).ErrorCode, CortexErrorCodes::StalePrecondition);

		TSharedPtr<FJsonObject> DryRun = Write.Make();
		DryRun->RemoveField(TEXT("expected_fingerprint"));
		DryRun->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Preview = Fixture.Run(Write.Command, DryRun);
		TestTrue(FString::Printf(TEXT("%s dry run: %s"), Write.Command, *Preview.ErrorMessage), Preview.bSuccess && Bool(Preview.Data, TEXT("dry_run")));
		TestEqual(FString::Printf(TEXT("%s dry run changes nothing"), Write.Command), ContentHash(Fixture, Tree), Hash);
	}

	auto AddError = [&](const FString& Parent, const TCHAR* Kind, const TCHAR* Class, const TSharedPtr<FJsonObject>& Properties = nullptr)
	{
		return Fixture.Run(TEXT("add_node"), AddParams(Fixture, Tree, Parent, Kind, Class, Properties)).ErrorCode;
	};
	TestEqual(TEXT("kind mismatch"), AddError(Root, TEXT("task"), TEXT("BTComposite_Sequence")), CortexErrorCodes::InvalidValue);
	TestEqual(TEXT("unknown class"), AddError(Root, TEXT("task"), TEXT("BTTask_DoesNotExist")), CortexErrorCodes::InvalidValue);
	TestEqual(TEXT("abstract class"), AddError(Root, TEXT("task"), TEXT("BTTaskNode")), CortexErrorCodes::InvalidValue);
	TestEqual(TEXT("second root composite"), AddError(TEXT("root"), TEXT("composite"), TEXT("BTComposite_Sequence")), CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("task under root"), AddError(TEXT("root"), TEXT("task"), TEXT("BTTask_Wait")), CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("decorator on root"), AddError(TEXT("root"), TEXT("decorator"), TEXT("BTDecorator_Cooldown")), CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("child under a task"), AddError(Wait, TEXT("task"), TEXT("BTTask_Wait")), CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("unknown parent"), AddError(TEXT("00000000-0000-0000-0000-000000000001"), TEXT("task"), TEXT("BTTask_Wait")), CortexErrorCodes::NodeNotFound);
	TestEqual(TEXT("unknown property"), AddError(Root, TEXT("task"), TEXT("BTTask_Wait"), Props({ {TEXT("NoSuchProperty"), TEXT("1")} })), CortexErrorCodes::InvalidPropertyPath);
	TestEqual(TEXT("incompatible key"), AddError(Root, TEXT("task"), TEXT("BTTask_MoveTo"), Props({ {TEXT("BlackboardKey"), TEXT("Flag")} })), CortexErrorCodes::InvalidPropertyValue);
	TestEqual(TEXT("missing key"), AddError(Root, TEXT("task"), TEXT("BTTask_MoveTo"), Props({ {TEXT("BlackboardKey"), TEXT("Nope")} })), CortexErrorCodes::InvalidPropertyValue);
	TestEqual(TEXT("remove root graph node"),
		Fixture.Run(TEXT("remove_node"), NodeParams(Fixture, Tree, TEXT("root"))).ErrorCode, CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("refusals left the two original children"), Tree->RootNode->Children.Num(), 2);

	// A decorator that may abort lower priority under the selector loses it under a sequence.
	const FString Aborting = Add(*this, Fixture, Tree, Wait, TEXT("decorator"), TEXT("BTDecorator_Blackboard"),
		Props({ {TEXT("BlackboardKey"), TEXT("Flag")}, {TEXT("FlowAbortMode"), TEXT("LowerPriority")} })).Id;
	const FString BranchTask = Add(*this, Fixture, Tree, Branch, TEXT("task"), TEXT("BTTask_Wait")).Id;
	TestEqual(TEXT("requested mode refused"),
		Fixture.Run(TEXT("add_node"), AddParams(Fixture, Tree, BranchTask, TEXT("decorator"), TEXT("BTDecorator_Blackboard"),
			Props({ {TEXT("BlackboardKey"), TEXT("Flag")}, {TEXT("FlowAbortMode"), TEXT("LowerPriority")} }))).ErrorCode,
		CortexErrorCodes::InvalidPropertyValue);
	TSharedPtr<FJsonObject> Move = NodeParams(Fixture, Tree, Aborting);
	Move->SetStringField(TEXT("new_parent"), BranchTask);
	const FCortexCommandResult Moved = Fixture.Run(TEXT("move_node"), Move);
	TestTrue(TEXT("move decorator: ") + Moved.ErrorMessage, Moved.bSuccess);
	TestEqual(TEXT("reset reported"), Objects(Moved.Data, TEXT("reset_flow_abort_modes")).Num(), 1);
	TestTrue(TEXT("undo move"), GEditor->UndoTransaction());
	const FBTCompositeChild& WaitChild = Tree->RootNode->Children[1];
	TestTrue(TEXT("undo restores the abort mode"), WaitChild.Decorators.Num() == 1
		&& WaitChild.Decorators[0]->GetFlowAbortMode() == EBTFlowAbortMode::LowerPriority);

	// Saving a tree with a broken key would let the engine silently rebind it.
	TSharedPtr<FJsonObject> Remove = Fixture.WriteParams(Blackboard);
	Remove->SetStringField(TEXT("name"), TEXT("Flag"));
	Remove->SetBoolField(TEXT("force"), true);
	TestTrue(TEXT("force removed"), Fixture.Run(TEXT("remove_key"), Remove).bSuccess);
	const FCortexCommandResult Broken = Fixture.Run(TEXT("validate"), AssetParams(TreePath));
	TestFalse(TEXT("broken key reported"), Bool(Broken.Data, TEXT("valid")));
	TSharedPtr<FJsonObject> SaveWrite = NodeParams(Fixture, Tree, Wait);
	SaveWrite->SetObjectField(TEXT("properties"), Props({ {TEXT("NodeName"), TEXT("Saved")} }));
	SaveWrite->SetBoolField(TEXT("save"), true);
	TestEqual(TEXT("save refused"), Fixture.Run(TEXT("set_node_properties"), SaveWrite).ErrorCode, CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("refused save changes nothing"), ChildNames(Tree->RootNode), TEXT("Sequence,Wait"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAITreeExistingAssetTest,
	"Cortex.AI.Tree.ExistingAssets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAITreeExistingAssetTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAITreeTests;
	FFixture Fixture;
	UBlackboardData* Blackboard = NewBlackboard(Fixture);

	// Runtime tree without an editor graph: Sequence[ Wait guarded by (Cooldown OR ForceSuccess) ].
	UBehaviorTree* Tree = NewTree(Fixture, TEXT("BT_Existing"), Blackboard);
	UBTComposite_Sequence* Sequence = NewObject<UBTComposite_Sequence>(Tree);
	Tree->RootNode = Sequence;
	FBTCompositeChild& Child = Sequence->Children.AddDefaulted_GetRef();
	Child.ChildTask = NewObject<UBTTask_Wait>(Tree);
	Child.Decorators = { NewObject<UBTDecorator_Cooldown>(Tree), NewObject<UBTDecorator_ForceSuccess>(Tree) };
	Child.DecoratorOps = {
		FBTDecoratorLogic(EBTDecoratorLogic::Or, 2),
		FBTDecoratorLogic(EBTDecoratorLogic::Test, 0),
		FBTDecoratorLogic(EBTDecoratorLogic::Test, 1) };

	const TSharedPtr<FJsonObject> Runtime = ReadTree(Fixture, Tree);
	TestFalse(TEXT("no graph"), Bool(Runtime, TEXT("has_graph")));
	TestEqual(TEXT("runtime node count"), Int(Runtime, TEXT("node_count")), 4);
	TestEqual(TEXT("runtime root class"), String(Object(Runtime, TEXT("root")), TEXT("class")), TEXT("BTComposite_Sequence"));
	TestEqual(TEXT("write without graph refused"),
		Fixture.Run(TEXT("add_node"), AddParams(Fixture, Tree, TEXT("root"), TEXT("composite"), TEXT("BTComposite_Selector"))).ErrorCode,
		CortexErrorCodes::InvalidOperation);
	TestNull(TEXT("refusal creates no graph"), Tree->BTGraph.Get());

	// The graph the asset editor would create for it.
	Tree->BTGraph = FBlueprintEditorUtils::CreateNewGraph(
		Tree, TEXT("Behavior Tree"), UBehaviorTreeGraph::StaticClass(), UEdGraphSchema_BehaviorTree::StaticClass());
	Tree->BTGraph->GetSchema()->CreateDefaultNodesForGraph(*Tree->BTGraph);
	Tree->BlackboardAsset = Blackboard;
	CastChecked<UBehaviorTreeGraph>(Tree->BTGraph)->OnCreated();
	CastChecked<UBehaviorTreeGraph>(Tree->BTGraph)->UpdateAsset();

	const TSharedPtr<FJsonObject> Authored = ReadTree(Fixture, Tree);
	const TArray<TSharedPtr<FJsonObject>> Tasks = Objects(Object(Authored, TEXT("root")), TEXT("children"));
	if (!TestEqual(TEXT("authored child"), Tasks.Num(), 1))
	{
		return true;
	}
	const TArray<TSharedPtr<FJsonObject>> Decorators = Objects(Tasks[0], TEXT("decorators"));
	if (!TestEqual(TEXT("one composite decorator"), Decorators.Num(), 1))
	{
		return true;
	}
	TestEqual(TEXT("composite decorator type"), String(Decorators[0], TEXT("node_type")), TEXT("composite_decorator"));
	TestEqual(TEXT("inner decorators"), Objects(Decorators[0], TEXT("decorators")).Num(), 2);
	const FCortexCommandResult Removed = Fixture.Run(TEXT("remove_node"), NodeParams(Fixture, Tree, String(Decorators[0], TEXT("node_id"))));
	TestTrue(TEXT("remove composite decorator: ") + Removed.ErrorMessage, Removed.bSuccess);
	TestEqual(TEXT("runtime decorators gone"), Tree->RootNode->Children[0].Decorators.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAITreeSubtreeTest,
	"Cortex.AI.Tree.InjectedSubtreeDecorators",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAITreeSubtreeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAITreeTests;
	FFixture Fixture;
	UBlackboardData* Blackboard = NewBlackboard(Fixture);

	UBehaviorTree* Subtree = NewTree(Fixture, TEXT("BT_Sub"), Blackboard);
	const FString SubRoot = Add(*this, Fixture, Subtree, TEXT("root"), TEXT("composite"), TEXT("BTComposite_Sequence")).Id;
	Add(*this, Fixture, Subtree, SubRoot, TEXT("decorator"), TEXT("BTDecorator_Cooldown"));
	Add(*this, Fixture, Subtree, SubRoot, TEXT("task"), TEXT("BTTask_Wait"));
	TestEqual(TEXT("subtree root decorator compiled"), Subtree->RootDecorators.Num(), 1);

	UBehaviorTree* Tree = NewTree(Fixture, TEXT("BT_Main"), Blackboard);
	const FString Root = Add(*this, Fixture, Tree, TEXT("root"), TEXT("composite"), TEXT("BTComposite_Selector")).Id;
	TSharedPtr<FJsonObject> Properties = Params();
	Properties->SetStringField(TEXT("BehaviorAsset"), Subtree->GetPathName());
	const FString Run = Add(*this, Fixture, Tree, Root, TEXT("task"), TEXT("BTTask_RunBehavior"), Properties).Id;

	auto ReadDecorators = [&]
	{
		const TArray<TSharedPtr<FJsonObject>> Children = Objects(Object(ReadTree(Fixture, Tree), TEXT("root")), TEXT("children"));
		return Children.Num() == 1 ? Objects(Children[0], TEXT("decorators")) : TArray<TSharedPtr<FJsonObject>>();
	};
	const TArray<TSharedPtr<FJsonObject>> Injected = ReadDecorators();
	if (!TestEqual(TEXT("injected decorator shown"), Injected.Num(), 1))
	{
		return true;
	}
	TestTrue(TEXT("flagged injected"), Bool(Injected[0], TEXT("injected")));
	TestEqual(TEXT("injected node is read-only"),
		Fixture.Run(TEXT("remove_node"), NodeParams(Fixture, Tree, String(Injected[0], TEXT("node_id")))).ErrorCode,
		CortexErrorCodes::InvalidOperation);

	TSharedPtr<FJsonObject> Clear = NodeParams(Fixture, Tree, Run);
	TSharedPtr<FJsonObject> None = Params();
	None->SetField(TEXT("BehaviorAsset"), MakeShared<FJsonValueNull>());
	Clear->SetObjectField(TEXT("properties"), None);
	const FCortexCommandResult Cleared = Fixture.Run(TEXT("set_node_properties"), Clear);
	TestTrue(TEXT("clear subtree: ") + Cleared.ErrorMessage, Cleared.bSuccess);
	TestEqual(TEXT("injected decorators refreshed"), ReadDecorators().Num(), 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
