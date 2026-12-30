#pragma once

#include "CoreMinimal.h"
#include "Engine/Blueprint.h"
#include "Engine/World.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectIterator.h"

/**
 * Retires a test fixture so that the next garbage collection can take it.
 *
 * It only releases the flags that keep the objects alive. It must not call MarkAsGarbage: a Widget
 * Blueprint marked as garbage leaves its generated classes alive with a garbage ClassGeneratedBy,
 * and garbage collection can crash while it clears that reference (issues 168, 482 and 499).
 */
namespace CortexTest
{
	inline void ReleaseFixtureObject(UObject* Object)
	{
		Object->ClearFlags(RF_Public | RF_Standalone);
		if (UBlueprint* Blueprint = Cast<UBlueprint>(Object))
		{
			// A fixture that is still loaded must not be recompiled by the next PIE start.
			Blueprint->Status = BS_UpToDate;
		}
	}

	/** Takes a fixture asset or its package. Everything in a dedicated package is retired with it. */
	inline void Retire(UObject* Object)
	{
		if (Object == nullptr)
		{
			return;
		}

		// A nested object (a graph, a node) would release its whole package and reset the fixture under test.
		if (!ensureMsgf(Object->IsA<UPackage>() || Object->GetOuter()->IsA<UPackage>(),
				TEXT("Retire takes a fixture asset or its package, not %s"), *Object->GetPathName()))
		{
			return;
		}

		UPackage* Package = Object->IsA<UPackage>() ? CastChecked<UPackage>(Object) : Object->GetPackage();
		if (Package != GetTransientPackage())
		{
			ForEachObjectWithOuter(Package, &ReleaseFixtureObject);
			ReleaseFixtureObject(Package);
			Package->SetDirtyFlag(false);
		}
		ReleaseFixtureObject(Object);
	}

	/** The strong pointer still holds the object; it is collected once the pointer goes away. */
	template <typename ObjectType>
	void Retire(const TStrongObjectPtr<ObjectType>& Object)
	{
		Retire(static_cast<UObject*>(Object.Get()));
	}

	/**
	 * A full purge: every unreferenced object goes, loaded project assets included. Use it instead of
	 * CollectGarbage(RF_NoFlags). The editor initializes each map it loads, and destroying such a world
	 * without cleaning it up trips an engine ensure in whichever test purged it (issue 596), so this
	 * cleans them up first, as the engine does before its own exit purge.
	 */
	inline void CollectAllGarbage()
	{
		for (TObjectIterator<UWorld> It; It; ++It)
		{
			UWorld* World = *It;
			if (World->WorldType == EWorldType::Inactive && World->IsInitialized())
			{
				World->ClearWorldComponents();
				World->CleanupWorld();
			}
		}
		CollectGarbage(RF_NoFlags);
	}
}
