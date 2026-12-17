#include "Operations/CortexAssetHygieneOps.h"

#include "Algo/Sort.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexEngineCompat.h"
#include "CortexSerializer.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "EditorValidatorSubsystem.h"
#include "Engine/Blueprint.h"
#include "Engine/DataTable.h"
#include "GameplayTagContainer.h"
#include "HAL/FileManager.h"
#include "Internationalization/Text.h"
#include "Logging/MessageLog.h"
#include "Logging/TokenizedMessage.h"
#include "Misc/DataValidation.h"
#include "Misc/DataValidation/Fixer.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "Operations/CortexAssetOps.h"
#include "Operations/CortexDirtyPackageOps.h"
#include "ScopedTransaction.h"
#include "UObject/AssetRegistryTagsContext.h"
#include "UObject/Object.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"
#if UE_VERSION_OLDER_THAN(5, 5, 0)
#include "InstancedStruct.h"
#else
#include "StructUtils/InstancedStruct.h"
#endif

namespace
{
	// ---------------------------------------------------------------------------------------------
	// JSON parameter helpers
	// ---------------------------------------------------------------------------------------------

	bool ReadStrictBool(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		const bool DefaultValue,
		bool& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue = DefaultValue;
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}
		const TSharedPtr<FJsonValue> Value = Params->TryGetField(Field);
		bool bParsed = false;
		if (!Value.IsValid() || Value->Type != EJson::Boolean || !Value->TryGetBool(bParsed))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("'%s' must be a boolean"), Field));
			return false;
		}
		OutValue = bParsed;
		return true;
	}

	bool ReadStrictInt(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		const int32 DefaultValue,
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
			|| !FMath::IsFinite(Number) || Number != FMath::FloorToDouble(Number)
			|| Number < static_cast<double>(MIN_int32) || Number > static_cast<double>(MAX_int32))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("'%s' must be an integer"), Field));
			return false;
		}
		OutValue = static_cast<int32>(Number);
		return true;
	}

	// ---------------------------------------------------------------------------------------------
	// Strict asset resolution (never falls back from an object-qualified typo to another asset)
	// ---------------------------------------------------------------------------------------------

	bool ResolveStrictAssetData(const FString& RawAssetPath, FAssetData& OutAssetData, FCortexCommandResult& OutError)
	{
		const FString AssetPath = RawAssetPath.TrimStartAndEnd();
		if (AssetPath.IsEmpty())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path cannot be empty"));
			return false;
		}

		IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		const int32 LastSlash = AssetPath.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		const FString Leaf = LastSlash != INDEX_NONE ? AssetPath.Mid(LastSlash + 1) : AssetPath;
		const bool bObjectQualified = Leaf.Contains(TEXT("."));

		if (bObjectQualified)
		{
			// GetAssetByObjectPath(..., false) can synthesize FAssetData for any loaded UObject;
			// accept only a real asset (or a registry record with no conflicting loaded non-asset).
			OutAssetData = Registry.GetAssetByObjectPath(FSoftObjectPath(AssetPath));
			if (OutAssetData.IsValid())
			{
				if (UObject* Loaded = FindObject<UObject>(nullptr, *AssetPath))
				{
					if (!Loaded->IsAsset())
					{
						OutAssetData = FAssetData();
					}
				}
			}
			if (!OutAssetData.IsValid())
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("asset_path"), RawAssetPath);
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::AssetNotFound,
					FString::Printf(TEXT("Asset not found: %s"), *RawAssetPath),
					Details);
				return false;
			}
			return true;
		}

		TArray<FAssetData> PackageAssets;
		Registry.GetAssetsByPackageName(FName(*AssetPath), PackageAssets);
		if (PackageAssets.Num() == 1)
		{
			OutAssetData = PackageAssets[0];
			return true;
		}
		if (PackageAssets.Num() > 1)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("asset_path"), RawAssetPath);
			Details->SetNumberField(TEXT("asset_count"), PackageAssets.Num());
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Package %s contains multiple assets; specify the full object path"), *RawAssetPath),
				Details);
			return false;
		}

		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("asset_path"), RawAssetPath);
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("Asset not found: %s"), *RawAssetPath),
			Details);
		return false;
	}

	// ---------------------------------------------------------------------------------------------
	// Exact reflected property comparison and JSON serialization (shared by metadata and diff)
	// ---------------------------------------------------------------------------------------------

	bool IsDiffProperty(const FProperty* Property)
	{
		return Property != nullptr
			&& !Property->HasAnyPropertyFlags(
				CPF_Transient | CPF_DuplicateTransient | CPF_TextExportTransient | CPF_Deprecated);
	}

	bool IsAtomicStruct(const UScriptStruct* Struct)
	{
		return Struct == FInstancedStruct::StaticStruct()
			|| Struct == FGameplayTag::StaticStruct()
			|| Struct == FGameplayTagContainer::StaticStruct()
			|| Struct == TBaseStructure<FSoftObjectPath>::Get();
	}

	bool PropertyContainsInstancedData(const FProperty* Property)
	{
		if (Property == nullptr)
		{
			return false;
		}
		if (Property->HasAnyPropertyFlags(CPF_InstancedReference))
		{
			return true;
		}
		if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			if (StructProperty->Struct == FInstancedStruct::StaticStruct())
			{
				return true;
			}
			for (TFieldIterator<FProperty> It(StructProperty->Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
			{
				if (PropertyContainsInstancedData(*It))
				{
					return true;
				}
			}
			return false;
		}
		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			return PropertyContainsInstancedData(ArrayProperty->Inner);
		}
		if (const FSetProperty* SetProperty = CastField<FSetProperty>(Property))
		{
			return PropertyContainsInstancedData(SetProperty->ElementProp);
		}
		if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
		{
			return PropertyContainsInstancedData(MapProperty->KeyProp) || PropertyContainsInstancedData(MapProperty->ValueProp);
		}
		return false;
	}

	FString ExportPropertyTextForCompare(const FProperty* Property, const void* ValuePtr)
	{
		FString Out;
		if (Property != nullptr && ValuePtr != nullptr)
		{
			Property->ExportTextItem_Direct(Out, ValuePtr, nullptr, nullptr, PPF_None);
		}
		return Out;
	}

	int32 CompareNumbers(const double A, const double B)
	{
		const bool bANan = FMath::IsNaN(A);
		const bool bBNan = FMath::IsNaN(B);
		if (bANan || bBNan)
		{
			if (bANan && bBNan)
			{
				return 0;
			}
			return bANan ? -1 : 1;
		}
		if (A < B)
		{
			return -1;
		}
		if (A > B)
		{
			return 1;
		}
		return 0;
	}

	int32 ComparePropertyValues(const FProperty* Property, const void* PtrA, const void* PtrB);

	int32 CompareStructValues(const UScriptStruct* Struct, const void* PtrA, const void* PtrB)
	{
		if (Struct == nullptr)
		{
			return 0;
		}
		for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			const FProperty* Member = *It;
			if (!IsDiffProperty(Member))
			{
				continue;
			}
			const int32 Dim = FMath::Max(1, Member->ArrayDim);
			for (int32 Index = 0; Index < Dim; ++Index)
			{
				const int32 Result = ComparePropertyValues(
					Member,
					Member->ContainerPtrToValuePtr<void>(PtrA, Index),
					Member->ContainerPtrToValuePtr<void>(PtrB, Index));
				if (Result != 0)
				{
					return Result;
				}
			}
		}
		return 0;
	}

	struct FSetElementPtr
	{
		const uint8* Ptr = nullptr;
	};

	struct FMapEntryPtrs
	{
		const uint8* Key = nullptr;
		const uint8* Value = nullptr;
	};

	int32 ComparePropertyValues(const FProperty* Property, const void* PtrA, const void* PtrB)
	{
		if (Property == nullptr || PtrA == nullptr || PtrB == nullptr)
		{
			return PtrA == PtrB ? 0 : (PtrA == nullptr ? -1 : 1);
		}

		if (const FBoolProperty* BoolProp = CastField<FBoolProperty>(Property))
		{
			const bool A = BoolProp->GetPropertyValue(PtrA);
			const bool B = BoolProp->GetPropertyValue(PtrB);
			return A == B ? 0 : (A ? 1 : -1);
		}
		if (const FIntProperty* IntProp = CastField<FIntProperty>(Property))
		{
			const int32 A = IntProp->GetPropertyValue(PtrA);
			const int32 B = IntProp->GetPropertyValue(PtrB);
			return A == B ? 0 : (A < B ? -1 : 1);
		}
		if (const FInt8Property* Prop = CastField<FInt8Property>(Property))
		{
			const int8 A = Prop->GetPropertyValue(PtrA), B = Prop->GetPropertyValue(PtrB);
			return A == B ? 0 : (A < B ? -1 : 1);
		}
		if (const FInt16Property* Prop = CastField<FInt16Property>(Property))
		{
			const int16 A = Prop->GetPropertyValue(PtrA), B = Prop->GetPropertyValue(PtrB);
			return A == B ? 0 : (A < B ? -1 : 1);
		}
		if (const FInt64Property* Prop = CastField<FInt64Property>(Property))
		{
			const int64 A = Prop->GetPropertyValue(PtrA), B = Prop->GetPropertyValue(PtrB);
			return A == B ? 0 : (A < B ? -1 : 1);
		}
		if (const FUInt16Property* Prop = CastField<FUInt16Property>(Property))
		{
			const uint16 A = Prop->GetPropertyValue(PtrA), B = Prop->GetPropertyValue(PtrB);
			return A == B ? 0 : (A < B ? -1 : 1);
		}
		if (const FUInt32Property* Prop = CastField<FUInt32Property>(Property))
		{
			const uint32 A = Prop->GetPropertyValue(PtrA), B = Prop->GetPropertyValue(PtrB);
			return A == B ? 0 : (A < B ? -1 : 1);
		}
		if (const FUInt64Property* Prop = CastField<FUInt64Property>(Property))
		{
			const uint64 A = Prop->GetPropertyValue(PtrA), B = Prop->GetPropertyValue(PtrB);
			return A == B ? 0 : (A < B ? -1 : 1);
		}
		if (const FByteProperty* Prop = CastField<FByteProperty>(Property))
		{
			const uint8 A = Prop->GetPropertyValue(PtrA), B = Prop->GetPropertyValue(PtrB);
			return A == B ? 0 : (A < B ? -1 : 1);
		}
		if (const FFloatProperty* Prop = CastField<FFloatProperty>(Property))
		{
			return CompareNumbers(Prop->GetPropertyValue(PtrA), Prop->GetPropertyValue(PtrB));
		}
		if (const FDoubleProperty* Prop = CastField<FDoubleProperty>(Property))
		{
			return CompareNumbers(Prop->GetPropertyValue(PtrA), Prop->GetPropertyValue(PtrB));
		}
		if (const FEnumProperty* Prop = CastField<FEnumProperty>(Property))
		{
			const FNumericProperty* Underlying = Prop->GetUnderlyingProperty();
			const int64 A = Underlying->GetSignedIntPropertyValue(PtrA);
			const int64 B = Underlying->GetSignedIntPropertyValue(PtrB);
			return A == B ? 0 : (A < B ? -1 : 1);
		}
		if (const FStrProperty* Prop = CastField<FStrProperty>(Property))
		{
			return Prop->GetPropertyValue(PtrA).Compare(Prop->GetPropertyValue(PtrB), ESearchCase::CaseSensitive);
		}
		if (const FNameProperty* Prop = CastField<FNameProperty>(Property))
		{
			return Prop->GetPropertyValue(PtrA).ToString().Compare(
				Prop->GetPropertyValue(PtrB).ToString(), ESearchCase::CaseSensitive);
		}
		if (const FTextProperty* Prop = CastField<FTextProperty>(Property))
		{
			return ExportPropertyTextForCompare(Prop, PtrA).Compare(
				ExportPropertyTextForCompare(Prop, PtrB), ESearchCase::CaseSensitive);
		}
		if (const FSoftObjectProperty* Prop = CastField<FSoftObjectProperty>(Property))
		{
			return Prop->GetPropertyValue(PtrA).ToSoftObjectPath().ToString().Compare(
				Prop->GetPropertyValue(PtrB).ToSoftObjectPath().ToString(), ESearchCase::CaseSensitive);
		}
		if (const FWeakObjectProperty* Prop = CastField<FWeakObjectProperty>(Property))
		{
			const UObject* OA = Prop->GetPropertyValue(PtrA).Get();
			const UObject* OB = Prop->GetPropertyValue(PtrB).Get();
			if (OA == OB)
			{
				return 0;
			}
			const FString PathA = OA ? OA->GetPathName() : FString();
			const FString PathB = OB ? OB->GetPathName() : FString();
			return PathA.Compare(PathB, ESearchCase::CaseSensitive);
		}
		if (const FObjectProperty* Prop = CastField<FObjectProperty>(Property))
		{
			const UObject* OA = Prop->GetObjectPropertyValue(PtrA);
			const UObject* OB = Prop->GetObjectPropertyValue(PtrB);
			if (OA == OB)
			{
				return 0;
			}
			const FString PathA = OA ? OA->GetPathName() : FString();
			const FString PathB = OB ? OB->GetPathName() : FString();
			return PathA.Compare(PathB, ESearchCase::CaseSensitive);
		}
		if (const FStructProperty* Prop = CastField<FStructProperty>(Property))
		{
			if (IsAtomicStruct(Prop->Struct))
			{
				return ExportPropertyTextForCompare(Prop, PtrA).Compare(
					ExportPropertyTextForCompare(Prop, PtrB), ESearchCase::CaseSensitive);
			}
			return CompareStructValues(Prop->Struct, PtrA, PtrB);
		}
		if (const FArrayProperty* Prop = CastField<FArrayProperty>(Property))
		{
			FScriptArrayHelper HA(Prop, PtrA);
			FScriptArrayHelper HB(Prop, PtrB);
			if (HA.Num() != HB.Num())
			{
				return HA.Num() < HB.Num() ? -1 : 1;
			}
			for (int32 Index = 0; Index < HA.Num(); ++Index)
			{
				const int32 Result = ComparePropertyValues(Prop->Inner, HA.GetRawPtr(Index), HB.GetRawPtr(Index));
				if (Result != 0)
				{
					return Result;
				}
			}
			return 0;
		}
		if (const FSetProperty* Prop = CastField<FSetProperty>(Property))
		{
			FScriptSetHelper HA(Prop, PtrA);
			FScriptSetHelper HB(Prop, PtrB);
			if (HA.Num() != HB.Num())
			{
				return HA.Num() < HB.Num() ? -1 : 1;
			}
			TArray<FSetElementPtr> ElemsA;
			TArray<FSetElementPtr> ElemsB;
			for (int32 Sparse = 0; Sparse < HA.GetMaxIndex(); ++Sparse)
			{
				if (HA.IsValidIndex(Sparse))
				{
					ElemsA.Add({ HA.GetElementPtr(Sparse) });
				}
			}
			for (int32 Sparse = 0; Sparse < HB.GetMaxIndex(); ++Sparse)
			{
				if (HB.IsValidIndex(Sparse))
				{
					ElemsB.Add({ HB.GetElementPtr(Sparse) });
				}
			}
			auto SortByElement = [Prop](const FSetElementPtr& Lhs, const FSetElementPtr& Rhs)
			{
				return ComparePropertyValues(Prop->ElementProp, Lhs.Ptr, Rhs.Ptr) < 0;
			};
			ElemsA.Sort(SortByElement);
			ElemsB.Sort(SortByElement);
			for (int32 Index = 0; Index < ElemsA.Num(); ++Index)
			{
				const int32 Result = ComparePropertyValues(Prop->ElementProp, ElemsA[Index].Ptr, ElemsB[Index].Ptr);
				if (Result != 0)
				{
					return Result;
				}
			}
			return 0;
		}
		if (const FMapProperty* Prop = CastField<FMapProperty>(Property))
		{
			FScriptMapHelper HA(Prop, PtrA);
			FScriptMapHelper HB(Prop, PtrB);
			if (HA.Num() != HB.Num())
			{
				return HA.Num() < HB.Num() ? -1 : 1;
			}
			TArray<FMapEntryPtrs> EntriesA;
			TArray<FMapEntryPtrs> EntriesB;
			for (int32 Sparse = 0; Sparse < HA.GetMaxIndex(); ++Sparse)
			{
				if (HA.IsValidIndex(Sparse))
				{
					EntriesA.Add({ HA.GetKeyPtr(Sparse), HA.GetValuePtr(Sparse) });
				}
			}
			for (int32 Sparse = 0; Sparse < HB.GetMaxIndex(); ++Sparse)
			{
				if (HB.IsValidIndex(Sparse))
				{
					EntriesB.Add({ HB.GetKeyPtr(Sparse), HB.GetValuePtr(Sparse) });
				}
			}
			auto SortByKey = [Prop](const FMapEntryPtrs& Lhs, const FMapEntryPtrs& Rhs)
			{
				return ComparePropertyValues(Prop->KeyProp, Lhs.Key, Rhs.Key) < 0;
			};
			EntriesA.Sort(SortByKey);
			EntriesB.Sort(SortByKey);
			for (int32 Index = 0; Index < EntriesA.Num(); ++Index)
			{
				const int32 KeyResult = ComparePropertyValues(Prop->KeyProp, EntriesA[Index].Key, EntriesB[Index].Key);
				if (KeyResult != 0)
				{
					return KeyResult;
				}
				const int32 ValueResult = ComparePropertyValues(Prop->ValueProp, EntriesA[Index].Value, EntriesB[Index].Value);
				if (ValueResult != 0)
				{
					return ValueResult;
				}
			}
			return 0;
		}

		return ExportPropertyTextForCompare(Property, PtrA).Compare(
			ExportPropertyTextForCompare(Property, PtrB), ESearchCase::CaseSensitive);
	}

	bool ArePropertyValuesEqual(const FProperty* Property, const void* PtrA, const void* PtrB)
	{
		return ComparePropertyValues(Property, PtrA, PtrB) == 0;
	}

	TSharedPtr<FJsonValue> LeafToJson(const FProperty* Property, const void* ValuePtr);

	TSharedPtr<FJsonValue> ValueToJson(const FProperty* Property, const void* ValuePtr)
	{
		if (Property == nullptr || ValuePtr == nullptr)
		{
			return MakeShared<FJsonValueNull>();
		}
		if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			if (!IsAtomicStruct(StructProperty->Struct))
			{
				TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
				for (TFieldIterator<FProperty> It(StructProperty->Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
				{
					const FProperty* Member = *It;
					if (!IsDiffProperty(Member))
					{
						continue;
					}
					const int32 Dim = FMath::Max(1, Member->ArrayDim);
					for (int32 Index = 0; Index < Dim; ++Index)
					{
						const FString Key = Dim > 1
							? FString::Printf(TEXT("%s[%d]"), *Member->GetName(), Index)
							: Member->GetName();
						Object->SetField(Key, ValueToJson(Member, Member->ContainerPtrToValuePtr<void>(ValuePtr, Index)));
					}
				}
				return MakeShared<FJsonValueObject>(Object);
			}
		}
		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			FScriptArrayHelper Helper(ArrayProperty, ValuePtr);
			TArray<TSharedPtr<FJsonValue>> Values;
			Values.Reserve(Helper.Num());
			for (int32 Index = 0; Index < Helper.Num(); ++Index)
			{
				Values.Add(ValueToJson(ArrayProperty->Inner, Helper.GetRawPtr(Index)));
			}
			return MakeShared<FJsonValueArray>(Values);
		}
		if (const FSetProperty* SetProperty = CastField<FSetProperty>(Property))
		{
			FScriptSetHelper Helper(SetProperty, ValuePtr);
			TArray<FSetElementPtr> Elements;
			for (int32 Sparse = 0; Sparse < Helper.GetMaxIndex(); ++Sparse)
			{
				if (Helper.IsValidIndex(Sparse))
				{
					Elements.Add({ Helper.GetElementPtr(Sparse) });
				}
			}
			Elements.Sort([SetProperty](const FSetElementPtr& Lhs, const FSetElementPtr& Rhs)
			{
				return ComparePropertyValues(SetProperty->ElementProp, Lhs.Ptr, Rhs.Ptr) < 0;
			});
			TArray<TSharedPtr<FJsonValue>> Values;
			Values.Reserve(Elements.Num());
			for (const FSetElementPtr& Element : Elements)
			{
				Values.Add(ValueToJson(SetProperty->ElementProp, Element.Ptr));
			}
			return MakeShared<FJsonValueArray>(Values);
		}
		if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
		{
			FScriptMapHelper Helper(MapProperty, ValuePtr);
			TArray<FMapEntryPtrs> Entries;
			for (int32 Sparse = 0; Sparse < Helper.GetMaxIndex(); ++Sparse)
			{
				if (Helper.IsValidIndex(Sparse))
				{
					Entries.Add({ Helper.GetKeyPtr(Sparse), Helper.GetValuePtr(Sparse) });
				}
			}
			Entries.Sort([MapProperty](const FMapEntryPtrs& Lhs, const FMapEntryPtrs& Rhs)
			{
				return ComparePropertyValues(MapProperty->KeyProp, Lhs.Key, Rhs.Key) < 0;
			});
			TArray<TSharedPtr<FJsonValue>> Values;
			Values.Reserve(Entries.Num());
			for (const FMapEntryPtrs& Entry : Entries)
			{
				TSharedRef<FJsonObject> EntryObject = MakeShared<FJsonObject>();
				EntryObject->SetField(TEXT("key"), ValueToJson(MapProperty->KeyProp, Entry.Key));
				EntryObject->SetField(TEXT("value"), ValueToJson(MapProperty->ValueProp, Entry.Value));
				Values.Add(MakeShared<FJsonValueObject>(EntryObject));
			}
			return MakeShared<FJsonValueArray>(Values);
		}
		return LeafToJson(Property, ValuePtr);
	}

	bool IsInt64ExactDouble(const int64 Value)
	{
		constexpr int64 MaxExact = 9007199254740992LL;
		return Value >= -MaxExact && Value <= MaxExact;
	}

	TSharedPtr<FJsonValue> LeafToJson(const FProperty* Property, const void* ValuePtr)
	{
		if (const FStrProperty* Prop = CastField<FStrProperty>(Property))
		{
			return MakeShared<FJsonValueString>(Prop->GetPropertyValue(ValuePtr));
		}
		if (const FNameProperty* Prop = CastField<FNameProperty>(Property))
		{
			return MakeShared<FJsonValueString>(Prop->GetPropertyValue(ValuePtr).ToString());
		}
		if (const FBoolProperty* Prop = CastField<FBoolProperty>(Property))
		{
			return MakeShared<FJsonValueBoolean>(Prop->GetPropertyValue(ValuePtr));
		}
		if (const FIntProperty* Prop = CastField<FIntProperty>(Property))
		{
			return MakeShared<FJsonValueNumber>(static_cast<double>(Prop->GetPropertyValue(ValuePtr)));
		}
		if (const FInt8Property* Prop = CastField<FInt8Property>(Property))
		{
			return MakeShared<FJsonValueNumber>(static_cast<double>(Prop->GetPropertyValue(ValuePtr)));
		}
		if (const FInt16Property* Prop = CastField<FInt16Property>(Property))
		{
			return MakeShared<FJsonValueNumber>(static_cast<double>(Prop->GetPropertyValue(ValuePtr)));
		}
		if (const FInt64Property* Prop = CastField<FInt64Property>(Property))
		{
			const int64 Value = Prop->GetPropertyValue(ValuePtr);
			return IsInt64ExactDouble(Value)
				? TSharedPtr<FJsonValue>(MakeShared<FJsonValueNumber>(static_cast<double>(Value)))
				: TSharedPtr<FJsonValue>(MakeShared<FJsonValueString>(FString::Printf(TEXT("%lld"), Value)));
		}
		if (const FUInt16Property* Prop = CastField<FUInt16Property>(Property))
		{
			return MakeShared<FJsonValueNumber>(static_cast<double>(Prop->GetPropertyValue(ValuePtr)));
		}
		if (const FUInt32Property* Prop = CastField<FUInt32Property>(Property))
		{
			return MakeShared<FJsonValueNumber>(static_cast<double>(Prop->GetPropertyValue(ValuePtr)));
		}
		if (const FUInt64Property* Prop = CastField<FUInt64Property>(Property))
		{
			const uint64 Value = Prop->GetPropertyValue(ValuePtr);
			return Value <= 9007199254740992ULL
				? TSharedPtr<FJsonValue>(MakeShared<FJsonValueNumber>(static_cast<double>(Value)))
				: TSharedPtr<FJsonValue>(MakeShared<FJsonValueString>(FString::Printf(TEXT("%llu"), Value)));
		}
		if (const FByteProperty* Prop = CastField<FByteProperty>(Property))
		{
			if (Prop->GetIntPropertyEnum() != nullptr)
			{
				const TSharedPtr<FJsonValue> EnumValue = FCortexSerializer::PropertyToJson(Property, ValuePtr);
				if (EnumValue.IsValid())
				{
					return EnumValue;
				}
			}
			return MakeShared<FJsonValueNumber>(static_cast<double>(Prop->GetPropertyValue(ValuePtr)));
		}
		if (const FFloatProperty* Prop = CastField<FFloatProperty>(Property))
		{
			const float Value = Prop->GetPropertyValue(ValuePtr);
			return FMath::IsFinite(Value) ? TSharedPtr<FJsonValue>(MakeShared<FJsonValueNumber>(Value))
				: TSharedPtr<FJsonValue>(MakeShared<FJsonValueString>(FString::Printf(TEXT("%f"), Value)));
		}
		if (const FDoubleProperty* Prop = CastField<FDoubleProperty>(Property))
		{
			const double Value = Prop->GetPropertyValue(ValuePtr);
			return FMath::IsFinite(Value) ? TSharedPtr<FJsonValue>(MakeShared<FJsonValueNumber>(Value))
				: TSharedPtr<FJsonValue>(MakeShared<FJsonValueString>(FString::Printf(TEXT("%f"), Value)));
		}
		if (const FEnumProperty* PropertyEnum = CastField<FEnumProperty>(Property))
		{
			const TSharedPtr<FJsonValue> EnumValue = FCortexSerializer::PropertyToJson(Property, ValuePtr);
			if (EnumValue.IsValid())
			{
				return EnumValue;
			}
			return MakeShared<FJsonValueString>(ExportPropertyTextForCompare(PropertyEnum, ValuePtr));
		}
		if (CastField<FTextProperty>(Property) != nullptr
			|| CastField<FObjectProperty>(Property) != nullptr
			|| CastField<FClassProperty>(Property) != nullptr
			|| CastField<FSoftObjectProperty>(Property) != nullptr
			|| CastField<FSoftClassProperty>(Property) != nullptr
			|| CastField<FWeakObjectProperty>(Property) != nullptr
			|| CastField<FInterfaceProperty>(Property) != nullptr
			|| (CastField<FStructProperty>(Property) != nullptr && IsAtomicStruct(CastField<FStructProperty>(Property)->Struct)))
		{
			const TSharedPtr<FJsonValue> Serialized = FCortexSerializer::PropertyToJson(Property, ValuePtr);
			if (Serialized.IsValid() && !Serialized->IsNull())
			{
				return Serialized;
			}
			return MakeShared<FJsonValueString>(ExportPropertyTextForCompare(Property, ValuePtr));
		}
		return MakeShared<FJsonValueString>(ExportPropertyTextForCompare(Property, ValuePtr));
	}

	// ---------------------------------------------------------------------------------------------
	// Structured diff
	// ---------------------------------------------------------------------------------------------

	struct FDiffChange
	{
		FString Path;
		FString Kind;
		TSharedPtr<FJsonValue> OldValue;
		TSharedPtr<FJsonValue> NewValue;
	};

	struct FDiffContext
	{
		TArray<FDiffChange> Changes;
		int32 Added = 0;
		int32 Removed = 0;
		int32 Changed = 0;
	};

	void AddChange(
		FDiffContext& Context,
		const FString& Path,
		const FString& Kind,
		const TSharedPtr<FJsonValue>& OldValue,
		const TSharedPtr<FJsonValue>& NewValue)
	{
		FDiffChange Change;
		Change.Path = Path;
		Change.Kind = Kind;
		Change.OldValue = OldValue;
		Change.NewValue = NewValue;
		Context.Changes.Add(MoveTemp(Change));
		if (Kind == TEXT("added"))
		{
			++Context.Added;
		}
		else if (Kind == TEXT("removed"))
		{
			++Context.Removed;
		}
		else
		{
			++Context.Changed;
		}
	}

	FString JoinPath(const FString& Parent, const FString& Child)
	{
		return Parent.IsEmpty() ? Child : Parent + TEXT(".") + Child;
	}

	void DiffStructProperties(
		const UStruct* Struct,
		const void* PtrA,
		const void* PtrB,
		const FString& Prefix,
		FDiffContext& Context);

	void DiffPropertyValues(
		const FProperty* Property,
		const void* PtrA,
		const void* PtrB,
		const FString& Path,
		FDiffContext& Context)
	{
		if (Property == nullptr)
		{
			return;
		}
		if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			if (!IsAtomicStruct(StructProperty->Struct))
			{
				DiffStructProperties(StructProperty->Struct, PtrA, PtrB, Path, Context);
				return;
			}
		}
		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			FScriptArrayHelper HA(ArrayProperty, PtrA);
			FScriptArrayHelper HB(ArrayProperty, PtrB);
			const int32 Common = FMath::Min(HA.Num(), HB.Num());
			for (int32 Index = 0; Index < Common; ++Index)
			{
				DiffPropertyValues(
					ArrayProperty->Inner,
					HA.GetRawPtr(Index),
					HB.GetRawPtr(Index),
					FString::Printf(TEXT("%s[%d]"), *Path, Index),
					Context);
			}
			for (int32 Index = Common; Index < HB.Num(); ++Index)
			{
				AddChange(
					Context,
					FString::Printf(TEXT("%s[%d]"), *Path, Index),
					TEXT("added"),
					nullptr,
					ValueToJson(ArrayProperty->Inner, HB.GetRawPtr(Index)));
			}
			for (int32 Index = Common; Index < HA.Num(); ++Index)
			{
				AddChange(
					Context,
					FString::Printf(TEXT("%s[%d]"), *Path, Index),
					TEXT("removed"),
					ValueToJson(ArrayProperty->Inner, HA.GetRawPtr(Index)),
					nullptr);
			}
			return;
		}
		if (CastField<FSetProperty>(Property) != nullptr || CastField<FMapProperty>(Property) != nullptr)
		{
			if (!ArePropertyValuesEqual(Property, PtrA, PtrB))
			{
				AddChange(Context, Path, TEXT("changed"), ValueToJson(Property, PtrA), ValueToJson(Property, PtrB));
			}
			return;
		}
		if (!ArePropertyValuesEqual(Property, PtrA, PtrB))
		{
			AddChange(Context, Path, TEXT("changed"), ValueToJson(Property, PtrA), ValueToJson(Property, PtrB));
		}
	}

	void DiffStructProperties(
		const UStruct* Struct,
		const void* PtrA,
		const void* PtrB,
		const FString& Prefix,
		FDiffContext& Context)
	{
		if (Struct == nullptr || PtrA == nullptr || PtrB == nullptr)
		{
			return;
		}
		for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			const FProperty* Property = *It;
			if (!IsDiffProperty(Property))
			{
				continue;
			}
			const FString BasePath = JoinPath(Prefix, Property->GetName());
			const int32 Dim = FMath::Max(1, Property->ArrayDim);
			for (int32 Index = 0; Index < Dim; ++Index)
			{
				const FString Path = Dim > 1 ? FString::Printf(TEXT("%s[%d]"), *BasePath, Index) : BasePath;
				DiffPropertyValues(
					Property,
					Property->ContainerPtrToValuePtr<void>(PtrA, Index),
					Property->ContainerPtrToValuePtr<void>(PtrB, Index),
					Path,
					Context);
			}
		}
	}

	TMap<FString, FString> BuildTopLevelExportTextMap(const UObject* Object)
	{
		TMap<FString, FString> Map;
		if (Object == nullptr)
		{
			return Map;
		}
		for (TFieldIterator<FProperty> It(Object->GetClass(), EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			const FProperty* Property = *It;
			if (!IsDiffProperty(Property))
			{
				continue;
			}
			const int32 Dim = FMath::Max(1, Property->ArrayDim);
			for (int32 Index = 0; Index < Dim; ++Index)
			{
				const FString Path = Dim > 1
					? FString::Printf(TEXT("%s[%d]"), *Property->GetName(), Index)
					: Property->GetName();
				Map.Add(Path, ExportPropertyTextForCompare(
					Property, Property->ContainerPtrToValuePtr<void>(Object, Index)));
			}
		}
		return Map;
	}

	TSharedPtr<FJsonValue> RowValueToJson(const UDataTable* Table, const uint8* RowPtr)
	{
		if (Table == nullptr || RowPtr == nullptr || Table->GetRowStruct() == nullptr)
		{
			return MakeShared<FJsonValueNull>();
		}
		TSharedRef<FJsonObject> RowObject = MakeShared<FJsonObject>();
		for (TFieldIterator<FProperty> It(Table->GetRowStruct(), EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			const FProperty* Property = *It;
			if (!IsDiffProperty(Property))
			{
				continue;
			}
			const int32 Dim = FMath::Max(1, Property->ArrayDim);
			for (int32 Index = 0; Index < Dim; ++Index)
			{
				const FString Key = Dim > 1
					? FString::Printf(TEXT("%s[%d]"), *Property->GetName(), Index)
					: Property->GetName();
				RowObject->SetField(Key, ValueToJson(Property, Property->ContainerPtrToValuePtr<void>(RowPtr, Index)));
			}
		}
		return MakeShared<FJsonValueObject>(RowObject);
	}

	void DiffDataTables(UDataTable* TableA, UDataTable* TableB, FDiffContext& Context)
	{
		const FString StructPathA = TableA->GetRowStructPathName().ToString();
		const FString StructPathB = TableB->GetRowStructPathName().ToString();
		if (StructPathA != StructPathB)
		{
			AddChange(
				Context,
				TEXT("RowStructure"),
				TEXT("changed"),
				MakeShared<FJsonValueString>(StructPathA),
				MakeShared<FJsonValueString>(StructPathB));
		}

		TSet<FName> RowNames;
		for (const TPair<FName, uint8*>& Pair : TableA->GetRowMap())
		{
			RowNames.Add(Pair.Key);
		}
		for (const TPair<FName, uint8*>& Pair : TableB->GetRowMap())
		{
			RowNames.Add(Pair.Key);
		}
		TArray<FName> SortedRows = RowNames.Array();
		SortedRows.Sort([](const FName& A, const FName& B)
		{
			return A.ToString().Compare(B.ToString(), ESearchCase::CaseSensitive) < 0;
		});

		const UScriptStruct* RowStructA = TableA->GetRowStruct();
		const UScriptStruct* RowStructB = TableB->GetRowStruct();
		const bool bSameRowStruct = RowStructA != nullptr && RowStructA == RowStructB;
		for (const FName& RowName : SortedRows)
		{
			uint8* const* RowA = TableA->GetRowMap().Find(RowName);
			uint8* const* RowB = TableB->GetRowMap().Find(RowName);
			const FString RowPath = JoinPath(TEXT("Rows"), RowName.ToString());
			if (RowA == nullptr && RowB != nullptr)
			{
				AddChange(Context, RowPath, TEXT("added"), nullptr, RowValueToJson(TableB, *RowB));
				continue;
			}
			if (RowA != nullptr && RowB == nullptr)
			{
				AddChange(Context, RowPath, TEXT("removed"), RowValueToJson(TableA, *RowA), nullptr);
				continue;
			}
			if (RowA == nullptr || RowB == nullptr)
			{
				continue;
			}
			if (bSameRowStruct)
			{
				DiffStructProperties(RowStructA, *RowA, *RowB, RowPath, Context);
			}
			else
			{
				AddChange(Context, RowPath, TEXT("changed"), RowValueToJson(TableA, *RowA), RowValueToJson(TableB, *RowB));
			}
		}
	}

	TSharedPtr<FJsonObject> BuildDiffResponse(
		const FString& AssetPathA,
		const FString& AssetPathB,
		const UObject* AssetA,
		const UObject* AssetB,
		const bool bDetailFull,
		const FString& Mode,
		FDiffContext& Context)
	{
		Context.Changes.Sort([](const FDiffChange& A, const FDiffChange& B)
		{
			const int32 PathCompare = A.Path.Compare(B.Path, ESearchCase::CaseSensitive);
			return PathCompare != 0 ? PathCompare < 0 : A.Kind.Compare(B.Kind, ESearchCase::CaseSensitive) < 0;
		});

		TArray<TSharedPtr<FJsonValue>> ChangesJson;
		ChangesJson.Reserve(Context.Changes.Num());
		for (const FDiffChange& Change : Context.Changes)
		{
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("path"), Change.Path);
			Entry->SetStringField(TEXT("kind"), Change.Kind);
			if (bDetailFull)
			{
				if (Change.OldValue.IsValid())
				{
					Entry->SetField(TEXT("old"), Change.OldValue);
				}
				if (Change.NewValue.IsValid())
				{
					Entry->SetField(TEXT("new"), Change.NewValue);
				}
			}
			ChangesJson.Add(MakeShared<FJsonValueObject>(Entry));
		}

		const bool bClassMatch = AssetA != nullptr && AssetB != nullptr && AssetA->GetClass() == AssetB->GetClass();
		TSharedPtr<FJsonObject> Counts = MakeShared<FJsonObject>();
		Counts->SetNumberField(TEXT("added"), Context.Added);
		Counts->SetNumberField(TEXT("removed"), Context.Removed);
		Counts->SetNumberField(TEXT("changed"), Context.Changed);

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_a"), AssetPathA);
		Data->SetStringField(TEXT("asset_b"), AssetPathB);
		Data->SetStringField(TEXT("class_a"), AssetA ? AssetA->GetClass()->GetName() : FString());
		Data->SetStringField(TEXT("class_b"), AssetB ? AssetB->GetClass()->GetName() : FString());
		Data->SetBoolField(TEXT("class_match"), bClassMatch);
		Data->SetBoolField(TEXT("same"), bClassMatch && Context.Changes.Num() == 0);
		Data->SetStringField(TEXT("mode"), Mode);
		Data->SetObjectField(TEXT("counts"), Counts);
		Data->SetArrayField(TEXT("changes"), ChangesJson);
		return Data;
	}

	// ---------------------------------------------------------------------------------------------
	// Validation helpers
	// ---------------------------------------------------------------------------------------------

	struct FValidationIssueRecord
	{
		FString Severity;
		FString Message;
		bool bFixable = false;
	};

	struct FFixActionRecord
	{
		FString Label;
		bool bApplicable = false;
		TSharedPtr<FFixToken> Token;
	};

	struct FValidationAssetRecord
	{
		FAssetData AssetData;
		FString AssetPath;
		FString ClassName;
		FString OwnerAssetPath;
		FString Result;
		bool bValid = true;
		TArray<FValidationIssueRecord> Errors;
		TArray<FValidationIssueRecord> Warnings;
		TArray<FFixActionRecord> FixActions;
		bool bFixed = false;
		TArray<TSharedPtr<FJsonValue>> AppliedFixes;
		TArray<TSharedPtr<FJsonValue>> PlannedFixes;
	};

	struct FExternalValidationDetails
	{
		const FValidateAssetsDetails* Details = nullptr;
		FString OwnerAssetPath;
	};

	FString MakeExternalAssetPairKey(const FName PackageName, const FName AssetName)
	{
		return FString::Printf(TEXT("%s.%s"), *PackageName.ToString(), *AssetName.ToString());
	}

	void BuildValidationDetailMaps(
		const FValidateAssetsResults& Results,
		TMap<FString, const FValidateAssetsDetails*>& OutByObjectPath,
		TMap<FString, FExternalValidationDetails>& OutExternalByPair)
	{
		for (const TPair<FString, FValidateAssetsDetails>& Pair : Results.AssetsDetails)
		{
			OutByObjectPath.Add(Pair.Key, &Pair.Value);
			for (const FValidateAssetsExternalObject& External : Pair.Value.ExternalObjects)
			{
				OutExternalByPair.Add(
					MakeExternalAssetPairKey(External.PackageName, External.AssetName),
					{ &Pair.Value, Pair.Key });
			}
		}
	}

	void ExtractDetails(
		FValidationAssetRecord& Record,
		const FValidateAssetsDetails& Details)
	{
		Record.Errors.Reset();
		Record.Warnings.Reset();
		Record.FixActions.Reset();

		auto AppendMessage = [&Record](const FString& Severity, const FString& MessageText, TSharedPtr<FFixToken> FixToken, const bool bApplicable)
		{
			FValidationIssueRecord Issue;
			Issue.Severity = Severity;
			Issue.Message = MessageText;
			Issue.bFixable = bApplicable;
			if (FixToken.IsValid())
			{
				FFixActionRecord Action;
				Action.Label = FixToken->ToText().ToString();
				Action.bApplicable = bApplicable;
				Action.Token = FixToken;
				Record.FixActions.Add(MoveTemp(Action));
			}
			if (Severity == TEXT("error"))
			{
				Record.Errors.Add(Issue);
			}
			else
			{
				Record.Warnings.Add(Issue);
			}
		};

		if (Details.ValidationMessages.Num() > 0)
		{
			for (const TSharedRef<FTokenizedMessage>& Message : Details.ValidationMessages)
			{
				const EMessageSeverity::Type Severity = Message->GetSeverity();
				if (Severity != EMessageSeverity::Error
					&& Severity != EMessageSeverity::Warning
					&& Severity != EMessageSeverity::PerformanceWarning)
				{
					continue;
				}
				const FString SeverityText = Severity == EMessageSeverity::Error ? TEXT("error") : TEXT("warning");
				const FString MessageText = Message->ToText().ToString();
				bool bHasApplicableFix = false;
				TArray<TSharedRef<FFixToken>> FixTokens;
				for (const TSharedRef<IMessageToken>& Token : Message->GetMessageTokens())
				{
					if (Token->GetType() != EMessageToken::Fix)
					{
						continue;
					}
					const TSharedRef<FFixToken> FixToken = StaticCastSharedRef<FFixToken>(Token);
					FixTokens.Add(FixToken);
					if (FixToken->GetFixer()->GetApplicability(FixToken->GetFixIndex()) == EFixApplicability::CanBeApplied)
					{
						bHasApplicableFix = true;
					}
				}
				if (FixTokens.Num() == 0)
				{
					AppendMessage(SeverityText, MessageText, nullptr, false);
				}
				else
				{
					for (const TSharedRef<FFixToken>& FixToken : FixTokens)
					{
						const bool bApplicable = FixToken->GetFixer()->GetApplicability(FixToken->GetFixIndex()) == EFixApplicability::CanBeApplied;
						if (bApplicable || !bHasApplicableFix)
						{
							AppendMessage(SeverityText, MessageText, FixToken, bApplicable);
						}
					}
				}
			}
		}
		else
		{
			for (const FText& Error : Details.ValidationErrors)
			{
				AppendMessage(TEXT("error"), Error.ToString(), nullptr, false);
			}
			for (const FText& Warning : Details.ValidationWarnings)
			{
				AppendMessage(TEXT("warning"), Warning.ToString(), nullptr, false);
			}
		}

		switch (Details.Result)
		{
		case EDataValidationResult::Valid:
			Record.Result = TEXT("valid");
			Record.bValid = true;
			break;
		case EDataValidationResult::Invalid:
			Record.Result = TEXT("invalid");
			Record.bValid = false;
			break;
		default:
			Record.Result = TEXT("not_validated");
			Record.bValid = true;
			break;
		}
	}

	void ExtractExternalOwnerDetails(
		FValidationAssetRecord& Record,
		const FValidateAssetsDetails& Details,
		const FString& OwnerAssetPath)
	{
		Record.OwnerAssetPath = OwnerAssetPath;
		ExtractDetails(Record, Details);
		// The engine folds external objects into the owning asset's details; its fix tokens belong
		// to the owner, so never execute them through an external-actor row.
		Record.FixActions.Reset();
		for (FValidationIssueRecord& Issue : Record.Errors)
		{
			Issue.bFixable = false;
		}
		for (FValidationIssueRecord& Issue : Record.Warnings)
		{
			Issue.bFixable = false;
		}
	}

	TArray<TSharedPtr<FJsonValue>> IssuesToJson(const TArray<FValidationIssueRecord>& Issues)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		Out.Reserve(Issues.Num());
		for (const FValidationIssueRecord& Issue : Issues)
		{
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("severity"), Issue.Severity);
			Entry->SetStringField(TEXT("message"), Issue.Message);
			Entry->SetBoolField(TEXT("fixable"), Issue.bFixable);
			Out.Add(MakeShared<FJsonValueObject>(Entry));
		}
		return Out;
	}

	bool RunValidation(
		const UEditorValidatorSubsystem* Subsystem,
		const TArray<FAssetData>& Assets,
		FValidateAssetsResults& OutResults)
	{
		if (Subsystem == nullptr)
		{
			return false;
		}
		FValidateAssetsSettings Settings;
		Settings.bSkipExcludedDirectories = true;
		Settings.bShowIfNoFailures = false;
		Settings.bCollectPerAssetDetails = true;
		Settings.ValidationUsecase = EDataValidationUsecase::Manual;
		Settings.bLoadAssetsForValidation = true;
		Settings.bUnloadAssetsLoadedForValidation = false;
		Settings.bLoadExternalObjectsForValidation = true;
		Settings.bCaptureAssetLoadLogs = true;
		Settings.bCaptureLogsDuringValidation = true;
		Settings.bSilent = true;
		Settings.ShowMessageLogSeverity.Reset();

		FMessageLogScopedOverride AssetCheckLogOverride(UE::DataValidation::MessageLogName);
		AssetCheckLogOverride.SuppressLoggingToOutputLog(true);
		Subsystem->ValidateAssetsWithSettings(Assets, Settings, OutResults);
		return true;
	}

	TArray<FString> SortedStrings(const TSet<FString>& Values)
	{
		TArray<FString> Out = Values.Array();
		Out.Sort([](const FString& A, const FString& B)
		{
			return A.Compare(B, ESearchCase::CaseSensitive) < 0;
		});
		return Out;
	}

	TArray<TSharedPtr<FJsonValue>> StringsToJson(const TArray<FString>& Values)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		Out.Reserve(Values.Num());
		for (const FString& Value : Values)
		{
			Out.Add(MakeShared<FJsonValueString>(Value));
		}
		return Out;
	}
}

