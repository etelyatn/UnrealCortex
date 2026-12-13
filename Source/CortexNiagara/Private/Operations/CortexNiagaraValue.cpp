#include "Operations/CortexNiagaraValue.h"

#include "Dom/JsonObject.h"

namespace
{
	UScriptStruct* CortexMathStruct(const TCHAR* Name)
	{
		static TMap<FString, UScriptStruct*> Cache;
		if (UScriptStruct** Found = Cache.Find(Name))
		{
			return *Found;
		}
		UScriptStruct* Struct = FindObject<UScriptStruct>(nullptr, *FString::Printf(TEXT("/Script/CoreUObject.%s"), Name));
		Cache.Add(Name, Struct);
		return Struct;
	}

	bool TryBuildPodBytes(const UScriptStruct* Struct, const TSharedPtr<FJsonValue>& Json, TArray<uint8>& OutBytes, FString& OutError)
	{
		if (Struct == nullptr || !Json.IsValid())
		{
			OutError = TEXT("the input type or value is missing");
			return false;
		}

		OutBytes.SetNumZeroed(Struct->GetStructureSize());

		auto RequireNumber = [&Json](double& OutNumber) -> bool
		{
			return Json->Type == EJson::Number && Json->TryGetNumber(OutNumber);
		};

		auto FailShape = [&OutError, Struct](const TCHAR* Expected)
		{
			OutError = FString::Printf(TEXT("%s expects %s"), *Struct->GetName(), Expected);
			return false;
		};

		if (Struct == FNiagaraFloat::StaticStruct())
		{
			double Number = 0.0;
			if (!RequireNumber(Number))
			{
				return FailShape(TEXT("a number"));
			}
			FNiagaraFloat Value;
			Value.Value = static_cast<float>(Number);
			FMemory::Memcpy(OutBytes.GetData(), &Value, sizeof(Value));
			return true;
		}

		if (Struct == FNiagaraInt32::StaticStruct())
		{
			double Number = 0.0;
			if (!RequireNumber(Number))
			{
				return FailShape(TEXT("a number"));
			}
			FNiagaraInt32 Value;
			Value.Value = FMath::RoundToInt32(Number);
			FMemory::Memcpy(OutBytes.GetData(), &Value, sizeof(Value));
			return true;
		}

		if (Struct == FNiagaraBool::StaticStruct())
		{
			if (Json->Type != EJson::Boolean)
			{
				return FailShape(TEXT("a boolean"));
			}
			FNiagaraBool Value;
			Value.SetValue(Json->AsBool());
			FMemory::Memcpy(OutBytes.GetData(), &Value, sizeof(Value));
			return true;
		}

		if (Struct == FNiagaraID::StaticStruct())
		{
			OutError = TEXT("NiagaraID values are not supported; use component or user parameter APIs");
			return false;
		}

		TArray<double> Numbers;
		if (Json->Type == EJson::Array)
		{
			for (const TSharedPtr<FJsonValue>& Entry : Json->AsArray())
			{
				double Number = 0.0;
				if (!Entry.IsValid() || Entry->Type != EJson::Number || !Entry->TryGetNumber(Number))
				{
					OutError = FString::Printf(TEXT("%s expects an array of numbers"), *Struct->GetName());
					return false;
				}
				Numbers.Add(Number);
			}
		}
		else if (Json->Type == EJson::Number)
		{
			double Number = 0.0;
			Json->TryGetNumber(Number);
			Numbers.Add(Number);
		}
		else
		{
			return FailShape(TEXT("a number or an array of numbers"));
		}

		auto RequireCount = [&Numbers, &OutError, Struct](int32 Expected) -> bool
		{
			if (Numbers.Num() != Expected)
			{
				OutError = FString::Printf(TEXT("%s expects %d numbers, got %d"), *Struct->GetName(), Expected, Numbers.Num());
				return false;
			}
			return true;
		};

		if (Struct == CortexMathStruct(TEXT("Vector2f")))
		{
			if (!RequireCount(2))
			{
				return false;
			}
			const FVector2f Value(static_cast<float>(Numbers[0]), static_cast<float>(Numbers[1]));
			FMemory::Memcpy(OutBytes.GetData(), &Value, sizeof(Value));
			return true;
		}

		if (Struct == CortexMathStruct(TEXT("Vector2D")))
		{
			if (!RequireCount(2))
			{
				return false;
			}
			const FVector2D Value(Numbers[0], Numbers[1]);
			FMemory::Memcpy(OutBytes.GetData(), &Value, sizeof(Value));
			return true;
		}

		if (Struct == CortexMathStruct(TEXT("Vector3f")) || Struct == FNiagaraPosition::StaticStruct())
		{
			if (!RequireCount(3))
			{
				return false;
			}
			const FVector3f Value(static_cast<float>(Numbers[0]), static_cast<float>(Numbers[1]), static_cast<float>(Numbers[2]));
			FMemory::Memcpy(OutBytes.GetData(), &Value, sizeof(Value));
			return true;
		}

		if (Struct == CortexMathStruct(TEXT("Vector")))
		{
			if (!RequireCount(3))
			{
				return false;
			}
			const FVector Value(Numbers[0], Numbers[1], Numbers[2]);
			FMemory::Memcpy(OutBytes.GetData(), &Value, sizeof(Value));
			return true;
		}

		if (Struct == CortexMathStruct(TEXT("Vector4f")))
		{
			if (!RequireCount(4))
			{
				return false;
			}
			const FVector4f Value(
				static_cast<float>(Numbers[0]), static_cast<float>(Numbers[1]),
				static_cast<float>(Numbers[2]), static_cast<float>(Numbers[3]));
			FMemory::Memcpy(OutBytes.GetData(), &Value, sizeof(Value));
			return true;
		}

		if (Struct == CortexMathStruct(TEXT("Vector4")))
		{
			if (!RequireCount(4))
			{
				return false;
			}
			const FVector4 Value(Numbers[0], Numbers[1], Numbers[2], Numbers[3]);
			FMemory::Memcpy(OutBytes.GetData(), &Value, sizeof(Value));
			return true;
		}

		if (Struct == CortexMathStruct(TEXT("LinearColor")))
		{
			if (Numbers.Num() != 3 && Numbers.Num() != 4)
			{
				OutError = TEXT("FLinearColor expects three or four numbers");
				return false;
			}
			const FLinearColor Value(
				static_cast<float>(Numbers[0]), static_cast<float>(Numbers[1]), static_cast<float>(Numbers[2]),
				Numbers.Num() == 4 ? static_cast<float>(Numbers[3]) : 1.0f);
			FMemory::Memcpy(OutBytes.GetData(), &Value, sizeof(Value));
			return true;
		}

		if (Struct == CortexMathStruct(TEXT("Quat4f")))
		{
			if (!RequireCount(4))
			{
				return false;
			}
			const FQuat4f Value(
				static_cast<float>(Numbers[0]), static_cast<float>(Numbers[1]),
				static_cast<float>(Numbers[2]), static_cast<float>(Numbers[3]));
			FMemory::Memcpy(OutBytes.GetData(), &Value, sizeof(Value));
			return true;
		}

		OutError = FString::Printf(TEXT("unsupported value type %s"), *Struct->GetName());
		return false;
	}

