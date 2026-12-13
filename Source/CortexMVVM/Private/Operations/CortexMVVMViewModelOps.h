#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

namespace CortexMVVM
{
	/** mvvm.create_viewmodel: a Blueprint whose parent is a viewmodel class (default MVVMViewModelBase). */
	FCortexCommandResult CreateViewModel(const TSharedPtr<FJsonObject>& Params);

	/** mvvm.add_property: a typed variable on a viewmodel Blueprint, field-notify by default. */
	FCortexCommandResult AddProperty(const TSharedPtr<FJsonObject>& Params);
}
