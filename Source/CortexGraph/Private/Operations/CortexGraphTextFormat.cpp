#include "Operations/CortexGraphTextFormat.h"
#include "CortexEngineCompat.h"
#include "CortexSafeFileContract.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "IO/IoHash.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
bool OrdinalLess(const FString& A, const FString& B)
{
	return A.Compare(B, ESearchCase::CaseSensitive) < 0;
}

FString CanonicalGuid(const FGuid& Guid)
{
	return Guid.ToString(EGuidFormats::Digits);
}

FString CanonicalObjectJson(const TSharedPtr<FJsonObject>& Object)
{
	if (Object.IsValid())
	{
		return FCortexSafeFileContract::SerializeCanonicalJson(Object.ToSharedRef());
	}
	return TEXT("{}");
}

FCortexCommandResult MakeLineError(
	const FString& Code,
	const FString& Reason,
	const int32 Line,
	const FString& Message,
	const TSharedPtr<FJsonObject>& Extra = nullptr)
{
	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetStringField(TEXT("reason"), Reason);
	Details->SetStringField(TEXT("message"), Message);
	if (Line > 0)
	{
		Details->SetNumberField(TEXT("line"), Line);
	}
	if (Extra.IsValid())
	{
		for (const auto& Pair : Extra->Values)
		{
			Details->SetField(CortexEngineCompat::JsonKeyToString(Pair.Key), Pair.Value);
		}
	}
	const FString FullMessage = Line > 0
		? FString::Printf(TEXT("line %d: %s"), Line, *Message)
		: Message;
	return FCortexCommandRouter::Error(Code, FullMessage, Details);
}

FCortexCommandResult MakeLimitError(const int32 Line, const FString& Field, const double Limit, const double Actual)
{
	TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
	Extra->SetStringField(TEXT("field"), Field);
	Extra->SetNumberField(TEXT("limit"), Limit);
	Extra->SetNumberField(TEXT("actual"), Actual);
	return MakeLineError(
		CortexErrorCodes::LimitExceeded,
		TEXT("limit"),
		Line,
		FString::Printf(TEXT("%s exceeds limit %d (actual %d)"), *Field, static_cast<int32>(Limit), static_cast<int32>(Actual)),
		Extra);
}

void SkipSpaces(const FString& Line, int32& Pos)
{
	while (Pos < Line.Len() && (Line[Pos] == TEXT(' ') || Line[Pos] == TEXT('\t')))
	{
		++Pos;
	}
}

bool ReadBareToken(const FString& Line, int32& Pos, FString& OutToken)
{
	SkipSpaces(Line, Pos);
	const int32 Start = Pos;
	while (Pos < Line.Len() && Line[Pos] != TEXT(' ') && Line[Pos] != TEXT('\t'))
	{
		++Pos;
	}
	OutToken = Line.Mid(Start, Pos - Start);
	return !OutToken.IsEmpty();
}

bool ParseJsonObjectStrictInternal(const FString& Json, TSharedPtr<FJsonObject>& OutObject, FString& OutError)
{
	OutObject.Reset();
	OutError.Reset();
	FString Trimmed = Json;
	Trimmed.TrimStartAndEndInline();
	if (Trimmed.IsEmpty())
	{
		OutError = TEXT("expected a JSON object");
		return false;
	}
	TSharedPtr<FJsonObject> Parsed;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Trimmed);
	if (!FJsonSerializer::Deserialize(Reader, Parsed) || !Parsed.IsValid())
	{
		OutError = Reader->GetErrorMessage().IsEmpty() ? TEXT("invalid JSON object") : Reader->GetErrorMessage();
		return false;
	}
	OutObject = MoveTemp(Parsed);
	return true;
}

