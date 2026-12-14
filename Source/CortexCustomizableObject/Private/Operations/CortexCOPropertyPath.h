#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class FProperty;
class UEdGraphNode;
class UObject;
class UClass;

namespace CortexCO
{
	enum class ECortexCOPathStatus : uint8
	{
		Ok,
		Malformed,
		NotFound,
	};

	struct FResolvedCOProperty
	{
		const FProperty* LeafProperty = nullptr;
		void* ValuePtr = nullptr;
		TArray<const FProperty*> Chain;
		TMap<FString, int32> ArrayIndices;
		const FProperty* RootProperty = nullptr;
	};

	/**
	 * Resolve a property path on a node: dot-delimited struct members and TArray indices only.
	 * Never follows UObject reference hops. Denied structural fields return NotFound with Reason=denied.
	 */
	ECortexCOPathStatus ResolveNodePropertyPath(
		UEdGraphNode* Node,
		const FString& Path,
		FResolvedCOProperty& OutResolved,
		FString& OutReason);

	bool IsEditableProperty(const FProperty* Property);
	bool IsDeniedStructuralProperty(const FString& RootPropertyName);
	bool IsSafePropertyType(const FProperty* Property, FString& OutReason, bool bTopLevel = true);
	bool ValidateJsonPropertyValue(
		const FProperty* Property,
		const TSharedPtr<FJsonValue>& JsonValue,
		FString& OutErrorCode,
		FString& OutError);
	bool CheckNumericClampMetadata(
		const FProperty* Property,
		const TSharedPtr<FJsonValue>& JsonValue,
		FString& OutError);
	bool ResolveObjectReferencePath(
		const FString& ObjectPath,
		UClass* ExpectedClass,
		UObject*& OutObject,
		FString& OutErrorCode,
		FString& OutError);
}
