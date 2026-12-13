#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "MetasoundFrontendDocument.h"
#include "MetasoundFrontendLiteral.h"

class UObject;

/**
 * Shared MetaSound domain helpers: page selection, node class resolution, literal codec,
 * dependency lookup and the content fingerprint CRC. Pure data helpers; no mutation.
 */
namespace CortexMetaSound
{
	struct FPageRef
	{
		FGuid Id;
		FName Name;
		bool bIsDefault = false;
	};

	/** One resolved node class: registry key, major version and the frontend class interface. */
	struct FNodeClassRef
	{
		FMetasoundFrontendClassName ClassName;
		int32 MajorVersion = 1;
	};

	FCortexCommandResult Error(
		const FString& Code,
		const FString& Message,
		TSharedPtr<FJsonObject> Details = nullptr);

	FCortexCommandResult InvalidField(const FString& Message, TSharedPtr<FJsonObject> Details = nullptr);
	FCortexCommandResult InvalidValue(const FString& Message, TSharedPtr<FJsonObject> Details = nullptr);
	FCortexCommandResult InvalidOperationError(const FString& Message, TSharedPtr<FJsonObject> Details = nullptr);

	/** Required/optional string param; refusal names the field. */
	bool ReadStringParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		bool bRequired,
		FString& OutValue,
		FCortexCommandResult& OutError);

	bool ReadBoolParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		bool bDefault,
		bool& OutValue,
		FCortexCommandResult& OutError);

	bool ReadNumberParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		double Default,
		double Min,
		double Max,
		double& OutValue,
		FCortexCommandResult& OutError);

	/** A required array of objects; refusal when missing/empty or over the cap. */
	bool ReadObjectArrayParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		int32 MaxItems,
		TArray<TSharedPtr<FJsonObject>>& OutItems,
		FCortexCommandResult& OutError);

	// --- Pages ---------------------------------------------------------------------------

	TArray<FPageRef> ListPages(const FMetasoundFrontendDocument& Document);

	/**
	 * Select a page from `page` (name or GUID). Missing page is allowed only when the document
	 * has exactly one page; otherwise PAGE_REQUIRED. Writes additionally require the page to be
	 * known to UMetaSoundSettings so it can be used as the builder's build page.
	 */
	bool ResolvePage(
		const FMetasoundFrontendDocument& Document,
		const TSharedPtr<FJsonObject>& Params,
		bool bForWrite,
		FPageRef& OutPage,
		FCortexCommandResult& OutError);

	const FMetasoundFrontendGraph* FindPageGraph(
		const FMetasoundFrontendDocument& Document,
		const FGuid& PageId,
		FCortexCommandResult& OutError);

	// --- Classes and vertices -------------------------------------------------------------

	const FMetasoundFrontendClass* FindDependency(const FMetasoundFrontendDocument& Document, const FGuid& ClassId);

	const FMetasoundFrontendClassInput* FindClassInput(
		const FMetasoundFrontendClassInterface& Interface,
		FName Name);

	const FMetasoundFrontendClassOutput* FindClassOutput(
		const FMetasoundFrontendClassInterface& Interface,
		FName Name);

	const FMetasoundFrontendVertex* FindVertex(const TArray<FMetasoundFrontendVertex>& Vertices, FName Name);

	/** Full `Namespace.Name[.Variant]` string, a bare unique name, or an explicit object form. */
	bool ResolveNodeClass(
		const TSharedPtr<FJsonValue>& ClassValue,
		FNodeClassRef& OutClass,
		FMetasoundFrontendClass& OutFrontendClass,
		FCortexCommandResult& OutError);

	// --- Literals -------------------------------------------------------------------------

	/** Convert a JSON value to a literal for DataType. Only bool/int32/float/string are accepted. */
	bool JsonToLiteral(
		const TSharedPtr<FJsonValue>& Value,
		FName DataType,
		FMetasoundFrontendLiteral& OutLiteral,
		FCortexCommandResult& OutError);

	TSharedPtr<FJsonValue> LiteralToJson(const FMetasoundFrontendLiteral& Literal);

	/** Node literal, then the class default for the page, then any class default, then the type default. */
	FMetasoundFrontendLiteral ResolveInputDefault(
		const FMetasoundFrontendNode& Node,
		const FMetasoundFrontendVertex& Input,
		const FMetasoundFrontendClass* Class,
		const FGuid& PageId);

	FMetasoundFrontendLiteral MakeTypeDefaultLiteral(FName DataType);

	// --- Formatting -----------------------------------------------------------------------

	FString AssetClassName(const UObject* Asset);
	FString FormatClassName(const FMetasoundFrontendClassName& ClassName);
	FString FormatPageId(const FGuid& PageId);

	bool IsSourceAsset(const UObject* Asset);
	bool IsPatchAsset(const UObject* Asset);

	/** Deterministic content CRC over every page, interface and literal; excludes editor styling. */
	uint32 ComputeDocumentCrc(const FMetasoundFrontendDocument& Document);
} // namespace CortexMetaSound
