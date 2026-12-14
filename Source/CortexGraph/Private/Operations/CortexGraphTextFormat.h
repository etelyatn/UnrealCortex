#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

class FJsonObject;

/** One pinned literal line of a graph text document. */
struct FCortexGraphTextDefault
{
	FString PinName;
	TSharedPtr<FJsonObject> Literal;
};

/** One node declaration of a graph text document. */
struct FCortexGraphTextNode
{
	FGuid Guid;
	/** Opaque nodes are preserved and rewired but never constructed or retyped. */
	bool bOpaque = false;
	/** Canonical family token for authorable nodes, engine class path for opaque nodes. */
	FString Family;
	TSharedPtr<FJsonObject> Params;
	TArray<FCortexGraphTextDefault> Defaults;
};

/** One output-to-input link of a graph text document. */
struct FCortexGraphTextEdge
{
	FGuid FromNode;
	FString FromPin;
	FGuid ToNode;
	FString ToPin;
};

/** Parsed/canonical semantic document of one Blueprint graph. */
struct FCortexGraphTextDocument
{
	FString AssetPath;
	FGuid GraphGuid;
	FString GraphPath;
	TMap<FGuid, FCortexGraphTextNode> Nodes;
	TArray<FCortexGraphTextEdge> Edges;
};

/**
 * Canonical text format v1 for one Blueprint graph. This file has no UObject dependency: serialization,
 * parsing, bounds and the revision digest are testable without an Editor world.
 */
class FCortexGraphTextFormat
{
public:
	static constexpr int32 FormatVersion = 1;
	static constexpr int32 MaxTextBytes = 4 * 1024 * 1024;
	static constexpr int32 MaxTextLines = 65536;
	static constexpr int32 MaxLineBytes = 64 * 1024;
	/** Must stay in sync with FCortexGraphPatchOps::MaxScannedNodes. */
	static constexpr int32 MaxDocumentNodes = 2048;

	/** JSON string token (including surrounding quotes), escaped by the shared JSON writer convention. */
	static FString QuoteJsonString(const FString& Value);

	/** Canonical rendering: header, GUID-sorted node/opaque lines, sorted defaults and edges, trailing LF. */
	static FString SerializeCanonical(const FCortexGraphTextDocument& Document);

	/**
	 * Lenient parser: CRLF, blank lines, '#' comments, arbitrary line order, space runs, lowercase GUIDs
	 * and aliases are accepted; syntax errors carry details{reason,line,message}.
	 */
	static bool Parse(const FString& Text, FCortexGraphTextDocument& OutDocument, FCortexCommandResult& OutError);

	/**
	 * Opaque revision token binding the canonical text and the stale-relevant fingerprint fields:
	 * "cgt1-" + IoHash(canonicalText + "\n" + canonicalJson(fields)).
	 */
	static FString ComputeRevision(const FString& CanonicalText, const TSharedPtr<FJsonObject>& Fingerprint);

	/** Strict JSON object parse (rejects trailing content); returns a diagnostic on failure. */
	static bool ParseJsonObjectStrict(const FString& Json, TSharedPtr<FJsonObject>& OutObject, FString& OutError);
};
