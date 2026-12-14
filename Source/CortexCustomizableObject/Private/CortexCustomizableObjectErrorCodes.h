#pragma once

#include "CoreMinimal.h"

/** CustomizableObject-domain error codes that have no semantically exact CortexCore equivalent. */
namespace CortexCustomizableObjectErrorCodes
{
	static const FString ObjectNotCompiled = TEXT("OBJECT_NOT_COMPILED");
	static const FString InvalidOption = TEXT("INVALID_OPTION");
	static const FString CompileInProgress = TEXT("COMPILE_IN_PROGRESS");
	static const FString JobInProgress = TEXT("JOB_IN_PROGRESS");
	static const FString PinDirection = TEXT("PIN_DIRECTION");
	static const FString PinNotConnectable = TEXT("PIN_NOT_CONNECTABLE");
	static const FString PinNotRenameable = TEXT("PIN_NOT_RENAMEABLE");
	static const FString LinkWouldReplace = TEXT("LINK_WOULD_REPLACE");
	static const FString SaveRequired = TEXT("SAVE_REQUIRED");
	static const FString ClassRequiresConfiguration = TEXT("CLASS_REQUIRES_CONFIGURATION");
	static const FString NameDrivenByPin = TEXT("NAME_DRIVEN_BY_PIN");
	static const FString CrossAssetEdit = TEXT("CROSS_ASSET_EDIT");
	static const FString ParentGraphInvalid = TEXT("PARENT_GRAPH_INVALID");
}
