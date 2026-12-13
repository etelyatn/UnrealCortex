#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class AActor;
class FJsonObject;
class UNiagaraComponent;
class UWorld;

/** Actor/world/component resolution shared by niagara.list_component_vars and niagara.set_component_var. */
struct FCortexNiagaraComponentAccess
{
	/** Resolves world (auto = PIE first, else editor) and an actor by label, name or path. */
	static bool ResolveWorldAndActor(
		const TSharedPtr<FJsonObject>& Params,
		UWorld*& OutWorld,
		AActor*& OutActor,
		FCortexCommandResult& OutError);

	/** Resolves the actor's Niagara component, by name when given, else the only one. */
	static UNiagaraComponent* FindComponent(
		AActor* Actor,
		const FString& Selector,
		FCortexCommandResult& OutError);

	/** Normalizes a user parameter name to the namespaced "User.Foo" form. */
	static FString NormalizeUserParameterName(const FString& Name);
};
