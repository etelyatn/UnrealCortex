#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

class UMVVMBlueprintView;
class UWidgetBlueprint;
struct FMVVMBlueprintPropertyPath;
struct FMVVMBlueprintViewBinding;
class UMVVMBlueprintViewCondition;
class UMVVMBlueprintViewEvent;

namespace CortexMVVM
{
	/** Why a path no longer resolves (missing widget, detached viewmodel, missing field); empty when it resolves. */
	FString PathOrphanReason(
		const UWidgetBlueprint* WidgetBlueprint,
		const UMVVMBlueprintView* View,
		const FMVVMBlueprintPropertyPath& Path);

	/** The path a binding reads from: its source path, or with a conversion the viewmodel path fed into the conversion argument. Null when none. */
	const FMVVMBlueprintPropertyPath* EffectiveSourcePath(
		const UWidgetBlueprint* WidgetBlueprint,
		const FMVVMBlueprintViewBinding& Binding);

	TSharedPtr<FJsonObject> DescribeBinding(
		const UWidgetBlueprint* WidgetBlueprint,
		const UMVVMBlueprintView* View,
		const FMVVMBlueprintViewBinding& Binding);

	TSharedPtr<FJsonObject> DescribeEvent(
		const UWidgetBlueprint* WidgetBlueprint,
		const UMVVMBlueprintView* View,
		const UMVVMBlueprintViewEvent* Event,
		int32 Index);

	TSharedPtr<FJsonObject> DescribeCondition(
		const UWidgetBlueprint* WidgetBlueprint,
		const UMVVMBlueprintView* View,
		const UMVVMBlueprintViewCondition* Condition,
		int32 Index);

	/** mvvm.list_bindings */
	FCortexCommandResult ListBindings(const TSharedPtr<FJsonObject>& Params);

	/** mvvm.repair */
	FCortexCommandResult Repair(const TSharedPtr<FJsonObject>& Params);
}