	bool TryResolveEnumEntry(UEnum* Enum, const FString& Requested, FName& OutEntryName, FString& OutError)
	{
		if (Enum == nullptr)
		{
			OutError = TEXT("the enum type is missing");
			return false;
		}

		FString Short = Requested;
		int32 ColonIndex = INDEX_NONE;
		if (Short.FindLastChar(TEXT(':'), ColonIndex))
		{
			Short = Short.Mid(ColonIndex + 1);
		}

		for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
		{
			const FString FullName = Enum->GetNameStringByIndex(Index);
			if (FullName.EndsWith(TEXT("_MAX")))
			{
				continue;
			}
			const FString Authored = Enum->GetAuthoredNameStringByIndex(Index);
			if (Authored.Equals(Short, ESearchCase::IgnoreCase) || FullName.Equals(Requested, ESearchCase::IgnoreCase))
			{
				OutEntryName = FName(*FullName);
				return true;
			}
		}

		OutError = FString::Printf(TEXT("'%s' is not a valid entry of %s"), *Requested, *Enum->GetName());
		return false;
	}
} // namespace

FString FCortexNiagaraValue::TypeName(const FNiagaraTypeDefinition& Type)
{
	return Type.GetName();
}

bool FCortexNiagaraValue::IsSupportedStruct(const UScriptStruct* Struct)
{
	if (Struct == nullptr)
	{
		return false;
	}
	return Struct == FNiagaraFloat::StaticStruct()
		|| Struct == FNiagaraInt32::StaticStruct()
		|| Struct == FNiagaraBool::StaticStruct()
		|| Struct == CortexMathStruct(TEXT("Vector2f"))
		|| Struct == CortexMathStruct(TEXT("Vector2D"))
		|| Struct == CortexMathStruct(TEXT("Vector3f"))
		|| Struct == FNiagaraPosition::StaticStruct()
		|| Struct == CortexMathStruct(TEXT("Vector"))
		|| Struct == CortexMathStruct(TEXT("Vector4f"))
		|| Struct == CortexMathStruct(TEXT("Vector4"))
		|| Struct == CortexMathStruct(TEXT("LinearColor"))
		|| Struct == CortexMathStruct(TEXT("Quat4f"));
}

