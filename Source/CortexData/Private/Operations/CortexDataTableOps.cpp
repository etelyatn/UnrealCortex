
#include "Operations/CortexDataTableOps.h"
#include "Operations/CortexDataMutationHelpers.h"
#include "Operations/CortexDataStructResolver.h"
#include "CortexDataModule.h"
#include "CortexSerializer.h"
#include "Engine/DataTable.h"
#include "Engine/CompositeDataTable.h"
#include "StructUtils/UserDefinedStruct.h"
#include "Engine/CurveTable.h"
#include "UObject/UObjectIterator.h"
#include "UObject/TextProperty.h"
#include "UObject/SavePackage.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "GameplayTagContainer.h"
#include "GameplayTagsManager.h"
#include "Misc/EngineVersionComparison.h"
#if UE_VERSION_OLDER_THAN(5, 5, 0)
#include "InstancedStruct.h"
#else
#include "StructUtils/InstancedStruct.h"
#endif
#include "UObject/SoftObjectPath.h"

namespace
{
	void AddDataTableRowCompat(UDataTable* DataTable, FName RowName, uint8* RowMemory, const UScriptStruct* RowStruct)
	{
#if UE_VERSION_OLDER_THAN(5, 6, 0)
		DataTable->AddRow(RowName, *reinterpret_cast<const FTableRowBase*>(RowMemory));
#else
		DataTable->AddRow(RowName, RowMemory, RowStruct);
#endif
	}

	struct FCortexValidatedImportRow
	{
		FString RowName;
		FName RowFName;
		uint8* RowMemory = nullptr;
		bool bRowExists = false;
	};

	void FreeValidatedImportRows(const TArray<FCortexValidatedImportRow>& Rows, const UScriptStruct* RowStruct)
	{
		for (const FCortexValidatedImportRow& Row : Rows)
		{
			if (Row.RowMemory != nullptr)
			{
				RowStruct->DestroyStruct(Row.RowMemory);
				FMemory::Free(Row.RowMemory);
			}
		}
	}
}
#include "Internationalization/Text.h"
#include "Internationalization/StringTable.h"
#include "Internationalization/StringTableCore.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "GameplayTagsManager.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/AssetData.h"
#include "Engine/DataAsset.h"
#include "ScopedTransaction.h"
#include "CortexEditorUtils.h"
#include "Misc/PackageName.h"

UDataTable* FCortexDataTableOps::LoadDataTable(const FString& TablePath, FCortexCommandResult& OutError)
{
	// Check if package exists before LoadObject to avoid SkipPackage warnings
	FString PkgName = FPackageName::ObjectPathToPackageName(TablePath);
	if (!FindPackage(nullptr, *PkgName) && !FPackageName::DoesPackageExist(PkgName))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::TableNotFound,
			FString::Printf(TEXT("DataTable not found: %s"), *TablePath)
		);
		return nullptr;
	}

	UDataTable* DataTable = LoadObject<UDataTable>(nullptr, *TablePath);
	if (DataTable == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::TableNotFound,
			FString::Printf(TEXT("DataTable not found: %s"), *TablePath)
		);
	}
	return DataTable;
}

TArray<UDataTable*> FCortexDataTableOps::GetParentTables(const UCompositeDataTable* CompositeTable)
{
	TArray<UDataTable*> Result;
	if (CompositeTable == nullptr)
	{
		return Result;
	}

	const FArrayProperty* ParentTablesProp = CastField<FArrayProperty>(
		UCompositeDataTable::StaticClass()->FindPropertyByName(TEXT("ParentTables"))
	);
	if (ParentTablesProp == nullptr)
	{
		UE_LOG(LogCortexData, Warning, TEXT("Could not find ParentTables property on UCompositeDataTable"));
		return Result;
	}

	FScriptArrayHelper ArrayHelper(ParentTablesProp, ParentTablesProp->ContainerPtrToValuePtr<void>(CompositeTable));
	const FObjectProperty* InnerProp = CastField<FObjectProperty>(ParentTablesProp->Inner);
	if (InnerProp == nullptr)
	{
		return Result;
	}

	for (int32 Index = 0; Index < ArrayHelper.Num(); ++Index)
	{
		UObject* Obj = InnerProp->GetObjectPropertyValue(ArrayHelper.GetRawPtr(Index));
		UDataTable* Table = Cast<UDataTable>(Obj);
		if (Table != nullptr)
		{
			Result.Add(Table);
		}
	}

	return Result;
}

TArray<TSharedPtr<FJsonValue>> FCortexDataTableOps::GetParentTablesJsonArray(const UCompositeDataTable* CompositeTable)
{
	TArray<TSharedPtr<FJsonValue>> JsonArray;
	TArray<UDataTable*> Parents = GetParentTables(CompositeTable);

	for (const UDataTable* Parent : Parents)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), Parent->GetName());
		Entry->SetStringField(TEXT("path"), Parent->GetPathName());
		JsonArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	return JsonArray;
}

static const FName RowStructureTagName(TEXT("RowStructure"));

FString FCortexDataTableOps::GetRowStructNameFromTag(const FAssetData& AssetData)
{
	FString RowStructPath;
	if (AssetData.GetTagValue(RowStructureTagName, RowStructPath))
	{
		FString ShortName;
		if (RowStructPath.Split(TEXT("."), nullptr, &ShortName, ESearchCase::IgnoreCase, ESearchDir::FromEnd))
		{
			return ShortName;
		}
		return RowStructPath;
	}
	return TEXT("None");
}

UDataTable* FCortexDataTableOps::FindSourceTableForRow(const UCompositeDataTable* CompositeTable, FName RowName)
{
	TArray<UDataTable*> Parents = GetParentTables(CompositeTable);

	// Search back-to-front: higher-index tables override lower-index ones
	for (int32 Index = Parents.Num() - 1; Index >= 0; --Index)
	{
		UDataTable* Parent = Parents[Index];
		if (Parent == nullptr)
		{
			continue;
		}

		// If parent is itself a composite, recurse
		const UCompositeDataTable* NestedComposite = Cast<UCompositeDataTable>(Parent);
		if (NestedComposite != nullptr)
		{
			UDataTable* NestedResult = FindSourceTableForRow(NestedComposite, RowName);
			if (NestedResult != nullptr)
			{
				return NestedResult;
			}
			continue;
		}

		if (Parent->FindRowUnchecked(RowName) != nullptr)
		{
			return Parent;
		}
	}

	return nullptr;
}