// =================================================================================================
// core.validate_assets
// =================================================================================================

FCortexCommandResult FCortexAssetHygieneOps::ValidateAssets(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params object"));
	}
	if (GEditor == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Editor not available"));
	}

	const bool bHasAssets = Params->HasField(TEXT("assets"));
	const bool bHasPath = Params->HasField(TEXT("path"));
	if (bHasAssets == bHasPath)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Specify exactly one of 'assets' (array of asset paths) or 'path' (content folder)"));
	}

	bool bRecursive = true;
	bool bFix = false;
	bool bDryRun = false;
	FCortexCommandResult BoolError;
	if (!ReadStrictBool(Params, TEXT("recursive"), true, bRecursive, BoolError)
		|| !ReadStrictBool(Params, TEXT("fix"), false, bFix, BoolError)
		|| !ReadStrictBool(Params, TEXT("dry_run"), false, bDryRun, BoolError))
	{
		return BoolError;
	}

	int32 Limit = 50;
	int32 Offset = 0;
	FCortexCommandResult IntError;
	if (!ReadStrictInt(Params, TEXT("limit"), 50, Limit, IntError)
		|| !ReadStrictInt(Params, TEXT("offset"), 0, Offset, IntError))
	{
		return IntError;
	}
	if (Limit > 200)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetNumberField(TEXT("max_limit"), 200);
		return FCortexCommandRouter::Error(
			CortexErrorCodes::LimitExceeded,
			FString::Printf(TEXT("limit %d exceeds the maximum of 200"), Limit),
			Details);
	}
	if (Limit < 1 || Offset < 0)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("limit must be 1..200 and offset must not be negative"));
	}
	if (bFix && !bDryRun && FCortexCommandRouter::IsInBatch())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("validate_assets with fix=true is a one-shot mutation and cannot run inside batch_query; call core_cmd validate_assets directly"));
	}

	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	TArray<FAssetData> MatchedAssets;
	if (bHasAssets)
	{
		const TArray<TSharedPtr<FJsonValue>>* AssetValues = nullptr;
		if (!Params->TryGetArrayField(TEXT("assets"), AssetValues) || AssetValues == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("'assets' must be an array of asset paths"));
		}
		TMap<FString, FAssetData> ByPath;
		for (const TSharedPtr<FJsonValue>& Value : *AssetValues)
		{
			FString AssetPath;
			if (!Value.IsValid() || Value->Type != EJson::String || !Value->TryGetString(AssetPath) || AssetPath.IsEmpty())
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("'assets' entries must be non-empty asset path strings"));
			}
			FAssetData AssetData;
			FCortexCommandResult ResolveError;
			if (!ResolveStrictAssetData(AssetPath, AssetData, ResolveError))
			{
				return ResolveError;
			}
			ByPath.Add(AssetData.GetObjectPathString(), AssetData);
		}
		TArray<FAssetData> Unique;
		ByPath.GenerateValueArray(Unique);
		MatchedAssets = MoveTemp(Unique);
		TArray<FString> Paths;
		for (const FAssetData& AssetData : MatchedAssets)
		{
			Paths.Add(AssetData.GetObjectPathString());
		}
		Algo::Sort(Paths, [](const FString& A, const FString& B)
		{
			return A.Compare(B, ESearchCase::CaseSensitive) < 0;
		});
		MatchedAssets.Reset();
		for (const FString& Path : Paths)
		{
			MatchedAssets.Add(ByPath[Path]);
		}
	}
	else
	{
		FString Path;
		if (!Params->TryGetStringField(TEXT("path"), Path) || Path.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("'path' must be a non-empty content folder string"));
		}
		Path = FCortexEditorUtils::NormalizeMountedContentPath(Path);
		FString FolderOnDisk;
		if (!FPackageName::IsValidLongPackageName(Path, /*bIncludeReadOnlyRoots=*/true)
			|| !FPackageName::TryConvertLongPackageNameToFilename(Path, FolderOnDisk))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Not a content folder under a mounted root: %s"), *Path));
		}
		if (IFileManager::Get().DirectoryExists(*FolderOnDisk))
		{
			Registry.ScanPathsSynchronous({ Path }, /*bForceRescan=*/false);
		}
		FARFilter Filter;
		Filter.PackagePaths.Add(FName(*Path));
		Filter.bRecursivePaths = bRecursive;
		Registry.GetAssets(Filter, MatchedAssets);
		TMap<FString, FAssetData> ByPath;
		for (const FAssetData& AssetData : MatchedAssets)
		{
			ByPath.Add(AssetData.GetObjectPathString(), AssetData);
		}
		TArray<FString> Paths;
		ByPath.GetKeys(Paths);
		Algo::Sort(Paths, [](const FString& A, const FString& B)
		{
			return A.Compare(B, ESearchCase::CaseSensitive) < 0;
		});
		MatchedAssets.Reset();
		for (const FString& ObjectPath : Paths)
		{
			MatchedAssets.Add(ByPath[ObjectPath]);
		}
	}

	const int32 Total = MatchedAssets.Num();
	const int32 Start = FMath::Min(Offset, Total);
	const int32 PageCount = FMath::Min(Limit, Total - Start);
	TArray<FAssetData> PageAssets;
	PageAssets.Reserve(PageCount);
	for (int32 Index = Start; Index < Start + PageCount; ++Index)
	{
		PageAssets.Add(MatchedAssets[Index]);
	}

	TArray<FValidationAssetRecord> Records;
	Records.Reserve(PageAssets.Num());
	for (const FAssetData& AssetData : PageAssets)
	{
		FValidationAssetRecord Record;
		Record.AssetData = AssetData;
		Record.AssetPath = AssetData.GetObjectPathString();
		Record.ClassName = AssetData.AssetClassPath.GetAssetName().ToString();
		Records.Add(MoveTemp(Record));
	}

	TMap<FString, int32> RecordByPath;
	for (int32 Index = 0; Index < Records.Num(); ++Index)
	{
		RecordByPath.Add(Records[Index].AssetPath, Index);
	}

	const UEditorValidatorSubsystem* ValidatorSubsystem = GEditor->GetEditorSubsystem<UEditorValidatorSubsystem>();
	if (!Records.IsEmpty())
	{
		FValidateAssetsResults Results;
		if (!RunValidation(ValidatorSubsystem, PageAssets, Results))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("DataValidation subsystem is not available"));
		}
		TMap<FString, const FValidateAssetsDetails*> DetailsByObjectPath;
		TMap<FString, FExternalValidationDetails> ExternalDetailsByPair;
		BuildValidationDetailMaps(Results, DetailsByObjectPath, ExternalDetailsByPair);
		for (FValidationAssetRecord& Record : Records)
		{
			if (const FValidateAssetsDetails* const* Details = DetailsByObjectPath.Find(Record.AssetPath))
			{
				ExtractDetails(Record, **Details);
			}
			else if (const FExternalValidationDetails* External = ExternalDetailsByPair.Find(
				MakeExternalAssetPairKey(Record.AssetData.PackageName, Record.AssetData.AssetName)))
			{
				ExtractExternalOwnerDetails(Record, *External->Details, External->OwnerAssetPath);
			}
			else
			{
				Record.Result = TEXT("skipped");
				Record.bValid = false;
			}
		}
	}

	TSet<FString> ChangedPackages;
	TSet<FString> SavedPackages;
	TMap<FName, TWeakObjectPtr<UPackage>> DirtyPackagesByName;
	if (bFix && !bDryRun && !Records.IsEmpty())
	{
		FDelegateHandle DirtyHandle = UPackage::PackageMarkedDirtyEvent.AddLambda(
			[&DirtyPackagesByName](UPackage* Package, bool)
			{
				if (Package != nullptr)
				{
					DirtyPackagesByName.Add(Package->GetFName(), Package);
				}
			});
		FDelegateHandle SavedHandle = UPackage::PackageSavedWithContextEvent.AddLambda(
			[&SavedPackages](const FString&, UPackage* Package, FObjectPostSaveContext)
			{
				if (Package != nullptr && !FCortexDirtyPackageOps::IsExcludedPackage(Package))
				{
					SavedPackages.Add(Package->GetName());
				}
			});

		TSet<FString> AppliedKeys;
		bool bAnyFixApplied = false;
		for (FValidationAssetRecord& Record : Records)
		{
			for (const FFixActionRecord& Action : Record.FixActions)
			{
				if (!Action.bApplicable || !Action.Token.IsValid())
				{
					continue;
				}
				if (Action.Token->GetFixer()->GetApplicability(Action.Token->GetFixIndex()) != EFixApplicability::CanBeApplied)
				{
					continue;
				}
				const FString Key = FString::Printf(
					TEXT("%p:%d"),
					static_cast<const void*>(&Action.Token->GetFixer().Get()),
					Action.Token->GetFixIndex());
				if (AppliedKeys.Contains(Key))
				{
					continue;
				}
				AppliedKeys.Add(Key);
				bAnyFixApplied = true;
				const FFixResult FixResult = Action.Token->GetFixer()->ApplyFix(Action.Token->GetFixIndex());
				TSharedRef<FJsonObject> Applied = MakeShared<FJsonObject>();
				Applied->SetStringField(TEXT("label"), Action.Label);
				Applied->SetBoolField(TEXT("success"), FixResult.bIsSuccess);
				Applied->SetStringField(TEXT("message"), FixResult.Message.ToString());
				Record.AppliedFixes.Add(MakeShared<FJsonValueObject>(Applied));
				if (FixResult.bIsSuccess)
				{
					Record.bFixed = true;
				}
			}
		}

		UPackage::PackageMarkedDirtyEvent.Remove(DirtyHandle);
		UPackage::PackageSavedWithContextEvent.Remove(SavedHandle);

		for (const TPair<FName, TWeakObjectPtr<UPackage>>& Pair : DirtyPackagesByName)
		{
			if (UPackage* Package = Pair.Value.Get())
			{
				if (!FCortexDirtyPackageOps::IsExcludedPackage(Package))
				{
					ChangedPackages.Add(Package->GetName());
				}
			}
		}

		if (bAnyFixApplied)
		{
			TArray<FAssetData> RevalidateAssets;
			RevalidateAssets.Reserve(Records.Num());
			for (const FValidationAssetRecord& Record : Records)
			{
				RevalidateAssets.Add(Record.AssetData);
			}
			FValidateAssetsResults PostResults;
			if (RunValidation(ValidatorSubsystem, RevalidateAssets, PostResults))
			{
				TMap<FString, const FValidateAssetsDetails*> PostDetailsByObjectPath;
				TMap<FString, FExternalValidationDetails> PostExternalDetailsByPair;
				BuildValidationDetailMaps(PostResults, PostDetailsByObjectPath, PostExternalDetailsByPair);
				for (FValidationAssetRecord& Record : Records)
				{
					const bool bWasFixed = Record.bFixed;
					if (const FValidateAssetsDetails* const* Details = PostDetailsByObjectPath.Find(Record.AssetPath))
					{
						ExtractDetails(Record, **Details);
					}
					else if (const FExternalValidationDetails* External = PostExternalDetailsByPair.Find(
						MakeExternalAssetPairKey(Record.AssetData.PackageName, Record.AssetData.AssetName)))
					{
						ExtractExternalOwnerDetails(Record, *External->Details, External->OwnerAssetPath);
					}
					else
					{
						Record.Errors.Reset();
						Record.Warnings.Reset();
						Record.FixActions.Reset();
						Record.Result = TEXT("skipped");
						Record.bValid = false;
					}
					Record.bFixed = bWasFixed;
				}
			}
		}
	}
	else if (bFix && bDryRun)
	{
		for (FValidationAssetRecord& Record : Records)
		{
			for (const FFixActionRecord& Action : Record.FixActions)
			{
				if (Action.bApplicable)
				{
					TSharedRef<FJsonObject> Planned = MakeShared<FJsonObject>();
					Planned->SetStringField(TEXT("label"), Action.Label);
					Planned->SetBoolField(TEXT("applicable"), true);
					Record.PlannedFixes.Add(MakeShared<FJsonValueObject>(Planned));
				}
			}
		}
	}

	int32 FixedCount = 0;
	bool bAllValid = true;
	TArray<TSharedPtr<FJsonValue>> AssetsJson;
	AssetsJson.Reserve(Records.Num());
	for (FValidationAssetRecord& Record : Records)
	{
		bAllValid = bAllValid && Record.bValid;
		if (Record.bFixed)
		{
			++FixedCount;
		}
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("asset_path"), Record.AssetPath);
		Entry->SetStringField(TEXT("class"), Record.ClassName);
		if (!Record.OwnerAssetPath.IsEmpty())
		{
			Entry->SetStringField(TEXT("owner_asset_path"), Record.OwnerAssetPath);
		}
		Entry->SetBoolField(TEXT("valid"), Record.bValid);
		Entry->SetStringField(TEXT("result"), Record.Result);
		Entry->SetArrayField(TEXT("errors"), IssuesToJson(Record.Errors));
		Entry->SetArrayField(TEXT("warnings"), IssuesToJson(Record.Warnings));
		if (bFix)
		{
			Entry->SetBoolField(TEXT("fixed"), Record.bFixed);
			if (bDryRun)
			{
				Entry->SetArrayField(TEXT("planned_fixes"), Record.PlannedFixes);
			}
			else
			{
				Entry->SetArrayField(TEXT("applied_fixes"), Record.AppliedFixes);
			}
		}
		AssetsJson.Add(MakeShared<FJsonValueObject>(Entry));
	}

	const TArray<FString> ChangedList = SortedStrings(ChangedPackages);
	const TArray<FString> SavedList = SortedStrings(SavedPackages);
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("valid"), bAllValid);
	Data->SetNumberField(TEXT("total"), Total);
	Data->SetNumberField(TEXT("offset"), Offset);
	Data->SetNumberField(TEXT("limit"), Limit);
	Data->SetNumberField(TEXT("returned_count"), Records.Num());
	Data->SetBoolField(TEXT("has_more"), Offset + Records.Num() < Total);
	Data->SetBoolField(TEXT("fix"), bFix);
	Data->SetBoolField(TEXT("dry_run"), bDryRun);
	Data->SetNumberField(TEXT("fixed_count"), FixedCount);
	Data->SetArrayField(TEXT("changed_packages"), StringsToJson(ChangedList));
	Data->SetArrayField(TEXT("saved_packages"), StringsToJson(SavedList));
	Data->SetArrayField(TEXT("assets"), AssetsJson);
	return FCortexCommandRouter::Success(Data);
}

