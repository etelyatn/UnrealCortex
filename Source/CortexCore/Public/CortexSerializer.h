
#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

enum class ECortexSerializationPolicyLabel : uint8
{
	ReflectedRead,
	ExportableRead
};

enum class ECortexSerializationSeverity : uint8
{
	Warning,
	Error
};

struct CORTEXCORE_API FCortexSerializationIssue
{
	FString Field;
	FString Issue;
	FString Code;
	ECortexSerializationSeverity Severity = ECortexSerializationSeverity::Warning;
	bool bDegraded = false;
	bool bOmitted = false;
};

struct CORTEXCORE_API FCortexSerializationPolicy
{
	ECortexSerializationPolicyLabel Label = ECortexSerializationPolicyLabel::ReflectedRead;
	bool bIncludeTextMetadata = true;
	int32 MaxDepth = 8;
	bool bExpandInstancedSubobjects = false;
	TFunction<bool(const FProperty*)> PropertyAdmissionRule;

	bool ShouldAdmitProperty(const FProperty* Property) const
	{
		return Property != nullptr && (!PropertyAdmissionRule || PropertyAdmissionRule(Property));
	}
};

struct CORTEXCORE_API FCortexPropertySerializationResult
{
	TSharedPtr<FJsonValue> JsonValue;
	TArray<FCortexSerializationIssue> Issues;
	bool bPartial = false;
};

class CORTEXCORE_API FCortexSerializer
{
public:
	/** Deep serialize a UObject using a policy-driven recursive property admission rule. */
	static FCortexPropertySerializationResult ObjectToJsonDeep(const UObject* Object, const FCortexSerializationPolicy& Policy);

	/** Deep serialize a UStruct instance using a policy-driven recursive property admission rule. */
	static FCortexPropertySerializationResult StructToJsonDeep(const UStruct* StructType, const void* StructData, const FCortexSerializationPolicy& Policy);

	/** Deep serialize a single FProperty value. FieldPath is used for structured diagnostics. */
	static FCortexPropertySerializationResult PropertyToJsonDeep(const FProperty* Property, const void* ValuePtr, const FCortexSerializationPolicy& Policy, const FString& FieldPath);

	/** Serialize the recursive difference between a property value and an inherited baseline value.
	 *  Identical values produce no JSON value at all. Struct values recurse into the members of the
	 *  same struct type, so equal members are omitted instead of restated; arrays, sets, maps, object
	 *  identities and scalars are compared whole and serialized atomically through PropertyToJsonDeep.
	 *  A comparison that cannot be completed within the remaining depth budget degrades to a structured
	 *  issue plus a partial result, never to a sentinel value that would read as a complete value.
	 *  The caller owns the guarantee that both pointers address a value of the property's own type,
	 *  laid out in its own instance; this helper never reinterprets one instance as another.
	 *  FieldPath is used for structured diagnostics. */
	static FCortexPropertySerializationResult PropertyDifferenceToJson(
		const FProperty* Property,
		const void* ValuePtr,
		const void* BaselineValuePtr,
		const FCortexSerializationPolicy& Policy,
		const FString& FieldPath);

	/** Convert structured serializer issues into payload JSON. */
	static TArray<TSharedPtr<FJsonValue>> SerializationIssuesToJson(const TArray<FCortexSerializationIssue>& Issues);

	/** Serialize a UStruct instance to a JSON object using UProperty reflection */
	static TSharedPtr<FJsonObject> StructToJson(const UStruct* StructType, const void* StructData);

	/** Serialize a UStruct instance to a JSON object, only including fields in the filter set.
	 *  When FieldFilter is empty, delegates to the full-serialization overload. */
	static TSharedPtr<FJsonObject> StructToJson(const UStruct* StructType, const void* StructData, const TSet<FString>& FieldFilter);

	/** Serialize a single FProperty value to a JSON value */
	static TSharedPtr<FJsonValue> PropertyToJson(const FProperty* Property, const void* ValuePtr);

	/** Serialize only UObject properties that differ from the class default object. */
	static TSharedPtr<FJsonObject> NonDefaultPropertiesToJson(const UObject* Object, int32 MaxDepth = 1);

	/** Serialize FText to JSON with optional string table source metadata. */
	static TSharedPtr<FJsonObject> TextToJson(const FText& Text);

