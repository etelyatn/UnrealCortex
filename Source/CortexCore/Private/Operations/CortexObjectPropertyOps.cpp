#include "Operations/CortexObjectPropertyOps.h"

#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "CortexPropertyUtils.h"
#include "CortexSerializer.h"
#include "Dom/JsonValue.h"
#include "Misc/PackageName.h"
#include "Misc/StringOutputDevice.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr int32 DefaultDescribeDepth = 1;
	constexpr int32 MinDescribeDepth = 1;
	constexpr int32 MaxDescribeDepth = 4;
	constexpr int32 DefaultMaxProperties = 200;
	constexpr int32 MinMaxProperties = 1;
	constexpr int32 MaxMaxProperties = 2000;

	/** Bounds the property walk even when a filter excludes most rows. */
	constexpr int32 VisitedBudgetMultiplier = 20;
	constexpr int32 MinVisitedBudget = 2000;

	FString NormalizeObjectPath(const FString& InPath)
	{
		const FString Path = InPath.TrimStartAndEnd();
		if (Path.IsEmpty())
		{
			return FString();
		}

		int32 ColonIndex = INDEX_NONE;
		FString Base = Path;
		FString Suffix;
		if (Path.FindChar(TEXT(':'), ColonIndex))
		{
			Base = Path.Left(ColonIndex);
			Suffix = Path.Mid(ColonIndex);
		}

		const int32 LastSlash = Base.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		const int32 LastDot = Base.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (LastDot == INDEX_NONE || LastDot < LastSlash)
		{
			const FString AssetName = Base.Mid(LastSlash + 1);
			if (AssetName.IsEmpty())
			{
				return FString();
			}
			Base = Base + TEXT(".") + AssetName;
		}

		return Base + Suffix;
	}

	UObject* ResolveObjectPath(const FString& RawPath, FString& OutError)
	{
		const FString ObjectPath = NormalizeObjectPath(RawPath);
		if (ObjectPath.IsEmpty())
		{
			OutError = FString::Printf(TEXT("Invalid object path: %s"), *RawPath);
			return nullptr;
		}

		if (UObject* Found = FindObject<UObject>(nullptr, *ObjectPath))
		{
			return Found;
		}

		if (ObjectPath.Contains(TEXT(":")))
		{
			// Sub-objects (map actors, components, asset sub-objects) are addressable only while
			// their owner is loaded. Loading a world package to reach an actor would be a second
			// editor world, so no load is attempted here.
			OutError = FString::Printf(
				TEXT("Object is not loaded: %s (open the owning asset or world first)"), *ObjectPath);
			return nullptr;
		}

		const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
		if (PackageName.IsEmpty()
			|| (FindPackage(nullptr, *PackageName) == nullptr
				&& !FPackageName::DoesPackageExist(PackageName)))
		{
			OutError = FString::Printf(TEXT("Object not found: %s"), *ObjectPath);
			return nullptr;
		}

		if (UObject* Loaded = LoadObject<UObject>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			return Loaded;
		}

		OutError = FString::Printf(TEXT("Object not found: %s"), *ObjectPath);
		return nullptr;
	}

	bool IsPropertyEditable(const FProperty* Property)
	{
		return Property != nullptr
			&& Property->HasAnyPropertyFlags(CPF_Edit)
			&& !Property->HasAnyPropertyFlags(CPF_EditConst | CPF_Transient | CPF_Deprecated);
	}

	FString BuildNotEditableReason(const FProperty* Property)
	{
		TArray<FString> Reasons;
		if (Property == nullptr)
		{
			Reasons.Add(TEXT("no property"));
		}
		else
		{
			if (!Property->HasAnyPropertyFlags(CPF_Edit))
			{
				Reasons.Add(TEXT("no CPF_Edit"));
			}
			if (Property->HasAnyPropertyFlags(CPF_EditConst))
			{
				Reasons.Add(TEXT("EditConst"));
			}
			if (Property->HasAnyPropertyFlags(CPF_Transient))
			{
				Reasons.Add(TEXT("Transient"));
			}
			if (Property->HasAnyPropertyFlags(CPF_Deprecated))
			{
				Reasons.Add(TEXT("Deprecated"));
			}
		}
		return FString::Join(Reasons, TEXT(", "));
	}


	FProperty* FindOwnerRootProperty(const FCortexResolvedPropertyPath& Resolved)
	{
		UClass* OwnerClass = Resolved.OwnerObject != nullptr ? Resolved.OwnerObject->GetClass() : nullptr;
		if (OwnerClass != nullptr)
		{
			for (FProperty* Candidate : Resolved.Chain)
			{
				UClass* CandidateOwnerClass = Cast<UClass>(Candidate->GetOwnerStruct());
				if (CandidateOwnerClass != nullptr && OwnerClass->IsChildOf(CandidateOwnerClass))
				{
					return Candidate;
				}
			}
		}
		return Resolved.Property;
	}

	FString BuildWriteBlockReason(const FProperty* Property)
	{
		TArray<FString> Reasons;
		if (Property != nullptr)
		{
			if (Property->HasAnyPropertyFlags(CPF_EditConst))
			{
				Reasons.Add(TEXT("EditConst"));
			}
			if (Property->HasAnyPropertyFlags(CPF_Transient))
			{
				Reasons.Add(TEXT("Transient"));
			}
			if (Property->HasAnyPropertyFlags(CPF_Deprecated))
			{
				Reasons.Add(TEXT("Deprecated"));
			}
		}
		return FString::Join(Reasons, TEXT(", "));
	}

	FString ExportPropertyText(const FProperty* Property, const void* ValuePtr, UObject* Parent)
	{
		FString Text;
		if (Property != nullptr && ValuePtr != nullptr)
		{
			Property->ExportTextItem_Direct(Text, ValuePtr, nullptr, Parent, PPF_None);
		}
		return Text;
	}

	bool TryReadBoundedInt(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		int32 DefaultValue,
		int32 MinValue,
		int32 MaxValue,
		int32& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue = DefaultValue;
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}

		double Number = 0.0;
		const TSharedPtr<FJsonValue> Value = Params->TryGetField(Field);
		if (!Value.IsValid() || Value->Type != EJson::Number || !Value->TryGetNumber(Number)
			|| Number != FMath::FloorToDouble(Number)
			|| Number < static_cast<double>(MinValue) || Number > static_cast<double>(MaxValue))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("'%s' must be an integer between %d and %d"), Field, MinValue, MaxValue));
			return false;
		}

		OutValue = static_cast<int32>(Number);
		return true;
	}

	TSharedPtr<FJsonObject> MakePropertyErrorDetails(
		const UObject* Object,
		const FString& PropertyPath,
		const FString& ExtraKey = FString(),
		const FString& ExtraValue = FString())
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		if (Object != nullptr)
		{
			Details->SetStringField(TEXT("object_path"), Object->GetPathName());
			Details->SetStringField(TEXT("class"), Object->GetClass()->GetName());
		}
		Details->SetStringField(TEXT("property_path"), PropertyPath);
		if (!ExtraKey.IsEmpty())
		{
			Details->SetStringField(ExtraKey, ExtraValue);
		}
		return Details;
	}

	struct FDescribeBudget
	{
		int32 MaxRows = DefaultMaxProperties;
		int32 Visited = 0;
		int32 VisitedLimit = MinVisitedBudget;
		bool bTruncated = false;
	};

	void AddDescribeRow(
		const FProperty* Property,
		void* ValuePtr,
		const FString& Path,
		const FString& Category,
		UObject* RootObject,
		FDescribeBudget& Budget,
		TArray<TSharedPtr<FJsonValue>>& Rows)
	{
		if (Rows.Num() >= Budget.MaxRows)
		{
			Budget.bTruncated = true;
			return;
		}

		TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
		Row->SetStringField(TEXT("path"), Path);
		Row->SetStringField(TEXT("type"), Property->GetCPPType());
		Row->SetStringField(TEXT("value"), ExportPropertyText(Property, ValuePtr, RootObject));

		const bool bEditable = IsPropertyEditable(Property);
		Row->SetBoolField(TEXT("editable"), bEditable);
		if (!bEditable)
		{
			Row->SetStringField(TEXT("reason"), BuildNotEditableReason(Property));
		}
		Row->SetStringField(TEXT("category"), Category);
		Rows.Add(MakeShared<FJsonValueObject>(Row));
	}

	void DescribeProperties(
		UStruct* Struct,
		void* Container,
		const FString& Prefix,
		int32 Level,
		int32 MaxDepth,
		const FString& Filter,
		UObject* RootObject,
		const FString& ParentCategory,
		FDescribeBudget& Budget,
		TArray<TSharedPtr<FJsonValue>>& Rows)
	{
		if (Struct == nullptr || Container == nullptr)
		{
			return;
		}

		for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			if (Budget.bTruncated)
			{
				return;
			}

			if (++Budget.Visited > Budget.VisitedLimit)
			{
				Budget.bTruncated = true;
				return;
			}

			FProperty* Property = *It;
			const FString Path = Prefix.IsEmpty()
				? Property->GetName()
				: Prefix + TEXT(".") + Property->GetName();
			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Container);

			FString Category = Property->GetMetaData(TEXT("Category"));
			if (Category.IsEmpty())
			{
				Category = ParentCategory;
			}

			if (Filter.IsEmpty() || Path.Contains(Filter, ESearchCase::IgnoreCase))
			{
				AddDescribeRow(Property, ValuePtr, Path, Category, RootObject, Budget, Rows);
				if (Budget.bTruncated)
				{
					return;
				}
			}

			if (Level >= MaxDepth)
			{
				continue;
			}

			if (FStructProperty* StructProperty = CastField<FStructProperty>(Property))
			{
				DescribeProperties(
					StructProperty->Struct,
					ValuePtr,
					Path,
					Level + 1,
					MaxDepth,
					Filter,
					RootObject,
					Category,
					Budget,
					Rows);
			}
			else if (FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
			{
				FScriptArrayHelper Helper(ArrayProperty, ValuePtr);
				FProperty* InnerProperty = ArrayProperty->Inner;
				const int32 ElementCount = Helper.Num();
				for (int32 Index = 0; Index < ElementCount; ++Index)
				{
					if (Budget.bTruncated)
					{
						return;
					}

					if (++Budget.Visited > Budget.VisitedLimit)
					{
						Budget.bTruncated = true;
						return;
					}

					const FString ElementPath = FString::Printf(TEXT("%s[%d]"), *Path, Index);
					void* ElementPtr = Helper.GetRawPtr(Index);
					FString ElementCategory = InnerProperty->GetMetaData(TEXT("Category"));
					if (ElementCategory.IsEmpty())
					{
						ElementCategory = Category;
					}

					if (Filter.IsEmpty() || ElementPath.Contains(Filter, ESearchCase::IgnoreCase))
					{
						AddDescribeRow(
							InnerProperty, ElementPtr, ElementPath, ElementCategory,
							RootObject, Budget, Rows);
						if (Budget.bTruncated)
						{
							return;
						}
					}

					if (Level < MaxDepth)
					{
						if (FStructProperty* ElementStruct = CastField<FStructProperty>(InnerProperty))
						{
							DescribeProperties(
								ElementStruct->Struct,
								ElementPtr,
								ElementPath,
								Level + 1,
								MaxDepth,
								Filter,
								RootObject,
								ElementCategory,
								Budget,
								Rows);
						}
					}
				}
			}
		}
	}

	class FScopedPropertyValue
	{
	public:
		FScopedPropertyValue(const FProperty* InProperty, void* InValue)
			: Property(InProperty)
			, Value(InValue)
		{
		}

		~FScopedPropertyValue()
		{
			if (Property != nullptr && Value != nullptr)
			{
				Property->DestroyValue(Value);
				FMemory::Free(Value);
			}
		}

		FScopedPropertyValue(const FScopedPropertyValue&) = delete;
		FScopedPropertyValue& operator=(const FScopedPropertyValue&) = delete;

	private:
		const FProperty* Property;
		void* Value;
	};

	bool ImportValue(
		const TSharedPtr<FJsonValue>& JsonValue,
		const FProperty* Property,
		void* ValuePtr,
		UObject* OwnerObject,
		FString& OutError,
		TArray<FString>& OutWarnings)
	{
		if (JsonValue->Type == EJson::String)
		{
			FStringOutputDevice ImportErrors;
			const TCHAR* End = Property->ImportText_Direct(
				*JsonValue->AsString(), ValuePtr, OwnerObject, PPF_None, &ImportErrors);
			if (End == nullptr)
			{
				OutError = ImportErrors.IsEmpty()
					? FString::Printf(TEXT("Could not import a %s value"), *Property->GetCPPType())
					: ImportErrors;
				return false;
			}

			const FString Remaining(End);
			if (!Remaining.TrimStartAndEnd().IsEmpty())
			{
				OutError = FString::Printf(TEXT("Unexpected trailing text after the value: %s"), *Remaining);
				return false;
			}
			return true;
		}

		if (!FCortexSerializer::JsonToProperty(JsonValue, Property, ValuePtr, OwnerObject, OutWarnings))
		{
			OutError = OutWarnings.Num() > 0
				? FString::Join(OutWarnings, TEXT("; "))
				: FString::Printf(TEXT("Could not import a %s value"), *Property->GetCPPType());
			return false;
		}

		if (OutWarnings.Num() > 0)
		{
			// A partially applied value must not be reported as applied: for a struct whose fields
			// are not reflected (FVector is the common case) the serializer only warns.
			OutError = FString::Join(OutWarnings, TEXT("; "));
			return false;
		}

		return true;
	}
}