/** Reads one JSON string token at Pos (including quotes) and returns its decoded value. */
bool ReadJsonStringToken(const FString& Line, int32& Pos, FString& OutValue, FString& OutError)
{
	SkipSpaces(Line, Pos);
	if (Pos >= Line.Len() || Line[Pos] != TEXT('"'))
	{
		OutError = TEXT("expected a JSON string");
		return false;
	}
	const int32 Start = Pos;
	++Pos;
	bool bEscaped = false;
	bool bClosed = false;
	for (; Pos < Line.Len(); ++Pos)
	{
		const TCHAR Ch = Line[Pos];
		if (bEscaped)
		{
			bEscaped = false;
			continue;
		}
		if (Ch == TEXT('\\'))
		{
			bEscaped = true;
			continue;
		}
		if (Ch == TEXT('"'))
		{
			bClosed = true;
			break;
		}
	}
	if (!bClosed)
	{
		OutError = TEXT("unterminated JSON string");
		return false;
	}
	const FString Token = Line.Mid(Start, Pos - Start + 1);
	++Pos;
	const FString Wrapped = FString::Printf(TEXT("{\"v\":%s}"), *Token);
	TSharedPtr<FJsonObject> Parsed;
	if (!ParseJsonObjectStrictInternal(Wrapped, Parsed, OutError))
	{
		return false;
	}
	if (!Parsed.IsValid() || !Parsed->TryGetStringField(TEXT("v"), OutValue))
	{
		OutError = TEXT("JSON string token did not decode to a string");
		return false;
	}
	return true;
}

bool ExpectEndOfLine(const FString& Line, int32 Pos, FString& OutError)
{
	SkipSpaces(Line, Pos);
	if (Pos != Line.Len())
	{
		OutError = FString::Printf(TEXT("unexpected trailing input '%s'"), *Line.Mid(Pos));
		return false;
	}
	return true;
}

bool ReadGuidToken(const FString& Line, int32& Pos, FGuid& OutGuid, FString& OutError)
{
	FString Token;
	if (!ReadBareToken(Line, Pos, Token))
	{
		OutError = TEXT("expected a GUID");
		return false;
	}
	if (!FGuid::Parse(Token, OutGuid) || !OutGuid.IsValid())
	{
		OutError = FString::Printf(TEXT("invalid GUID '%s'"), *Token);
		return false;
	}
	return true;
}

bool ReadRemainingJsonObject(
	const FString& Line,
	int32& Pos,
	TSharedPtr<FJsonObject>& OutObject,
	FString& OutError)
{
	SkipSpaces(Line, Pos);
	if (Pos >= Line.Len())
	{
		OutError = TEXT("expected a JSON object");
		return false;
	}
	const FString Remaining = Line.Mid(Pos);
	if (!ParseJsonObjectStrictInternal(Remaining, OutObject, OutError))
	{
		return false;
	}
	Pos = Line.Len();
	return true;
}

struct FPendingDefault
{
	int32 Line = 0;
	FGuid NodeGuid;
	FString PinName;
	TSharedPtr<FJsonObject> Literal;
};

struct FPendingEdge
{
	int32 Line = 0;
	FCortexGraphTextEdge Edge;
};

FString EdgeKey(const FCortexGraphTextEdge& Edge)
{
	return FString::Printf(TEXT("%s|%s|%s|%s"),
		*CanonicalGuid(Edge.FromNode),
		*Edge.FromPin.ToLower(),
		*CanonicalGuid(Edge.ToNode),
		*Edge.ToPin.ToLower());
}
}

FString FCortexGraphTextFormat::QuoteJsonString(const FString& Value)
{
	FString Out;
	TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Out);
	Writer->WriteValue(Value);
	Writer->Close();
	return Out;
}

