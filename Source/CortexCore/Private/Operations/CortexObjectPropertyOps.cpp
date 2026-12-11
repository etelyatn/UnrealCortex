#include "Operations/CortexObjectPropertyOps.h"

#include "CortexCommandRouter.h"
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
		// "Editable" is the setter's writability oracle: CPF_Edit describes the Details panel,
		// while this accessor also writes programmatic properties that have no CPF_Edit.
		return Property != nullptr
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


	FString BuildWriteBlockReason(const FCortexResolvedPropertyPath& Resolved)
	{
		auto BlockReasonFor = [](const FProperty* Property) -> const TCHAR*
		{
			if (Property->HasAnyPropertyFlags(CPF_EditConst))
			{
				return TEXT("EditConst");
			}
			if (Property->HasAnyPropertyFlags(CPF_Transient))
			{
				return TEXT("Transient");
			}
			if (Property->HasAnyPropertyFlags(CPF_Deprecated))
			{
				return TEXT("Deprecated");
			}
			return nullptr;
		};

		for (const FProperty* Candidate : Resolved.Chain)
		{
			if (const TCHAR* FlagReason = BlockReasonFor(Candidate))
			{
				return FString::Printf(TEXT("%s on '%s'"), FlagReason, *Candidate->GetName());
			}
		}
		return FString();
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

	struct FIntParamBounds
	{
		int32 DefaultValue = 0;
		int32 MinValue = 0;
		int32 MaxValue = 0;
	};

	struct FIntParamResult
	{
		bool bOk = false;
		int32 Value = 0;
		FCortexCommandResult Error;
	};

	bool TryReadBoundedInt(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		const FIntParamBounds& Bounds,
		FIntParamResult& OutResult)
	{
		OutResult = FIntParamResult();
		OutResult.Value = Bounds.DefaultValue;
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			OutResult.bOk = true;
			return true;
		}

		double Number = 0.0;
		const TSharedPtr<FJsonValue> Value = Params->TryGetField(Field);
		if (!Value.IsValid() || Value->Type != EJson::Number || !Value->TryGetNumber(Number)
			|| Number != FMath::FloorToDouble(Number)
			|| Number < static_cast<double>(Bounds.MinValue)
			|| Number > static_cast<double>(Bounds.MaxValue))
		{
			OutResult.Error = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("'%s' must be an integer between %d and %d"),
					Field, Bounds.MinValue, Bounds.MaxValue));
			return false;
		}

		OutResult.Value = static_cast<int32>(Number);
		OutResult.bOk = true;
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


	bool ResolveTarget(
		const TSharedPtr<FJsonObject>& Params,
		UObject*& OutObject,
		FCortexResolvedPropertyPath& OutPath,
		FCortexCommandResult& OutError)
	{
		FString RawObjectPath;
		FString PropertyPath;
		if (!Params.IsValid()
			|| !Params->TryGetStringField(TEXT("object_path"), RawObjectPath)
			|| RawObjectPath.TrimStartAndEnd().IsEmpty())
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("Missing required param: object_path"));
			return false;
		}
		if (!Params->TryGetStringField(TEXT("property_path"), PropertyPath) || PropertyPath.IsEmpty())
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("Missing required param: property_path"));
			return false;
		}

		FString ResolveError;
		OutObject = ResolveObjectPath(RawObjectPath, ResolveError);
		if (OutObject == nullptr)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::ObjectNotFound, ResolveError);
			return false;
		}

		const ECortexPropertyPathStatus Status =
			FCortexPropertyUtils::ResolvePropertyPathExtended(OutObject, PropertyPath, OutPath);
		if (Status == ECortexPropertyPathStatus::Malformed)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidPropertyPath,
				FString::Printf(TEXT("Invalid property path: %s"), *PropertyPath),
				MakePropertyErrorDetails(OutObject, PropertyPath));
			return false;
		}
		if (Status != ECortexPropertyPathStatus::Ok)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::PropertyNotFound,
				FString::Printf(TEXT("Property path not found: %s on %s"),
					*PropertyPath, *OutObject->GetClass()->GetName()),
				MakePropertyErrorDetails(OutObject, PropertyPath));
			return false;
		}
		return true;
	}

	struct FDescribeContext
	{
		int32 MaxDepth = DefaultDescribeDepth;
		FString Filter;
		UObject* RootObject = nullptr;
		int32 MaxRows = DefaultMaxProperties;
		int32 Visited = 0;
		int32 VisitedLimit = MinVisitedBudget;
		bool bTruncated = false;
		TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
	};

	struct FDescribeNode
	{
		UStruct* Struct = nullptr;
		void* Container = nullptr;
		FString Prefix;
		int32 Level = 1;
		FString ParentCategory;
	};

	struct FDescribeRow
	{
		const FProperty* Property = nullptr;
		void* ValuePtr = nullptr;
		FString Path;
		FString Category;
	};

	void AddDescribeRow(const FDescribeRow& DescribeRow, FDescribeContext& Context)
	{
		if (Context.Rows == nullptr)
		{
			return;
		}
		if (Context.Rows->Num() >= Context.MaxRows)
		{
			Context.bTruncated = true;
			return;
		}

		TSharedPtr<FJsonObject> JsonRow = MakeShared<FJsonObject>();
		JsonRow->SetStringField(TEXT("path"), DescribeRow.Path);
		JsonRow->SetStringField(TEXT("type"), DescribeRow.Property->GetCPPType());
		JsonRow->SetStringField(TEXT("value"),
			ExportPropertyText(DescribeRow.Property, DescribeRow.ValuePtr, Context.RootObject));

		const bool bEditable = IsPropertyEditable(DescribeRow.Property);
		JsonRow->SetBoolField(TEXT("editable"), bEditable);
		if (!bEditable)
		{
			JsonRow->SetStringField(TEXT("reason"), BuildNotEditableReason(DescribeRow.Property));
		}
		JsonRow->SetStringField(TEXT("category"), DescribeRow.Category);
		Context.Rows->Add(MakeShared<FJsonValueObject>(JsonRow));
	}

	void DescribeProperties(const FDescribeNode& Node, FDescribeContext& Context)
	{
		if (Node.Struct == nullptr || Node.Container == nullptr)
		{
			return;
		}

		for (TFieldIterator<FProperty> It(Node.Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			if (Context.bTruncated)
			{
				return;
			}

			if (++Context.Visited > Context.VisitedLimit)
			{
				Context.bTruncated = true;
				return;
			}

			FProperty* Property = *It;
			const FString Path = Node.Prefix.IsEmpty()
				? Property->GetName()
				: Node.Prefix + TEXT(".") + Property->GetName();
			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Node.Container);

			FString Category = Property->GetMetaData(TEXT("Category"));
			if (Category.IsEmpty())
			{
				Category = Node.ParentCategory;
			}

			if (Context.Filter.IsEmpty() || Path.Contains(Context.Filter, ESearchCase::IgnoreCase))
			{
				FDescribeRow Row;
				Row.Property = Property;
				Row.ValuePtr = ValuePtr;
				Row.Path = Path;
				Row.Category = Category;
				AddDescribeRow(Row, Context);
				if (Context.bTruncated)
				{
					return;
				}
			}

			if (Node.Level >= Context.MaxDepth)
			{
				continue;
			}

			if (FStructProperty* StructProperty = CastField<FStructProperty>(Property))
			{
				FDescribeNode Child;
				Child.Struct = StructProperty->Struct;
				Child.Container = ValuePtr;
				Child.Prefix = Path;
				Child.Level = Node.Level + 1;
				Child.ParentCategory = Category;
				DescribeProperties(Child, Context);
			}
			else if (FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
			{
				FScriptArrayHelper Helper(ArrayProperty, ValuePtr);
				FProperty* InnerProperty = ArrayProperty->Inner;
				const int32 ElementCount = Helper.Num();
				for (int32 Index = 0; Index < ElementCount; ++Index)
				{
					if (Context.bTruncated)
					{
						return;
					}

					if (++Context.Visited > Context.VisitedLimit)
					{
						Context.bTruncated = true;
						return;
					}

					const FString ElementPath = FString::Printf(TEXT("%s[%d]"), *Path, Index);
					void* ElementPtr = Helper.GetRawPtr(Index);
					FString ElementCategory = InnerProperty->GetMetaData(TEXT("Category"));
					if (ElementCategory.IsEmpty())
					{
						ElementCategory = Category;
					}

					if (Context.Filter.IsEmpty() || ElementPath.Contains(Context.Filter, ESearchCase::IgnoreCase))
					{
						FDescribeRow Row;
						Row.Property = InnerProperty;
						Row.ValuePtr = ElementPtr;
						Row.Path = ElementPath;
						Row.Category = ElementCategory;
						AddDescribeRow(Row, Context);
						if (Context.bTruncated)
						{
							return;
						}
					}

					if (Node.Level < Context.MaxDepth)
					{
						if (FStructProperty* ElementStruct = CastField<FStructProperty>(InnerProperty))
						{
							FDescribeNode Child;
							Child.Struct = ElementStruct->Struct;
							Child.Container = ElementPtr;
							Child.Prefix = ElementPath;
							Child.Level = Node.Level + 1;
							Child.ParentCategory = ElementCategory;
							DescribeProperties(Child, Context);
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

	struct FPropertyImportRequest
	{
		TSharedPtr<FJsonValue> JsonValue;
		const FProperty* Property = nullptr;
		void* ValuePtr = nullptr;
		UObject* OwnerObject = nullptr;
	};

	struct FPropertyImportResult
	{
		bool bOk = false;
		FString Error;
		TArray<FString> Warnings;
	};

	bool ImportValue(const FPropertyImportRequest& Request, FPropertyImportResult& OutResult)
	{
		const TSharedPtr<FJsonValue>& JsonValue = Request.JsonValue;
		const FProperty* Property = Request.Property;
		void* ValuePtr = Request.ValuePtr;
		UObject* OwnerObject = Request.OwnerObject;

		if (JsonValue->Type == EJson::String)
		{
			FStringOutputDevice ImportErrors;
			const TCHAR* End = Property->ImportText_Direct(
				*JsonValue->AsString(), ValuePtr, OwnerObject, PPF_None, &ImportErrors);
			if (End == nullptr)
			{
				OutResult.Error = ImportErrors.IsEmpty()
					? FString::Printf(TEXT("Could not import a %s value"), *Property->GetCPPType())
					: ImportErrors;
				return false;
			}

			const FString Remaining(End);
			if (!Remaining.TrimStartAndEnd().IsEmpty())
			{
				OutResult.Error = FString::Printf(TEXT("Unexpected trailing text after the value: %s"), *Remaining);
				return false;
			}
			OutResult.bOk = true;
			return true;
		}

		if (!FCortexSerializer::JsonToProperty(JsonValue, Property, ValuePtr, OwnerObject, OutResult.Warnings))
		{
			OutResult.Error = OutResult.Warnings.Num() > 0
				? FString::Join(OutResult.Warnings, TEXT("; "))
				: FString::Printf(TEXT("Could not import a %s value"), *Property->GetCPPType());
			return false;
		}

		if (OutResult.Warnings.Num() > 0)
		{
			// A partially applied value must not be reported as applied: for a struct whose fields
			// are not reflected (FVector is the common case) the serializer only warns.
			OutResult.Error = FString::Join(OutResult.Warnings, TEXT("; "));
			return false;
		}

		OutResult.bOk = true;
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

	FIntParamResult DepthResult;
	if (!TryReadBoundedInt(
		Params, TEXT("depth"),
		FIntParamBounds{DefaultDescribeDepth, MinDescribeDepth, MaxDescribeDepth},
		DepthResult))
	{
		return DepthResult.Error;
	}
	const int32 Depth = DepthResult.Value;

	FIntParamResult MaxPropertiesResult;
	if (!TryReadBoundedInt(
		Params, TEXT("max_properties"),
		FIntParamBounds{DefaultMaxProperties, MinMaxProperties, MaxMaxProperties},
		MaxPropertiesResult))
	{
		return MaxPropertiesResult.Error;
	}
	const int32 MaxProperties = MaxPropertiesResult.Value;

	FString Filter;
	Params->TryGetStringField(TEXT("filter"), Filter);

	TArray<TSharedPtr<FJsonValue>> Rows;
	FDescribeContext Context;
	Context.MaxDepth = Depth;
	Context.Filter = Filter;
	Context.RootObject = Object;
	Context.MaxRows = MaxProperties;
	Context.VisitedLimit = FMath::Max(MinVisitedBudget, MaxProperties * VisitedBudgetMultiplier);
	Context.Rows = &Rows;

	FDescribeNode Root;
	Root.Struct = Object->GetClass();
	Root.Container = Object;
	DescribeProperties(Root, Context);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("object_path"), Object->GetPathName());
	Data->SetStringField(TEXT("object_name"), Object->GetName());
	Data->SetStringField(TEXT("class"), Object->GetClass()->GetName());
	Data->SetStringField(TEXT("class_path"), Object->GetClass()->GetPathName());
	Data->SetNumberField(TEXT("depth"), Depth);
	Data->SetNumberField(TEXT("max_properties"), MaxProperties);
	Data->SetStringField(TEXT("filter"), Filter);
	Data->SetNumberField(TEXT("count"), Rows.Num());
	Data->SetBoolField(TEXT("truncated"), Context.bTruncated);
	Data->SetArrayField(TEXT("properties"), Rows);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexObjectPropertyOps::Get(const TSharedPtr<FJsonObject>& Params)
{
	UObject* Object = nullptr;
	FCortexResolvedPropertyPath Resolved;
	FCortexCommandResult ResolveFailure;
	if (!ResolveTarget(Params, Object, Resolved, ResolveFailure))
	{
		return ResolveFailure;
	}
	const FString PropertyPath = Params->GetStringField(TEXT("property_path"));

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("object_path"), Object->GetPathName());
	Data->SetStringField(TEXT("class"), Object->GetClass()->GetName());
	Data->SetStringField(TEXT("property_path"), PropertyPath);
	Data->SetStringField(TEXT("type"), Resolved.Property->GetCPPType());
	Data->SetStringField(TEXT("value"),
		ExportPropertyText(Resolved.Property, Resolved.ValuePtr, Resolved.OwnerObject));
	const FString PathBlockReason = BuildWriteBlockReason(Resolved);
	Data->SetBoolField(TEXT("editable"), PathBlockReason.IsEmpty());
	if (!PathBlockReason.IsEmpty())
	{
		Data->SetStringField(TEXT("reason"), PathBlockReason);
	}
	Data->SetStringField(TEXT("category"), Resolved.Property->GetMetaData(TEXT("Category")));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexObjectPropertyOps::Set(const TSharedPtr<FJsonObject>& Params)
{
	UObject* Object = nullptr;
	FCortexResolvedPropertyPath Resolved;
	FCortexCommandResult ResolveFailure;
	if (!ResolveTarget(Params, Object, Resolved, ResolveFailure))
	{
		return ResolveFailure;
	}
	const FString PropertyPath = Params->GetStringField(TEXT("property_path"));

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

	const FString BlockReason = BuildWriteBlockReason(Resolved);
	const bool bForced = !BlockReason.IsEmpty() && bForce && !bDryRun;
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

	FPropertyImportRequest ImportRequest;
	ImportRequest.JsonValue = Value;
	ImportRequest.Property = Resolved.Property;
	ImportRequest.ValuePtr = TemporaryValue;
	ImportRequest.OwnerObject = Resolved.OwnerObject;

	FPropertyImportResult ImportResult;
	if (!ImportValue(ImportRequest, ImportResult))
	{
		TSharedPtr<FJsonObject> Details = MakePropertyErrorDetails(Object, PropertyPath, TEXT("expected_type"),
			Resolved.Property->GetCPPType());
		Details->SetStringField(TEXT("value_error"), ImportResult.Error);
		if (ImportResult.Warnings.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> WarningValues;
			WarningValues.Reserve(ImportResult.Warnings.Num());
			for (const FString& Warning : ImportResult.Warnings)
			{
				WarningValues.Add(MakeShared<FJsonValueString>(Warning));
			}
			Details->SetArrayField(TEXT("warnings"), WarningValues);
		}
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidPropertyValue,
			FString::Printf(TEXT("Failed to set property '%s': %s"), *PropertyPath, *ImportResult.Error),
			Details);
	}

	const FString OldValue = ExportPropertyText(Resolved.Property, Resolved.ValuePtr, Resolved.OwnerObject);
	const FString NewValue = ExportPropertyText(Resolved.Property, TemporaryValue, Resolved.OwnerObject);

	if (!bDryRun)
	{
		// Script-package CDOs (native settings) are not transactional and cannot be persisted by
		// saving a package; content-package CDOs (Blueprint class defaults) can be dirtied and saved.
		const bool bTransactional =
			!Resolved.OwnerObject->GetOutermost()->HasAnyPackageFlags(PKG_ContainsScript | PKG_CompiledIn);
		TUniquePtr<FScopedTransaction> Transaction;
		if (bTransactional)
		{
			Transaction = MakeUnique<FScopedTransaction>(FText::FromString(
				FString::Printf(TEXT("Cortex: Set %s on %s"), *PropertyPath, *Object->GetName())));
			Resolved.OwnerObject->Modify();
		}

		Resolved.Property->CopyCompleteValue(Resolved.ValuePtr, TemporaryValue);

		FPropertyChangedEvent ChangedEvent(Resolved.GetOwnerRootProperty(), EPropertyChangeType::ValueSet);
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
