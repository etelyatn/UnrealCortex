#include "Operations/CortexLevelQueryOps.h"

#include "CortexLevelUtils.h"
#include "CortexTypes.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/Selection.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"

namespace
{
    const TCHAR* const InvalidRegionFilterMessage = TEXT(
        "Invalid region filter; expected {\"type\":\"box\",\"center\":[x,y,z],\"extent\":[x,y,z]} "
        "or {\"type\":\"sphere\",\"center\":[x,y,z],\"radius\":N}, with 3-element numeric vectors");

    struct FRegionFilter
    {
        bool bEnabled = false;
        bool bSphere = false;
        FVector Center = FVector::ZeroVector;
        FVector Extent = FVector::ZeroVector;
        float Radius = 0.0f;
    };

    bool ParseRegionFilter(const TSharedPtr<FJsonObject>& Params, FRegionFilter& OutRegion)
    {
        const TSharedPtr<FJsonObject>* RegionObj = nullptr;
        if (!Params.IsValid() || !Params->TryGetObjectField(TEXT("region"), RegionObj) || !RegionObj || !RegionObj->IsValid())
        {
            return true;
        }

        FString Type;
        if (!(*RegionObj)->TryGetStringField(TEXT("type"), Type))
        {
            return false;
        }

        Type = Type.ToLower();
        OutRegion.bEnabled = true;

        if (Type == TEXT("sphere"))
        {
            OutRegion.bSphere = true;
            if (!FCortexLevelUtils::ParseVectorField(*RegionObj, TEXT("center"), OutRegion.Center))
            {
                return false;
            }
            double Radius = 0.0;
            if (!(*RegionObj)->TryGetNumberField(TEXT("radius"), Radius))
            {
                return false;
            }
            OutRegion.Radius = static_cast<float>(Radius);
            return true;
        }

        if (Type == TEXT("box"))
        {
            OutRegion.bSphere = false;
            if (!FCortexLevelUtils::ParseVectorField(*RegionObj, TEXT("center"), OutRegion.Center))
            {
                return false;
            }
            if (!FCortexLevelUtils::ParseVectorField(*RegionObj, TEXT("extent"), OutRegion.Extent))
            {
                return false;
            }
            return true;
        }

        return false;
    }

    bool PassesTagsFilter(AActor* Actor, const TArray<FString>& RequiredTags)
    {
        for (const FString& Tag : RequiredTags)
        {
            if (!Actor->Tags.Contains(FName(*Tag)))
            {
                return false;
            }
        }
        return true;
    }

    bool PassesRegionFilter(AActor* Actor, const FRegionFilter& Region)
    {
        if (!Region.bEnabled)
        {
            return true;
        }

        const FVector Location = Actor->GetActorLocation();
        if (Region.bSphere)
        {
            return FVector::DistSquared(Location, Region.Center) <= FMath::Square(Region.Radius);
        }

        const FVector Delta = Location - Region.Center;
        return FMath::Abs(Delta.X) <= Region.Extent.X &&
            FMath::Abs(Delta.Y) <= Region.Extent.Y &&
            FMath::Abs(Delta.Z) <= Region.Extent.Z;
    }


    TSharedPtr<FJsonObject> ToSummary(AActor* Actor)
    {
        return FCortexLevelUtils::SerializeActorSummary(Actor);
    }

    /** Longest contiguous [A-Za-z0-9_] run in a pattern; the literal core a caller most likely meant. */
    FString LongestLiteralRun(const FString& Pattern)
    {
        FString Best;
        FString Run;
        for (const TCHAR Character : Pattern)
        {
            if (FChar::IsAlnum(Character) || Character == TEXT('_'))
            {
                Run.AppendChar(Character);
                continue;
            }

            if (Run.Len() > Best.Len())
            {
                Best = Run;
            }
            Run.Reset();
        }

        if (Run.Len() > Best.Len())
        {
            Best = Run;
        }
        return Best;
    }

    bool MatchesLiteralSubstring(AActor* Actor, const FString& Needle)
    {
        return Actor->GetActorLabel().Contains(Needle, ESearchCase::IgnoreCase)
            || Actor->GetName().Contains(Needle, ESearchCase::IgnoreCase);
    }

    /** Trims trailing separators from a folder filter; component matching is case-insensitive. */
    FString NormalizeFolderFilter(const FString& Folder)
    {
        FString Normalized = Folder;
        while (Normalized.EndsWith(TEXT("/")))
        {
            Normalized.LeftChopInline(1);
        }
        return Normalized;
    }
}


