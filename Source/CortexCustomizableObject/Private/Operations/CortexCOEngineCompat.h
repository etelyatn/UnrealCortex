#pragma once

#include "Misc/EngineVersionComparison.h"
#include "MuCO/CustomizableObjectInstanceDescriptor.h"
#include "MuCO/CustomizableObjectInstancePrivate.h"
#include "MuCO/CustomizableObjectParameterTypeDefinitions.h"
#if !UE_VERSION_OLDER_THAN(5, 9, 0)
#include "MuCO/DescriptorWrapper.h"
#endif

/** Mutable API differences between engine versions. */
namespace CortexCO
{
#if UE_VERSION_OLDER_THAN(5, 9, 0)
	inline constexpr EMutableParameterType EnumParameterType = EMutableParameterType::Int;

	inline const FCustomizableObjectInstanceDescriptor* GetCommittedDescriptor(const UCustomizableInstancePrivate& InstancePrivate)
	{
		return &InstancePrivate.CommittedDescriptor;
	}
#else
	// 5.9 renamed Int to Enum and moved the committed descriptor into a UObject that can be null.
	inline constexpr EMutableParameterType EnumParameterType = EMutableParameterType::Enum;

	inline const FCustomizableObjectInstanceDescriptor* GetCommittedDescriptor(const UCustomizableInstancePrivate& InstancePrivate)
	{
		return InstancePrivate.CommittedDescriptor ? &InstancePrivate.CommittedDescriptor->Descriptor : nullptr;
	}
#endif
}
