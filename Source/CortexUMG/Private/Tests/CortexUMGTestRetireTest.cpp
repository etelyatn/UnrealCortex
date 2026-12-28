#include "Misc/AutomationTest.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "CortexUMGTestRetire.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "UObject/UObjectGlobals.h"
#include "WidgetBlueprint.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGTestRetireKeepsClassOwnersTest,
	"Cortex.UMG.TestFixtures.RetireKeepsClassOwners",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGTestRetireKeepsClassOwnersTest::RunTest(const FString& Parameters)
{
	UPackage* Package = CreatePackage(*(TEXT("/Temp/CortexUMGRetire_") + FGuid::NewGuid().ToString()));
	UWidgetBlueprint* Blueprint = CastChecked<UWidgetBlueprint>(FKismetEditorUtilities::CreateBlueprint(
		UUserWidget::StaticClass(), Package, TEXT("WBP_CortexRetire"), BPTYPE_Normal,
		UWidgetBlueprint::StaticClass(), UWidgetBlueprintGeneratedClass::StaticClass()));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	const UClass* GeneratedClass = Blueprint->GeneratedClass;
	const UClass* SkeletonClass = Blueprint->SkeletonGeneratedClass;
	if (!TestNotNull(TEXT("Generated class"), GeneratedClass)
		|| !TestNotNull(TEXT("Skeleton class"), SkeletonClass))
	{
		return false;
	}
	const TWeakObjectPtr<const UObject> WeakBlueprint = Blueprint;
	const TWeakObjectPtr<const UObject> WeakClass = GeneratedClass;
	const TWeakObjectPtr<const UObject> WeakSkeleton = SkeletonClass;
	const TWeakObjectPtr<const UObject> WeakPackage = Package;

	CortexUMGTest::Retire(Blueprint);

	// A garbage owner on a live class is what crashed garbage collection.
	TestTrue(TEXT("Generated class keeps a valid owner"), IsValid(GeneratedClass->ClassGeneratedBy));
	TestTrue(TEXT("Skeleton class keeps a valid owner"), IsValid(SkeletonClass->ClassGeneratedBy));

	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	TestFalse(TEXT("Blueprint is collected"), WeakBlueprint.IsValid(true));
	TestFalse(TEXT("Generated class is collected"), WeakClass.IsValid(true));
	TestFalse(TEXT("Skeleton class is collected"), WeakSkeleton.IsValid(true));
	TestFalse(TEXT("Package is collected"), WeakPackage.IsValid(true));
	return true;
}