FCortexCommandResult FCortexDataTableOps::ListDatatables(const TSharedPtr<FJsonObject>& Params)
{
	FString PathFilter;
	bool bIncludeRowCount = false;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("path_filter"), PathFilter);
		Params->TryGetBoolField(TEXT("include_row_count"), bIncludeRowCount);
	}

	TArray<TSharedPtr<FJsonValue>> DatatablesArray;

	IAssetRegistry* AssetRegistry = IAssetRegistry::Get();
	if (AssetRegistry == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotReady,
			TEXT("Asset Registry not available"));
	}

	FARFilter Filter;
	Filter.ClassPaths.Add(UDataTable::StaticClass()->GetClassPathName());
	Filter.bRecursiveClasses = true;
	if (!PathFilter.IsEmpty())
	{
		Filter.PackagePaths.Add(FName(*PathFilter));
		Filter.bRecursivePaths = true;
	}

	TArray<FAssetData> AssetDataList;
	AssetRegistry->GetAssets(Filter, AssetDataList);

	for (const FAssetData& AssetData : AssetDataList)
	{
		FString AssetPath = AssetData.GetObjectPathString();

		TSharedRef<FJsonObject> EntryJson = MakeShared<FJsonObject>();
		EntryJson->SetStringField(TEXT("name"), AssetData.AssetName.ToString());
		EntryJson->SetStringField(TEXT("path"), AssetPath);

		// row_struct from AssetRegistry tag (no synchronous load required)
		EntryJson->SetStringField(TEXT("row_struct"), GetRowStructNameFromTag(AssetData));

		// is_composite from registry class data; row_count and parent_tables require a load and
		// are opt-in via include_row_count (issue #224: no synchronous loads by default).
		const UClass* AssetClass = AssetData.GetClass();
		const bool bIsComposite = AssetClass != nullptr && AssetClass->IsChildOf(UCompositeDataTable::StaticClass());
		EntryJson->SetBoolField(TEXT("is_composite"), bIsComposite);

		if (bIncludeRowCount)
		{
			UDataTable* DataTable = Cast<UDataTable>(AssetData.GetAsset());
			if (DataTable != nullptr)
			{
				EntryJson->SetNumberField(TEXT("row_count"), DataTable->GetRowMap().Num());
				if (bIsComposite)
				{
					EntryJson->SetArrayField(
						TEXT("parent_tables"), GetParentTablesJsonArray(Cast<UCompositeDataTable>(DataTable)));
				}
			}
		}

		DatatablesArray.Add(MakeShared<FJsonValueObject>(EntryJson));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("datatables"), DatatablesArray);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataTableOps::GetDatatableSchema(const TSharedPtr<FJsonObject>& Params)
{
	FString TablePath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("table_path"), TablePath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: table_path")
		);
	}

	FCortexCommandResult LoadError;
	UDataTable* DataTable = LoadDataTable(TablePath, LoadError);
	if (DataTable == nullptr)
	{
		return LoadError;
	}

	const UScriptStruct* RowStruct = DataTable->GetRowStruct();
	if (RowStruct == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidStructType,
			FString::Printf(TEXT("DataTable has no row struct: %s"), *TablePath)
		);
	}

	bool bIncludeInherited = true;
	if (Params.IsValid())
	{
		Params->TryGetBoolField(TEXT("include_inherited"), bIncludeInherited);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("table_path"), TablePath);
	Data->SetStringField(TEXT("row_struct_name"), RowStruct->GetName());
	Data->SetObjectField(TEXT("schema"), FCortexSerializer::GetStructSchema(RowStruct, bIncludeInherited));

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataTableOps::QueryDatatable(const TSharedPtr<FJsonObject>& Params)
{
	FString TablePath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("table_path"), TablePath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: table_path")
		);
	}

	FCortexCommandResult LoadError;
	UDataTable* DataTable = LoadDataTable(TablePath, LoadError);
	if (DataTable == nullptr)
	{
		return LoadError;
	}

	const UScriptStruct* RowStruct = DataTable->GetRowStruct();
	if (RowStruct == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidStructType,
			FString::Printf(TEXT("DataTable has no row struct: %s"), *TablePath)
		);
	}

	// Parse optional params
	FString RowNamePattern;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("row_name_pattern"), RowNamePattern);
	}

	int32 Offset = 0;
	int32 Limit = 25;
	if (Params.IsValid())
	{
		// TryGetNumberField returns double; cast to int32
		double OffsetVal = 0.0;
		if (Params->TryGetNumberField(TEXT("offset"), OffsetVal))
		{
			Offset = FMath::Max(0, static_cast<int32>(OffsetVal));
		}
		double LimitVal = 0.0;
		if (Params->TryGetNumberField(TEXT("limit"), LimitVal))
		{
			Limit = FMath::Max(1, static_cast<int32>(LimitVal));
		}
	}

	// Parse optional fields projection
	TSet<FString> FieldsProjection;
	if (Params.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* FieldsArray = nullptr;
		if (Params->TryGetArrayField(TEXT("fields"), FieldsArray) && FieldsArray != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& FieldValue : *FieldsArray)
			{
				FString FieldName;
				if (FieldValue.IsValid() && FieldValue->TryGetString(FieldName))
				{
					FieldsProjection.Add(FieldName);
				}
			}
		}
	}

	// Parse optional row_names (exact match list)
	TArray<FString> RowNamesList;
	if (Params.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* RowNamesArray = nullptr;
		if (Params->TryGetArrayField(TEXT("row_names"), RowNamesArray) && RowNamesArray != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& NameValue : *RowNamesArray)
			{
				FString Name;
				if (NameValue.IsValid() && NameValue->TryGetString(Name))
				{
					RowNamesList.Add(Name);
				}
			}
		}
	}

	// Filtering
	TArray<FName> FilteredRowNames;
	TArray<FString> MissingNames;

	if (RowNamesList.Num() > 0)
	{
		// Exact match: preserve requested order, track missing
		for (const FString& RequestedName : RowNamesList)
		{
			FName RowFName(*RequestedName);
			if (DataTable->FindRowUnchecked(RowFName) != nullptr)
			{
				FilteredRowNames.Add(RowFName);
			}
			else
			{
				MissingNames.Add(RequestedName);
			}
		}
	}
	else
	{
		// Wildcard pattern filtering
		TArray<FName> RowNames = DataTable->GetRowNames();
		for (const FName& Name : RowNames)
		{
			if (!RowNamePattern.IsEmpty())
			{
				if (!Name.ToString().MatchesWildcard(RowNamePattern))
				{
					continue;
				}
			}
			FilteredRowNames.Add(Name);
		}
	}

	const int32 TotalCount = FilteredRowNames.Num();

	// Apply pagination (skip for row_names mode — return all matched)
	const int32 StartIndex = (RowNamesList.Num() > 0) ? 0 : FMath::Min(Offset, TotalCount);
	const int32 EndIndex = (RowNamesList.Num() > 0) ? TotalCount : FMath::Min(StartIndex + Limit, TotalCount);

	TArray<TSharedPtr<FJsonValue>> RowsArray;
	for (int32 Index = StartIndex; Index < EndIndex; ++Index)
	{
		const FName& RowName = FilteredRowNames[Index];
		const void* RowData = DataTable->FindRowUnchecked(RowName);
		if (RowData == nullptr)
		{
			continue;
		}

		TSharedPtr<FJsonObject> RowJson = FCortexSerializer::StructToJson(RowStruct, RowData, FieldsProjection);

		TSharedRef<FJsonObject> EntryJson = MakeShared<FJsonObject>();
		EntryJson->SetStringField(TEXT("row_name"), RowName.ToString());
		EntryJson->SetObjectField(TEXT("row_data"), RowJson);

		RowsArray.Add(MakeShared<FJsonValueObject>(EntryJson));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("table_path"), TablePath);
	Data->SetArrayField(TEXT("rows"), RowsArray);
	Data->SetNumberField(TEXT("total_count"), TotalCount);
	Data->SetNumberField(TEXT("offset"), Offset);
	Data->SetNumberField(TEXT("limit"), Limit);

	if (MissingNames.Num() > 0)
	{
		TArray<TSharedPtr<FJsonValue>> MissingArray;
		for (const FString& Missing : MissingNames)
		{
			MissingArray.Add(MakeShared<FJsonValueString>(Missing));
		}
		Data->SetArrayField(TEXT("missing_rows"), MissingArray);
	}

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataTableOps::GetDatatableRow(const TSharedPtr<FJsonObject>& Params)
{
	FString TablePath;
	FString RowName;

	bool bHasParams = Params.IsValid()
		&& Params->TryGetStringField(TEXT("table_path"), TablePath)
		&& Params->TryGetStringField(TEXT("row_name"), RowName);

	if (!bHasParams)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: table_path and row_name")
		);
	}

	FCortexCommandResult LoadError;
	UDataTable* DataTable = LoadDataTable(TablePath, LoadError);
	if (DataTable == nullptr)
	{
		return LoadError;
	}

	const void* RowData = DataTable->FindRowUnchecked(FName(*RowName));
	if (RowData == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::RowNotFound,
			FString::Printf(TEXT("Row not found: %s"), *RowName)
		);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("table_path"), TablePath);
	Data->SetStringField(TEXT("row_name"), RowName);
	Data->SetStringField(TEXT("row_struct"), DataTable->GetRowStruct()->GetName());
	Data->SetObjectField(TEXT("row_data"), FCortexSerializer::StructToJson(DataTable->GetRowStruct(), RowData));

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataTableOps::AddDatatableRow(const TSharedPtr<FJsonObject>& Params)
{
	FString TablePath;
	FString RowName;

	bool bHasParams = Params.IsValid()
		&& Params->TryGetStringField(TEXT("table_path"), TablePath)
		&& Params->TryGetStringField(TEXT("row_name"), RowName);

	if (!bHasParams)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: table_path and row_name")
		);
	}

	const TSharedPtr<FJsonObject>* RowData = nullptr;
	if (!Params->TryGetObjectField(TEXT("row_data"), RowData) || RowData == nullptr || !(*RowData).IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: row_data")
		);
	}

	FCortexCommandResult LoadError;
	UDataTable* DataTable = LoadDataTable(TablePath, LoadError);
	if (DataTable == nullptr)
	{
		return LoadError;
	}

	// Block writes to composite DataTables
	const UCompositeDataTable* CompositeTable = Cast<UCompositeDataTable>(DataTable);
	if (CompositeTable != nullptr)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetArrayField(TEXT("parent_tables"), GetParentTablesJsonArray(CompositeTable));
		return FCortexCommandRouter::Error(
			CortexErrorCodes::CompositeWriteBlocked,
			FString::Printf(TEXT("Cannot add rows to CompositeDataTable '%s'. Add to one of its source tables instead."), *DataTable->GetName()),
			Details
		);
	}

	const FName RowFName(*RowName);
	if (DataTable->FindRowUnchecked(RowFName) != nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::RowAlreadyExists,
			FString::Printf(TEXT("Row already exists: %s"), *RowName)
		);
	}

	const UScriptStruct* RowStruct = DataTable->GetRowStruct();
	if (RowStruct == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidStructType,
			FString::Printf(TEXT("DataTable has no row struct: %s"), *TablePath)
		);
	}

	uint8* RowMemory = static_cast<uint8*>(FMemory::Malloc(RowStruct->GetStructureSize()));
	RowStruct->InitializeStruct(RowMemory);

	TArray<FString> Warnings;
	bool bDeserializeSuccess = FCortexSerializer::JsonToStruct(*RowData, RowStruct, RowMemory, DataTable, Warnings);

	if (!bDeserializeSuccess)
	{
		RowStruct->DestroyStruct(RowMemory);
		FMemory::Free(RowMemory);
		return FCortexDataMutationHelpers::MakeDeserializeError(
			Warnings,
			TEXT("Failed to deserialize row_data into row struct")).ToCommandResult();
	}

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex:Add Row '%s' to '%s'"), *RowName, *DataTable->GetName())
	));
	DataTable->Modify();

	AddDataTableRowCompat(DataTable, RowFName, RowMemory, RowStruct);

	RowStruct->DestroyStruct(RowMemory);
	FMemory::Free(RowMemory);

	DataTable->MarkPackageDirty();
	FCortexEditorUtils::NotifyAssetModified(DataTable);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("row_name"), RowName);

	if (Warnings.Num() > 0)
	{
		TArray<TSharedPtr<FJsonValue>> WarningsArray;
		for (const FString& Warning : Warnings)
		{
			WarningsArray.Add(MakeShared<FJsonValueString>(Warning));
		}
		Data->SetArrayField(TEXT("warnings"), WarningsArray);
	}

	FCortexCommandResult Result = FCortexCommandRouter::Success(Data);
	Result.Warnings = MoveTemp(Warnings);
	return Result;
}

