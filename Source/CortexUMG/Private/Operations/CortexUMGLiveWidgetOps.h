#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

/**
 * Key funcs for flattened field paths: FString's defaults hash and compare case-insensitively, which would
 * alias a key renamed only by case (Title -> TITLE).
 */
struct FCortexLiveWidgetPathKeyFuncs : TDefaultMapKeyFuncs<FString, TSharedPtr<FJsonValue>, false>
{
    static bool Matches(const FString& A, const FString& B)
    {
        return A.Equals(B, ESearchCase::CaseSensitive);
    }

    template <typename ComparableKey>
    static bool Matches(const FString& A, ComparableKey B)
    {
        return A.Equals(B, ESearchCase::CaseSensitive);
    }

    static uint32 GetKeyHash(const FString& Key)
    {
        return FCrc::StrCrc32(*Key);
    }

    template <typename ComparableKey>
    static uint32 GetKeyHash(ComparableKey Key)
    {
        return FCrc::StrCrc32(*FString(Key));
    }
};

/** Flattened path -> leaf value, with case-sensitive paths. */
using FCortexLiveWidgetPathMap = TMap<FString, TSharedPtr<FJsonValue>, FDefaultSetAllocator, FCortexLiveWidgetPathKeyFuncs>;

/**
 * Runtime (PIE) readback of live UserWidget instances and label-keyed snapshot/diff of that readback.
 * All three commands require the PIE world (diff additionally reads the stored snapshot first); none
 * mutates an asset. Snapshots are plain JSON files under Saved/Cortex/WidgetSnapshots.
 */
class FCortexUMGLiveWidgetOps
{
public:
    static void Shutdown();

    /** The live ref's rectangle in the first local player's PIE viewport pixels (editor.capture_screenshot widget). */
    static bool ResolveViewportRect(const FString& Ref, FIntRect& OutRect, FCortexCommandResult& OutError);
    static FCortexCommandResult GetLiveWidgets(
        const TSharedPtr<FJsonObject>& Params,
        FDeferredResponseCallback DeferredCallback = nullptr);
    static FCortexCommandResult SnapshotLiveWidgets(
        const TSharedPtr<FJsonObject>& Params,
        FDeferredResponseCallback DeferredCallback = nullptr);
    static FCortexCommandResult DiffLiveWidgets(const TSharedPtr<FJsonObject>& Params);

    /**
     * umg.record_live_widgets: samples the get_live_widgets readback every frame for `duration` seconds (or
     * until the `until` leaf equals its value) and answers with the initial values and the timestamped
     * transitions (a leaf appearing, changing or vanishing). Deferred; requires PIE; read-only.
     */
    static FCortexCommandResult RecordLiveWidgets(
        const TSharedPtr<FJsonObject>& Params,
        FDeferredResponseCallback DeferredCallback = nullptr);

    /**
     * umg.get_live_tree: the viewport-managed live UUserWidget roots for one PIE local player, walked
     * depth-first with bounded depth/max_nodes, geometry, effective enabled/focus state, text and a
     * stable live ref per emitted node. Requires PIE; read-only.
     */
    static FCortexCommandResult GetLiveTree(const TSharedPtr<FJsonObject>& Params);

    /**
     * umg.find_live: filter the same live population by name/class/text/visible_only, with a bounded
     * match count and the same stable refs as get_live_tree. Requires PIE; read-only.
     */
    static FCortexCommandResult FindLive(const TSharedPtr<FJsonObject>& Params);

    /**
     * umg.act: hit-tested input on a live widget ref. Pointer actions resolve and hit-test before
     * sending, press now and dispatch the release on the next core tick, then answer the deferred
     * callback; focus/type/scroll answer synchronously. Refusals are successful results with
     * refused=true so the blocker identity travels with them.
     */
    static FCortexCommandResult Act(
        const TSharedPtr<FJsonObject>& Params,
        FDeferredResponseCallback DeferredCallback = nullptr);

    /**
     * Flattens a JSON value into leaf entries keyed by field path: object members join with '.', array elements
     * index as `[i]`, and '.', '[', ']' and '\\' inside object keys are backslash-escaped so a literal key "a.b"
     * never aliases the nested path a -> b. An empty object or array is kept as a leaf (an empty container value).
     * Key is the prefix of the value itself. Exposed for the unit tests.
     */
    static void FlattenValue(const FString& Key, const TSharedPtr<FJsonValue>& Value, FCortexLiveWidgetPathMap& Out);

    /**
     * Equality of two flattened leaves: same JSON type and value; strings compare case-sensitively, numbers
     * exactly (NaN equals NaN); empty-container leaves equal only the same container type.
     */
    static bool LeavesEqual(const TSharedPtr<FJsonValue>& A, const TSharedPtr<FJsonValue>& B);
};
