#include "Operations/CortexUMGLiveWidgetOps.h"
#include "CortexEditorUtils.h"
#include "CortexEngineCompat.h"
#include "CortexPIEUtils.h"
#include "CortexSafeFileContract.h"
#include "CortexSerializer.h"
#include "CortexTypes.h"
#include "Blueprint/GameViewportSubsystem.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CheckBox.h"
#include "Components/ComboBox.h"
#include "Components/ComboBoxKey.h"
#include "Components/ComboBoxString.h"
#include "Components/DynamicEntryBoxBase.h"
#include "Components/EditableText.h"
#include "Components/EditableTextBox.h"
#include "Components/Image.h"
#include "Components/ListViewBase.h"
#include "Components/MultiLineEditableText.h"
#include "Components/MultiLineEditableTextBox.h"
#include "Components/PanelWidget.h"
#include "Components/RichTextBlock.h"
#include "Components/Slider.h"
#include "Components/SpinBox.h"
#include "Components/TextBlock.h"
#include "Components/Widget.h"
#include "Components/WidgetComponent.h"
#include "Components/WidgetSwitcher.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "Input/Events.h"
#include "InputCoreTypes.h"
#include "Layout/WidgetPath.h"
#include "Layout/Children.h"
#include "Materials/MaterialInstance.h"
#include "Misc/DateTime.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Slate/SceneViewport.h"
#include "Styling/SlateBrush.h"
#include "Styling/SlateTypes.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectThreadContext.h"
#include "WidgetBlueprint.h"
#include "Widgets/SWidget.h"
#include "Widgets/SWindow.h"
#include "Slate/SObjectWidget.h"

namespace
{
constexpr int32 DefaultMaxInstances = 10;
constexpr int32 MaximumMaxInstances = 100;
constexpr int32 MaxReportedDifferences = 200;
constexpr int32 MaxLabelLength = 64;
constexpr int32 SnapshotFormatVersion = 2;
constexpr double DefaultTransitionTimeoutSeconds = 5.0;
constexpr double MaximumTransitionTimeoutSeconds = 30.0;

/** Defined with the live tree/act section below; also cleans the live ref/input statics. */
void LiveShutdown();

/** The capture selectors shared by get, snapshot and (read back from the snapshot file) diff. */
struct FLiveWidgetRequest
{
    FString WidgetClassPath;
    TWeakObjectPtr<UClass> WidgetClass;
    TArray<FString> Widgets;
    bool bHasWidgets = false;
    bool bIncludeProperties = true;
    int32 MaxInstances = DefaultMaxInstances;
};

struct FLiveReadback
{
    TArray<TSharedPtr<FJsonValue>> Instances;
    bool bTruncated = false;
    bool bTransitionActive = false;
};

struct FActiveTransitionEntry
{
    FString WidgetName;
    FString ClassName;
};

struct FCommonUITransitionReflection
{
    UClass* AnimatedSwitcherClass = nullptr;
    UClass* ContainerBaseClass = nullptr;
    UFunction* IsTransitionPlayingFunc = nullptr;
    FBoolProperty* IsTransitionPlayingReturnProp = nullptr;
    UFunction* GetActiveWidgetFunc = nullptr;
    FObjectPropertyBase* GetActiveWidgetReturnProp = nullptr;

    static FCommonUITransitionReflection Resolve()
    {
        FCommonUITransitionReflection Out;
        Out.AnimatedSwitcherClass = FindObject<UClass>(nullptr, TEXT("/Script/CommonUI.CommonAnimatedSwitcher"));
        Out.ContainerBaseClass = FindObject<UClass>(nullptr, TEXT("/Script/CommonUI.CommonActivatableWidgetContainerBase"));

        if (Out.AnimatedSwitcherClass)
        {
            UFunction* Func = Out.AnimatedSwitcherClass->FindFunctionByName(TEXT("IsTransitionPlaying"));
            FBoolProperty* RetProp = Func ? CastField<FBoolProperty>(Func->GetReturnProperty()) : nullptr;
            if (Func && RetProp && Func->NumParms == 1 && Func->ParmsSize >= sizeof(bool))
            {
                Out.IsTransitionPlayingFunc = Func;
                Out.IsTransitionPlayingReturnProp = RetProp;
            }
        }

        if (Out.ContainerBaseClass)
        {
            UFunction* Func = Out.ContainerBaseClass->FindFunctionByName(TEXT("GetActiveWidget"));
            FObjectPropertyBase* RetProp = Func ? CastField<FObjectPropertyBase>(Func->GetReturnProperty()) : nullptr;
            if (Func && RetProp && Func->NumParms == 1)
            {
                Out.GetActiveWidgetFunc = Func;
                Out.GetActiveWidgetReturnProp = RetProp;
            }
        }
        return Out;
    }

    bool IsAvailable() const
    {
        return AnimatedSwitcherClass != nullptr || ContainerBaseClass != nullptr;
    }
};

bool IsAnimatedSwitcherTransitioning(UWidget* Widget, const FCommonUITransitionReflection& CommonUI)
{
    if (!Widget || !CommonUI.IsTransitionPlayingFunc || !CommonUI.IsTransitionPlayingReturnProp)
    {
        return false;
    }
    TArray<uint8> Parms;
    Parms.SetNumZeroed(CommonUI.IsTransitionPlayingFunc->ParmsSize);
    CommonUI.IsTransitionPlayingFunc->InitializeStruct(Parms.GetData());
    Widget->ProcessEvent(CommonUI.IsTransitionPlayingFunc, Parms.GetData());
    const bool bPlaying = CommonUI.IsTransitionPlayingReturnProp->GetPropertyValue_InContainer(Parms.GetData());
    CommonUI.IsTransitionPlayingFunc->DestroyStruct(Parms.GetData());
    return bPlaying;
}

/**
 * UCommonActivatableWidgetContainerBase exposes no IsTransitionPlaying UFUNCTION, so its transition is read from
 * the SOverlay input guard it wraps around SCommonAnimatedSwitcher (SSpacer at slot 1, Visible while transitioning).
 * Only the container uses it: a bare UCommonAnimatedSwitcher reports through IsTransitionPlaying, whose lingering
 * guard is not a valid idle signal (Slate never ticks the active timer that would collapse it while unpainted).
 */
bool IsOverlayInputGuardVisible(const UWidget* Widget)
{
    const TSharedPtr<SWidget> Cached = Widget ? Widget->GetCachedWidget() : nullptr;
    if (!Cached.IsValid() || Cached->GetType() != FName(TEXT("SOverlay")))
    {
        return false;
    }
    const FChildren* Children = Cached->GetChildren();
    if (!Children || Children->Num() < 2)
    {
        return false;
    }
    const TSharedRef<const SWidget> Child0 = Children->GetChildAt(0);
    const TSharedRef<const SWidget> Child1 = Children->GetChildAt(1);
    return Child0->GetType() == FName(TEXT("SCommonAnimatedSwitcher"))
        && Child1->GetType() == FName(TEXT("SSpacer"))
        && Child1->GetVisibility() == EVisibility::Visible;
}

UUserWidget* GetContainerActiveUserWidget(UWidget* Container, const FCommonUITransitionReflection& CommonUI)
{
    if (!Container || !CommonUI.GetActiveWidgetFunc || !CommonUI.GetActiveWidgetReturnProp)
    {
        return nullptr;
    }
    TArray<uint8> Parms;
    Parms.SetNumZeroed(CommonUI.GetActiveWidgetFunc->ParmsSize);
    CommonUI.GetActiveWidgetFunc->InitializeStruct(Parms.GetData());
    Container->ProcessEvent(CommonUI.GetActiveWidgetFunc, Parms.GetData());
    UObject* Obj = CommonUI.GetActiveWidgetReturnProp->GetObjectPropertyValue_InContainer(Parms.GetData());
    CommonUI.GetActiveWidgetFunc->DestroyStruct(Parms.GetData());
    return Cast<UUserWidget>(Obj);
}

void CollectActiveTransitionsInWidgetTree(
    const UUserWidget* RootUserWidget,
    const FCommonUITransitionReflection& CommonUI,
    TSet<const UUserWidget*>& VisitedUserWidgets,
    TArray<FActiveTransitionEntry>& OutEntries)
{
    if (!RootUserWidget || !CommonUI.IsAvailable() || VisitedUserWidgets.Contains(RootUserWidget))
    {
        return;
    }
    VisitedUserWidgets.Add(RootUserWidget);

    if (!RootUserWidget->WidgetTree)
    {
        return;
    }

    RootUserWidget->WidgetTree->ForEachWidget([&](UWidget* Widget)
    {
        if (!Widget)
        {
            return;
        }
        if (CommonUI.AnimatedSwitcherClass && Widget->IsA(CommonUI.AnimatedSwitcherClass))
        {
            // IsTransitionPlaying is the switcher's own curve clock. Its overlay input guard is not a
            // reliable second signal: Slate ticks the switcher's active timer only while its window is
            // painted, so the guard can stay Visible long after the curve has expired.
            if (IsAnimatedSwitcherTransitioning(Widget, CommonUI))
            {
                OutEntries.Add({ Widget->GetName(), Widget->GetClass()->GetName() });
            }
        }
        else if (CommonUI.ContainerBaseClass && Widget->IsA(CommonUI.ContainerBaseClass))
        {
            if (IsOverlayInputGuardVisible(Widget))
            {
                OutEntries.Add({ Widget->GetName(), Widget->GetClass()->GetName() });
            }
            if (UUserWidget* ActiveChild = GetContainerActiveUserWidget(Widget, CommonUI))
            {
                CollectActiveTransitionsInWidgetTree(ActiveChild, CommonUI, VisitedUserWidgets, OutEntries);
            }
        }

        if (const UUserWidget* NestedUserWidget = Cast<UUserWidget>(Widget))
        {
            CollectActiveTransitionsInWidgetTree(NestedUserWidget, CommonUI, VisitedUserWidgets, OutEntries);
        }
    });
}

TArray<FActiveTransitionEntry> CollectActiveTransitions(const UUserWidget* Instance)
{
    TArray<FActiveTransitionEntry> Entries;
    const FCommonUITransitionReflection CommonUI = FCommonUITransitionReflection::Resolve();
    if (!CommonUI.IsAvailable())
    {
        return Entries;
    }
    TSet<const UUserWidget*> Visited;
    CollectActiveTransitionsInWidgetTree(Instance, CommonUI, Visited, Entries);
    Entries.Sort([](const FActiveTransitionEntry& A, const FActiveTransitionEntry& B)
    {
        return A.WidgetName.Compare(B.WidgetName, ESearchCase::CaseSensitive) < 0;
    });
    return Entries;
}

TArray<TSharedPtr<FJsonValue>> TransitionsToJsonArray(const TArray<FActiveTransitionEntry>& Entries)
{
    TArray<TSharedPtr<FJsonValue>> Arr;
    Arr.Reserve(Entries.Num());
    for (const FActiveTransitionEntry& Entry : Entries)
    {
        TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
        Obj->SetStringField(TEXT("widget_name"), Entry.WidgetName);
        Obj->SetStringField(TEXT("class"), Entry.ClassName);
        Arr.Add(MakeShared<FJsonValueObject>(Obj));
    }
    return Arr;
}

/** PIE scene-viewport geometry, used to express a widget's screen position in viewport pixels. */
struct FLiveWidgetGeometryContext
{
    bool bHasViewport = false;
    FGeometry ViewportGeometry;
    FIntPoint ViewportSize = FIntPoint::ZeroValue;
};

using FFlatEntries = FCortexLiveWidgetPathMap;

FCortexCommandResult InvalidField(const FString& Message)
{
    return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
}

/** A present, non-null field; JSON null reads as absent so clients may pass explicit nulls. */
TSharedPtr<FJsonValue> GetPresentField(const TSharedPtr<FJsonObject>& Source, const TCHAR* Name)
{
    const TSharedPtr<FJsonValue> Value = Source->TryGetField(Name);
    return (Value.IsValid() && !Value->IsNull()) ? Value : nullptr;
}

/**
 * Widget Blueprint asset path, generated class path or native class name. Package loads are guarded by
 * DoesPackageExist so a missing path never produces a SkipPackage warning.
 */
UClass* ResolveWidgetClass(const FString& Input)
{
    UClass* Resolved = nullptr;
    if (!Input.Contains(TEXT("/")))
    {
        Resolved = FindFirstObjectSafe<UClass>(*Input, EFindFirstObjectOptions::NativeFirst);
        if (!Resolved && Input.Len() > 1 && Input[0] == TEXT('U'))
        {
            Resolved = FindFirstObjectSafe<UClass>(*Input.Mid(1), EFindFirstObjectOptions::NativeFirst);
        }
        return Resolved;
    }

    FString ObjectPath = Input;
    if (!ObjectPath.Contains(TEXT(".")))
    {
        ObjectPath = ObjectPath + TEXT(".") + FPackageName::GetShortName(ObjectPath);
    }

    if (UClass* LoadedClass = FindObject<UClass>(nullptr, *ObjectPath))
    {
        return LoadedClass;
    }
    if (const UBlueprint* LoadedBlueprint = FindObject<UBlueprint>(nullptr, *ObjectPath))
    {
        return LoadedBlueprint->GeneratedClass;
    }

    const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
    if (PackageName.StartsWith(TEXT("/Script/")))
    {
        return nullptr;
    }
    if (!FindPackage(nullptr, *PackageName) && !FPackageName::DoesPackageExist(PackageName))
    {
        return nullptr;
    }

    UObject* Loaded = LoadObject<UObject>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
    if (UClass* LoadedClass = Cast<UClass>(Loaded))
    {
        return LoadedClass;
    }
    if (const UBlueprint* LoadedBlueprint = Cast<UBlueprint>(Loaded))
    {
        return LoadedBlueprint->GeneratedClass;
    }
    return nullptr;
}

/** Parses the capture selectors from command params or from a snapshot file's selector block. */
bool ParseRequest(const TSharedPtr<FJsonObject>& Source, FLiveWidgetRequest& OutRequest, FCortexCommandResult& OutError)
{
    if (!Source.IsValid())
    {
        OutError = InvalidField(TEXT("Missing params"));
        return false;
    }

    const TSharedPtr<FJsonValue> ClassValue = GetPresentField(Source, TEXT("widget_class"));
    FString WidgetClassPath;
    if (!ClassValue.IsValid() || !ClassValue->TryGetString(WidgetClassPath) || WidgetClassPath.IsEmpty())
    {
        OutError = InvalidField(TEXT("widget_class is required: a Widget Blueprint asset path, a generated class path or a native class name"));
        return false;
    }
    OutRequest.WidgetClassPath = WidgetClassPath;
    UClass* ResolvedClass = ResolveWidgetClass(WidgetClassPath);
    if (!ResolvedClass)
    {
        OutError = InvalidField(FString::Printf(
            TEXT("widget_class not found: %s (accepted: Widget Blueprint asset path, generated class path, native class name)"),
            *WidgetClassPath));
        return false;
    }
    if (!ResolvedClass->IsChildOf(UUserWidget::StaticClass()))
    {
        OutError = InvalidField(FString::Printf(
            TEXT("widget_class must resolve to a UserWidget subclass: %s"), *ResolvedClass->GetPathName()));
        return false;
    }
    OutRequest.WidgetClass = ResolvedClass;

    if (const TSharedPtr<FJsonValue> WidgetsValue = GetPresentField(Source, TEXT("widgets")))
    {
        const TArray<TSharedPtr<FJsonValue>>* WidgetArray = nullptr;
        if (!WidgetsValue->TryGetArray(WidgetArray) || WidgetArray == nullptr || WidgetArray->Num() == 0)
        {
            OutError = InvalidField(TEXT("widgets must be a non-empty array of child widget names"));
            return false;
        }
        for (const TSharedPtr<FJsonValue>& Entry : *WidgetArray)
        {
            FString Name;
            if (!Entry.IsValid() || !Entry->TryGetString(Name) || Name.IsEmpty())
            {
                OutError = InvalidField(TEXT("widgets must contain only non-empty widget name strings"));
                return false;
            }
            OutRequest.Widgets.AddUnique(Name);
        }
        OutRequest.bHasWidgets = true;
    }

    if (const TSharedPtr<FJsonValue> IncludeValue = GetPresentField(Source, TEXT("include_properties")))
    {
        if (!IncludeValue->TryGetBool(OutRequest.bIncludeProperties))
        {
            OutError = InvalidField(TEXT("include_properties must be a boolean"));
            return false;
        }
    }

    if (const TSharedPtr<FJsonValue> MaxValue = GetPresentField(Source, TEXT("max_instances")))
    {
        double MaxInstances = 0.0;
        if (!MaxValue->TryGetNumber(MaxInstances) || FMath::FloorToDouble(MaxInstances) != MaxInstances
            || MaxInstances < 1.0 || MaxInstances > static_cast<double>(MaximumMaxInstances))
        {
            OutError = InvalidField(FString::Printf(TEXT("max_instances must be an integer from 1 to %d"), MaximumMaxInstances));
            return false;
        }
        OutRequest.MaxInstances = static_cast<int32>(MaxInstances);
    }
    return true;
}

bool IsValidLabel(const FString& Label)
{
    if (Label.IsEmpty() || Label.Len() > MaxLabelLength || Label == TEXT(".") || Label == TEXT(".."))
    {
        return false;
    }
    for (int32 Index = 0; Index < Label.Len(); ++Index)
    {
        const TCHAR Character = Label[Index];
        const bool bAllowed = (Character >= TEXT('A') && Character <= TEXT('Z'))
            || (Character >= TEXT('a') && Character <= TEXT('z'))
            || (Character >= TEXT('0') && Character <= TEXT('9'))
            || Character == TEXT('_') || Character == TEXT('.') || Character == TEXT('-');
        if (!bAllowed)
        {
            return false;
        }
    }
    return true;
}

bool ParseLabel(const TSharedPtr<FJsonObject>& Params, FString& OutLabel, FCortexCommandResult& OutError)
{
    const TSharedPtr<FJsonValue> LabelValue = Params.IsValid() ? GetPresentField(Params, TEXT("label")) : nullptr;
    if (!LabelValue.IsValid() || !LabelValue->TryGetString(OutLabel) || !IsValidLabel(OutLabel))
    {
        OutError = InvalidField(FString::Printf(
            TEXT("label is required and must match [A-Za-z0-9_.-]{1,%d} (and not be '.' or '..')"), MaxLabelLength));
        return false;
    }
    return true;
}

FString SnapshotPath(const FString& Label)
{
    return FPaths::Combine(
        FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()),
        TEXT("Cortex"), TEXT("WidgetSnapshots"), Label + TEXT(".json"));
}

FString VisibilityName(const ESlateVisibility Visibility)
{
    return StaticEnum<ESlateVisibility>()->GetNameStringByValue(static_cast<int64>(Visibility));
}

TSharedPtr<FJsonObject> PointJson(const FVector2D& Point)
{
    TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
    Json->SetNumberField(TEXT("x"), Point.X);
    Json->SetNumberField(TEXT("y"), Point.Y);
    return Json;
}

/** Slate geometry in screen space plus the PIE viewport pixel position; independent of reflected FGeometry. */
TSharedPtr<FJsonObject> BuildGeometryJson(const UWidget* Widget, const FLiveWidgetGeometryContext& Context)
{
    TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
    const bool bSlateBuilt = Widget->GetCachedWidget().IsValid();
    Json->SetBoolField(TEXT("slate_built"), bSlateBuilt);

    const FGeometry& Geometry = Widget->GetCachedGeometry();
    const FVector2D AbsolutePosition = Geometry.GetAbsolutePosition();
    Json->SetObjectField(TEXT("absolute_position"), PointJson(AbsolutePosition));
    Json->SetObjectField(TEXT("absolute_size"), PointJson(Geometry.GetAbsoluteSize()));
    Json->SetObjectField(TEXT("local_size"), PointJson(Geometry.GetLocalSize()));
    const float LayoutScale = Geometry.GetAccumulatedLayoutTransform().GetScale();
    FVector2D RenderScale(Geometry.GetAccumulatedRenderTransform().GetMatrix().GetScale().GetVector());
    if (FMath::Abs(LayoutScale) > UE_KINDA_SMALL_NUMBER)
    {
        RenderScale /= static_cast<double>(LayoutScale);
    }
    Json->SetObjectField(TEXT("render_scale"), PointJson(RenderScale));

    FVector2D ViewportPosition = FVector2D::ZeroVector;
    bool bHasViewportPosition = false;
    if (bSlateBuilt && Context.bHasViewport)
    {
        const FVector2D ViewportLocalSize = Context.ViewportGeometry.GetLocalSize();
        if (ViewportLocalSize.X > 0.0 && ViewportLocalSize.Y > 0.0)
        {
            const FVector2D LocalPosition = Context.ViewportGeometry.AbsoluteToLocal(AbsolutePosition);
            ViewportPosition = LocalPosition
                * (FVector2D(Context.ViewportSize.X, Context.ViewportSize.Y) / ViewportLocalSize);
            bHasViewportPosition = true;
        }
    }
    TSharedPtr<FJsonValue> ViewportPositionValue = bHasViewportPosition
        ? MakeShared<FJsonValueObject>(PointJson(ViewportPosition))
        : TSharedPtr<FJsonValue>(MakeShared<FJsonValueNull>());
    Json->SetField(TEXT("viewport_position"), ViewportPositionValue);
    return Json;
}

TSharedPtr<FJsonObject> ColorJson(const FLinearColor& Color)
{
    TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
    Json->SetNumberField(TEXT("r"), Color.R);
    Json->SetNumberField(TEXT("g"), Color.G);
    Json->SetNumberField(TEXT("b"), Color.B);
    Json->SetNumberField(TEXT("a"), Color.A);
    return Json;
}

FString ResourcePath(const FSlateBrush& Brush)
{
    const UObject* Resource = Brush.GetResourceObject();
    return Resource ? Resource->GetPathName() : FString();
}

/**
 * Parameter values overridden on the brush resource when it is a material instance (a MaterialInstanceConstant
 * asset or a transient MaterialInstanceDynamic): scalar values as numbers, vectors as {r, g, b, a}. Inherited
 * defaults are not listed. False when the resource is not a material instance.
 */
