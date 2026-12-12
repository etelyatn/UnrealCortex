#include "Misc/AutomationTest.h"
#include "Components/BoxComponent.h"
#include "Components/SceneComponent.h"
#include "CortexCommandRouter.h"
#include "CortexLevelCommandHandler.h"
#include "CortexLevelUtils.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

namespace
{
    FCortexCommandRouter CreateLevelRouterPlacement()
    {
        FCortexCommandRouter Router;
        Router.RegisterDomain(TEXT("level"), TEXT("Cortex Level"), TEXT("1.0.1"),
            MakeShared<FCortexLevelCommandHandler>());
        return Router;
    }

    void SetVectorFieldPlacement(
        const TSharedPtr<FJsonObject>& Json,
        const TCHAR* FieldName,
        const FVector& Value)
    {
        TArray<TSharedPtr<FJsonValue>> Array;
        Array.Add(MakeShared<FJsonValueNumber>(Value.X));
        Array.Add(MakeShared<FJsonValueNumber>(Value.Y));
        Array.Add(MakeShared<FJsonValueNumber>(Value.Z));
        Json->SetArrayField(FieldName, Array);
    }

    bool TryReadVectorPlacement(
        const TSharedPtr<FJsonObject>& Json,
        const TCHAR* FieldName,
        FVector& OutVector)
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

    struct FPlacementBox
    {
        FVector Min = FVector::ZeroVector;
        FVector Max = FVector::ZeroVector;
        FVector Center = FVector::ZeroVector;
        FVector Extent = FVector::ZeroVector;
        FVector Pivot = FVector::ZeroVector;
        bool bHasBounds = false;
        bool bHasPivot = false;
    };

    FPlacementBox ReadPlacementBox(const TSharedPtr<FJsonObject>& Data)
    {
        FPlacementBox Box;
        if (!Data.IsValid())
        {
            return Box;
        }

        const TSharedPtr<FJsonObject>* Bounds = nullptr;
        if (Data->TryGetObjectField(TEXT("bounds"), Bounds) && Bounds && Bounds->IsValid())
        {
            const bool bMin = TryReadVectorPlacement(*Bounds, TEXT("min"), Box.Min);
            const bool bMax = TryReadVectorPlacement(*Bounds, TEXT("max"), Box.Max);
            const bool bCenter = TryReadVectorPlacement(*Bounds, TEXT("center"), Box.Center);
            const bool bExtent = TryReadVectorPlacement(*Bounds, TEXT("extent"), Box.Extent);
            Box.bHasBounds = bMin && bMax && bCenter && bExtent;
        }

        Box.bHasPivot = TryReadVectorPlacement(Data, TEXT("pivot"), Box.Pivot);
        return Box;
    }

    AActor* SpawnOffsetBoxFixturePlacement(UWorld* World, const FString& Label, const FVector& Location)
    {
        AActor* Actor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity);
        if (!Actor)
        {
            return nullptr;
        }

        USceneComponent* Root = NewObject<USceneComponent>(Actor, TEXT("PlacementRoot"));
        Actor->SetRootComponent(Root);
        Root->RegisterComponent();
        Actor->SetActorLocation(Location);

        UBoxComponent* Box = NewObject<UBoxComponent>(Actor, TEXT("PlacementBox"));
        Box->SetupAttachment(Root);
        Box->SetBoxExtent(FVector(100.0, 50.0, 25.0));
        Box->SetRelativeLocation(FVector(0.0, 0.0, 25.0));
        Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Box->RegisterComponent();