FCortexCommandResult FCortexDataTableOps::UpdateDatatableRow(const TSharedPtr<FJsonObject>& Params)
{
	check(IsInGameThread());

	FCortexUpdateDatatableRowMutationRequest Request;
	FCortexDataMutationResult Result = FCortexDataMutationHelpers::ParseUpdateDatatableRowParams(Params, Request);
	if (!Result.bSuccess)
	{
		return Result.ToCommandResult();
	}

	FCortexUpdateDatatableRowMutationPlan Plan;
	Result = FCortexDataMutationHelpers::BuildUpdateDatatableRowPlan(Request, Plan);
	if (!Result.bSuccess)
	{
		return Result.ToCommandResult();
	}

	Result = Request.bDryRun
		? FCortexDataMutationHelpers::PreviewUpdateDatatableRow(Plan)
		: FCortexDataMutationHelpers::ApplyUpdateDatatableRow(Plan);
	return Result.ToCommandResult();
}

FCortexCommandResult FCortexDataTableOps::DeleteDatatableRow(const TSharedPtr<FJsonObject>& Params)
{
	FString TablePath;
	FString RowName;

	bool bHasParams = Params.IsValid()
		&& Params->TryGetStringField(TEXT("table_path"), TablePath)
		&& Params->TryGetStringField(TEXT("row_name"), RowName);

	if (!bHasParams)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: table_path and row_name")
		);
	}

	FCortexCommandResult LoadError;
	UDataTable* DataTable = LoadDataTable(TablePath, LoadError);
	if (DataTable == nullptr)
	{
		return LoadError;
	}

	const FName RowFName(*RowName);

	// Auto-resolve composite to source table
	FString CompositeTablePath;
	const UCompositeDataTable* CompositeTable = Cast<UCompositeDataTable>(DataTable);
	if (CompositeTable != nullptr)
	{
		UDataTable* SourceTable = FindSourceTableForRow(CompositeTable, RowFName);
		if (SourceTable == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::RowNotFound,
				FString::Printf(TEXT("Row '%s' not found in any source table of composite '%s'"), *RowName, *DataTable->GetName())
			);
		}
		CompositeTablePath = TablePath;
		DataTable = SourceTable;
		UE_LOG(LogCortexData, Log, TEXT("Auto-resolved composite '%s' -> source table '%s' for row '%s'"),
			*CompositeTablePath, *DataTable->GetPathName(), *RowName);
	}

	if (DataTable->FindRowUnchecked(RowFName) == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::RowNotFound,
			FString::Printf(TEXT("Row not found: %s"), *RowName)
		);
	}

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex:Delete Row '%s' from '%s'"), *RowName, *DataTable->GetName())
	));
	DataTable->Modify();

	// Workaround: UE 5.6 UDataTable::RemoveRow() triggers
	// HandleDataTableChanged via FScopedDataTableChange destructor,
	// which asserts on the deleted row (Pair != nullptr in TMap).
	// Manually remove from the row map and free the memory instead.
	const UScriptStruct* RowStruct = DataTable->GetRowStruct();
	TMap<FName, uint8*>& RowMap = const_cast<TMap<FName, uint8*>&>(DataTable->GetRowMap());
	uint8* RemovedRowData = nullptr;
	if (RowMap.RemoveAndCopyValue(RowFName, RemovedRowData))
	{
		if (RemovedRowData)
		{
			if (RowStruct)
			{
				RowStruct->DestroyStruct(RemovedRowData);
			}
			FMemory::Free(RemovedRowData);
		}
	}
	DataTable->MarkPackageDirty();
	FCortexEditorUtils::NotifyAssetModified(DataTable);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("row_name"), RowName);

	if (!CompositeTablePath.IsEmpty())
	{
		Data->SetStringField(TEXT("source_table_path"), DataTable->GetPathName());
		Data->SetStringField(TEXT("composite_table_path"), CompositeTablePath);
	}

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataTableOps::ImportDatatableJson(const TSharedPtr<FJsonObject>& Params)
{
	check(IsInGameThread());

	FCortexImportDatatableJsonMutationRequest Request;
	FCortexDataMutationResult Result = FCortexDataMutationHelpers::ParseImportDatatableJsonParams(Params, Request);
	if (!Result.bSuccess)
	{
		return Result.ToCommandResult();
	}

	FCortexImportDatatableJsonMutationPlan Plan;
	Result = FCortexDataMutationHelpers::BuildImportDatatableJsonPlan(Request, Plan);
	if (!Result.bSuccess)
	{
		return Result.ToCommandResult();
	}

	Result = Request.bDryRun
		? FCortexDataMutationHelpers::PreviewImportDatatableJson(Plan)
		: FCortexDataMutationHelpers::ApplyImportDatatableJson(Plan);
	return Result.ToCommandResult();
}

FCortexCommandResult FCortexDataTableOps::GetStructSchema(const TSharedPtr<FJsonObject>& Params)
{
	FString StructName;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("struct_name"), StructName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: struct_name")
		);
	}

	UScriptStruct* FoundStruct = nullptr;
	FString ResolveError;
	if (!CortexDataStructResolver::ResolveStructByName(StructName, FoundStruct, ResolveError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidStructType, ResolveError);
	}

	bool bIncludeSubtypes = false;
	if (Params.IsValid())
	{
		Params->TryGetBoolField(TEXT("include_subtypes"), bIncludeSubtypes);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetObjectField(TEXT("schema"), FCortexSerializer::GetStructSchema(FoundStruct));

	if (bIncludeSubtypes)
	{
		TArray<UScriptStruct*> Subtypes = FCortexSerializer::FindInstancedStructSubtypes(FoundStruct);
		TArray<TSharedPtr<FJsonValue>> SubtypeSchemas;
		for (const UScriptStruct* Subtype : Subtypes)
		{
			SubtypeSchemas.Add(MakeShared<FJsonValueObject>(FCortexSerializer::GetStructSchema(Subtype)));
		}
		Data->SetArrayField(TEXT("subtypes"), SubtypeSchemas);
	}

	return FCortexCommandRouter::Success(Data);
}