bool BuildBrushParametersJson(const FSlateBrush& Brush, TSharedPtr<FJsonObject>& OutParameters)
{
    const UMaterialInstance* Instance = Cast<UMaterialInstance>(Brush.GetResourceObject());
    if (Instance == nullptr)
    {
        return false;
    }
    TSharedPtr<FJsonObject> Scalar = MakeShared<FJsonObject>();
    for (const FScalarParameterValue& Parameter : Instance->ScalarParameterValues)
    {
        Scalar->SetNumberField(Parameter.ParameterInfo.Name.ToString(), Parameter.ParameterValue);
    }
    TSharedPtr<FJsonObject> Vector = MakeShared<FJsonObject>();
    for (const FVectorParameterValue& Parameter : Instance->VectorParameterValues)
    {
        Vector->SetObjectField(Parameter.ParameterInfo.Name.ToString(), ColorJson(Parameter.ParameterValue));
    }
    OutParameters = MakeShared<FJsonObject>();
    OutParameters->SetObjectField(TEXT("scalar"), Scalar);
    OutParameters->SetObjectField(TEXT("vector"), Vector);
    return true;
}

void AddFontAndColor(const TSharedPtr<FJsonObject>& Style, const FSlateFontInfo& Font, const FSlateColor& Color)
{
    const UObject* FontObject = Font.FontObject.Get();
    Style->SetObjectField(TEXT("color"), ColorJson(Color.GetSpecifiedColor()));
    Style->SetStringField(TEXT("font_object"), FontObject ? FontObject->GetPathName() : FString());
    Style->SetStringField(TEXT("typeface"), Font.TypefaceFontName.ToString());
    Style->SetNumberField(TEXT("size"), Font.Size);
}

/** Stored style values of the widget kinds the design lists; false when the widget has none. */
bool BuildStyleJson(const UWidget* Widget, TSharedPtr<FJsonObject>& OutStyle)
{
    TSharedPtr<FJsonObject> Style = MakeShared<FJsonObject>();
    if (const UTextBlock* TextBlock = Cast<UTextBlock>(Widget))
    {
        AddFontAndColor(Style, TextBlock->GetFont(), TextBlock->GetColorAndOpacity());
    }
    else if (const UEditableText* EditableText = Cast<UEditableText>(Widget))
    {
        AddFontAndColor(Style, EditableText->GetFont(), EditableText->WidgetStyle.ColorAndOpacity);
    }
    else if (const UEditableTextBox* EditableTextBox = Cast<UEditableTextBox>(Widget))
    {
        const FEditableTextBoxStyle& TextBoxStyle = EditableTextBox->GetWidgetStyle();
        AddFontAndColor(Style, TextBoxStyle.TextStyle.Font, TextBoxStyle.TextStyle.ColorAndOpacity);
    }
    else if (const UImage* Image = Cast<UImage>(Widget))
    {
        const FSlateBrush& Brush = Image->GetBrush();
        TSharedPtr<FJsonObject> Size = MakeShared<FJsonObject>();
        Size->SetNumberField(TEXT("x"), Brush.ImageSize.X);
        Size->SetNumberField(TEXT("y"), Brush.ImageSize.Y);
        Style->SetStringField(TEXT("brush_resource"), ResourcePath(Brush));
        TSharedPtr<FJsonObject> BrushParameters;
        if (BuildBrushParametersJson(Brush, BrushParameters))
        {
            Style->SetObjectField(TEXT("brush_parameters"), BrushParameters);
        }
        Style->SetObjectField(TEXT("image_size"), Size);
        Style->SetObjectField(TEXT("tint"), ColorJson(Image->GetColorAndOpacity()));
    }
    else if (const UButton* Button = Cast<UButton>(Widget))
    {
        const FButtonStyle& ButtonStyle = Button->GetStyle();
        Style->SetStringField(TEXT("normal"), ResourcePath(ButtonStyle.Normal));
        Style->SetStringField(TEXT("hovered"), ResourcePath(ButtonStyle.Hovered));
        Style->SetStringField(TEXT("pressed"), ResourcePath(ButtonStyle.Pressed));
    }
    else if (const UBorder* Border = Cast<UBorder>(Widget))
    {
        Style->SetStringField(TEXT("brush_resource"), ResourcePath(Border->Background));
        TSharedPtr<FJsonObject> BrushParameters;
        if (BuildBrushParametersJson(Border->Background, BrushParameters))
        {
            Style->SetObjectField(TEXT("brush_parameters"), BrushParameters);
        }
    }
    else
    {
        return false;
    }
    OutStyle = Style;
    return true;
}

bool TryGetWidgetText(const UWidget* Widget, FText& OutText)
{
    if (const UTextBlock* TextBlock = Cast<UTextBlock>(Widget))
    {
        OutText = TextBlock->GetText();
        return true;
    }
    if (const URichTextBlock* RichText = Cast<URichTextBlock>(Widget))
    {
        OutText = RichText->GetText();
        return true;
    }
    if (const UEditableText* EditableText = Cast<UEditableText>(Widget))
    {
        OutText = EditableText->GetText();
        return true;
    }
    if (const UEditableTextBox* EditableTextBox = Cast<UEditableTextBox>(Widget))
    {
        OutText = EditableTextBox->GetText();
        return true;
    }
    return false;
}

/** Names of the property delegates (`<Name>Delegate`) that are bound on the widget, sorted, suffix dropped. */
TArray<FString> CollectBoundDelegates(const UWidget* Widget)
{
    TArray<FString> Bound;
    for (TFieldIterator<FDelegateProperty> It(Widget->GetClass()); It; ++It)
    {
        const FString Name = It->GetName();
        if (!Name.EndsWith(TEXT("Delegate")))
        {
            continue;
        }
        const FScriptDelegate* Delegate = It->ContainerPtrToValuePtr<FScriptDelegate>(Widget);
        if (Delegate && Delegate->IsBound())
        {
            Bound.Add(Name.LeftChop(8));
        }
    }
    Bound.Sort();
    return Bound;
}

TSharedPtr<FJsonObject> BuildWidgetJson(const UWidget* Widget, const FLiveWidgetGeometryContext& GeometryContext)
{
    TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
    Json->SetObjectField(TEXT("geometry"), BuildGeometryJson(Widget, GeometryContext));
    Json->SetStringField(TEXT("class"), Widget->GetClass()->GetName());
    Json->SetStringField(TEXT("visibility"), VisibilityName(Widget->GetVisibility()));
    Json->SetBoolField(TEXT("is_enabled"), Widget->GetIsEnabled());
    Json->SetNumberField(TEXT("render_opacity"), Widget->GetRenderOpacity());

    FText Text;
    if (TryGetWidgetText(Widget, Text))
    {
        // The Slate widget, once built, holds the effective value (bindings included).
        Json->SetStringField(TEXT("text"), Text.ToString());
        Json->SetStringField(TEXT("text_source"), Widget->GetCachedWidget().IsValid() ? TEXT("slate") : TEXT("property"));
    }

    TArray<TSharedPtr<FJsonValue>> Bindings;
    for (const FString& Binding : CollectBoundDelegates(Widget))
    {
        Bindings.Add(MakeShared<FJsonValueString>(Binding));
    }
    Json->SetArrayField(TEXT("bindings"), Bindings);

    TSharedPtr<FJsonObject> Style;
    if (BuildStyleJson(Widget, Style))
    {
        Json->SetObjectField(TEXT("style"), Style);
    }
    return Json;
}

/** True when the property (or a container element) refers to a widget, or is a delegate. */
bool IsWidgetReferenceOrDelegate(const FProperty* Property)
{
    if (CastField<FDelegateProperty>(Property) || CastField<FMulticastDelegateProperty>(Property))
    {
        return true;
    }
    if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
    {
        return ObjectProperty->PropertyClass && ObjectProperty->PropertyClass->IsChildOf(UWidget::StaticClass());
    }
    if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
    {
        return IsWidgetReferenceOrDelegate(ArrayProperty->Inner);
    }
    if (const FSetProperty* SetProperty = CastField<FSetProperty>(Property))
    {
        return IsWidgetReferenceOrDelegate(SetProperty->ElementProp);
    }
    if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
    {
        return IsWidgetReferenceOrDelegate(MapProperty->KeyProp) || IsWidgetReferenceOrDelegate(MapProperty->ValueProp);
    }
    return false;
}

/** The compiler-generated UberGraphFrame (FPointerToUberGraphFrame) is runtime bookkeeping, not widget state. */
bool IsUberGraphFrame(const FProperty* Property)
{
    const FStructProperty* StructProperty = CastField<FStructProperty>(Property);
    return StructProperty && StructProperty->Struct
        && StructProperty->Struct->GetFName() == FName(TEXT("PointerToUberGraphFrame"));
}

/** Reflected properties declared below UUserWidget, minus widget references and delegates. */
TSharedPtr<FJsonObject> BuildPropertiesJson(const UUserWidget* Widget)
{
    TArray<const FProperty*> Properties;
    for (TFieldIterator<FProperty> It(Widget->GetClass()); It; ++It)
    {
        const UClass* Owner = It->GetOwner<UClass>();
        if (!Owner || Owner == UUserWidget::StaticClass() || !Owner->IsChildOf(UUserWidget::StaticClass())
            || IsWidgetReferenceOrDelegate(*It) || IsUberGraphFrame(*It))
        {
            continue;
        }
        Properties.Add(*It);
    }
    Properties.Sort([](const FProperty& A, const FProperty& B)
    {
        return A.GetName().Compare(B.GetName(), ESearchCase::CaseSensitive) < 0;
    });

    TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
    for (const FProperty* Property : Properties)
    {
        TSharedPtr<FJsonValue> Value = FCortexSerializer::PropertyToJson(Property, Property->ContainerPtrToValuePtr<void>(Widget));
        Json->SetField(Property->GetName(), Value.IsValid() ? Value : MakeShared<FJsonValueNull>());
    }
    return Json;
}

TSharedPtr<FJsonObject> BuildInstanceJson(
    const int32 Index,
    const UUserWidget* Instance,
    const FLiveWidgetRequest& Request,
    const FLiveWidgetGeometryContext& GeometryContext)
{
    TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
    Json->SetNumberField(TEXT("index"), Index);
    Json->SetStringField(TEXT("name"), Instance->GetName());
    Json->SetStringField(TEXT("class"), Instance->GetClass()->GetName());
    Json->SetBoolField(TEXT("in_viewport"), Instance->IsInViewport());
    Json->SetStringField(TEXT("visibility"), VisibilityName(Instance->GetVisibility()));
    Json->SetObjectField(TEXT("geometry"), BuildGeometryJson(Instance, GeometryContext));
    if (Request.bIncludeProperties)
    {
        Json->SetObjectField(TEXT("properties"), BuildPropertiesJson(Instance));
    }

    const UWidgetTree* Tree = Instance->WidgetTree;
    TArray<FString> Names = Request.Widgets;
    if (!Request.bHasWidgets && Tree)
    {
        Tree->ForEachWidget([&Names](UWidget* Child)
        {
            Names.Add(Child->GetName());
        });
        Names.Sort();
    }

    TSharedPtr<FJsonObject> WidgetsJson = MakeShared<FJsonObject>();
    TArray<TSharedPtr<FJsonValue>> Missing;
    for (const FString& Name : Names)
    {
        // A name lookup that ignores bIsVariable; FNAME_Find avoids minting names for typos.
        const FName WidgetName(*Name, FNAME_Find);
        const UWidget* Child = (Tree && !WidgetName.IsNone()) ? Tree->FindWidget(WidgetName) : nullptr;
        if (Child)
        {
            WidgetsJson->SetObjectField(Name, BuildWidgetJson(Child, GeometryContext));
        }
        else
        {
            Missing.Add(MakeShared<FJsonValueString>(Name));
        }
    }
    Json->SetObjectField(TEXT("widgets"), WidgetsJson);
    Json->SetArrayField(TEXT("missing"), Missing);

    const TArray<FActiveTransitionEntry> ActiveTransitions = CollectActiveTransitions(Instance);
    Json->SetBoolField(TEXT("transition_active"), !ActiveTransitions.IsEmpty());
    Json->SetArrayField(TEXT("active_transitions"), TransitionsToJsonArray(ActiveTransitions));
    return Json;
}

TArray<UUserWidget*> CollectMatchingLiveWidgets(UWorld* World, UClass* WidgetClass)
{
    TArray<UUserWidget*> Matches;
    if (!IsValid(WidgetClass))
    {
        return Matches;
    }
    for (TObjectIterator<UUserWidget> It; It; ++It)
    {
        UUserWidget* Widget = *It;
        if (!IsValid(Widget) || Widget->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject)
            || Widget->GetWorld() != World || !Widget->IsA(WidgetClass))
        {
            continue;
        }
        Matches.Add(Widget);
    }
    Matches.Sort([](const UUserWidget& A, const UUserWidget& B)
    {
        const int32 NumberA = A.GetFName().GetNumber();
        const int32 NumberB = B.GetFName().GetNumber();
        if (NumberA != NumberB)
        {
            return NumberA < NumberB;
        }
        return A.GetName().Compare(B.GetName(), ESearchCase::CaseSensitive) < 0;
    });
    return Matches;
}

bool CollectMatchingActiveTransitions(
    UWorld* World,
    const FLiveWidgetRequest& Request,
    TArray<FActiveTransitionEntry>& OutTransitions,
    bool* bOutTruncated = nullptr)
{
    OutTransitions.Reset();
    UClass* ResolvedClass = Request.WidgetClass.Get();
    if (!IsValid(ResolvedClass))
    {
        if (bOutTruncated != nullptr)
        {
            *bOutTruncated = false;
        }
        return false;
    }
    const TArray<UUserWidget*> Matches = CollectMatchingLiveWidgets(World, ResolvedClass);
    const int32 Count = FMath::Min(Matches.Num(), Request.MaxInstances);
    if (bOutTruncated != nullptr)
    {
        *bOutTruncated = Matches.Num() > Request.MaxInstances;
    }
    for (int32 Index = 0; Index < Count; ++Index)
    {
        OutTransitions.Append(CollectActiveTransitions(Matches[Index]));
    }
    return !OutTransitions.IsEmpty();
}

bool ParseWaitOptions(
    const TSharedPtr<FJsonObject>& Params,
    bool& bOutWaitForTransitions,
    double& OutTransitionTimeoutSeconds,
    FCortexCommandResult& OutError)
{
    bOutWaitForTransitions = false;
    OutTransitionTimeoutSeconds = DefaultTransitionTimeoutSeconds;
    if (!Params.IsValid())
    {
        return true;
    }
    if (const TSharedPtr<FJsonValue> WaitVal = GetPresentField(Params, TEXT("wait_for_transitions")))
    {
        if (WaitVal->Type != EJson::Boolean || !WaitVal->TryGetBool(bOutWaitForTransitions))
        {
            OutError = InvalidField(TEXT("wait_for_transitions must be a boolean"));
            return false;
        }
    }
    if (const TSharedPtr<FJsonValue> TimeoutVal = GetPresentField(Params, TEXT("transition_timeout")))
    {
        double Timeout = 0.0;
        if (TimeoutVal->Type != EJson::Number || !TimeoutVal->TryGetNumber(Timeout)
            || !FMath::IsFinite(Timeout) || Timeout <= 0.0 || Timeout > MaximumTransitionTimeoutSeconds)
        {
            OutError = InvalidField(FString::Printf(
                TEXT("transition_timeout must be a finite number > 0 and <= %.0f"), MaximumTransitionTimeoutSeconds));
            return false;
        }
        OutTransitionTimeoutSeconds = Timeout;
    }
    return true;
}

/**
 * Every UUserWidget of the PIE world whose class is the requested class or a child, including widgets
 * that are not in the viewport. GetUniqueID is a reusable slot, so instances are ordered by FName number
 * (the per-class creation counter) and then by name.
 */
FLiveReadback ReadLiveWidgets(UWorld* World, const FLiveWidgetRequest& Request)
{
    FLiveWidgetGeometryContext GeometryContext;
    if (UGameViewportClient* ViewportClient = World != nullptr ? World->GetGameViewport() : nullptr)
    {
        if (FSceneViewport* SceneViewport = ViewportClient->GetGameViewport())
        {
            GeometryContext.bHasViewport = true;
            GeometryContext.ViewportGeometry = SceneViewport->GetCachedGeometry();
            GeometryContext.ViewportSize = SceneViewport->GetSizeXY();
        }
    }

    const TArray<UUserWidget*> Matches = CollectMatchingLiveWidgets(World, Request.WidgetClass.Get());

    FLiveReadback Readback;
    Readback.bTruncated = Matches.Num() > Request.MaxInstances;
    const int32 Count = FMath::Min(Matches.Num(), Request.MaxInstances);
    Readback.Instances.Reserve(Count);
    for (int32 Index = 0; Index < Count; ++Index)
    {
        const TSharedPtr<FJsonObject> InstJson = BuildInstanceJson(Index, Matches[Index], Request, GeometryContext);
        bool bInstTransitioning = false;
        if (InstJson->TryGetBoolField(TEXT("transition_active"), bInstTransitioning) && bInstTransitioning)
        {
            Readback.bTransitionActive = true;
        }
        Readback.Instances.Add(MakeShared<FJsonValueObject>(InstJson));
    }
    return Readback;
}

/** Escapes the path metacharacters so a literal key such as "a.b" cannot alias the nested path a -> b. */
FString EscapeKeySegment(const FString& Segment)
{
    FString Escaped;
    Escaped.Reserve(Segment.Len());
    for (int32 Index = 0; Index < Segment.Len(); ++Index)
    {
        const TCHAR Character = Segment[Index];
        if (Character == TEXT('\\') || Character == TEXT('.') || Character == TEXT('[') || Character == TEXT(']'))
        {
            Escaped.AppendChar(TEXT('\\'));
        }
        Escaped.AppendChar(Character);
    }
    return Escaped;
}

FString JoinKey(const FString& Prefix, const FString& Segment)
{
    return Prefix.IsEmpty() ? Segment : Prefix + TEXT(".") + Segment;
}

/** Entries of one instance under `[<index>].<field path>`; identity metadata (name, index) is not compared. */
void FlattenInstance(const int32 Index, const TSharedPtr<FJsonValue>& Instance, FFlatEntries& Out)
{
    const TSharedPtr<FJsonObject>* Object = nullptr;
    if (!Instance.IsValid() || !Instance->TryGetObject(Object) || !Object || !Object->IsValid())
    {
        return;
    }
    const FString Prefix = FString::Printf(TEXT("[%d]"), Index);
    for (const auto& Pair : (*Object)->Values)
    {
        const FString Field = CortexEngineCompat::JsonKeyToString(Pair.Key);
        if (Field == TEXT("name") || Field == TEXT("index")
            || Field == TEXT("transition_active") || Field == TEXT("active_transitions"))
        {
            continue;
        }
        FCortexUMGLiveWidgetOps::FlattenValue(JoinKey(Prefix, EscapeKeySegment(Field)), Pair.Value, Out);
    }
}

int32 CountEntries(const TArray<TSharedPtr<FJsonValue>>& Instances)
{
    int32 Total = 0;
    for (int32 Index = 0; Index < Instances.Num(); ++Index)
    {
        FFlatEntries Entries;
        FlattenInstance(Index, Instances[Index], Entries);
        Total += Entries.Num();
    }
    return Total;
}

FString InstanceName(const TSharedPtr<FJsonValue>& Instance)
{
    const TSharedPtr<FJsonObject>* Object = nullptr;
    FString Name;
    if (Instance.IsValid() && Instance->TryGetObject(Object) && Object && Object->IsValid())
    {
        (*Object)->TryGetStringField(TEXT("name"), Name);
    }
    return Name;
}

/** First field a readback always writes that the snapshot instance lacks (or has with the wrong JSON type); empty when complete. */
FString FindMissingInstanceField(const TSharedPtr<FJsonObject>& Instance, const bool bIncludeProperties)
{
    struct FRequiredField
    {
        const TCHAR* Name;
        EJson Type;
    };
    const FRequiredField Fields[] = {
        {TEXT("index"), EJson::Number},
        {TEXT("name"), EJson::String},
        {TEXT("class"), EJson::String},
        {TEXT("in_viewport"), EJson::Boolean},
        {TEXT("visibility"), EJson::String},
        {TEXT("geometry"), EJson::Object},
        {TEXT("widgets"), EJson::Object},
        {TEXT("missing"), EJson::Array},
    };
    for (const FRequiredField& Field : Fields)
    {
        const TSharedPtr<FJsonValue> Value = Instance->TryGetField(Field.Name);
        if (!Value.IsValid() || Value->Type != Field.Type)
        {
            return Field.Name;
        }
    }
    if (bIncludeProperties)
    {
        const TSharedPtr<FJsonValue> Properties = Instance->TryGetField(TEXT("properties"));
        if (!Properties.IsValid() || Properties->Type != EJson::Object)
        {
            return TEXT("properties");
        }
    }
    return FString();
}

TSharedPtr<FJsonValue> InstanceSummary(const int32 Index, const TSharedPtr<FJsonValue>& Instance)
{
    FFlatEntries Entries;
    FlattenInstance(Index, Instance, Entries);
    TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
    Json->SetNumberField(TEXT("index"), Index);
    Json->SetStringField(TEXT("name"), InstanceName(Instance));
    Json->SetNumberField(TEXT("entry_count"), Entries.Num());
    return MakeShared<FJsonValueObject>(Json);
}
}

