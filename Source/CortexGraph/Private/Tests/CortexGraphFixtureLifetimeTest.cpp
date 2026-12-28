#include "Misc/AutomationTest.h"
#include "CortexGraphCommandHandler.h"
#include "Dom/JsonObject.h"
#include "UObject/UObjectIterator.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	/** Classes whose owner is garbage. Garbage collection can crash while it clears that reference. */
	TSet<const UClass*> FindClassesWithGarbageOwner()
	{
		TSet<const UClass*> Classes;
		for (TObjectIterator<UClass> It; It; ++It)
		{
			const UObject* Owner = It->ClassGeneratedBy;
			if (Owner != nullptr && !IsValid(Owner))
			{
				Classes.Add(*It);
			}
		}
		return Classes;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphDescribeNodeKeepsClassOwnersTest,
	"Cortex.Graph.DescribeNode.FamilyProbeKeepsClassOwners",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphDescribeNodeKeepsClassOwnersTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSet<const UClass*> Before = FindClassesWithGarbageOwner();

	// Without asset_path the command probes the node on a compiled transient Blueprint of its own.
	TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
	NodeParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
	Params->SetObjectField(TEXT("params"), NodeParams);

	FCortexGraphCommandHandler Handler;
	const FCortexCommandResult Result = Handler.Execute(TEXT("describe_node"), Params);
	bool bPinsAllocated = false;
	TestTrue(TEXT("the family probe allocated pins"), Result.bSuccess && Result.Data.IsValid()
		&& Result.Data->TryGetBoolField(TEXT("pins_allocated"), bPinsAllocated) && bPinsAllocated);

	TestEqual(TEXT("no class is left with a garbage owner"),
		FindClassesWithGarbageOwner().Difference(Before).Num(), 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
