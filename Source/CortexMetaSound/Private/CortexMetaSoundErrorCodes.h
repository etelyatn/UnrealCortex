#pragma once

#include "CoreMinimal.h"

/** Domain-specific error codes for the metasound namespace. */
namespace CortexMetaSoundErrorCodes
{
	static const FString PageRequired = TEXT("PAGE_REQUIRED");
	static const FString PageNotFound = TEXT("PAGE_NOT_FOUND");
	static const FString NodeNotFound = TEXT("NODE_NOT_FOUND");
	static const FString AmbiguousNode = TEXT("AMBIGUOUS_NODE");
	static const FString PinNotFound = TEXT("PIN_NOT_FOUND");
	static const FString PinTypeMismatch = TEXT("PIN_TYPE_MISMATCH");
	static const FString ConnectionExists = TEXT("CONNECTION_EXISTS");
	static const FString UnsupportedLiteralType = TEXT("UNSUPPORTED_LITERAL_TYPE");
	static const FString AuditionFailed = TEXT("AUDITION_FAILED");
	static const FString AuditionInProgress = TEXT("AUDITION_IN_PROGRESS");
} // namespace CortexMetaSoundErrorCodes
