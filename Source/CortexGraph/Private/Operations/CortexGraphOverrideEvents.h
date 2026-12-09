#pragma once

#include "CoreMinimal.h"

class FJsonValue;
class UBlueprint;
class UEdGraphNode;

/**
 * Pre-flight facts for override events (K2Node_Event with bOverrideFunction) that graph.remove_nodes is about to remove.
 * Informational only: it never blocks the removal and never mutates or loads anything.
 */
class FCortexGraphOverrideEvents
{
public:
	/**
	 * One `override_events` entry per override event in Removed: function (resolved on a copy of the event reference, the
	 * live node is never rewritten), declaration_resolved, declared_in, native_declaration, overridable (the resolved
	 * declaration is a Blueprint event, so the node really overrides something), has_native_default (only claimed for an
	 * overridable declaration whose removal falls back to a reachable native `_Implementation`),
	 * blueprint_callers (loaded call nodes whose dispatch class is this Blueprint's class or a subclass: a self/target
	 * call scope, the owning Blueprint's parent class for a parent-function call, or the class of the pin linked into
	 * the call's self pin when that pin is linked; nodes in Removed excluded; empty for an unresolved declaration),
	 * blueprint_callers_complete (true only when every candidate caller package — this Blueprint's package, its
	 * derived Blueprint packages, and their referencers — is loaded and the declaration resolved),
	 * unloaded_referencer_count, unloaded_referencers and native_callers ("not_enumerable"). Empty when Removed holds
	 * no override event.
	 */
	static TArray<TSharedPtr<FJsonValue>> Describe(UBlueprint* Blueprint, const TArray<UEdGraphNode*>& Removed);
};
