#include "Operations/CortexUMGWidgetPropertyOps.h"
#include "CortexUMGUtils.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Widget.h"
#include "Components/TextBlock.h"
#include "Components/EditableText.h"
#include "Components/RichTextBlock.h"
#include "Components/Image.h"
#include "Components/Button.h"
#include "Components/Border.h"
#include "Components/ProgressBar.h"
#include "Components/SizeBox.h"
#include "Components/CanvasPanelSlot.h"
#include "Engine/Font.h"
#include "Engine/FontFace.h"
#include "ScopedTransaction.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "CortexSerializer.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/PackageName.h"
#include "UObject/TextProperty.h"

bool FCortexUMGWidgetPropertyOps::ParseColor(const FString& ColorString, FLinearColor& OutColor)
{
    static const TMap<FString, FLinearColor> NamedColors = {
        { TEXT("red"), FLinearColor::Red },
        { TEXT("green"), FLinearColor::Green },
        { TEXT("blue"), FLinearColor::Blue },
        { TEXT("white"), FLinearColor::White },
        { TEXT("black"), FLinearColor::Black },
        { TEXT("yellow"), FLinearColor::Yellow },
        { TEXT("transparent"), FLinearColor::Transparent },
    };

    const FString Lower = ColorString.ToLower();
    if (const FLinearColor* Named = NamedColors.Find(Lower))
    {
        OutColor = *Named;
        return true;
    }

    FString Hex = ColorString;
    if (Hex.StartsWith(TEXT("#")))
    {
        Hex = Hex.Mid(1);
    }

    const FColor ParsedColor = FColor::FromHex(Hex);
    OutColor = FLinearColor(ParsedColor);
    return Hex.Len() == 6 || Hex.Len() == 8;
}

bool FCortexUMGWidgetPropertyOps::ParseColorField(
    const TSharedPtr<FJsonObject>& Params,
    const FString& FieldName,
    FLinearColor& OutColor)
{
    FString ColorString;
    if (Params->TryGetStringField(FieldName, ColorString))
    {
        return ParseColor(ColorString, OutColor);
    }

    const TSharedPtr<FJsonObject>* ColorObject = nullptr;
    if (!Params->TryGetObjectField(FieldName, ColorObject) || !ColorObject || !ColorObject->IsValid())
    {
        return false;
    }

    auto TryGetChannel = [ColorObject](const TCHAR* LowerName, const TCHAR* UpperName, double& OutValue)
    {
        return (*ColorObject)->TryGetNumberField(LowerName, OutValue)
            || (*ColorObject)->TryGetNumberField(UpperName, OutValue);
    };

    double R = 0.0;
    double G = 0.0;
    double B = 0.0;
    double A = 1.0;
    if (!TryGetChannel(TEXT("r"), TEXT("R"), R)
        || !TryGetChannel(TEXT("g"), TEXT("G"), G)
        || !TryGetChannel(TEXT("b"), TEXT("B"), B))
    {
        return false;
    }
    TryGetChannel(TEXT("a"), TEXT("A"), A);

    auto Normalize = [](double Channel) -> float
    {
        return static_cast<float>(Channel > 1.0 ? Channel / 255.0 : Channel);
    };

    if (R < 0.0 || R > 255.0 || G < 0.0 || G > 255.0 || B < 0.0 || B > 255.0 || A < 0.0 || A > 255.0)
    {
        return false;
    }

    OutColor = FLinearColor(Normalize(R), Normalize(G), Normalize(B), Normalize(A));
    return true;
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::SetText(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));
    const FString Text = Params->GetStringField(TEXT("text"));

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    FScopedTransaction Transaction(FText::FromString(
        FString::Printf(TEXT("Cortex: Set Text on %s"), *WidgetName)));
    CortexUMGUtils::ModifyWidgetForEdit(WBP, Widget);

    if (UTextBlock* TextBlock = Cast<UTextBlock>(Widget))
    {
        TextBlock->SetText(FText::FromString(Text));
    }
    else if (UEditableText* EditableText = Cast<UEditableText>(Widget))
    {
        EditableText->SetText(FText::FromString(Text));
    }
    else if (URichTextBlock* RichText = Cast<URichTextBlock>(Widget))
    {
        RichText->SetText(FText::FromString(Text));
    }
    else
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::NotTextWidget,
            FString::Printf(TEXT("Widget '%s' (%s) does not support text"),
                *WidgetName, *Widget->GetClass()->GetName()));
    }

    FBlueprintEditorUtils::MarkBlueprintAsModified(WBP);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("set"), true);
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    Data->SetStringField(TEXT("text"), Text);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::SetColor(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));
    FString Target;
    if (!Params->TryGetStringField(TEXT("target"), Target))
    {
        Target = TEXT("foreground");
    }

    FLinearColor Color;
    if (!ParseColorField(Params, TEXT("color"), Color))
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidPropertyValue,
            TEXT("Invalid color value. Expected a color string (#RRGGBB, #RRGGBBAA, or named color) or an object with numeric r, g, b, and optional a fields."));
    }

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    FScopedTransaction Transaction(FText::FromString(
        FString::Printf(TEXT("Cortex: Set Color on %s"), *WidgetName)));
    CortexUMGUtils::ModifyWidgetForEdit(WBP, Widget);

    if (UTextBlock* TextBlock = Cast<UTextBlock>(Widget))
    {
        TextBlock->SetColorAndOpacity(FSlateColor(Color));
    }
    else if (UImage* Image = Cast<UImage>(Widget))
    {
        Image->SetColorAndOpacity(Color);
    }
    else if (UButton* Button = Cast<UButton>(Widget))
    {
        if (Target == TEXT("background"))
        {
            Button->SetBackgroundColor(Color);
        }
        else
        {
            Button->SetColorAndOpacity(Color);
        }
    }
    else if (UBorder* BorderWidget = Cast<UBorder>(Widget))
    {
        if (Target == TEXT("background"))
        {
            BorderWidget->SetBrushColor(Color);
        }
        else
        {
            BorderWidget->SetContentColorAndOpacity(Color);
        }
    }
    else
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidPropertyValue,
            FString::Printf(TEXT("Widget '%s' (%s) does not support color target '%s'"),
                *WidgetName, *Widget->GetClass()->GetName(), *Target));
    }

    FBlueprintEditorUtils::MarkBlueprintAsModified(WBP);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("set"), true);
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    Data->SetStringField(TEXT("target"), Target);
    Data->SetStringField(TEXT("color"), FString::Printf(TEXT("#%s"), *Color.ToFColor(true).ToHex()));
    return FCortexCommandRouter::Success(Data);
}