FString FCortexGraphTextFormat::SerializeCanonical(const FCortexGraphTextDocument& Document)
{
	TArray<FString> Lines;
	Lines.Add(FString::Printf(TEXT("cortex-graph-text %d"), FormatVersion));
	Lines.Add(FString::Printf(TEXT("asset %s"), *QuoteJsonString(Document.AssetPath)));
	Lines.Add(FString::Printf(TEXT("graph %s %s"), *CanonicalGuid(Document.GraphGuid), *QuoteJsonString(Document.GraphPath)));

	TArray<const FCortexGraphTextNode*> SortedNodes;
	SortedNodes.Reserve(Document.Nodes.Num());
	for (const auto& Pair : Document.Nodes)
	{
		SortedNodes.Add(&Pair.Value);
	}
	SortedNodes.Sort([](const FCortexGraphTextNode& A, const FCortexGraphTextNode& B)
	{
		return OrdinalLess(CanonicalGuid(A.Guid), CanonicalGuid(B.Guid));
	});

	for (const FCortexGraphTextNode* Node : SortedNodes)
	{
		if (!Node) continue;
		const FString GuidText = CanonicalGuid(Node->Guid);
		if (Node->bOpaque)
		{
			Lines.Add(FString::Printf(TEXT("opaque %s %s"), *GuidText, *QuoteJsonString(Node->Family)));
			continue;
		}
		Lines.Add(FString::Printf(TEXT("node %s %s %s"), *GuidText, *Node->Family, *CanonicalObjectJson(Node->Params)));
		TArray<const FCortexGraphTextDefault*> SortedDefaults;
		SortedDefaults.Reserve(Node->Defaults.Num());
		for (const FCortexGraphTextDefault& Default : Node->Defaults)
		{
			SortedDefaults.Add(&Default);
		}
		SortedDefaults.Sort([](const FCortexGraphTextDefault& A, const FCortexGraphTextDefault& B)
		{
			return OrdinalLess(A.PinName, B.PinName);
		});
		for (const FCortexGraphTextDefault* Default : SortedDefaults)
		{
			if (!Default) continue;
			Lines.Add(FString::Printf(TEXT("default %s %s %s"),
				*GuidText,
				*QuoteJsonString(Default->PinName),
				*CanonicalObjectJson(Default->Literal)));
		}
	}

	TArray<FCortexGraphTextEdge> SortedEdges = Document.Edges;
	SortedEdges.Sort([](const FCortexGraphTextEdge& A, const FCortexGraphTextEdge& B)
	{
		const FString AFrom = CanonicalGuid(A.FromNode);
		const FString BFrom = CanonicalGuid(B.FromNode);
		if (AFrom != BFrom) return OrdinalLess(AFrom, BFrom);
		if (A.FromPin != B.FromPin) return OrdinalLess(A.FromPin, B.FromPin);
		const FString ATo = CanonicalGuid(A.ToNode);
		const FString BTo = CanonicalGuid(B.ToNode);
		if (ATo != BTo) return OrdinalLess(ATo, BTo);
		return OrdinalLess(A.ToPin, B.ToPin);
	});
	for (const FCortexGraphTextEdge& Edge : SortedEdges)
	{
		Lines.Add(FString::Printf(TEXT("edge %s %s %s %s"),
			*CanonicalGuid(Edge.FromNode),
			*QuoteJsonString(Edge.FromPin),
			*CanonicalGuid(Edge.ToNode),
			*QuoteJsonString(Edge.ToPin)));
	}

	FString Out;
	for (const FString& Line : Lines)
	{
		Out += Line;
		Out += TEXT("\n");
	}
	return Out;
}

bool FCortexGraphTextFormat::ParseJsonObjectStrict(
	const FString& Json,
	TSharedPtr<FJsonObject>& OutObject,
	FString& OutError)
{
	return ParseJsonObjectStrictInternal(Json, OutObject, OutError);
}

