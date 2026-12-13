#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

namespace CortexMVVM
{
	/** mvvm.attach: add a viewmodel to a Widget Blueprint's view. */
	FCortexCommandResult Attach(const TSharedPtr<FJsonObject>& Params);

	/** mvvm.bind_property: widget property <- viewmodel property, conversion required when the types differ. */
	FCortexCommandResult BindProperty(const TSharedPtr<FJsonObject>& Params);

	/** mvvm.bind_event: widget delegate -> viewmodel function. */
	FCortexCommandResult BindEvent(const TSharedPtr<FJsonObject>& Params);

	/** mvvm.add_list_extension: one entry widget per item of a list view. */
	FCortexCommandResult AddListExtension(const TSharedPtr<FJsonObject>& Params);

	/** mvvm.add_condition: viewmodel value compared with a constant drives a widget field. */
	FCortexCommandResult AddCondition(const TSharedPtr<FJsonObject>& Params);
}