/** Recursively search struct fields for a substring match. Appends matching {field, value} pairs. */
static void SearchRowFields(
	const UStruct* StructType,
	const void* StructData,
	const FString& SearchText,
	const TSet<FString>& FieldFilter,
	const FString& FieldPrefix,
	TArray<TSharedPtr<FJsonValue>>& OutMatches)
{
	for (TFieldIterator<FProperty> It(StructType); It; ++It)
	{
		const FProperty* Property = *It;
		const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(StructData);
		const FString FieldPath = FieldPrefix.IsEmpty()
			? Property->GetName()
			: FieldPrefix + TEXT(".") + Property->GetName();

		// If field filter is set, skip fields that don't match
		if (FieldFilter.Num() > 0 && !FieldFilter.Contains(FieldPath) && !FieldFilter.Contains(Property->GetName()))
		{
			// Still recurse into structs if any filter path starts with this prefix
			if (const FStructProperty* StructProp = CastField<FStructProperty>(Property))
			{
				bool bHasChildMatch = false;
				const FString Prefix = FieldPath + TEXT(".");
				for (const FString& Filter : FieldFilter)
				{
					if (Filter.StartsWith(Prefix))
					{
						bHasChildMatch = true;
						break;
					}
				}
				if (bHasChildMatch)
				{
					const UScriptStruct* InnerStruct = StructProp->Struct;
					if (InnerStruct != FGameplayTag::StaticStruct()
						&& InnerStruct != TBaseStructure<FSoftObjectPath>::Get()
						&& InnerStruct != FInstancedStruct::StaticStruct())
					{
						SearchRowFields(InnerStruct, ValuePtr, SearchText, FieldFilter, FieldPath, OutMatches);
					}
				}
			}
			continue;
		}

		// Check FText
		if (const FTextProperty* TextProp = CastField<FTextProperty>(Property))
		{
			const FText& TextVal = TextProp->GetPropertyValue(ValuePtr);
			const FString* SourceString = FTextInspector::GetSourceString(TextVal);
			FString StringToSearch = (SourceString != nullptr && !SourceString->IsEmpty())
				? *SourceString
				: TextVal.ToString();

			if (StringToSearch.Contains(SearchText, ESearchCase::IgnoreCase))
			{
				TSharedRef<FJsonObject> Match = MakeShared<FJsonObject>();
				Match->SetStringField(TEXT("field"), FieldPath);
				Match->SetStringField(TEXT("value"), StringToSearch);
				OutMatches.Add(MakeShared<FJsonValueObject>(Match));
			}
			continue;
		}

		// Check FString
		if (const FStrProperty* StrProp = CastField<FStrProperty>(Property))
		{
			const FString& StringVal = StrProp->GetPropertyValue(ValuePtr);
			if (StringVal.Contains(SearchText, ESearchCase::IgnoreCase))
			{
				TSharedRef<FJsonObject> Match = MakeShared<FJsonObject>();
				Match->SetStringField(TEXT("field"), FieldPath);
				Match->SetStringField(TEXT("value"), StringVal);
				OutMatches.Add(MakeShared<FJsonValueObject>(Match));
			}
			continue;
		}

		// Check FName
		if (const FNameProperty* NameProp = CastField<FNameProperty>(Property))
		{
			const FString NameStr = NameProp->GetPropertyValue(ValuePtr).ToString();
			if (NameStr.Contains(SearchText, ESearchCase::IgnoreCase))
			{
				TSharedRef<FJsonObject> Match = MakeShared<FJsonObject>();
				Match->SetStringField(TEXT("field"), FieldPath);
				Match->SetStringField(TEXT("value"), NameStr);
				OutMatches.Add(MakeShared<FJsonValueObject>(Match));
			}
			continue;
		}

		// Recurse into nested structs (skip GameplayTag, SoftObjectPath, InstancedStruct)
		if (const FStructProperty* StructProp = CastField<FStructProperty>(Property))
		{
			const UScriptStruct* InnerStruct = StructProp->Struct;
			if (InnerStruct != FGameplayTag::StaticStruct()
				&& InnerStruct != TBaseStructure<FSoftObjectPath>::Get()
				&& InnerStruct != FInstancedStruct::StaticStruct())
			{
				SearchRowFields(InnerStruct, ValuePtr, SearchText, FieldFilter, FieldPath, OutMatches);
			}
		}
	}
}

static bool ShouldScanStructForStringTableRefs(const UScriptStruct* StructType)
{
	return StructType != nullptr
		&& StructType != FGameplayTag::StaticStruct()
		&& StructType != TBaseStructure<FSoftObjectPath>::Get()
		&& StructType != FInstancedStruct::StaticStruct();
}

static bool MatchesStringTableRefFilter(
	const FName& TableId,
	const FString& Key,
	const FString& StringTablePath,
	const FString& KeyPattern,
	const TSet<FString>& Keys)
{
	if (!StringTablePath.IsEmpty() && TableId.ToString() != StringTablePath)
	{
		return false;
	}
	if (!KeyPattern.IsEmpty() && !Key.MatchesWildcard(KeyPattern))
	{
		return false;
	}
	if (Keys.Num() > 0 && !Keys.Contains(Key))
	{
		return false;
	}
	return true;
}

void FCortexDataTableOps::ScanStringTableReferences(
	const UStruct* StructType,
	const void* StructData,
	const FString& TablePath,
	const FString& RowName,
	const FString& StringTablePath,
	const FString& KeyPattern,
	const TSet<FString>& Keys,
	const FString& FieldPrefix,
	TArray<TSharedPtr<FJsonValue>>& OutReferences)
{
	if (StructType == nullptr || StructData == nullptr)
	{
		return;
	}

	for (TFieldIterator<FProperty> It(StructType); It; ++It)
	{
		const FProperty* Property = *It;
		const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(StructData);
		const FString FieldPath = FieldPrefix.IsEmpty()
			? Property->GetName()
			: FieldPrefix + TEXT(".") + Property->GetName();

		if (const FTextProperty* TextProp = CastField<FTextProperty>(Property))
		{
			const FText& TextValue = TextProp->GetPropertyValue(ValuePtr);
			FName TableId;
			FString Key;
			if (FTextInspector::GetTableIdAndKey(TextValue, TableId, Key)
				&& MatchesStringTableRefFilter(TableId, Key, StringTablePath, KeyPattern, Keys))
			{
				TSharedRef<FJsonObject> Reference = MakeShared<FJsonObject>();
				Reference->SetStringField(TEXT("table_path"), TablePath);
				Reference->SetStringField(TEXT("row_name"), RowName);
				Reference->SetStringField(TEXT("field_path"), FieldPath);
				Reference->SetStringField(TEXT("string_table_id"), TableId.ToString());
				Reference->SetStringField(TEXT("key"), Key);
				Reference->SetStringField(TEXT("value"), TextValue.ToString());
				OutReferences.Add(MakeShared<FJsonValueObject>(Reference));
			}
			continue;
		}

		if (const FStructProperty* StructProp = CastField<FStructProperty>(Property))
		{
			if (ShouldScanStructForStringTableRefs(StructProp->Struct))
			{
				ScanStringTableReferences(
					StructProp->Struct,
					ValuePtr,
					TablePath,
					RowName,
					StringTablePath,
					KeyPattern,
					Keys,
					FieldPath,
					OutReferences);
			}
			continue;
		}

		if (const FArrayProperty* ArrayProp = CastField<FArrayProperty>(Property))
		{
			FScriptArrayHelper ArrayHelper(ArrayProp, ValuePtr);
			for (int32 Index = 0; Index < ArrayHelper.Num(); ++Index)
			{
				const FString ElementPath = FString::Printf(TEXT("%s[%d]"), *FieldPath, Index);
				if (const FTextProperty* InnerTextProp = CastField<FTextProperty>(ArrayProp->Inner))
				{
					const FText& TextValue = InnerTextProp->GetPropertyValue(ArrayHelper.GetRawPtr(Index));
					FName TableId;
					FString Key;
					if (FTextInspector::GetTableIdAndKey(TextValue, TableId, Key)
						&& MatchesStringTableRefFilter(TableId, Key, StringTablePath, KeyPattern, Keys))
					{
						TSharedRef<FJsonObject> Reference = MakeShared<FJsonObject>();
						Reference->SetStringField(TEXT("table_path"), TablePath);
						Reference->SetStringField(TEXT("row_name"), RowName);
						Reference->SetStringField(TEXT("field_path"), ElementPath);
						Reference->SetStringField(TEXT("string_table_id"), TableId.ToString());
						Reference->SetStringField(TEXT("key"), Key);
						Reference->SetStringField(TEXT("value"), TextValue.ToString());
						OutReferences.Add(MakeShared<FJsonValueObject>(Reference));
					}
				}
				else if (const FStructProperty* InnerStructProp = CastField<FStructProperty>(ArrayProp->Inner))
				{
					if (ShouldScanStructForStringTableRefs(InnerStructProp->Struct))
					{
						ScanStringTableReferences(
							InnerStructProp->Struct,
							ArrayHelper.GetRawPtr(Index),
							TablePath,
							RowName,
							StringTablePath,
							KeyPattern,
							Keys,
							ElementPath,
							OutReferences);
					}
				}
			}
		}
	}
}