void FCortexUMGLiveWidgetOps::FlattenValue(
    const FString& Key, const TSharedPtr<FJsonValue>& Value, FCortexLiveWidgetPathMap& Out)
{
    if (!Value.IsValid())
    {
        Out.Add(Key, MakeShared<FJsonValueNull>());
        return;
    }
    switch (Value->Type)
    {
    case EJson::Object:
    {
        const TSharedPtr<FJsonObject>* Object = nullptr;
        if (Value->TryGetObject(Object) && Object && Object->IsValid() && (*Object)->Values.Num() > 0)
        {
            for (const auto& Pair : (*Object)->Values)
            {
                FlattenValue(JoinKey(Key, EscapeKeySegment(CortexEngineCompat::JsonKeyToString(Pair.Key))), Pair.Value, Out);
            }
        }
        else
        {
            // An empty object is a leaf: it must compare equal only to another empty object.
            Out.Add(Key, MakeShared<FJsonValueObject>(MakeShared<FJsonObject>()));
        }
        break;
    }
    case EJson::Array:
    {
        const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
        if (Value->TryGetArray(Array) && Array && Array->Num() > 0)
        {
            for (int32 Index = 0; Index < Array->Num(); ++Index)
            {
                FlattenValue(FString::Printf(TEXT("%s[%d]"), *Key, Index), (*Array)[Index], Out);
            }
        }
        else
        {
            // An empty array is a leaf: it must compare equal only to another empty array.
            Out.Add(Key, MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>()));
        }
        break;
    }
    default:
        Out.Add(Key, Value);
        break;
    }
}

bool FCortexUMGLiveWidgetOps::LeavesEqual(const TSharedPtr<FJsonValue>& A, const TSharedPtr<FJsonValue>& B)
{
    if (!A.IsValid() || !B.IsValid())
    {
        return A.IsValid() == B.IsValid();
    }
    if (A->Type != B->Type)
    {
        return false;
    }
    switch (A->Type)
    {
    case EJson::String:
        return A->AsString().Equals(B->AsString(), ESearchCase::CaseSensitive);
    case EJson::Number:
    {
        const double NumberA = A->AsNumber();
        const double NumberB = B->AsNumber();
        return NumberA == NumberB || (FMath::IsNaN(NumberA) && FMath::IsNaN(NumberB));
    }
    case EJson::Boolean:
        return A->AsBool() == B->AsBool();
    case EJson::Null:
    case EJson::Object:
    case EJson::Array:
        // Same type; containers only reach here as the empty-container leaves FlattenValue emits.
        return true;
    default:
        return false;
    }
}

namespace
{
FCortexCommandResult BuildGetLiveWidgetsSuccess(UWorld* World, const FLiveWidgetRequest& Request)
{
    FLiveReadback Readback = ReadLiveWidgets(World, Request);
    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetNumberField(TEXT("count"), Readback.Instances.Num());
    Data->SetArrayField(TEXT("instances"), Readback.Instances);
    Data->SetBoolField(TEXT("truncated"), Readback.bTruncated);
    Data->SetBoolField(TEXT("transition_active"), Readback.bTransitionActive);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult BuildSnapshotLiveWidgetsSuccess(
    UWorld* World,
    const FLiveWidgetRequest& Request,
    const FString& Label,
    const FCortexResolvedFilePath& Path)
{
    const FLiveReadback Readback = ReadLiveWidgets(World, Request);

    TSharedRef<FJsonObject> File = MakeShared<FJsonObject>();
    File->SetNumberField(TEXT("format_version"), SnapshotFormatVersion);
    File->SetStringField(TEXT("widget_class"), Request.WidgetClassPath);
    if (Request.bHasWidgets)
    {
        TArray<TSharedPtr<FJsonValue>> WidgetNames;
        for (const FString& Name : Request.Widgets)
        {
            WidgetNames.Add(MakeShared<FJsonValueString>(Name));
        }
        File->SetArrayField(TEXT("widgets"), WidgetNames);
    }
    File->SetBoolField(TEXT("include_properties"), Request.bIncludeProperties);
    File->SetNumberField(TEXT("max_instances"), Request.MaxInstances);
    File->SetStringField(TEXT("captured_at"), FDateTime::UtcNow().ToIso8601());
    File->SetBoolField(TEXT("truncated"), Readback.bTruncated);
    File->SetBoolField(TEXT("transition_active"), Readback.bTransitionActive);
    File->SetArrayField(TEXT("instances"), Readback.Instances);

    const FCortexJsonFileWriteResult WriteResult = FCortexSafeFileContract::WriteJsonReportAtomic(Path, File);
    if (!WriteResult.bWritten)
    {
        return FCortexCommandRouter::Error(
            WriteResult.ErrorCode.IsEmpty() ? CortexErrorCodes::SaveFailed : WriteResult.ErrorCode,
            WriteResult.ErrorMessage);
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("label"), Label);
    Data->SetStringField(TEXT("path"), Path.AbsolutePath);
    Data->SetNumberField(TEXT("instance_count"), Readback.Instances.Num());
    Data->SetNumberField(TEXT("entry_count"), CountEntries(Readback.Instances));
    Data->SetBoolField(TEXT("truncated"), Readback.bTruncated);
    Data->SetBoolField(TEXT("transition_active"), Readback.bTransitionActive);
    return FCortexCommandRouter::Success(Data);
}

TArray<FTSTicker::FDelegateHandle>& ActiveTransitionWaitHandles()
{
    static TArray<FTSTicker::FDelegateHandle> Handles;
    return Handles;
}

void UntrackTransitionWaitHandle(const FTSTicker::FDelegateHandle& Handle)
{
    ActiveTransitionWaitHandles().Remove(Handle);
}

FCortexCommandResult WaitForTransitionsAndComplete(
    UWorld* World,
    const FLiveWidgetRequest& Request,
    const double TimeoutSeconds,
    FDeferredResponseCallback DeferredCallback,
    TFunction<FCortexCommandResult(UWorld*)> CompleteFn)
{
    TArray<FActiveTransitionEntry> Active;
    if (!CollectMatchingActiveTransitions(World, Request, Active))
    {
        return CompleteFn(World);
    }
    if (!DeferredCallback)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidOperation,
            TEXT("wait_for_transitions requires a deferred execution context while transitions are active"));
    }

    constexpr double TransportGraceSeconds = 5.0;
    const double StartTime = FPlatformTime::Seconds();
    const TSharedRef<FTSTicker::FDelegateHandle> HandleBox = MakeShared<FTSTicker::FDelegateHandle>();
    const TSharedRef<bool> bSettledFramePending = MakeShared<bool>(false);

    const FTSTicker::FDelegateHandle TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
        FTickerDelegate::CreateLambda(
            [WeakWorld = TWeakObjectPtr<UWorld>(World),
             Request,
             TimeoutSeconds,
             StartTime,
             HandleBox,
             bSettledFramePending,
             Callback = MoveTemp(DeferredCallback),
             CompleteFn = MoveTemp(CompleteFn)](float DeltaTime) mutable
            {
                (void)DeltaTime;
                auto Finish = [&](FCortexCommandResult Result) -> bool
                {
                    UntrackTransitionWaitHandle(*HandleBox);
                    Callback(MoveTemp(Result));
                    return false;
                };

                UWorld* PIEWorld = WeakWorld.Get();
                if (PIEWorld == nullptr || PIEWorld != FCortexPIEUtils::GetPIEWorld())
                {
                    return Finish(FCortexCommandRouter::Error(
                        CortexErrorCodes::PIETerminated,
                        TEXT("PIE terminated during umg.wait_for_transitions")));
                }

                if (!IsValid(Request.WidgetClass.Get()))
                {
                    return Finish(FCortexCommandRouter::Error(
                        CortexErrorCodes::InvalidOperation,
                        TEXT("Target widget class was unloaded or garbage collected while waiting for transitions")));
                }

                // Enforce the real-time deadline BEFORE any transition readback: an already expired wait must
                // not do more work, and a paused PIE must not defer the timeout to the transport deadline.
                const double ElapsedSeconds = FPlatformTime::Seconds() - StartTime;
                if (ElapsedSeconds >= TimeoutSeconds)
                {
                    TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
                    Details->SetNumberField(TEXT("timeout_seconds"), TimeoutSeconds);
                    Details->SetBoolField(TEXT("transitions_read"), false);
                    return Finish(FCortexCommandRouter::Error(
                        CortexErrorCodes::ConditionTimeout,
                        FString::Printf(TEXT("Timed out after %.2fs waiting for CommonUI transitions to finish"), TimeoutSeconds),
                        Details));
                }

                TArray<FActiveTransitionEntry> StillActive;
                bool bTruncated = false;
                const bool bAnyTransitionActive =
                    CollectMatchingActiveTransitions(PIEWorld, Request, StillActive, &bTruncated);

                // The readback itself costs time; it also counts against the deadline so no snapshot can be
                // written after the caller has been told the wait timed out.
                if ((FPlatformTime::Seconds() - StartTime) >= TimeoutSeconds)
                {
                    TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
                    Details->SetArrayField(TEXT("active_transitions"), TransitionsToJsonArray(StillActive));
                    Details->SetNumberField(TEXT("timeout_seconds"), TimeoutSeconds);
                    Details->SetBoolField(TEXT("truncated"), bTruncated);
                    return Finish(FCortexCommandRouter::Error(
                        CortexErrorCodes::ConditionTimeout,
                        FString::Printf(TEXT("Timed out after %.2fs waiting for %d CommonUI transition(s) to finish"),
                            TimeoutSeconds, StillActive.Num()),
                        Details));
                }

                if (PIEWorld->IsPaused())
                {
                    return true;
                }

                if (bAnyTransitionActive)
                {
                    *bSettledFramePending = false;
                    return true;
                }

                // Wait one unpaused frame after transitions clear so Slate / world-space WidgetComponent
                // paints the swapped incoming page and settled transform before capture.
                if (!*bSettledFramePending)
                {
                    *bSettledFramePending = true;
                    return true;
                }

                return Finish(CompleteFn(PIEWorld));
            }),
        0.0f);

    *HandleBox = TickerHandle;
    ActiveTransitionWaitHandles().Add(TickerHandle);

    FCortexCommandResult Deferred;
    Deferred.bIsDeferred = true;
    Deferred.DeferredTimeoutSeconds = FMath::Max(TimeoutSeconds, 0.0) + TransportGraceSeconds;
    return Deferred;
}

constexpr double MaximumRecordSeconds = 60.0;
constexpr int32 DefaultMaxTransitions = 2000;
constexpr int32 MaximumMaxTransitions = 20000;

struct FLiveRecordOptions
{
    double DurationSeconds = 0.0;
    TArray<FString> PathPrefixes;
    bool bHasUntil = false;
    FString UntilPath;
    TSharedPtr<FJsonValue> UntilValue;
    int32 MaxTransitions = DefaultMaxTransitions;
};

bool ParseRecordOptions(const TSharedPtr<FJsonObject>& Params, FLiveRecordOptions& OutOptions, FCortexCommandResult& OutError)
{
    const TSharedPtr<FJsonValue> DurationValue = GetPresentField(Params, TEXT("duration"));
    if (!DurationValue.IsValid() || DurationValue->Type != EJson::Number
        || !DurationValue->TryGetNumber(OutOptions.DurationSeconds)
        || !FMath::IsFinite(OutOptions.DurationSeconds) || OutOptions.DurationSeconds <= 0.0
        || OutOptions.DurationSeconds > MaximumRecordSeconds)
    {
        OutError = InvalidField(FString::Printf(
            TEXT("duration is required: a finite number of seconds > 0 and <= %.0f"), MaximumRecordSeconds));
        return false;
    }

    if (const TSharedPtr<FJsonValue> PathsValue = GetPresentField(Params, TEXT("paths")))
    {
        const TArray<TSharedPtr<FJsonValue>>* PathArray = nullptr;
        if (!PathsValue->TryGetArray(PathArray) || PathArray == nullptr || PathArray->Num() == 0)
        {
            OutError = InvalidField(TEXT("paths must be a non-empty array of flattened path prefixes, e.g. [0].widgets.Title.text"));
            return false;
        }
        for (const TSharedPtr<FJsonValue>& Entry : *PathArray)
        {
            FString Prefix;
            if (!Entry.IsValid() || Entry->Type != EJson::String || !Entry->TryGetString(Prefix) || Prefix.IsEmpty())
            {
                OutError = InvalidField(TEXT("paths must contain only non-empty strings"));
                return false;
            }
            OutOptions.PathPrefixes.AddUnique(Prefix);
        }
    }

    if (const TSharedPtr<FJsonValue> UntilValue = GetPresentField(Params, TEXT("until")))
    {
        const TSharedPtr<FJsonObject>* UntilObject = nullptr;
        if (!UntilValue->TryGetObject(UntilObject) || UntilObject == nullptr || !UntilObject->IsValid()
            || !(*UntilObject)->TryGetStringField(TEXT("path"), OutOptions.UntilPath) || OutOptions.UntilPath.IsEmpty()
            || !(*UntilObject)->HasField(TEXT("value")))
        {
            OutError = InvalidField(TEXT("until must be an object with a flattened leaf path and the value that stops the recording: {path, value}"));
            return false;
        }
        OutOptions.bHasUntil = true;
        OutOptions.UntilValue = (*UntilObject)->TryGetField(TEXT("value"));
    }

    if (OutOptions.bHasUntil && !OutOptions.PathPrefixes.IsEmpty())
    {
        bool bCovered = false;
        for (const FString& Prefix : OutOptions.PathPrefixes)
        {
            bCovered |= OutOptions.UntilPath.StartsWith(Prefix, ESearchCase::CaseSensitive);
        }
        if (!bCovered)
        {
            OutError = InvalidField(TEXT("until.path must start with one of the paths prefixes, otherwise the paths filter drops the leaf and the condition can never be met"));
            return false;
        }
    }

    if (const TSharedPtr<FJsonValue> MaxValue = GetPresentField(Params, TEXT("max_transitions")))
    {
        double MaxTransitions = 0.0;
        if (MaxValue->Type != EJson::Number || !MaxValue->TryGetNumber(MaxTransitions)
            || FMath::FloorToDouble(MaxTransitions) != MaxTransitions
            || MaxTransitions < 1.0 || MaxTransitions > static_cast<double>(MaximumMaxTransitions))
        {
            OutError = InvalidField(FString::Printf(TEXT("max_transitions must be an integer from 1 to %d"), MaximumMaxTransitions));
            return false;
        }
        OutOptions.MaxTransitions = static_cast<int32>(MaxTransitions);
    }
    return true;
}

/** One readback flattened to path -> leaf, restricted to the requested path prefixes (all paths when none). */
FFlatEntries SampleFlatEntries(UWorld* World, const FLiveWidgetRequest& Request, const TArray<FString>& PathPrefixes)
{
    const FLiveReadback Readback = ReadLiveWidgets(World, Request);
    FFlatEntries All;
    for (int32 Index = 0; Index < Readback.Instances.Num(); ++Index)
    {
        FlattenInstance(Index, Readback.Instances[Index], All);
    }
    if (PathPrefixes.IsEmpty())
    {
        return All;
    }
    FFlatEntries Filtered;
    for (const auto& Pair : All)
    {
        for (const FString& Prefix : PathPrefixes)
        {
            if (Pair.Key.StartsWith(Prefix, ESearchCase::CaseSensitive))
            {
                Filtered.Add(Pair.Key, Pair.Value);
                break;
            }
        }
    }
    return Filtered;
}

struct FLiveRecording
{
    TWeakObjectPtr<UWorld> World;
    FLiveWidgetRequest Request;
    FLiveRecordOptions Options;
    double StartSeconds = 0.0;
    double StartWorldSeconds = 0.0;
    uint64 StartFrame = 0;
    int32 SampleCount = 1;
    FFlatEntries Initial;
    FFlatEntries Previous;
    TArray<TSharedPtr<FJsonValue>> Transitions;
    bool bTruncated = false;
    FTSTicker::FDelegateHandle Handle;
    FDeferredResponseCallback Callback;
};

/** Appends the leaves that appeared, changed or vanished since the previous sample, ordered by path. */
void AppendRecordTransitions(FLiveRecording& Recording, const FFlatEntries& Current, const double Time, const double WorldTime, const uint64 Frame)
{
    struct FChange
    {
        FString Path;
        TSharedPtr<FJsonValue> From;
        TSharedPtr<FJsonValue> To;
    };
    TArray<FChange> Changes;
    for (const auto& Pair : Current)
    {
        const TSharedPtr<FJsonValue>* Before = Recording.Previous.Find(Pair.Key);
        if (Before == nullptr)
        {
            Changes.Add({Pair.Key, nullptr, Pair.Value});
        }
        else if (!FCortexUMGLiveWidgetOps::LeavesEqual(*Before, Pair.Value))
        {
            Changes.Add({Pair.Key, *Before, Pair.Value});
        }
    }
    for (const auto& Pair : Recording.Previous)
    {
        if (!Current.Contains(Pair.Key))
        {
            Changes.Add({Pair.Key, Pair.Value, nullptr});
        }
    }
    Changes.Sort([](const FChange& A, const FChange& B)
    {
        return A.Path.Compare(B.Path, ESearchCase::CaseSensitive) < 0;
    });

    for (const FChange& Change : Changes)
    {
        if (Recording.Transitions.Num() >= Recording.Options.MaxTransitions)
        {
            Recording.bTruncated = true;
            return;
        }
        TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
        Json->SetNumberField(TEXT("time"), Time);
        Json->SetNumberField(TEXT("world_time"), WorldTime);
        Json->SetNumberField(TEXT("frame"), static_cast<double>(Frame));
        Json->SetStringField(TEXT("path"), Change.Path);
        if (Change.From.IsValid())
        {
            Json->SetField(TEXT("from"), Change.From);
        }
        if (Change.To.IsValid())
        {
            Json->SetField(TEXT("to"), Change.To);
        }
        Recording.Transitions.Add(MakeShared<FJsonValueObject>(Json));
    }
}

FCortexCommandResult BuildRecordResult(const FLiveRecording& Recording, const TCHAR* StoppedBy)
{
    TSharedPtr<FJsonObject> Initial = MakeShared<FJsonObject>();
    for (const auto& Pair : Recording.Initial)
    {
        Initial->SetField(Pair.Key, Pair.Value);
    }
    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("stopped_by"), StoppedBy);
    Data->SetNumberField(TEXT("duration"), Recording.Options.DurationSeconds);
    Data->SetNumberField(TEXT("elapsed_seconds"), FPlatformTime::Seconds() - Recording.StartSeconds);
    Data->SetNumberField(TEXT("sample_count"), Recording.SampleCount);
    Data->SetNumberField(TEXT("transition_count"), Recording.Transitions.Num());
    Data->SetBoolField(TEXT("truncated"), Recording.bTruncated);
    Data->SetObjectField(TEXT("initial"), Initial);
    Data->SetArrayField(TEXT("transitions"), Recording.Transitions);
    return FCortexCommandRouter::Success(Data);
}
}

void FCortexUMGLiveWidgetOps::Shutdown()
{
    LiveShutdown();
    for (const FTSTicker::FDelegateHandle& Handle : ActiveTransitionWaitHandles())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(Handle);
    }
    ActiveTransitionWaitHandles().Empty();
}

FCortexCommandResult FCortexUMGLiveWidgetOps::RecordLiveWidgets(
    const TSharedPtr<FJsonObject>& Params,
    FDeferredResponseCallback DeferredCallback)
{
    FLiveWidgetRequest Request;
    FCortexCommandResult Error;
    if (!ParseRequest(Params, Request, Error))
    {
        return Error;
    }
    FLiveRecordOptions Options;
    if (!ParseRecordOptions(Params, Options, Error))
    {
        return Error;
    }

    UWorld* World = FCortexPIEUtils::GetPIEWorld();
    if (!World)
    {
        return FCortexPIEUtils::PIENotActiveError();
    }
    if (!DeferredCallback)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidOperation,
            TEXT("umg.record_live_widgets answers after the recording window and requires a deferred execution context (not core.batch)"));
    }

    const TSharedRef<FLiveRecording> Recording = MakeShared<FLiveRecording>();
    Recording->World = World;
    Recording->Request = Request;
    Recording->Options = Options;
    Recording->StartSeconds = FPlatformTime::Seconds();
    Recording->StartWorldSeconds = World->GetTimeSeconds();
    Recording->StartFrame = GFrameCounter;
    Recording->Initial = SampleFlatEntries(World, Request, Options.PathPrefixes);
    Recording->Previous = Recording->Initial;
    Recording->Callback = MoveTemp(DeferredCallback);

    Recording->Handle = FTSTicker::GetCoreTicker().AddTicker(
        FTickerDelegate::CreateLambda([Recording](float DeltaTime)
        {
            (void)DeltaTime;
            auto Finish = [&Recording](FCortexCommandResult Result) -> bool
            {
                UntrackTransitionWaitHandle(Recording->Handle);
                Recording->Callback(MoveTemp(Result));
                return false;
            };

            UWorld* PIEWorld = Recording->World.Get();
            if (PIEWorld == nullptr || PIEWorld != FCortexPIEUtils::GetPIEWorld())
            {
                return Finish(BuildRecordResult(*Recording, TEXT("pie_ended")));
            }
            if (!IsValid(Recording->Request.WidgetClass.Get()))
            {
                return Finish(FCortexCommandRouter::Error(
                    CortexErrorCodes::InvalidOperation,
                    TEXT("Target widget class was unloaded or garbage collected while recording")));
            }

            const double Elapsed = FPlatformTime::Seconds() - Recording->StartSeconds;
            const double WorldElapsed = PIEWorld->GetTimeSeconds() - Recording->StartWorldSeconds;
            const uint64 Frame = GFrameCounter - Recording->StartFrame;
            const FFlatEntries Current = SampleFlatEntries(PIEWorld, Recording->Request, Recording->Options.PathPrefixes);
            ++Recording->SampleCount;
            AppendRecordTransitions(*Recording, Current, Elapsed, WorldElapsed, Frame);

            bool bConditionMet = false;
            if (Recording->Options.bHasUntil)
            {
                const TSharedPtr<FJsonValue>* Leaf = Current.Find(Recording->Options.UntilPath);
                bConditionMet = Leaf != nullptr
                    && FCortexUMGLiveWidgetOps::LeavesEqual(*Leaf, Recording->Options.UntilValue);
            }
            Recording->Previous = Current;

            if (bConditionMet)
            {
                return Finish(BuildRecordResult(*Recording, TEXT("condition")));
            }
            if (Recording->bTruncated)
            {
                return Finish(BuildRecordResult(*Recording, TEXT("max_transitions")));
            }
            if (Elapsed >= Recording->Options.DurationSeconds)
            {
                return Finish(BuildRecordResult(*Recording, TEXT("duration")));
            }
            return true;
        }),
        0.0f);
    ActiveTransitionWaitHandles().Add(Recording->Handle);

    constexpr double TransportGraceSeconds = 5.0;
    FCortexCommandResult Deferred;
    Deferred.bIsDeferred = true;
    Deferred.DeferredTimeoutSeconds = Options.DurationSeconds + TransportGraceSeconds;
    return Deferred;
}

