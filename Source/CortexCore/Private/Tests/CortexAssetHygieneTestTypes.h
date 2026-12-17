#pragma once

#include "CoreMinimal.h"
#include "EditorValidatorBase.h"
#include "Engine/DataAsset.h"
#include "Engine/DataTable.h"
#include "Misc/DataValidation.h"
#include "UObject/SoftObjectPtr.h"
#include "CortexAssetHygieneTestTypes.generated.h"

USTRUCT()
struct FCortexAssetHygieneTestNested
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Test")
	int32 Number = 0;

	UPROPERTY(EditAnywhere, Category = "Test")
	FString Text;

	UPROPERTY(EditAnywhere, Category = "Test")
	int32 FixedInline[2] = { 0, 0 };
};

USTRUCT()
struct FCortexAssetHygieneTestRow : public FTableRowBase
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Test")
	int32 Value = 0;

	UPROPERTY(EditAnywhere, Category = "Test")
	FString Label;

	UPROPERTY(EditAnywhere, Category = "Test")
	TSoftObjectPtr<UObject> SoftRef;

	UPROPERTY(EditAnywhere, Category = "Test")
	TSoftObjectPtr<UObject> AltRefs[2];
};

DECLARE_DYNAMIC_DELEGATE(FCortexAssetHygieneTestDelegate);

UCLASS(EditInlineNew, DefaultToInstanced)
class UCortexAssetHygieneTestInstanced : public UObject
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = "Test")
	FString Name;
};

/** Asset fixture for validation, metadata and structured diff tests. */
UCLASS()
class UCortexAssetHygieneTestAsset : public UDataAsset
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = "Test", AssetRegistrySearchable)
	FString TagLabel = TEXT("initial");

	UPROPERTY(VisibleAnywhere, Category = "Test", AssetRegistrySearchable)
	FString ReadOnlyMeta = TEXT("fixed");

	UPROPERTY(EditAnywhere, Category = "Test", AssetRegistrySearchable)
	int32 SearchableFixed[3] = { 1, 2, 3 };

	UPROPERTY(EditAnywhere, Category = "Test", AssetRegistrySearchable, Instanced)
	TObjectPtr<UCortexAssetHygieneTestInstanced> InstancedTag = nullptr;

	UPROPERTY(EditAnywhere, Category = "Test")
	FString Title = TEXT("Valid");

	UPROPERTY(EditAnywhere, Category = "Test")
	int32 Number = 0;

	UPROPERTY(EditAnywhere, Category = "Test")
	FCortexAssetHygieneTestNested Nested;

	UPROPERTY(EditAnywhere, Category = "Test")
	TArray<int32> Numbers;

	UPROPERTY(EditAnywhere, Category = "Test")
	TArray<FCortexAssetHygieneTestNested> NestedItems;

	UPROPERTY(EditAnywhere, Category = "Test")
	int32 Fixed[3] = { 0, 0, 0 };

	UPROPERTY(EditAnywhere, Category = "Test")
	int64 BigNumber = 0;

	UPROPERTY(EditAnywhere, Category = "Test")
	TSet<int32> IntSet;

	UPROPERTY(EditAnywhere, Category = "Test")
	TSet<double> DoubleSet;

	UPROPERTY(EditAnywhere, Category = "Test")
	TMap<FName, int32> NameMap;

	UPROPERTY(EditAnywhere, Category = "Test")
	TMap<FName, FCortexAssetHygieneTestNested> NestedMap;

	UPROPERTY(EditAnywhere, Category = "Test")
	TObjectPtr<UCortexAssetHygieneTestAsset> LinkedAsset = nullptr;

	virtual EDataValidationResult IsDataValid(FDataValidationContext& Context) const override;
};

/** Asset fixture whose delegate property exercises export-text leaf fallback. */
UCLASS()
class UCortexAssetHygieneFallbackAsset : public UDataAsset
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = "Test")
	FString Title;

	UPROPERTY()
	FCortexAssetHygieneTestDelegate ChangedDelegate;
};

/** Project-defined validator fixture emitting an error with an FFixToken fixer. */
UCLASS()
class UCortexAssetHygieneTestValidator : public UEditorValidatorBase
{
	GENERATED_BODY()

protected:
	virtual bool CanValidateAsset_Implementation(
		const FAssetData& InAssetData,
		UObject* InObject,
		FDataValidationContext& InContext) const override;
	virtual EDataValidationResult ValidateLoadedAsset_Implementation(
		const FAssetData& InAssetData,
		UObject* InAsset,
		FDataValidationContext& InContext) override;
};
