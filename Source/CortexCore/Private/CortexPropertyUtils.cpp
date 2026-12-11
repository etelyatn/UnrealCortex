#include "CortexPropertyUtils.h"
#include "UObject/UnrealType.h"

namespace
{
	enum class EPathGrammar : uint8
	{
		Legacy,
		Extended,
	};

	ECortexPropertyPathStatus ParseSegment(
		const FString& Segment,
		EPathGrammar Grammar,
		FString& OutName,
		int32& OutIndex)
	{
		OutIndex = INDEX_NONE;

		int32 OpenBracket = INDEX_NONE;
		if (!Segment.FindChar(TEXT('['), OpenBracket))
		{
			OutName = Segment;
			return OutName.IsEmpty() ? ECortexPropertyPathStatus::Malformed : ECortexPropertyPathStatus::Ok;
		}

		// The legacy grammar treats brackets as part of an unknown name, never as an index.
		if (Grammar == EPathGrammar::Legacy)
		{
			return ECortexPropertyPathStatus::NotFound;
		}

		int32 CloseBracket = INDEX_NONE;
		if (!Segment.FindChar(TEXT(']'), CloseBracket)
			|| CloseBracket != Segment.Len() - 1
			|| CloseBracket <= OpenBracket + 1)
		{
			return ECortexPropertyPathStatus::Malformed;
		}

		OutName = Segment.Left(OpenBracket);
		if (OutName.IsEmpty() || OutName.Contains(TEXT("]")))
		{
			return ECortexPropertyPathStatus::Malformed;
		}

		const FString IndexText = Segment.Mid(OpenBracket + 1, CloseBracket - OpenBracket - 1);
		bool bDigitsOnly = !IndexText.IsEmpty();
		for (const TCHAR Character : IndexText)
		{
			if (!FChar::IsDigit(Character))
			{
				bDigitsOnly = false;
				break;
			}
		}
		if (!bDigitsOnly)
		{
			return ECortexPropertyPathStatus::Malformed;
		}

		OutIndex = FCString::Atoi(*IndexText);
		return ECortexPropertyPathStatus::Ok;
	}

	ECortexPropertyPathStatus ResolvePath(
		UObject* Object,
		const FString& PropertyPath,
		EPathGrammar Grammar,
		FCortexResolvedPropertyPath& Out)
	{
		Out = FCortexResolvedPropertyPath();

		if (Object == nullptr || PropertyPath.IsEmpty())
		{
			return ECortexPropertyPathStatus::Malformed;
		}

		TArray<FString> Segments;
		PropertyPath.ParseIntoArray(Segments, TEXT("."), /*InCullEmpty=*/Grammar == EPathGrammar::Legacy);
		if (Segments.Num() == 0)
		{
			return ECortexPropertyPathStatus::Malformed;
		}

		UStruct* CurrentStruct = Object->GetClass();
		void* CurrentContainer = Object;
		UObject* CurrentOwner = Object;

		for (int32 SegmentIndex = 0; SegmentIndex < Segments.Num(); ++SegmentIndex)
		{
			FString PropertyName;
			int32 ArrayIndex = INDEX_NONE;
			const ECortexPropertyPathStatus ParseStatus = ParseSegment(
				Segments[SegmentIndex], Grammar, PropertyName, ArrayIndex);
			if (ParseStatus != ECortexPropertyPathStatus::Ok)
			{
				return ParseStatus;
			}

			FProperty* Property = CurrentStruct->FindPropertyByName(FName(*PropertyName));
			if (Property == nullptr)
			{
				return ECortexPropertyPathStatus::NotFound;
			}

			Out.Chain.Add(Property);

			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(CurrentContainer);

			if (ArrayIndex != INDEX_NONE)
			{
				FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property);
				if (ArrayProperty == nullptr)
				{
					return ECortexPropertyPathStatus::Malformed;
				}

				FScriptArrayHelper Helper(ArrayProperty, ValuePtr);
				if (!Helper.IsValidIndex(ArrayIndex))
				{
					return ECortexPropertyPathStatus::NotFound;
				}

				ValuePtr = Helper.GetRawPtr(ArrayIndex);
				Property = ArrayProperty->Inner;
				if (Property == nullptr)
				{
					return ECortexPropertyPathStatus::NotFound;
				}
				Out.Chain.Add(Property);
			}

			if (SegmentIndex == Segments.Num() - 1)
			{
				Out.Property = Property;
				Out.ValuePtr = ValuePtr;
				Out.OwnerObject = CurrentOwner;
				return ECortexPropertyPathStatus::Ok;
			}

			if (FStructProperty* StructProperty = CastField<FStructProperty>(Property))
			{
				CurrentStruct = StructProperty->Struct;
				CurrentContainer = ValuePtr;
			}
			else if (FObjectProperty* ObjectProperty = CastField<FObjectProperty>(Property))
			{
				UObject* ObjectValue = ObjectProperty->GetObjectPropertyValue(ValuePtr);
				if (ObjectValue == nullptr)
				{
					return ECortexPropertyPathStatus::NotFound;
				}

				CurrentOwner = ObjectValue;
				CurrentStruct = ObjectValue->GetClass();
				CurrentContainer = ObjectValue;
			}
			else
			{
				// An indexed/plain value that is not a struct or object cannot be traversed further.
				return ECortexPropertyPathStatus::NotFound;
			}
		}

		return ECortexPropertyPathStatus::NotFound;
	}
}

bool FCortexPropertyUtils::ResolvePropertyPath(
	UObject* Object,
	const FString& PropertyPath,
	FProperty*& OutProperty,
	void*& OutValuePtr)
{
	FCortexResolvedPropertyPath Resolved;
	const ECortexPropertyPathStatus Status = ResolvePath(Object, PropertyPath, EPathGrammar::Legacy, Resolved);
	if (Status != ECortexPropertyPathStatus::Ok)
	{
		return false;
	}

	OutProperty = Resolved.Property;
	OutValuePtr = Resolved.ValuePtr;
	return true;
}

ECortexPropertyPathStatus FCortexPropertyUtils::ResolvePropertyPathExtended(
	UObject* Object,
	const FString& PropertyPath,
	FCortexResolvedPropertyPath& Out)
{
	return ResolvePath(Object, PropertyPath, EPathGrammar::Extended, Out);
}