FCortexCommandResult FCortexUMGLiveWidgetOps::GetLiveWidgets(
    const TSharedPtr<FJsonObject>& Params,
    FDeferredResponseCallback DeferredCallback)
{
    FLiveWidgetRequest Request;
    FCortexCommandResult Error;
    if (!ParseRequest(Params, Request, Error))
    {
        return Error;
    }

    bool bWaitForTransitions = false;
    double TransitionTimeoutSeconds = DefaultTransitionTimeoutSeconds;
    if (!ParseWaitOptions(Params, bWaitForTransitions, TransitionTimeoutSeconds, Error))
    {
        return Error;
    }

    UWorld* World = FCortexPIEUtils::GetPIEWorld();
    if (!World)
    {
        return FCortexPIEUtils::PIENotActiveError();
    }

    if (bWaitForTransitions)
    {
        return WaitForTransitionsAndComplete(
            World,
            Request,
            TransitionTimeoutSeconds,
            MoveTemp(DeferredCallback),
            [Request](UWorld* LiveWorld)
            {
                return BuildGetLiveWidgetsSuccess(LiveWorld, Request);
            });
    }

    return BuildGetLiveWidgetsSuccess(World, Request);
}

FCortexCommandResult FCortexUMGLiveWidgetOps::SnapshotLiveWidgets(
    const TSharedPtr<FJsonObject>& Params,
    FDeferredResponseCallback DeferredCallback)
{
    FString Label;
    FCortexCommandResult Error;
    if (!ParseLabel(Params, Label, Error))
    {
        return Error;
    }
    FLiveWidgetRequest Request;
    if (!ParseRequest(Params, Request, Error))
    {
        return Error;
    }

    bool bWaitForTransitions = false;
    double TransitionTimeoutSeconds = DefaultTransitionTimeoutSeconds;
    if (!ParseWaitOptions(Params, bWaitForTransitions, TransitionTimeoutSeconds, Error))
    {
        return Error;
    }

    UWorld* World = FCortexPIEUtils::GetPIEWorld();
    if (!World)
    {
        return FCortexPIEUtils::PIENotActiveError();
    }

    FCortexResolvedFilePath Path;
    FString PathErrorCode;
    FString PathErrorMessage;
    if (!FCortexSafeFileContract::ResolveWritePath(SnapshotPath(Label), Path, PathErrorCode, PathErrorMessage))
    {
        return FCortexCommandRouter::Error(PathErrorCode, PathErrorMessage);
    }

    if (bWaitForTransitions)
    {
        return WaitForTransitionsAndComplete(
            World,
            Request,
            TransitionTimeoutSeconds,
            MoveTemp(DeferredCallback),
            [Request, Label, Path](UWorld* LiveWorld)
            {
                return BuildSnapshotLiveWidgetsSuccess(LiveWorld, Request, Label, Path);
            });
    }

    return BuildSnapshotLiveWidgetsSuccess(World, Request, Label, Path);
}

FCortexCommandResult FCortexUMGLiveWidgetOps::DiffLiveWidgets(const TSharedPtr<FJsonObject>& Params)
{
    FString Label;
    FCortexCommandResult Error;
    if (!ParseLabel(Params, Label, Error))
    {
        return Error;
    }

    FCortexResolvedFilePath Path;
    FString PathErrorCode;
    FString PathErrorMessage;
    if (!FCortexSafeFileContract::ResolveReadPath(SnapshotPath(Label), Path, PathErrorCode, PathErrorMessage))
    {
        return FCortexCommandRouter::Error(PathErrorCode, FString::Printf(TEXT("Widget snapshot '%s': %s"), *Label, *PathErrorMessage));
    }
    FString FileText;
    if (!FCortexSafeFileContract::ReadTextFile(Path, FileText, PathErrorCode, PathErrorMessage))
    {
        return FCortexCommandRouter::Error(PathErrorCode, PathErrorMessage);
    }

    TSharedPtr<FJsonObject> Snapshot;
    const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(FileText);
    if (!FJsonSerializer::Deserialize(Reader, Snapshot) || !Snapshot.IsValid())
    {
        return InvalidField(FString::Printf(TEXT("Widget snapshot '%s' is not valid JSON: %s"), *Label, *Path.AbsolutePath));
    }
    double FormatVersion = 0.0;
    const TArray<TSharedPtr<FJsonValue>>* SnapshotInstances = nullptr;
    bool bSnapshotTruncated = false;
    // Typed checks: TryGet*Field would also accept numeric or boolean strings.
    const TSharedPtr<FJsonValue> VersionField = Snapshot->TryGetField(TEXT("format_version"));
    const TSharedPtr<FJsonValue> TruncatedField = Snapshot->TryGetField(TEXT("truncated"));
    if (!VersionField.IsValid() || VersionField->Type != EJson::Number
        || !VersionField->TryGetNumber(FormatVersion) || FormatVersion != static_cast<double>(SnapshotFormatVersion)
        || !TruncatedField.IsValid() || TruncatedField->Type != EJson::Boolean
        || !TruncatedField->TryGetBool(bSnapshotTruncated)
        || !Snapshot->TryGetArrayField(TEXT("instances"), SnapshotInstances) || SnapshotInstances == nullptr)
    {
        return InvalidField(FString::Printf(
            TEXT("Widget snapshot '%s' has an unsupported format (expected format_version exactly %d, a boolean truncated and an instances array)"),
            *Label, SnapshotFormatVersion));
    }
    for (const TSharedPtr<FJsonValue>& Entry : *SnapshotInstances)
    {
        if (!Entry.IsValid() || Entry->Type != EJson::Object)
        {
            return InvalidField(FString::Printf(TEXT("Widget snapshot '%s' is malformed: every instances entry must be a JSON object"), *Label));
        }
    }

    // Re-read with the snapshot's own selectors; the diff command accepts nothing but the label.
    FLiveWidgetRequest Request;
    if (!ParseRequest(Snapshot, Request, Error))
    {
        return Error;
    }
    for (int32 Index = 0; Index < SnapshotInstances->Num(); ++Index)
    {
        const FString Missing = FindMissingInstanceField((*SnapshotInstances)[Index]->AsObject(), Request.bIncludeProperties);
        if (!Missing.IsEmpty())
        {
            return InvalidField(FString::Printf(
                TEXT("Widget snapshot '%s' is malformed: instances[%d] lacks the field '%s' every readback writes"), *Label, Index, *Missing));
        }
    }

    UWorld* World = FCortexPIEUtils::GetPIEWorld();
    if (!World)
    {
        return FCortexPIEUtils::PIENotActiveError();
    }

    const FLiveReadback Live = ReadLiveWidgets(World, Request);

    int32 TotalEntries = 0;
    int32 DifferingEntries = 0;
    TArray<TSharedPtr<FJsonValue>> Differences;
    bool bDifferencesTruncated = false;

    const int32 PairedCount = FMath::Min(SnapshotInstances->Num(), Live.Instances.Num());
    for (int32 Index = 0; Index < PairedCount; ++Index)
    {
        FFlatEntries Before;
        FFlatEntries After;
        FlattenInstance(Index, (*SnapshotInstances)[Index], Before);
        FlattenInstance(Index, Live.Instances[Index], After);

        // Pre-upgrade v2 snapshots carry geometry objects without render_scale. Treat scale as unobserved
        // when absent from the corresponding baseline geometry object, while comparing it whenever present.
        TArray<FString> UnobservedScaleKeys;
        for (const TPair<FString, TSharedPtr<FJsonValue>>& Entry : After)
        {
            int32 MarkerPos = INDEX_NONE;
            if (Entry.Key.EndsWith(TEXT(".geometry.render_scale.x"))
                || Entry.Key.EndsWith(TEXT(".geometry.render_scale.y")))
            {
                MarkerPos = Entry.Key.Find(TEXT(".render_scale."), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
            }
            if (MarkerPos != INDEX_NONE)
            {
                const FString GeomPrefix = Entry.Key.Left(MarkerPos) + TEXT(".");
                const bool bBaselineHadScale = Before.Contains(GeomPrefix + TEXT("render_scale.x"))
                    || Before.Contains(GeomPrefix + TEXT("render_scale.y"));
                if (!bBaselineHadScale)
                {
                    for (const TPair<FString, TSharedPtr<FJsonValue>>& BeforeEntry : Before)
                    {
                        if (BeforeEntry.Key.StartsWith(GeomPrefix, ESearchCase::CaseSensitive))
                        {
                            UnobservedScaleKeys.Add(Entry.Key);
                            break;
                        }
                    }
                }
            }
        }
        for (const FString& KeyToSkip : UnobservedScaleKeys)
        {
            After.Remove(KeyToSkip);
        }

        TArray<FString> Keys;
        Before.GenerateKeyArray(Keys);
        for (const TPair<FString, TSharedPtr<FJsonValue>>& Entry : After)
        {
            if (!Before.Contains(Entry.Key))
            {
                Keys.Add(Entry.Key);
            }
        }
        Keys.Sort([](const FString& A, const FString& B)
        {
            return A.Compare(B, ESearchCase::CaseSensitive) < 0;
        });

        for (const FString& Key : Keys)
        {
            ++TotalEntries;
            const TSharedPtr<FJsonValue>* BeforeValue = Before.Find(Key);
            const TSharedPtr<FJsonValue>* AfterValue = After.Find(Key);
            if (BeforeValue && AfterValue && FCortexUMGLiveWidgetOps::LeavesEqual(*BeforeValue, *AfterValue))
            {
                continue;
            }
            ++DifferingEntries;
            if (Differences.Num() >= MaxReportedDifferences)
            {
                bDifferencesTruncated = true;
                continue;
            }
            TSharedPtr<FJsonObject> Difference = MakeShared<FJsonObject>();
            Difference->SetStringField(TEXT("key"), Key);
            if (BeforeValue)
            {
                Difference->SetField(TEXT("before"), *BeforeValue);
            }
            if (AfterValue)
            {
                Difference->SetField(TEXT("after"), *AfterValue);
            }
            Differences.Add(MakeShared<FJsonValueObject>(Difference));
        }
    }

    // Instances without a partner count wholly as differing entries and are named in their own lists.
    TArray<TSharedPtr<FJsonValue>> AddedInstances;
    TArray<TSharedPtr<FJsonValue>> RemovedInstances;
    for (int32 Index = PairedCount; Index < Live.Instances.Num(); ++Index)
    {
        const TSharedPtr<FJsonValue> Summary = InstanceSummary(Index, Live.Instances[Index]);
        const int32 EntryCount = static_cast<int32>(Summary->AsObject()->GetNumberField(TEXT("entry_count")));
        TotalEntries += EntryCount;
        DifferingEntries += EntryCount;
        AddedInstances.Add(Summary);
    }
    for (int32 Index = PairedCount; Index < SnapshotInstances->Num(); ++Index)
    {
        const TSharedPtr<FJsonValue> Summary = InstanceSummary(Index, (*SnapshotInstances)[Index]);
        const int32 EntryCount = static_cast<int32>(Summary->AsObject()->GetNumberField(TEXT("entry_count")));
        TotalEntries += EntryCount;
        DifferingEntries += EntryCount;
        RemovedInstances.Add(Summary);
    }

    const bool bComplete = !bSnapshotTruncated && !Live.bTruncated;
    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("label"), Label);
    Data->SetNumberField(TEXT("total_entries"), TotalEntries);
    Data->SetNumberField(TEXT("differing_entries"), DifferingEntries);
    Data->SetBoolField(TEXT("identical"), bComplete && DifferingEntries == 0 && AddedInstances.IsEmpty() && RemovedInstances.IsEmpty());
    Data->SetBoolField(TEXT("complete"), bComplete);
    Data->SetStringField(TEXT("summary"), FString::Printf(TEXT("%d of %d entries differ"), DifferingEntries, TotalEntries));
    Data->SetArrayField(TEXT("differences"), Differences);
    Data->SetBoolField(TEXT("differences_truncated"), bDifferencesTruncated);
    Data->SetArrayField(TEXT("added_instances"), AddedInstances);
    Data->SetArrayField(TEXT("removed_instances"), RemovedInstances);
    return FCortexCommandRouter::Success(Data);
}

// -------------------------------------------------------------------------------------------------
// Live screen tree, stable refs and hit-tested input (umg.get_live_tree / find_live / act).
// -------------------------------------------------------------------------------------------------

namespace
{
constexpr int32 LiveFindDefaultLimit = 100;
constexpr int32 LiveFindMaximumLimit = 200;
constexpr int32 LiveMaximumPlayerIndex = 255;
constexpr int32 LiveMaximumTreeDepth = 64;
constexpr int32 LiveMaximumTreeNodes = 5000;
constexpr double LiveDefaultScrollAmount = 1.0;
constexpr float LiveReleaseDelaySeconds = 0.001f;

void LiveShutdown();

/** One viewport-managed UUserWidget root with its declared slot ZOrder and effective layer. */
struct FLiveRootEntry
{
    UUserWidget* Widget = nullptr;
    int32 ZOrder = 0;
    int32 Layer = 0;
};

struct FLiveViewportContext
{
    UWorld* World = nullptr;
    ULocalPlayer* LocalPlayer = nullptr;
    UGameViewportClient* ViewportClient = nullptr;
    FSceneViewport* SceneViewport = nullptr;
    TSharedPtr<SWidget> ViewportWidget;
    TSharedPtr<SWindow> Window;
    FIntPoint ViewportSize = FIntPoint::ZeroValue;
};

struct FLiveWidgetRefRegistry
{
    TMap<FString, TWeakObjectPtr<UWidget>> ByRef;
    TMap<TWeakObjectPtr<UWidget>, FString> ByWidget;
    uint64 NextCounter = 1;
    TWeakObjectPtr<UWorld> World;
};

enum class ELiveActAction : uint8
{
    Click,
    DoubleClick,
    RightClick,
    Type,
    Scroll,
    Focus,
    ReleaseHeld
};

struct FLiveActRequest
{
    ELiveActAction Action = ELiveActAction::Click;
    FString ActionName;
    FString Ref;
    FString Text;
    float ScrollAmount = static_cast<float>(LiveDefaultScrollAmount);
    bool bDryRun = false;
    bool bIncludeHitPath = false;
    int32 PlayerIndex = 0;
};

struct FLiveActTargetContext
{
    FLiveViewportContext Viewport;
    UWidget* Widget = nullptr;
    TSharedPtr<SWidget> SlateWidget;
    FGeometry Geometry;
    FVector2D ScreenCenter = FVector2D::ZeroVector;
    FVector2D ViewportPixel = FVector2D::ZeroVector;
    int32 UserIndex = 0;
    FWidgetPath HitPath;
    TArray<UWidget*> Population;
    TMap<UWidget*, UWidget*> Parents;
    TMap<const SWidget*, UWidget*> SlateMap;
    FString RefusalReason;
    FString RefusalDetail;
    TSharedPtr<FJsonObject> RefusedBy;
    TSharedPtr<FJsonObject> Handler;
};

struct FPendingLiveAct
{
    FDeferredResponseCallback Callback;
    FString Action;
    FVector2D ScreenPosition = FVector2D::ZeroVector;
    FKey Button;
    bool bPressHandled = false;
    TSharedPtr<FJsonObject> Data;
    bool bCancelled = false;
    bool bDoubleClick = false;
    int32 Stage = 0;
    FWeakWidgetPath HitPath;
    TWeakObjectPtr<UWidget> Widget;
};

struct FLiveActInputState
{
    TSharedPtr<FSlateVirtualUserHandle> VirtualUser;
    TSet<FKey> HeldButtons;
    FWeakWidgetPath LastHitPath;
    FVector2D LastScreenPosition = FVector2D::ZeroVector;
    FDelegateHandle EndPIEHandle;
    FTSTicker::FDelegateHandle PendingHandle;
    TSharedPtr<FPendingLiveAct> Pending;
};

FLiveWidgetRefRegistry& LiveRefs()
{
    static FLiveWidgetRefRegistry Registry;
    return Registry;
}

FLiveActInputState& LiveInput()
{
    static FLiveActInputState State;
    return State;
}

bool LiveTryGetPlayerIndex(
    const TSharedPtr<FJsonObject>& Params,
    int32& OutPlayerIndex,
    FCortexCommandResult& OutError)
{
    OutPlayerIndex = 0;
    if (!Params.IsValid())
    {
        return true;
    }
    const TSharedPtr<FJsonValue> Value = GetPresentField(Params, TEXT("player"));
    if (!Value.IsValid())
    {
        return true;
    }
    double Number = 0.0;
    if (Value->Type != EJson::Number || !Value->TryGetNumber(Number)
        || !FMath::IsFinite(Number) || Number < 0.0 || Number > LiveMaximumPlayerIndex
        || FMath::FloorToDouble(Number) != Number)
    {
        OutError = InvalidField(FString::Printf(
            TEXT("player must be an integer from 0 to %d"), LiveMaximumPlayerIndex));
        return false;
    }
    OutPlayerIndex = static_cast<int32>(Number);
    return true;
}

bool LiveTryGetBoundedInt(
    const TSharedPtr<FJsonObject>& Params,
    const TCHAR* Field,
    const int32 Minimum,
    const int32 Maximum,
    int32& OutValue,
    FCortexCommandResult& OutError)
{
    if (!Params.IsValid())
    {
        return true;
    }
    const TSharedPtr<FJsonValue> Value = GetPresentField(Params, Field);
    if (!Value.IsValid())
    {
        return true;
    }
    double Number = 0.0;
    if (Value->Type != EJson::Number || !Value->TryGetNumber(Number)
        || !FMath::IsFinite(Number) || FMath::FloorToDouble(Number) != Number
        || Number < static_cast<double>(Minimum) || Number > static_cast<double>(Maximum))
    {
        OutError = InvalidField(FString::Printf(
            TEXT("%s must be an integer from %d to %d"), Field, Minimum, Maximum));
        return false;
    }
    OutValue = static_cast<int32>(Number);
    return true;
}

bool LiveTryGetOptionalBool(
    const TSharedPtr<FJsonObject>& Params,
    const TCHAR* Field,
    bool& InOutValue,
    FCortexCommandResult& OutError)
{
    if (!Params.IsValid())
    {
        return true;
    }
    const TSharedPtr<FJsonValue> Value = GetPresentField(Params, Field);
    if (!Value.IsValid())
    {
        return true;
    }
    bool bValue = false;
    if (Value->Type != EJson::Boolean || !Value->TryGetBool(bValue))
    {
        OutError = InvalidField(FString::Printf(TEXT("%s must be a boolean"), Field));
        return false;
    }
    InOutValue = bValue;
    return true;
}

FLiveWidgetGeometryContext LiveMakeGeometryContext(const FLiveViewportContext& Viewport)
{
	FLiveWidgetGeometryContext Context;
	if (Viewport.SceneViewport != nullptr)
	{
		Context.bHasViewport = true;
		Context.ViewportGeometry = Viewport.SceneViewport->GetCachedGeometry();
		Context.ViewportSize = Viewport.ViewportSize;
	}
	return Context;
}

bool LiveResolveViewport(
    const TSharedPtr<FJsonObject>& Params,
    FLiveViewportContext& OutContext,
    FCortexCommandResult& OutError)
{
    OutContext = FLiveViewportContext();
    UWorld* World = FCortexPIEUtils::GetPIEWorld();
    if (World == nullptr)
    {
        OutError = FCortexPIEUtils::PIENotActiveError();
        return false;
    }
    int32 PlayerIndex = 0;
    if (!LiveTryGetPlayerIndex(Params, PlayerIndex, OutError))
    {
        return false;
    }
    UGameInstance* GameInstance = World->GetGameInstance();
    ULocalPlayer* LocalPlayer = GameInstance != nullptr
        ? GameInstance->GetLocalPlayerByIndex(PlayerIndex) : nullptr;
    if (LocalPlayer == nullptr)
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::ViewportNotFound,
            FString::Printf(TEXT("PIE has no local player with index %d"), PlayerIndex));
        return false;
    }
    UGameViewportClient* ViewportClient = LocalPlayer->ViewportClient.Get();
    FSceneViewport* SceneViewport = ViewportClient != nullptr ? ViewportClient->GetGameViewport() : nullptr;
    TSharedPtr<SWidget> ViewportWidget = ViewportClient != nullptr
        ? ViewportClient->GetGameViewportWidget() : nullptr;
    if (!ViewportWidget.IsValid() && GEditor != nullptr)
    {
        if (const FSceneViewport* PIEViewport = static_cast<const FSceneViewport*>(GEditor->GetPIEViewport()))
        {
            ViewportWidget = PIEViewport->GetViewportWidget().Pin();
        }
    }
    if (ViewportClient == nullptr || SceneViewport == nullptr || !ViewportWidget.IsValid()
        || !FSlateApplication::IsInitialized())
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::ViewportNotFound,
            TEXT("PIE has no laid-out local player viewport for this player"));
        return false;
    }
    const TSharedPtr<SWindow> Window = FSlateApplication::Get().FindWidgetWindow(ViewportWidget.ToSharedRef());
    if (!Window.IsValid())
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::ViewportNotFound,
            TEXT("The PIE viewport is not inside a Slate window yet"));
        return false;
    }
    OutContext.World = World;
    OutContext.LocalPlayer = LocalPlayer;
    OutContext.ViewportClient = ViewportClient;
    OutContext.SceneViewport = SceneViewport;
    OutContext.ViewportWidget = ViewportWidget;
    OutContext.Window = Window;
    OutContext.ViewportSize = SceneViewport->GetSizeXY();
    return true;
}

void LiveClearRefs()
{
    FLiveWidgetRefRegistry& Registry = LiveRefs();
    Registry.ByRef.Empty();
    Registry.ByWidget.Empty();
}