static UObject* ResolveFontAsset(const FString& Family)
{
    auto TryLoadFont = [](const FString& Path) -> UObject*
    {
        const FString PkgName = FPackageName::ObjectPathToPackageName(Path);
        if (!FindPackage(nullptr, *PkgName) && !FPackageName::DoesPackageExist(PkgName))
        {
            return nullptr;
        }

        UObject* FontObj = StaticLoadObject(UObject::StaticClass(), nullptr, *Path);
        if (FontObj && (FontObj->IsA<UFont>() || FontObj->IsA<UFontFace>()))
        {
            return FontObj;
        }
        return nullptr;
    };

    if (Family.StartsWith(TEXT("/")))
    {
        return TryLoadFont(Family);
    }

    UObject* Result = TryLoadFont(FString::Printf(TEXT("/Engine/EngineFonts/%s"), *Family));
    if (Result)
    {
        return Result;
    }

    return TryLoadFont(FString::Printf(TEXT("/Game/Fonts/%s"), *Family));
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::SetFont(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    UTextBlock* TextBlock = Cast<UTextBlock>(Widget);
    if (!TextBlock)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::NotTextWidget,
            FString::Printf(TEXT("Widget '%s' does not support font settings"), *WidgetName));
    }

    if (!Params->HasField(TEXT("family"))
        && !Params->HasField(TEXT("size"))
        && !Params->HasField(TEXT("typeface"))
        && !Params->HasField(TEXT("letter_spacing"))
        && !Params->HasField(TEXT("outline_size"))
        && !Params->HasField(TEXT("outline_color")))
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidField,
            TEXT("set_font requires at least one of: family, size, typeface, letter_spacing, outline_size, outline_color"));
    }

    FScopedTransaction Transaction(FText::FromString(
        FString::Printf(TEXT("Cortex: Set Font on %s"), *WidgetName)));
    CortexUMGUtils::ModifyWidgetForEdit(WBP, Widget);

    FSlateFontInfo FontInfo = TextBlock->GetFont();

    FString Family;
    if (Params->TryGetStringField(TEXT("family"), Family))
    {
        UObject* FontAsset = ResolveFontAsset(Family);
        if (FontAsset)
        {
            FontInfo.FontObject = FontAsset;
        }
        else
        {
            return FCortexCommandRouter::Error(
                CortexErrorCodes::FontNotFound,
                FString::Printf(TEXT("Font family '%s' not found. Try an engine font name (e.g., 'Roboto') or asset path (e.g., '/Game/Fonts/MyFont')"), *Family));
        }
    }

    int32 Size = 0;
    if (Params->TryGetNumberField(TEXT("size"), Size))
    {
        FontInfo.Size = Size;
    }

    FString Typeface;
    if (Params->TryGetStringField(TEXT("typeface"), Typeface))
    {
        FontInfo.TypefaceFontName = FName(*Typeface);
    }

    double LetterSpacing = 0;
    if (Params->TryGetNumberField(TEXT("letter_spacing"), LetterSpacing))
    {
        FontInfo.LetterSpacing = static_cast<int32>(LetterSpacing);
    }

    int32 OutlineSize = 0;
    if (Params->TryGetNumberField(TEXT("outline_size"), OutlineSize))
    {
        FontInfo.OutlineSettings.OutlineSize = OutlineSize;
    }

    FString OutlineColor;
    if (Params->TryGetStringField(TEXT("outline_color"), OutlineColor))
    {
        FLinearColor Color;
        if (ParseColor(OutlineColor, Color))
        {
            FontInfo.OutlineSettings.OutlineColor = Color;
        }
    }

    TextBlock->SetFont(FontInfo);
    FBlueprintEditorUtils::MarkBlueprintAsModified(WBP);

    TSharedPtr<FJsonObject> FontJson = MakeShared<FJsonObject>();
    if (Size > 0)
    {
        FontJson->SetNumberField(TEXT("size"), Size);
    }
    if (!Typeface.IsEmpty())
    {
        FontJson->SetStringField(TEXT("typeface"), Typeface);
    }
    if (!Family.IsEmpty())
    {
        FontJson->SetStringField(TEXT("family"), Family);
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("set"), true);
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    Data->SetObjectField(TEXT("font"), FontJson);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::SetBrush(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));
    const FString Target = Params->GetStringField(TEXT("target"));

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    FScopedTransaction Transaction(FText::FromString(
        FString::Printf(TEXT("Cortex: Set Brush on %s"), *WidgetName)));
    CortexUMGUtils::ModifyWidgetForEdit(WBP, Widget);

    bool bApplied = false;
    if (UButton* Button = Cast<UButton>(Widget))
    {
        const FString ButtonTarget = Target.IsEmpty() ? TEXT("normal") : Target;
        FButtonStyle Style = Button->GetStyle();
        FSlateBrush* BrushPtr = nullptr;
        if (ButtonTarget == TEXT("normal"))
        {
            BrushPtr = &Style.Normal;
        }
        else if (ButtonTarget == TEXT("hovered"))
        {
            BrushPtr = &Style.Hovered;
        }
        else if (ButtonTarget == TEXT("pressed"))
        {
            BrushPtr = &Style.Pressed;
        }
        else if (ButtonTarget == TEXT("disabled"))
        {
            BrushPtr = &Style.Disabled;
        }

        if (BrushPtr)
        {
            FString ColorStr;
            if (Params->TryGetStringField(TEXT("color"), ColorStr))
            {
                FLinearColor Color;
                if (ParseColor(ColorStr, Color))
                {
                    BrushPtr->TintColor = FSlateColor(Color);
                }
            }

            FString DrawAs;
            if (Params->TryGetStringField(TEXT("draw_as"), DrawAs))
            {
                if (DrawAs == TEXT("RoundedBox"))
                {
                    BrushPtr->DrawAs = ESlateBrushDrawType::RoundedBox;
                }
                else if (DrawAs == TEXT("Box"))
                {
                    BrushPtr->DrawAs = ESlateBrushDrawType::Box;
                }
                else if (DrawAs == TEXT("Border"))
                {
                    BrushPtr->DrawAs = ESlateBrushDrawType::Border;
                }
                else if (DrawAs == TEXT("Image"))
                {
                    BrushPtr->DrawAs = ESlateBrushDrawType::Image;
                }
                else if (DrawAs == TEXT("None"))
                {
                    BrushPtr->DrawAs = ESlateBrushDrawType::NoDrawType;
                }
            }

            double CornerRadius = 0;
            if (Params->TryGetNumberField(TEXT("corner_radius"), CornerRadius))
            {
                BrushPtr->OutlineSettings.CornerRadii = FVector4(
                    CornerRadius, CornerRadius, CornerRadius, CornerRadius);
                BrushPtr->OutlineSettings.RoundingType = ESlateBrushRoundingType::FixedRadius;
            }

            Button->SetStyle(Style);
            bApplied = true;
        }
    }
    else if (UImage* ImageWidget = Cast<UImage>(Widget))
    {
        FSlateBrush Brush = ImageWidget->GetBrush();

        FString ColorStr;
        if (Params->TryGetStringField(TEXT("color"), ColorStr))
        {
            FLinearColor Color;
            if (ParseColor(ColorStr, Color))
            {
                Brush.TintColor = FSlateColor(Color);
            }
        }

        ImageWidget->SetBrush(Brush);
        bApplied = true;
    }
    else if (UBorder* BorderWidget = Cast<UBorder>(Widget))
    {
        if (Target == TEXT("background"))
        {
            FSlateBrush Brush = BorderWidget->Background;

            FString ColorStr;
            if (Params->TryGetStringField(TEXT("color"), ColorStr))
            {
                FLinearColor Color;
                if (ParseColor(ColorStr, Color))
                {
                    Brush.TintColor = FSlateColor(Color);
                }
            }

            FString DrawAs;
            if (Params->TryGetStringField(TEXT("draw_as"), DrawAs))
            {
                if (DrawAs == TEXT("RoundedBox"))
                {
                    Brush.DrawAs = ESlateBrushDrawType::RoundedBox;
                }
                else if (DrawAs == TEXT("Box"))
                {
                    Brush.DrawAs = ESlateBrushDrawType::Box;
                }
                else if (DrawAs == TEXT("Border"))
                {
                    Brush.DrawAs = ESlateBrushDrawType::Border;
                }
                else if (DrawAs == TEXT("Image"))
                {
                    Brush.DrawAs = ESlateBrushDrawType::Image;
                }
                else if (DrawAs == TEXT("None"))
                {
                    Brush.DrawAs = ESlateBrushDrawType::NoDrawType;
                }
            }

            double CornerRadius = 0;
            if (Params->TryGetNumberField(TEXT("corner_radius"), CornerRadius))
            {
                Brush.OutlineSettings.CornerRadii = FVector4(
                    CornerRadius, CornerRadius, CornerRadius, CornerRadius);
                Brush.OutlineSettings.RoundingType = ESlateBrushRoundingType::FixedRadius;
            }

            BorderWidget->SetBrush(Brush);
            bApplied = true;
        }
    }
    else if (UProgressBar* ProgressWidget = Cast<UProgressBar>(Widget))
    {
        if (Target == TEXT("background") || Target == TEXT("fill"))
        {
            FSlateBrush Brush;
            if (Target == TEXT("background"))
            {
                Brush = ProgressWidget->GetWidgetStyle().BackgroundImage;
            }
            else
            {
                Brush = ProgressWidget->GetWidgetStyle().FillImage;
            }

            FString ColorStr;
            if (Params->TryGetStringField(TEXT("color"), ColorStr))
            {
                FLinearColor Color;
                if (ParseColor(ColorStr, Color))
                {
                    Brush.TintColor = FSlateColor(Color);
                }
            }

            FProgressBarStyle Style = ProgressWidget->GetWidgetStyle();
            if (Target == TEXT("background"))
            {
                Style.BackgroundImage = Brush;
            }
            else
            {
                Style.FillImage = Brush;
            }
            ProgressWidget->SetWidgetStyle(Style);
            bApplied = true;
        }
    }

    if (!bApplied)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidPropertyValue,
            FString::Printf(TEXT("Widget '%s' does not support brush target '%s'"),
                *WidgetName, *Target));
    }

    FBlueprintEditorUtils::MarkBlueprintAsModified(WBP);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("set"), true);
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    Data->SetStringField(TEXT("target"), Target);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::SetPadding(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    FMargin Padding;
    const TSharedPtr<FJsonObject>* PaddingObj = nullptr;
    double UniformPadding = 0;
    if (Params->TryGetObjectField(TEXT("padding"), PaddingObj))
    {
        (*PaddingObj)->TryGetNumberField(TEXT("left"), Padding.Left);
        (*PaddingObj)->TryGetNumberField(TEXT("top"), Padding.Top);
        (*PaddingObj)->TryGetNumberField(TEXT("right"), Padding.Right);
        (*PaddingObj)->TryGetNumberField(TEXT("bottom"), Padding.Bottom);
    }
    else if (Params->TryGetNumberField(TEXT("padding"), UniformPadding))
    {
        Padding = FMargin(UniformPadding);
    }

    // "padding" writes a Border's own content padding and the slot of any other widget; "slot" always writes the slot.
    FString Target = TEXT("padding");
    if (Params->HasField(TEXT("target")) && !Params->HasTypedField<EJson::String>(TEXT("target")))
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidField,
            TEXT("target must be a string. Accepted targets: padding, slot"));
    }
    Params->TryGetStringField(TEXT("target"), Target);
    const bool bSlotTarget = Target == TEXT("slot");
    // FString compares only up to an embedded NUL, which JSON can carry.
    if (Target.Len() != FCString::Strlen(*Target) || (!bSlotTarget && Target != TEXT("padding")))
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidField,
            FString::Printf(TEXT("Unknown padding target: %s. Accepted targets: padding, slot"), *Target));
    }

    UBorder* BorderWidget = bSlotTarget ? nullptr : Cast<UBorder>(Widget);
    const FStructProperty* SlotPaddingProp = nullptr;
    if (!BorderWidget)
    {
        SlotPaddingProp = Widget->Slot
            ? CastField<FStructProperty>(Widget->Slot->GetClass()->FindPropertyByName(TEXT("Padding")))
            : nullptr;
        // A ScaleBox slot keeps a deprecated Padding that nothing reads.
        if (!SlotPaddingProp || SlotPaddingProp->Struct != TBaseStructure<FMargin>::Get()
            || SlotPaddingProp->HasAnyPropertyFlags(CPF_Deprecated))
        {
            return FCortexCommandRouter::Error(
                CortexErrorCodes::InvalidPropertyValue,
                FString::Printf(TEXT("The slot of widget '%s' has no padding"), *WidgetName));
        }
    }

    FScopedTransaction Transaction(FText::FromString(
        FString::Printf(TEXT("Cortex: Set Padding on %s"), *WidgetName)));
    CortexUMGUtils::ModifyWidgetForEdit(WBP, Widget);

    if (BorderWidget)
    {
        BorderWidget->SetPadding(Padding);
    }
    else
    {
        *SlotPaddingProp->ContainerPtrToValuePtr<FMargin>(Widget->Slot) = Padding;
    }

    FBlueprintEditorUtils::MarkBlueprintAsModified(WBP);

    TSharedPtr<FJsonObject> PadJson = MakeShared<FJsonObject>();
    PadJson->SetNumberField(TEXT("left"), Padding.Left);
    PadJson->SetNumberField(TEXT("top"), Padding.Top);
    PadJson->SetNumberField(TEXT("right"), Padding.Right);
    PadJson->SetNumberField(TEXT("bottom"), Padding.Bottom);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("set"), true);
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    Data->SetStringField(TEXT("target"), Target);
    Data->SetObjectField(TEXT("padding"), PadJson);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::SetAnchor(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    UCanvasPanelSlot* CanvasSlot = Cast<UCanvasPanelSlot>(Widget->Slot);
    if (!CanvasSlot)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidPropertyPath,
            TEXT("Widget is not in a CanvasPanel - anchors only apply to CanvasPanel children"));
    }

    static const TMap<FString, FAnchors> Presets = {
        { TEXT("TopLeft"), FAnchors(0.0f, 0.0f, 0.0f, 0.0f) },
        { TEXT("TopCenter"), FAnchors(0.5f, 0.0f, 0.5f, 0.0f) },
        { TEXT("TopRight"), FAnchors(1.0f, 0.0f, 1.0f, 0.0f) },
        { TEXT("CenterLeft"), FAnchors(0.0f, 0.5f, 0.0f, 0.5f) },
        { TEXT("Center"), FAnchors(0.5f, 0.5f, 0.5f, 0.5f) },
        { TEXT("CenterRight"), FAnchors(1.0f, 0.5f, 1.0f, 0.5f) },
        { TEXT("BottomLeft"), FAnchors(0.0f, 1.0f, 0.0f, 1.0f) },
        { TEXT("BottomCenter"), FAnchors(0.5f, 1.0f, 0.5f, 1.0f) },
        { TEXT("BottomRight"), FAnchors(1.0f, 1.0f, 1.0f, 1.0f) },
        { TEXT("TopStretch"), FAnchors(0.0f, 0.0f, 1.0f, 0.0f) },
        { TEXT("CenterStretch"), FAnchors(0.0f, 0.5f, 1.0f, 0.5f) },
        { TEXT("BottomStretch"), FAnchors(0.0f, 1.0f, 1.0f, 1.0f) },
        { TEXT("LeftStretch"), FAnchors(0.0f, 0.0f, 0.0f, 1.0f) },
        { TEXT("RightStretch"), FAnchors(1.0f, 0.0f, 1.0f, 1.0f) },
        { TEXT("FullStretch"), FAnchors(0.0f, 0.0f, 1.0f, 1.0f) },
    };

    FString Preset;
    const FAnchors* PresetAnchors = nullptr;
    if (Params->TryGetStringField(TEXT("preset"), Preset))
    {
        PresetAnchors = Presets.Find(Preset);
        if (PresetAnchors == nullptr)
        {
            return FCortexCommandRouter::Error(
                CortexErrorCodes::InvalidPropertyValue,
                FString::Printf(TEXT("Unknown anchor preset '%s'. Valid presets: TopLeft, TopCenter, TopRight, CenterLeft, Center, CenterRight, BottomLeft, BottomCenter, BottomRight, TopStretch, CenterStretch, BottomStretch, LeftStretch, RightStretch, FullStretch"), *Preset));
        }
    }

    // A request that names no anchor input must not report success.
    if (PresetAnchors == nullptr
        && !Params->HasField(TEXT("min"))
        && !Params->HasField(TEXT("max"))
        && !Params->HasField(TEXT("alignment"))
        && !Params->HasField(TEXT("offset")))
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidField,
            TEXT("set_anchor requires at least one of: preset, min, max, alignment, offset"));
    }

    FScopedTransaction Transaction(FText::FromString(
        FString::Printf(TEXT("Cortex: Set Anchor on %s"), *WidgetName)));
    CortexUMGUtils::ModifyWidgetForEdit(WBP, Widget);

    if (PresetAnchors != nullptr)
    {
        CanvasSlot->SetAnchors(*PresetAnchors);
    }

    const TSharedPtr<FJsonObject>* MinObj = nullptr;
    if (Params->TryGetObjectField(TEXT("min"), MinObj))
    {
        FAnchors Anchors = CanvasSlot->GetAnchors();
        (*MinObj)->TryGetNumberField(TEXT("x"), Anchors.Minimum.X);
        (*MinObj)->TryGetNumberField(TEXT("y"), Anchors.Minimum.Y);
        CanvasSlot->SetAnchors(Anchors);
    }

    const TSharedPtr<FJsonObject>* MaxObj = nullptr;
    if (Params->TryGetObjectField(TEXT("max"), MaxObj))
    {
        FAnchors Anchors = CanvasSlot->GetAnchors();
        (*MaxObj)->TryGetNumberField(TEXT("x"), Anchors.Maximum.X);
        (*MaxObj)->TryGetNumberField(TEXT("y"), Anchors.Maximum.Y);
        CanvasSlot->SetAnchors(Anchors);
    }

    const TSharedPtr<FJsonObject>* AlignObj = nullptr;
    if (Params->TryGetObjectField(TEXT("alignment"), AlignObj))
    {
        FVector2D Alignment = CanvasSlot->GetAlignment();
        (*AlignObj)->TryGetNumberField(TEXT("x"), Alignment.X);
        (*AlignObj)->TryGetNumberField(TEXT("y"), Alignment.Y);
        CanvasSlot->SetAlignment(Alignment);
    }

    const TSharedPtr<FJsonObject>* OffsetObj = nullptr;
    if (Params->TryGetObjectField(TEXT("offset"), OffsetObj))
    {
        FMargin Offset = CanvasSlot->GetOffsets();
        (*OffsetObj)->TryGetNumberField(TEXT("left"), Offset.Left);
        (*OffsetObj)->TryGetNumberField(TEXT("top"), Offset.Top);
        (*OffsetObj)->TryGetNumberField(TEXT("right"), Offset.Right);
        (*OffsetObj)->TryGetNumberField(TEXT("bottom"), Offset.Bottom);
        CanvasSlot->SetOffsets(Offset);
    }

    FBlueprintEditorUtils::MarkBlueprintAsModified(WBP);

    const FAnchors FinalAnchors = CanvasSlot->GetAnchors();
    TSharedPtr<FJsonObject> AnchorJson = MakeShared<FJsonObject>();
    if (!Preset.IsEmpty())
    {
        AnchorJson->SetStringField(TEXT("preset"), Preset);
    }

    TSharedPtr<FJsonObject> MinJson = MakeShared<FJsonObject>();
    MinJson->SetNumberField(TEXT("x"), FinalAnchors.Minimum.X);
    MinJson->SetNumberField(TEXT("y"), FinalAnchors.Minimum.Y);
    AnchorJson->SetObjectField(TEXT("min"), MinJson);

    TSharedPtr<FJsonObject> MaxJson = MakeShared<FJsonObject>();
    MaxJson->SetNumberField(TEXT("x"), FinalAnchors.Maximum.X);
    MaxJson->SetNumberField(TEXT("y"), FinalAnchors.Maximum.Y);
    AnchorJson->SetObjectField(TEXT("max"), MaxJson);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("set"), true);
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    Data->SetObjectField(TEXT("anchor"), AnchorJson);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::SetAlignment(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    FString Horizontal;
    FString Vertical;
    const bool bHasHorizontal = Params->TryGetStringField(TEXT("horizontal"), Horizontal);
    const bool bHasVertical = Params->TryGetStringField(TEXT("vertical"), Vertical);

    if (!bHasHorizontal && !bHasVertical)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidField,
            TEXT("set_alignment requires at least one of: horizontal, vertical"));
    }

    auto ParseHAlign = [](const FString& S) -> TOptional<EHorizontalAlignment>
    {
        if (S == TEXT("Left")) return EHorizontalAlignment::HAlign_Left;
        if (S == TEXT("Center")) return EHorizontalAlignment::HAlign_Center;
        if (S == TEXT("Right")) return EHorizontalAlignment::HAlign_Right;
        if (S == TEXT("Fill")) return EHorizontalAlignment::HAlign_Fill;
        return {};
    };

    auto ParseVAlign = [](const FString& S) -> TOptional<EVerticalAlignment>
    {
        if (S == TEXT("Top")) return EVerticalAlignment::VAlign_Top;
        if (S == TEXT("Center")) return EVerticalAlignment::VAlign_Center;
        if (S == TEXT("Bottom")) return EVerticalAlignment::VAlign_Bottom;
        if (S == TEXT("Fill")) return EVerticalAlignment::VAlign_Fill;
        return {};
    };

    // Reject an unusable token before the slot is touched. A supplied token is judged on what was
    // sent, not on its emptiness: treating an explicit empty string as an omission would apply the
    // other axis while silently discarding what the caller asked for.
    if (bHasHorizontal && !ParseHAlign(Horizontal).IsSet())
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidPropertyValue,
            FString::Printf(TEXT("Unknown horizontal alignment '%s'. Valid values: Left, Center, Right, Fill"), *Horizontal));
    }
    if (bHasVertical && !ParseVAlign(Vertical).IsSet())
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidPropertyValue,
            FString::Printf(TEXT("Unknown vertical alignment '%s'. Valid values: Top, Center, Bottom, Fill"), *Vertical));
    }

    FScopedTransaction Transaction(FText::FromString(
        FString::Printf(TEXT("Cortex: Set Alignment on %s"), *WidgetName)));
    CortexUMGUtils::ModifyWidgetForEdit(WBP, Widget);

    if (Widget->Slot)
    {
        if (!Horizontal.IsEmpty())
        {
            if (TOptional<EHorizontalAlignment> HAlign = ParseHAlign(Horizontal))
            {
                FProperty* Prop = Widget->Slot->GetClass()->FindPropertyByName(TEXT("HorizontalAlignment"));
                if (Prop)
                {
                    *Prop->ContainerPtrToValuePtr<EHorizontalAlignment>(Widget->Slot) = *HAlign;
                }
            }
        }

        if (!Vertical.IsEmpty())
        {
            if (TOptional<EVerticalAlignment> VAlign = ParseVAlign(Vertical))
            {
                FProperty* Prop = Widget->Slot->GetClass()->FindPropertyByName(TEXT("VerticalAlignment"));
                if (Prop)
                {
                    *Prop->ContainerPtrToValuePtr<EVerticalAlignment>(Widget->Slot) = *VAlign;
                }
            }
        }
    }

    FBlueprintEditorUtils::MarkBlueprintAsModified(WBP);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("set"), true);
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    if (!Horizontal.IsEmpty())
    {
        Data->SetStringField(TEXT("horizontal"), Horizontal);
    }
    if (!Vertical.IsEmpty())
    {
        Data->SetStringField(TEXT("vertical"), Vertical);
    }
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::SetSize(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    const bool bHasWidth = Params->HasField(TEXT("width"));
    const bool bHasHeight = Params->HasField(TEXT("height"));
    FString RequestedSizeRule;
    const bool bHasSizeRule = Params->TryGetStringField(TEXT("size_rule"), RequestedSizeRule);
    if (!bHasWidth && !bHasHeight && !bHasSizeRule)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidField,
            TEXT("set_size requires at least one of: width, height, size_rule"));
    }
    if (bHasSizeRule && RequestedSizeRule != TEXT("Fill") && RequestedSizeRule != TEXT("Auto"))
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidPropertyValue,
            FString::Printf(TEXT("Unknown size rule '%s'. Valid values: Fill, Auto"), *RequestedSizeRule));
    }

    FScopedTransaction Transaction(FText::FromString(
        FString::Printf(TEXT("Cortex: Set Size on %s"), *WidgetName)));
    CortexUMGUtils::ModifyWidgetForEdit(WBP, Widget);

    if (USizeBox* SizeBox = Cast<USizeBox>(Widget))
    {
        double Width = 0;
        double Height = 0;
        if (Params->TryGetNumberField(TEXT("width"), Width))
        {
            SizeBox->SetWidthOverride(Width);
        }
        if (Params->TryGetNumberField(TEXT("height"), Height))
        {
            SizeBox->SetHeightOverride(Height);
        }
    }

    FString SizeRule;
    if (Params->TryGetStringField(TEXT("size_rule"), SizeRule) && Widget->Slot)
    {
        const bool bFill = SizeRule == TEXT("Fill");
        const bool bAuto = SizeRule == TEXT("Auto");
        if (bFill || bAuto)
        {
            FProperty* SizeProp = Widget->Slot->GetClass()->FindPropertyByName(TEXT("Size"));
            if (FStructProperty* SizeStructProp = CastField<FStructProperty>(SizeProp))
            {
                void* SizeContainer = SizeStructProp->ContainerPtrToValuePtr<void>(Widget->Slot);
                if (SizeContainer)
                {
                    FProperty* RuleProp = SizeStructProp->Struct->FindPropertyByName(TEXT("SizeRule"));
                    if (FByteProperty* RuleByteProp = CastField<FByteProperty>(RuleProp))
                    {
                        // FSlateChildSize::SizeRule enum values: Automatic=0, Fill=1
                        *RuleByteProp->ContainerPtrToValuePtr<uint8>(SizeContainer) = bFill ? 1 : 0;
                    }
                }
            }
        }

        double FillRatio = 1.0;
        if (Params->TryGetNumberField(TEXT("fill_ratio"), FillRatio))
        {
            FProperty* SizeProp = Widget->Slot->GetClass()->FindPropertyByName(TEXT("Size"));
            if (FStructProperty* SizeStructProp = CastField<FStructProperty>(SizeProp))
            {
                void* SizeContainer = SizeStructProp->ContainerPtrToValuePtr<void>(Widget->Slot);
                if (SizeContainer)
                {
                    FProperty* ValueProp = SizeStructProp->Struct->FindPropertyByName(TEXT("Value"));
                    if (FFloatProperty* ValueFloatProp = CastField<FFloatProperty>(ValueProp))
                    {
                        *ValueFloatProp->ContainerPtrToValuePtr<float>(SizeContainer) = static_cast<float>(FillRatio);
                    }
                }
            }
        }
    }

    FBlueprintEditorUtils::MarkBlueprintAsModified(WBP);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("set"), true);
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::SetVisibility(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));
    const FString VisibilityStr = Params->GetStringField(TEXT("visibility"));

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    static const TMap<FString, ESlateVisibility> VisibilityMap = {
        { TEXT("Visible"), ESlateVisibility::Visible },
        { TEXT("Collapsed"), ESlateVisibility::Collapsed },
        { TEXT("Hidden"), ESlateVisibility::Hidden },
        { TEXT("HitTestInvisible"), ESlateVisibility::HitTestInvisible },
        { TEXT("SelfHitTestInvisible"), ESlateVisibility::SelfHitTestInvisible },
    };

    const ESlateVisibility* Vis = VisibilityMap.Find(VisibilityStr);
    if (!Vis)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidPropertyValue,
            FString::Printf(TEXT("Invalid visibility value: %s"), *VisibilityStr));
    }

    FScopedTransaction Transaction(FText::FromString(
        FString::Printf(TEXT("Cortex: Set Visibility on %s"), *WidgetName)));
    CortexUMGUtils::ModifyWidgetForEdit(WBP, Widget);

    Widget->SetVisibility(*Vis);
    FBlueprintEditorUtils::MarkBlueprintAsModified(WBP);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("set"), true);
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    Data->SetStringField(TEXT("visibility"), VisibilityStr);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::SetProperty(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));
    const FString PropertyPath = Params->GetStringField(TEXT("property_path"));

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    FProperty* Property = nullptr;
    void* ValuePtr = nullptr;
    if (!CortexUMGUtils::ResolvePropertyPath(Widget, PropertyPath, Property, ValuePtr))
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidPropertyPath,
            FString::Printf(TEXT("Property path not found: %s on %s"), *PropertyPath, *Widget->GetClass()->GetName()));
    }

    FScopedTransaction Transaction(FText::FromString(
        FString::Printf(TEXT("Cortex: Set Property %s on %s"), *PropertyPath, *WidgetName)));
    CortexUMGUtils::ModifyWidgetForEdit(WBP, Widget);

    // A refusal carries the serializer's reason (for an unknown enum, the valid names); a write that
    // applied with warnings returns them in the envelope's warnings instead of dropping them.
    TArray<FString> Warnings;
    const TSharedPtr<FJsonValue> JsonValue = Params->TryGetField(TEXT("value"));
    if (JsonValue.IsValid()
        && !FCortexSerializer::JsonToProperty(JsonValue, Property, ValuePtr, Widget, Warnings))
    {
        TSharedPtr<FJsonObject> ErrorDetails;
        if (Warnings.Num() > 0)
        {
            ErrorDetails = MakeShared<FJsonObject>();
            TArray<TSharedPtr<FJsonValue>> WarningValues;
            WarningValues.Reserve(Warnings.Num());
            for (const FString& Warning : Warnings)
            {
                WarningValues.Add(MakeShared<FJsonValueString>(Warning));
            }
            ErrorDetails->SetArrayField(TEXT("warnings"), WarningValues);
        }

        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidPropertyValue,
            Warnings.Num() > 0
                ? FString::Printf(TEXT("Failed to set value for property: %s: %s"),
                    *PropertyPath, *FString::Join(Warnings, TEXT("; ")))
                : FString::Printf(TEXT("Failed to set value for property: %s"), *PropertyPath),
            ErrorDetails);
    }

    FBlueprintEditorUtils::MarkBlueprintAsModified(WBP);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("set"), true);
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    Data->SetStringField(TEXT("property_path"), PropertyPath);
    Data->SetStringField(TEXT("type"), Property->GetCPPType());

    FCortexCommandResult Result = FCortexCommandRouter::Success(Data);
    Result.Warnings = MoveTemp(Warnings);
    return Result;
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::GetProperty(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));
    const FString PropertyPath = Params->GetStringField(TEXT("property_path"));

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    FProperty* Property = nullptr;
    void* ValuePtr = nullptr;
    if (!CortexUMGUtils::ResolvePropertyPath(Widget, PropertyPath, Property, ValuePtr))
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidPropertyPath,
            FString::Printf(TEXT("Property path not found: %s on %s"), *PropertyPath, *Widget->GetClass()->GetName()));
    }
    TSharedPtr<FJsonValue> JsonValue = FCortexSerializer::PropertyToJson(Property, ValuePtr);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    Data->SetStringField(TEXT("property_path"), PropertyPath);
    Data->SetField(TEXT("value"), JsonValue.IsValid() ? JsonValue : MakeShared<FJsonValueNull>());
    if (const FTextProperty* TextProperty = CastField<FTextProperty>(Property))
    {
        const TSharedPtr<FJsonObject> TextJson = FCortexSerializer::TextToJson(
            TextProperty->GetPropertyValue(ValuePtr));
        if (TextJson->HasField(TEXT("string_table")))
        {
            Data->SetObjectField(TEXT("string_table"), TextJson->GetObjectField(TEXT("string_table")));
        }
    }
    Data->SetStringField(TEXT("type"), Property->GetCPPType());
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexUMGWidgetPropertyOps::GetSchema(const TSharedPtr<FJsonObject>& Params)
{
    const FString AssetPath = Params->GetStringField(TEXT("asset_path"));
    const FString WidgetName = Params->GetStringField(TEXT("widget_name"));

    FCortexCommandResult LoadError;
    UWidgetBlueprint* WBP = CortexUMGUtils::LoadWidgetBlueprint(AssetPath, LoadError);
    if (!WBP)
    {
        return LoadError;
    }

    UWidget* Widget = CortexUMGUtils::FindWidgetByName(WBP->WidgetTree, WidgetName);
    if (!Widget)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::WidgetNotFound,
            FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
    }

    FString CategoryFilter;
    Params->TryGetStringField(TEXT("category"), CategoryFilter);

    TArray<TSharedPtr<FJsonValue>> Properties;
    for (TFieldIterator<FProperty> PropIt(Widget->GetClass()); PropIt; ++PropIt)
    {
        FProperty* Prop = *PropIt;
        if (!Prop->HasAnyPropertyFlags(CPF_Edit))
        {
            continue;
        }

        const FString Category = Prop->GetMetaData(TEXT("Category"));
        if (!CategoryFilter.IsEmpty() && Category != CategoryFilter)
        {
            continue;
        }

        TSharedPtr<FJsonObject> PropInfo = MakeShared<FJsonObject>();
        PropInfo->SetStringField(TEXT("path"), Prop->GetName());
        PropInfo->SetStringField(TEXT("type"), Prop->GetCPPType());
        PropInfo->SetStringField(TEXT("category"), Category);
        Properties.Add(MakeShared<FJsonValueObject>(PropInfo));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("widget_name"), WidgetName);
    Data->SetStringField(TEXT("class"), Widget->GetClass()->GetName());
    Data->SetArrayField(TEXT("properties"), Properties);

    // Slot properties are only present when the widget is parented in a panel.
    if (Widget->Slot)
    {
        Data->SetStringField(TEXT("slot_type"), Widget->Slot->GetClass()->GetName());

        TArray<TSharedPtr<FJsonValue>> SlotProperties;
        for (TFieldIterator<FProperty> PropIt(Widget->Slot->GetClass()); PropIt; ++PropIt)
        {
            FProperty* SlotProp = *PropIt;
            if (!SlotProp->HasAnyPropertyFlags(CPF_Edit))
            {
                continue;
            }

            TSharedPtr<FJsonObject> SlotPropInfo = MakeShared<FJsonObject>();
            SlotPropInfo->SetStringField(TEXT("name"),
                FString::Printf(TEXT("slot.%s"), *SlotProp->GetName()));
            SlotPropInfo->SetStringField(TEXT("type"), SlotProp->GetCPPType());

            const FString SlotCategory = SlotProp->GetMetaData(TEXT("Category"));
            if (!SlotCategory.IsEmpty())
            {
                SlotPropInfo->SetStringField(TEXT("category"), SlotCategory);
            }

            if (SlotProp->HasMetaData(TEXT("AdvancedDisplay")))
            {
                SlotPropInfo->SetBoolField(TEXT("advanced"), true);
            }

            SlotProperties.Add(MakeShared<FJsonValueObject>(SlotPropInfo));
        }
        Data->SetArrayField(TEXT("slot_properties"), SlotProperties);
    }

    return FCortexCommandRouter::Success(Data);
}