	/** Normalize string, historical {value,string_table}, or canonical
	 *  {type,source_kind,value,string_table} FText JSON. A bare string that spells LOCTABLE(...) or
	 *  NSLOCTEXT(...) is imported as Unreal export text; a string_table descriptor may omit `value`,
	 *  which is filled from the reference. */
	static bool NormalizeTextDescriptor(
		const TSharedPtr<FJsonValue>& JsonValue,
		TSharedPtr<FJsonObject>& OutDescriptor,
		FText* OutText,
		TArray<FString>& OutErrors);

	/** Deserialize FText from a string (a literal, or LOCTABLE/NSLOCTEXT export text) or a
	 *  {value, string_table:{table_id,key}} object whose value may be omitted. */
	static bool TextFromJson(const TSharedPtr<FJsonValue>& JsonValue, FText& OutText, TArray<FString>& OutWarnings);

	/** Return true when two FText JSON payloads normalize to the same canonical descriptor. */
	static bool TextDescriptorsEqual(
		const TSharedPtr<FJsonValue>& Left,
		const TSharedPtr<FJsonValue>& Right,
		TArray<FString>& OutErrors);

	/** Deserialize JSON into a UStruct instance. Returns true on success.
	 *  Outer is the owning UObject for instanced sub-object creation. */
	static bool JsonToStruct(const TSharedPtr<FJsonObject>& JsonObject, const UStruct* StructType, void* StructData, UObject* Outer, TArray<FString>& OutWarnings);

	/** Deserialize a JSON value into a single FProperty. Returns true on success.
	 *  Outer is the owning UObject for instanced sub-object creation. */
	static bool JsonToProperty(const TSharedPtr<FJsonValue>& JsonValue, const FProperty* Property, void* ValuePtr, UObject* Outer, TArray<FString>& OutWarnings);

	/** Returns true when all fields of Struct are numeric scalars and positional
	 *  array assignment is semantically safe. FColor is always false.
	 *  Result is cached per UScriptStruct*. */
	static bool IsPositionalNumericStruct(const UScriptStruct* Struct);

	/** Get schema for a UStruct (field names, types, enum values, nested schemas) */
	static TSharedPtr<FJsonObject> GetStructSchema(const UStruct* StructType, bool bIncludeInherited = true);

	/** Discover TInstancedStruct subtypes for a base struct */
	static TArray<UScriptStruct*> FindInstancedStructSubtypes(const UScriptStruct* BaseStruct);

private:
	/** Create an instanced sub-object from JSON {"_class": "...", "properties": {...}} */
	static bool JsonToInstancedSubObject(const TSharedPtr<FJsonValue>& JsonValue, const FObjectProperty* ObjProp, void* ValuePtr, UObject* Outer, TArray<FString>& OutWarnings);

	/** StructToJson body that carries the objects already expanded on the current path and the expansion depth. */
	static TSharedPtr<FJsonObject> StructToJsonInternal(
		const UStruct* StructType,
		const void* StructData,
		const TSet<FString>* FieldFilter,
		TArray<const UObject*>& ExpandedObjects,
		int32 Depth,
		int32 MaxDepth);

	/** PropertyToJson body that carries the objects already expanded on the current path and the expansion depth. */
	static TSharedPtr<FJsonValue> PropertyToJsonInternal(
		const FProperty* Property,
		const void* ValuePtr,
		TArray<const UObject*>& ExpandedObjects,
		int32 Depth,
		int32 MaxDepth);

	/** Build schema for a single property */
	static TSharedPtr<FJsonObject> GetPropertySchema(const FProperty* Property);

	/** Serialize non-default properties of a UObject, comparing against a provided default. */
	static TSharedPtr<FJsonObject> ObjectNonDefaultPropertiesToJson(const UObject* Object, const UObject* DefaultObject, int32 MaxDepth);

	/** Serialize non-default properties of a UStruct, comparing against provided defaults. */
	static TSharedPtr<FJsonObject> StructNonDefaultPropertiesToJson(const UStruct* StructType, const void* StructData, const void* DefaultData, int32 MaxDepth);

	/** Serialize a single property if it differs from its default value. */
	static TSharedPtr<FJsonValue> NonDefaultPropertyToJson(const FProperty* Property, const void* ValuePtr, const void* DefaultValuePtr, int32 MaxDepth);

	/** Sentinel string emitted when MaxDepth prevents full serialization. */
	static const FString ChangedMarker;

	/** Cache for TInstancedStruct subtype discovery */
	static TMap<const UScriptStruct*, TArray<UScriptStruct*>> SubtypeCache;

	/** Cache for IsPositionalNumericStruct results */
	static TMap<const UScriptStruct*, bool> PositionalNumericStructCache;
};