void LiveEnsureRefsForWorld(UWorld* World)
{
    FLiveWidgetRefRegistry& Registry = LiveRefs();
    if (Registry.World.Get() != World)
    {
        LiveClearRefs();
        Registry.World = World;
    }
}

FString LiveEnsureRef(UWidget* Widget, UWorld* World)
{
    if (Widget == nullptr)
    {
        return FString();
    }
    LiveEnsureRefsForWorld(World);
    FLiveWidgetRefRegistry& Registry = LiveRefs();
    const TWeakObjectPtr<UWidget> Key(Widget);
    if (const FString* Existing = Registry.ByWidget.Find(Key))
    {
        return *Existing;
    }
    const FString Ref = FString::Printf(TEXT("uw-%llu"), Registry.NextCounter++);
    Registry.ByRef.Add(Ref, Key);
    Registry.ByWidget.Add(Key, Ref);
    return Ref;
}

void LivePruneRefs()
{
    FLiveWidgetRefRegistry& Registry = LiveRefs();
    for (auto It = Registry.ByRef.CreateIterator(); It; ++It)
    {
        if (!It.Value().IsValid())
        {
            Registry.ByWidget.Remove(It.Value());
            It.RemoveCurrent();
        }
    }
}

FCortexCommandResult LiveStaleRefError()
{
    return FCortexCommandRouter::Error(
        CortexErrorCodes::WidgetRefStale,
        TEXT("Unknown or expired live widget ref. Re-query umg.get_live_tree or umg.find_live and use the new ref."));
}

UWidget* LiveResolveRef(const FString& Ref, UWorld* World, FCortexCommandResult& OutError)
{
    if (Ref.IsEmpty())
    {
        OutError = InvalidField(TEXT("ref is required for this action"));
        return nullptr;
    }
    LiveEnsureRefsForWorld(World);
    FLiveWidgetRefRegistry& Registry = LiveRefs();
    const TWeakObjectPtr<UWidget>* Weak = Registry.ByRef.Find(Ref);
    if (Weak == nullptr)
    {
        OutError = LiveStaleRefError();
        return nullptr;
    }
    UWidget* Widget = Weak->Get();
    if (!IsValid(Widget) || Widget->GetWorld() != World)
    {
        Registry.ByWidget.Remove(*Weak);
        Registry.ByRef.Remove(Ref);
        OutError = LiveStaleRefError();
        return nullptr;
    }
    return Widget;
}

bool LiveIsRenderedVisibility(const UWidget* Widget)
{
	if (Widget == nullptr)
	{
		return false;
	}
	const ESlateVisibility Visibility = Widget->GetVisibility();
	return Visibility != ESlateVisibility::Collapsed && Visibility != ESlateVisibility::Hidden;
}

/**
 * A Collapsed/Hidden ancestor removes the whole subtree from the screen, so the node's own
 * visibility is not enough for geometry, visible_only or a hit-tested act.
 */
bool LiveFindHiddenAncestor(
	const TMap<UWidget*, UWidget*>& Parents,
	UWidget* Widget,
	UWidget*& OutBlocker)
{
	OutBlocker = nullptr;
	for (UWidget* Current = Widget; Current != nullptr;)
	{
		if (!LiveIsRenderedVisibility(Current))
		{
			OutBlocker = Current;
			return true;
		}
		UWidget* const* Parent = Parents.Find(Current);
		Current = Parent != nullptr ? *Parent : nullptr;
	}
	return false;
}

/**
 * Slate truncates a hit path at the first disabled widget, which makes a child of a disabled
 * container unreachable while its own EnabledStateAttribute still reads enabled. Walk to the root
 * so `enabled` and the act refusal describe the effective state.
 */
bool LiveFindDisabledAncestor(
	const TMap<UWidget*, UWidget*>& Parents,
	UWidget* Widget,
	UWidget*& OutBlocker)
{
	OutBlocker = nullptr;
	for (UWidget* Current = Widget; Current != nullptr;)
	{
		if (!Current->GetIsEnabled())
		{
			OutBlocker = Current;
			return true;
		}
		UWidget* const* Parent = Parents.Find(Current);
		Current = Parent != nullptr ? *Parent : nullptr;
	}
	return false;
}

void LiveCollectRoots(UWorld* World, ULocalPlayer* Player, TArray<FLiveRootEntry>& OutRoots)
{
    OutRoots.Reset();
    if (World == nullptr)
    {
        return;
    }
    UGameViewportSubsystem* Subsystem = UGameViewportSubsystem::Get();
    for (TObjectIterator<UUserWidget> It; It; ++It)
    {
        UUserWidget* Widget = *It;
        if (!IsValid(Widget) || Widget->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject)
            || Widget->GetWorld() != World || !Widget->IsInViewport())
        {
            continue;
        }
        ULocalPlayer* OwningPlayer = Widget->GetOwningLocalPlayer();
        if (OwningPlayer != nullptr && Player != nullptr && OwningPlayer != Player)
        {
            continue;
        }
        FLiveRootEntry Entry;
        Entry.Widget = Widget;
        if (Subsystem != nullptr && Subsystem->IsWidgetAdded(Widget))
        {
            Entry.ZOrder = Subsystem->GetWidgetSlot(Widget).ZOrder;
        }
        // GameViewportSubsystem::AddToScreen adds 10 to a shared-slot widget; AddToPlayerScreen does not.
        Entry.Layer = Entry.ZOrder + (OwningPlayer == nullptr ? 10 : 0);
        OutRoots.Add(Entry);
    }
    OutRoots.Sort([](const FLiveRootEntry& A, const FLiveRootEntry& B)
    {
        if (A.Layer != B.Layer)
        {
            return A.Layer < B.Layer;
        }
        const int32 NumberA = A.Widget != nullptr ? A.Widget->GetFName().GetNumber() : 0;
        const int32 NumberB = B.Widget != nullptr ? B.Widget->GetFName().GetNumber() : 0;
        if (NumberA != NumberB)
        {
            return NumberA < NumberB;
        }
        return A.Widget != nullptr && B.Widget != nullptr
            && A.Widget->GetName().Compare(B.Widget->GetName(), ESearchCase::CaseSensitive) < 0;
    });
}

/**
 * Direct children only: panel children plus a UserWidget's own tree root. UWidgetTree::GetChildWidgets
 * is a descendant walk, and a UserWidget's named-slot bindings are also re-parented into their
 * UNamedSlot at runtime, so walking bindings here would emit the content twice and record the
 * UserWidget (instead of the slot's container) as its parent.
 */
void LiveDirectChildren(UWidget* Widget, TArray<UWidget*>& OutChildren)
{
	OutChildren.Reset();
	if (Widget == nullptr)
	{
		return;
	}
	if (UPanelWidget* Panel = Cast<UPanelWidget>(Widget))
	{
		for (int32 Index = 0; Index < Panel->GetChildrenCount(); ++Index)
		{
			if (UWidget* Child = Panel->GetChildAt(Index))
			{
				OutChildren.AddUnique(Child);
			}
		}
	}
	if (UUserWidget* UserWidget = Cast<UUserWidget>(Widget))
	{
		if (UserWidget->WidgetTree != nullptr && UserWidget->WidgetTree->RootWidget != nullptr)
		{
			OutChildren.AddUnique(UserWidget->WidgetTree->RootWidget);
		}
	}
}

void LiveCollectWidgetsInRoot(
	UUserWidget* Root,
	TArray<UWidget*>& OutWidgets,
	TMap<UWidget*, UWidget*>* OutParents)
{
	if (Root == nullptr)
	{
		return;
	}
	TSet<UWidget*> Seen;
	TFunction<void(UWidget*, UWidget*)> Visit;
	Visit = [&Seen, &OutWidgets, OutParents, &Visit](UWidget* Widget, UWidget* Parent)
	{
		if (Widget == nullptr || Seen.Contains(Widget))
		{
			return;
		}
		Seen.Add(Widget);
		OutWidgets.Add(Widget);
		if (OutParents != nullptr)
		{
			OutParents->Add(Widget, Parent);
		}
		TArray<UWidget*> Children;
		LiveDirectChildren(Widget, Children);
		for (UWidget* Child : Children)
		{
			Visit(Child, Widget);
		}
	};
	Visit(Root, nullptr);
}

void LiveCollectPopulation(
	UWorld* World,
	ULocalPlayer* Player,
	TArray<FLiveRootEntry>& OutRoots,
	TArray<UWidget*>& OutWidgets,
	TMap<UWidget*, UWidget*>* OutParents = nullptr)
{
	LiveCollectRoots(World, Player, OutRoots);
	OutWidgets.Reset();
	if (OutParents != nullptr)
	{
		OutParents->Reset();
	}
	for (const FLiveRootEntry& Root : OutRoots)
	{
		LiveCollectWidgetsInRoot(Root.Widget, OutWidgets, OutParents);
	}
}

void LiveBuildSlateMap(const TArray<UWidget*>& Widgets, TMap<const SWidget*, UWidget*>& OutMap)
{
    for (UWidget* Widget : Widgets)
    {
        if (Widget == nullptr)
        {
            continue;
        }
        const TSharedPtr<SWidget> SlateWidget = Widget->GetCachedWidget();
        if (SlateWidget.IsValid())
        {
            OutMap.Add(SlateWidget.Get(), Widget);
        }
    }
}

void LiveCollectFocusedWidgets(const TArray<UWidget*>& Widgets, TSet<UWidget*>& OutFocused)
{
    if (!FSlateApplication::IsInitialized())
    {
        return;
    }
    TMap<const SWidget*, UWidget*> SlateMap;
    LiveBuildSlateMap(Widgets, SlateMap);
    FSlateApplication::Get().ForEachUser([&OutFocused, &SlateMap](FSlateUser& User)
    {
        const FWidgetPath Path = User.GetWeakFocusPath().ToWidgetPath(
            FWeakWidgetPath::EInterruptedPathHandling::Truncate, nullptr, EVisibility::All);
        for (int32 Index = Path.Widgets.Num() - 1; Index >= 0; --Index)
        {
            if (UWidget* const* Found = SlateMap.Find(&Path.Widgets[Index].Widget.Get()))
            {
                OutFocused.Add(*Found);
                break;
            }
        }
    }, /*bIncludeVirtualUsers=*/true);
}

UWidget* LiveResolveFocusedWidget(const int32 UserIndex, const TArray<UWidget*>& Widgets)
{
    if (!FSlateApplication::IsInitialized())
    {
        return nullptr;
    }
    const TSharedPtr<FSlateUser> User = FSlateApplication::Get().GetUser(UserIndex);
    if (!User.IsValid())
    {
        return nullptr;
    }
    TMap<const SWidget*, UWidget*> SlateMap;
    LiveBuildSlateMap(Widgets, SlateMap);
    const FWidgetPath Path = User->GetWeakFocusPath().ToWidgetPath(
        FWeakWidgetPath::EInterruptedPathHandling::Truncate, nullptr, EVisibility::All);
    for (int32 Index = Path.Widgets.Num() - 1; Index >= 0; --Index)
    {
        if (UWidget* const* Found = SlateMap.Find(&Path.Widgets[Index].Widget.Get()))
        {
            return *Found;
        }
    }
    return nullptr;
}


TSharedPtr<FJsonObject> LiveWidgetIdentityJson(const UWidget* Widget)
{
    TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
    Json->SetStringField(TEXT("name"), Widget != nullptr ? Widget->GetName() : FString());
    Json->SetStringField(TEXT("class"), Widget != nullptr && Widget->GetClass() != nullptr
        ? Widget->GetClass()->GetName() : FString());
    const TSharedPtr<SWidget> SlateWidget = Widget != nullptr ? Widget->GetCachedWidget() : nullptr;
    Json->SetStringField(TEXT("slate_type"), SlateWidget.IsValid() ? SlateWidget->GetTypeAsString() : FString());
    return Json;
}

struct FLiveTreeCountState
{
    bool bIncludeHidden = false;
    int32 Count = 0;
};

void LiveCountNode(UWidget* Widget, const bool bParentRendered, FLiveTreeCountState& State)
{
	if (Widget == nullptr)
	{
		return;
	}
	const bool bRendered = bParentRendered && LiveIsRenderedVisibility(Widget);
	if (!State.bIncludeHidden && !bRendered)
	{
		return;
	}
	++State.Count;
	TArray<UWidget*> Children;
	LiveDirectChildren(Widget, Children);
	for (UWidget* Child : Children)
	{
		LiveCountNode(Child, bRendered, State);
	}
}

TSharedPtr<FJsonObject> LiveBuildNodeJson(
	const FLiveWidgetGeometryContext& GeometryContext,
	UWorld* World,
	UWidget* Widget,
	const int32 Level,
	const bool bIncludeHidden,
	const bool bParentRendered,
	const bool bParentEnabled,
	const int32 Depth,
	const int32 MaxNodes,
	const TSet<UWidget*>& Focused,
	int32& InOutReturned,
	bool& bOutDepthCut,
	bool& bOutMaxCut)
{
	if (Widget == nullptr || InOutReturned >= MaxNodes)
	{
		bOutMaxCut = true;
		return nullptr;
	}
	const bool bRendered = bParentRendered && LiveIsRenderedVisibility(Widget);
	if (!bIncludeHidden && !bRendered)
	{
		return nullptr;
	}
	const bool bEnabled = bParentEnabled && Widget->GetIsEnabled();
	++InOutReturned;

	TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetStringField(TEXT("name"), Widget->GetName());
	Json->SetStringField(TEXT("class"), Widget->GetClass() != nullptr ? Widget->GetClass()->GetName() : FString());
	Json->SetStringField(TEXT("visibility"), VisibilityName(Widget->GetVisibility()));
	const TSharedPtr<SWidget> SlateWidget = Widget->GetCachedWidget();
	Json->SetBoolField(TEXT("enabled"), bEnabled);
	Json->SetBoolField(TEXT("focusable"), SlateWidget.IsValid() ? SlateWidget->SupportsKeyboardFocus() : false);
	Json->SetBoolField(TEXT("focused"), Focused.Contains(Widget));
	Json->SetObjectField(TEXT("geometry"), BuildGeometryJson(Widget, GeometryContext));
	FText Text;
	if (TryGetWidgetText(Widget, Text))
	{
		Json->SetStringField(TEXT("text"), Text.ToString());
	}
	if (World != nullptr)
	{
		Json->SetStringField(TEXT("ref"), LiveEnsureRef(Widget, World));
	}

	TArray<UWidget*> Children;
	LiveDirectChildren(Widget, Children);
	if (!bIncludeHidden)
	{
		Children.RemoveAll([bRendered](UWidget* Child)
		{
			return !(bRendered && LiveIsRenderedVisibility(Child));
		});
	}
	if (!Children.IsEmpty())
	{
		Json->SetNumberField(TEXT("child_count"), Children.Num());
	}

	if (Depth >= 0 && Level >= Depth)
	{
		bOutDepthCut = true;
		Json->SetBoolField(TEXT("incomplete"), true);
		return Json;
	}

	TArray<TSharedPtr<FJsonValue>> ChildrenJson;
	for (UWidget* Child : Children)
	{
		if (InOutReturned >= MaxNodes)
		{
			bOutMaxCut = true;
			Json->SetBoolField(TEXT("incomplete"), true);
			break;
		}
		const TSharedPtr<FJsonObject> ChildJson = LiveBuildNodeJson(
			GeometryContext, World, Child, Level + 1, bIncludeHidden, bRendered, bEnabled,
			Depth, MaxNodes, Focused, InOutReturned, bOutDepthCut, bOutMaxCut);
		if (ChildJson.IsValid())
		{
			ChildrenJson.Add(MakeShared<FJsonValueObject>(ChildJson));
		}
	}
	if (!ChildrenJson.IsEmpty())
	{
		Json->SetArrayField(TEXT("children"), ChildrenJson);
	}
	return Json;
}

TSharedPtr<FJsonObject> LiveBuildFindMatchJson(
	const FLiveWidgetGeometryContext& GeometryContext,
	UWorld* World,
	UWidget* Widget,
	const TArray<FString>& Path,
	const bool bEnabled,
	const TSet<UWidget*>& Focused)
{
	TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
	if (World != nullptr)
	{
		Json->SetStringField(TEXT("ref"), LiveEnsureRef(Widget, World));
	}
	Json->SetStringField(TEXT("name"), Widget->GetName());
	Json->SetStringField(TEXT("class"), Widget->GetClass() != nullptr ? Widget->GetClass()->GetName() : FString());
	TArray<TSharedPtr<FJsonValue>> PathJson;
	for (const FString& Segment : Path)
	{
		PathJson.Add(MakeShared<FJsonValueString>(Segment));
	}
	Json->SetArrayField(TEXT("path"), PathJson);
	Json->SetStringField(TEXT("visibility"), VisibilityName(Widget->GetVisibility()));
	Json->SetBoolField(TEXT("enabled"), bEnabled);
	Json->SetBoolField(TEXT("focused"), Focused.Contains(Widget));
	Json->SetObjectField(TEXT("geometry"), BuildGeometryJson(Widget, GeometryContext));
	FText Text;
	if (TryGetWidgetText(Widget, Text))
	{
		Json->SetStringField(TEXT("text"), Text.ToString());
	}
	return Json;
}

TArray<TSharedPtr<FJsonValue>> LiveHitPathArray(
    const FWidgetPath& Path,
    const TMap<const SWidget*, UWidget*>& SlateMap)
{
    TArray<TSharedPtr<FJsonValue>> Entries;
    Entries.Reserve(Path.Widgets.Num());
    for (int32 Index = 0; Index < Path.Widgets.Num(); ++Index)
    {
        const SWidget* SlateWidget = &Path.Widgets[Index].Widget.Get();
        TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
        if (UWidget* const* Found = SlateMap.Find(SlateWidget))
        {
            Entry->SetStringField(TEXT("name"), (*Found)->GetName());
            Entry->SetStringField(TEXT("class"), (*Found)->GetClass() != nullptr
                ? (*Found)->GetClass()->GetName() : FString());
        }
        else
        {
            Entry->SetField(TEXT("name"), MakeShared<FJsonValueNull>());
            Entry->SetField(TEXT("class"), MakeShared<FJsonValueNull>());
        }
        Entry->SetStringField(TEXT("slate_type"), Path.Widgets[Index].Widget->GetTypeAsString());
        Entries.Add(MakeShared<FJsonValueObject>(Entry));
    }
    return Entries;
}

TSharedPtr<FJsonObject> LiveDeepestWidgetOnPath(
    const FWidgetPath& Path,
    const TMap<const SWidget*, UWidget*>& SlateMap)
{
    for (int32 Index = Path.Widgets.Num() - 1; Index >= 0; --Index)
    {
        if (UWidget* const* Found = SlateMap.Find(&Path.Widgets[Index].Widget.Get()))
        {
            return LiveWidgetIdentityJson(*Found);
        }
    }
    return nullptr;
}