bool FCortexNiagaraValue::TryBuildStackInputValue(
	const FNiagaraTypeDefinition& Type,
	const TSharedPtr<FJsonValue>& Json,
	FNiagaraExt_StackInputValue& OutValue,
	FString& OutError)
{
	if (Type.IsEnum())
	{
		if (!Json.IsValid() || Json->Type != EJson::String)
		{
			OutError = TEXT("enum input expects a string entry name");
			return false;
		}

		UEnum* Enum = Type.GetEnum();
		FName EntryName;
		if (!TryResolveEnumEntry(Enum, Json->AsString(), EntryName, OutError))
		{
			return false;
		}

		FNiagaraExt_StackInputData_Enum& EnumValue = OutValue.InitializeAs<FNiagaraExt_StackInputData_Enum>();
		EnumValue.Enum = Enum;
		EnumValue.EnumName = EntryName;
		return true;
	}

	UScriptStruct* Struct = Type.GetScriptStruct();
	TArray<uint8> Bytes;
	if (!TryBuildPodBytes(Struct, Json, Bytes, OutError))
	{
		return false;
	}

	OutValue.InitializeAs(Struct, Bytes.GetData());
	return true;
}

bool FCortexNiagaraValue::TryBuildVariableValue(
	const FNiagaraTypeDefinition& Type,
	const TSharedPtr<FJsonValue>& Json,
	FNiagaraExt_VariableValue& OutValue,
	FString& OutError)
{
	if (Type.IsEnum())
	{
		if (!Json.IsValid() || Json->Type != EJson::String)
		{
			OutError = TEXT("enum parameter expects a string entry name");
			return false;
		}

		UEnum* Enum = Type.GetEnum();
		FName EntryName;
		if (!TryResolveEnumEntry(Enum, Json->AsString(), EntryName, OutError))
		{
			return false;
		}

		FNiagaraExt_VariableValue_Enum& EnumValue = OutValue.InitializeAs<FNiagaraExt_VariableValue_Enum>();
		EnumValue.Enum = Enum;
		EnumValue.EnumName = EntryName;
		return true;
	}

	UScriptStruct* Struct = Type.GetScriptStruct();
	TArray<uint8> Bytes;
	if (!TryBuildPodBytes(Struct, Json, Bytes, OutError))
	{
		return false;
	}

	OutValue.InitializeAs(Struct, Bytes.GetData());
	return true;
}

