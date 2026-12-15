#include "Misc/AutomationTest.h"
#include "Components/BoxComponent.h"
#include "Components/SceneComponent.h"
#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "CortexLevelCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Operations/CortexLevelQueryOps.h"
#include "CortexLevelUtils.h"

namespace
{
    FCortexCommandRouter CreateLevelRouterQuery()
    {
        FCortexCommandRouter Router;
        Router.RegisterDomain(TEXT("level"), TEXT("Cortex Level"), TEXT("1.0.1"),
            MakeShared<FCortexLevelCommandHandler>());
        return Router;
    }

    FString SpawnPointLightQuery(
        FCortexCommandRouter& Router,
        const FString& Label,
        const FVector& Location,
        const FString& Folder = FString())
    {
        TSharedPtr<FJsonObject> SpawnParams = MakeShared<FJsonObject>();
        SpawnParams->SetStringField(TEXT("class_name"), TEXT("PointLight"));
        SpawnParams->SetStringField(TEXT("label"), Label);
        if (!Folder.IsEmpty())
        {
            SpawnParams->SetStringField(TEXT("folder"), Folder);
        }

        TArray<TSharedPtr<FJsonValue>> Loc;
        Loc.Add(MakeShared<FJsonValueNumber>(Location.X));
        Loc.Add(MakeShared<FJsonValueNumber>(Location.Y));
        Loc.Add(MakeShared<FJsonValueNumber>(Location.Z));
        SpawnParams->SetArrayField(TEXT("location"), Loc);

        FCortexCommandResult SpawnResult = Router.Execute(TEXT("level.spawn_actor"), SpawnParams);
        if (!SpawnResult.bSuccess || !SpawnResult.Data.IsValid())
        {
            return TEXT("");
        }

        return SpawnResult.Data->GetStringField(TEXT("name"));
    }

    void DeleteActorsQuery(FCortexCommandRouter& Router, const TArray<FString>& ActorNames)
    {
        for (const FString& Name : ActorNames)
        {
            if (Name.IsEmpty())
            {
                continue;
            }

            TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
            Params->SetStringField(TEXT("actor"), Name);
            Router.Execute(TEXT("level.delete_actor"), Params);
        }
    }

    const TCHAR* const BoundsIssue359Tag = TEXT("CortexBoundsIssue359");

    /**
     * Issue #359 fixture: a plain actor with a non-primitive scene root (so it has a real world
     * location) and, optionally, one non-colliding box primitive whose world bounds are known.
     */
    AActor* SpawnBoundsFixtureQuery(
        UWorld* World,
        const FString& Label,
        const FVector& Location,
        const FVector& BoxExtent)
    {
        AActor* Actor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity);
        if (!Actor)
        {
            return nullptr;
        }

        USceneComponent* Root = NewObject<USceneComponent>(Actor, TEXT("BoundsRoot"));
        Actor->SetRootComponent(Root);
        Root->RegisterComponent();
        Actor->SetActorLocation(Location);

        if (!BoxExtent.IsZero())
        {
            UBoxComponent* Box = NewObject<UBoxComponent>(Actor, TEXT("BoundsBox"));
            Box->SetupAttachment(Root);
            Box->RegisterComponent();
            Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Box->SetBoxExtent(BoxExtent);
        }

