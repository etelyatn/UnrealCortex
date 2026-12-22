#pragma once

#include "CoreMinimal.h"
#include "CortexSTCompat.h"
#include "CortexSTTypes.h"
#include "CortexTypes.h"

class FJsonObject;
class UStateTreeEditorData;
struct FStateTreeTransition;

// RequiredEvent payloads, delays and delegate listeners are authored from UE 5.6.
#define CORTEXST_HAS_TRANSITION_DEPTH (!UE_VERSION_OLDER_THAN(5, 6, 0))

/** The transition params add_transition and set_transition_properties share, and their readback. */
namespace CortexSTTransition
{
/** Every param Apply reads: the set_transition_properties whitelist. */
const TArray<FString>& PatchFields();

FCortexCommandResult InvalidField(const FString& Message, const TArray<FString>& AllowedFields = {});

/** A state named by exactly one of the two params; with neither, the root when bDefaultToRoot. */
bool ResolveStateBySelector(
	const FCortexSTAssetContext& Context,
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* IdField,
	const TCHAR* PathField,
	bool bDefaultToRoot,
	FCortexSTStateRef& OutState,
	FCortexCommandResult& OutError);

/**
 * Parses Params onto Draft (a copy of the transition) and refuses a result the compiler would reject.
 * On failure Draft is partly written and must be discarded. The listener binding named by `delegate` is not written here.
 */
bool Apply(
	const FCortexSTAssetContext& Context,
	const TSharedPtr<FJsonObject>& Params,
	bool bHasStoredListener,
	FStateTreeTransition& Draft,
	FCortexCommandResult& OutError);

bool HasStoredListener(const UStateTreeEditorData& EditorData, const FGuid& TransitionId);

/** target, delay, required_event, delegate, reactivate_target_state and payloads of one transition. */
void AppendReadback(const UStateTreeEditorData* EditorData, const FStateTreeTransition& Transition, FJsonObject& Out);
}
