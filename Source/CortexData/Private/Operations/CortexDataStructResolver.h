#pragma once

#include "CoreMinimal.h"

class UEnum;
class UScriptStruct;

/** Shared UScriptStruct lookup for CortexData commands. */
namespace CortexDataStructResolver
{
	/**
	 * Resolves a struct from a short name (with or without the F prefix) or an object path
	 * such as /Script/Engine.HitResult or /Game/Data/S_Foo.S_Foo. A path under any mounted package root
	 * (/Game, plugin or engine content) that is not loaded yet is loaded only when its package exists on disk
	 * and the Asset Registry classifies the asset as a struct.
	 */
	bool ResolveStructByName(const FString& StructName, UScriptStruct*& OutStruct, FString& OutError);

	/**
	 * Resolves an enum from a native short name (with or without the E prefix), a loaded enum name/path,
	 * or a mounted asset object path such as /Game/Data/Enum_Mode.Enum_Mode. A mounted path is loaded only
	 * when its package exists on disk and the Asset Registry classifies the asset as an enum.
	 */
	bool ResolveEnumByName(const FString& EnumName, UEnum*& OutEnum, FString& OutError);
}
