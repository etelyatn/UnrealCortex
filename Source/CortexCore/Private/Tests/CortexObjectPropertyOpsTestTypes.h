#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "CortexObjectPropertyOpsTestTypes.generated.h"

UENUM()
enum class ECortexObjectTestEnum : uint8
{
	Zero,
	One,
	Two,
};

USTRUCT()
struct FCortexObjectTestNested
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Test")
	int32 Number = 0;

	UPROPERTY(EditAnywhere, Category = "Test")
	FString Label;
};

/**
 * Test-only DataAsset carrying every property shape the generic object accessor must cover:
 * scalar, struct, enum, object reference, array of structs and a VisibleAnywhere read-only field.
 */
UCLASS()
class UCortexObjectTestDataAsset : public UDataAsset
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = "Test")
	int32 Scalar = 1;

	UPROPERTY(EditAnywhere, Category = "Test")
	FVector Vector = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, Category = "Test")
	ECortexObjectTestEnum EnumValue = ECortexObjectTestEnum::Zero;

	UPROPERTY(EditAnywhere, Category = "Test")
	TObjectPtr<UObject> ObjectRef = nullptr;

	UPROPERTY(EditAnywhere, Category = "Test")
	FCortexObjectTestNested Nested;

	UPROPERTY(EditAnywhere, Category = "Test")
	TArray<FCortexObjectTestNested> NestedArray;

	/** VisibleAnywhere maps to CPF_Edit | CPF_EditConst: shown but read-only in the Details panel. */
	UPROPERTY(VisibleAnywhere, Category = "Test")
	int32 ReadOnly = 7;
};