TArray<AActor*> FCortexLevelQueryOps::CollectFilteredActors(
    UWorld* World,
    const TSharedPtr<FJsonObject>& Params,
    FCortexCommandResult& OutError,
    int32 MaxScanCount,
    bool* bOutScanTruncated)
{
    FString ClassFilter;
    Params->TryGetStringField(TEXT("class"), ClassFilter);

    UClass* FilterClass = nullptr;
    if (!ClassFilter.IsEmpty())
    {
        FilterClass = FCortexLevelUtils::ResolveActorClass(ClassFilter, OutError);
        if (!FilterClass)
        {
            return {};
        }
    }

    TArray<FString> RequiredTags;
    const TArray<TSharedPtr<FJsonValue>>* TagArray = nullptr;
    if (Params->TryGetArrayField(TEXT("tags"), TagArray) && TagArray)
    {
        for (const TSharedPtr<FJsonValue>& Tag : *TagArray)
        {
            RequiredTags.Add(Tag->AsString());
        }
    }

    FString FolderFilter;
    Params->TryGetStringField(TEXT("folder"), FolderFilter);
    const bool bHasFolderFilter = !FolderFilter.IsEmpty();
    FolderFilter = NormalizeFolderFilter(FolderFilter);
    if (bHasFolderFilter && FolderFilter.IsEmpty())
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidField,
            TEXT("'folder' must name a World Outliner folder; a value of only '/' is not a folder"));
        return {};
    }

    bool bRecursiveFolder = true;
    Params->TryGetBoolField(TEXT("recursive"), bRecursiveFolder);
    const FString FolderPrefix = FolderFilter.IsEmpty() ? FString() : FolderFilter + TEXT("/");

    FRegionFilter Region;
    if (!ParseRegionFilter(Params, Region))
    {
        OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, InvalidRegionFilterMessage);
        return {};
    }

    TArray<AActor*> Actors;
    int32 ScannedCount = 0;

    for (TActorIterator<AActor> It(World, FilterClass ? FilterClass : AActor::StaticClass()); It; ++It)
    {
        if (++ScannedCount > MaxScanCount)
        {
            if (bOutScanTruncated != nullptr)
            {
                *bOutScanTruncated = true;
            }
            break;
        }

        AActor* Actor = *It;
        if (!IsValid(Actor))
        {
            continue;
        }

        if (!RequiredTags.IsEmpty() && !PassesTagsFilter(Actor, RequiredTags))
        {
            continue;
        }

        if (!FolderFilter.IsEmpty())
        {
            const FString ActorFolder = Actor->GetFolderPath().ToString();
            const bool bFolderMatch = ActorFolder.Equals(FolderFilter, ESearchCase::IgnoreCase)
                || (bRecursiveFolder && ActorFolder.StartsWith(FolderPrefix, ESearchCase::IgnoreCase));
            if (!bFolderMatch)
            {
                continue;
            }
        }

        if (!PassesRegionFilter(Actor, Region))
        {
            continue;
        }

        Actors.Add(Actor);
    }

    Actors.Sort([](const AActor& A, const AActor& B)
    {
        return A.GetActorLabel() < B.GetActorLabel();
    });

    return Actors;
}