TSharedPtr<FJsonValue> FCortexNiagaraValue::LocalStructToJson(const UScriptStruct* Struct, const uint8* Data)
{
	if (Struct == nullptr || Data == nullptr)
	{
		return nullptr;
	}

	auto NumberArray = [](std::initializer_list<double> Values)
	{
		TArray<TSharedPtr<FJsonValue>> Array;
		Array.Reserve(static_cast<int32>(Values.size()));
		for (double Value : Values)
		{
			Array.Add(MakeShared<FJsonValueNumber>(Value));
		}
		return MakeShared<FJsonValueArray>(Array);
	};

	if (Struct == FNiagaraFloat::StaticStruct())
	{
		const FNiagaraFloat* Value = reinterpret_cast<const FNiagaraFloat*>(Data);
		return MakeShared<FJsonValueNumber>(Value->Value);
	}

	if (Struct == FNiagaraInt32::StaticStruct())
	{
		const FNiagaraInt32* Value = reinterpret_cast<const FNiagaraInt32*>(Data);
		return MakeShared<FJsonValueNumber>(Value->Value);
	}

	if (Struct == FNiagaraBool::StaticStruct())
	{
		const FNiagaraBool* Value = reinterpret_cast<const FNiagaraBool*>(Data);
		return MakeShared<FJsonValueBoolean>(Value->GetValue());
	}

	if (Struct == CortexMathStruct(TEXT("Vector2f")))
	{
		const FVector2f* Value = reinterpret_cast<const FVector2f*>(Data);
		return NumberArray({ Value->X, Value->Y });
	}

	if (Struct == CortexMathStruct(TEXT("Vector2D")))
	{
		const FVector2D* Value = reinterpret_cast<const FVector2D*>(Data);
		return NumberArray({ Value->X, Value->Y });
	}

	if (Struct == CortexMathStruct(TEXT("Vector3f")) || Struct == FNiagaraPosition::StaticStruct())
	{
		const FVector3f* Value = reinterpret_cast<const FVector3f*>(Data);
		return NumberArray({ Value->X, Value->Y, Value->Z });
	}

	if (Struct == CortexMathStruct(TEXT("Vector")))
	{
		const FVector* Value = reinterpret_cast<const FVector*>(Data);
		return NumberArray({ Value->X, Value->Y, Value->Z });
	}

	if (Struct == CortexMathStruct(TEXT("Vector4f")))
	{
		const FVector4f* Value = reinterpret_cast<const FVector4f*>(Data);
		return NumberArray({ Value->X, Value->Y, Value->Z, Value->W });
	}

	if (Struct == CortexMathStruct(TEXT("Vector4")))
	{
		const FVector4* Value = reinterpret_cast<const FVector4*>(Data);
		return NumberArray({ Value->X, Value->Y, Value->Z, Value->W });
	}

	if (Struct == CortexMathStruct(TEXT("LinearColor")))
	{
		const FLinearColor* Value = reinterpret_cast<const FLinearColor*>(Data);
		return NumberArray({ Value->R, Value->G, Value->B, Value->A });
	}

	if (Struct == CortexMathStruct(TEXT("Quat4f")))
	{
		const FQuat4f* Value = reinterpret_cast<const FQuat4f*>(Data);
		return NumberArray({ Value->X, Value->Y, Value->Z, Value->W });
	}

	return MakeShared<FJsonValueString>(FNiagaraTypeHelper::ToString(Data, Struct));
}

TSharedPtr<FJsonValue> FCortexNiagaraValue::InstancedValueToJson(const FInstancedStruct& Value)
{
	if (!Value.IsValid())
	{
		return nullptr;
	}
	return LocalStructToJson(Value.GetScriptStruct(), Value.GetMemory());
}

