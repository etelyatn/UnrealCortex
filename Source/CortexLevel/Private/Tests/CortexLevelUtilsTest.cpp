#include "Misc/AutomationTest.h"
#include "CortexLevelUtils.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelGetEditorWorldTest,
    "Cortex.Level.Utils.GetEditorWorld",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelGetEditorWorldTest::RunTest(const FString& Parameters)
{
    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(Error);
    TestNotNull(TEXT("Editor world should be available"), World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelFindActorTest,
    "Cortex.Level.Utils.FindActorByLabel",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelFindActorTest::RunTest(const FString& Parameters)
{
    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(Error);
    if (!World)
    {
        AddInfo(TEXT("No editor world - skipping"));
        return true;
    }

    FActorSpawnParameters SpawnParams;
    AActor* TestActor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SpawnParams);
    TestNotNull(TEXT("Should spawn test actor"), TestActor);
    if (!TestActor)
    {
        return true;
    }

    TestActor->SetActorLabel(TEXT("CortexTestLabel_Unique"));

    FCortexCommandResult FindError;
    AActor* Found = FCortexLevelUtils::FindActorByLabelOrPath(World, TEXT("CortexTestLabel_Unique"), FindError);
    TestNotNull(TEXT("Should find actor by label"), Found);
    TestEqual(TEXT("Found actor should match"), Found, TestActor);

    AActor* FoundByName = FCortexLevelUtils::FindActorByLabelOrPath(World, TestActor->GetFName().ToString(), FindError);
    TestNotNull(TEXT("Should find actor by FName"), FoundByName);

    TestActor->Destroy();

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelResolveClassTest,
    "Cortex.Level.Utils.ResolveActorClass",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelResolveClassTest::RunTest(const FString& Parameters)
{
    FCortexCommandResult Error;
    UClass* PointLightClass = FCortexLevelUtils::ResolveActorClass(TEXT("PointLight"), Error);
    TestNotNull(TEXT("Should resolve PointLight short name"), PointLightClass);

    UClass* FullPathClass = FCortexLevelUtils::ResolveActorClass(TEXT("/Script/Engine.PointLight"), Error);
    TestNotNull(TEXT("Should resolve full class path"), FullPathClass);

    if (PointLightClass && FullPathClass)
    {
        TestEqual(TEXT("Both should resolve to same class"), PointLightClass, FullPathClass);
    }

    UClass* InvalidClass = FCortexLevelUtils::ResolveActorClass(TEXT("NonExistentClass_XYZ"), Error);
    TestNull(TEXT("Should return null for invalid class"), InvalidClass);
    TestEqual(TEXT("Error code should be CLASS_NOT_FOUND"), Error.ErrorCode, CortexErrorCodes::ClassNotFound);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelFindActorSharedNameTest,
    "Cortex.Level.Utils.FindActorBySharedName",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelFindActorSharedNameTest::RunTest(const FString& Parameters)
{
    // Internal names are unique per level only, so two levels can hold the same one.
    UWorld* World = UWorld::CreateWorld(EWorldType::Editor, false);
    if (!TestNotNull(TEXT("Transient world created"), World))
    {
        return false;
    }
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
    };

    ULevel* SecondLevel = NewObject<ULevel>(World, TEXT("CortexSharedNameLevel"));
    SecondLevel->Initialize(FURL(nullptr));
    SecondLevel->OwningWorld = World;
    World->AddLevel(SecondLevel);
    SecondLevel->bIsVisible = true;

    FActorSpawnParameters SpawnParams;
    SpawnParams.Name = TEXT("CortexSharedName");
    AActor* First = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SpawnParams);
    SpawnParams.OverrideLevel = SecondLevel;
    AActor* Second = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SpawnParams);
    if (!TestNotNull(TEXT("First actor"), First) || !TestNotNull(TEXT("Second actor"), Second))
    {
        return false;
    }
    First->SetActorLabel(TEXT("CortexSharedName_First"));
    Second->SetActorLabel(TEXT("CortexSharedName_Second"));
    TestEqual(TEXT("Both levels hold the same internal name"), First->GetName(), Second->GetName());

    FCortexCommandResult NameError;
    AActor* ByName = FCortexLevelUtils::FindActorByLabelOrPath(World, TEXT("CortexSharedName"), NameError);
    TestNull(TEXT("A name shared by two levels is not resolved"), ByName);
    TestEqual(TEXT("Shared name error code"), NameError.ErrorCode, CortexErrorCodes::AmbiguousActor);
    const TArray<TSharedPtr<FJsonValue>>* Matches = nullptr;
    if (TestTrue(TEXT("Shared name error lists the matches"),
        NameError.ErrorDetails.IsValid() && NameError.ErrorDetails->TryGetArrayField(TEXT("matches"), Matches)))
    {
        TArray<FString> Paths;
        for (const TSharedPtr<FJsonValue>& Match : *Matches)
        {
            Paths.Add(Match->AsString());
        }
        TestEqual(TEXT("Two matches"), Paths.Num(), 2);
        TestTrue(TEXT("First path listed"), Paths.Contains(First->GetPathName()));
        TestTrue(TEXT("Second path listed"), Paths.Contains(Second->GetPathName()));
    }

    FCortexCommandResult FindError;
    TestEqual(TEXT("Path resolves the second actor"),
        FCortexLevelUtils::FindActorByLabelOrPath(World, Second->GetPathName(), FindError), Second);
    TestEqual(TEXT("Label resolves the second actor"),
        FCortexLevelUtils::FindActorByLabelOrPath(World, TEXT("CortexSharedName_Second"), FindError), Second);

    return true;
}
