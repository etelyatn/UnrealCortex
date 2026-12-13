#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"

#include "CortexQACallWatchTestTypes.generated.h"

/** Native UFUNCTION fixture for qa.start_call_watch tests. */
UCLASS()
class UCortexQACallWatchProbe : public UObject
{
	GENERATED_BODY()

public:
	int32 SetSizeCalls = 0;
	FVector2D LastSize = FVector2D::ZeroVector;

	UFUNCTION()
	void SetSize(const FVector2D& NewSize)
	{
		++SetSizeCalls;
		LastSize = NewSize;
	}

	UFUNCTION()
	int32 Add(int32 A, int32 B)
	{
		return A + B;
	}

	UFUNCTION()
	void Label(const FString& Text, bool bFlag)
	{
	}

	UFUNCTION()
	void Other()
	{
	}

	/** Non-const reference parameter: write-back through the caller's bytecode is not supported. */
	UFUNCTION()
	void WriteOut(int32& OutValue)
	{
		OutValue = 5;
	}
};

UCLASS()
class UCortexQACallWatchChildProbe : public UCortexQACallWatchProbe
{
	GENERATED_BODY()
};
