#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

namespace CortexCO
{
	FCortexCommandResult AddNode(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult Link(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult SetNodeProps(const TSharedPtr<FJsonObject>& Params);

#if WITH_DEV_AUTOMATION_TESTS
	enum class ECortexCOFaultPoint : uint8
	{
		None,
		AfterAddNode,
		AfterLink,
		AfterNodeProps,
	};

	void SetGraphAuthorFaultPointForTest(ECortexCOFaultPoint Point);
#endif
}
