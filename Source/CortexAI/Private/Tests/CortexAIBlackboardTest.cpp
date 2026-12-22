#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "BehaviorTree/Blackboard/BlackboardKeyType_Float.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Int.h"
#include "BehaviorTree/Composites/BTComposite_Sequence.h"
#include "BehaviorTree/Decorators/BTDecorator_Blackboard.h"
#include "BehaviorTree/Tasks/BTTask_MoveTo.h"
#include "BehaviorTree/Tasks/BTTask_Wait.h"
#include "BehaviorTree/ValueOrBBKey.h"
#include "Tests/CortexAITestTypes.h"
#include "Tests/CortexAITestUtils.h"

namespace CortexAIBlackboardTests
{
	/** Runtime tree (no editor graph): Sequence with a MoveTo on KeyName and a Wait reading WaitKeyName. */
	void BuildRuntimeTree(UBehaviorTree* Tree, FName KeyName, FName WaitKeyName = NAME_None)
	{
		UBTComposite_Sequence* Sequence = NewObject<UBTComposite_Sequence>(Tree);
		Tree->RootNode = Sequence;

		UBTTask_MoveTo* MoveTo = NewObject<UBTTask_MoveTo>(Tree);
		const FStructProperty* Selector = FindFProperty<FStructProperty>(UBTTask_MoveTo::StaticClass(), TEXT("BlackboardKey"));
		Selector->ContainerPtrToValuePtr<FBlackboardKeySelector>(MoveTo)->SelectedKeyName = KeyName;
		Sequence->Children.AddDefaulted_GetRef().ChildTask = MoveTo;

		if (!WaitKeyName.IsNone())
		{
			UBTTask_Wait* Wait = NewObject<UBTTask_Wait>(Tree);
			const FStructProperty* WaitTime = FindFProperty<FStructProperty>(UBTTask_Wait::StaticClass(), TEXT("WaitTime"));
			WaitTime->ContainerPtrToValuePtr<FValueOrBBKey_Float>(Wait)->SetKey(WaitKeyName);
			Sequence->Children.AddDefaulted_GetRef().ChildTask = Wait;
		}
	}