// =================================================================================================
// core.get_asset_metadata
// =================================================================================================

FCortexCommandResult FCortexAssetHygieneOps::GetAssetMetadata(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params object"));
	}
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
	}

	FAssetData AssetData;
	FCortexCommandResult ResolveError;
	if (!ResolveStrictAssetData(AssetPath, AssetData, ResolveError))
	{
		return ResolveError;
	}

	TMap<FString, FString> TagMap;
	AssetData.TagsAndValues.ForEach([&TagMap](const TPair<FName, FAssetTagValueRef>& Pair)
	{
		TagMap.Add(Pair.Key.ToString(), Pair.Value.GetStorageString());
	});
	TArray<FString> TagNames;
	TagMap.GetKeys(TagNames);
	TagNames.Sort([](const FString& A, const FString& B)
	{
		return A.Compare(B, ESearchCase::CaseSensitive) < 0;
	});
	TSharedRef<FJsonObject> Tags = MakeShared<FJsonObject>();
	for (const FString& TagName : TagNames)
	{
		Tags->SetStringField(TagName, TagMap[TagName]);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetData.GetObjectPathString());
	Data->SetStringField(TEXT("package_path"), AssetData.PackageName.ToString());
	Data->SetStringField(TEXT("asset_class"), AssetData.AssetClassPath.GetAssetName().ToString());
	Data->SetObjectField(TEXT("tags"), Tags);
	return FCortexCommandRouter::Success(Data);
}