        Actor->SetActorLabel(Label);
        return Actor;
    }

    TSharedPtr<FJsonObject> MakeSpawnCubePlacement(
        const FString& Label,
        const FVector& Location,
        const FString& Anchor = FString())
    {
        TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetStringField(TEXT("class_name"), TEXT("StaticMeshActor"));
        Params->SetStringField(TEXT("mesh"), TEXT("/Engine/BasicShapes/Cube.Cube"));
        Params->SetStringField(TEXT("label"), Label);
        SetVectorFieldPlacement(Params, TEXT("location"), Location);
        if (!Anchor.IsEmpty())
        {
            Params->SetStringField(TEXT("anchor"), Anchor);
        }
        return Params;
    }

    void DeleteActorPlacement(FCortexCommandRouter& Router, const FString& Name)
    {
        if (Name.IsEmpty())
        {
            return;
        }

        TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetStringField(TEXT("actor"), Name);
        Router.Execute(TEXT("level.delete_actor"), Params);
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelPlacementGetActorBoundsTest,
    "Cortex.Level.Placement.GetActorBounds",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** Issue #360: get_actor reports world bounds and the pivot, so a pivot/center offset is visible. */
bool FCortexLevelPlacementGetActorBoundsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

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

    AActor* Fixture = SpawnOffsetBoxFixturePlacement(
        World, TEXT("Placement360Offset"), FVector(1000.0, 0.0, 0.0));
    if (!TestNotNull(TEXT("offset fixture actor"), Fixture))
    {
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterPlacement();

    TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
    GetParams->SetStringField(TEXT("actor"), Fixture->GetName());
    const FCortexCommandResult Result = Router.Execute(TEXT("level.get_actor"), GetParams);
    TestTrue(TEXT("get_actor should succeed"), Result.bSuccess);

    if (Result.bSuccess && TestTrue(TEXT("get_actor returns data"), Result.Data.IsValid()))
    {
        const FPlacementBox Box = ReadPlacementBox(Result.Data);
        if (TestTrue(TEXT("get_actor carries world bounds"), Box.bHasBounds)
            && TestTrue(TEXT("get_actor carries the pivot"), Box.bHasPivot))
        {
            TestTrue(TEXT("bounds.min is the box lower corner"), Box.Min.Equals(FVector(900.0, -50.0, 0.0), 0.01));
            TestTrue(TEXT("bounds.max is the box upper corner"), Box.Max.Equals(FVector(1100.0, 50.0, 50.0), 0.01));
            TestTrue(TEXT("bounds.center is the geometric center, not the pivot"), Box.Center.Equals(FVector(1000.0, 0.0, 25.0), 0.01));
            TestTrue(TEXT("bounds.extent is the half-size"), Box.Extent.Equals(FVector(100.0, 50.0, 25.0), 0.01));
            TestTrue(TEXT("pivot is the actor transform origin"), Box.Pivot.Equals(FVector(1000.0, 0.0, 0.0), 0.01));

            FVector Location;
            if (TestTrue(TEXT("location is present"), TryReadVectorPlacement(Result.Data, TEXT("location"), Location)))
            {
                TestTrue(TEXT("pivot equals location"), Location.Equals(Box.Pivot, 0.01));
                TestFalse(TEXT("the geometric center differs from the pivot"), Location.Equals(Box.Center, 0.01));
            }
        }
    }

    World->DestroyActor(Fixture);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelPlacementSpawnActorBoundsTest,
    "Cortex.Level.Placement.SpawnActorBounds",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** Issue #360: the spawn reply reports the placed actor's world bounds and pivot. */
bool FCortexLevelPlacementSpawnActorBoundsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterPlacement();
    const FCortexCommandResult Result = Router.Execute(
        TEXT("level.spawn_actor"),
        MakeSpawnCubePlacement(TEXT("Placement360Spawn"), FVector(100.0, 200.0, 300.0)));
    TestTrue(TEXT("spawn_actor should succeed"), Result.bSuccess);

    FString SpawnedName;
    if (Result.bSuccess && TestTrue(TEXT("spawn_actor returns data"), Result.Data.IsValid()))
    {
        SpawnedName = Result.Data->GetStringField(TEXT("name"));
        const FPlacementBox Box = ReadPlacementBox(Result.Data);
        if (TestTrue(TEXT("spawn reply carries world bounds"), Box.bHasBounds)
            && TestTrue(TEXT("spawn reply carries the pivot"), Box.bHasPivot))
        {
            TestTrue(TEXT("bounds.min is the cube lower corner"), Box.Min.Equals(FVector(50.0, 150.0, 250.0), 0.01));
            TestTrue(TEXT("bounds.max is the cube upper corner"), Box.Max.Equals(FVector(150.0, 250.0, 350.0), 0.01));
            TestTrue(TEXT("bounds.center is the requested location"), Box.Center.Equals(FVector(100.0, 200.0, 300.0), 0.01));
            TestTrue(TEXT("bounds.extent is the cube half-size"), Box.Extent.Equals(FVector(50.0, 50.0, 50.0), 0.01));
            TestTrue(TEXT("pivot is the actor transform origin"), Box.Pivot.Equals(FVector(100.0, 200.0, 300.0), 0.01));
        }
    }

    DeleteActorPlacement(Router, SpawnedName);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelPlacementSetTransformBoundsTest,
    "Cortex.Level.Placement.SetTransformBounds",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** Issue #360: set_transform replies carry the updated bounds and pivot. */
bool FCortexLevelPlacementSetTransformBoundsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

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

    AActor* Fixture = SpawnOffsetBoxFixturePlacement(
        World, TEXT("Placement360Move"), FVector(1000.0, 0.0, 0.0));
    if (!TestNotNull(TEXT("offset fixture actor"), Fixture))
    {
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterPlacement();

    TSharedPtr<FJsonObject> MoveParams = MakeShared<FJsonObject>();
    MoveParams->SetStringField(TEXT("actor"), Fixture->GetName());
    SetVectorFieldPlacement(MoveParams, TEXT("location"), FVector(2000.0, 0.0, 0.0));
    const FCortexCommandResult Result = Router.Execute(TEXT("level.set_transform"), MoveParams);
    TestTrue(TEXT("set_transform should succeed"), Result.bSuccess);

    if (Result.bSuccess && TestTrue(TEXT("set_transform returns data"), Result.Data.IsValid()))
    {
        const FPlacementBox Box = ReadPlacementBox(Result.Data);
        if (TestTrue(TEXT("set_transform carries world bounds"), Box.bHasBounds)
            && TestTrue(TEXT("set_transform carries the pivot"), Box.bHasPivot))
        {
            TestTrue(TEXT("bounds follow the moved actor"), Box.Min.Equals(FVector(1900.0, -50.0, 0.0), 0.01));
            TestTrue(TEXT("bounds.max follows the moved actor"), Box.Max.Equals(FVector(2100.0, 50.0, 50.0), 0.01));
            TestTrue(TEXT("bounds.center is the moved geometric center"), Box.Center.Equals(FVector(2000.0, 0.0, 25.0), 0.01));
            TestTrue(TEXT("pivot is the new transform origin"), Box.Pivot.Equals(FVector(2000.0, 0.0, 0.0), 0.01));
        }
    }

    World->DestroyActor(Fixture);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelPlacementSpawnAnchorTest,
    "Cortex.Level.Placement.SpawnAnchor",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** Issue #360: anchor presets place the spawned actor's geometry, not only its pivot. */
bool FCortexLevelPlacementSpawnAnchorTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterPlacement();
    TArray<FString> SpawnedNames;

    struct FAnchorCase
    {
        const TCHAR* Anchor;
        double ExpectedLocationZ;
        bool bCheckMinZ;
        double ExpectedBoundsZ;
    };

    const FAnchorCase Cases[] = {
        { TEXT("pivot"), 0.0, true, -50.0 },
        { TEXT("center"), 0.0, true, -50.0 },
        { TEXT("bottom_center"), 50.0, true, 0.0 },
        { TEXT("top_center"), -50.0, false, 0.0 },
    };

    for (const FAnchorCase& Case : Cases)
    {
        const FString Label = FString::Printf(TEXT("Placement360Anchor_%s"), Case.Anchor);
        const FCortexCommandResult Result = Router.Execute(
            TEXT("level.spawn_actor"),
            MakeSpawnCubePlacement(Label, FVector(0.0, 0.0, 0.0), Case.Anchor));
        if (!TestTrue(FString::Printf(TEXT("spawn with anchor %s succeeds"), Case.Anchor), Result.bSuccess))
        {
            continue;
        }

        if (Result.Data.IsValid())
        {
            SpawnedNames.Add(Result.Data->GetStringField(TEXT("name")));

            const FPlacementBox Box = ReadPlacementBox(Result.Data);
            FVector Location;
            if (TestTrue(FString::Printf(TEXT("anchor %s returns location"), Case.Anchor),
                    TryReadVectorPlacement(Result.Data, TEXT("location"), Location))
                && TestTrue(FString::Printf(TEXT("anchor %s returns bounds"), Case.Anchor), Box.bHasBounds))
            {
                TestTrue(
                    FString::Printf(TEXT("anchor %s moves the actor along Z"), Case.Anchor),
                    FMath::IsNearlyEqual(Location.Z, Case.ExpectedLocationZ, 0.01));
                const double BoundsZ = Case.bCheckMinZ ? Box.Min.Z : Box.Max.Z;
                TestTrue(
                    FString::Printf(TEXT("anchor %s puts the requested face at Z=0"), Case.Anchor),
                    FMath::IsNearlyEqual(BoundsZ, Case.ExpectedBoundsZ, 0.01));
            }
        }
    }

    TSharedPtr<FJsonObject> InvalidParams = MakeSpawnCubePlacement(
        TEXT("Placement360AnchorInvalid"), FVector(0.0, 0.0, 0.0), TEXT("corner"));
    const FCortexCommandResult InvalidResult = Router.Execute(TEXT("level.spawn_actor"), InvalidParams);
    TestFalse(TEXT("an unknown anchor refuses"), InvalidResult.bSuccess);
    TestEqual(TEXT("unknown anchor is INVALID_VALUE"), InvalidResult.ErrorCode, CortexErrorCodes::InvalidValue);
    TestTrue(
        TEXT("the refusal names the accepted anchors"),
        InvalidResult.ErrorMessage.Contains(TEXT("bottom_center"))
            && InvalidResult.ErrorMessage.Contains(TEXT("top_center"))
            && InvalidResult.ErrorMessage.Contains(TEXT("center"))
            && InvalidResult.ErrorMessage.Contains(TEXT("pivot")));

    for (const FString& Name : SpawnedNames)
    {
        DeleteActorPlacement(Router, Name);
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelPlacementSpawnAnchorComponentlessTest,
    "Cortex.Level.Placement.SpawnAnchorComponentless",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** Issue #360: an actor without primitive components anchors at its point (no movement). */
bool FCortexLevelPlacementSpawnAnchorComponentlessTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterPlacement();

    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("class_name"), TEXT("Actor"));
    Params->SetStringField(TEXT("label"), TEXT("Placement360PointAnchor"));
    Params->SetStringField(TEXT("anchor"), TEXT("center"));
    SetVectorFieldPlacement(Params, TEXT("location"), FVector(10.0, 20.0, 30.0));

    const FCortexCommandResult Result = Router.Execute(TEXT("level.spawn_actor"), Params);
    TestTrue(TEXT("component-less spawn with anchor succeeds"), Result.bSuccess);

    FString SpawnedName;
    if (Result.bSuccess && TestTrue(TEXT("spawn returns data"), Result.Data.IsValid()))
    {
        SpawnedName = Result.Data->GetStringField(TEXT("name"));
        const FPlacementBox Box = ReadPlacementBox(Result.Data);
        if (TestTrue(TEXT("point anchor returns bounds"), Box.bHasBounds)
            && TestTrue(TEXT("point anchor returns the pivot"), Box.bHasPivot))
        {
            // A bare AActor has no root component, so GetActorLocation() is the origin and the
            // invalid component box falls back to that point; anchoring must not refuse or move it.
            TestTrue(TEXT("the point box is a point at the origin"), Box.Min.Equals(FVector::ZeroVector, 0.01)
                && Box.Max.Equals(FVector::ZeroVector, 0.01)
                && Box.Center.Equals(FVector::ZeroVector, 0.01)
                && Box.Extent.IsNearlyZero(0.01));
            TestTrue(TEXT("the root-less pivot is the origin"), Box.Pivot.Equals(FVector::ZeroVector, 0.01));
        }
    }

    DeleteActorPlacement(Router, SpawnedName);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelMeshGetMeshInfoTest,
    "Cortex.Level.Mesh.GetMeshInfo",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** Issue #360: a cheap static-mesh read: local bounds relative to the pivot + material slots. */
bool FCortexLevelMeshGetMeshInfoTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    if (!GEditor)
    {
        AddInfo(TEXT("No editor - skipping"));
        return true;
    }

    FCortexCommandRouter Router = CreateLevelRouterPlacement();

    const FString CubePath = TEXT("/Engine/BasicShapes/Cube.Cube");
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("mesh"), CubePath);
    const FCortexCommandResult Result = Router.Execute(TEXT("level.get_mesh_info"), Params);
    TestTrue(TEXT("get_mesh_info should succeed"), Result.bSuccess);

    if (Result.bSuccess && TestTrue(TEXT("get_mesh_info returns data"), Result.Data.IsValid()))
    {
        TestEqual(TEXT("mesh echoes the asset path"), Result.Data->GetStringField(TEXT("mesh")), CubePath);

        const TSharedPtr<FJsonObject>* Bounds = nullptr;
        if (TestTrue(
                TEXT("local_bounds is present"),
                Result.Data->TryGetObjectField(TEXT("local_bounds"), Bounds) && Bounds && Bounds->IsValid()))
        {
            FVector Min;
            FVector Max;
            FVector Center;
            FVector Extent;
            if (TestTrue(TEXT("local min"), TryReadVectorPlacement(*Bounds, TEXT("min"), Min))
                && TestTrue(TEXT("local max"), TryReadVectorPlacement(*Bounds, TEXT("max"), Max))
                && TestTrue(TEXT("local center"), TryReadVectorPlacement(*Bounds, TEXT("center"), Center))
                && TestTrue(TEXT("local extent"), TryReadVectorPlacement(*Bounds, TEXT("extent"), Extent)))
            {
                TestTrue(TEXT("local bounds are relative to the mesh pivot"), Min.Equals(FVector(-50.0, -50.0, -50.0), 0.01));
                TestTrue(TEXT("local max is the far corner"), Max.Equals(FVector(50.0, 50.0, 50.0), 0.01));
                TestTrue(TEXT("local center is the pivot offset"), Center.IsNearlyZero(0.01));
                TestTrue(TEXT("local extent is the half-size"), Extent.Equals(FVector(50.0, 50.0, 50.0), 0.01));
            }
        }

        const TArray<TSharedPtr<FJsonValue>>* Slots = nullptr;
        if (TestTrue(
                TEXT("material_slots is present"),
                Result.Data->TryGetArrayField(TEXT("material_slots"), Slots) && Slots != nullptr))
        {
            TestTrue(TEXT("the cube has at least one material slot"), Slots->Num() >= 1);
            if (Slots->Num() > 0)
            {
                const TSharedPtr<FJsonObject> Slot = (*Slots)[0]->AsObject();
                if (TestTrue(TEXT("slot entry is an object"), Slot.IsValid()))
                {
                    int32 Index = -1;
                    TestTrue(TEXT("slot reports its index"), Slot->TryGetNumberField(TEXT("index"), Index));
                    TestEqual(TEXT("first slot index is 0"), Index, 0);
                    TestTrue(TEXT("slot reports a slot name"), Slot->HasField(TEXT("slot_name")));
                    TestTrue(TEXT("slot reports a material"), Slot->HasField(TEXT("material")));
                    const FString MaterialPath = Slot->GetStringField(TEXT("material"));
                    TestTrue(
                        FString::Printf(TEXT("the default material slot is populated (actual '%s')"), *MaterialPath),
                        !MaterialPath.IsEmpty() && MaterialPath.StartsWith(TEXT("/")));
                }
            }
        }
    }

    TSharedPtr<FJsonObject> MissingParams = MakeShared<FJsonObject>();
    MissingParams->SetStringField(TEXT("mesh"), TEXT("/Game/NoSuchMesh360.NoSuchMesh360"));
    const FCortexCommandResult MissingResult = Router.Execute(TEXT("level.get_mesh_info"), MissingParams);
    TestFalse(TEXT("a missing mesh asset refuses"), MissingResult.bSuccess);
    TestEqual(TEXT("missing mesh is ASSET_NOT_FOUND"), MissingResult.ErrorCode, CortexErrorCodes::AssetNotFound);

    TSharedPtr<FJsonObject> WrongTypeParams = MakeShared<FJsonObject>();
    WrongTypeParams->SetStringField(TEXT("mesh"), TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
    const FCortexCommandResult WrongTypeResult = Router.Execute(TEXT("level.get_mesh_info"), WrongTypeParams);
    TestFalse(TEXT("a non-mesh asset refuses"), WrongTypeResult.bSuccess);
    TestEqual(TEXT("non-mesh asset is INVALID_VALUE"), WrongTypeResult.ErrorCode, CortexErrorCodes::InvalidValue);

    TSharedPtr<FJsonObject> EmptyParams = MakeShared<FJsonObject>();
    const FCortexCommandResult EmptyResult = Router.Execute(TEXT("level.get_mesh_info"), EmptyParams);
    TestFalse(TEXT("missing mesh parameter refuses"), EmptyResult.bSuccess);
    TestEqual(TEXT("missing mesh parameter is INVALID_FIELD"), EmptyResult.ErrorCode, CortexErrorCodes::InvalidField);

    return true;
}
