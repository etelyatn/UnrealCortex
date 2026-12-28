#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexUMGCommandHandler.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/UserWidget.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Animation/WidgetAnimation.h"
#include "Components/CanvasPanel.h"
#include "Editor.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "KismetCompiler.h"
#include "Misc/ScopeExit.h"
#include "EdGraph/EdGraph.h"
#include "CortexUMGTestRetire.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexUMGCreateAnimationTest,
    "Cortex.UMG.CreateAnimation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexUMGCreateAnimationTest::RunTest(const FString& Parameters)
{
    UPackage* TestPackage = CreatePackage(TEXT("/Temp/CortexUMGCreateAnimationTest"));
    UWidgetBlueprint* WBP = NewObject<UWidgetBlueprint>(
        TestPackage, TEXT("WBP_AnimTest"), RF_Public | RF_Standalone | RF_Transactional);
    WBP->ParentClass = UUserWidget::StaticClass();
    WBP->WidgetTree = NewObject<UWidgetTree>(WBP, TEXT("WidgetTree"));
    ON_SCOPE_EXIT
    {
        CortexUMGTest::Retire(WBP);
        CortexUMGTest::Retire(TestPackage);
    };

    const FString AssetPath = WBP->GetPathName();

    FCortexCommandRouter Router;
    Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"),
        MakeShared<FCortexUMGCommandHandler>());

    TSharedPtr<FJsonObject> P1 = MakeShared<FJsonObject>();
    P1->SetStringField(TEXT("asset_path"), AssetPath);
    P1->SetStringField(TEXT("widget_class"), TEXT("CanvasPanel"));
    P1->SetStringField(TEXT("name"), TEXT("Root"));
    Router.Execute(TEXT("umg.add_widget"), P1);

    FCompilerResultsLog InitialCompile;
    FKismetEditorUtilities::CompileBlueprint(WBP, EBlueprintCompileOptions::None, &InitialCompile);
    if (!TestEqual(TEXT("Existing Designer compiles before animation authoring"), InitialCompile.NumErrors, 0))
    {
        return false;
    }
    const FGuid RootGuid = WBP->WidgetVariableNameToGuidMap.FindRef(TEXT("Root"));

    TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
    CreateParams->SetStringField(TEXT("asset_path"), AssetPath);
    CreateParams->SetStringField(TEXT("animation_name"), TEXT("FadeIn"));
    CreateParams->SetNumberField(TEXT("length"), 1.0);

    FCortexCommandResult CreateResult = Router.Execute(TEXT("umg.create_animation"), CreateParams);
    TestTrue(TEXT("create_animation should succeed"), CreateResult.bSuccess);

    const FGuid AnimationGuid = WBP->WidgetVariableNameToGuidMap.FindRef(TEXT("FadeIn"));
    if (!TestTrue(TEXT("New animation identity exists before compilation"), AnimationGuid.IsValid()))
    {
        return false;
    }
    TestEqual(TEXT("Animation creation preserves existing widget identity"),
        WBP->WidgetVariableNameToGuidMap.FindRef(TEXT("Root")), RootGuid);
    UWidgetAnimation* const AuthoredAnimation = WBP->Animations[0];
    CreateParams->SetStringField(TEXT("animation_name"), TEXT("Root"));
    TestFalse(TEXT("Animation cannot overwrite an existing Designer widget identity"),
        Router.Execute(TEXT("umg.create_animation"), CreateParams).bSuccess);
    TestEqual(TEXT("Name refusal preserves widget identity"),
        WBP->WidgetVariableNameToGuidMap.FindRef(TEXT("Root")), RootGuid);
    TestTrue(TEXT("Name refusal preserves authored animation"), WBP->Animations.Contains(AuthoredAnimation));

    FCompilerResultsLog FinalCompile;
    FKismetEditorUtilities::CompileBlueprint(WBP, EBlueprintCompileOptions::None, &FinalCompile);
    TestEqual(TEXT("Animation-bearing Blueprint compiles"), FinalCompile.NumErrors, 0);
    TestEqual(TEXT("Animation-bearing Blueprint has no compiler warnings"), FinalCompile.NumWarnings, 0);
    TestEqual(TEXT("Compile preserves the authored animation identity"),
        WBP->WidgetVariableNameToGuidMap.FindRef(TEXT("FadeIn")), AnimationGuid);
    TestEqual(TEXT("Compile preserves existing widget identity"),
        WBP->WidgetVariableNameToGuidMap.FindRef(TEXT("Root")), RootGuid);

    UWidgetBlueprint* Legacy = NewObject<UWidgetBlueprint>(
        TestPackage, TEXT("WBP_LegacyIdentity"), RF_Public | RF_Standalone | RF_Transactional);
    ON_SCOPE_EXIT { CortexUMGTest::Retire(Legacy); };
    Legacy->ParentClass = UUserWidget::StaticClass();
    Legacy->WidgetTree = NewObject<UWidgetTree>(Legacy, TEXT("WidgetTree"));
    UCanvasPanel* LegacyRoot = Legacy->WidgetTree->ConstructWidget<UCanvasPanel>(
        UCanvasPanel::StaticClass(), TEXT("Root"));
    Legacy->WidgetTree->RootWidget = LegacyRoot;
    UCanvasPanel* Detached = Legacy->WidgetTree->ConstructWidget<UCanvasPanel>(
        UCanvasPanel::StaticClass(), TEXT("Detached"));
    CreateParams->SetStringField(TEXT("asset_path"), Legacy->GetPathName());
    CreateParams->SetStringField(TEXT("animation_name"), TEXT("detached"));
    if (!TestFalse(TEXT("Detached source widget name collision refuses before initialization"),
        Router.Execute(TEXT("umg.create_animation"), CreateParams).bSuccess))
    {
        return false;
    }
    TestTrue(TEXT("Collision preserves the empty legacy identity map"),
        Legacy->WidgetVariableNameToGuidMap.IsEmpty());
    TestEqual(TEXT("Collision creates no animation"), Legacy->Animations.Num(), 0);
    LegacyRoot->AddChild(Detached);
    CreateParams->SetStringField(TEXT("animation_name"), TEXT("LegacyFade"));
    if (!TestTrue(TEXT("Animation can initialize an uncompiled legacy Designer"),
        Router.Execute(TEXT("umg.create_animation"), CreateParams).bSuccess))
    {
        return false;
    }
    TestEqual(TEXT("Legacy root retains the engine's deterministic identity"),
        Legacy->WidgetVariableNameToGuidMap.FindRef(TEXT("Root")),
        FGuid::NewDeterministicGuid(LegacyRoot->GetPathName()));
    TestEqual(TEXT("Legacy child retains the engine's deterministic identity"),
        Legacy->WidgetVariableNameToGuidMap.FindRef(TEXT("Detached")),
        FGuid::NewDeterministicGuid(Detached->GetPathName()));
    FCompilerResultsLog LegacyCompile;
    FKismetEditorUtilities::CompileBlueprint(Legacy, EBlueprintCompileOptions::None, &LegacyCompile);
    TestEqual(TEXT("Legacy Designer with authored animation compiles"), LegacyCompile.NumErrors, 0);
    TestEqual(TEXT("Legacy Designer compiles without warnings"), LegacyCompile.NumWarnings, 0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexUMGCreateAnimationObjectNameCollisionTest,
    "Cortex.UMG.CreateAnimationObjectNameCollision",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexUMGCreateAnimationObjectNameCollisionTest::RunTest(const FString& Parameters)
{
    UPackage* TestPackage = CreatePackage(
        *(TEXT("/Temp/CortexUMGAnimationNameCollision_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UWidgetBlueprint* WBP = NewObject<UWidgetBlueprint>(
        TestPackage, TEXT("WBP_AnimationNameCollision"), RF_Public | RF_Standalone | RF_Transactional);
    ON_SCOPE_EXIT
    {
        CortexUMGTest::Retire(WBP);
        CortexUMGTest::Retire(TestPackage);
    };
    WBP->ParentClass = UUserWidget::StaticClass();
    WBP->WidgetTree = NewObject<UWidgetTree>(WBP, TEXT("WidgetTree"));
    UEdGraph* Graph = NewObject<UEdGraph>(WBP, TEXT("EventGraph"));

    FCortexCommandRouter Router;
    Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"),
        MakeShared<FCortexUMGCommandHandler>());
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("asset_path"), WBP->GetPathName());

    // A name held by another object outered to the Widget Blueprint (here its graph) is refused.
    Params->SetStringField(TEXT("animation_name"), TEXT("EventGraph"));
    const FCortexCommandResult Collision = Router.Execute(TEXT("umg.create_animation"), Params);
    TestFalse(TEXT("create_animation refuses a name held by the graph"), Collision.bSuccess);
    TestEqual(TEXT("Graph collision is NAME_COLLISION"), Collision.ErrorCode, CortexErrorCodes::NameCollision);
    TestEqual(TEXT("Refusal creates no animation"), WBP->Animations.Num(), 0);
    TestFalse(TEXT("Refusal registers no identity"), WBP->WidgetVariableNameToGuidMap.Contains(TEXT("EventGraph")));
    TestTrue(TEXT("The graph is untouched"),
        FindObject<UEdGraph>(WBP, TEXT("EventGraph")) == Graph && IsValid(Graph));

    // A removed animation keeps its object for undo; the same name stays reusable.
    Params->SetStringField(TEXT("animation_name"), TEXT("Fade"));
    TestTrue(TEXT("create_animation succeeds"), Router.Execute(TEXT("umg.create_animation"), Params).bSuccess);
    TestTrue(TEXT("remove_animation succeeds"), Router.Execute(TEXT("umg.remove_animation"), Params).bSuccess);
    TestTrue(TEXT("A removed animation name can be created again"),
        Router.Execute(TEXT("umg.create_animation"), Params).bSuccess);
    TestEqual(TEXT("Exactly one animation exists"), WBP->Animations.Num(), 1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexUMGRemoveAnimationVariableIdentityTest,
    "Cortex.UMG.RemoveAnimation.VariableIdentity",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexUMGRemoveAnimationVariableIdentityTest::RunTest(const FString& Parameters)
{
    UPackage* TestPackage = CreatePackage(
        *(TEXT("/Temp/CortexUMGRemoveAnimation_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UWidgetBlueprint* WBP = NewObject<UWidgetBlueprint>(
        TestPackage, TEXT("WBP_AnimationRemoval"), RF_Public | RF_Standalone | RF_Transactional);
    ON_SCOPE_EXIT
    {
        CortexUMGTest::Retire(WBP);
        CortexUMGTest::Retire(TestPackage);
    };
    WBP->ParentClass = UUserWidget::StaticClass();
    WBP->WidgetTree = NewObject<UWidgetTree>(WBP, TEXT("WidgetTree"));

    FCortexCommandRouter Router;
    Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"),
        MakeShared<FCortexUMGCommandHandler>());
    TSharedPtr<FJsonObject> RootParams = MakeShared<FJsonObject>();
    RootParams->SetStringField(TEXT("asset_path"), WBP->GetPathName());
    RootParams->SetStringField(TEXT("widget_class"), TEXT("CanvasPanel"));
    RootParams->SetStringField(TEXT("name"), TEXT("Root"));
    if (!TestTrue(TEXT("Designer root is authored with its variable identity"),
        Router.Execute(TEXT("umg.add_widget"), RootParams).bSuccess))
    {
        return false;
    }
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("asset_path"), WBP->GetPathName());
    Params->SetStringField(TEXT("animation_name"), TEXT("Removed"));
    const FCortexCommandResult CreatedRemoved = Router.Execute(TEXT("umg.create_animation"), Params);
    Params->SetStringField(TEXT("animation_name"), TEXT("Retained"));
    const FCortexCommandResult CreatedRetained = Router.Execute(TEXT("umg.create_animation"), Params);
    if (!TestTrue(TEXT("Both animations are created"), CreatedRemoved.bSuccess && CreatedRetained.bSuccess))
    {
        return false;
    }

    FCompilerResultsLog InitialCompile;
    FKismetEditorUtilities::CompileBlueprint(WBP, EBlueprintCompileOptions::None, &InitialCompile);
    if (!TestEqual(TEXT("Initial animation Blueprint compiles"), InitialCompile.NumErrors, 0))
    {
        return false;
    }
    const FGuid* RemovedGuidPtr = WBP->WidgetVariableNameToGuidMap.Find(TEXT("Removed"));
    const FGuid* RetainedGuidPtr = WBP->WidgetVariableNameToGuidMap.Find(TEXT("Retained"));
    if (!TestNotNull(TEXT("Compiled deleted animation has an identity"), RemovedGuidPtr)
        || !TestNotNull(TEXT("Compiled retained animation has an identity"), RetainedGuidPtr))
    {
        return false;
    }
    const FGuid RemovedGuid = *RemovedGuidPtr;
    const FGuid RetainedGuid = *RetainedGuidPtr;
    UWidgetAnimation* const RetainedAnimation = WBP->Animations[1];

    Params->SetStringField(TEXT("animation_name"), TEXT("Removed"));
    const FCortexCommandResult Removed = Router.Execute(TEXT("umg.remove_animation"), Params);
    if (!TestTrue(TEXT("Animation removal succeeds"), Removed.bSuccess))
    {
        return false;
    }
    TestFalse(TEXT("Deleted animation identity is removed before compile"),
        WBP->WidgetVariableNameToGuidMap.Contains(TEXT("Removed")));
    TestEqual(TEXT("Retained animation identity is unchanged"),
        WBP->WidgetVariableNameToGuidMap.FindRef(TEXT("Retained")), RetainedGuid);
    TestEqual(TEXT("Only retained animation remains"), WBP->Animations.Num(), 1);
    TestTrue(TEXT("Retained animation object is unchanged"), WBP->Animations.Contains(RetainedAnimation));

    GEditor->UndoTransaction();
    TestEqual(TEXT("Undo restores both animations"), WBP->Animations.Num(), 2);
    TestEqual(TEXT("Undo restores deleted animation identity"),
        WBP->WidgetVariableNameToGuidMap.FindRef(TEXT("Removed")), RemovedGuid);
    GEditor->RedoTransaction();
    TestEqual(TEXT("Redo removes the animation again"), WBP->Animations.Num(), 1);
    TestFalse(TEXT("Redo removes deleted animation identity again"),
        WBP->WidgetVariableNameToGuidMap.Contains(TEXT("Removed")));
    TestEqual(TEXT("Redo preserves retained identity"),
        WBP->WidgetVariableNameToGuidMap.FindRef(TEXT("Retained")), RetainedGuid);
    if (WBP->WidgetVariableNameToGuidMap.Contains(TEXT("Removed")))
    {
        return false;
    }

    FCompilerResultsLog FinalCompile;
    FKismetEditorUtilities::CompileBlueprint(WBP, EBlueprintCompileOptions::None, &FinalCompile);
    TestEqual(TEXT("Blueprint compiles after animation deletion"), FinalCompile.NumErrors, 0);
    TestEqual(TEXT("Animation deletion introduces no compiler warnings"), FinalCompile.NumWarnings, 0);
    TestEqual(TEXT("Compile preserves retained animation identity"),
        WBP->WidgetVariableNameToGuidMap.FindRef(TEXT("Retained")), RetainedGuid);
    return true;
}
