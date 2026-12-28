#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"
#include "CortexGraphCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphNode_Comment.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/KismetEditorUtilities.h"

namespace CortexGraphMoveNodesTestPrivate
{
	TSharedPtr<FJsonValue> MakeMove(const FString& NodeId, const double X, const double Y)
	{
		const TSharedRef<FJsonObject> Position = MakeShared<FJsonObject>();
		Position->SetNumberField(TEXT("x"), X);
		Position->SetNumberField(TEXT("y"), Y);
		const TSharedRef<FJsonObject> Move = MakeShared<FJsonObject>();
		Move->SetStringField(TEXT("node_id"), NodeId);
		Move->SetObjectField(TEXT("position"), Position);
		return MakeShared<FJsonValueObject>(Move);
	}

	FIntPoint PositionOf(const UEdGraphNode* Node)
	{
		return FIntPoint(Node->NodePosX, Node->NodePosY);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphMoveNodesTest,
	"Cortex.Graph.MoveNodes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexGraphMoveNodesTest::RunTest(const FString& Parameters)
{
	using CortexGraphMoveNodesTestPrivate::MakeMove;
	using CortexGraphMoveNodesTestPrivate::PositionOf;

	// No PKG_PlayInEditor: such packages are never marked as changed and take no part in undo.
	UPackage* Package = CreatePackage(*FString::Printf(
		TEXT("/Game/Temp/CortexMoveNodes_%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), Package, TEXT("BP_MoveNodes"),
		BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!TestNotNull(TEXT("Blueprint fixture"), Blueprint))
	{
		CortexTest::Retire(Package);
		return false;
	}
	UEdGraph* Graph = Blueprint->UbergraphPages[0];
	UK2Node_CallFunction* Calls[2];
	for (UK2Node_CallFunction*& Call : Calls)
	{
		Call = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
		Call->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
		Call->CreateNewGuid();
		Call->AllocateDefaultPins();
		Graph->AddNode(Call, false, false);
	}
	UEdGraphNode_Comment* Comment = NewObject<UEdGraphNode_Comment>(Graph, NAME_None, RF_Transactional);
	Comment->CreateNewGuid();
	Graph->AddNode(Comment, false, false);
	UEdGraphPin* Then = Calls[0]->FindPinChecked(TEXT("then"));
	UEdGraphPin* Execute = Calls[1]->FindPinChecked(TEXT("execute"));
	Then->MakeLinkTo(Execute);

	FCortexGraphCommandHandler Handler;
	const auto Move = [&Handler, Blueprint](const TArray<TSharedPtr<FJsonValue>>& Nodes)
	{
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Params->SetArrayField(TEXT("nodes"), Nodes);
		return Handler.Execute(TEXT("move_nodes"), Params);
	};

	const TArray<TSharedPtr<FJsonValue>> Moves = {
		MakeMove(Calls[0]->GetName(), 160, -48),
		MakeMove(Calls[1]->NodeGuid.ToString(), 480, 0),
		MakeMove(Comment->GetName(), 100, -100)};
	Package->SetDirtyFlag(false);
	const FCortexCommandResult Moved = Move(Moves);
	if (TestTrue(TEXT("Moving by node_id and node_guid succeeds"), Moved.bSuccess) && Moved.Data.IsValid())
	{
		TestEqual(TEXT("Changed nodes"), static_cast<int32>(Moved.Data->GetNumberField(TEXT("changed_node_count"))), 3);
		TestFalse(TEXT("Something changed"), Moved.Data->GetBoolField(TEXT("unchanged")));
	}
	TestEqual(TEXT("Node addressed by node_id"), PositionOf(Calls[0]), FIntPoint(160, -48));
	TestEqual(TEXT("Node addressed by node_guid"), PositionOf(Calls[1]), FIntPoint(480, 0));
	TestEqual(TEXT("Comment node"), PositionOf(Comment), FIntPoint(100, -100));
	TestTrue(TEXT("The link stays"), Then->LinkedTo.Contains(Execute));
	TestTrue(TEXT("The move marks the package as changed"), Package->IsDirty());

	Package->SetDirtyFlag(false);
	const FCortexCommandResult Repeat = Move(Moves);
	TestTrue(TEXT("Moving to the same place succeeds"), Repeat.bSuccess && Repeat.Data.IsValid() && Repeat.Data->GetBoolField(TEXT("unchanged")));
	TestFalse(TEXT("Nothing changed, so the package stays clean"), Package->IsDirty());

	const auto TestRefused = [this, &Move, &Calls, Package](const TCHAR* What, const TSharedPtr<FJsonValue>& Second, const FString& ErrorCode)
	{
		const FCortexCommandResult Refused = Move({MakeMove(Calls[0]->GetName(), 0, 0), Second});
		TestFalse(What, Refused.bSuccess);
		TestEqual(FString::Printf(TEXT("Error code: %s"), What), Refused.ErrorCode, ErrorCode);
		TestEqual(FString::Printf(TEXT("The valid move is not applied either: %s"), What), PositionOf(Calls[0]), FIntPoint(160, -48));
		TestFalse(FString::Printf(TEXT("The package stays clean: %s"), What), Package->IsDirty());
	};
	TestRefused(TEXT("An unknown node is refused"), MakeMove(TEXT("NoSuchNode"), 1, 1), CortexErrorCodes::NodeNotFound);
	TestRefused(TEXT("A node named twice is refused"), MakeMove(Calls[0]->NodeGuid.ToString(), 1, 1), CortexErrorCodes::InvalidField);
	TestRefused(TEXT("A fraction is refused"), MakeMove(Calls[1]->GetName(), 1.5, 1), CortexErrorCodes::InvalidField);
	TestRefused(TEXT("A coordinate outside int32 is refused"), MakeMove(Calls[1]->GetName(), 1e12, 1), CortexErrorCodes::InvalidField);
	const TSharedRef<FJsonObject> WithoutPosition = MakeShared<FJsonObject>();
	WithoutPosition->SetStringField(TEXT("node_id"), Calls[1]->GetName());
	TestRefused(TEXT("A missing position is refused"), MakeShared<FJsonValueObject>(WithoutPosition), CortexErrorCodes::InvalidField);
	TestFalse(TEXT("An empty list is refused"), Move({}).bSuccess);

	TestTrue(TEXT("One undo step"), GEditor != nullptr && GEditor->UndoTransaction());
	TestEqual(TEXT("Undo moves the first node back"), PositionOf(Calls[0]), FIntPoint(0, 0));
	TestEqual(TEXT("Undo moves the second node back"), PositionOf(Calls[1]), FIntPoint(0, 0));
	TestEqual(TEXT("Undo moves the comment back"), PositionOf(Comment), FIntPoint(0, 0));

	CortexTest::Retire(Blueprint);
	CortexTest::Retire(Package);
	return true;
}