FCortexCommandResult FCortexDataTableOps::SearchDatatableContent(const TSharedPtr<FJsonObject>& Params)
{
	FString TablePath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("table_path"), TablePath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: table_path")
		);
	}

	FString SearchMode;
	Params->TryGetStringField(TEXT("search_mode"), SearchMode);
	const bool bSearchStringTableRefs = SearchMode == TEXT("string_table_refs");
	if (!SearchMode.IsEmpty() && !bSearchStringTableRefs)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidValue,
			FString::Printf(TEXT("Unsupported search_mode: %s"), *SearchMode)
		);
	}

	FString SearchText;
	if (!bSearchStringTableRefs
		&& (!Params->TryGetStringField(TEXT("search_text"), SearchText) || SearchText.IsEmpty()))
	{
		// Accept "query" as alias for "search_text"
		if (!Params->TryGetStringField(TEXT("query"), SearchText) || SearchText.IsEmpty())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("Missing or empty required param: search_text (or query)")
			);
		}
	}

	FCortexCommandResult LoadError;
	UDataTable* DataTable = LoadDataTable(TablePath, LoadError);
	if (DataTable == nullptr)
	{
		return LoadError;
	}

	const UScriptStruct* RowStruct = DataTable->GetRowStruct();
	if (RowStruct == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidStructType,
			FString::Printf(TEXT("DataTable has no row struct: %s"), *TablePath)
		);
	}

	// Parse optional fields filter
	TSet<FString> FieldFilter;
	const TArray<TSharedPtr<FJsonValue>>* FieldsArray = nullptr;
	if (Params->TryGetArrayField(TEXT("fields"), FieldsArray) && FieldsArray != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& FieldValue : *FieldsArray)
		{
			FString FieldName;
			if (FieldValue.IsValid() && FieldValue->TryGetString(FieldName))
			{
				FieldFilter.Add(FieldName);
			}
		}
	}

	// Parse optional preview_fields
	TArray<FString> PreviewFields;
	const TArray<TSharedPtr<FJsonValue>>* PreviewArray = nullptr;
	if (Params->TryGetArrayField(TEXT("preview_fields"), PreviewArray) && PreviewArray != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& FieldValue : *PreviewArray)
		{
			FString FieldName;
			if (FieldValue.IsValid() && FieldValue->TryGetString(FieldName))
			{
				PreviewFields.Add(FieldName);
			}
		}
	}

	// Parse limit
	int32 Limit = 20;
	double LimitVal = 0.0;
	if (Params->TryGetNumberField(TEXT("limit"), LimitVal))
	{
		Limit = FMath::Max(1, static_cast<int32>(LimitVal));
	}

	if (bSearchStringTableRefs)
	{
		FString StringTablePath;
		FString KeyPattern;
		Params->TryGetStringField(TEXT("string_table_path"), StringTablePath);
		Params->TryGetStringField(TEXT("key_pattern"), KeyPattern);

		TSet<FString> Keys;
		const TArray<TSharedPtr<FJsonValue>>* KeysArray = nullptr;
		if (Params->TryGetArrayField(TEXT("keys"), KeysArray) && KeysArray != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& KeyValue : *KeysArray)
			{
				FString Key;
				if (KeyValue.IsValid() && KeyValue->TryGetString(Key))
				{
					Keys.Add(Key);
				}
			}
		}

		TArray<TSharedPtr<FJsonValue>> ReferencesArray;
		for (const FName& RowName : DataTable->GetRowNames())
		{
			if (ReferencesArray.Num() >= Limit)
			{
				break;
			}

			const void* RowData = DataTable->FindRowUnchecked(RowName);
			if (RowData == nullptr)
			{
				continue;
			}

			ScanStringTableReferences(
				RowStruct,
				RowData,
				TablePath,
				RowName.ToString(),
				StringTablePath,
				KeyPattern,
				Keys,
				FString(),
				ReferencesArray);

			if (ReferencesArray.Num() > Limit)
			{
				ReferencesArray.SetNum(Limit);
			}
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("table_path"), TablePath);
		Data->SetStringField(TEXT("search_mode"), SearchMode);
		Data->SetStringField(TEXT("string_table_path"), StringTablePath);
		Data->SetStringField(TEXT("key_pattern"), KeyPattern);
		Data->SetNumberField(TEXT("total_matches"), ReferencesArray.Num());
		Data->SetNumberField(TEXT("limit"), Limit);
		Data->SetArrayField(TEXT("results"), ReferencesArray);

		return FCortexCommandRouter::Success(Data);
	}

	// Search all rows
	TArray<FName> RowNames = DataTable->GetRowNames();
	TArray<TSharedPtr<FJsonValue>> ResultsArray;
	int32 TotalMatches = 0;

	for (const FName& RowName : RowNames)
	{
		if (TotalMatches >= Limit)
		{
			break;
		}

		const void* RowData = DataTable->FindRowUnchecked(RowName);
		if (RowData == nullptr)
		{
			continue;
		}

		TArray<TSharedPtr<FJsonValue>> Matches;

		// Check row name against search text before scanning field values
		const FString RowNameStr = RowName.ToString();
		if (RowNameStr.Contains(SearchText, ESearchCase::IgnoreCase))
		{
			TSharedPtr<FJsonObject> NameMatch = MakeShared<FJsonObject>();
			NameMatch->SetStringField(TEXT("field"), TEXT("row_name"));
			NameMatch->SetStringField(TEXT("value"), RowNameStr);
			Matches.Add(MakeShared<FJsonValueObject>(NameMatch));
		}

		// Also search field values
		SearchRowFields(RowStruct, RowData, SearchText, FieldFilter, FString(), Matches);

		if (Matches.Num() == 0)
		{
			continue;
		}

		++TotalMatches;

		TSharedRef<FJsonObject> ResultEntry = MakeShared<FJsonObject>();
		ResultEntry->SetStringField(TEXT("row_name"), RowName.ToString());
		ResultEntry->SetArrayField(TEXT("matches"), Matches);

		// Build preview from requested fields (pre-serialization filter)
		if (PreviewFields.Num() > 0)
		{
			TSet<FString> PreviewFieldsSet(PreviewFields);
			TSharedPtr<FJsonObject> Preview = FCortexSerializer::StructToJson(RowStruct, RowData, PreviewFieldsSet);
			ResultEntry->SetObjectField(TEXT("preview"), Preview);
		}

		ResultsArray.Add(MakeShared<FJsonValueObject>(ResultEntry));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("table_path"), TablePath);
	Data->SetStringField(TEXT("search_text"), SearchText);
	Data->SetNumberField(TEXT("total_matches"), TotalMatches);
	Data->SetNumberField(TEXT("limit"), Limit);
	Data->SetArrayField(TEXT("results"), ResultsArray);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataTableOps::GetDataCatalog(const TSharedPtr<FJsonObject>& Params)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

	// Parse and validate the section selection BEFORE any per-section registry/load work. An
	// omitted or empty 'sections' builds every section; an unknown name refuses instead of
	// silently building everything.
	static const FString SectionDatatables = TEXT("datatables");
	static const FString SectionGameplayTags = TEXT("gameplay_tags");
	static const FString SectionDataAssets = TEXT("data_assets");
	static const FString SectionStringTables = TEXT("string_tables");
	static const FString SectionCurveTables = TEXT("curve_tables");

	TSet<FString> SelectedSections;
	if (Params.IsValid() && Params->HasField(TEXT("sections")))
	{
		const TArray<TSharedPtr<FJsonValue>>* SectionsArray = nullptr;
		if (!Params->TryGetArrayField(TEXT("sections"), SectionsArray) || SectionsArray == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("'sections' must be an array of section names"));
		}

		for (const TSharedPtr<FJsonValue>& SectionValue : *SectionsArray)
		{
			FString SectionName;
			if (!SectionValue.IsValid() || !SectionValue->TryGetString(SectionName) || SectionName.IsEmpty())
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					TEXT("Every 'sections' entry must be a non-empty section name string"));
			}

			if (SectionName != SectionDatatables
				&& SectionName != SectionGameplayTags
				&& SectionName != SectionDataAssets
				&& SectionName != SectionStringTables
				&& SectionName != SectionCurveTables)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(
						TEXT("Unknown catalog section '%s'. Valid sections: datatables, gameplay_tags, "
							 "data_assets, string_tables, curve_tables"),
						*SectionName));
			}

			SelectedSections.Add(SectionName);
		}
	}

	const bool bAllSections = SelectedSections.Num() == 0;
	auto bBuildSection = [&SelectedSections, bAllSections](const FString& SectionName)
	{
		return bAllSections || SelectedSections.Contains(SectionName);
	};

	bool bIncludeAssetPaths = false;
	bool bIncludeRowCount = false;
	if (Params.IsValid())
	{
		Params->TryGetBoolField(TEXT("include_asset_paths"), bIncludeAssetPaths);
		Params->TryGetBoolField(TEXT("include_row_count"), bIncludeRowCount);
	}

	// --- DataTables section ---
	if (bBuildSection(SectionDatatables))
	{
		TArray<TSharedPtr<FJsonValue>> DatatablesArray;

		IAssetRegistry* AssetRegistry = IAssetRegistry::Get();
		if (AssetRegistry != nullptr)
		{
			FARFilter Filter;
			Filter.ClassPaths.Add(UDataTable::StaticClass()->GetClassPathName());
			Filter.bRecursiveClasses = true;
			Filter.PackagePaths.Add(FName(TEXT("/Game")));
			Filter.bRecursivePaths = true;

			TArray<FAssetData> AssetDataList;
			AssetRegistry->GetAssets(Filter, AssetDataList);

			for (const FAssetData& AssetData : AssetDataList)
			{
				// Skip internal engine subpaths under /Game/
				const FString PackagePath = AssetData.PackagePath.ToString();
				if (PackagePath.Contains(TEXT("__ExternalActors__"))
					|| PackagePath.Contains(TEXT("__ExternalObjects__"))
					|| PackagePath.Contains(TEXT("/Developers/"))
					|| PackagePath.Contains(TEXT("/Collections/")))
				{
					continue;
				}

				TSharedRef<FJsonObject> EntryJson = MakeShared<FJsonObject>();
				EntryJson->SetStringField(TEXT("name"), AssetData.AssetName.ToString());
				EntryJson->SetStringField(TEXT("path"), AssetData.GetObjectPathString());

				// row_struct from AssetRegistry tag (no synchronous load required)
				EntryJson->SetStringField(TEXT("row_struct"), GetRowStructNameFromTag(AssetData));

				// is_composite from registry class data; row_count, parent_tables and top_fields
				// require a load and are opt-in via include_row_count (issue #224).
				const UClass* AssetClass = AssetData.GetClass();
		const bool bIsComposite = AssetClass != nullptr && AssetClass->IsChildOf(UCompositeDataTable::StaticClass());
				EntryJson->SetBoolField(TEXT("is_composite"), bIsComposite);

				if (bIncludeRowCount)
				{
					UDataTable* DataTable = Cast<UDataTable>(AssetData.GetAsset());
					if (DataTable != nullptr)
					{
						EntryJson->SetNumberField(TEXT("row_count"), DataTable->GetRowMap().Num());

						if (bIsComposite)
						{
							EntryJson->SetArrayField(
								TEXT("parent_tables"), GetParentTablesJsonArray(Cast<UCompositeDataTable>(DataTable)));
						}

						// top_fields: first 8 field names from the row struct
						const UScriptStruct* RowStruct = DataTable->GetRowStruct();
						if (RowStruct != nullptr)
						{
							TArray<TSharedPtr<FJsonValue>> FieldNamesArray;
							int32 FieldCount = 0;
							for (TFieldIterator<FProperty> PropIt(RowStruct); PropIt && FieldCount < 8; ++PropIt, ++FieldCount)
							{
								FieldNamesArray.Add(MakeShared<FJsonValueString>(PropIt->GetName()));
							}
							EntryJson->SetArrayField(TEXT("top_fields"), FieldNamesArray);
						}
					}
				}

				DatatablesArray.Add(MakeShared<FJsonValueObject>(EntryJson));
			}
		}

		Data->SetArrayField(TEXT("datatables"), DatatablesArray);
	}

	// --- GameplayTag prefixes section ---
	if (bBuildSection(SectionGameplayTags))
	{
		UGameplayTagsManager& TagManager = UGameplayTagsManager::Get();
		FGameplayTagContainer AllTags;
		TagManager.RequestAllGameplayTags(AllTags, false);

		// Count tags by top-level prefix (first segment before '.')
		TMap<FString, int32> PrefixCounts;
		for (const FGameplayTag& Tag : AllTags)
		{
			FString TagString = Tag.ToString();
			int32 DotIndex = INDEX_NONE;
			if (TagString.FindChar(TEXT('.'), DotIndex))
			{
				FString Prefix = TagString.Left(DotIndex);
				PrefixCounts.FindOrAdd(Prefix)++;
			}
			else
			{
				PrefixCounts.FindOrAdd(TagString)++;
			}
		}

		TArray<TSharedPtr<FJsonValue>> PrefixArray;
		for (const auto& Pair : PrefixCounts)
		{
			TSharedRef<FJsonObject> PrefixEntry = MakeShared<FJsonObject>();
			PrefixEntry->SetStringField(TEXT("prefix"), Pair.Key);
			PrefixEntry->SetNumberField(TEXT("count"), Pair.Value);
			PrefixArray.Add(MakeShared<FJsonValueObject>(PrefixEntry));
		}

		Data->SetArrayField(TEXT("tag_prefixes"), PrefixArray);
	}

	// --- DataAsset classes section ---
	if (bBuildSection(SectionDataAssets))
	{
		IAssetRegistry* AssetRegistry = IAssetRegistry::Get();
		if (AssetRegistry != nullptr)
		{
			FARFilter Filter;
			Filter.ClassPaths.Add(UDataAsset::StaticClass()->GetClassPathName());
			Filter.bRecursiveClasses = true;
			Filter.PackagePaths.Add(FName(TEXT("/Game")));
			Filter.bRecursivePaths = true;

			TArray<FAssetData> AssetDataList;
			AssetRegistry->GetAssets(Filter, AssetDataList);

			// Group by class name
			TMap<FString, int32> ClassCounts;
			TMap<FString, FString> ClassExamplePath;
			TMap<FString, TArray<FString>> ClassAssetPaths;
			for (const FAssetData& AssetData : AssetDataList)
			{
				const FString PackagePath = AssetData.PackagePath.ToString();
				if (PackagePath.Contains(TEXT("__ExternalActors__"))
					|| PackagePath.Contains(TEXT("__ExternalObjects__"))
					|| PackagePath.Contains(TEXT("/Developers/"))
					|| PackagePath.Contains(TEXT("/Collections/")))
				{
					continue;
				}

				FString ClassName = AssetData.AssetClassPath.GetAssetName().ToString();
				const FString ObjectPath = AssetData.GetObjectPathString();
				ClassCounts.FindOrAdd(ClassName)++;
				if (bIncludeAssetPaths)
				{
					ClassAssetPaths.FindOrAdd(ClassName).Add(ObjectPath);
				}
				if (!ClassExamplePath.Contains(ClassName))
				{
					ClassExamplePath.Add(ClassName, ObjectPath);
				}
			}

			TArray<TSharedPtr<FJsonValue>> ClassArray;
			for (const auto& Pair : ClassCounts)
			{
				TSharedRef<FJsonObject> ClassEntry = MakeShared<FJsonObject>();
				ClassEntry->SetStringField(TEXT("class_name"), Pair.Key);
				ClassEntry->SetNumberField(TEXT("count"), Pair.Value);
				if (const FString* Example = ClassExamplePath.Find(Pair.Key))
				{
					ClassEntry->SetStringField(TEXT("example_path"), *Example);
				}
				if (const TArray<FString>* AssetPaths = ClassAssetPaths.Find(Pair.Key))
				{
					TArray<TSharedPtr<FJsonValue>> AssetPathArray;
					for (const FString& Path : *AssetPaths)
					{
						AssetPathArray.Add(MakeShared<FJsonValueString>(Path));
					}
					ClassEntry->SetArrayField(TEXT("asset_paths"), AssetPathArray);
				}
				ClassArray.Add(MakeShared<FJsonValueObject>(ClassEntry));
			}

			Data->SetArrayField(TEXT("data_asset_classes"), ClassArray);
		}
		else
		{
			Data->SetArrayField(TEXT("data_asset_classes"), TArray<TSharedPtr<FJsonValue>>());
		}
	}

	// --- StringTables section ---
	if (bBuildSection(SectionStringTables))
	{
		IAssetRegistry* AssetRegistry = IAssetRegistry::Get();
		if (AssetRegistry != nullptr)
		{
			FARFilter Filter;
			Filter.ClassPaths.Add(UStringTable::StaticClass()->GetClassPathName());
			Filter.bRecursiveClasses = true;
			Filter.PackagePaths.Add(FName(TEXT("/Game")));
			Filter.bRecursivePaths = true;

			TArray<FAssetData> AssetDataList;
			AssetRegistry->GetAssets(Filter, AssetDataList);

			TArray<TSharedPtr<FJsonValue>> StringTableArray;
			for (const FAssetData& AssetData : AssetDataList)
			{
				const FString PackagePath = AssetData.PackagePath.ToString();
				if (PackagePath.Contains(TEXT("__ExternalActors__"))
					|| PackagePath.Contains(TEXT("__ExternalObjects__"))
					|| PackagePath.Contains(TEXT("/Developers/"))
					|| PackagePath.Contains(TEXT("/Collections/")))
				{
					continue;
				}

				TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
				Entry->SetStringField(TEXT("name"), AssetData.AssetName.ToString());
				Entry->SetStringField(TEXT("path"), AssetData.GetObjectPathString());

				const FString AssetPath = AssetData.GetObjectPathString();
				const FString PkgName = FPackageName::ObjectPathToPackageName(AssetPath);
				if (!FindPackage(nullptr, *PkgName) && !FPackageName::DoesPackageExist(PkgName))
				{
					StringTableArray.Add(MakeShared<FJsonValueObject>(Entry));
					continue;
				}

				// entry_count requires a load and is opt-in via include_row_count (issue #224).
				if (bIncludeRowCount)
				{
					UStringTable* LoadedTable = LoadObject<UStringTable>(nullptr, *AssetPath);
					if (LoadedTable != nullptr)
					{
						FStringTableConstRef TableRef = LoadedTable->GetStringTable();
						int32 EntryCount = 0;
						TableRef->EnumerateSourceStrings([&EntryCount](const FString&, const FString&) -> bool
						{
							++EntryCount;
							return true;
						});
						Entry->SetNumberField(TEXT("entry_count"), EntryCount);
					}
				}

				StringTableArray.Add(MakeShared<FJsonValueObject>(Entry));
			}

			Data->SetArrayField(TEXT("string_tables"), StringTableArray);
		}
		else
		{
			Data->SetArrayField(TEXT("string_tables"), TArray<TSharedPtr<FJsonValue>>());
		}
	}

	// --- CurveTables section ---
	if (bBuildSection(SectionCurveTables))
	{
		IAssetRegistry* AssetRegistry = IAssetRegistry::Get();
		if (AssetRegistry != nullptr)
		{
			FARFilter Filter;
			Filter.ClassPaths.Add(UCurveTable::StaticClass()->GetClassPathName());
			Filter.bRecursiveClasses = true;
			Filter.PackagePaths.Add(FName(TEXT("/Game")));
			Filter.bRecursivePaths = true;

			TArray<FAssetData> AssetDataList;
			AssetRegistry->GetAssets(Filter, AssetDataList);

			TArray<TSharedPtr<FJsonValue>> CurveTableArray;
			for (const FAssetData& AssetData : AssetDataList)
			{
				const FString PackagePath = AssetData.PackagePath.ToString();
				if (PackagePath.Contains(TEXT("__ExternalActors__"))
					|| PackagePath.Contains(TEXT("__ExternalObjects__")))
				{
					continue;
				}

				TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
				Entry->SetStringField(TEXT("name"), AssetData.AssetName.ToString());
				Entry->SetStringField(TEXT("path"), AssetData.GetObjectPathString());
				CurveTableArray.Add(MakeShared<FJsonValueObject>(Entry));
			}

			Data->SetArrayField(TEXT("curve_tables"), CurveTableArray);
		}
		else
		{
			Data->SetArrayField(TEXT("curve_tables"), TArray<TSharedPtr<FJsonValue>>());
		}
	}

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataTableOps::ResolveTags(const TSharedPtr<FJsonObject>& Params)
{
	FString TablePath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("table_path"), TablePath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: table_path")
		);
	}

	FString TagFieldName;
	if (!Params->TryGetStringField(TEXT("tag_field"), TagFieldName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: tag_field")
		);
	}

	const TArray<TSharedPtr<FJsonValue>>* TagsArray = nullptr;
	if (!Params->TryGetArrayField(TEXT("tags"), TagsArray) || TagsArray == nullptr || TagsArray->Num() == 0)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing or empty required param: tags (array)")
		);
	}

	FCortexCommandResult LoadError;
	UDataTable* DataTable = LoadDataTable(TablePath, LoadError);
	if (DataTable == nullptr)
	{
		return LoadError;
	}

	const UScriptStruct* RowStruct = DataTable->GetRowStruct();
	if (RowStruct == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidStructType,
			FString::Printf(TEXT("DataTable has no row struct: %s"), *TablePath)
		);
	}

	// Find the tag field property
	const FProperty* TagProperty = RowStruct->FindPropertyByName(FName(*TagFieldName));
	if (TagProperty == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Field '%s' not found in row struct"), *TagFieldName)
		);
	}

	// Validate it's a GameplayTag or GameplayTagContainer
	const FStructProperty* StructProp = CastField<FStructProperty>(TagProperty);
	bool bIsGameplayTag = false;
	bool bIsGameplayTagContainer = false;
	if (StructProp != nullptr)
	{
		bIsGameplayTag = (StructProp->Struct == FGameplayTag::StaticStruct());
		bIsGameplayTagContainer = (StructProp->Struct == FGameplayTagContainer::StaticStruct());
	}

	if (!bIsGameplayTag && !bIsGameplayTagContainer)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Field '%s' is not FGameplayTag or FGameplayTagContainer"), *TagFieldName)
		);
	}

	// Parse requested tags into canonical resolved names (dictionary-aware, redirect-aware).
	UGameplayTagsManager& TagManager = UGameplayTagsManager::Get();
	auto ResolveCanonicalTag = [&TagManager](const FGameplayTag& InTag) -> FString
	{
		if (!InTag.IsValid() || InTag.GetTagName().IsNone())
		{
			return FString();
		}
		const FGameplayTag Resolved = TagManager.RequestGameplayTag(InTag.GetTagName(), false);
		return Resolved.IsValid() && !Resolved.GetTagName().IsNone() ? Resolved.ToString() : FString();
	};
	auto ResolveCanonicalString = [&TagManager](const FString& TagString) -> FString
	{
		if (TagString.IsEmpty() || TagString.Len() >= NAME_SIZE || TagString.Equals(TEXT("None"), ESearchCase::IgnoreCase))
		{
			return FString();
		}
		const FGameplayTag Resolved = TagManager.RequestGameplayTag(FName(*TagString), false);
		return Resolved.IsValid() && !Resolved.GetTagName().IsNone() ? Resolved.ToString() : FString();
	};

	TArray<FString> RequestedRaw;
	TSet<FString> RequestedCanonical;
	for (const TSharedPtr<FJsonValue>& TagValue : *TagsArray)
	{
		FString TagString;
		if (TagValue.IsValid() && TagValue->TryGetString(TagString))
		{
			RequestedRaw.AddUnique(TagString);
			const FString Canonical = ResolveCanonicalString(TagString);
			if (!Canonical.IsEmpty())
			{
				RequestedCanonical.Add(Canonical);
			}
		}
	}

	// Parse optional fields projection
	TSet<FString> FieldsProjection;
	const TArray<TSharedPtr<FJsonValue>>* FieldsArray = nullptr;
	if (Params->TryGetArrayField(TEXT("fields"), FieldsArray) && FieldsArray != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& FieldValue : *FieldsArray)
		{
			FString FieldName;
			if (FieldValue.IsValid() && FieldValue->TryGetString(FieldName))
			{
				FieldsProjection.Add(FieldName);
			}
		}
	}

	// Scan all rows
	TSet<FString> ResolvedTags;
	TArray<TSharedPtr<FJsonValue>> ResolvedArray;

	TArray<FName> RowNames = DataTable->GetRowNames();
	for (const FName& RowName : RowNames)
	{
		const uint8* RowData = DataTable->FindRowUnchecked(RowName);
		if (RowData == nullptr)
		{
			continue;
		}

		const void* FieldPtr = TagProperty->ContainerPtrToValuePtr<void>(RowData);
		TArray<FString> MatchedTags;

		if (bIsGameplayTag)
		{
			const FGameplayTag* Tag = static_cast<const FGameplayTag*>(FieldPtr);
			const FString Canonical = ResolveCanonicalTag(*Tag);
			if (!Canonical.IsEmpty() && RequestedCanonical.Contains(Canonical))
			{
				MatchedTags.AddUnique(Canonical);
			}
		}
		else if (bIsGameplayTagContainer)
		{
			const FGameplayTagContainer* Container = static_cast<const FGameplayTagContainer*>(FieldPtr);
			for (const FGameplayTag& Tag : *Container)
			{
				const FString Canonical = ResolveCanonicalTag(Tag);
				if (!Canonical.IsEmpty() && RequestedCanonical.Contains(Canonical))
				{
					MatchedTags.AddUnique(Canonical);
				}
			}
		}

		if (MatchedTags.Num() == 0)
		{
			continue;
		}

		for (const FString& Tag : MatchedTags)
		{
			ResolvedTags.Add(Tag);
		}

		TSharedRef<FJsonObject> EntryJson = MakeShared<FJsonObject>();
		EntryJson->SetStringField(TEXT("row_name"), RowName.ToString());
		EntryJson->SetObjectField(TEXT("row_data"), FCortexSerializer::StructToJson(RowStruct, RowData, FieldsProjection));

		TArray<TSharedPtr<FJsonValue>> MatchedTagsArray;
		for (const FString& Tag : MatchedTags)
		{
			MatchedTagsArray.Add(MakeShared<FJsonValueString>(Tag));
		}
		EntryJson->SetArrayField(TEXT("matched_tags"), MatchedTagsArray);

		ResolvedArray.Add(MakeShared<FJsonValueObject>(EntryJson));
	}

	// Compute unresolved tags against canonical resolutions; report the caller's original strings.
	TArray<TSharedPtr<FJsonValue>> UnresolvedArray;
	for (const FString& RawTag : RequestedRaw)
	{
		const FString Canonical = ResolveCanonicalString(RawTag);
		if (Canonical.IsEmpty() || !ResolvedTags.Contains(Canonical))
		{
			UnresolvedArray.Add(MakeShared<FJsonValueString>(RawTag));
		}
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("table_path"), TablePath);
	Data->SetStringField(TEXT("tag_field"), TagFieldName);
	Data->SetArrayField(TEXT("resolved"), ResolvedArray);
	Data->SetNumberField(TEXT("resolved_count"), ResolvedArray.Num());
	Data->SetArrayField(TEXT("unresolved_tags"), UnresolvedArray);

	return FCortexCommandRouter::Success(Data);
}

