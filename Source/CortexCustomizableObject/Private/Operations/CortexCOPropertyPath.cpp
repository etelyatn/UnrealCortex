#include "Operations/CortexCOPropertyPath.h"

#include "CortexTypes.h"
#include "EdGraph/EdGraphNode.h"
#include "Misc/PackageName.h"
#include "StructUtils/InstancedStruct.h"
#include "UObject/Object.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace CortexCO
{
	namespace
	{
		const FProperty* FindStructMember(const UStruct* Struct, const FString& Name)
		{
			if (Struct == nullptr)
			{
				return nullptr;
			}
			for (TFieldIterator<FProperty> It(Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
			{
				if (It->GetName() == Name)
				{
					return *It;
				}
			}
			return nullptr;
		}

		bool IsNumericProperty(const FProperty* Property)
		{
			return Property != nullptr
				&& (Property->IsA<FIntProperty>() || Property->IsA<FInt64Property>()
					|| Property->IsA<FFloatProperty>() || Property->IsA<FDoubleProperty>()
					|| Property->IsA<FByteProperty>());
		}

		bool TryReadNumber(const TSharedPtr<FJsonValue>& JsonValue, double& OutNumber)
		{
			if (!JsonValue.IsValid())
			{
				return false;
			}
			if (JsonValue->Type == EJson::Number)
			{
				return JsonValue->TryGetNumber(OutNumber);
			}
			return false;
		}

		bool ParseSegment(
			const FString& Segment,
			FString& OutName,
			int32& OutArrayIndex,
			bool& bOutMalformed)
		{
			bOutMalformed = false;
			OutArrayIndex = INDEX_NONE;
			const int32 Bracket = Segment.Find(TEXT("["));
			if (Bracket == INDEX_NONE)
			{
				OutName = Segment;
				return !OutName.IsEmpty();
			}
			if (!Segment.EndsWith(TEXT("]")))
			{
				bOutMalformed = true;
				return false;
			}
			OutName = Segment.Left(Bracket);
			const FString IndexText = Segment.Mid(Bracket + 1, Segment.Len() - Bracket - 2);
			if (OutName.IsEmpty() || IndexText.IsEmpty() || !IndexText.IsNumeric())
			{
				bOutMalformed = true;
				return false;
			}
			OutArrayIndex = FCString::Atoi(*IndexText);
			if (OutArrayIndex < 0)
			{
				bOutMalformed = true;
				return false;
			}
			return true;
		}
	}

	bool IsDeniedStructuralProperty(const FString& RootPropertyName)
	{
		static const TSet<FString> Denied = {
			TEXT("ParentObject"),
			TEXT("ParentObjectGroupId"),
			TEXT("bIsBase"),
			TEXT("Identifier"),
		};
		return Denied.Contains(RootPropertyName);
	}

	bool IsEditableProperty(const FProperty* Property)
	{
		if (Property == nullptr || !Property->HasAnyPropertyFlags(CPF_Edit))
		{
			return false;
		}
		return !Property->HasAnyPropertyFlags(
			CPF_EditConst | CPF_Deprecated | CPF_Transient | CPF_DisableEditOnInstance);
	}

	ECortexCOPathStatus ResolveNodePropertyPath(
		UEdGraphNode* Node,
		const FString& Path,
		FResolvedCOProperty& OutResolved,
		FString& OutReason)
	{
		OutResolved = FResolvedCOProperty();
		OutReason.Reset();

		if (Node == nullptr)
		{
			OutReason = TEXT("Node is null");
			return ECortexCOPathStatus::NotFound;
		}
		if (Path.IsEmpty())
		{
			OutReason = TEXT("Property path is empty");
			return ECortexCOPathStatus::Malformed;
		}

		TArray<FString> Segments;
		Path.ParseIntoArray(Segments, TEXT("."), false);
		if (Segments.Num() == 0)
		{
			OutReason = TEXT("Property path is empty");
			return ECortexCOPathStatus::Malformed;
		}

		const UStruct* CurrentStruct = Node->GetClass();
		void* CurrentValuePtr = Node;

		for (int32 SegmentIndex = 0; SegmentIndex < Segments.Num(); ++SegmentIndex)
		{
			FString MemberName;
			int32 ArrayIndex = INDEX_NONE;
			bool bMalformed = false;
			if (!ParseSegment(Segments[SegmentIndex], MemberName, ArrayIndex, bMalformed) || bMalformed)
			{
				OutReason = FString::Printf(TEXT("Malformed property path segment '%s'"), *Segments[SegmentIndex]);
				return ECortexCOPathStatus::Malformed;
			}

			if (SegmentIndex == 0 && IsDeniedStructuralProperty(MemberName))
			{
				OutReason = FString::Printf(TEXT("Property '%s' is structural and cannot be edited"), *MemberName);
				return ECortexCOPathStatus::NotFound;
			}

			const FProperty* Property = FindStructMember(CurrentStruct, MemberName);
			if (Property == nullptr)
			{
				OutReason = FString::Printf(TEXT("Property '%s' was not found"), *MemberName);
				return ECortexCOPathStatus::NotFound;
			}

			const void* PropertyValuePtr = Property->ContainerPtrToValuePtr<void>(CurrentValuePtr);
			if (SegmentIndex == 0)
			{
				OutResolved.RootProperty = Property;
			}
			OutResolved.Chain.Add(Property);

			const bool bHasMore = SegmentIndex + 1 < Segments.Num();

			if (ArrayIndex != INDEX_NONE)
			{
				const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property);
				if (ArrayProperty == nullptr)
				{
					OutReason = FString::Printf(TEXT("Property '%s' is not a TArray"), *MemberName);
					return ECortexCOPathStatus::Malformed;
				}
				FScriptArrayHelper Helper(ArrayProperty, PropertyValuePtr);
				if (!Helper.IsValidIndex(ArrayIndex))
				{
					OutReason = FString::Printf(TEXT("Array index %d is out of range for '%s'"), ArrayIndex, *MemberName);
					return ECortexCOPathStatus::NotFound;
				}
				OutResolved.ArrayIndices.Add(MemberName, ArrayIndex);
				void* ElementPtr = Helper.GetRawPtr(ArrayIndex);
				if (!bHasMore)
				{
					OutResolved.LeafProperty = ArrayProperty->Inner;
					OutResolved.ValuePtr = ElementPtr;
					return ECortexCOPathStatus::Ok;
				}

				const FStructProperty* InnerStruct = CastField<FStructProperty>(ArrayProperty->Inner);
				if (InnerStruct == nullptr)
				{
					OutReason = FString::Printf(TEXT("Array '%s' elements are not structs"), *MemberName);
					return ECortexCOPathStatus::Malformed;
				}
				CurrentStruct = InnerStruct->Struct;
				CurrentValuePtr = ElementPtr;
				continue;
			}

			if (!bHasMore)
			{
				OutResolved.LeafProperty = Property;
				OutResolved.ValuePtr = const_cast<void*>(PropertyValuePtr);
				return ECortexCOPathStatus::Ok;
			}

			if (Property->IsA<FArrayProperty>())
			{
				OutReason = FString::Printf(TEXT("Array '%s' requires an explicit index"), *MemberName);
				return ECortexCOPathStatus::Malformed;
			}

			if (Property->IsA<FObjectProperty>() || Property->IsA<FSoftObjectProperty>())
			{
				OutReason = FString::Printf(TEXT("Property path cannot traverse object reference '%s'"), *MemberName);
				return ECortexCOPathStatus::NotFound;
			}

			const FStructProperty* StructProperty = CastField<FStructProperty>(Property);
			if (StructProperty == nullptr)
			{
				OutReason = FString::Printf(TEXT("Property '%s' is not a struct container"), *MemberName);
				return ECortexCOPathStatus::Malformed;
			}
			CurrentStruct = StructProperty->Struct;
			CurrentValuePtr = const_cast<void*>(PropertyValuePtr);
		}

		OutReason = TEXT("Property path did not resolve to a value");
		return ECortexCOPathStatus::NotFound;
	}

	bool IsSafePropertyType(const FProperty* Property, FString& OutReason, bool bTopLevel)
	{
		if (Property == nullptr)
		{
			OutReason = TEXT("Property is null");
			return false;
		}
		if (Property->HasAnyPropertyFlags(CPF_InstancedReference))
		{
			OutReason = FString::Printf(TEXT("Property '%s' is an instanced object reference"), *Property->GetName());
			return false;
		}
		if (Property->IsA<FWeakObjectProperty>() || Property->IsA<FInterfaceProperty>()
			|| Property->IsA<FDelegateProperty>() || Property->IsA<FMulticastDelegateProperty>()
			|| Property->IsA<FClassProperty>() || Property->IsA<FSetProperty>())
		{
			OutReason = FString::Printf(TEXT("Property '%s' type '%s' is not supported"), *Property->GetName(), *Property->GetClass()->GetName());
			return false;
		}
		if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			if (StructProperty->Struct == FInstancedStruct::StaticStruct())
			{
				OutReason = FString::Printf(TEXT("Property '%s' is an instanced struct"), *Property->GetName());
				return false;
			}
			for (TFieldIterator<FProperty> It(StructProperty->Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
			{
				if (!IsSafePropertyType(*It, OutReason, false))
				{
					return false;
				}
			}
		}
		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			if (!IsSafePropertyType(ArrayProperty->Inner, OutReason, false))
			{
				return false;
			}
		}
		if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
		{
			if (!IsSafePropertyType(MapProperty->KeyProp, OutReason, false)
				|| !IsSafePropertyType(MapProperty->ValueProp, OutReason, false))
			{
				return false;
			}
		}
		return true;
	}

	bool ResolveObjectReferencePath(
		const FString& ObjectPath,
		UClass* ExpectedClass,
		UObject*& OutObject,
		FString& OutErrorCode,
		FString& OutError)
	{
		OutObject = nullptr;
		if (ObjectPath.IsEmpty() || ObjectPath.Equals(TEXT("None"), ESearchCase::CaseSensitive))
		{
			return true;
		}

		const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
		if (PackageName.IsEmpty() || !FPackageName::IsValidLongPackageName(PackageName)
			|| (!FindPackage(nullptr, *PackageName) && !FPackageName::DoesPackageExist(PackageName)))
		{
			OutErrorCode = CortexErrorCodes::AssetNotFound;
			OutError = FString::Printf(TEXT("Object/package was not found for reference: %s"), *ObjectPath);
			return false;
		}

		UObject* Found = StaticFindObject(UObject::StaticClass(), nullptr, *ObjectPath);
		if (Found == nullptr)
		{
			Found = LoadObject<UObject>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
		}
		if (Found == nullptr)
		{
			OutErrorCode = CortexErrorCodes::AssetNotFound;
			OutError = FString::Printf(TEXT("Object was not found in package for reference: %s"), *ObjectPath);
			return false;
		}
		if (ExpectedClass != nullptr && !Found->IsA(ExpectedClass))
		{
			OutErrorCode = CortexErrorCodes::InvalidValue;
			OutError = FString::Printf(TEXT("Referenced object '%s' is not a %s"), *ObjectPath, *ExpectedClass->GetName());
			return false;
		}
		OutObject = Found;
		return true;
	}

	bool ValidateJsonPropertyValue(
		const FProperty* Property,
		const TSharedPtr<FJsonValue>& JsonValue,
		FString& OutErrorCode,
		FString& OutError)
	{
		if (Property == nullptr)
		{
			return true;
		}
		if (!JsonValue.IsValid() || JsonValue->IsNull())
		{
			return true;
		}

		if (const FObjectProperty* ObjectProperty = CastField<FObjectProperty>(Property))
		{
			FString ObjectPath;
			if (JsonValue->Type != EJson::String || !JsonValue->TryGetString(ObjectPath))
			{
				return true; // let JsonToProperty report the type mismatch
			}
			UObject* Object = nullptr;
			return ResolveObjectReferencePath(ObjectPath, ObjectProperty->PropertyClass, Object, OutErrorCode, OutError);
		}

		if (const FSoftObjectProperty* SoftProperty = CastField<FSoftObjectProperty>(Property))
		{
			FString ObjectPath;
			if (JsonValue->Type != EJson::String || !JsonValue->TryGetString(ObjectPath))
			{
				return true;
			}
			UObject* Object = nullptr;
			return ResolveObjectReferencePath(ObjectPath, SoftProperty->PropertyClass, Object, OutErrorCode, OutError);
		}

		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			if (JsonValue->Type == EJson::Array)
			{
				const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
				if (JsonValue->TryGetArray(Items) && Items != nullptr)
				{
					for (const TSharedPtr<FJsonValue>& Item : *Items)
					{
						if (!ValidateJsonPropertyValue(ArrayProperty->Inner, Item, OutErrorCode, OutError))
						{
							return false;
						}
					}
				}
			}
			return true;
		}

		if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
		{
			const TSharedPtr<FJsonObject>* Object = nullptr;
			if (JsonValue->TryGetObject(Object) && Object != nullptr && Object->IsValid())
			{
				for (const auto& Pair : (*Object)->Values)
				{
					if (!ValidateJsonPropertyValue(MapProperty->ValueProp, Pair.Value, OutErrorCode, OutError))
					{
						return false;
					}
				}
			}
			return true;
		}

		if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			const TSharedPtr<FJsonObject>* Object = nullptr;
			if (JsonValue->TryGetObject(Object) && Object != nullptr && Object->IsValid())
			{
				for (TFieldIterator<FProperty> It(StructProperty->Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
				{
					const TSharedPtr<FJsonValue> FieldValue = (*Object)->TryGetField(It->GetName());
					if (FieldValue.IsValid()
						&& !ValidateJsonPropertyValue(*It, FieldValue, OutErrorCode, OutError))
					{
						return false;
					}
				}
			}
			return true;
		}

		return true;
	}

	bool CheckNumericClampMetadata(
		const FProperty* Property,
		const TSharedPtr<FJsonValue>& JsonValue,
		FString& OutError)
	{
		if (!IsNumericProperty(Property))
		{
			return true;
		}
		double Number = 0.0;
		if (!TryReadNumber(JsonValue, Number))
		{
			return true;
		}
		const auto CheckBound = [&](const TCHAR* MetaName, bool bMin) -> bool
		{
			const FString BoundText = Property->GetMetaData(MetaName).TrimStartAndEnd();
			if (BoundText.IsEmpty())
			{
				return true;
			}
			const double Bound = FCString::Atod(*BoundText);
			if ((bMin && Number < Bound) || (!bMin && Number > Bound))
			{
				OutError = FString::Printf(
					TEXT("Value %g violates %s=%s on property '%s'"), Number, MetaName, *BoundText, *Property->GetName());
				return false;
			}
			return true;
		};
		return CheckBound(TEXT("ClampMin"), true) && CheckBound(TEXT("ClampMax"), false);
	}
}