bool LivePathContainsWidget(const FWidgetPath& Path, const SWidget* Widget)
{
    if (!Path.IsValid() || Widget == nullptr)
    {
        return false;
    }
    for (int32 Index = 0; Index < Path.Widgets.Num(); ++Index)
    {
        if (&Path.Widgets[Index].Widget.Get() == Widget)
        {
            return true;
        }
    }
    return false;
}
}
namespace
{
void LiveShutdown();

void LiveHandleEndPIE(bool bIsSimulating)
{
    (void)bIsSimulating;
    FLiveActInputState& Input = LiveInput();
    if (Input.PendingHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(Input.PendingHandle);
        Input.PendingHandle.Reset();
    }
    if (Input.Pending.IsValid() && !Input.Pending->bCancelled)
    {
        Input.Pending->bCancelled = true;
        if (Input.Pending->Callback)
        {
            Input.Pending->Callback(FCortexCommandRouter::Error(
                CortexErrorCodes::PIETerminated,
                TEXT("PIE terminated before umg.act could release the pressed pointer")));
        }
    }
    Input.Pending.Reset();
    Input.HeldButtons.Empty();
    Input.LastHitPath = FWeakWidgetPath();
    Input.LastScreenPosition = FVector2D::ZeroVector;
    Input.VirtualUser.Reset();
    LiveClearRefs();
}

void LiveShutdown()
{
    FLiveActInputState& Input = LiveInput();
    if (Input.PendingHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(Input.PendingHandle);
        Input.PendingHandle.Reset();
    }
    Input.Pending.Reset();
    Input.HeldButtons.Empty();
    Input.LastHitPath = FWeakWidgetPath();
    Input.VirtualUser.Reset();
    if (Input.EndPIEHandle.IsValid())
    {
        FEditorDelegates::EndPIE.Remove(Input.EndPIEHandle);
        Input.EndPIEHandle.Reset();
    }
    LiveClearRefs();
}

TSharedPtr<FSlateVirtualUserHandle> LiveEnsureVirtualUser()
{
    if (!FSlateApplication::IsInitialized())
    {
        return nullptr;
    }
    FLiveActInputState& Input = LiveInput();
    if (!Input.EndPIEHandle.IsValid())
    {
        Input.EndPIEHandle = FEditorDelegates::EndPIE.AddStatic(&LiveHandleEndPIE);
    }
    if (!Input.VirtualUser.IsValid())
    {
        FSlateApplication& Slate = FSlateApplication::Get();
        // Probe a private slot range and adopt only an exclusively owned handle; occupied slots are
        // skipped so a UWidgetInteractionComponent or the QA pointer is never hijacked.
        constexpr int32 LiveVirtualUserBase = 512;
        constexpr int32 LiveVirtualUserProbeCount = 1024;
        for (int32 Offset = 0; Offset < LiveVirtualUserProbeCount; ++Offset)
        {
            const TSharedRef<FSlateVirtualUserHandle> Handle =
                Slate.FindOrCreateVirtualUser(LiveVirtualUserBase + Offset);
            if (Handle.IsUnique())
            {
                Input.VirtualUser = Handle;
                break;
            }
        }
    }
    return Input.VirtualUser;
}

FInputDeviceId LiveResolveInputDevice(const int32 UserIndex)
{
    FInputDeviceId DeviceId = INPUTDEVICEID_NONE;
    if (FSlateApplication::IsInitialized())
    {
        if (const TSharedPtr<FSlateUser> User = FSlateApplication::Get().GetUser(UserIndex))
        {
            DeviceId = IPlatformInputDeviceMapper::Get().GetPrimaryInputDeviceForUser(User->GetPlatformUserId());
        }
    }
    if (!DeviceId.IsValid())
    {
        DeviceId = IPlatformInputDeviceMapper::Get().GetDefaultInputDevice();
    }
    return DeviceId;
}

FPointerEvent LiveMakePointerEvent(
    const FVector2D& ScreenPosition,
    const int32 UserIndex,
    const FKey& EffectingButton,
    const TSet<FKey>& PressedButtons,
    const float WheelDelta)
{
    return FPointerEvent(
        LiveResolveInputDevice(UserIndex),
        FSlateApplicationBase::CursorPointerIndex,
        ScreenPosition,
        ScreenPosition,
        PressedButtons,
        EffectingButton,
        WheelDelta,
        FSlateApplication::Get().GetModifierKeys(),
        UserIndex);
}

bool LiveResolveReleasePath(FWidgetPath& OutPath)
{
    if (!FSlateApplication::IsInitialized())
    {
        return false;
    }
    FLiveActInputState& Input = LiveInput();
    if (Input.VirtualUser.IsValid())
    {
        const TSharedPtr<FSlateUser> User = FSlateApplication::Get().GetUser(Input.VirtualUser->GetUserIndex());
        if (User.IsValid() && User->HasCapture(FSlateApplicationBase::CursorPointerIndex))
        {
            const FWidgetPath CaptorPath = User->GetCaptorPath(FSlateApplicationBase::CursorPointerIndex);
            if (CaptorPath.IsValid())
            {
                OutPath = CaptorPath;
                return true;
            }
        }
    }
    if (Input.LastHitPath.IsValid())
    {
        OutPath = Input.LastHitPath.ToWidgetPath();
        return OutPath.IsValid();
    }
    return false;
}

bool LiveReleaseHeldButton(const FKey& Button, const int32 UserIndex, bool& bOutHandled)
{
    bOutHandled = false;
    FLiveActInputState& Input = LiveInput();
    Input.HeldButtons.Remove(Button);
    FWidgetPath ReleasePath;
    if (!LiveResolveReleasePath(ReleasePath) || !FSlateApplication::IsInitialized())
    {
        return false;
    }
    const FPointerEvent Event = LiveMakePointerEvent(
        Input.LastScreenPosition, UserIndex, Button, Input.HeldButtons, 0.0f);
    bOutHandled = FSlateApplication::Get().RoutePointerUpEvent(ReleasePath, Event).IsEventHandled();
    return true;
}

int32 LiveReleaseAllHeld(const int32 UserIndex)
{
    FLiveActInputState& Input = LiveInput();
    const TArray<FKey> Buttons = Input.HeldButtons.Array();
    int32 Released = 0;
    for (const FKey& Button : Buttons)
    {
        bool bHandled = false;
        if (LiveReleaseHeldButton(Button, UserIndex, bHandled))
        {
            ++Released;
        }
    }
    Input.HeldButtons.Empty();
    return Released;
}

void LiveCompletePending(FCortexCommandResult Result)
{
    FLiveActInputState& Input = LiveInput();
    const TSharedPtr<FPendingLiveAct> Pending = Input.Pending;
    Input.Pending.Reset();
    if (Input.PendingHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(Input.PendingHandle);
        Input.PendingHandle.Reset();
    }
    if (Pending.IsValid() && !Pending->bCancelled && Pending->Callback)
    {
        Pending->Callback(MoveTemp(Result));
    }
}

void LiveCancelPendingForInterruption(const int32 Released)
{
    FLiveActInputState& Input = LiveInput();
    const TSharedPtr<FPendingLiveAct> Pending = Input.Pending;
    if (!Pending.IsValid())
    {
        return;
    }
    Pending->bCancelled = true;
    if (Input.PendingHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(Input.PendingHandle);
        Input.PendingHandle.Reset();
    }
    Input.Pending.Reset();
    if (Pending->Callback)
    {
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("action"), Pending->Action);
        Data->SetBoolField(TEXT("refused"), false);
        Data->SetBoolField(TEXT("interrupted"), true);
        Data->SetBoolField(TEXT("handled"), false);
        Data->SetNumberField(TEXT("released"), Released);
        Pending->Callback(FCortexCommandRouter::Success(Data));
    }
}

void LiveCompletePointerAct(
    const TSharedPtr<FPendingLiveAct>& Pending,
    const bool bPressHandled,
    const bool bReleaseHandled)
{
    TSharedPtr<FJsonObject> Data = Pending->Data.IsValid() ? Pending->Data : MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("refused"), false);
    Data->SetBoolField(TEXT("press_handled"), bPressHandled);
    Data->SetBoolField(TEXT("release_handled"), bReleaseHandled);
    Data->SetBoolField(TEXT("handled"), bPressHandled || bReleaseHandled);
    FCortexCommandResult Result;
    Result.bSuccess = true;
    Result.Data = Data;
    LiveCompletePending(MoveTemp(Result));
}

bool LiveParseActAction(const FString& ActionName, ELiveActAction& OutAction)
{
    if (ActionName == TEXT("click"))
    {
        OutAction = ELiveActAction::Click;
        return true;
    }
    if (ActionName == TEXT("double_click"))
    {
        OutAction = ELiveActAction::DoubleClick;
        return true;
    }
    if (ActionName == TEXT("right_click"))
    {
        OutAction = ELiveActAction::RightClick;
        return true;
    }
    if (ActionName == TEXT("type"))
    {
        OutAction = ELiveActAction::Type;
        return true;
    }
    if (ActionName == TEXT("scroll"))
    {
        OutAction = ELiveActAction::Scroll;
        return true;
    }
    if (ActionName == TEXT("focus"))
    {
        OutAction = ELiveActAction::Focus;
        return true;
    }
    if (ActionName == TEXT("release_held"))
    {
        OutAction = ELiveActAction::ReleaseHeld;
        return true;
    }
    return false;
}

bool LiveActIsPointerAction(const ELiveActAction Action)
{
    return Action == ELiveActAction::Click
        || Action == ELiveActAction::DoubleClick
        || Action == ELiveActAction::RightClick;
}

bool LiveParseActRequest(
    const TSharedPtr<FJsonObject>& Params,
    FLiveActRequest& OutRequest,
    FCortexCommandResult& OutError)
{
    if (!Params.IsValid())
    {
        OutError = InvalidField(TEXT("Missing params"));
        return false;
    }
    FString ActionName;
    if (!Params->TryGetStringField(TEXT("action"), ActionName)
        || !LiveParseActAction(ActionName, OutRequest.Action))
    {
        OutError = InvalidField(TEXT("action must be one of: click, double_click, right_click, type, scroll, focus, release_held"));
        return false;
    }
    OutRequest.ActionName = ActionName;

    if (!LiveTryGetPlayerIndex(Params, OutRequest.PlayerIndex, OutError))
    {
        return false;
    }
    if (!LiveTryGetOptionalBool(Params, TEXT("dry_run"), OutRequest.bDryRun, OutError)
        || !LiveTryGetOptionalBool(Params, TEXT("include_hit_path"), OutRequest.bIncludeHitPath, OutError))
    {
        return false;
    }

    const TSharedPtr<FJsonValue> RefValue = GetPresentField(Params, TEXT("ref"));
    if (RefValue.IsValid())
    {
        if (RefValue->Type != EJson::String || RefValue->AsString().IsEmpty())
        {
            OutError = InvalidField(TEXT("ref must be a non-empty string"));
            return false;
        }
        OutRequest.Ref = RefValue->AsString();
    }
    if (OutRequest.Action != ELiveActAction::ReleaseHeld && OutRequest.Ref.IsEmpty())
    {
        OutError = InvalidField(TEXT("ref is required for this action"));
        return false;
    }

    const TSharedPtr<FJsonValue> TextValue = GetPresentField(Params, TEXT("text"));
    if (OutRequest.Action == ELiveActAction::Type)
    {
        if (!TextValue.IsValid() || TextValue->Type != EJson::String || TextValue->AsString().IsEmpty())
        {
            OutError = InvalidField(TEXT("text is required and must be a non-empty string for type"));
            return false;
        }
        OutRequest.Text = TextValue->AsString();
    }
    else if (TextValue.IsValid())
    {
        OutError = InvalidField(TEXT("text is only valid for type"));
        return false;
    }

    const TSharedPtr<FJsonValue> AmountValue = GetPresentField(Params, TEXT("amount"));
    if (OutRequest.Action == ELiveActAction::Scroll)
    {
        if (AmountValue.IsValid())
        {
            double Amount = 0.0;
            if (AmountValue->Type != EJson::Number || !AmountValue->TryGetNumber(Amount)
                || !FMath::IsFinite(Amount) || FMath::IsNearlyZero(Amount)
                || FMath::Abs(Amount) > 100000.0)
            {
                OutError = InvalidField(TEXT("amount must be a finite non-zero number for scroll"));
                return false;
            }
            OutRequest.ScrollAmount = static_cast<float>(Amount);
        }
    }
    else if (AmountValue.IsValid())
    {
        OutError = InvalidField(TEXT("amount is only valid for scroll"));
        return false;
    }
    return true;
}

TSharedPtr<FJsonObject> LiveBuildActEnvelope(
    const FLiveActRequest& Request,
    const FLiveActTargetContext& Context)
{
    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("action"), Request.ActionName);
    Data->SetBoolField(TEXT("dry_run"), Request.bDryRun);
    Data->SetStringField(TEXT("ref"), Request.Ref);
    Data->SetObjectField(TEXT("target"), LiveWidgetIdentityJson(Context.Widget));
    if (Request.bIncludeHitPath && Context.HitPath.IsValid())
    {
        Data->SetArrayField(TEXT("hit_path"), LiveHitPathArray(Context.HitPath, Context.SlateMap));
    }
    return Data;
}

FString LiveDescribeIdentity(const TSharedPtr<FJsonObject>& Identity)
{
    if (!Identity.IsValid())
    {
        return TEXT("an unknown widget");
    }
    FString Name;
    FString SlateType;
    Identity->TryGetStringField(TEXT("name"), Name);
    Identity->TryGetStringField(TEXT("slate_type"), SlateType);
    return !Name.IsEmpty() ? Name : SlateType;
}

void LiveSetRefusal(
    FLiveActTargetContext& Context,
    const FString& Reason,
    const FString& Detail);

FCortexCommandResult LiveBuildRefusal(
    const FLiveActRequest& Request,
    const FLiveActTargetContext& Context)
{
    TSharedPtr<FJsonObject> Data = LiveBuildActEnvelope(Request, Context);
    Data->SetBoolField(TEXT("refused"), true);
    Data->SetStringField(TEXT("refused_reason"), Context.RefusalReason);
    if (!Context.RefusalDetail.IsEmpty())
    {
        Data->SetStringField(TEXT("refused_detail"), Context.RefusalDetail);
    }
    if (Context.RefusedBy.IsValid())
    {
        Data->SetObjectField(TEXT("refused_by"), Context.RefusedBy);
    }
    return FCortexCommandRouter::Success(Data);
}

/** The type/focusability refusals shared by the real action and its dry run. */
bool LiveValidateTypeOrFocus(
    const FLiveActRequest& Request,
    const FLiveActTargetContext& Context,
    FCortexCommandResult& OutRefusal)
{
    if (Request.Action != ELiveActAction::Focus && Request.Action != ELiveActAction::Type)
    {
        return true;
    }
    if (Request.Action == ELiveActAction::Type
        && Cast<UEditableText>(Context.Widget) == nullptr
        && Cast<UEditableTextBox>(Context.Widget) == nullptr)
    {
        FLiveActTargetContext Refused = Context;
        LiveSetRefusal(Refused, TEXT("not_text_entry"), TEXT("type accepts UEditableText or UEditableTextBox targets"));
        OutRefusal = LiveBuildRefusal(Request, Refused);
        return false;
    }
    if (!Context.SlateWidget.IsValid() || !Context.SlateWidget->SupportsKeyboardFocus())
    {
        FLiveActTargetContext Refused = Context;
        LiveSetRefusal(Refused, TEXT("not_focusable"), TEXT("the widget does not support keyboard focus"));
        OutRefusal = LiveBuildRefusal(Request, Refused);
        return false;
    }
    return true;
}

TSharedPtr<FJsonObject> LiveDeepestSlateTypeJson(const FWidgetPath& Path)
{
    if (!Path.IsValid() || Path.Widgets.Num() == 0)
    {
        return nullptr;
    }
    TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
    Json->SetField(TEXT("name"), MakeShared<FJsonValueNull>());
    Json->SetField(TEXT("class"), MakeShared<FJsonValueNull>());
    Json->SetStringField(TEXT("slate_type"), Path.Widgets[Path.Widgets.Num() - 1].Widget->GetTypeAsString());
    return Json;
}

bool LivePrepareActTarget(
    const FLiveActRequest& Request,
    FLiveActTargetContext& OutContext,
    FCortexCommandResult& OutError)
{
    const TSharedPtr<FJsonObject> ViewportParams = MakeShared<FJsonObject>();
    ViewportParams->SetNumberField(TEXT("player"), Request.PlayerIndex);
    if (!LiveResolveViewport(ViewportParams, OutContext.Viewport, OutError))
    {
        return false;
    }
    const TSharedPtr<FSlateVirtualUserHandle> VirtualUser = LiveEnsureVirtualUser();
    if (!VirtualUser.IsValid())
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::EditorNotAvailable,
            TEXT("SlateApplication is not initialized"));
        return false;
    }
    OutContext.UserIndex = VirtualUser->GetUserIndex();

    UWidget* Widget = LiveResolveRef(Request.Ref, OutContext.Viewport.World, OutError);
    if (Widget == nullptr)
    {
        return false;
    }
    OutContext.Widget = Widget;

    TArray<FLiveRootEntry> Roots;
    LiveCollectPopulation(
        OutContext.Viewport.World, OutContext.Viewport.LocalPlayer, Roots,
        OutContext.Population, &OutContext.Parents);
    LiveBuildSlateMap(OutContext.Population, OutContext.SlateMap);

    if (!OutContext.Population.Contains(Widget))
    {
        OutContext.RefusalReason = TEXT("not_in_viewport");
        OutContext.RefusalDetail = TEXT("the widget is not under the selected player's viewport roots");
        return true;
    }

    // Ancestor Collapsed/Hidden and disabled containers remove the subtree from the screen and from
    // Slate's hit path. Refuse with the actual blocker instead of reporting an occluding parent.
    UWidget* HiddenBlocker = nullptr;
    if (LiveFindHiddenAncestor(OutContext.Parents, Widget, HiddenBlocker))
    {
        OutContext.RefusalReason = TEXT("hidden");
        OutContext.RefusedBy = LiveWidgetIdentityJson(HiddenBlocker);
        OutContext.RefusalDetail = FString::Printf(
            TEXT("hidden by %s (visibility %s)"),
            *LiveDescribeIdentity(OutContext.RefusedBy),
            *VisibilityName(HiddenBlocker->GetVisibility()));
        return true;
    }
    UWidget* DisabledBlocker = nullptr;
    if (LiveFindDisabledAncestor(OutContext.Parents, Widget, DisabledBlocker))
    {
        OutContext.RefusalReason = TEXT("disabled");
        OutContext.RefusedBy = LiveWidgetIdentityJson(DisabledBlocker);
        OutContext.RefusalDetail = FString::Printf(
            TEXT("disabled by %s"), *LiveDescribeIdentity(OutContext.RefusedBy));
        return true;
    }

    OutContext.SlateWidget = Widget->GetCachedWidget();
    if (!OutContext.SlateWidget.IsValid())
    {
        OutContext.RefusalReason = TEXT("not_built");
        OutContext.RefusalDetail = TEXT("the widget has no built Slate widget");
        return true;
    }
    const EVisibility Visibility = OutContext.SlateWidget->GetVisibility();
    if (Visibility == EVisibility::Collapsed || Visibility == EVisibility::Hidden
        || Visibility == EVisibility::HitTestInvisible)
    {
        OutContext.RefusalReason = TEXT("not_hit_test_visible");
        OutContext.RefusalDetail = FString::Printf(
            TEXT("visibility is %s"), *VisibilityName(Widget->GetVisibility()));
        return true;
    }
    if (!OutContext.SlateWidget->IsEnabled())
    {
        OutContext.RefusalReason = TEXT("disabled");
        OutContext.RefusalDetail = TEXT("the widget is effectively disabled");
        return true;
    }
    OutContext.Geometry = Widget->GetCachedGeometry();
    const FVector2D AbsoluteSize = OutContext.Geometry.GetAbsoluteSize();
    if (AbsoluteSize.X <= 0.0 || AbsoluteSize.Y <= 0.0
        || FMath::IsNearlyZero(OutContext.Geometry.GetAccumulatedRenderTransform().GetMatrix().Determinant()))
    {
        OutContext.RefusalReason = TEXT("zero_size");
        OutContext.RefusalDetail = TEXT("the widget has zero or degenerate geometry");
        return true;
    }

    OutContext.ScreenCenter = OutContext.Geometry.GetAbsolutePositionAtCoordinates(FVector2D(0.5, 0.5));
    const FGeometry& ViewportGeometry = OutContext.Viewport.SceneViewport->GetCachedGeometry();
    const FVector2D ViewportLocalSize = ViewportGeometry.GetLocalSize();
    const FVector2D LocalPosition = ViewportGeometry.AbsoluteToLocal(OutContext.ScreenCenter);
    if (ViewportLocalSize.X <= 0.0 || ViewportLocalSize.Y <= 0.0
        || OutContext.Viewport.ViewportSize.X <= 0 || OutContext.Viewport.ViewportSize.Y <= 0
        || LocalPosition.X < 0.0 || LocalPosition.Y < 0.0
        || LocalPosition.X > ViewportLocalSize.X || LocalPosition.Y > ViewportLocalSize.Y)
    {
        OutContext.RefusalReason = TEXT("offscreen");
        OutContext.RefusalDetail = TEXT("the widget center is outside the PIE viewport");
        return true;
    }
    OutContext.ViewportPixel = LocalPosition
        * (FVector2D(OutContext.Viewport.ViewportSize.X, OutContext.Viewport.ViewportSize.Y) / ViewportLocalSize);
    if (OutContext.ViewportPixel.X < 0.0 || OutContext.ViewportPixel.Y < 0.0
        || OutContext.ViewportPixel.X >= OutContext.Viewport.ViewportSize.X
        || OutContext.ViewportPixel.Y >= OutContext.Viewport.ViewportSize.Y)
    {
        OutContext.RefusalReason = TEXT("offscreen");
        OutContext.RefusalDetail = TEXT("the widget center is outside the PIE viewport pixels");
        return true;
    }

    TArray<FWidgetAndPointer> ArrangedWidgets = OutContext.Viewport.Window->GetHittestGrid().GetBubblePath(
        OutContext.ScreenCenter, /*CursorRadius=*/0.0f, /*bIgnoreEnabledStatus=*/false, OutContext.UserIndex);
    OutContext.HitPath = FWidgetPath(ArrangedWidgets);
    if (!OutContext.HitPath.IsValid()
        || !LivePathContainsWidget(OutContext.HitPath, OutContext.Viewport.ViewportWidget.Get()))
    {
        OutContext.RefusalReason = TEXT("not_in_viewport");
        OutContext.RefusalDetail = TEXT("the hit test does not reach the PIE viewport");
        return true;
    }
    if (!LivePathContainsWidget(OutContext.HitPath, OutContext.SlateWidget.Get()))
    {
        OutContext.RefusalReason = TEXT("occluded");
        OutContext.RefusedBy = LiveDeepestWidgetOnPath(OutContext.HitPath, OutContext.SlateMap);
        if (!OutContext.RefusedBy.IsValid())
        {
            OutContext.RefusedBy = LiveDeepestSlateTypeJson(OutContext.HitPath);
        }
        OutContext.RefusalDetail = FString::Printf(
            TEXT("occluded by %s"), *LiveDescribeIdentity(OutContext.RefusedBy));
        return true;
    }

    OutContext.Handler = LiveDeepestWidgetOnPath(OutContext.HitPath, OutContext.SlateMap);
    if (!OutContext.Handler.IsValid())
    {
        OutContext.Handler = LiveDeepestSlateTypeJson(OutContext.HitPath);
    }
    return true;
}

void LiveSetRefusal(
    FLiveActTargetContext& Context,
    const FString& Reason,
    const FString& Detail)
{
    Context.RefusalReason = Reason;
    Context.RefusalDetail = Detail;
}

bool LiveFocusTarget(const FLiveActTargetContext& Context)
{
    if (!FSlateApplication::IsInitialized() || !Context.SlateWidget.IsValid())
    {
        return false;
    }
    const TSharedPtr<FSlateUser> User = FSlateApplication::Get().GetUser(Context.UserIndex);
    if (!User.IsValid())
    {
        return false;
    }
    // A repeated SetFocus on the already-focused widget may report false; the authoritative check
    // is the resulting focus path, never the return value alone.
    User->SetFocus(Context.SlateWidget.ToSharedRef(), EFocusCause::SetDirectly);
    return LiveResolveFocusedWidget(Context.UserIndex, Context.Population) == Context.Widget;
}

/** The root button CommonUI inserts into a CommonButtonBase's tree is the part of it that takes clicks. */
const UWidget* LiveCommonButtonRoot(const UWidget* Widget)
{
    const UClass* ButtonBase = FindObject<UClass>(nullptr, TEXT("/Script/CommonUI.CommonButtonBase"));
    const UUserWidget* Button = Cast<UUserWidget>(Widget);
    if (ButtonBase == nullptr || Button == nullptr || !Button->IsA(ButtonBase) || Button->WidgetTree == nullptr)
    {
        return nullptr;
    }
    return Button->WidgetTree->RootWidget;
}

/**
 * Index of the last hit-path widget that is still part of the target: its Slate widget, then the Slate
 * widgets below it that no other UMG widget owns (SCommonButton inside a CommonUI button's SBox).
 * Every UWidget counts as an owner, not only the addressable tree, so list and entry box entries stay out.
 */
