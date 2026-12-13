#pragma once

#include "CoreMinimal.h"

/** Domain-specific error codes for the mvvm namespace. */
namespace CortexMVVMErrorCodes
{
	static const FString ViewModelNotFound = TEXT("VIEWMODEL_NOT_FOUND");
	static const FString ViewModelExists = TEXT("VIEWMODEL_EXISTS");
	static const FString PropertyNotFound = TEXT("PROPERTY_NOT_FOUND");
	static const FString PropertyExists = TEXT("PROPERTY_EXISTS");
	static const FString NoView = TEXT("NO_VIEW");
	static const FString ConversionRequired = TEXT("CONVERSION_REQUIRED");
	static const FString InvalidConversion = TEXT("INVALID_CONVERSION");
	static const FString InvalidBinding = TEXT("INVALID_BINDING");
	static const FString BindingExists = TEXT("BINDING_EXISTS");
	static const FString BindingNotFound = TEXT("BINDING_NOT_FOUND");
} // namespace CortexMVVMErrorCodes
