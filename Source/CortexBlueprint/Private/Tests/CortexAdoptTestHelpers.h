#pragma once

#include "CoreMinimal.h"

#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"
#include "CortexTestRetire.h"

/** Shared Blueprint fixture helpers for the native member adoption test suites. */
namespace CortexAdoptTest
{
	/**
	 * Creates and compiles a transient-content Blueprint under /Game/Temp. PackageStem, when given,
	 * is used verbatim (suffixed with a random id) so two Blueprints can share an asset name.
	 */
	inline UBlueprint* MakeBlueprint(
		const TCHAR* AssetName,
		UClass* Parent,
		const TCHAR* PackageStem = nullptr,
		UClass* BlueprintClass = nullptr)
	{
		const FString Stem = PackageStem != nullptr ? FString(PackageStem) : FString(AssetName);
		UPackage* Package = CreatePackage(*FString::Printf(
			TEXT("/Game/Temp/%s_%s"), *Stem, *FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8)));
		UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
			Parent,
			Package,
			FName(AssetName),
			BPTYPE_Normal,
			BlueprintClass != nullptr ? BlueprintClass : UBlueprint::StaticClass(),
			UBlueprintGeneratedClass::StaticClass());
		if (Blueprint != nullptr)
		{
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
		}
		return Blueprint;
	}

	/**
	 * Invariant for every migration fixture: the guarded runs, undo and rollback leave editor transaction records that name the
	 * fixture's classes, graphs and reinstanced instances. Those records keep the objects alive, so the undo/redo history is
	 * emptied FIRST and the retired fixture can be collected.
	 */
	inline void ResetUndoHistory()
	{
		if (GEditor != nullptr && GEditor->Trans != nullptr)
		{
			GEditor->Trans->Reset(FText::FromString(TEXT("Retire migration test fixture")));
		}
	}

	/** Retires the Blueprint and its package so the next garbage collection takes them. */
	inline void Discard(UBlueprint* Blueprint)
	{
		if (Blueprint != nullptr)
		{
			ResetUndoHistory();
			CortexTest::Retire(Blueprint);
		}
	}
}
