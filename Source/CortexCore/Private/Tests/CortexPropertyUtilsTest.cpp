#include "Misc/AutomationTest.h"
#include "CortexPropertyUtils.h"
#include "CortexObjectPropertyOpsTestTypes.h"
#include "GameFramework/Actor.h"
#include "Editor.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexPropertyUtilsResolveTest,
	"Cortex.Core.PropertyUtils.ResolveBasicProperty",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexPropertyUtilsResolveTest::RunTest(const FString& Parameters)
{
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!World)
	{
		AddInfo(TEXT("No editor world available - skipping"));
		return true;
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.Name = FName(TEXT("CortexPropertyTestActor"));
	AActor* TestActor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SpawnParams);
	TestNotNull(TEXT("Should spawn test actor"), TestActor);

	if (!TestActor)
	{
		return true;
	}

	FProperty* OutProperty = nullptr;
	void* OutValuePtr = nullptr;
	const bool bResolved = FCortexPropertyUtils::ResolvePropertyPath(TestActor, TEXT("bHidden"), OutProperty, OutValuePtr);
	TestTrue(TEXT("Should resolve bHidden property"), bResolved);
	TestNotNull(TEXT("Property should not be null"), OutProperty);
	TestNotNull(TEXT("Value pointer should not be null"), OutValuePtr);

	TestActor->Destroy();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexPropertyUtilsArrayPathTest,
	"Cortex.Core.PropertyUtils.ArrayElement",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexPropertyUtilsArrayPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = CreatePackage(TEXT("/Temp/CortexPropertyUtilsArrayPath"));
	UCortexObjectTestDataAsset* Asset = NewObject<UCortexObjectTestDataAsset>(
		Package,
		MakeUniqueObjectName(Package, UCortexObjectTestDataAsset::StaticClass()),
		RF_Public | RF_Standalone | RF_Transactional);
	Asset->NestedArray.SetNum(3);
	Asset->NestedArray[0].Number = 1;
	Asset->NestedArray[1].Number = 2;
	Asset->NestedArray[2].Number = 9;

	FProperty* OutProperty = nullptr;
	void* OutValuePtr = nullptr;

	FCortexResolvedPropertyPath Resolved;
	const ECortexPropertyPathStatus Status = FCortexPropertyUtils::ResolvePropertyPathExtended(
		Asset, TEXT("NestedArray[2].Number"), Resolved);
	TestTrue(TEXT("Array element member path resolves"), Status == ECortexPropertyPathStatus::Ok);

	FProperty* ExpectedProperty = FCortexObjectTestNested::StaticStruct()->FindPropertyByName(TEXT("Number"));
	TestEqual(TEXT("Resolved leaf is the struct member"), Resolved.Property, ExpectedProperty);
	TestEqual(TEXT("Resolved owner is the root object"), Resolved.OwnerObject, static_cast<UObject*>(Asset));
	TestEqual(TEXT("Resolved owner root property is the array"),
		Resolved.GetOwnerRootProperty(), Asset->GetClass()->FindPropertyByName(TEXT("NestedArray")));
	if (Resolved.ValuePtr != nullptr)
	{
		TestEqual(TEXT("Resolved value points at the array element"), *static_cast<int32*>(Resolved.ValuePtr), 9);
	}

	FCortexResolvedPropertyPath OutOfBounds;
	TestTrue(TEXT("Out-of-bounds array index is not found"),
		FCortexPropertyUtils::ResolvePropertyPathExtended(Asset, TEXT("NestedArray[9].Number"), OutOfBounds)
			== ECortexPropertyPathStatus::NotFound);

	FCortexResolvedPropertyPath Malformed;
	TestTrue(TEXT("Malformed array index is malformed"),
		FCortexPropertyUtils::ResolvePropertyPathExtended(Asset, TEXT("NestedArray[bad].Number"), Malformed)
			== ECortexPropertyPathStatus::Malformed);

	TestFalse(TEXT("The legacy resolver keeps its non-index grammar"),
		FCortexPropertyUtils::ResolvePropertyPath(Asset, TEXT("NestedArray[2].Number"), OutProperty, OutValuePtr));

	TestTrue(TEXT("The legacy resolver still resolves plain struct members"),
		FCortexPropertyUtils::ResolvePropertyPath(Asset, TEXT("Nested.Number"), OutProperty, OutValuePtr));
	TestEqual(TEXT("Legacy resolver value"), *static_cast<int32*>(OutValuePtr), 0);

	Asset->MarkAsGarbage();
	Package->MarkAsGarbage();
	return true;
}