bool FCortexGraphTextFormat::Parse(
	const FString& Text,
	FCortexGraphTextDocument& OutDocument,
	FCortexCommandResult& OutError)
{
	OutDocument = FCortexGraphTextDocument();
	OutError = FCortexCommandResult();

	const FTCHARToUTF8 Utf8(*Text);
	if (Utf8.Length() > MaxTextBytes)
	{
		OutError = MakeLimitError(0, TEXT("text_bytes"), MaxTextBytes, Utf8.Length());
		return false;
	}

	TArray<FString> RawLines;
	Text.ParseIntoArrayLines(RawLines, /*InCullEmpty=*/false);
	if (RawLines.Num() > MaxTextLines)
	{
		OutError = MakeLimitError(0, TEXT("lines"), MaxTextLines, RawLines.Num());
		return false;
	}

	bool bSawVersion = false;
	bool bSawAsset = false;
	bool bSawGraph = false;
	TMap<FGuid, TSet<FString>> DefaultPinsSeen;
	TSet<FString> EdgeKeysSeen;
	TArray<FPendingDefault> PendingDefaults;
	TArray<FPendingEdge> PendingEdges;

	for (int32 Index = 0; Index < RawLines.Num(); ++Index)
	{
		const int32 LineNumber = Index + 1;
		FString Line = RawLines[Index];
		Line.TrimStartAndEndInline();
		const FTCHARToUTF8 LineUtf8(*Line);
		if (LineUtf8.Length() > MaxLineBytes)
		{
			OutError = MakeLimitError(LineNumber, TEXT("line_bytes"), MaxLineBytes, LineUtf8.Length());
			return false;
		}
		if (Line.IsEmpty() || Line.StartsWith(TEXT("#")))
		{
			continue;
		}

		int32 Pos = 0;
		FString Keyword;
		if (!ReadBareToken(Line, Pos, Keyword))
		{
			OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber, TEXT("empty line"));
			return false;
		}

		if (Keyword.Equals(TEXT("cortex-graph-text"), ESearchCase::CaseSensitive))
		{
			if (bSawVersion)
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("duplicate_header"), LineNumber,
					TEXT("duplicate cortex-graph-text version line"));
				return false;
			}
			FString VersionToken;
			if (!ReadBareToken(Line, Pos, VersionToken))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber,
					TEXT("missing graph text format version"));
				return false;
			}
			if (VersionToken != TEXT("1"))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("unsupported_version"), LineNumber,
					FString::Printf(TEXT("unsupported graph text format version '%s'"), *VersionToken));
				return false;
			}
			FString TrailingError;
			if (!ExpectEndOfLine(Line, Pos, TrailingError))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber, TrailingError);
				return false;
			}
			bSawVersion = true;
			continue;
		}

		if (Keyword == TEXT("asset"))
		{
			if (bSawAsset)
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("duplicate_header"), LineNumber,
					TEXT("duplicate asset line"));
				return false;
			}
			FString Value;
			FString ParseError;
			if (!ReadJsonStringToken(Line, Pos, Value, ParseError)
				|| !ExpectEndOfLine(Line, Pos, ParseError))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber, ParseError);
				return false;
			}
			OutDocument.AssetPath = Value;
			bSawAsset = true;
			continue;
		}
		if (Keyword == TEXT("graph"))
		{
			if (bSawGraph)
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("duplicate_header"), LineNumber,
					TEXT("duplicate graph line"));
				return false;
			}
			FGuid GraphGuid;
			FString ParseError;
			FString Path;
			if (!ReadGuidToken(Line, Pos, GraphGuid, ParseError)
				|| !ReadJsonStringToken(Line, Pos, Path, ParseError)
				|| !ExpectEndOfLine(Line, Pos, ParseError))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber, ParseError);
				return false;
			}
			if (Path.IsEmpty())
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber,
					TEXT("graph path must be non-empty"));
				return false;
			}
			OutDocument.GraphGuid = GraphGuid;
			OutDocument.GraphPath = Path;
			bSawGraph = true;
			continue;
		}
		if (Keyword == TEXT("node"))
		{
			FGuid NodeGuid;
			FString Family;
			FString ParseError;
			TSharedPtr<FJsonObject> Params;
			if (!ReadGuidToken(Line, Pos, NodeGuid, ParseError)
				|| !ReadBareToken(Line, Pos, Family)
				|| !ReadRemainingJsonObject(Line, Pos, Params, ParseError))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber, ParseError);
				return false;
			}
			if (OutDocument.Nodes.Contains(NodeGuid))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("duplicate_node"), LineNumber,
					FString::Printf(TEXT("duplicate node GUID %s"), *CanonicalGuid(NodeGuid)));
				return false;
			}
			FCortexGraphTextNode Node;
			Node.Guid = NodeGuid;
			Node.bOpaque = false;
			Node.Family = Family;
			Node.Params = Params;
			OutDocument.Nodes.Add(NodeGuid, MoveTemp(Node));
			if (OutDocument.Nodes.Num() > MaxDocumentNodes)
			{
				OutError = MakeLimitError(LineNumber, TEXT("nodes"), MaxDocumentNodes, OutDocument.Nodes.Num());
				return false;
			}
			continue;
		}
		if (Keyword == TEXT("opaque"))
		{
			FGuid NodeGuid;
			FString ClassPath;
			FString ParseError;
			if (!ReadGuidToken(Line, Pos, NodeGuid, ParseError)
				|| !ReadJsonStringToken(Line, Pos, ClassPath, ParseError)
				|| !ExpectEndOfLine(Line, Pos, ParseError))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber, ParseError);
				return false;
			}
			if (ClassPath.IsEmpty())
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber,
					TEXT("opaque class path must be non-empty"));
				return false;
			}
			if (OutDocument.Nodes.Contains(NodeGuid))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("duplicate_node"), LineNumber,
					FString::Printf(TEXT("duplicate node GUID %s"), *CanonicalGuid(NodeGuid)));
				return false;
			}
			FCortexGraphTextNode Node;
			Node.Guid = NodeGuid;
			Node.bOpaque = true;
			Node.Family = ClassPath;
			Node.Params = MakeShared<FJsonObject>();
			OutDocument.Nodes.Add(NodeGuid, MoveTemp(Node));
			if (OutDocument.Nodes.Num() > MaxDocumentNodes)
			{
				OutError = MakeLimitError(LineNumber, TEXT("nodes"), MaxDocumentNodes, OutDocument.Nodes.Num());
				return false;
			}
			continue;
		}
		if (Keyword == TEXT("default"))
		{
			FGuid NodeGuid;
			FString PinName;
			FString ParseError;
			TSharedPtr<FJsonObject> Literal;
			if (!ReadGuidToken(Line, Pos, NodeGuid, ParseError)
				|| !ReadJsonStringToken(Line, Pos, PinName, ParseError)
				|| !ReadRemainingJsonObject(Line, Pos, Literal, ParseError))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber, ParseError);
				return false;
			}
			if (PinName.IsEmpty())
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber,
					TEXT("default pin name must be non-empty"));
				return false;
			}
			TSet<FString>& Seen = DefaultPinsSeen.FindOrAdd(NodeGuid);
			if (Seen.Contains(PinName.ToLower()))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("duplicate_default"), LineNumber,
					FString::Printf(TEXT("duplicate default for node %s pin '%s'"), *CanonicalGuid(NodeGuid), *PinName));
				return false;
			}
			Seen.Add(PinName.ToLower());
			FPendingDefault Pending;
			Pending.Line = LineNumber;
			Pending.NodeGuid = NodeGuid;
			Pending.PinName = PinName;
			Pending.Literal = Literal;
			PendingDefaults.Add(MoveTemp(Pending));
			continue;
		}
		if (Keyword == TEXT("edge"))
		{
			FGuid FromGuid;
			FString FromPin;
			FGuid ToGuid;
			FString ToPin;
			FString ParseError;
			if (!ReadGuidToken(Line, Pos, FromGuid, ParseError)
				|| !ReadJsonStringToken(Line, Pos, FromPin, ParseError)
				|| !ReadGuidToken(Line, Pos, ToGuid, ParseError)
				|| !ReadJsonStringToken(Line, Pos, ToPin, ParseError)
				|| !ExpectEndOfLine(Line, Pos, ParseError))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber, ParseError);
				return false;
			}
			FCortexGraphTextEdge Edge;
			Edge.FromNode = FromGuid;
			Edge.FromPin = FromPin;
			Edge.ToNode = ToGuid;
			Edge.ToPin = ToPin;
			const FString Key = EdgeKey(Edge);
			if (EdgeKeysSeen.Contains(Key))
			{
				OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("duplicate_edge"), LineNumber,
					TEXT("duplicate edge"));
				return false;
			}
			EdgeKeysSeen.Add(Key);
			FPendingEdge Pending;
			Pending.Line = LineNumber;
			Pending.Edge = MoveTemp(Edge);
			PendingEdges.Add(MoveTemp(Pending));
			continue;
		}

		OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), LineNumber,
			FString::Printf(TEXT("unknown line keyword '%s'"), *Keyword));
		return false;
	}

	if (!bSawVersion)
	{
		OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), 0,
			TEXT("missing 'cortex-graph-text <version>' line"));
		return false;
	}
	if (!bSawAsset)
	{
		OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), 0,
			TEXT("missing asset line"));
		return false;
	}
	if (!bSawGraph)
	{
		OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), 0,
			TEXT("missing graph line"));
		return false;
	}
	if (OutDocument.AssetPath.IsEmpty())
	{
		OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), 0,
			TEXT("asset path must be non-empty"));
		return false;
	}

	for (const FPendingDefault& Pending : PendingDefaults)
	{
		FCortexGraphTextNode* Node = OutDocument.Nodes.Find(Pending.NodeGuid);
		if (!Node)
		{
			OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("undeclared_node"), Pending.Line,
				FString::Printf(TEXT("default references undeclared node GUID %s"), *CanonicalGuid(Pending.NodeGuid)));
			return false;
		}
		FCortexGraphTextDefault Default;
		Default.PinName = Pending.PinName;
		Default.Literal = Pending.Literal;
		Node->Defaults.Add(MoveTemp(Default));
	}
	for (const FPendingEdge& Pending : PendingEdges)
	{
		if (!OutDocument.Nodes.Contains(Pending.Edge.FromNode))
		{
			OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("undeclared_node"), Pending.Line,
				FString::Printf(TEXT("edge references undeclared from node GUID %s"), *CanonicalGuid(Pending.Edge.FromNode)));
			return false;
		}
		if (!OutDocument.Nodes.Contains(Pending.Edge.ToNode))
		{
			OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("undeclared_node"), Pending.Line,
				FString::Printf(TEXT("edge references undeclared to node GUID %s"), *CanonicalGuid(Pending.Edge.ToNode)));
			return false;
		}
		if (Pending.Edge.FromPin.IsEmpty() || Pending.Edge.ToPin.IsEmpty())
		{
			OutError = MakeLineError(CortexErrorCodes::InvalidField, TEXT("syntax"), Pending.Line,
				TEXT("edge pin names must be non-empty"));
			return false;
		}
		OutDocument.Edges.Add(Pending.Edge);
	}
	return true;
}

FString FCortexGraphTextFormat::ComputeRevision(
	const FString& CanonicalText,
	const TSharedPtr<FJsonObject>& Fingerprint)
{
	TSharedPtr<FJsonObject> Fields = MakeShared<FJsonObject>();
	if (Fingerprint.IsValid())
	{
		static const TCHAR* const FieldNames[] = {
			TEXT("graph_authoring_version"),
			TEXT("graph_authoring_hash"),
			TEXT("package_saved_hash"),
			TEXT("is_dirty"),
			TEXT("dirty_epoch"),
			TEXT("not_ready"),
		};
		for (const TCHAR* FieldName : FieldNames)
		{
			if (const TSharedPtr<FJsonValue> Value = Fingerprint->TryGetField(FieldName))
			{
				Fields->SetField(FieldName, Value);
			}
		}
	}
	const FString FieldsJson = CanonicalObjectJson(Fields);
	const FString Combined = CanonicalText + TEXT("\n") + FieldsJson;
	const FTCHARToUTF8 Utf8(*Combined);
	const FIoHash Hash = FIoHash::HashBuffer(
		reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
	return FString(TEXT("cgt1-")) + LexToString(Hash);
}