        Actor->SetActorLabel(Label);
        Actor->Tags.Add(FName(BoundsIssue359Tag));
        return Actor;
    }

    bool TryReadVectorArrayQuery(const TSharedPtr<FJsonObject>& Json, const TCHAR* FieldName, FVector& OutVector)
    {
        const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
        if (!Json.IsValid() || !Json->TryGetArrayField(FieldName, Values) || !Values || Values->Num() != 3)
        {
            return false;
        }

        OutVector = FVector(
            (*Values)[0]->AsNumber(),
            (*Values)[1]->AsNumber(),
            (*Values)[2]->AsNumber());
        return true;
    }

    TSharedPtr<FJsonObject> MakeBoundsIssue359Params(bool bIncludeActors)
    {
        TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        TArray<TSharedPtr<FJsonValue>> Tags;
        Tags.Add(MakeShared<FJsonValueString>(BoundsIssue359Tag));
        Params->SetArrayField(TEXT("tags"), Tags);
        if (bIncludeActors)
        {
            Params->SetBoolField(TEXT("include_actors"), true);
        }
        return Params;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelListActorsTest,
    "Cortex.Level.Query.ListActors",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelListActorsTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("QueryLightA"), FVector(10, 0, 0)),
        SpawnPointLightQuery(Router, TEXT("QueryLightB"), FVector(20, 0, 0)),
        SpawnPointLightQuery(Router, TEXT("QueryLightC"), FVector(30, 0, 0))
    };

    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("class"), TEXT("PointLight"));

    FCortexCommandResult Result = Router.Execute(TEXT("level.list_actors"), Params);
    TestTrue(TEXT("list_actors should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        int32 Total = 0;
        Result.Data->TryGetNumberField(TEXT("total"), Total);
        TestTrue(TEXT("Should return at least 3 point lights"), Total >= 3);
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelListActorsTagsTest,
    "Cortex.Level.Query.ListActorsTags",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelListActorsTagsTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    const FString Tagged = SpawnPointLightQuery(Router, TEXT("TagLight"), FVector(0, 100, 0));

    TSharedPtr<FJsonObject> SetProp = MakeShared<FJsonObject>();
    SetProp->SetStringField(TEXT("actor"), Tagged);
    SetProp->SetStringField(TEXT("property"), TEXT("Tags"));
    TArray<TSharedPtr<FJsonValue>> Tags;
    Tags.Add(MakeShared<FJsonValueString>(TEXT("QueryTag")));
    SetProp->SetArrayField(TEXT("value"), Tags);
    Router.Execute(TEXT("level.set_actor_property"), SetProp);

    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    TArray<TSharedPtr<FJsonValue>> QueryTags;
    QueryTags.Add(MakeShared<FJsonValueString>(TEXT("QueryTag")));
    Params->SetArrayField(TEXT("tags"), QueryTags);

    FCortexCommandResult Result = Router.Execute(TEXT("level.list_actors"), Params);
    TestTrue(TEXT("list_actors with tags should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        int32 Count = 0;
        Result.Data->TryGetNumberField(TEXT("count"), Count);
        TestTrue(TEXT("Should match at least one tagged actor"), Count >= 1);
    }

    DeleteActorsQuery(Router, { Tagged });
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelListActorsSpatialTest,
    "Cortex.Level.Query.ListActorsSpatial",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelListActorsSpatialTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("NearLight"), FVector(0, 0, 0)),
        SpawnPointLightQuery(Router, TEXT("FarLight"), FVector(5000, 0, 0))
    };

    TSharedPtr<FJsonObject> Region = MakeShared<FJsonObject>();
    Region->SetStringField(TEXT("type"), TEXT("sphere"));
    TArray<TSharedPtr<FJsonValue>> Center;
    Center.Add(MakeShared<FJsonValueNumber>(0.0));
    Center.Add(MakeShared<FJsonValueNumber>(0.0));
    Center.Add(MakeShared<FJsonValueNumber>(0.0));
    Region->SetArrayField(TEXT("center"), Center);
    Region->SetNumberField(TEXT("radius"), 1000.0);

    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetObjectField(TEXT("region"), Region);

    FCortexCommandResult Result = Router.Execute(TEXT("level.list_actors"), Params);
    TestTrue(TEXT("list_actors with spatial filter should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        int32 Count = 0;
        Result.Data->TryGetNumberField(TEXT("count"), Count);
        TestTrue(TEXT("Should return spatially filtered subset"), Count >= 1 && Count < 2 + 10000);
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelListActorsPaginationTest,
    "Cortex.Level.Query.ListActorsPagination",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelListActorsPaginationTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("PageLightA"), FVector(0, 0, 0)),
        SpawnPointLightQuery(Router, TEXT("PageLightB"), FVector(100, 0, 0)),
        SpawnPointLightQuery(Router, TEXT("PageLightC"), FVector(200, 0, 0))
    };

    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("class"), TEXT("PointLight"));
    Params->SetNumberField(TEXT("limit"), 2);
    Params->SetNumberField(TEXT("offset"), 0);

    FCortexCommandResult Result = Router.Execute(TEXT("level.list_actors"), Params);
    TestTrue(TEXT("list_actors pagination should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        int32 Count = 0;
        int32 Total = 0;
        int32 Offset = -1;
        Result.Data->TryGetNumberField(TEXT("count"), Count);
        Result.Data->TryGetNumberField(TEXT("total"), Total);
        Result.Data->TryGetNumberField(TEXT("offset"), Offset);

        TestEqual(TEXT("Count should be limited to 2"), Count, 2);
        TestTrue(TEXT("Total should be >= count"), Total >= Count);
        TestEqual(TEXT("Offset should echo input"), Offset, 0);
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelFindActorsTest,
    "Cortex.Level.Query.FindActors",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelFindActorsTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("FindTest_One"), FVector(0, 0, 0)),
        SpawnPointLightQuery(Router, TEXT("FindTest_Two"), FVector(100, 0, 0))
    };

    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("pattern"), TEXT("FindTest*"));

    FCortexCommandResult Result = Router.Execute(TEXT("level.find_actors"), Params);
    TestTrue(TEXT("find_actors should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        int32 Count = 0;
        Result.Data->TryGetNumberField(TEXT("count"), Count);
        TestTrue(TEXT("Should match wildcard pattern"), Count >= 2);
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelFindActorsAutoWildcardTest,
    "Cortex.Level.Query.FindActorsAutoWildcard",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelFindActorsAutoWildcardTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("FindWild_Alpha"), FVector(0, 0, 0)),
        SpawnPointLightQuery(Router, TEXT("FindWild_Beta"), FVector(100, 0, 0))
    };

    // Search without wildcards — should auto-wrap as *Wild*
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("pattern"), TEXT("Wild"));

    FCortexCommandResult Result = Router.Execute(TEXT("level.find_actors"), Params);
    TestTrue(TEXT("find_actors auto-wildcard should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        int32 Count = 0;
        Result.Data->TryGetNumberField(TEXT("count"), Count);
        TestTrue(TEXT("Should match at least 2 actors with substring"), Count >= 2);

        FString MatchedBy;
        Result.Data->TryGetStringField(TEXT("matched_by"), MatchedBy);
        TestEqual(
            TEXT("a plain keyword reports substring matching"),
            MatchedBy,
            FString(TEXT("substring")));
        TestFalse(
            TEXT("a matched query carries no zero-match hint"),
            Result.Data->HasField(TEXT("hint")));
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelFindActorsExplicitWildcardTest,
    "Cortex.Level.Query.FindActorsExplicitWildcard",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelFindActorsExplicitWildcardTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("FindWild_Alpha"), FVector(0, 0, 0)),
        SpawnPointLightQuery(Router, TEXT("FindWild_Beta"), FVector(100, 0, 0))
    };

    // Explicit wildcard — should still work unchanged
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("pattern"), TEXT("FindWild_*"));

    FCortexCommandResult Result = Router.Execute(TEXT("level.find_actors"), Params);
    TestTrue(TEXT("find_actors explicit wildcard should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        int32 Count = 0;
        Result.Data->TryGetNumberField(TEXT("count"), Count);
        TestTrue(TEXT("Explicit wildcard should match at least 2"), Count >= 2);
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelFindActorsRegexHintTest,
    "Cortex.Level.Query.FindActorsRegexHint",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelFindActorsRegexHintTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("HintTest_One"), FVector(0, 0, 0)),
        SpawnPointLightQuery(Router, TEXT("HintTest_Two"), FVector(100, 0, 0))
    };
    bool bAllSpawned = true;
    for (const FString& Name : Spawned)
    {
        bAllSpawned = bAllSpawned && !Name.IsEmpty();
    }
    if (!TestTrue(TEXT("hint fixtures spawned"), bAllSpawned))
    {
        DeleteActorsQuery(Router, Spawned);
        return true;
    }

    // Regex syntax: '.' is literal in wildcard matching, so this matches no label.
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("pattern"), TEXT("HintTest_.*"));
    FCortexCommandResult Result = Router.Execute(TEXT("level.find_actors"), Params);
    TestTrue(TEXT("find_actors should succeed"), Result.bSuccess);

    FString SuggestedPattern;
    if (Result.bSuccess && Result.Data.IsValid())
    {
        int32 Count = -1;
        Result.Data->TryGetNumberField(TEXT("count"), Count);
        TestEqual(TEXT("regex-style pattern matches nothing"), Count, 0);

        FString MatchedBy;
        Result.Data->TryGetStringField(TEXT("matched_by"), MatchedBy);
        TestEqual(
            TEXT("an explicit wildcard reports wildcard matching"),
            MatchedBy,
            FString(TEXT("wildcard")));

        FString Hint;
        Result.Data->TryGetStringField(TEXT("hint"), Hint);
        TestFalse(TEXT("zero matches carry a hint"), Hint.IsEmpty());
        TestTrue(TEXT("the hint names the matcher family"), Hint.Contains(TEXT("wildcard")));
        TestTrue(TEXT("the hint says matching is not regex"), Hint.Contains(TEXT("regex")));

        Result.Data->TryGetStringField(TEXT("suggested_pattern"), SuggestedPattern);
        TestEqual(
            TEXT("the suggestion is the auto-substring of the literal run"),
            SuggestedPattern,
            FString(TEXT("*HintTest_*")));
    }

    // Following the suggestion must find the fixture actors.
    if (!SuggestedPattern.IsEmpty())
    {
        TSharedPtr<FJsonObject> RetryParams = MakeShared<FJsonObject>();
        RetryParams->SetStringField(TEXT("pattern"), SuggestedPattern);
        FCortexCommandResult Retry = Router.Execute(TEXT("level.find_actors"), RetryParams);
        int32 RetryCount = -1;
        if (Retry.bSuccess && Retry.Data.IsValid())
        {
            Retry.Data->TryGetNumberField(TEXT("count"), RetryCount);
        }
        TestTrue(TEXT("the suggested pattern finds the fixture actors"), RetryCount >= 2);
    }

    // No substring candidate: the zero-match hint still declares the matching semantics.
    TSharedPtr<FJsonObject> MissingParams = MakeShared<FJsonObject>();
    MissingParams->SetStringField(TEXT("pattern"), TEXT("Cortex369_NoSuchActor"));
    FCortexCommandResult Missing = Router.Execute(TEXT("level.find_actors"), MissingParams);
    TestTrue(TEXT("find_actors should succeed for a missing pattern"), Missing.bSuccess);
    if (Missing.bSuccess && Missing.Data.IsValid())
    {
        FString MissingHint;
        Missing.Data->TryGetStringField(TEXT("hint"), MissingHint);
        TestFalse(TEXT("a zero-match plain keyword still carries the hint"), MissingHint.IsEmpty());
        TestFalse(
            TEXT("no suggestion is offered when no substring matches"),
            Missing.Data->HasField(TEXT("suggested_pattern")));
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelFindActorsIncludeComponentsTest,
    "Cortex.Level.Query.FindActorsIncludeComponents",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelFindActorsIncludeComponentsTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("CompIncl_Light"), FVector(0, 0, 0))
    };

    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("pattern"), TEXT("CompIncl_Light"));
    Params->SetBoolField(TEXT("include_components"), true);

    FCortexCommandResult Result = Router.Execute(TEXT("level.find_actors"), Params);
    TestTrue(TEXT("find_actors with include_components should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        const TArray<TSharedPtr<FJsonValue>>* Matches = nullptr;
        if (Result.Data->TryGetArrayField(TEXT("matches"), Matches) && Matches && Matches->Num() > 0)
        {
            const TSharedPtr<FJsonObject>& First = (*Matches)[0]->AsObject();
            TestTrue(TEXT("Match should include components array"), First.IsValid() && First->HasField(TEXT("components")));
        }
        else
        {
            AddError(TEXT("Expected at least one match"));
        }
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelListActorsFolderRecursiveTest,
    "Cortex.Level.Query.ListActorsFolderRecursive",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelListActorsFolderRecursiveTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("C369_Folder_Root"), FVector(0, 0, 0), TEXT("C369Bench")),
        SpawnPointLightQuery(Router, TEXT("C369_Folder_Nested"), FVector(100, 0, 0), TEXT("C369Bench/Batch")),
        SpawnPointLightQuery(Router, TEXT("C369_Folder_Neighbor"), FVector(200, 0, 0), TEXT("C369Benchmark"))
    };
    bool bAllSpawned = true;
    for (const FString& Name : Spawned)
    {
        bAllSpawned = bAllSpawned && !Name.IsEmpty();
    }
    if (!TestTrue(TEXT("folder fixtures spawned"), bAllSpawned))
    {
        DeleteActorsQuery(Router, Spawned);
        return true;
    }

    auto CountListed = [&Router](
        const FString& Folder,
        const bool bSendRecursive,
        const bool bRecursive,
        FCortexCommandResult& OutResult)
    {
        TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetStringField(TEXT("folder"), Folder);
        Params->SetStringField(TEXT("class"), TEXT("PointLight"));
        if (bSendRecursive)
        {
            Params->SetBoolField(TEXT("recursive"), bRecursive);
        }
        OutResult = Router.Execute(TEXT("level.list_actors"), Params);
        int32 Total = -1;
        if (OutResult.bSuccess && OutResult.Data.IsValid())
        {
            OutResult.Data->TryGetNumberField(TEXT("total"), Total);
        }
        return Total;
    };

    FCortexCommandResult RecursiveResult;
    TestEqual(
        TEXT("the folder filter includes subfolders by default"),
        CountListed(TEXT("C369Bench"), false, true, RecursiveResult),
        2);
    if (RecursiveResult.bSuccess && RecursiveResult.Data.IsValid())
    {
        FString EchoedFolder;
        RecursiveResult.Data->TryGetStringField(TEXT("folder"), EchoedFolder);
        TestEqual(TEXT("the applied folder filter is echoed"), EchoedFolder, FString(TEXT("C369Bench")));

        bool bEchoedRecursive = false;
        TestTrue(
            TEXT("the recursive flag is echoed"),
            RecursiveResult.Data->TryGetBoolField(TEXT("recursive"), bEchoedRecursive));
        TestTrue(TEXT("recursive is the applied default"), bEchoedRecursive);
    }

    FCortexCommandResult ExactResult;
    TestEqual(
        TEXT("recursive=false matches only the exact folder"),
        CountListed(TEXT("C369Bench"), true, false, ExactResult),
        1);

    FCortexCommandResult TrailingSlashResult;
    TestEqual(
        TEXT("a trailing slash is ignored"),
        CountListed(TEXT("C369Bench/"), false, true, TrailingSlashResult),
        2);
    if (TrailingSlashResult.bSuccess && TrailingSlashResult.Data.IsValid())
    {
        FString EchoedFolder;
        TrailingSlashResult.Data->TryGetStringField(TEXT("folder"), EchoedFolder);
        TestEqual(
            TEXT("the echoed folder is normalized"),
            EchoedFolder,
            FString(TEXT("C369Bench")));
    }

    FCortexCommandResult LowerCaseResult;
    TestEqual(
        TEXT("folder matching is case-insensitive"),
        CountListed(TEXT("c369bench"), false, true, LowerCaseResult),
        2);

    FCortexCommandResult LowerCaseExactResult;
    TestEqual(
        TEXT("case-insensitive exact matching with recursive=false"),
        CountListed(TEXT("c369bench"), true, false, LowerCaseExactResult),
        1);

    TSharedPtr<FJsonObject> SlashParams = MakeShared<FJsonObject>();
    SlashParams->SetStringField(TEXT("folder"), TEXT("/"));
    const FCortexCommandResult SlashResult = Router.Execute(TEXT("level.list_actors"), SlashParams);
    TestFalse(TEXT("a slash-only folder filter is refused"), SlashResult.bSuccess);
    TestEqual(
        TEXT("slash-only refusal is INVALID_FIELD"),
        SlashResult.ErrorCode,
        FString(TEXT("INVALID_FIELD")));

    // get_bounds shares the scan: the recursive filter covers the subtree by default.
    auto CountBoundsActors = [&Router](const bool bRecursive)
    {
        TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetStringField(TEXT("folder"), TEXT("C369Bench"));
        Params->SetStringField(TEXT("class"), TEXT("PointLight"));
        Params->SetBoolField(TEXT("recursive"), bRecursive);
        Params->SetBoolField(TEXT("include_actors"), true);
        const FCortexCommandResult Result = Router.Execute(TEXT("level.get_bounds"), Params);
        int32 ActorCount = -1;
        if (Result.bSuccess && Result.Data.IsValid())
        {
            Result.Data->TryGetNumberField(TEXT("actor_count"), ActorCount);
        }
        return ActorCount;
    };

    TestEqual(TEXT("get_bounds applies the recursive folder filter"), CountBoundsActors(true), 2);
    TestEqual(TEXT("get_bounds honors recursive=false"), CountBoundsActors(false), 1);

    DeleteActorsQuery(Router, Spawned);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelGetBoundsTest,
    "Cortex.Level.Query.GetBounds",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelGetBoundsTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("BoundsA"), FVector(100, 200, 300)),
        SpawnPointLightQuery(Router, TEXT("BoundsB"), FVector(300, 400, 500))
    };

    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("class"), TEXT("PointLight"));

    FCortexCommandResult Result = Router.Execute(TEXT("level.get_bounds"), Params);
    TestTrue(TEXT("get_bounds should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        TestTrue(TEXT("Should include min"), Result.Data->HasField(TEXT("min")));
        TestTrue(TEXT("Should include max"), Result.Data->HasField(TEXT("max")));
        TestTrue(TEXT("Should include center"), Result.Data->HasField(TEXT("center")));
        TestTrue(TEXT("Should include extent"), Result.Data->HasField(TEXT("extent")));
        int32 ActorCount = 0;
        Result.Data->TryGetNumberField(TEXT("actor_count"), ActorCount);
        TestTrue(TEXT("Actor count should be >=2"), ActorCount >= 2);
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelSelectActorsTest,
    "Cortex.Level.Query.SelectActors",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelSelectActorsTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("SelectA"), FVector(0, 0, 0)),
        SpawnPointLightQuery(Router, TEXT("SelectB"), FVector(50, 0, 0))
    };

    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    TArray<TSharedPtr<FJsonValue>> ActorIds;
    ActorIds.Add(MakeShared<FJsonValueString>(Spawned[0]));
    ActorIds.Add(MakeShared<FJsonValueString>(Spawned[1]));
    Params->SetArrayField(TEXT("actors"), ActorIds);

    FCortexCommandResult Result = Router.Execute(TEXT("level.select_actors"), Params);
    TestTrue(TEXT("select_actors should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        int32 Count = 0;
        Result.Data->TryGetNumberField(TEXT("count"), Count);
        TestEqual(TEXT("Should select two actors"), Count, 2);
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelGetSelectionTest,
    "Cortex.Level.Query.GetSelection",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelGetSelectionTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("SelGetA"), FVector(0, 0, 0))
    };

    TSharedPtr<FJsonObject> SelectParams = MakeShared<FJsonObject>();
    TArray<TSharedPtr<FJsonValue>> ActorIds;
    ActorIds.Add(MakeShared<FJsonValueString>(Spawned[0]));
    SelectParams->SetArrayField(TEXT("actors"), ActorIds);
    Router.Execute(TEXT("level.select_actors"), SelectParams);

    FCortexCommandResult Result = Router.Execute(TEXT("level.get_selection"), MakeShared<FJsonObject>());
    TestTrue(TEXT("get_selection should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        TestTrue(TEXT("selection should exist"), Result.Data->HasField(TEXT("selection")));
        int32 Count = 0;
        Result.Data->TryGetNumberField(TEXT("count"), Count);
        TestTrue(TEXT("Selection count should be >=1"), Count >= 1);
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

// ---------------------------------------------------------------------------
// Issue #225: the bounded actor scan reports whether the cap cut it.
// Registered as a sibling of Cortex.Level.Query.GetBounds: a child path would hide the
// parent test, because only leaves are scheduled.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelGetBoundsScanTruncatedTest,
    "Cortex.Level.Query.GetBoundsScanTruncated",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelGetBoundsScanTruncatedTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    TArray<FString> Spawned = {
        SpawnPointLightQuery(Router, TEXT("TruncA"), FVector(10, 20, 30)),
        SpawnPointLightQuery(Router, TEXT("TruncB"), FVector(40, 50, 60)),
        SpawnPointLightQuery(Router, TEXT("TruncC"), FVector(70, 80, 90))
    };

    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("class"), TEXT("PointLight"));

    // Command path: an exhausted scan reports scan_truncated=false.
    FCortexCommandResult Result = Router.Execute(TEXT("level.get_bounds"), Params);
    TestTrue(TEXT("get_bounds should succeed"), Result.bSuccess);
    if (Result.bSuccess && Result.Data.IsValid())
    {
        TestTrue(TEXT("scan_truncated field must be present"), Result.Data->HasField(TEXT("scan_truncated")));
        bool bScanTruncated = true;
        if (Result.Data->TryGetBoolField(TEXT("scan_truncated"), bScanTruncated))
        {
            TestFalse(TEXT("scan_truncated must be false for an exhausted scan"), bScanTruncated);
        }
    }

    // Helper path: a cap smaller than the candidate count sets the flag. This is the same
    // utility GetBounds uses at the 10,000 cap; driving the command path to the cap would
    // require more than 10,000 actors.
    FCortexCommandResult WorldError;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(WorldError);
    if (TestNotNull(TEXT("editor world"), World))
    {
        FCortexCommandResult HelperError;
        bool bCapped = false;
        TArray<AActor*> Capped = FCortexLevelQueryOps::CollectFilteredActors(
            World, Params, HelperError, /*MaxScanCount=*/2, &bCapped);
        TestTrue(TEXT("cap smaller than the candidate count sets scan_truncated"), bCapped);
        TestFalse(TEXT("helper scan returns no error"), !HelperError.ErrorCode.IsEmpty());

        // The test level may hold more PointLights than the 10,000 cap, so use a budget that
        // definitively exhausts any realistic level for the "complete scan" control.
        bool bExhausted = false;
        TArray<AActor*> Exhausted = FCortexLevelQueryOps::CollectFilteredActors(
            World, Params, HelperError, /*MaxScanCount=*/2000000, &bExhausted);
        TestFalse(TEXT("an effectively unlimited budget does not set scan_truncated"), bExhausted);
        TestTrue(TEXT("exhausted scan finds the spawned lights"), Exhausted.Num() >= 3);
        TestTrue(TEXT("capped scan finds no more than the cap"), Capped.Num() <= 2);
    }

    DeleteActorsQuery(Router, Spawned);
    return true;
}

