#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FProperty;
class FJsonValue;
class UClass;
class UObject;
class UWorld;

/** Shared resolution and value helpers of the object commands. */
namespace CortexObjectLocator
{
	/** The play session's world, or nullptr when none is running. */
	UWorld* GetPlayWorld();

	FCortexCommandResult PlaySessionRequiredError();

	/**
	 * Resolves an object path or a live-object selector: player_controller, pawn, game_instance,
	 * game_state or subsystem:<Class>. Returns nullptr and fills OutError otherwise.
	 */
	UObject* ResolveObject(const FString& Path, FCortexCommandResult& OutError);

	/** Resolves a short class name, a /Script class path or a Blueprint asset or class path. */
	UClass* ResolveClass(const FString& Name, FCortexCommandResult& OutError);

	/**
	 * Imports Json into an initialized value of Property: a string as engine import text, anything
	 * else through the serializer. A partial import counts as a failure.
	 */
	bool ImportValue(
		const TSharedPtr<FJsonValue>& Json,
		const FProperty* Property,
		void* ValuePtr,
		UObject* Owner,
		FString& OutError,
		TArray<FString>& OutWarnings);

	/** A single object reference as its plain object path (or None), anything else as export text. */
	FString ExportLiveValue(const FProperty* Property, const void* ValuePtr);
}
