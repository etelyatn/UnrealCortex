#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

class FCortexLevelComponentOps
{
public:
    static FCortexCommandResult ListComponents(const TSharedPtr<FJsonObject>& Params);
    static FCortexCommandResult AddComponent(const TSharedPtr<FJsonObject>& Params);
    static FCortexCommandResult RemoveComponent(const TSharedPtr<FJsonObject>& Params);
    static FCortexCommandResult GetComponentProperty(const TSharedPtr<FJsonObject>& Params);
    static FCortexCommandResult SetComponentProperty(const TSharedPtr<FJsonObject>& Params);

    /** Apply one component property value with the set_component_property contract: Component
     *  Modify, Pre/Post EditChangeProperty, and a render-state refresh. The caller owns the
     *  transaction. Property may be null only when a custom write handler exists. */
    static bool WriteComponentPropertyValue(
        UActorComponent* Component,
        const FString& PropertyName,
        FProperty* Property,
        const TSharedPtr<FJsonValue>& JsonValue,
        TArray<FString>& OutWarnings,
        FCortexCommandResult& OutError);

private:
    /** Handler for properties that need custom write logic (not the generic path). */
    using FPropertyWriteHandler = TFunction<bool(
        UActorComponent* Component,
        const TSharedPtr<FJsonValue>& JsonValue,
        TArray<FString>& OutWarnings
    )>;

    /** Registry of property names that need custom write logic instead of generic path. */
    static const TMap<FName, FPropertyWriteHandler>& GetWriteHandlers();
};