int32 LiveLastTargetIndex(const FLiveActTargetContext& Context, const int32 TargetIndex)
{
    const UWidget* ButtonRoot = LiveCommonButtonRoot(Context.Widget);
    TSet<const SWidget*> OtherWidgets;
    for (TObjectIterator<UWidget> It; It; ++It)
    {
        if (*It == Context.Widget || *It == ButtonRoot)
        {
            continue;
        }
        if (const TSharedPtr<SWidget> SlateWidget = It->GetCachedWidget())
        {
            OtherWidgets.Add(SlateWidget.Get());
        }
    }
    int32 Index = TargetIndex;
    while (Index + 1 < Context.HitPath.Widgets.Num()
        && !OtherWidgets.Contains(&Context.HitPath.Widgets[Index + 1].Widget.Get()))
    {
        ++Index;
    }
    return Index;
}

/**
 * The hit path truncated below the target's own widgets, preserving the per-level pointer positions.
 * Pointer events are delivered to the chosen widget and bubble through its ancestors; a deeper child
 * under the same point is not silently made the consumer. Building the path from FWidgetAndPointer keeps
 * FWidgetPath::GetVirtualPointerPosition valid (a bare GetPathDownTo copy has none).
 */
FWidgetPath LiveTargetDispatchPath(const FLiveActTargetContext& Context)
{
    if (!Context.HitPath.IsValid() || !Context.SlateWidget.IsValid())
    {
        return Context.HitPath;
    }
    int32 TargetIndex = INDEX_NONE;
    for (int32 Index = 0; Index < Context.HitPath.Widgets.Num(); ++Index)
    {
        if (&Context.HitPath.Widgets[Index].Widget.Get() == Context.SlateWidget.Get())
        {
            TargetIndex = Index;
            break;
        }
    }
    if (TargetIndex == INDEX_NONE)
    {
        return Context.HitPath;
    }
    const int32 LastIndex = LiveLastTargetIndex(Context, TargetIndex);
    TArray<FWidgetAndPointer> TargetWidgets;
    TargetWidgets.Reserve(LastIndex + 1);
    for (int32 Index = 0; Index <= LastIndex; ++Index)
    {
        TargetWidgets.Emplace(Context.HitPath.Widgets[Index], Context.HitPath.GetVirtualPointerPosition(Index));
    }
    return FWidgetPath(TargetWidgets);
}

bool LiveDispatchPointerPress(
    const FLiveActTargetContext& Context,
    const FKey& Button)
{
    if (!FSlateApplication::IsInitialized())
    {
        return false;
    }
    FSlateApplication& Slate = FSlateApplication::Get();
    FLiveActInputState& Input = LiveInput();
    const FWidgetPath DispatchPath = LiveTargetDispatchPath(Context);

    const FPointerEvent MoveEvent = LiveMakePointerEvent(
        Context.ScreenCenter, Context.UserIndex, EKeys::Invalid, Input.HeldButtons, 0.0f);
    Slate.RoutePointerMoveEvent(DispatchPath, MoveEvent, /*bIsSynthetic=*/true);
    Input.LastHitPath = FWeakWidgetPath(DispatchPath);
    Input.LastScreenPosition = Context.ScreenCenter;

    Input.HeldButtons.Add(Button);
    const FPointerEvent DownEvent = LiveMakePointerEvent(
        Context.ScreenCenter, Context.UserIndex, Button, Input.HeldButtons, 0.0f);
    return Slate.RoutePointerDownEvent(DispatchPath, DownEvent).IsEventHandled();
}

/**
 * Bubbles a double click from the deepest of the target's own widgets up to the target. A rebuilt target
 * is no longer on the stored path, so it receives the press itself.
 */
FReply LiveDoubleClickTarget(
    const FWidgetPath& Path,
    const UWidget& Target,
    const TSharedRef<SWidget>& TargetSlate,
    const FPointerEvent& Event)
{
    int32 TargetIndex = INDEX_NONE;
    for (int32 Index = 0; Index < Path.Widgets.Num(); ++Index)
    {
        if (Path.Widgets[Index].Widget == TargetSlate)
        {
            TargetIndex = Index;
            break;
        }
    }
    if (TargetIndex == INDEX_NONE)
    {
        return TargetSlate->OnMouseButtonDoubleClick(Target.GetCachedGeometry(), Event);
    }
    FReply Reply = FReply::Unhandled();
    for (int32 Index = Path.Widgets.Num() - 1; Index >= TargetIndex && !Reply.IsEventHandled(); --Index)
    {
        Reply = Path.Widgets[Index].Widget->OnMouseButtonDoubleClick(Path.Widgets[Index].Geometry, Event);
    }
    return Reply;
}

void LiveSchedulePointerCompletion(
    const FLiveActRequest& Request,
    const FLiveActTargetContext& Context,
    const FKey& Button,
    const bool bPressHandled,
    FDeferredResponseCallback DeferredCallback)
{
    TSharedPtr<FPendingLiveAct> Pending = MakeShared<FPendingLiveAct>();
    Pending->Callback = MoveTemp(DeferredCallback);
    Pending->Action = Request.ActionName;
    Pending->ScreenPosition = Context.ScreenCenter;
    Pending->Button = Button;
    Pending->bPressHandled = bPressHandled;
    Pending->Data = LiveBuildActEnvelope(Request, Context);
    if (Context.Handler.IsValid())
    {
        Pending->Data->SetObjectField(TEXT("handler"), Context.Handler);
    }
    Pending->bDoubleClick = Request.Action == ELiveActAction::DoubleClick;
    Pending->HitPath = LiveInput().LastHitPath;
    Pending->Widget = Context.Widget;

    FLiveActInputState& Input = LiveInput();
    Input.Pending = Pending;
    const TWeakPtr<FSlateVirtualUserHandle> WeakUser = Input.VirtualUser;
    Input.PendingHandle = FTSTicker::GetCoreTicker().AddTicker(
        FTickerDelegate::CreateLambda([Pending, WeakUser](float) -> bool
        {
            FLiveActInputState& State = LiveInput();
            if (Pending->bCancelled)
            {
                return false;
            }
            UWorld* World = FCortexPIEUtils::GetPIEWorld();
            const TSharedPtr<FSlateVirtualUserHandle> User = WeakUser.Pin();
            if (World == nullptr || !User.IsValid() || !FSlateApplication::IsInitialized())
            {
                State.PendingHandle.Reset();
                Pending->bCancelled = true;
                if (Pending->Callback)
                {
                    Pending->Callback(FCortexCommandRouter::Error(
                        CortexErrorCodes::PIETerminated,
                        TEXT("PIE terminated before umg.act could release the pressed pointer")));
                }
                State.Pending.Reset();
                return false;
            }
            const int32 UserIndex = User->GetUserIndex();
            bool bReleaseHandled = false;

            if (Pending->bDoubleClick && Pending->Stage == 0)
            {
                bool bFirstReleaseHandled = false;
                LiveReleaseHeldButton(Pending->Button, UserIndex, bFirstReleaseHandled);
                Pending->bPressHandled = Pending->bPressHandled || bFirstReleaseHandled;
                Pending->Stage = 1;
                return true;
            }
            if (Pending->bDoubleClick && Pending->Stage == 1)
            {
                // Route the second press along the exact path the first press hit. The captor path is
                // released by the first up, and a stale captor must never redirect the double click.
                FWidgetPath DoublePath;
                if (Pending->HitPath.IsValid())
                {
                    DoublePath = Pending->HitPath.ToWidgetPath();
                }
                if (DoublePath.IsValid())
                {
                    // Deliver the second press to the target's own widgets. The stored hit path can
                    // outlive a Slate rebuild, and the target is the chosen consumer; the reply is
                    // processed so capture/focus replies still take effect.
                    UWidget* Target = Pending->Widget.Get();
                    const TSharedPtr<SWidget> TargetSlate = Target != nullptr ? Target->GetCachedWidget() : nullptr;
                    if (!TargetSlate.IsValid())
                    {
                        // No press was delivered and no button may stay tracked on this error path.
                        State.PendingHandle.Reset();
                        Pending->bCancelled = true;
                        State.HeldButtons.Remove(Pending->Button);
                        if (Pending->Callback)
                        {
                            Pending->Callback(FCortexCommandRouter::Error(
                                CortexErrorCodes::WidgetRefStale,
                                TEXT("the target Slate widget disappeared before the double click was delivered; re-query the live tree")));
                        }
                        State.Pending.Reset();
                        return false;
                    }
                    State.HeldButtons.Add(Pending->Button);
                    const FPointerEvent Event = LiveMakePointerEvent(
                        Pending->ScreenPosition, UserIndex, Pending->Button, State.HeldButtons, 0.0f);
                    // Deliver once per widget. Falling back to RoutePointerDoubleClickEvent after an
                    // Unhandled direct call ran a side-effecting handler twice.
                    const FReply Reply = LiveDoubleClickTarget(DoublePath, *Target, TargetSlate.ToSharedRef(), Event);
                    FSlateApplication::Get().ProcessReply(DoublePath, Reply, &DoublePath, &Event, UserIndex);
                    Pending->bPressHandled = Pending->bPressHandled || Reply.IsEventHandled();
                }
                Pending->Stage = 2;
                return true;
            }

            LiveReleaseHeldButton(Pending->Button, UserIndex, bReleaseHandled);
            State.PendingHandle.Reset();
            LiveCompletePointerAct(Pending, Pending->bPressHandled, bReleaseHandled);
            return false;
        }),
        LiveReleaseDelaySeconds);
}

FCortexCommandResult LiveRunSyncAct(
    const FLiveActRequest& Request,
    const FLiveActTargetContext& Context)
{
    TSharedPtr<FJsonObject> Data = LiveBuildActEnvelope(Request, Context);

    if (Request.Action == ELiveActAction::Focus || Request.Action == ELiveActAction::Type)
    {
        FCortexCommandResult ValidationRefusal;
        if (!LiveValidateTypeOrFocus(Request, Context, ValidationRefusal))
        {
            return ValidationRefusal;
        }
        if (!LiveFocusTarget(Context))
        {
            FLiveActTargetContext Refused = Context;
            LiveSetRefusal(Refused, TEXT("focus_failed"), TEXT("keyboard focus did not resolve back to the target"));
            return LiveBuildRefusal(Request, Refused);
        }
        if (Request.Action == ELiveActAction::Focus)
        {
            Data->SetBoolField(TEXT("refused"), false);
            Data->SetBoolField(TEXT("handled"), true);
            if (Context.Handler.IsValid())
            {
                Data->SetObjectField(TEXT("handler"), Context.Handler);
            }
            return FCortexCommandRouter::Success(Data);
        }

        int32 Applied = 0;
        for (int32 Index = 0; Index < Request.Text.Len(); ++Index)
        {
            const FCharacterEvent CharEvent(
                Request.Text[Index], FSlateApplication::Get().GetModifierKeys(), Context.UserIndex, false);
            if (!FSlateApplication::Get().ProcessKeyCharEvent(CharEvent))
            {
                break;
            }
            ++Applied;
        }
        Data->SetNumberField(TEXT("text_applied"), Applied);
        Data->SetNumberField(TEXT("text_total"), Request.Text.Len());
        if (Applied == 0)
        {
            FLiveActTargetContext Refused = Context;
            LiveSetRefusal(Refused, TEXT("text_not_consumed"), TEXT("the focused target consumed none of the characters"));
            FCortexCommandResult RefusalResult = LiveBuildRefusal(Request, Refused);
            RefusalResult.Data->SetNumberField(TEXT("text_applied"), 0);
            RefusalResult.Data->SetNumberField(TEXT("text_total"), Request.Text.Len());
            return RefusalResult;
        }
        Data->SetBoolField(TEXT("refused"), false);
        Data->SetBoolField(TEXT("handled"), Applied == Request.Text.Len());
        if (Context.Handler.IsValid())
        {
            Data->SetObjectField(TEXT("handler"), Context.Handler);
        }
        return FCortexCommandRouter::Success(Data);
    }

    if (Request.Action == ELiveActAction::Scroll)
    {
        FSlateApplication& Slate = FSlateApplication::Get();
        FLiveActInputState& Input = LiveInput();
        const FWidgetPath DispatchPath = LiveTargetDispatchPath(Context);
        const FPointerEvent MoveEvent = LiveMakePointerEvent(
            Context.ScreenCenter, Context.UserIndex, EKeys::Invalid, Input.HeldButtons, 0.0f);
        Slate.RoutePointerMoveEvent(DispatchPath, MoveEvent, /*bIsSynthetic=*/true);
        Input.LastHitPath = FWeakWidgetPath(DispatchPath);
        Input.LastScreenPosition = Context.ScreenCenter;
        const FPointerEvent WheelEvent = LiveMakePointerEvent(
            Context.ScreenCenter, Context.UserIndex, EKeys::Invalid, Input.HeldButtons, Request.ScrollAmount);
        const bool bHandled = Slate.RouteMouseWheelOrGestureEvent(DispatchPath, WheelEvent, nullptr).IsEventHandled();
        Data->SetBoolField(TEXT("refused"), false);
        Data->SetBoolField(TEXT("handled"), bHandled);
        if (Context.Handler.IsValid())
        {
            Data->SetObjectField(TEXT("handler"), Context.Handler);
        }
        return FCortexCommandRouter::Success(Data);
    }

    return FCortexCommandRouter::Error(
        CortexErrorCodes::InvalidOperation,
        TEXT("Unsupported umg.act action"));
}

constexpr const TCHAR* LiveEmptyViewportHint = TEXT(
    "Only widgets added to the viewport are searched. For UI on a WidgetComponent pass actor (and component), "
    "and click it with qa.interact_widget.");

/** The roots a read walks: the player's viewport, or the screen of one WidgetComponent. */
struct FLiveSource
{
    UWorld* World = nullptr;
    int32 PlayerIndex = 0;
    TArray<FLiveRootEntry> Roots;
    FLiveWidgetGeometryContext Geometry;
    FIntPoint ViewportSize = FIntPoint::ZeroValue;
    /** Empty for a viewport read. */
    FString Actor;
    FString Component;
    /** False when the component or its actor is hidden. */
    bool bShown = true;

    bool IsComponent() const { return !Component.IsEmpty(); }
    /** act and widget capture reach viewport widgets only, so component widgets get no refs. */
    UWorld* RefWorld() const { return IsComponent() ? nullptr : World; }
};

bool LiveResolveSource(const TSharedPtr<FJsonObject>& Params, FLiveSource& OutSource, FCortexCommandResult& OutError)
{
    const TSharedPtr<FJsonValue> ActorValue = Params.IsValid() ? GetPresentField(Params, TEXT("actor")) : nullptr;
    const TSharedPtr<FJsonValue> ComponentValue = Params.IsValid() ? GetPresentField(Params, TEXT("component")) : nullptr;
    if (!ActorValue.IsValid() && !ComponentValue.IsValid())
    {
        FLiveViewportContext Viewport;
        if (!LiveResolveViewport(Params, Viewport, OutError))
        {
            return false;
        }
        OutSource.World = Viewport.World;
        OutSource.ViewportSize = Viewport.ViewportSize;
        OutSource.Geometry = LiveMakeGeometryContext(Viewport);
        LiveCollectRoots(Viewport.World, Viewport.LocalPlayer, OutSource.Roots);
        return LiveTryGetPlayerIndex(Params, OutSource.PlayerIndex, OutError);
    }

    OutSource.World = FCortexPIEUtils::GetPIEWorld();
    if (OutSource.World == nullptr)
    {
        OutError = FCortexPIEUtils::PIENotActiveError();
        return false;
    }
    if (!LiveTryGetPlayerIndex(Params, OutSource.PlayerIndex, OutError))
    {
        return false;
    }
    if (!ActorValue.IsValid() || ActorValue->Type != EJson::String || ActorValue->AsString().IsEmpty())
    {
        OutError = InvalidField(TEXT("actor must be a non-empty string; component selects one of its WidgetComponents"));
        return false;
    }
    if (ComponentValue.IsValid() && (ComponentValue->Type != EJson::String || ComponentValue->AsString().IsEmpty()))
    {
        OutError = InvalidField(TEXT("component must be a non-empty string"));
        return false;
    }
    AActor* Actor = FCortexEditorUtils::FindActor(OutSource.World, ActorValue->AsString(), OutError);
    if (Actor == nullptr)
    {
        return false;
    }
    UWidgetComponent* Component = Cast<UWidgetComponent>(FCortexEditorUtils::FindComponent(
        Actor, UWidgetComponent::StaticClass(),
        ComponentValue.IsValid() ? ComponentValue->AsString() : FString(), OutError));
    if (Component == nullptr)
    {
        return false;
    }
    FLiveRootEntry Root;
    Root.Widget = Component->GetUserWidgetObject();
    if (Root.Widget == nullptr)
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("WidgetComponent '%s' has no UserWidget"), *Component->GetName()));
        return false;
    }
    OutSource.Roots.Add(Root);
    OutSource.Actor = Actor->GetName();
    OutSource.Component = Component->GetName();
    OutSource.bShown = !Actor->IsHidden() && Component->IsVisible();
    return true;
}

/** Says what was read: the player and viewport size, or the actor and component. */
void LiveAddSourceFields(const FLiveSource& Source, FJsonObject& Data)
{
    if (Source.IsComponent())
    {
        Data.SetStringField(TEXT("actor"), Source.Actor);
        Data.SetStringField(TEXT("component"), Source.Component);
        return;
    }
    Data.SetNumberField(TEXT("player"), Source.PlayerIndex);
    Data.SetNumberField(TEXT("viewport_width"), Source.ViewportSize.X);
    Data.SetNumberField(TEXT("viewport_height"), Source.ViewportSize.Y);
}

constexpr int32 LiveCompactDefaultNodes = 100;
constexpr int32 LiveCompactTextLimit = 200;

/** A widget the player operates: listed with or without text, and the labels under it are its text. */
bool LiveIsControl(const UWidget* Widget)
{
    return Widget->IsA<UButton>() || Widget->IsA<UCheckBox>() || Widget->IsA<USlider>() || Widget->IsA<USpinBox>()
        || Widget->IsA<UComboBox>() || Widget->IsA<UComboBoxString>() || Widget->IsA<UComboBoxKey>()
        || Widget->IsA<UEditableText>() || Widget->IsA<UEditableTextBox>()
        || Widget->IsA<UMultiLineEditableText>() || Widget->IsA<UMultiLineEditableTextBox>();
}

FString LiveCompactOwnText(const UWidget* Widget)
{
    FString Result;
    FText Text;
    if (TryGetWidgetText(Widget, Text))
    {
        Result = Text.ToString();
    }
    else if (const UMultiLineEditableText* MultiLine = Cast<UMultiLineEditableText>(Widget))
    {
        Result = MultiLine->GetText().ToString();
    }
    else if (const UMultiLineEditableTextBox* MultiLineBox = Cast<UMultiLineEditableTextBox>(Widget))
    {
        Result = MultiLineBox->GetText().ToString();
    }
    else if (const UComboBoxString* Combo = Cast<UComboBoxString>(Widget))
    {
        Result = Combo->GetSelectedOption();
    }
    else if (const UComboBoxKey* KeyCombo = Cast<UComboBoxKey>(Widget))
    {
        const FName Option = KeyCombo->GetSelectedOption();
        Result = Option.IsNone() ? FString() : Option.ToString();
    }
    Result.TrimStartAndEndInline();
    return Result;
}

struct FLiveCompactItem
{
    UWidget* Widget = nullptr;
    TArray<FString> Texts;
    bool bEnabled = true;
    /** Inside a list or box entry, which umg.act cannot resolve. */
    bool bInEntry = false;
};

struct FLiveCompactList
{
    int32 MaxItems = LiveCompactDefaultNodes;
    int32 Listed = 0;
    bool bTruncated = false;
    /** The items of the screen being walked. */
    TArray<FLiveCompactItem> Items;
};

/** Walk what Widget paints. Control is the item that takes the texts found below it, or INDEX_NONE. */
void LiveCompactWalk(
    UWidget* Widget,
    const bool bParentEnabled,
    const bool bInEntry,
    int32 Control,
    FLiveCompactList& List)
{
    if (Widget == nullptr || !LiveIsRenderedVisibility(Widget) || Widget->GetRenderOpacity() <= 0.0f)
    {
        return;
    }
    const bool bEnabled = bParentEnabled && Widget->GetIsEnabled();
    const bool bControl = LiveIsControl(Widget);
    const FString Text = LiveCompactOwnText(Widget);
    if (bControl || (Control == INDEX_NONE && !Text.IsEmpty()))
    {
        if (List.Listed < List.MaxItems)
        {
            ++List.Listed;
            FLiveCompactItem Item;
            Item.Widget = Widget;
            Item.bEnabled = bEnabled;
            Item.bInEntry = bInEntry;
            if (!Text.IsEmpty())
            {
                Item.Texts.Add(Text);
            }
            const int32 Index = List.Items.Add(MoveTemp(Item));
            if (bControl)
            {
                Control = Index;
            }
        }
        else
        {
            List.bTruncated = true;
        }
    }
    else if (Control != INDEX_NONE && !Text.IsEmpty())
    {
        List.Items[Control].Texts.Add(Text);
    }

    TArray<UWidget*> Children;
    LiveDirectChildren(Widget, Children);
    // A switcher paints its active page only.
    if (const UWidgetSwitcher* Switcher = Cast<UWidgetSwitcher>(Widget))
    {
        Children.RemoveAll([Active = Switcher->GetActiveWidget()](const UWidget* Child)
        {
            return Child != Active;
        });
    }
    for (UWidget* Child : Children)
    {
        LiveCompactWalk(Child, bEnabled, bInEntry, Control, List);
    }

    // List and box entries are not panel children: the displayed, not pooled, ones are read.
    TArray<UUserWidget*> Entries;
    if (const UListViewBase* ListView = Cast<UListViewBase>(Widget))
    {
        Entries = ListView->GetDisplayedEntryWidgets();
    }
    else if (const UDynamicEntryBoxBase* EntryBox = Cast<UDynamicEntryBoxBase>(Widget))
    {
        Entries = EntryBox->GetAllEntries();
    }
    for (UUserWidget* Entry : Entries)
    {
        LiveCompactWalk(Entry, bEnabled, /*bInEntry=*/true, Control, List);
    }
}

