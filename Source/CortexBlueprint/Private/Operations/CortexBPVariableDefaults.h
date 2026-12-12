#pragma once

#include "CoreMinimal.h"

class UBlueprint;

/**
 * CDO text helpers shared by Blueprint commands that carry a variable's compiled default through a
 * compile or restore it after a recovery compile. A named namespace keeps one definition of each helper
 * in unity builds, where every anonymous-namespace function of a merged translation unit shares one scope.
 */
namespace CortexBPVariableDefaults
{
	/** The CDO value of a Blueprint variable's compiled property, in the export format. */
	FString ReadCdoText(UBlueprint* Blueprint, FName Name, bool& bOutValid);

	/** Imports Text into the compiled property's CDO value; false when the property is absent or the text does not fit. */
	bool WriteCdoText(UBlueprint* Blueprint, FName Name, const FString& Text);
}
