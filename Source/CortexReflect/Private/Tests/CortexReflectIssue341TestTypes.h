#pragma once

#include "CoreMinimal.h"

#include "UObject/Object.h"

#include "CortexReflectIssue341TestTypes.generated.h"

/** Test-only native root for issue 341 item 3: a class whose only real child is one Blueprint. */
UCLASS(Blueprintable)
class UCortexReflectIssue341Root : public UObject
{
	GENERATED_BODY()
};