FCortexCommandResult FCortexObjectPropertyOps::Describe(const TSharedPtr<FJsonObject>& Params)
{
	FString RawObjectPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("object_path"), RawObjectPath)
		|| RawObjectPath.TrimStartAndEnd().IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: object_path"));
	}

	FString ResolveError;
	UObject* Object = ResolveObjectPath(RawObjectPath, ResolveError);
	if (Object == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::ObjectNotFound, ResolveError);
	}

	int32 Depth = DefaultDescribeDepth;
	int32 MaxProperties = DefaultMaxProperties;
	FCortexCommandResult ParamError;
	if (!TryReadBoundedInt(Params, TEXT("depth"), DefaultDescribeDepth, MinDescribeDepth, MaxDescribeDepth, Depth, ParamError))
	{
		return ParamError;
	}
	if (!TryReadBoundedInt(Params, TEXT("max_properties"), DefaultMaxProperties, MinMaxProperties, MaxMaxProperties, MaxProperties, ParamError))
	{
		return ParamError;
	}

	FString Filter;
	Params->TryGetStringField(TEXT("filter"), Filter);

	const int32 VisitedLimit = FMath::Max(MinVisitedBudget, MaxProperties * VisitedBudgetMultiplier);
	FDescribeBudget Budget;
	Budget.MaxRows = MaxProperties;
	Budget.VisitedLimit = VisitedLimit;

	TArray<TSharedPtr<FJsonValue>> Rows;
	DescribeProperties(
		Object->GetClass(),
		Object,
		FString(),
		/*Level=*/1,
		Depth,
		Filter,
		Object,
		FString(),
		Budget,
		Rows);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("object_path"), Object->GetPathName());
	Data->SetStringField(TEXT("object_name"), Object->GetName());
	Data->SetStringField(TEXT("class"), Object->GetClass()->GetName());
	Data->SetStringField(TEXT("class_path"), Object->GetClass()->GetPathName());
	Data->SetNumberField(TEXT("depth"), Depth);
	Data->SetNumberField(TEXT("max_properties"), MaxProperties);
	Data->SetStringField(TEXT("filter"), Filter);
	Data->SetNumberField(TEXT("count"), Rows.Num());
	Data->SetBoolField(TEXT("truncated"), Budget.bTruncated);
	Data->SetArrayField(TEXT("properties"), Rows);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexObjectPropertyOps::Get(const TSharedPtr<FJsonObject>& Params)
{
	FString RawObjectPath;
	FString PropertyPath;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("object_path"), RawObjectPath)
		|| RawObjectPath.TrimStartAndEnd().IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: object_path"));
	}
	if (!Params->TryGetStringField(TEXT("property_path"), PropertyPath) || PropertyPath.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: property_path"));
	}

	FString ResolveError;
	UObject* Object = ResolveObjectPath(RawObjectPath, ResolveError);
	if (Object == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::ObjectNotFound, ResolveError);
	}

	FCortexResolvedPropertyPath Resolved;
	const ECortexPropertyPathStatus Status =
		FCortexPropertyUtils::ResolvePropertyPathExtended(Object, PropertyPath, Resolved);
	if (Status == ECortexPropertyPathStatus::Malformed)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidPropertyPath,
			FString::Printf(TEXT("Invalid property path: %s"), *PropertyPath),
			MakePropertyErrorDetails(Object, PropertyPath));
	}
	if (Status != ECortexPropertyPathStatus::Ok)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PropertyNotFound,
			FString::Printf(TEXT("Property path not found: %s on %s"),
				*PropertyPath, *Object->GetClass()->GetName()),
			MakePropertyErrorDetails(Object, PropertyPath));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("object_path"), Object->GetPathName());
	Data->SetStringField(TEXT("class"), Object->GetClass()->GetName());
	Data->SetStringField(TEXT("property_path"), PropertyPath);
	Data->SetStringField(TEXT("type"), Resolved.Property->GetCPPType());
	Data->SetStringField(TEXT("value"),
		ExportPropertyText(Resolved.Property, Resolved.ValuePtr, Resolved.OwnerObject));
	Data->SetBoolField(TEXT("editable"), IsPropertyEditable(Resolved.Property));
	if (!IsPropertyEditable(Resolved.Property))
	{
		Data->SetStringField(TEXT("reason"), BuildNotEditableReason(Resolved.Property));
	}
	Data->SetStringField(TEXT("category"), Resolved.Property->GetMetaData(TEXT("Category")));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexObjectPropertyOps::Set(const TSharedPtr<FJsonObject>& Params)
{
	FString RawObjectPath;
	FString PropertyPath;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("object_path"), RawObjectPath)
		|| RawObjectPath.TrimStartAndEnd().IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: object_path"));
	}
	if (!Params->TryGetStringField(TEXT("property_path"), PropertyPath) || PropertyPath.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: property_path"));
	}

	const TSharedPtr<FJsonValue> Value = Params->TryGetField(TEXT("value"));
	if (!Value.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: value"));
	}

	bool bDryRun = false;
	if (Params->HasField(TEXT("dry_run")) && !Params->TryGetBoolField(TEXT("dry_run"), bDryRun))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("'dry_run' must be a boolean"));
	}

	bool bForce = false;
	if (Params->HasField(TEXT("force")) && !Params->TryGetBoolField(TEXT("force"), bForce))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("'force' must be a boolean"));
	}

	FString ResolveError;
	UObject* Object = ResolveObjectPath(RawObjectPath, ResolveError);
	if (Object == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::ObjectNotFound, ResolveError);
	}

	FCortexResolvedPropertyPath Resolved;
	const ECortexPropertyPathStatus Status =
		FCortexPropertyUtils::ResolvePropertyPathExtended(Object, PropertyPath, Resolved);
	if (Status == ECortexPropertyPathStatus::Malformed)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidPropertyPath,
			FString::Printf(TEXT("Invalid property path: %s"), *PropertyPath),
			MakePropertyErrorDetails(Object, PropertyPath));
	}
	if (Status != ECortexPropertyPathStatus::Ok)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PropertyNotFound,
			FString::Printf(TEXT("Property path not found: %s on %s"),
				*PropertyPath, *Object->GetClass()->GetName()),
			MakePropertyErrorDetails(Object, PropertyPath));
	}

	const FString BlockReason = BuildWriteBlockReason(Resolved.Property);
	const bool bForced = !BlockReason.IsEmpty() && bForce;
	if (!BlockReason.IsEmpty() && !bForce)
	{
		TSharedPtr<FJsonObject> Details = MakePropertyErrorDetails(Object, PropertyPath, TEXT("reason"), BlockReason);
		Details->SetBoolField(TEXT("force_required"), true);
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PropertyNotEditable,
			FString::Printf(TEXT("Property '%s' is not editable: %s"), *PropertyPath, *BlockReason),
			Details);
	}

	void* TemporaryValue = FMemory::Malloc(Resolved.Property->GetSize(), Resolved.Property->GetMinAlignment());
	Resolved.Property->InitializeValue(TemporaryValue);
	FScopedPropertyValue TemporaryGuard(Resolved.Property, TemporaryValue);

	FString ImportError;
	TArray<FString> ImportWarnings;
	if (!ImportValue(Value, Resolved.Property, TemporaryValue, Resolved.OwnerObject, ImportError, ImportWarnings))
	{
		TSharedPtr<FJsonObject> Details = MakePropertyErrorDetails(Object, PropertyPath, TEXT("expected_type"),
			Resolved.Property->GetCPPType());
		Details->SetStringField(TEXT("value_error"), ImportError);
		if (ImportWarnings.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> WarningValues;
			WarningValues.Reserve(ImportWarnings.Num());
			for (const FString& Warning : ImportWarnings)
			{
				WarningValues.Add(MakeShared<FJsonValueString>(Warning));
			}
			Details->SetArrayField(TEXT("warnings"), WarningValues);
		}
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidPropertyValue,
			FString::Printf(TEXT("Failed to set property '%s': %s"), *PropertyPath, *ImportError),
			Details);
	}

	const FString OldValue = ExportPropertyText(Resolved.Property, Resolved.ValuePtr, Resolved.OwnerObject);
	const FString NewValue = ExportPropertyText(Resolved.Property, TemporaryValue, Resolved.OwnerObject);

	if (!bDryRun)
	{
		const bool bTransactional = !Resolved.OwnerObject->HasAnyFlags(RF_ClassDefaultObject);
		TUniquePtr<FScopedTransaction> Transaction;
		if (bTransactional)
		{
			Transaction = MakeUnique<FScopedTransaction>(FText::FromString(
				FString::Printf(TEXT("Cortex: Set %s on %s"), *PropertyPath, *Object->GetName())));
			Resolved.OwnerObject->Modify();
		}

		Resolved.Property->CopyCompleteValue(Resolved.ValuePtr, TemporaryValue);

		FPropertyChangedEvent ChangedEvent(FindOwnerRootProperty(Resolved), EPropertyChangeType::ValueSet);
		ChangedEvent.SetActiveMemberProperty(Resolved.Property);
		Resolved.OwnerObject->PostEditChangeProperty(ChangedEvent);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("object_path"), Object->GetPathName());
	Data->SetStringField(TEXT("class"), Object->GetClass()->GetName());
	Data->SetStringField(TEXT("property_path"), PropertyPath);
	Data->SetStringField(TEXT("type"), Resolved.Property->GetCPPType());
	Data->SetStringField(TEXT("old"), OldValue);
	Data->SetStringField(TEXT("new"), NewValue);
	Data->SetBoolField(TEXT("applied"), !bDryRun);
	Data->SetBoolField(TEXT("dry_run"), bDryRun);
	Data->SetBoolField(TEXT("forced"), bForced);
	Data->SetStringField(TEXT("category"), Resolved.Property->GetMetaData(TEXT("Category")));

	FCortexCommandResult Result = FCortexCommandRouter::Success(Data);
	if (bForced)
	{
		Result.Warnings.Add(FString::Printf(
			TEXT("Forced write to property '%s' despite: %s"), *PropertyPath, *BlockReason));
	}
	return Result;
}