FCortexCommandResult FCortexLevelQueryOps::ListActors(const TSharedPtr<FJsonObject>& Params)
{
    if (!Params.IsValid())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params"));
    }

    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::ResolveWorld(Params, Error);
    if (!World)
    {
        return Error;
    }

    TArray<AActor*> Actors = CollectFilteredActors(World, Params, Error);
    if (!Error.ErrorCode.IsEmpty())
    {
        return Error;
    }

    int32 Offset = 0;
    int32 Limit = 100;
    Params->TryGetNumberField(TEXT("offset"), Offset);
    Params->TryGetNumberField(TEXT("limit"), Limit);

    Offset = FMath::Max(0, Offset);
    Limit = FMath::Clamp(Limit, 1, 1000);

    const int32 Total = Actors.Num();
    const int32 End = FMath::Min(Total, Offset + Limit);

    TArray<TSharedPtr<FJsonValue>> Results;
    for (int32 Index = Offset; Index < End; ++Index)
    {
        Results.Add(MakeShared<FJsonValueObject>(ToSummary(Actors[Index])));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetArrayField(TEXT("actors"), Results);
    Data->SetNumberField(TEXT("count"), Results.Num());
    Data->SetNumberField(TEXT("total"), Total);
    Data->SetNumberField(TEXT("offset"), Offset);
    Data->SetNumberField(TEXT("limit"), Limit);

    FString FolderFilter;
    if (Params->TryGetStringField(TEXT("folder"), FolderFilter) && !FolderFilter.IsEmpty())
    {
        bool bRecursiveFolder = true;
        Params->TryGetBoolField(TEXT("recursive"), bRecursiveFolder);
        Data->SetStringField(TEXT("folder"), NormalizeFolderFilter(FolderFilter));
        Data->SetBoolField(TEXT("recursive"), bRecursiveFolder);
    }
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexLevelQueryOps::FindActors(const TSharedPtr<FJsonObject>& Params)
{
    if (!Params.IsValid())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params"));
    }

    FString RequestedPattern;
    if (!Params->TryGetStringField(TEXT("pattern"), RequestedPattern) || RequestedPattern.IsEmpty())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required parameter: pattern"));
    }

    const bool bExplicitWildcard =
        RequestedPattern.Contains(TEXT("*")) || RequestedPattern.Contains(TEXT("?"));
    FString Pattern = RequestedPattern;
    if (!bExplicitWildcard)
    {
        Pattern = FString::Printf(TEXT("*%s*"), *RequestedPattern);
    }

    bool bIncludeComponents = false;
    Params->TryGetBoolField(TEXT("include_components"), bIncludeComponents);

    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::ResolveWorld(Params, Error);
    if (!World)
    {
        return Error;
    }

    TArray<TSharedPtr<FJsonValue>> Matches;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor = *It;
        if (!IsValid(Actor))
        {
            continue;
        }

        const FString Label = Actor->GetActorLabel();
        const FString Name = Actor->GetName();
        if (Label.MatchesWildcard(Pattern) || Name.MatchesWildcard(Pattern))
        {
            TSharedPtr<FJsonObject> Summary = ToSummary(Actor);
            if (bIncludeComponents)
            {
                FCortexLevelUtils::AppendComponentSummary(Actor, Summary);
            }
            Matches.Add(MakeShared<FJsonValueObject>(Summary));
        }
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetArrayField(TEXT("matches"), Matches);
    Data->SetNumberField(TEXT("count"), Matches.Num());
    Data->SetStringField(TEXT("pattern"), Pattern);
    Data->SetStringField(TEXT("matched_by"), bExplicitWildcard ? TEXT("wildcard") : TEXT("substring"));

    if (Matches.Num() == 0)
    {
        const TCHAR* const GenericHint = TEXT(
            "No matches. Matching is wildcard-based (* and ?, case-insensitive) and a pattern without "
            "wildcards is a substring; punctuation is literal, so this is not a regex. Check the spelling "
            "or list the level with list_actors.");
        FString Hint = GenericHint;

        // A regex-style pattern commonly leaves a literal core that does match; offer the substring
        // pattern a caller most likely meant instead of only an empty result.
        const FString LiteralRun = LongestLiteralRun(RequestedPattern);
        if (LiteralRun.Len() >= 2 && !LiteralRun.Equals(RequestedPattern, ESearchCase::IgnoreCase))
        {
            int32 SubstringMatches = 0;
            for (TActorIterator<AActor> It(World); It; ++It)
            {
                if (IsValid(*It) && MatchesLiteralSubstring(*It, LiteralRun))
                {
                    ++SubstringMatches;
                }
            }

            if (SubstringMatches > 0)
            {
                const FString SuggestedPattern = FString::Printf(TEXT("*%s*"), *LiteralRun);
                Data->SetStringField(TEXT("suggested_pattern"), SuggestedPattern);
                Hint = FString::Printf(
                    TEXT("No matches. Matching is wildcard-based (* and ?, case-insensitive), not regex: "
                         "punctuation in '%s' is literal. %d actor(s) match the substring '%s'; try pattern '%s'."),
                    *RequestedPattern,
                    SubstringMatches,
                    *LiteralRun,
                    *SuggestedPattern);
            }
        }

        Data->SetStringField(TEXT("hint"), Hint);
    }
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexLevelQueryOps::GetBounds(const TSharedPtr<FJsonObject>& Params)
{
    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::ResolveWorld(Params, Error);
    if (!World)
    {
        return Error;
    }

    bool bScanTruncated = false;
    TArray<AActor*> Actors = CollectFilteredActors(
        World, Params ? Params : MakeShared<FJsonObject>(), Error, /*MaxScanCount=*/10000, &bScanTruncated);
    if (!Error.ErrorCode.IsEmpty())
    {
        return Error;
    }

    if (Actors.Num() == 0)
    {
        // A cut scan is not a definitive "no actors": matches may exist beyond the cap.
        if (bScanTruncated)
        {
            TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
            Details->SetBoolField(TEXT("scan_truncated"), true);
            return FCortexCommandRouter::Error(
                CortexErrorCodes::ActorNotFound,
                FString::Printf(
                    TEXT("No actors matched the filters within the first %d scanned actors; the scan was truncated, so matches may exist beyond the cap"),
                    10000),
                Details);
        }
        return FCortexCommandRouter::Error(CortexErrorCodes::ActorNotFound, TEXT("No actors matched filters"));
    }

    bool bIncludeActors = false;
    if (Params.IsValid())
    {
        Params->TryGetBoolField(TEXT("include_actors"), bIncludeActors);
    }

    FBox Union(ForceInit);
    TArray<TSharedPtr<FJsonValue>> ActorBounds;
    if (bIncludeActors)
    {
        ActorBounds.Reserve(Actors.Num());
    }

    for (AActor* Actor : Actors)
    {
        // World-space geometry bounds: registered primitive components, non-colliding included,
        // through the virtual so per-class overrides (e.g. ALevelBounds) are honored.
        FBox ActorBox = Actor->GetComponentsBoundingBox(/*bNonColliding=*/true);
        if (!ActorBox.IsValid)
        {
            const FVector Location = Actor->GetActorLocation();
            ActorBox = FBox(Location, Location);
        }

        Union += ActorBox;

        if (bIncludeActors)
        {
            TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
            Entry->SetStringField(TEXT("name"), Actor->GetName());
            Entry->SetStringField(TEXT("label"), Actor->GetActorLabel());
            Entry->SetStringField(TEXT("class"), Actor->GetClass()->GetName());
            FCortexLevelUtils::SetVectorArray(Entry, TEXT("min"), ActorBox.Min);
            FCortexLevelUtils::SetVectorArray(Entry, TEXT("max"), ActorBox.Max);
            FCortexLevelUtils::SetVectorArray(Entry, TEXT("extent"), ActorBox.GetExtent());
            ActorBounds.Add(MakeShared<FJsonValueObject>(Entry));
        }
    }

    const FVector Min = Union.Min;
    const FVector Max = Union.Max;

    const FVector Center = (Min + Max) * 0.5f;
    const FVector Extent = (Max - Min) * 0.5f;

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    FCortexLevelUtils::SetVectorArray(Data, TEXT("min"), Min);
    FCortexLevelUtils::SetVectorArray(Data, TEXT("max"), Max);
    FCortexLevelUtils::SetVectorArray(Data, TEXT("center"), Center);
    FCortexLevelUtils::SetVectorArray(Data, TEXT("extent"), Extent);
    Data->SetNumberField(TEXT("actor_count"), Actors.Num());
    Data->SetBoolField(TEXT("scan_truncated"), bScanTruncated);
    if (bIncludeActors)
    {
        Data->SetArrayField(TEXT("actors"), ActorBounds);
    }
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexLevelQueryOps::SelectActors(const TSharedPtr<FJsonObject>& Params)
{
    if (!GEditor)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("GEditor unavailable"));
    }

    if (!Params.IsValid())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params"));
    }

    const TArray<TSharedPtr<FJsonValue>>* ActorValues = nullptr;
    if (!Params->TryGetArrayField(TEXT("actors"), ActorValues) || !ActorValues)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required parameter: actors"));
    }

    bool bAdd = false;
    Params->TryGetBoolField(TEXT("add"), bAdd);

    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(Error);
    if (!World)
    {
        return Error;
    }

    if (!bAdd)
    {
        GEditor->SelectNone(false, true, false);
    }

    TArray<TSharedPtr<FJsonValue>> Selected;
    for (const TSharedPtr<FJsonValue>& Value : *ActorValues)
    {
        const FString Identifier = Value->AsString();
        FCortexCommandResult FindError;
        AActor* Actor = FCortexLevelUtils::FindActorByLabelOrPath(World, Identifier, FindError);
        if (!Actor)
        {
            continue;
        }

        GEditor->SelectActor(Actor, true, false, true);
        Selected.Add(MakeShared<FJsonValueObject>(ToSummary(Actor)));
    }

    GEditor->NoteSelectionChange();

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetArrayField(TEXT("selection"), Selected);
    Data->SetNumberField(TEXT("count"), Selected.Num());
    Data->SetNumberField(TEXT("selected_count"), Selected.Num());
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexLevelQueryOps::GetSelection(const TSharedPtr<FJsonObject>& Params)
{
    (void)Params;

    if (!GEditor)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("GEditor unavailable"));
    }

    USelection* Selection = GEditor->GetSelectedActors();
    if (!Selection)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("Selection unavailable"));
    }

    TArray<TSharedPtr<FJsonValue>> Actors;
    for (FSelectionIterator It(*Selection); It; ++It)
    {
        AActor* Actor = Cast<AActor>(*It);
        if (!IsValid(Actor))
        {
            continue;
        }

        Actors.Add(MakeShared<FJsonValueObject>(ToSummary(Actor)));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetArrayField(TEXT("selection"), Actors);
    Data->SetNumberField(TEXT("count"), Actors.Num());
    return FCortexCommandRouter::Success(Data);
}