TSharedPtr<FJsonObject> LiveCompactItemJson(
    const FLiveCompactItem& Item,
    UWorld* RefWorld,
    const TSet<UWidget*>& Focused)
{
    TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
    if (RefWorld != nullptr && !Item.bInEntry)
    {
        Json->SetStringField(TEXT("ref"), LiveEnsureRef(Item.Widget, RefWorld));
    }
    Json->SetStringField(TEXT("name"), Item.Widget->GetName());
    Json->SetStringField(TEXT("class"), Item.Widget->GetClass()->GetName());
    if (!Item.Texts.IsEmpty())
    {
        Json->SetStringField(TEXT("text"), FString::Join(Item.Texts, TEXT(" ")).Left(LiveCompactTextLimit));
    }
    if (!Item.bEnabled)
    {
        Json->SetBoolField(TEXT("enabled"), false);
    }
    if (Focused.Contains(Item.Widget))
    {
        Json->SetBoolField(TEXT("focused"), true);
    }
    return Json;
}

/** The flat read: per screen, only what a person can read or act on. */
FCortexCommandResult LiveBuildCompactResult(const FLiveSource& Source, const int32 MaxNodes)
{
    FLiveCompactList List;
    List.MaxItems = MaxNodes;
    TArray<TSharedPtr<FJsonValue>> Screens;
    for (const FLiveRootEntry& Root : Source.Roots)
    {
        if (!Source.bShown || !LiveIsRenderedVisibility(Root.Widget) || Root.Widget->GetRenderOpacity() <= 0.0f)
        {
            continue;
        }
        List.Items.Reset();
        LiveCompactWalk(Root.Widget, /*bParentEnabled=*/true, /*bInEntry=*/false, INDEX_NONE, List);

        TArray<UWidget*> ItemWidgets;
        for (const FLiveCompactItem& Item : List.Items)
        {
            ItemWidgets.Add(Item.Widget);
        }
        TSet<UWidget*> Focused;
        LiveCollectFocusedWidgets(ItemWidgets, Focused);

        TArray<TSharedPtr<FJsonValue>> Widgets;
        for (const FLiveCompactItem& Item : List.Items)
        {
            Widgets.Add(MakeShared<FJsonValueObject>(LiveCompactItemJson(Item, Source.RefWorld(), Focused)));
        }
        TSharedPtr<FJsonObject> Screen = MakeShared<FJsonObject>();
        Screen->SetStringField(TEXT("class"), Root.Widget->GetClass()->GetName());
        Screen->SetArrayField(TEXT("widgets"), Widgets);
        Screens.Add(MakeShared<FJsonValueObject>(Screen));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    LiveAddSourceFields(Source, *Data);
    if (!Source.IsComponent() && Source.Roots.IsEmpty())
    {
        Data->SetStringField(TEXT("hint"), LiveEmptyViewportHint);
    }
    Data->SetArrayField(TEXT("screens"), Screens);
    Data->SetNumberField(TEXT("widget_count"), List.Listed);
    Data->SetBoolField(TEXT("truncated"), List.bTruncated);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult LiveBuildTreeResult(const TSharedPtr<FJsonObject>& Params)
{
    FCortexCommandResult Error;
    FLiveSource Source;
    if (!LiveResolveSource(Params, Source, Error))
    {
        return Error;
    }
    bool bCompact = false;
    if (!LiveTryGetOptionalBool(Params, TEXT("compact"), bCompact, Error))
    {
        return Error;
    }
    if (bCompact)
    {
        for (const TCHAR* TreeOnly : { TEXT("depth"), TEXT("include_hidden"), TEXT("out_path") })
        {
            if (GetPresentField(Params, TreeOnly).IsValid())
            {
                return InvalidField(FString::Printf(TEXT("%s does not apply to a compact read"), TreeOnly));
            }
        }
        int32 CompactNodes = LiveCompactDefaultNodes;
        if (!LiveTryGetBoundedInt(Params, TEXT("max_nodes"), 1, LiveMaximumTreeNodes, CompactNodes, Error))
        {
            return Error;
        }
        LiveEnsureRefsForWorld(Source.World);
        LivePruneRefs();
        return LiveBuildCompactResult(Source, CompactNodes);
    }
    bool bIncludeHidden = false;
    int32 Depth = -1;
    int32 MaxNodes = LiveMaximumTreeNodes;
    if (!LiveTryGetOptionalBool(Params, TEXT("include_hidden"), bIncludeHidden, Error)
        || !LiveTryGetBoundedInt(Params, TEXT("depth"), 0, LiveMaximumTreeDepth, Depth, Error)
        || !LiveTryGetBoundedInt(Params, TEXT("max_nodes"), 1, LiveMaximumTreeNodes, MaxNodes, Error))
    {
        return Error;
    }

    // The 40k MCP response budget holds roughly 90 full nodes. out_path is the complete-tree route:
    // the file carries every node up to the native safety cap and the response stays a summary.
    FString OutPath;
    FCortexResolvedFilePath ResolvedOutPath;
    if (const TSharedPtr<FJsonValue> OutPathValue = GetPresentField(Params, TEXT("out_path")))
    {
        if (OutPathValue->Type != EJson::String || OutPathValue->AsString().IsEmpty())
        {
            return InvalidField(TEXT("out_path must be a non-empty string"));
        }
        OutPath = OutPathValue->AsString();
        FString PathErrorCode;
        FString PathErrorMessage;
        if (!FCortexSafeFileContract::ResolveWritePath(OutPath, ResolvedOutPath, PathErrorCode, PathErrorMessage))
        {
            return FCortexCommandRouter::Error(PathErrorCode, PathErrorMessage);
        }
        MaxNodes = LiveMaximumTreeNodes;
    }

    LiveEnsureRefsForWorld(Source.World);
    LivePruneRefs();

    TArray<UWidget*> Population;
    for (const FLiveRootEntry& Root : Source.Roots)
    {
        LiveCollectWidgetsInRoot(Root.Widget, Population, nullptr);
    }
    TSet<UWidget*> Focused;
    LiveCollectFocusedWidgets(Population, Focused);

    int32 TotalWidgets = 0;
    for (const FLiveRootEntry& Root : Source.Roots)
    {
        FLiveTreeCountState CountState;
        CountState.bIncludeHidden = bIncludeHidden;
        LiveCountNode(Root.Widget, Source.bShown, CountState);
        TotalWidgets += CountState.Count;
    }

    TArray<TSharedPtr<FJsonValue>> RootsJson;
    int32 Returned = 0;
    bool bDepthCut = false;
    bool bMaxCut = false;
    for (const FLiveRootEntry& Root : Source.Roots)
    {
        if (Returned >= MaxNodes)
        {
            bMaxCut = true;
            break;
        }
        if (!bIncludeHidden && !(Source.bShown && LiveIsRenderedVisibility(Root.Widget)))
        {
            // A hidden viewport root is pruned by visibility, not by max_nodes; skipping it must
            // not abort the remaining roots or claim a bound cut.
            continue;
        }
        TSharedPtr<FJsonObject> Node = LiveBuildNodeJson(
            Source.Geometry, Source.RefWorld(), Root.Widget, /*Level=*/0, bIncludeHidden,
            Source.bShown, /*bParentEnabled=*/true, Depth, MaxNodes,
            Focused, Returned, bDepthCut, bMaxCut);
        if (!Node.IsValid())
        {
            bMaxCut = true;
            break;
        }
        if (!Source.IsComponent())
        {
            Node->SetNumberField(TEXT("z_order"), Root.ZOrder);
            Node->SetNumberField(TEXT("layer"), Root.Layer);
        }
        RootsJson.Add(MakeShared<FJsonValueObject>(Node));
    }

    TArray<TSharedPtr<FJsonValue>> Reasons;
    if (bDepthCut)
    {
        Reasons.Add(MakeShared<FJsonValueString>(TEXT("depth")));
    }
    if (bMaxCut)
    {
        Reasons.Add(MakeShared<FJsonValueString>(TEXT("max_nodes")));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    LiveAddSourceFields(Source, *Data);
    if (!Source.IsComponent() && Source.Roots.IsEmpty())
    {
        Data->SetStringField(TEXT("hint"), LiveEmptyViewportHint);
    }
    Data->SetNumberField(TEXT("root_count"), Source.Roots.Num());
    Data->SetNumberField(TEXT("returned_roots"), RootsJson.Num());
    Data->SetNumberField(TEXT("total_widgets"), TotalWidgets);
    Data->SetNumberField(TEXT("returned_widgets"), Returned);
    Data->SetBoolField(TEXT("tree_complete"), !bDepthCut && !bMaxCut);
    Data->SetArrayField(TEXT("reasons"), Reasons);

    if (!OutPath.IsEmpty())
    {
        TSharedRef<FJsonObject> File = MakeShared<FJsonObject>();
        File->SetNumberField(TEXT("format_version"), 1);
        LiveAddSourceFields(Source, *File);
        File->SetNumberField(TEXT("root_count"), Source.Roots.Num());
        File->SetNumberField(TEXT("returned_roots"), RootsJson.Num());
        File->SetNumberField(TEXT("total_widgets"), TotalWidgets);
        File->SetNumberField(TEXT("returned_widgets"), Returned);
        File->SetBoolField(TEXT("tree_complete"), !bDepthCut && !bMaxCut);
        File->SetArrayField(TEXT("reasons"), Reasons);
        File->SetArrayField(TEXT("roots"), RootsJson);
        const FCortexJsonFileWriteResult Write = FCortexSafeFileContract::WriteJsonReportAtomic(ResolvedOutPath, File);
        if (!Write.bWritten)
        {
            return FCortexCommandRouter::Error(Write.ErrorCode, Write.ErrorMessage);
        }
        Data->SetStringField(TEXT("out_path"), ResolvedOutPath.AbsolutePath);
        Data->SetNumberField(TEXT("bytes"), static_cast<double>(Write.BytesWritten));
        return FCortexCommandRouter::Success(Data);
    }

    Data->SetArrayField(TEXT("roots"), RootsJson);
    return FCortexCommandRouter::Success(Data);
}
}

FCortexCommandResult FCortexUMGLiveWidgetOps::GetLiveTree(const TSharedPtr<FJsonObject>& Params)
{
    return LiveBuildTreeResult(Params);
}

namespace
{
struct FLiveFindRequest
{
    FString Name;
    FString ClassFilter;
    UClass* Class = nullptr;
    FString Text;
    bool bVisibleOnly = false;
    int32 Limit = LiveFindDefaultLimit;
};

bool LiveParseFindRequest(
    const TSharedPtr<FJsonObject>& Params,
    FLiveFindRequest& OutRequest,
    FCortexCommandResult& OutError)
{
    if (!Params.IsValid())
    {
        OutError = InvalidField(TEXT("Missing params"));
        return false;
    }
    if (!LiveTryGetOptionalBool(Params, TEXT("visible_only"), OutRequest.bVisibleOnly, OutError)
        || !LiveTryGetBoundedInt(Params, TEXT("limit"), 1, LiveFindMaximumLimit, OutRequest.Limit, OutError))
    {
        return false;
    }
    if (const TSharedPtr<FJsonValue> NameValue = GetPresentField(Params, TEXT("name")))
    {
        if (NameValue->Type != EJson::String || NameValue->AsString().IsEmpty())
        {
            OutError = InvalidField(TEXT("name must be a non-empty string"));
            return false;
        }
        OutRequest.Name = NameValue->AsString();
    }
    if (const TSharedPtr<FJsonValue> ClassValue = GetPresentField(Params, TEXT("class")))
    {
        if (ClassValue->Type != EJson::String || ClassValue->AsString().IsEmpty())
        {
            OutError = InvalidField(TEXT("class must be a non-empty string"));
            return false;
        }
        OutRequest.ClassFilter = ClassValue->AsString();
        OutRequest.Class = ResolveWidgetClass(OutRequest.ClassFilter);
        if (OutRequest.Class == nullptr)
        {
            OutError = InvalidField(FString::Printf(
                TEXT("class not found: %s (accepted: Widget Blueprint asset path, generated class path or native class name)"),
                *OutRequest.ClassFilter));
            return false;
        }
    }
    if (const TSharedPtr<FJsonValue> TextValue = GetPresentField(Params, TEXT("text")))
    {
        if (TextValue->Type != EJson::String || TextValue->AsString().IsEmpty())
        {
            OutError = InvalidField(TEXT("text must be a non-empty string"));
            return false;
        }
        OutRequest.Text = TextValue->AsString();
    }
    return true;
}

void LiveFindWalk(
	UWidget* Widget,
	TArray<FString>& PathNames,
	const FLiveFindRequest& Request,
	const FLiveWidgetGeometryContext& GeometryContext,
	UWorld* World,
	const bool bParentRendered,
	const bool bParentEnabled,
	const TSet<UWidget*>& Focused,
	int32& InOutTotal,
	TArray<TSharedPtr<FJsonValue>>& OutMatches)
{
	if (Widget == nullptr)
	{
		return;
	}
	const bool bRendered = bParentRendered && LiveIsRenderedVisibility(Widget);
	const bool bEnabled = bParentEnabled && Widget->GetIsEnabled();
	PathNames.Add(Widget->GetName());
	bool bMatches = true;
	if (!Request.Name.IsEmpty() && !Widget->GetName().Equals(Request.Name, ESearchCase::IgnoreCase))
	{
		bMatches = false;
	}
	if (bMatches && Request.Class != nullptr && !Widget->IsA(Request.Class))
	{
		bMatches = false;
	}
	if (bMatches && Request.bVisibleOnly && !bRendered)
	{
		bMatches = false;
	}
    if (bMatches && !Request.Text.IsEmpty())
    {
        FText Text;
        if (!TryGetWidgetText(Widget, Text)
            || FCString::Stristr(*Text.ToString(), *Request.Text) == nullptr)
        {
            bMatches = false;
        }
    }
    if (bMatches)
    {
        ++InOutTotal;
		if (OutMatches.Num() < Request.Limit)
		{
			OutMatches.Add(MakeShared<FJsonValueObject>(LiveBuildFindMatchJson(
				GeometryContext, World, Widget, PathNames, bEnabled, Focused)));
		}
	}

	TArray<UWidget*> Children;
	LiveDirectChildren(Widget, Children);
	const UWidgetSwitcher* Switcher = Cast<UWidgetSwitcher>(Widget);
	for (UWidget* Child : Children)
	{
		// A switcher paints its active page only; the others keep Visible and their last geometry.
		const bool bShownByParent = bRendered && (Switcher == nullptr || Child == Switcher->GetActiveWidget());
		LiveFindWalk(Child, PathNames, Request, GeometryContext, World, bShownByParent, bEnabled,
			Focused, InOutTotal, OutMatches);
	}
	PathNames.Pop();
}
}

FCortexCommandResult FCortexUMGLiveWidgetOps::FindLive(const TSharedPtr<FJsonObject>& Params)
{
    FCortexCommandResult Error;
    FLiveSource Source;
    if (!LiveResolveSource(Params, Source, Error))
    {
        return Error;
    }
    FLiveFindRequest Request;
    if (!LiveParseFindRequest(Params, Request, Error))
    {
        return Error;
    }

    LiveEnsureRefsForWorld(Source.World);
    LivePruneRefs();

    TArray<UWidget*> Population;
    for (const FLiveRootEntry& Root : Source.Roots)
    {
        LiveCollectWidgetsInRoot(Root.Widget, Population, nullptr);
    }
    TSet<UWidget*> Focused;
    LiveCollectFocusedWidgets(Population, Focused);

    int32 Total = 0;
    TArray<TSharedPtr<FJsonValue>> Matches;
    for (const FLiveRootEntry& Root : Source.Roots)
    {
        TArray<FString> PathNames;
        LiveFindWalk(Root.Widget, PathNames, Request, Source.Geometry, Source.RefWorld(),
            Source.bShown, /*bParentEnabled=*/true, Focused, Total, Matches);
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    if (Source.IsComponent())
    {
        Data->SetStringField(TEXT("actor"), Source.Actor);
        Data->SetStringField(TEXT("component"), Source.Component);
    }
    else
    {
        Data->SetNumberField(TEXT("player"), Source.PlayerIndex);
        if (Total == 0)
        {
            Data->SetStringField(TEXT("hint"), LiveEmptyViewportHint);
        }
    }
    Data->SetNumberField(TEXT("count"), Matches.Num());
    Data->SetNumberField(TEXT("total"), Total);
    Data->SetBoolField(TEXT("truncated"), Total > Matches.Num());
    Data->SetArrayField(TEXT("matches"), Matches);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexUMGLiveWidgetOps::Act(
    const TSharedPtr<FJsonObject>& Params,
    FDeferredResponseCallback DeferredCallback)
{
    if (FCortexPIEUtils::GetPIEWorld() == nullptr)
    {
        return FCortexPIEUtils::PIENotActiveError();
    }
    FLiveActRequest Request;
    FCortexCommandResult Error;
    if (!LiveParseActRequest(Params, Request, Error))
    {
        return Error;
    }

    if (Request.Action == ELiveActAction::ReleaseHeld)
    {
        FLiveActInputState& Input = LiveInput();
        if (Request.bDryRun)
        {
            TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
            Data->SetStringField(TEXT("action"), Request.ActionName);
            Data->SetBoolField(TEXT("dry_run"), true);
            Data->SetBoolField(TEXT("refused"), false);
            Data->SetNumberField(TEXT("released"), 0);
            Data->SetNumberField(TEXT("held_count"), Input.HeldButtons.Num());
            return FCortexCommandRouter::Success(Data);
        }
        int32 UserIndex = 0;
        if (Input.VirtualUser.IsValid())
        {
            UserIndex = Input.VirtualUser->GetUserIndex();
        }
        const int32 Released = LiveReleaseAllHeld(UserIndex);
        LiveCancelPendingForInterruption(Released);
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("action"), Request.ActionName);
        Data->SetBoolField(TEXT("refused"), false);
        Data->SetNumberField(TEXT("released"), Released);
        return FCortexCommandRouter::Success(Data);
    }

    FLiveActTargetContext Context;
    if (!LivePrepareActTarget(Request, Context, Error))
    {
        return Error;
    }
    if (!Context.RefusalReason.IsEmpty())
    {
        return LiveBuildRefusal(Request, Context);
    }
    if (Request.bDryRun)
    {
        // A preview has to answer the same validity questions as the real action, otherwise it
        // reports a button as typeable that a real type would refuse.
        FCortexCommandResult ValidationRefusal;
        if (!LiveValidateTypeOrFocus(Request, Context, ValidationRefusal))
        {
            return ValidationRefusal;
        }
        TSharedPtr<FJsonObject> Data = LiveBuildActEnvelope(Request, Context);
        Data->SetBoolField(TEXT("refused"), false);
        if (Context.Handler.IsValid())
        {
            Data->SetObjectField(TEXT("handler"), Context.Handler);
        }
        return FCortexCommandRouter::Success(Data);
    }

    if (!LiveActIsPointerAction(Request.Action))
    {
        return LiveRunSyncAct(Request, Context);
    }

    // A refused target sends nothing, so its answer is synchronous even inside core.batch_query.
    // Only an act that will actually press needs the deferred callback and the exclusive pointer state.
    if (LiveInput().Pending.IsValid())
    {
        // One press/release pair at a time: the pending release and the captured hit path are shared
        // state, so a second overlapping act would misroute the first caller's completion.
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidOperation,
            TEXT("another umg.act pointer action is waiting for its release; wait for it to complete or call umg.act action=release_held"));
    }
    if (!DeferredCallback)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidOperation,
            TEXT("umg.act pointer actions answer after their release and cannot run inside core.batch_query; call the command directly"));
    }

    FKey Button = EKeys::LeftMouseButton;
    if (Request.Action == ELiveActAction::RightClick)
    {
        Button = EKeys::RightMouseButton;
    }
    const bool bPressHandled = LiveDispatchPointerPress(Context, Button);
    LiveSchedulePointerCompletion(Request, Context, Button, bPressHandled, MoveTemp(DeferredCallback));
    FCortexCommandResult Deferred;
    Deferred.bIsDeferred = true;
    return Deferred;
}

bool FCortexUMGLiveWidgetOps::ResolveViewportRect(const FString& Ref, FIntRect& OutRect, FCortexCommandResult& OutError)
{
    FLiveViewportContext Viewport;
    if (!LiveResolveViewport(nullptr, Viewport, OutError))
    {
        return false;
    }
    const UWidget* Widget = LiveResolveRef(Ref, Viewport.World, OutError);
    if (Widget == nullptr)
    {
        return false;
    }
    const FGeometry& ViewportGeometry = Viewport.SceneViewport->GetCachedGeometry();
    const FGeometry& Geometry = Widget->GetCachedGeometry();
    const FVector2D LocalSize = ViewportGeometry.GetLocalSize();
    if (!Widget->GetCachedWidget().IsValid() || !Widget->IsVisible() || Geometry.GetAbsoluteSize().X <= 0.0
        || Geometry.GetAbsoluteSize().Y <= 0.0 || LocalSize.X <= 0.0 || LocalSize.Y <= 0.0)
    {
        OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
            TEXT("The widget is hidden or has no laid-out rectangle in the PIE viewport"));
        return false;
    }
    const FVector2D Scale = FVector2D(Viewport.ViewportSize.X, Viewport.ViewportSize.Y) / LocalSize;
    const FVector2D Position = Geometry.GetAbsolutePosition();
    const FVector2D Min = ViewportGeometry.AbsoluteToLocal(Position) * Scale;
    const FVector2D Max = ViewportGeometry.AbsoluteToLocal(Position + Geometry.GetAbsoluteSize()) * Scale;
    OutRect = FIntRect(FMath::FloorToInt32(Min.X), FMath::FloorToInt32(Min.Y),
        FMath::CeilToInt32(Max.X), FMath::CeilToInt32(Max.Y));
    return true;
}
