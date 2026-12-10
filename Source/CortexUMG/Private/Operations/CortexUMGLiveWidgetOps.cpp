#include "Operations/CortexUMGLiveWidgetOps.h"
#include "CortexEngineCompat.h"
#include "CortexPIEUtils.h"
#include "CortexSafeFileContract.h"
#include "CortexSerializer.h"
#include "CortexTypes.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/EditableText.h"
#include "Components/EditableTextBox.h"
#include "Components/Image.h"
#include "Components/PanelWidget.h"
#include "Components/RichTextBlock.h"
#include "Components/TextBlock.h"
#include "Components/Widget.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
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
#include "WidgetBlueprint.h"
#include "Widgets/SWidget.h"

namespace
{
constexpr int32 DefaultMaxInstances = 10;
constexpr int32 MaximumMaxInstances = 100;
constexpr int32 MaxReportedDifferences = 200;
constexpr int32 MaxLabelLength = 64;
constexpr int32 SnapshotFormatVersion = 2;
constexpr double DefaultTransitionTimeoutSeconds = 5.0;
constexpr double MaximumTransitionTimeoutSeconds = 30.0;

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
}

void FCortexUMGLiveWidgetOps::Shutdown()
{
    for (const FTSTicker::FDelegateHandle& Handle : ActiveTransitionWaitHandles())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(Handle);
    }
    ActiveTransitionWaitHandles().Empty();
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
