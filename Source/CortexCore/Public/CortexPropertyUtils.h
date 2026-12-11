#pragma once

#include "CoreMinimal.h"

/** Outcome of an extended property-path resolution. */
enum class ECortexPropertyPathStatus : uint8
{
	Ok,
	/** The path syntax is invalid (empty segment, malformed or non-array index). */
	Malformed,
	/** The path is well-formed but a property name, array index or object hop does not exist. */
	NotFound,
};

/**
 * A resolved property path.
 * Property/ValuePtr address the leaf value: for a path ending in an array index the leaf is the
 * array's inner property and ValuePtr is the element address. OwnerObject is the UObject that owns
 * the leaf value after any object-reference hops (the root object when the path stays on it).
 */
struct CORTEXCORE_API FCortexResolvedPropertyPath
{
	FProperty* Property = nullptr;
	void* ValuePtr = nullptr;
	UObject* OwnerObject = nullptr;
	/** Root-to-leaf property chain (array property then its inner property for indexed paths). */
	TArray<FProperty*> Chain;

	/** First chained property that belongs to OwnerObject's class; the property a change event reports. */
	FProperty* GetOwnerRootProperty() const
	{
		UClass* OwnerClass = OwnerObject != nullptr ? OwnerObject->GetClass() : nullptr;
		if (OwnerClass != nullptr)
		{
			for (FProperty* Candidate : Chain)
			{
				UClass* CandidateOwnerClass = Cast<UClass>(Candidate->GetOwnerStruct());
				if (CandidateOwnerClass != nullptr && OwnerClass->IsChildOf(CandidateOwnerClass))
				{
					return Candidate;
				}
			}
		}
		return Property;
	}
};

/**
 * Shared property path resolution utility.
 * Resolves dot-delimited property paths on UObject instances.
 */
class CORTEXCORE_API FCortexPropertyUtils
{
public:
	/**
	 * Resolve a dot-delimited property path to a property and value pointer.
	 * This legacy grammar traverses struct members and object references and does not accept
	 * array indices; existing domain callers keep their documented path grammar.
	 *
	 * @param Object        The UObject to resolve against
	 * @param PropertyPath  Dot-delimited path (for example, "bHidden")
	 * @param OutProperty   [out] The resolved FProperty
	 * @param OutValuePtr   [out] Pointer to the property's value
	 * @return true if resolved successfully
	 */
	static bool ResolvePropertyPath(UObject* Object, const FString& PropertyPath, FProperty*& OutProperty, void*& OutValuePtr);

	/**
	 * Resolve a path that may also index arrays (`Name[2].Field`).
	 * Returns a status that separates malformed syntax from a missing name/index and reports the
	 * leaf property, its value, the owning UObject after object hops and the property chain.
	 */
	static ECortexPropertyPathStatus ResolvePropertyPathExtended(
		UObject* Object,
		const FString& PropertyPath,
		FCortexResolvedPropertyPath& Out);
};