UScriptStruct* FCortexDataTableOps::ResolveRowStruct(const FString& StructName, FCortexCommandResult& OutError)
{
	// Try full path first (e.g. "/Script/CortexSandbox.SimManufacturerDefinition")
	UScriptStruct* Resolved = FindObject<UScriptStruct>(nullptr, *StructName);
	if (Resolved != nullptr)
	{
		return Resolved;
	}

	// Search all UScriptStructs by short name
	for (TObjectIterator<UScriptStruct> It; It; ++It)
	{
		UScriptStruct* Candidate = *It;
		if (IsValid(Candidate) && Candidate->GetName() == StructName)
		{
			Resolved = Candidate;
			break;
		}
	}

	// Saved user-defined structs may not be loaded yet; resolve mounted object/package paths.
	if (Resolved == nullptr)
	{
		UScriptStruct* MountedStruct = nullptr;
		FString ResolveError;
		if (CortexDataStructResolver::ResolveStructByName(StructName, MountedStruct, ResolveError))
		{
			Resolved = MountedStruct;
		}
	}

	if (Resolved == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidStructType,
			FString::Printf(TEXT("Row struct not found: %s"), *StructName)
		);
		return nullptr;
	}

	// The engine's DataTable editor accepts FTableRowBase children and user-defined structs.
	const bool bTableRowBase = Resolved->IsChildOf(FTableRowBase::StaticStruct());
	const bool bUserDefined = Resolved->IsA<UUserDefinedStruct>();
	if (!bTableRowBase && !bUserDefined)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidStructType,
			FString::Printf(TEXT("Struct '%s' is not a valid DataTable row struct (must inherit from FTableRowBase or be a user-defined struct)"), *StructName)
		);
		return nullptr;
	}
	if (Resolved->GetOutermost() == GetTransientPackage())
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidStructType,
			FString::Printf(TEXT("Struct '%s' is transient and cannot be used as a DataTable row struct"), *StructName)
		);
		return nullptr;
	}

	return Resolved;
}