	TSharedPtr<FJsonObject> ReadKey(CortexAITest::FFixture& Fixture, const UBlackboardData* Blackboard, const TCHAR* Name)
	{
		const FCortexCommandResult Result = Fixture.Run(TEXT("get_blackboard"), CortexAITest::AssetParams(Blackboard->GetPathName()));
		return CortexAITest::FindByName(CortexAITest::Objects(Result.Data, TEXT("keys")), Name);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAIBlackboardReadWriteTest,
	"Cortex.AI.Blackboard.ReadAddUpdate",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAIBlackboardReadWriteTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAITest;
	using namespace CortexAIBlackboardTests;
	FFixture Fixture;

	UBlackboardData* Parent = Fixture.NewAsset<UBlackboardData>(TEXT("BB_Parent"));
	FFixture::AddKey<UBlackboardKeyType_Bool>(Parent, TEXT("ParentFlag"));
	UBlackboardData* Child = Fixture.NewAsset<UBlackboardData>(TEXT("BB_Child"));
	Child->Parent = Parent;
	Child->UpdateParentKeys();
	FFixture::AddActorKey(Child, TEXT("Target"));

	const FCortexCommandResult Read = Fixture.Run(TEXT("get_blackboard"), AssetParams(Child->GetPathName()));
	if (!TestTrue(TEXT("get_blackboard succeeds: ") + Read.ErrorMessage, Read.bSuccess))
	{
		return true;
	}
	TestEqual(TEXT("parent path"), String(Read.Data, TEXT("parent")), Parent->GetPathName());
	const TArray<TSharedPtr<FJsonObject>> Keys = Objects(Read.Data, TEXT("keys"));
	TestTrue(TEXT("inherited key flagged"), Bool(FindByName(Keys, TEXT("ParentFlag")), TEXT("is_inherited")));
	const TSharedPtr<FJsonObject> Target = FindByName(Keys, TEXT("Target"));
	TestFalse(TEXT("own key not inherited"), Bool(Target, TEXT("is_inherited")));
	TestEqual(TEXT("key type"), String(Target, TEXT("key_type")), TEXT("Object"));
	TestEqual(TEXT("base class"), String(Target, TEXT("base_class")), AActor::StaticClass()->GetPathName());
	TestTrue(TEXT("fingerprint carries content hash"),
		Object(Read.Data, TEXT("fingerprint")).IsValid() && Object(Read.Data, TEXT("fingerprint"))->HasField(TEXT("content_hash")));

	auto AddParams = [&Fixture, Child](const TCHAR* Name, const TCHAR* Type)
	{
		TSharedPtr<FJsonObject> Result = Fixture.WriteParams(Child);
		Result->SetStringField(TEXT("name"), Name);
		Result->SetStringField(TEXT("key_type"), Type);
		return Result;
	};

	TSharedPtr<FJsonObject> Preview = AddParams(TEXT("Goal"), TEXT("Vector"));
	Preview->RemoveField(TEXT("expected_fingerprint"));
	Preview->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult DryRun = Fixture.Run(TEXT("add_key"), Preview);
	TestTrue(TEXT("dry run succeeds: ") + DryRun.ErrorMessage, DryRun.bSuccess);
	TestTrue(TEXT("dry run returns fingerprint"), Object(DryRun.Data, TEXT("fingerprint")).IsValid());
	TestEqual(TEXT("dry run adds nothing"), Child->Keys.Num(), 1);

	TSharedPtr<FJsonObject> Unguarded = AddParams(TEXT("Goal"), TEXT("Vector"));
	Unguarded->RemoveField(TEXT("expected_fingerprint"));
	TestEqual(TEXT("apply requires fingerprint"), Fixture.Run(TEXT("add_key"), Unguarded).ErrorCode, CortexErrorCodes::StalePrecondition);

	const TSharedPtr<FJsonObject> Apply = AddParams(TEXT("Goal"), TEXT("Vector"));
	Apply->SetStringField(TEXT("description"), TEXT("Where to go"));
	const FCortexCommandResult Added = Fixture.Run(TEXT("add_key"), Apply);
	TestTrue(TEXT("add_key succeeds: ") + Added.ErrorMessage, Added.bSuccess);
	TestEqual(TEXT("added type"), String(ReadKey(Fixture, Child, TEXT("Goal")), TEXT("key_type")), TEXT("Vector"));
	TestEqual(TEXT("added description"), String(ReadKey(Fixture, Child, TEXT("Goal")), TEXT("description")), TEXT("Where to go"));
	TestEqual(TEXT("runtime key id resolves"), Child->GetKeyName(Child->GetKeyID(TEXT("Goal"))), FName(TEXT("Goal")));

	TestEqual(TEXT("reused fingerprint is stale"), Fixture.Run(TEXT("add_key"), Apply).ErrorCode, CortexErrorCodes::StalePrecondition);

	TestTrue(TEXT("undo"), GEditor->UndoTransaction());
	TestEqual(TEXT("undo removes the key"), Child->Keys.Num(), 1);

	TestEqual(TEXT("inherited name refused"),
		Fixture.Run(TEXT("add_key"), AddParams(TEXT("ParentFlag"), TEXT("Bool"))).ErrorCode, CortexErrorCodes::InvalidValue);
	TestEqual(TEXT("unknown type refused"),
		Fixture.Run(TEXT("add_key"), AddParams(TEXT("Other"), TEXT("Banana"))).ErrorCode, CortexErrorCodes::InvalidValue);
	TSharedPtr<FJsonObject> Misplaced = AddParams(TEXT("Other"), TEXT("Bool"));
	Misplaced->SetStringField(TEXT("base_class"), TEXT("Actor"));
	TestEqual(TEXT("base_class on Bool refused"), Fixture.Run(TEXT("add_key"), Misplaced).ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> AddParent = Fixture.WriteParams(Parent);
	AddParent->SetStringField(TEXT("name"), TEXT("Target"));
	AddParent->SetStringField(TEXT("key_type"), TEXT("Bool"));
	TestEqual(TEXT("name used by a child blackboard refused"),
		Fixture.Run(TEXT("add_key"), AddParent).ErrorCode, CortexErrorCodes::InvalidValue);

	TSharedPtr<FJsonObject> Update = Fixture.WriteParams(Child);
	Update->SetStringField(TEXT("name"), TEXT("Target"));
	Update->SetStringField(TEXT("description"), TEXT("Chased actor"));
	Update->SetBoolField(TEXT("instance_synced"), true);
	const FCortexCommandResult Updated = Fixture.Run(TEXT("update_key"), Update);
	TestTrue(TEXT("update_key succeeds: ") + Updated.ErrorMessage, Updated.bSuccess);
	const TSharedPtr<FJsonObject> UpdatedKey = ReadKey(Fixture, Child, TEXT("Target"));
	TestEqual(TEXT("description changed"), String(UpdatedKey, TEXT("description")), TEXT("Chased actor"));
	TestTrue(TEXT("instance synced changed"), Bool(UpdatedKey, TEXT("instance_synced")));
	TestEqual(TEXT("type preserved"), String(UpdatedKey, TEXT("base_class")), AActor::StaticClass()->GetPathName());

	TestEqual(TEXT("missing blackboard"),
		Fixture.Run(TEXT("get_blackboard"), AssetParams(TEXT("/Game/Temp/CortexAITest_Missing/BB_None"))).ErrorCode,
		CortexErrorCodes::AssetNotFound);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAIBlackboardReferenceTest,
	"Cortex.AI.Blackboard.ReferencedKeyIsGuarded",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAIBlackboardReferenceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAITest;
	using namespace CortexAIBlackboardTests;
	FFixture Fixture;

	UBlackboardData* Parent = Fixture.NewAsset<UBlackboardData>(TEXT("BB_Parent"));
	FFixture::AddActorKey(Parent, TEXT("Target"));
	FFixture::AddKey<UBlackboardKeyType_Bool>(Parent, TEXT("Unused"));
	FFixture::AddKey<UBlackboardKeyType_Float>(Parent, TEXT("Delay"));
	UBlackboardData* Child = Fixture.NewAsset<UBlackboardData>(TEXT("BB_Child"));
	Child->Parent = Parent;
	Child->UpdateParentKeys();
	UBehaviorTree* Tree = Fixture.NewAsset<UBehaviorTree>(TEXT("BT_Consumer"));
	Tree->BlackboardAsset = Child;
	BuildRuntimeTree(Tree, TEXT("Target"), TEXT("Delay"));

	auto KeyParams = [&Fixture](const UBlackboardData* Blackboard, const TCHAR* Name)
	{
		TSharedPtr<FJsonObject> Result = Fixture.WriteParams(Blackboard);
		Result->SetStringField(TEXT("name"), Name);
		return Result;
	};

	// The consumer uses the child blackboard; the key lives in the parent.
	const FCortexCommandResult Refused = Fixture.Run(TEXT("remove_key"), KeyParams(Parent, TEXT("Target")));
	TestEqual(TEXT("referenced key refused"), Refused.ErrorCode, CortexErrorCodes::HasReferences);
	const TArray<TSharedPtr<FJsonObject>> References = Objects(Refused.ErrorDetails, TEXT("references"));
	if (TestEqual(TEXT("one reference"), References.Num(), 1))
	{
		TestEqual(TEXT("referencing tree"), String(References[0], TEXT("tree")), Tree->GetPathName());
		TestEqual(TEXT("referencing class"), String(References[0], TEXT("node_class")), TEXT("BTTask_MoveTo"));
		TestEqual(TEXT("referencing property"), String(References[0], TEXT("property")), TEXT("BlackboardKey"));
	}
	TestTrue(TEXT("key kept"), ReadKey(Fixture, Parent, TEXT("Target")).IsValid());

	TestEqual(TEXT("value-or-key reference refused"),
		Fixture.Run(TEXT("remove_key"), KeyParams(Parent, TEXT("Delay"))).ErrorCode, CortexErrorCodes::HasReferences);

	TSharedPtr<FJsonObject> Retype = KeyParams(Parent, TEXT("Target"));
	Retype->SetStringField(TEXT("key_type"), TEXT("Bool"));
	TestEqual(TEXT("incompatible retype refused"),
		Fixture.Run(TEXT("update_key"), Retype).ErrorCode, CortexErrorCodes::HasReferences);

	const FCortexCommandResult Unused = Fixture.Run(TEXT("remove_key"), KeyParams(Parent, TEXT("Unused")));
	TestTrue(TEXT("unused key removed: ") + Unused.ErrorMessage, Unused.bSuccess);

	TSharedPtr<FJsonObject> Forced = KeyParams(Parent, TEXT("Target"));
	Forced->SetBoolField(TEXT("force"), true);
	const FCortexCommandResult Removed = Fixture.Run(TEXT("remove_key"), Forced);
	TestTrue(TEXT("forced removal succeeds: ") + Removed.ErrorMessage, Removed.bSuccess);
	TestEqual(TEXT("forced removal reports the reference"), Objects(Removed.Data, TEXT("references")).Num(), 1);
	TestFalse(TEXT("key gone"), ReadKey(Fixture, Parent, TEXT("Target")).IsValid());

	TestEqual(TEXT("inherited key cannot be removed through the child"),
		Fixture.Run(TEXT("remove_key"), KeyParams(Child, TEXT("Delay"))).ErrorCode, CortexErrorCodes::InvalidOperation);
	Parent->UpdatePersistentKey<UBlackboardKeyType_Object>(FBlackboard::KeySelf);
	TestEqual(TEXT("SelfActor cannot be removed"),
		Fixture.Run(TEXT("remove_key"), KeyParams(Parent, TEXT("SelfActor"))).ErrorCode, CortexErrorCodes::InvalidOperation);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAIBlackboardUnloadedConsumerTest,
	"Cortex.AI.Blackboard.UnloadedConsumerIsFound",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAIBlackboardUnloadedConsumerTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAITest;
	using namespace CortexAIBlackboardTests;
	FFixture Fixture;

	UBlackboardData* Blackboard = Fixture.NewAsset<UBlackboardData>(TEXT("BB_Saved"));
	FFixture::AddActorKey(Blackboard, TEXT("Target"));
	UBehaviorTree* Tree = Fixture.NewAsset<UBehaviorTree>(TEXT("BT_Saved"));
	Tree->BlackboardAsset = Blackboard;
	BuildRuntimeTree(Tree, TEXT("Target"));
	const FString TreePackage = Tree->GetOutermost()->GetName();
	const FString TreePath = Tree->GetPathName();

	if (!TestTrue(TEXT("saved"), FFixture::Save(Blackboard) && FFixture::Save(Tree)))
	{
		return true;
	}
	IAssetRegistry::GetChecked().ScanModifiedAssetFiles({
		FPackageName::LongPackageNameToFilename(TreePackage, FPackageName::GetAssetPackageExtension()) });
	if (!TestTrue(TEXT("consumer unloaded"), FFixture::Unload({ TreePackage })))
	{
		return true;
	}
	TestNull(TEXT("consumer not in memory"), FindPackage(nullptr, *TreePackage));

	TSharedPtr<FJsonObject> Remove = Fixture.WriteParams(Blackboard);
	Remove->SetStringField(TEXT("name"), TEXT("Target"));
	const FCortexCommandResult Refused = Fixture.Run(TEXT("remove_key"), Remove);
	TestEqual(TEXT("unloaded consumer blocks removal"), Refused.ErrorCode, CortexErrorCodes::HasReferences);
	const TArray<TSharedPtr<FJsonObject>> References = Objects(Refused.ErrorDetails, TEXT("references"));
	TestTrue(TEXT("unloaded consumer named"), References.Num() == 1 && String(References[0], TEXT("tree")) == TreePath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAIBlackboardHiddenReferenceTest,
	"Cortex.AI.Blackboard.ArrayAndOperatorReferences",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAIBlackboardHiddenReferenceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAITest;
	FFixture Fixture;
	UBlackboardData* Blackboard = Fixture.NewAsset<UBlackboardData>(TEXT("BB_Hidden"));
	FFixture::AddActorKey(Blackboard, TEXT("Second"));
	FFixture::AddKey<UBlackboardKeyType_Int>(Blackboard, TEXT("Health"));

	UBehaviorTree* Tree = Fixture.NewAsset<UBehaviorTree>(TEXT("BT_Hidden"));
	Tree->BlackboardAsset = Blackboard;
	UBTComposite_Sequence* Sequence = NewObject<UBTComposite_Sequence>(Tree);
	Tree->RootNode = Sequence;
	UCortexAITestArrayKeyTask* Task = NewObject<UCortexAITestArrayKeyTask>(Tree);
	Task->Keys[1].SelectedKeyName = TEXT("Second");
	FBTCompositeChild& Child = Sequence->Children.AddDefaulted_GetRef();
	Child.ChildTask = Task;
	UBTDecorator_Blackboard* Decorator = NewObject<UBTDecorator_Blackboard>(Tree);
	const FStructProperty* Selector = FindFProperty<FStructProperty>(UBTDecorator_Blackboard::StaticClass(), TEXT("BlackboardKey"));
	Selector->ContainerPtrToValuePtr<FBlackboardKeySelector>(Decorator)->SelectedKeyName = TEXT("Health");
	Child.Decorators = { Decorator };

	auto KeyParams = [&Fixture, Blackboard](const TCHAR* Name)
	{
		TSharedPtr<FJsonObject> Result = Fixture.WriteParams(Blackboard);
		Result->SetStringField(TEXT("name"), Name);
		return Result;
	};
	TestEqual(TEXT("fixed array element counts as a reference"),
		Fixture.Run(TEXT("remove_key"), KeyParams(TEXT("Second"))).ErrorCode, CortexErrorCodes::HasReferences);

	// Int and Float are both arithmetic, but the decorator compares against different value fields.
	TSharedPtr<FJsonObject> Retype = KeyParams(TEXT("Health"));
	Retype->SetStringField(TEXT("key_type"), TEXT("Float"));
	TestEqual(TEXT("operand-changing retype refused"),
		Fixture.Run(TEXT("update_key"), Retype).ErrorCode, CortexErrorCodes::HasReferences);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