// =================================================================================================
// core.set_asset_metadata
// =================================================================================================

FCortexCommandResult FCortexAssetHygieneOps::SetAssetMetadata(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params object"));
	}
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
	}
	const TSharedPtr<FJsonObject>* TagsObject = nullptr;
	if (!Params->TryGetObjectField(TEXT("tags"), TagsObject) || TagsObject == nullptr || !(*TagsObject).IsValid())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: tags (object)"));
	}
	if ((*TagsObject)->Values.Num() == 0)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("'tags' must be a non-empty object"));
	}
	bool bDryRun = false;
	FCortexCommandResult BoolError;
	if (!ReadStrictBool(Params, TEXT("dry_run"), false, bDryRun, BoolError))
	{
		return BoolError;
	}

	FAssetData AssetData;
	FCortexCommandResult ResolveError;
	if (!ResolveStrictAssetData(AssetPath, AssetData, ResolveError))
	{
		return ResolveError;
	}
	UObject* Asset = FCortexAssetOps::LoadAssetWithFallbacks(AssetData, AssetData.GetObjectPathString());
	if (Asset == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("Asset not found: %s"), *AssetPath));
	}

	TArray<FString> RequestedTags;
	// FString keys in UE 5.6, shared string keys in 5.8.
	for (const auto& Pair : (*TagsObject)->Values)
	{
		RequestedTags.Add(CortexEngineCompat::JsonKeyToString(Pair.Key));
	}
	RequestedTags.Sort([](const FString& A, const FString& B)
	{
		return A.Compare(B, ESearchCase::CaseSensitive) < 0;
	});

	struct FStagedTag
	{
		FString TagName;
		FProperty* Property = nullptr;
		void* LivePtr = nullptr;
		void* TempPtr = nullptr;
		bool bOldPresent = false;
		FString OldValue;
		bool bNewPresent = false;
		FString NewValue;
	};

	TArray<FStagedTag> Staged;
	ON_SCOPE_EXIT
	{
		for (FStagedTag& Entry : Staged)
		{
			if (Entry.Property != nullptr && Entry.TempPtr != nullptr)
			{
				Entry.Property->DestroyValue(Entry.TempPtr);
				FMemory::Free(Entry.TempPtr);
				Entry.TempPtr = nullptr;
			}
		}
	};

	for (const FString& TagName : RequestedTags)
	{
		const FName TagFName(*TagName);
		FProperty* Property = Asset->GetClass()->FindPropertyByName(TagFName);
		const bool bIsBlueprintMetadataTag =
			Asset->IsA(UBlueprint::StaticClass())
			&& (TagName == TEXT("BlueprintDescription")
				|| TagName == TEXT("BlueprintCategory")
				|| TagName == TEXT("BlueprintDisplayName"));
		const bool bSearchable = Property != nullptr && Property->HasAllPropertyFlags(CPF_AssetRegistrySearchable);
		if (!bSearchable && !bIsBlueprintMetadataTag)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("asset_path"), AssetData.GetObjectPathString());
			Details->SetStringField(TEXT("tag"), TagName);
			if (AssetData.TagsAndValues.FindTag(TagFName).IsSet())
			{
				Details->SetStringField(TEXT("reason"), TEXT("engine-derived or read-only registry tag"));
				return FCortexCommandRouter::Error(
					CortexErrorCodes::PropertyNotEditable,
					FString::Printf(TEXT("Asset registry tag '%s' is read-only: engine-derived or read-only registry tag"), *TagName),
					Details);
			}
			Details->SetStringField(TEXT("reason"), TEXT("not a writable asset registry tag"));
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Unknown asset registry tag: %s"), *TagName),
				Details);
		}
		if (Property == nullptr)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("asset_path"), AssetData.GetObjectPathString());
			Details->SetStringField(TEXT("tag"), TagName);
			Details->SetStringField(TEXT("reason"), TEXT("no backing property"));
			return FCortexCommandRouter::Error(
				CortexErrorCodes::PropertyNotEditable,
				FString::Printf(TEXT("Asset registry tag '%s' is read-only: no backing property"), *TagName),
				Details);
		}
		TArray<FString> BlockReasons;
		if (Property->HasAnyPropertyFlags(CPF_EditConst))
		{
			BlockReasons.Add(TEXT("EditConst"));
		}
		if (Property->HasAnyPropertyFlags(CPF_Transient))
		{
			BlockReasons.Add(TEXT("Transient"));
		}
		if (Property->HasAnyPropertyFlags(CPF_Deprecated))
		{
			BlockReasons.Add(TEXT("Deprecated"));
		}
		if (!BlockReasons.IsEmpty())
		{
			const FString Reason = FString::Join(BlockReasons, TEXT(", "));
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("asset_path"), AssetData.GetObjectPathString());
			Details->SetStringField(TEXT("tag"), TagName);
			Details->SetStringField(TEXT("reason"), Reason);
			return FCortexCommandRouter::Error(
				CortexErrorCodes::PropertyNotEditable,
				FString::Printf(TEXT("Asset registry tag '%s' is not editable: %s on '%s'"), *TagName, *Reason, *Property->GetName()),
				Details);
		}
		if (PropertyContainsInstancedData(Property))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("asset_path"), AssetData.GetObjectPathString());
			Details->SetStringField(TEXT("tag"), TagName);
			Details->SetStringField(TEXT("reason"), TEXT("instanced sub-object metadata is not supported"));
			return FCortexCommandRouter::Error(
				CortexErrorCodes::UnsupportedOperation,
				FString::Printf(TEXT("Asset registry tag '%s' cannot be staged: instanced sub-object metadata is not supported"), *TagName),
				Details);
		}

		const TSharedPtr<FJsonValue> JsonValue = (*TagsObject)->TryGetField(TagName);
		if (!JsonValue.IsValid())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing tag value"));
		}
		void* TempPtr = FMemory::Malloc(Property->GetSize(), Property->GetMinAlignment());
		Property->InitializeValue(TempPtr);
		FStagedTag Entry;
		Entry.TagName = TagName;
		Entry.Property = Property;
		Entry.LivePtr = Property->ContainerPtrToValuePtr<void>(Asset);
		Entry.TempPtr = TempPtr;

		TArray<FString> ImportWarnings;
		const bool bImported = FCortexSerializer::JsonToProperty(JsonValue, Property, TempPtr, Asset, ImportWarnings);
		if (!bImported || ImportWarnings.Num() > 0)
		{
			if (Property != nullptr && TempPtr != nullptr)
			{
				Property->DestroyValue(TempPtr);
				FMemory::Free(TempPtr);
			}
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("asset_path"), AssetData.GetObjectPathString());
			Details->SetStringField(TEXT("tag"), TagName);
			Details->SetStringField(TEXT("expected_type"), Property->GetCPPType());
			Details->SetStringField(TEXT("value_error"),
				ImportWarnings.Num() > 0 ? FString::Join(ImportWarnings, TEXT("; ")) : FString(TEXT("Could not import value")));
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidPropertyValue,
				FString::Printf(TEXT("Failed to set asset registry tag '%s': %s"), *TagName, *Details->GetStringField(TEXT("value_error"))),
				Details);
		}

		const FAssetTagValueRef OldRef = AssetData.TagsAndValues.FindTag(TagFName);
		Entry.bOldPresent = OldRef.IsSet();
		Entry.OldValue = Entry.bOldPresent ? OldRef.GetStorageString() : FString();

		FString NewTagValue;
		if (const FTextProperty* TextProperty = CastField<FTextProperty>(Property))
		{
			FTextStringHelper::WriteToBuffer(NewTagValue, TextProperty->GetPropertyValue(TempPtr), false, true);
		}
		else
		{
			Property->ExportTextItem_Direct(NewTagValue, TempPtr, nullptr, Asset, PPF_None);
		}
		Entry.bNewPresent = !NewTagValue.IsEmpty();
		Entry.NewValue = NewTagValue;

		if (ArePropertyValuesEqual(Property, Entry.LivePtr, Entry.TempPtr))
		{
			Property->DestroyValue(TempPtr);
			FMemory::Free(TempPtr);
			continue;
		}
		Staged.Add(MoveTemp(Entry));
	}

	TArray<TSharedPtr<FJsonValue>> ChangesJson;
	for (const FStagedTag& Entry : Staged)
	{
		TSharedRef<FJsonObject> Change = MakeShared<FJsonObject>();
		Change->SetStringField(TEXT("tag"), Entry.TagName);
		if (Entry.bOldPresent)
		{
			Change->SetStringField(TEXT("old"), Entry.OldValue);
		}
		else
		{
			Change->SetField(TEXT("old"), MakeShared<FJsonValueNull>());
		}
		if (Entry.bNewPresent)
		{
			Change->SetStringField(TEXT("new"), Entry.NewValue);
		}
		else
		{
			Change->SetField(TEXT("new"), MakeShared<FJsonValueNull>());
		}
		ChangesJson.Add(MakeShared<FJsonValueObject>(Change));
	}

	UPackage* Package = Asset->GetOutermost();
	bool bApplied = false;
	if (!bDryRun && Staged.Num() > 0)
	{
		FScopedTransaction Transaction(FText::FromString(
			FString::Printf(TEXT("Cortex: Set asset metadata on %s"), *Asset->GetName())));
		Asset->Modify();
		for (const FStagedTag& Entry : Staged)
		{
			// Static-array properties expose only element zero as an Asset Registry tag; copy that
			// element only so other fixed-array elements are preserved.
			Entry.Property->CopySingleValue(Entry.LivePtr, Entry.TempPtr);
			FPropertyChangedEvent ChangedEvent(Entry.Property, EPropertyChangeType::ValueSet);
			ChangedEvent.SetActiveMemberProperty(Entry.Property);
			Asset->PostEditChangeProperty(ChangedEvent);
		}
		if (Package != nullptr && !Package->IsDirty())
		{
			Package->MarkPackageDirty();
		}
		IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		Registry.AssetUpdateTags(Asset, EAssetRegistryTagsCaller::FullUpdate);
		bApplied = true;
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetData.GetObjectPathString());
	Data->SetStringField(TEXT("package_path"), AssetData.PackageName.ToString());
	Data->SetBoolField(TEXT("dry_run"), bDryRun);
	Data->SetBoolField(TEXT("applied"), bApplied);
	Data->SetArrayField(TEXT("changed"), ChangesJson);
	Data->SetBoolField(TEXT("unsaved"), Package != nullptr && Package->IsDirty());
	return FCortexCommandRouter::Success(Data);
}