TSharedPtr<FJsonValue> FCortexNiagaraValue::VariantToJson(const FNiagaraTypeDefinition& Type, const FNiagaraVariant& Variant)
{
	switch (Variant.GetMode())
	{
	case ENiagaraVariantMode::Object:
		return Variant.GetUObject() != nullptr
			? MakeShared<FJsonValueString>(Variant.GetUObject()->GetPathName())
			: MakeShared<FJsonValueString>(TEXT("null"));
	case ENiagaraVariantMode::DataInterface:
		return Variant.GetDataInterface() != nullptr
			? MakeShared<FJsonValueString>(Variant.GetDataInterface()->GetClass()->GetName())
			: MakeShared<FJsonValueString>(TEXT("null"));
	case ENiagaraVariantMode::Bytes:
	{
		const uint8* Bytes = Variant.GetBytes();
		const int32 NumBytes = Variant.GetNumBytes();
		if (Type.IsEnum())
		{
			if (Bytes != nullptr && NumBytes >= static_cast<int32>(sizeof(int32)))
			{
				int32 RawValue = 0;
				FMemory::Memcpy(&RawValue, Bytes, sizeof(RawValue));
				if (UEnum* Enum = Type.GetEnum())
				{
					return MakeShared<FJsonValueString>(Enum->GetNameStringByValue(RawValue));
				}
				return MakeShared<FJsonValueNumber>(RawValue);
			}
			return nullptr;
		}
		if (const UScriptStruct* Struct = Type.GetScriptStruct())
		{
			if (Bytes != nullptr && NumBytes >= Struct->GetStructureSize())
			{
				return LocalStructToJson(Struct, Bytes);
			}
		}
		return nullptr;
	}
	case ENiagaraVariantMode::None:
	default:
		return nullptr;
	}
}

FString FCortexNiagaraValue::CompileStatusName(const uint8 Status)
{
	switch (static_cast<ENiagaraExt_ScriptCompileStatus>(Status))
	{
	case ENiagaraExt_ScriptCompileStatus::Unknown:
		return TEXT("unknown");
	case ENiagaraExt_ScriptCompileStatus::Dirty:
		return TEXT("dirty");
	case ENiagaraExt_ScriptCompileStatus::Error:
		return TEXT("error");
	case ENiagaraExt_ScriptCompileStatus::UpToDate:
		return TEXT("up_to_date");
	case ENiagaraExt_ScriptCompileStatus::BeingCreated:
		return TEXT("being_created");
	case ENiagaraExt_ScriptCompileStatus::UpToDateWithWarnings:
		return TEXT("up_to_date_with_warnings");
	case ENiagaraExt_ScriptCompileStatus::ComputeUpToDateWithWarnings:
		return TEXT("compute_up_to_date_with_warnings");
	default:
		return TEXT("unknown");
	}
}

FString FCortexNiagaraValue::EventSeverityName(const uint8 Severity)
{
	switch (static_cast<ENiagaraExt_CompileEventSeverity>(Severity))
	{
	case ENiagaraExt_CompileEventSeverity::Error:
		return TEXT("error");
	case ENiagaraExt_CompileEventSeverity::Warning:
		return TEXT("warning");
	case ENiagaraExt_CompileEventSeverity::Display:
		return TEXT("display");
	case ENiagaraExt_CompileEventSeverity::Log:
	default:
		return TEXT("log");
	}
}

FString FCortexNiagaraValue::IssueSeverityName(const uint8 Severity)
{
	switch (static_cast<ENiagaraExt_StackIssueSeverity>(Severity))
	{
	case ENiagaraExt_StackIssueSeverity::Error:
		return TEXT("error");
	case ENiagaraExt_StackIssueSeverity::Warning:
		return TEXT("warning");
	case ENiagaraExt_StackIssueSeverity::Info:
		return TEXT("info");
	default:
		return TEXT("none");
	}
}
