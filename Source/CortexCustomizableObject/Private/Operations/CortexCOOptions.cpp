#include "Operations/CortexCOOptions.h"

#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "MuCO/CustomizableObjectCompilerTypes.h"
#include "MuCO/CustomizableObjectInstance.h"
#include "MuCO/CustomizableObjectSystem.h"

namespace CortexCO
{
	namespace
	{
		constexpr int32 MaxMinDiskMips = 16;
		constexpr int64 MaxEmbeddedBytes = 1LL << 30;
		constexpr int32 MaxPrefixLength = 32;

		FCortexCommandResult BadValue(const FString& Message)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, Message);
		}

		bool ReadIntegerInRange(
			const TSharedPtr<FJsonValue>& Value,
			const TCHAR* Name,
			int64 Min,
			int64 Max,
			int64& OutValue,
			FCortexCommandResult& OutError)
		{
			double Number = 0.0;
			if (!Value.IsValid() || Value->Type != EJson::Number || !Value->TryGetNumber(Number)
				|| FMath::FloorToDouble(Number) != Number || Number < static_cast<double>(Min) || Number > static_cast<double>(Max))
			{
				OutError = BadValue(FString::Printf(TEXT("options.%s must be an integer between %lld and %lld"), Name, Min, Max));
				return false;
			}
			OutValue = static_cast<int64>(Number);
			return true;
		}

		FString TextureCompressionToString(ECustomizableObjectTextureCompression Compression)
		{
			switch (Compression)
			{
			case ECustomizableObjectTextureCompression::None:
				return TEXT("none");
			case ECustomizableObjectTextureCompression::Fast:
				return TEXT("fast");
			case ECustomizableObjectTextureCompression::HighQuality:
				return TEXT("high_quality");
			default:
				return TEXT("unknown");
			}
		}

		bool IsValidPrefix(const FString& Prefix)
		{
			if (Prefix.IsEmpty() || Prefix.Len() > MaxPrefixLength)
			{
				return false;
			}
			for (const TCHAR Char : Prefix)
			{
				if (!FChar::IsAlnum(Char) || Char > 127)
				{
					if (Char != TEXT('_'))
					{
						return false;
					}
				}
			}
			return true;
		}

		struct FPrefixSlot
		{
			const TCHAR* Key;
			FString FBakingConfiguration::* Member;
		};

		const TArray<FPrefixSlot>& PrefixSlots()
		{
			static const TArray<FPrefixSlot> Slots = {
				{ TEXT("skeletal_mesh"), &FBakingConfiguration::SkeletalMeshAssetPrefix },
				{ TEXT("skeleton"), &FBakingConfiguration::SkeletonAssetPrefix },
				{ TEXT("physics_asset"), &FBakingConfiguration::PhysicsAssetPrefix },
				{ TEXT("texture"), &FBakingConfiguration::TextureAssetPrefix },
				{ TEXT("material"), &FBakingConfiguration::MaterialAssetPrefix },
				{ TEXT("material_instance"), &FBakingConfiguration::MaterialInstanceAssetPrefix },
				{ TEXT("material_dynamic_instance"), &FBakingConfiguration::MaterialDynamicInstanceAssetPrefix },
				{ TEXT("material_constant_instance"), &FBakingConfiguration::MaterialConstantInstanceAssetPrefix },
			};
			return Slots;
		}
	}

	bool ParseCompileOptions(const TSharedPtr<FJsonObject>& Params, FCompileOverrides& OutOverrides, FCortexCommandResult& OutError)
	{
		OutOverrides = FCompileOverrides();
		if (!Params.IsValid() || !Params->HasField(TEXT("options")))
		{
			return true;
		}
		const TSharedPtr<FJsonObject>* Options = nullptr;
		if (!Params->TryGetObjectField(TEXT("options"), Options) || Options == nullptr || !Options->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("options must be an object"));
			return false;
		}

		for (const auto& Pair : (*Options)->Values)
		{
			const FString Key = CortexEngineCompat::JsonKeyToString(Pair.Key);
			int64 Number = 0;
			if (Key == TEXT("optimization_level"))
			{
				if (!ReadIntegerInRange(Pair.Value, *Key, 0, UE_MUTABLE_MAX_OPTIMIZATION, Number, OutError))
				{
					return false;
				}
				OutOverrides.OptimizationLevel = static_cast<int32>(Number);
			}
			else if (Key == TEXT("texture_compression"))
			{
				FString Name;
				if (!Pair.Value.IsValid() || Pair.Value->Type != EJson::String || !Pair.Value->TryGetString(Name))
				{
					OutError = BadValue(TEXT("options.texture_compression must be \"none\", \"fast\" or \"high_quality\""));
					return false;
				}
				if (Name == TEXT("none"))
				{
					OutOverrides.TextureCompression = static_cast<uint8>(ECustomizableObjectTextureCompression::None);
				}
				else if (Name == TEXT("fast"))
				{
					OutOverrides.TextureCompression = static_cast<uint8>(ECustomizableObjectTextureCompression::Fast);
				}
				else if (Name == TEXT("high_quality"))
				{
					OutOverrides.TextureCompression = static_cast<uint8>(ECustomizableObjectTextureCompression::HighQuality);
				}
				else
				{
					OutError = BadValue(TEXT("options.texture_compression must be \"none\", \"fast\" or \"high_quality\""));
					return false;
				}
			}
			else if (Key == TEXT("embedded_data_bytes_limit"))
			{
				if (!ReadIntegerInRange(Pair.Value, *Key, 0, MaxEmbeddedBytes, Number, OutError))
				{
					return false;
				}
				OutOverrides.EmbeddedDataBytesLimit = Number;
			}
			else if (Key == TEXT("min_disk_mips"))
			{
				if (!ReadIntegerInRange(Pair.Value, *Key, 0, MaxMinDiskMips, Number, OutError))
				{
					return false;
				}
				OutOverrides.MinDiskMips = static_cast<int32>(Number);
			}
			else if (Key == TEXT("gather_references"))
			{
				bool bValue = false;
				if (!Pair.Value.IsValid() || Pair.Value->Type != EJson::Boolean || !Pair.Value->TryGetBool(bValue))
				{
					OutError = BadValue(TEXT("options.gather_references must be a boolean"));
					return false;
				}
				OutOverrides.GatherReferences = bValue;
			}
			else
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("Unknown compile option '%s'; supported: optimization_level, texture_compression, embedded_data_bytes_limit, min_disk_mips, gather_references"), *Key));
				return false;
			}
		}
		return true;
	}

	void ApplyCompileOverrides(FCompilationOptions& InOutOptions, const FCompileOverrides& Overrides)
	{
		if (Overrides.OptimizationLevel)
		{
			InOutOptions.OptimizationLevel = *Overrides.OptimizationLevel;
		}
		if (Overrides.TextureCompression)
		{
			InOutOptions.TextureCompression = static_cast<ECustomizableObjectTextureCompression>(*Overrides.TextureCompression);
		}
		if (Overrides.EmbeddedDataBytesLimit)
		{
			InOutOptions.EmbeddedDataBytesLimit = static_cast<uint64>(*Overrides.EmbeddedDataBytesLimit);
		}
		if (Overrides.MinDiskMips)
		{
			InOutOptions.MinDiskMips = *Overrides.MinDiskMips;
		}
		if (Overrides.GatherReferences)
		{
			InOutOptions.bGatherReferences = *Overrides.GatherReferences;
		}
	}

	TSharedPtr<FJsonObject> CompileOptionsToJson(const FCompilationOptions& Options)
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetNumberField(TEXT("optimization_level"), Options.OptimizationLevel);
		Json->SetStringField(TEXT("texture_compression"), TextureCompressionToString(Options.TextureCompression));
		Json->SetNumberField(TEXT("embedded_data_bytes_limit"), static_cast<double>(Options.EmbeddedDataBytesLimit));
		Json->SetNumberField(TEXT("min_disk_mips"), Options.MinDiskMips);
		Json->SetBoolField(TEXT("gather_references"), Options.bGatherReferences);
		return Json;
	}

	bool ParseBakeOptions(const TSharedPtr<FJsonObject>& Params, FBakingConfiguration& InOutConfig, FCortexCommandResult& OutError)
	{
		if (!Params.IsValid() || !Params->HasField(TEXT("options")))
		{
			return true;
		}
		const TSharedPtr<FJsonObject>* Options = nullptr;
		if (!Params->TryGetObjectField(TEXT("options"), Options) || Options == nullptr || !Options->IsValid())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("options must be an object"));
			return false;
		}

		for (const auto& Pair : (*Options)->Values)
		{
			const FString Key = CortexEngineCompat::JsonKeyToString(Pair.Key);
			if (Key == TEXT("generate_constant_material_instances") || Key == TEXT("replace_restricted_characters"))
			{
				bool bValue = false;
				if (!Pair.Value.IsValid() || Pair.Value->Type != EJson::Boolean || !Pair.Value->TryGetBool(bValue))
				{
					OutError = BadValue(FString::Printf(TEXT("options.%s must be a boolean"), *Key));
					return false;
				}
				if (Key == TEXT("generate_constant_material_instances"))
				{
					InOutConfig.bGenerateConstantMaterialInstancesOnBake = bValue;
				}
				else
				{
					InOutConfig.bReplaceRestrictedCharacters = bValue;
				}
			}
			else if (Key == TEXT("prefixes"))
			{
				const TSharedPtr<FJsonObject>* Prefixes = nullptr;
				if (!Pair.Value.IsValid() || Pair.Value->Type != EJson::Object || !Pair.Value->TryGetObject(Prefixes)
					|| Prefixes == nullptr || !Prefixes->IsValid())
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("options.prefixes must be an object"));
					return false;
				}
				for (const auto& PrefixPair : (*Prefixes)->Values)
				{
					const FString PrefixKey = CortexEngineCompat::JsonKeyToString(PrefixPair.Key);
					const FPrefixSlot* Slot = PrefixSlots().FindByPredicate([&PrefixKey](const FPrefixSlot& Candidate)
					{
						return PrefixKey == Candidate.Key;
					});
					if (Slot == nullptr)
					{
						OutError = FCortexCommandRouter::Error(
							CortexErrorCodes::InvalidField,
							FString::Printf(TEXT("Unknown bake prefix '%s'"), *PrefixKey));
						return false;
					}
					FString Prefix;
					if (!PrefixPair.Value.IsValid() || PrefixPair.Value->Type != EJson::String || !PrefixPair.Value->TryGetString(Prefix)
						|| !IsValidPrefix(Prefix))
					{
						OutError = BadValue(FString::Printf(
							TEXT("options.prefixes.%s must be 1-%d characters of [A-Za-z0-9_]"), *PrefixKey, MaxPrefixLength));
						return false;
					}
					InOutConfig.*(Slot->Member) = Prefix;
				}
			}
			else
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("Unknown bake option '%s'; supported: generate_constant_material_instances, replace_restricted_characters, prefixes"), *Key));
				return false;
			}
		}
		return true;
	}

	TSharedPtr<FJsonObject> BakeOptionsToJson(const FBakingConfiguration& Config)
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetBoolField(TEXT("generate_constant_material_instances"), Config.bGenerateConstantMaterialInstancesOnBake);
		Json->SetBoolField(TEXT("replace_restricted_characters"), Config.bReplaceRestrictedCharacters);
		TSharedPtr<FJsonObject> Prefixes = MakeShared<FJsonObject>();
		for (const FPrefixSlot& Slot : PrefixSlots())
		{
			Prefixes->SetStringField(Slot.Key, Config.*(Slot.Member));
		}
		Json->SetObjectField(TEXT("prefixes"), Prefixes);
		return Json;
	}

	bool CompileOptionsJsonEqual(const TSharedPtr<FJsonObject>& A, const TSharedPtr<FJsonObject>& B)
	{
		if (!A.IsValid() || !B.IsValid())
		{
			return A.IsValid() == B.IsValid();
		}
		return FJsonValue::CompareEqual(FJsonValueObject(A), FJsonValueObject(B));
	}
}