// =================================================================================================
// core.diff_asset
// =================================================================================================

FCortexCommandResult FCortexAssetHygieneOps::DiffAsset(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params object"));
	}
	FString AssetPathA;
	FString AssetPathB;
	if (!Params->TryGetStringField(TEXT("asset_a"), AssetPathA) || AssetPathA.IsEmpty()
		|| !Params->TryGetStringField(TEXT("asset_b"), AssetPathB) || AssetPathB.IsEmpty())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required params: asset_a and asset_b"));
	}
	bool bDetailFull = true;
	if (Params->HasField(TEXT("detail")))
	{
		FString Detail;
		if (!Params->TryGetStringField(TEXT("detail"), Detail)
			|| (Detail != TEXT("summary") && Detail != TEXT("full")))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("'detail' must be summary or full"));
		}
		bDetailFull = Detail == TEXT("full");
	}

	FAssetData AssetDataA;
	FAssetData AssetDataB;
	FCortexCommandResult ResolveError;
	if (!ResolveStrictAssetData(AssetPathA, AssetDataA, ResolveError))
	{
		return ResolveError;
	}
	if (!ResolveStrictAssetData(AssetPathB, AssetDataB, ResolveError))
	{
		if (ResolveError.ErrorDetails.IsValid())
		{
			ResolveError.ErrorDetails->SetStringField(TEXT("asset"), TEXT("asset_b"));
		}
		return ResolveError;
	}
	UObject* AssetA = FCortexAssetOps::LoadAssetWithFallbacks(AssetDataA, AssetDataA.GetObjectPathString());
	UObject* AssetB = FCortexAssetOps::LoadAssetWithFallbacks(AssetDataB, AssetDataB.GetObjectPathString());
	if (AssetA == nullptr || AssetB == nullptr)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("asset"), AssetA == nullptr ? TEXT("asset_a") : TEXT("asset_b"));
		Details->SetStringField(TEXT("asset_path"), AssetA == nullptr ? AssetDataA.GetObjectPathString() : AssetDataB.GetObjectPathString());
		return FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("Asset not found: %s"), *Details->GetStringField(TEXT("asset_path"))),
			Details);
	}

	const FString ObjectPathA = AssetDataA.GetObjectPathString();
	const FString ObjectPathB = AssetDataB.GetObjectPathString();
	if (AssetA == AssetB || ObjectPathA == ObjectPathB)
	{
		FDiffContext Empty;
		return FCortexCommandRouter::Success(
			BuildDiffResponse(ObjectPathA, ObjectPathB, AssetA, AssetB, bDetailFull, TEXT("structured"), Empty));
	}

	FDiffContext Context;
	FString Mode;
	if (AssetA->GetClass() != AssetB->GetClass())
	{
		Mode = TEXT("export_text");
		const TMap<FString, FString> MapA = BuildTopLevelExportTextMap(AssetA);
		const TMap<FString, FString> MapB = BuildTopLevelExportTextMap(AssetB);
		TSet<FString> Keys;
		for (const TPair<FString, FString>& Pair : MapA)
		{
			Keys.Add(Pair.Key);
		}
		for (const TPair<FString, FString>& Pair : MapB)
		{
			Keys.Add(Pair.Key);
		}
		TArray<FString> SortedKeys = Keys.Array();
		SortedKeys.Sort([](const FString& A, const FString& B)
		{
			return A.Compare(B, ESearchCase::CaseSensitive) < 0;
		});
		for (const FString& Key : SortedKeys)
		{
			const FString* ValueA = MapA.Find(Key);
			const FString* ValueB = MapB.Find(Key);
			if (ValueA == nullptr && ValueB != nullptr)
			{
				AddChange(Context, Key, TEXT("added"), nullptr, MakeShared<FJsonValueString>(*ValueB));
			}
			else if (ValueA != nullptr && ValueB == nullptr)
			{
				AddChange(Context, Key, TEXT("removed"), MakeShared<FJsonValueString>(*ValueA), nullptr);
			}
			else if (ValueA != nullptr && ValueB != nullptr && !ValueA->Equals(*ValueB, ESearchCase::CaseSensitive))
			{
				AddChange(Context, Key, TEXT("changed"), MakeShared<FJsonValueString>(*ValueA), MakeShared<FJsonValueString>(*ValueB));
			}
		}
	}
	else if (UDataTable* TableA = Cast<UDataTable>(AssetA))
	{
		Mode = TEXT("datatable");
		DiffDataTables(TableA, Cast<UDataTable>(AssetB), Context);
	}
	else
	{
		Mode = TEXT("structured");
		DiffStructProperties(AssetA->GetClass(), AssetA, AssetB, FString(), Context);
	}

	return FCortexCommandRouter::Success(
		BuildDiffResponse(ObjectPathA, ObjectPathB, AssetA, AssetB, bDetailFull, Mode, Context));
}