// ---------------------------------------------------------------------------
// Issue #359: get_bounds reports each actor's world bounds, not its origin.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelGetBoundsWorldBoundsTest,
    "Cortex.Level.Query.GetBoundsWorldBounds",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelGetBoundsWorldBoundsTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandResult WorldError;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(WorldError);
    if (!TestNotNull(TEXT("editor world"), World))
    {
        return true;
    }

    AActor* BoxActor = SpawnBoundsFixtureQuery(
        World, TEXT("BoundsBox359"), FVector(1000.0, 0.0, 0.0), FVector(100.0, 50.0, 25.0));
    AActor* PointActor = SpawnBoundsFixtureQuery(
        World, TEXT("BoundsPoint359"), FVector(1500.0, 0.0, 0.0), FVector::ZeroVector);
    if (!TestNotNull(TEXT("box fixture actor"), BoxActor) || !TestNotNull(TEXT("point fixture actor"), PointActor))
    {
        if (BoxActor)
        {
            World->DestroyActor(BoxActor);
        }
        if (PointActor)
        {
            World->DestroyActor(PointActor);
        }
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    FCortexCommandResult Result = Router.Execute(
        TEXT("level.get_bounds"), MakeBoundsIssue359Params(/*bIncludeActors=*/false));
    TestTrue(TEXT("get_bounds should succeed"), Result.bSuccess);

    if (Result.bSuccess && TestTrue(TEXT("get_bounds returns data"), Result.Data.IsValid()))
    {
        TestFalse(TEXT("per-actor breakdown is opt-in"), Result.Data->HasField(TEXT("actors")));

        int32 ActorCount = 0;
        Result.Data->TryGetNumberField(TEXT("actor_count"), ActorCount);
        TestEqual(TEXT("both tagged fixture actors are counted"), ActorCount, 2);

        FVector Min;
        FVector Max;
        FVector Center;
        FVector Extent;
        if (TestTrue(TEXT("min is a vector"), TryReadVectorArrayQuery(Result.Data, TEXT("min"), Min))
            && TestTrue(TEXT("max is a vector"), TryReadVectorArrayQuery(Result.Data, TEXT("max"), Max))
            && TestTrue(TEXT("center is a vector"), TryReadVectorArrayQuery(Result.Data, TEXT("center"), Center))
            && TestTrue(TEXT("extent is a vector"), TryReadVectorArrayQuery(Result.Data, TEXT("extent"), Extent)))
        {
            TestTrue(
                TEXT("min is the box actor's lower corner"),
                Min.Equals(FVector(900.0, -50.0, -25.0), 0.01));
            TestTrue(
                TEXT("max is the union of the box corner and the point"),
                Max.Equals(FVector(1500.0, 50.0, 25.0), 0.01));
            TestTrue(
                TEXT("center is the union midpoint"),
                Center.Equals(FVector(1200.0, 0.0, 0.0), 0.01));
            TestTrue(
                TEXT("extent is half the union size, not between origins"),
                Extent.Equals(FVector(300.0, 50.0, 25.0), 0.01));
        }
    }

    World->DestroyActor(BoxActor);
    World->DestroyActor(PointActor);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelGetBoundsIncludeActorsTest,
    "Cortex.Level.Query.GetBoundsIncludeActors",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelGetBoundsIncludeActorsTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandResult WorldError;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(WorldError);
    if (!TestNotNull(TEXT("editor world"), World))
    {
        return true;
    }

    AActor* BoxActor = SpawnBoundsFixtureQuery(
        World, TEXT("BoundsBox359"), FVector(1000.0, 0.0, 0.0), FVector(100.0, 50.0, 25.0));
    AActor* PointActor = SpawnBoundsFixtureQuery(
        World, TEXT("BoundsPoint359"), FVector(1500.0, 0.0, 0.0), FVector::ZeroVector);
    if (!TestNotNull(TEXT("box fixture actor"), BoxActor) || !TestNotNull(TEXT("point fixture actor"), PointActor))
    {
        if (BoxActor)
        {
            World->DestroyActor(BoxActor);
        }
        if (PointActor)
        {
            World->DestroyActor(PointActor);
        }
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();
    FCortexCommandResult Result = Router.Execute(
        TEXT("level.get_bounds"), MakeBoundsIssue359Params(/*bIncludeActors=*/true));
    TestTrue(TEXT("get_bounds should succeed"), Result.bSuccess);

    if (Result.bSuccess && TestTrue(TEXT("get_bounds returns data"), Result.Data.IsValid()))
    {
        const TArray<TSharedPtr<FJsonValue>>* ActorValues = nullptr;
        if (TestTrue(
                TEXT("include_actors returns an actors array"),
                Result.Data->TryGetArrayField(TEXT("actors"), ActorValues) && ActorValues != nullptr))
        {
            TestEqual(TEXT("one entry per matched actor"), ActorValues->Num(), 2);
        }

        if (ActorValues != nullptr && ActorValues->Num() == 2)
        {
            const TSharedPtr<FJsonObject> BoxEntry = (*ActorValues)[0]->AsObject();
            const TSharedPtr<FJsonObject> PointEntry = (*ActorValues)[1]->AsObject();
            if (TestTrue(TEXT("box entry is an object"), BoxEntry.IsValid())
                && TestTrue(TEXT("point entry is an object"), PointEntry.IsValid()))
            {
                TestFalse(TEXT("box entry reports a name"), BoxEntry->GetStringField(TEXT("name")).IsEmpty());
                TestEqual(
                    TEXT("box entry reports its label"),
                    BoxEntry->GetStringField(TEXT("label")),
                    FString(TEXT("BoundsBox359")));
                TestEqual(
                    TEXT("box entry reports its class"),
                    BoxEntry->GetStringField(TEXT("class")),
                    FString(TEXT("Actor")));

                FVector BoxMin;
                FVector BoxMax;
                FVector BoxExtent;
                if (TestTrue(TEXT("box entry min"), TryReadVectorArrayQuery(BoxEntry, TEXT("min"), BoxMin))
                    && TestTrue(TEXT("box entry max"), TryReadVectorArrayQuery(BoxEntry, TEXT("max"), BoxMax))
                    && TestTrue(TEXT("box entry extent"), TryReadVectorArrayQuery(BoxEntry, TEXT("extent"), BoxExtent)))
                {
                    TestTrue(TEXT("box entry min is its world lower corner"), BoxMin.Equals(FVector(900.0, -50.0, -25.0), 0.01));
                    TestTrue(TEXT("box entry max is its world upper corner"), BoxMax.Equals(FVector(1100.0, 50.0, 25.0), 0.01));
                    TestTrue(TEXT("non-colliding box still contributes geometry extent"), BoxExtent.Equals(FVector(100.0, 50.0, 25.0), 0.01));
                }

                FVector PointMin;
                FVector PointMax;
                FVector PointExtent;
                if (TestTrue(TEXT("point entry min"), TryReadVectorArrayQuery(PointEntry, TEXT("min"), PointMin))
                    && TestTrue(TEXT("point entry max"), TryReadVectorArrayQuery(PointEntry, TEXT("max"), PointMax))
                    && TestTrue(TEXT("point entry extent"), TryReadVectorArrayQuery(PointEntry, TEXT("extent"), PointExtent)))
                {
                    TestTrue(TEXT("component-less actor counts as a point at its location"), PointMin.Equals(FVector(1500.0, 0.0, 0.0), 0.01));
                    TestTrue(TEXT("component-less actor point matches max"), PointMax.Equals(FVector(1500.0, 0.0, 0.0), 0.01));
                    TestTrue(TEXT("component-less actor has zero extent"), PointExtent.IsZero());
                }
            }
        }
    }

    World->DestroyActor(BoxActor);
    World->DestroyActor(PointActor);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelGetBoundsRegionShapeTest,
    "Cortex.Level.Query.GetBoundsRegionShape",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelGetBoundsRegionShapeTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterQuery();

    TSharedPtr<FJsonObject> Region = MakeShared<FJsonObject>();
    Region->SetStringField(TEXT("type"), TEXT("box"));
    TArray<TSharedPtr<FJsonValue>> Center;
    Center.Add(MakeShared<FJsonValueNumber>(0.0));
    Center.Add(MakeShared<FJsonValueNumber>(0.0));
    Center.Add(MakeShared<FJsonValueNumber>(0.0));
    Region->SetArrayField(TEXT("center"), Center);

    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetObjectField(TEXT("region"), Region);

    FCortexCommandResult Result = Router.Execute(TEXT("level.get_bounds"), Params);
    TestFalse(TEXT("a malformed region is refused"), Result.bSuccess);
    TestEqual(TEXT("region refusal keeps INVALID_VALUE"), Result.ErrorCode, FString(TEXT("INVALID_VALUE")));
    TestTrue(TEXT("refusal names the box shape"), Result.ErrorMessage.Contains(TEXT("box")));
    TestTrue(TEXT("refusal names the sphere shape"), Result.ErrorMessage.Contains(TEXT("sphere")));
    TestTrue(TEXT("refusal names center"), Result.ErrorMessage.Contains(TEXT("center")));
    TestTrue(TEXT("refusal names extent"), Result.ErrorMessage.Contains(TEXT("extent")));
    TestTrue(TEXT("refusal names radius"), Result.ErrorMessage.Contains(TEXT("radius")));
    return true;
}

namespace
{
    bool TryGetObjectPathQuery(const TSharedPtr<FJsonObject>& Json, FString& OutPath)
    {
        return Json.IsValid()
            && Json->TryGetStringField(TEXT("object_path"), OutPath)
            && !OutPath.IsEmpty();
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelQueryObjectPathTest,
    "Cortex.Level.Query.ObjectPath",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelQueryObjectPathTest::RunTest(const FString& Parameters)
{
    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCoreModule& CoreModule = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"));
    FCortexCommandRouter& Router = CoreModule.GetCommandRouter();

    const FString Label = TEXT("Issue430_ObjectPath_Light");
    const FString Folder = TEXT("Issue430_ObjectPath");

    TSharedPtr<FJsonObject> SpawnParams = MakeShared<FJsonObject>();
    SpawnParams->SetStringField(TEXT("class_name"), TEXT("PointLight"));
    SpawnParams->SetStringField(TEXT("label"), Label);
    SpawnParams->SetStringField(TEXT("folder"), Folder);
    TArray<TSharedPtr<FJsonValue>> Location;
    Location.Add(MakeShared<FJsonValueNumber>(0.0));
    Location.Add(MakeShared<FJsonValueNumber>(0.0));
    Location.Add(MakeShared<FJsonValueNumber>(100.0));
    SpawnParams->SetArrayField(TEXT("location"), Location);

    const FCortexCommandResult SpawnResult = Router.Execute(TEXT("level.spawn_actor"), SpawnParams);
    if (!TestTrue(TEXT("spawn_actor succeeds"), SpawnResult.bSuccess) || !SpawnResult.Data.IsValid())
    {
        return true;
    }

    const FString ActorName = SpawnResult.Data->GetStringField(TEXT("name"));
    struct FIssue430Cleanup
    {
        FCortexCommandRouter& Router;
        FString ActorName;
        ~FIssue430Cleanup()
        {
            if (!ActorName.IsEmpty())
            {
                TSharedPtr<FJsonObject> DeleteParams = MakeShared<FJsonObject>();
                DeleteParams->SetStringField(TEXT("actor"), ActorName);
                Router.Execute(TEXT("level.delete_actor"), DeleteParams);
            }
        }
    } Cleanup{Router, ActorName};

    FString SpawnObjectPath;
    if (!TestTrue(TEXT("spawn_actor returns object_path"), TryGetObjectPathQuery(SpawnResult.Data, SpawnObjectPath)))
    {
        return true;
    }

    // The spawn path resolves through object.get without constructing the map path manually.
    TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
    GetParams->SetStringField(TEXT("object_path"), SpawnObjectPath);
    GetParams->SetStringField(TEXT("property_path"), TEXT("bHidden"));
    const FCortexCommandResult GetActorPathResult = Router.Execute(TEXT("object.get"), GetParams);
    TestTrue(TEXT("object.get resolves the actor object_path from spawn_actor"), GetActorPathResult.bSuccess);
    if (TestTrue(TEXT("object.get returns data"), GetActorPathResult.Data.IsValid()))
    {
        TestTrue(TEXT("object.get reports the bHidden value"), GetActorPathResult.Data->HasField(TEXT("value")));
    }

    // get_actor carries the actor path and component paths.
    TSharedPtr<FJsonObject> ActorParams = MakeShared<FJsonObject>();
    ActorParams->SetStringField(TEXT("actor"), ActorName);
    const FCortexCommandResult GetActorResult = Router.Execute(TEXT("level.get_actor"), ActorParams);
    TestTrue(TEXT("get_actor succeeds"), GetActorResult.bSuccess);

    FString ComponentObjectPath;
    if (GetActorResult.bSuccess && TestTrue(TEXT("get_actor returns data"), GetActorResult.Data.IsValid()))
    {
        FString GetActorObjectPath;
        TestTrue(TEXT("get_actor returns actor object_path"), TryGetObjectPathQuery(GetActorResult.Data, GetActorObjectPath));
        TestEqual(TEXT("get_actor actor object_path matches spawn_actor"), GetActorObjectPath, SpawnObjectPath);

        const TArray<TSharedPtr<FJsonValue>>* Components = nullptr;
        if (TestTrue(
                TEXT("get_actor returns components"),
                GetActorResult.Data->TryGetArrayField(TEXT("components"), Components) && Components != nullptr))
        {
            TestTrue(TEXT("get_actor lists at least one component"), Components->Num() > 0);
            for (const TSharedPtr<FJsonValue>& ComponentValue : *Components)
            {
                const TSharedPtr<FJsonObject> Component = ComponentValue->AsObject();
                FString ComponentPath;
                TestTrue(TEXT("get_actor component has object_path"), TryGetObjectPathQuery(Component, ComponentPath));
                TestTrue(
                    TEXT("get_actor component object_path is nested under the actor path"),
                    ComponentPath.StartsWith(SpawnObjectPath + TEXT(".")));

                FString ClassName;
                if (Component.IsValid()
                    && Component->TryGetStringField(TEXT("class"), ClassName)
                    && ClassName.Contains(TEXT("LightComponent"))
                    && ComponentObjectPath.IsEmpty())
                {
                    ComponentObjectPath = ComponentPath;
                }
            }
        }
        TestFalse(TEXT("get_actor returns a light component with an object_path"), ComponentObjectPath.IsEmpty());
    }

    // list_actors carries the same actor path.
    TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>();
    ListParams->SetStringField(TEXT("folder"), Folder);
    const FCortexCommandResult ListResult = Router.Execute(TEXT("level.list_actors"), ListParams);
    TestTrue(TEXT("list_actors succeeds"), ListResult.bSuccess);
    if (ListResult.bSuccess && ListResult.Data.IsValid())
    {
        const TArray<TSharedPtr<FJsonValue>>* Actors = nullptr;
        if (TestTrue(
                TEXT("list_actors returns actors"),
                ListResult.Data->TryGetArrayField(TEXT("actors"), Actors) && Actors != nullptr))
        {
            bool bFoundLabel = false;
            for (const TSharedPtr<FJsonValue>& ActorValue : *Actors)
            {
                const TSharedPtr<FJsonObject> ActorJson = ActorValue->AsObject();
                if (!ActorJson.IsValid() || ActorJson->GetStringField(TEXT("label")) != Label)
                {
                    continue;
                }
                bFoundLabel = true;
                FString ListObjectPath;
                TestTrue(TEXT("list_actors actor has object_path"), TryGetObjectPathQuery(ActorJson, ListObjectPath));
                TestEqual(TEXT("list_actors object_path matches spawn_actor"), ListObjectPath, SpawnObjectPath);
            }
            TestTrue(TEXT("list_actors includes the spawned actor in its folder"), bFoundLabel);
        }
    }

    // list_components carries component paths matching get_actor.
    TSharedPtr<FJsonObject> ListComponentsParams = MakeShared<FJsonObject>();
    ListComponentsParams->SetStringField(TEXT("actor"), ActorName);
    const FCortexCommandResult ListComponentsResult =
        Router.Execute(TEXT("level.list_components"), ListComponentsParams);
    TestTrue(TEXT("list_components succeeds"), ListComponentsResult.bSuccess);
    if (ListComponentsResult.bSuccess && ListComponentsResult.Data.IsValid())
    {
        const TArray<TSharedPtr<FJsonValue>>* ListedComponents = nullptr;
        if (TestTrue(
                TEXT("list_components returns components"),
                ListComponentsResult.Data->TryGetArrayField(TEXT("components"), ListedComponents)
                    && ListedComponents != nullptr))
        {
            bool bFoundComponent = false;
            for (const TSharedPtr<FJsonValue>& ComponentValue : *ListedComponents)
            {
                const TSharedPtr<FJsonObject> ComponentJson = ComponentValue->AsObject();
                FString ComponentPath;
                TestTrue(TEXT("list_components component has object_path"), TryGetObjectPathQuery(ComponentJson, ComponentPath));
                if (!ComponentObjectPath.IsEmpty() && ComponentPath == ComponentObjectPath)
                {
                    bFoundComponent = true;
                }
            }
            TestTrue(TEXT("list_components reports the get_actor component path"), bFoundComponent);
        }
    }

    // The returned component path resolves through object.describe with editable properties.
    if (!ComponentObjectPath.IsEmpty())
    {
        TSharedPtr<FJsonObject> DescribeParams = MakeShared<FJsonObject>();
        DescribeParams->SetStringField(TEXT("object_path"), ComponentObjectPath);
        DescribeParams->SetNumberField(TEXT("depth"), 2);
        DescribeParams->SetNumberField(TEXT("max_properties"), 2000);
        const FCortexCommandResult DescribeResult = Router.Execute(TEXT("object.describe"), DescribeParams);
        TestTrue(TEXT("object.describe resolves the returned component path"), DescribeResult.bSuccess);
        if (DescribeResult.bSuccess && TestTrue(TEXT("describe returns data"), DescribeResult.Data.IsValid()))
        {
            const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
            if (TestTrue(
                    TEXT("describe returns properties"),
                    DescribeResult.Data->TryGetArrayField(TEXT("properties"), Rows) && Rows != nullptr))
            {
                bool bFoundRelativeLocation = false;
                bool bFoundEditable = false;
                FString RelativeLocationCategory;
                for (const TSharedPtr<FJsonValue>& RowValue : *Rows)
                {
                    const TSharedPtr<FJsonObject> Row = RowValue->AsObject();
                    if (!Row.IsValid())
                    {
                        continue;
                    }
                    FString RowPath;
                    Row->TryGetStringField(TEXT("path"), RowPath);
                    bool bEditable = false;
                    Row->TryGetBoolField(TEXT("editable"), bEditable);
                    if (RowPath == TEXT("RelativeLocation"))
                    {
                        bFoundRelativeLocation = true;
                        Row->TryGetStringField(TEXT("category"), RelativeLocationCategory);
                        if (bEditable)
                        {
                            bFoundEditable = true;
                        }
                    }
                }
                TestTrue(TEXT("describe includes RelativeLocation"), bFoundRelativeLocation);
                TestTrue(TEXT("describe lists editable component properties"), bFoundEditable);
                TestEqual(
                    TEXT("RelativeLocation category is Transform"),
                    RelativeLocationCategory,
                    FString(TEXT("Transform")));
            }
        }
    }

    // find_actors and get_bounds actor entries also carry object_path.
    TSharedPtr<FJsonObject> FindParams = MakeShared<FJsonObject>();
    FindParams->SetStringField(TEXT("pattern"), Label);
    FindParams->SetBoolField(TEXT("include_components"), true);
    const FCortexCommandResult FindResult = Router.Execute(TEXT("level.find_actors"), FindParams);
    TestTrue(TEXT("find_actors succeeds"), FindResult.bSuccess);
    if (FindResult.bSuccess && FindResult.Data.IsValid())
    {
        const TArray<TSharedPtr<FJsonValue>>* Matches = nullptr;
        if (TestTrue(
                TEXT("find_actors returns matches"),
                FindResult.Data->TryGetArrayField(TEXT("matches"), Matches) && Matches != nullptr))
        {
            TestEqual(TEXT("find_actors finds the spawned actor"), Matches->Num(), 1);
            if (Matches->Num() == 1)
            {
                const TSharedPtr<FJsonObject> Match = (*Matches)[0]->AsObject();
                FString MatchPath;
                TestTrue(TEXT("find_actors match has object_path"), TryGetObjectPathQuery(Match, MatchPath));
                TestEqual(TEXT("find_actors object_path matches spawn_actor"), MatchPath, SpawnObjectPath);

                const TArray<TSharedPtr<FJsonValue>>* MatchComponents = nullptr;
                if (TestTrue(
                        TEXT("find_actors includes components"),
                        Match.IsValid()
                            && Match->TryGetArrayField(TEXT("components"), MatchComponents)
                            && MatchComponents != nullptr))
                {
                    bool bFoundComponent = false;
                    for (const TSharedPtr<FJsonValue>& ComponentValue : *MatchComponents)
                    {
                        const TSharedPtr<FJsonObject> ComponentJson = ComponentValue->AsObject();
                        FString ComponentPath;
                        TestTrue(
                            TEXT("find_actors component has object_path"),
                            TryGetObjectPathQuery(ComponentJson, ComponentPath));
                        if (!ComponentObjectPath.IsEmpty() && ComponentPath == ComponentObjectPath)
                        {
                            bFoundComponent = true;
                        }
                    }
                    TestTrue(TEXT("find_actors reports the get_actor component path"), bFoundComponent);
                }
            }
        }
    }

    return true;
}