FCortexCommandResult FCortexDataTableOps::CreateDataTable(const TSharedPtr<FJsonObject>& Params)
{
	FString TablePath;
	FString RowStructName;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("table_path"), TablePath)
		|| !Params->TryGetStringField(TEXT("row_struct"), RowStructName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: table_path, row_struct")
		);
	}

	if (TablePath.IsEmpty() || RowStructName.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Parameters 'table_path' and 'row_struct' cannot be empty")
		);
	}

	FCortexCommandResult StructError;
	UScriptStruct* RowStruct = ResolveRowStruct(RowStructName, StructError);
	if (RowStruct == nullptr)
	{
		return StructError;
	}

	const FString PackagePath = FPackageName::ObjectPathToPackageName(TablePath);
	const FString AssetName = FPackageName::GetShortName(PackagePath);

	FString PackageFilename;
	FString PathError;
	if (!FCortexEditorUtils::ValidateNewAssetPackageName(PackagePath, PackageFilename, PathError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, PathError);
	}

	if (FindPackage(nullptr, *PackagePath) != nullptr || FPackageName::DoesPackageExist(PackagePath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::AssetAlreadyExists,
			FString::Printf(TEXT("Asset already exists: %s"), *PackagePath)
		);
	}

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Create DataTable %s"), *AssetName)
	));

	UPackage* Package = CreatePackage(*PackagePath);
	UDataTable* NewTable = NewObject<UDataTable>(
		Package,
		UDataTable::StaticClass(),
		FName(*AssetName),
		RF_Public | RF_Standalone
	);
	if (NewTable == nullptr)
	{
		Package->MarkAsGarbage();
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Failed to create DataTable: %s"), *TablePath)
		);
	}

	NewTable->RowStruct = RowStruct;

	Package->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(NewTable);

	const FString Directory = FPaths::GetPath(PackageFilename);
	if (!FPaths::DirectoryExists(Directory))
	{
		IFileManager::Get().MakeDirectory(*Directory, true);
	}

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	// A refused save is the caller's error to report; without SAVE_NoError the engine logs the refusal
	// through the save context, which asserts in a headless automation run.
	SaveArgs.SaveFlags = SAVE_NoError;
	const bool bSaved = UPackage::SavePackage(Package, NewTable, *PackageFilename, SaveArgs);
	if (!bSaved)
	{
		NewTable->MarkAsGarbage();
		Package->MarkAsGarbage();
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SaveFailed,
			FString::Printf(TEXT("Failed to save DataTable to disk: %s"), *TablePath)
		);
	}
	if (IAssetRegistry* Registry = IAssetRegistry::Get())
	{
		Registry->ScanFilesSynchronous({ PackageFilename }, true);
	}

	FCortexEditorUtils::NotifyAssetModified(NewTable);

	const FString FullObjectPath = FString::Printf(TEXT("%s.%s"), *PackagePath, *AssetName);

	UE_LOG(LogCortexData, Log, TEXT("Created DataTable: %s (struct: %s)"), *FullObjectPath, *RowStructName);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("table_path"), FullObjectPath);
	Data->SetStringField(TEXT("row_struct"), RowStruct->GetName());
	Data->SetBoolField(TEXT("created"), true);

	return FCortexCommandRouter::Success(Data);
}
