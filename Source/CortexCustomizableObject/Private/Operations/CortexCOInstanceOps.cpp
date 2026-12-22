#include "Operations/CortexCOInstanceOps.h"

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexEngineCompat.h"
#include "CortexTypes.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "MuCO/CustomizableObject.h"
#include "MuCO/CustomizableObjectInstance.h"
#include "MuCO/CustomizableObjectInstanceDescriptor.h"
#include "MuCO/CustomizableObjectInstancePrivate.h"
#include "MuCO/CustomizableObjectParameterTypeDefinitions.h"
#include "MuCO/CustomizableObjectPrivate.h"
#include "MuCO/CustomizableObjectSystem.h"
#include "MuCO/CustomizableObjectSystemPrivate.h"
#include "MuCO/DescriptorHash.h"
#include "MuCO/ICustomizableObjectEditorModule.h"
#include "Operations/CortexCOAsset.h"
#include "Operations/CortexCOEngineCompat.h"
#include "Operations/CortexCOJobs.h"
#include "Operations/CortexCOParameterJson.h"
#include "Operations/CortexCOPropertyPath.h"
#include "Operations/CortexCOStructCodec.h"
#include "UObject/UnrealType.h"

namespace CortexCO
{
	namespace
	{
		struct FRejectedAttempts
		{
			TMap<TWeakObjectPtr<UCustomizableObjectInstance>, TMap<FString, TSharedPtr<FJsonObject>>> ByInstance;

			void Record(UCustomizableObjectInstance* Instance, const FString& Name, const TSharedPtr<FJsonObject>& Row)
			{
				if (Instance == nullptr || !Row.IsValid())
				{
					return;
				}
				Prune();
				TMap<FString, TSharedPtr<FJsonObject>>& Rows = ByInstance.FindOrAdd(Instance);
				if (Rows.Num() >= 50 && !Rows.Contains(Name))
				{
					return;
				}
				Rows.Add(Name, Row);
			}

			void Clear(UCustomizableObjectInstance* Instance, const FString& Name)
			{
				if (TMap<FString, TSharedPtr<FJsonObject>>* Rows = ByInstance.Find(Instance))
				{
					Rows->Remove(Name);
					if (Rows->Num() == 0)
					{
						ByInstance.Remove(Instance);
					}
				}
			}

			void Consume(UCustomizableObjectInstance* Instance, TArray<TSharedPtr<FJsonValue>>& OutRows)
			{
				if (Instance == nullptr)
				{
					return;
				}
				if (TMap<FString, TSharedPtr<FJsonObject>>* Rows = ByInstance.Find(Instance))
				{
					for (const TPair<FString, TSharedPtr<FJsonObject>>& Entry : *Rows)
					{
						if (Entry.Value.IsValid())
						{
							OutRows.Add(MakeShared<FJsonValueObject>(Entry.Value));
						}
					}
					ByInstance.Remove(Instance);
				}
				Prune();
			}

			void ClearAll()
			{
				ByInstance.Reset();
			}

		private:
			void Prune()
			{
				for (auto It = ByInstance.CreateIterator(); It; ++It)
				{
					if (!It.Key().IsValid())
					{
						It.RemoveCurrent();
					}
				}
			}
		};

		FRejectedAttempts GRejectedAttempts;

		struct FParamValidation
		{
			bool bValid = false;
			FString ErrorCode;
			FString Reason;
			FString Message;
			FString TypeString;
			EMutableParameterType Type = EMutableParameterType::None;
			TArray<FString> Allowed;
			FString Expected;
			bool BoolValue = false;
			double NumberValue = 0.0;
			FString StringValue;
			FLinearColor ColorValue = FLinearColor::White;
			UObject* AssetValue = nullptr;
			FTransform TransformValue = FTransform::Identity;
			FCustomizableObjectProjector ProjectorValue;
			FInstancedStruct StructValue;
		};

		bool InstanceReadOptionalBool(
			const TSharedPtr<FJsonObject>& Params,
			const TCHAR* Name,
			bool Default,
			bool& OutValue,
			FString& OutError)
		{
			OutValue = Default;
			if (!Params.IsValid() || !Params->HasField(Name))
			{
				return true;
			}
			if (!Params->TryGetBoolField(Name, OutValue))
			{
				OutError = FString::Printf(TEXT("%s must be a boolean"), Name);
				return false;
			}
			return true;
		}

		bool InstanceReadOptionalInt(
			const TSharedPtr<FJsonObject>& Params,
			const TCHAR* Name,
			int32 Default,
			int32 MinValue,
			int32 MaxValue,
			int32& OutValue,
			FString& OutError)
		{
			OutValue = Default;
			if (!Params.IsValid() || !Params->HasField(Name))
			{
				return true;
			}
			double Number = 0.0;
			if (!Params->TryGetNumberField(Name, Number) || FMath::FloorToDouble(Number) != Number)
			{
				OutError = FString::Printf(TEXT("%s must be an integer"), Name);
				return false;
			}
			if (Number < MinValue || Number > MaxValue)
			{
				OutError = FString::Printf(TEXT("%s must be between %d and %d"), Name, MinValue, MaxValue);
				return false;
			}
			OutValue = static_cast<int32>(Number);
			return true;
		}

		FString ParameterTypeToString(EMutableParameterType Type)
		{
			switch (Type)
			{
			case EMutableParameterType::Bool:
				return TEXT("bool");
			case EnumParameterType:
				return TEXT("enum");
			case EMutableParameterType::Float:
				return TEXT("float");
			case EMutableParameterType::Color:
				return TEXT("color");
			case EMutableParameterType::Transform:
				return TEXT("transform");
			case EMutableParameterType::Projector:
				return TEXT("projector");
			case EMutableParameterType::Texture:
				return TEXT("texture");
			case EMutableParameterType::SkeletalMesh:
				return TEXT("skeletal_mesh");
			case EMutableParameterType::Material:
				return TEXT("material");
			case EMutableParameterType::InstancedStruct:
				return TEXT("instanced_struct");
			default:
				return TEXT("unknown");
			}
		}

		UClass* ParameterAssetClass(EMutableParameterType Type)
		{
			switch (Type)
			{
			case EMutableParameterType::Texture:
				return UTexture::StaticClass();
			case EMutableParameterType::SkeletalMesh:
				return USkeletalMesh::StaticClass();
			case EMutableParameterType::Material:
				return UMaterialInterface::StaticClass();
			default:
				return nullptr;
			}
		}

		void GetEnumOptions(UCustomizableObject* Object, const FString& Name, TArray<FString>& OutOptions)
		{
			OutOptions.Reset();
			if (Object == nullptr)
			{
				return;
			}
			const int32 Num = Object->GetEnumParameterNumValues(Name);
			OutOptions.Reserve(Num);
			for (int32 Index = 0; Index < Num; ++Index)
			{
				OutOptions.Add(Object->GetEnumParameterValue(Name, Index));
			}
		}

		TSharedPtr<FJsonValue> MakeObjectPathJson(UObject* Object)
		{
			if (Object == nullptr)
			{
				return MakeShared<FJsonValueNull>();
			}
			return MakeShared<FJsonValueString>(Object->GetPathName());
		}

		TSharedPtr<FJsonValue> MakeLinearColorJson(const FLinearColor& Color)
		{
			TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetNumberField(TEXT("r"), Color.R);
			Obj->SetNumberField(TEXT("g"), Color.G);
			Obj->SetNumberField(TEXT("b"), Color.B);
			Obj->SetNumberField(TEXT("a"), Color.A);
			return MakeShared<FJsonValueObject>(Obj);
		}

		TSharedPtr<FJsonValue> MakeTransformJson(const FTransform& Transform)
		{
			const FVector Location = Transform.GetLocation();
			const FRotator Rotation = Transform.Rotator();
			const FVector Scale = Transform.GetScale3D();
			TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
			TArray<TSharedPtr<FJsonValue>> Loc = {
				MakeShared<FJsonValueNumber>(Location.X),
				MakeShared<FJsonValueNumber>(Location.Y),
				MakeShared<FJsonValueNumber>(Location.Z)
			};
			TArray<TSharedPtr<FJsonValue>> Rot = {
				MakeShared<FJsonValueNumber>(Rotation.Pitch),
				MakeShared<FJsonValueNumber>(Rotation.Yaw),
				MakeShared<FJsonValueNumber>(Rotation.Roll)
			};
			TArray<TSharedPtr<FJsonValue>> ScaleArr = {
				MakeShared<FJsonValueNumber>(Scale.X),
				MakeShared<FJsonValueNumber>(Scale.Y),
				MakeShared<FJsonValueNumber>(Scale.Z)
			};
			Obj->SetArrayField(TEXT("location"), Loc);
			Obj->SetArrayField(TEXT("rotation"), Rot);
			Obj->SetArrayField(TEXT("scale"), ScaleArr);
			return MakeShared<FJsonValueObject>(Obj);
		}

		TSharedPtr<FJsonValue> MakeProjectorJson(const FCustomizableObjectProjector& Projector)
		{
			TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
			auto VecJson = [](const FVector3f& V)
			{
				TArray<TSharedPtr<FJsonValue>> Arr;
				Arr.Add(MakeShared<FJsonValueNumber>(V.X));
				Arr.Add(MakeShared<FJsonValueNumber>(V.Y));
				Arr.Add(MakeShared<FJsonValueNumber>(V.Z));
				return Arr;
			};
			Obj->SetArrayField(TEXT("position"), VecJson(Projector.Position));
			Obj->SetArrayField(TEXT("direction"), VecJson(Projector.Direction));
			Obj->SetArrayField(TEXT("up"), VecJson(Projector.Up));
			Obj->SetArrayField(TEXT("scale"), VecJson(Projector.Scale));
			Obj->SetNumberField(TEXT("angle"), Projector.Angle);
			const UEnum* TypeEnum = StaticEnum<ECustomizableObjectProjectorType>();
			Obj->SetStringField(TEXT("type"), TypeEnum != nullptr
				? TypeEnum->GetNameStringByValue(static_cast<int64>(Projector.ProjectionType))
				: FString());
			return MakeShared<FJsonValueObject>(Obj);
		}

		bool ReadParameterJsonFromInstance(
			UCustomizableObjectInstance* Instance,
			UCustomizableObject* Object,
			const FString& Name,
			EMutableParameterType Type,
			TSharedPtr<FJsonValue>& OutValue)
		{
			OutValue.Reset();
			if (Instance == nullptr)
			{
				return false;
			}
			switch (Type)
			{
			case EMutableParameterType::Bool:
				OutValue = MakeShared<FJsonValueBoolean>(Instance->GetBoolParameterSelectedOption(Name));
				return true;
			case EnumParameterType:
				OutValue = MakeShared<FJsonValueString>(Instance->GetEnumParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::Float:
				OutValue = MakeShared<FJsonValueNumber>(Instance->GetFloatParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::Color:
				OutValue = MakeLinearColorJson(Instance->GetColorParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::Transform:
				OutValue = MakeTransformJson(Instance->GetTransformParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::Projector:
				OutValue = MakeProjectorJson(Instance->GetProjectorParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::Texture:
				OutValue = MakeObjectPathJson(Instance->GetTextureParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::SkeletalMesh:
				OutValue = MakeObjectPathJson(Instance->GetSkeletalMeshParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::Material:
				OutValue = MakeObjectPathJson(Instance->GetMaterialParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::InstancedStruct:
			{
				const FInstancedStruct Value = Instance->GetExternalTypeParameterSelectedOption(Name);
				return InstancedStructToJson(Value, OutValue);
			}
			default:
				(void)Object;
				return false;
			}
		}

		bool ReadParameterJsonFromDescriptor(
			const FCustomizableObjectInstanceDescriptor& Descriptor,
			UCustomizableObject* Object,
			const FString& Name,
			EMutableParameterType Type,
			TSharedPtr<FJsonValue>& OutValue)
		{
			OutValue.Reset();
			switch (Type)
			{
			case EMutableParameterType::Bool:
				OutValue = MakeShared<FJsonValueBoolean>(Descriptor.GetBoolParameterSelectedOption(Name));
				return true;
			case EnumParameterType:
				OutValue = MakeShared<FJsonValueString>(Descriptor.GetIntParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::Float:
				OutValue = MakeShared<FJsonValueNumber>(Descriptor.GetFloatParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::Color:
			{
				const FVector4f Vector = Descriptor.GetVectorParameterSelectedOption(Name);
				OutValue = MakeLinearColorJson(FLinearColor(Vector.X, Vector.Y, Vector.Z, Vector.W));
				return true;
			}
			case EMutableParameterType::Transform:
				OutValue = MakeTransformJson(Descriptor.GetTransformParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::Projector:
				OutValue = MakeProjectorJson(Descriptor.GetProjectorParameterSelectedOption(Name));
				return true;
			case EMutableParameterType::Texture:
				OutValue = MakeObjectPathJson(Descriptor.GetTextureParameterSelectedOption(Name, -1));
				return true;
			case EMutableParameterType::SkeletalMesh:
				OutValue = MakeObjectPathJson(Descriptor.GetSkeletalMeshParameterSelectedOption(Name, -1));
				return true;
			case EMutableParameterType::Material:
				OutValue = MakeObjectPathJson(Descriptor.GetMaterialParameterSelectedOption(Name, -1));
				return true;
			case EMutableParameterType::InstancedStruct:
				return InstancedStructToJson(Descriptor.GetExternalTypeParameterSelectedOption(Name, -1), OutValue);
			default:
				(void)Object;
				return false;
			}
		}

		TSharedPtr<FJsonValue> MakeDefaultValueJson(UCustomizableObject* Object, const FString& Name, EMutableParameterType Type)
		{
			if (Object == nullptr)
			{
				return nullptr;
			}
			switch (Type)
			{
			case EMutableParameterType::Bool:
				return MakeShared<FJsonValueBoolean>(Object->GetBoolParameterDefaultValue(Name));
			case EnumParameterType:
			{
				const int32 DefaultIndex = Object->GetEnumParameterDefaultValue(Name);
				const int32 ParamIndex = Object->GetPrivate() != nullptr ? Object->GetPrivate()->FindParameter(Name) : INDEX_NONE;
				const FString OptionName = ParamIndex != INDEX_NONE
					? Object->GetPrivate()->FindIntParameterValueName(ParamIndex, DefaultIndex)
					: FString();
				return MakeShared<FJsonValueString>(OptionName);
			}
			case EMutableParameterType::Float:
				return MakeShared<FJsonValueNumber>(Object->GetFloatParameterDefaultValue(Name));
			case EMutableParameterType::Color:
				return MakeLinearColorJson(Object->GetColorParameterDefaultValue(Name));
			case EMutableParameterType::Transform:
				return MakeTransformJson(Object->GetTransformParameterDefaultValue(Name));
			case EMutableParameterType::Projector:
				return MakeProjectorJson(Object->GetProjectorParameterDefaultValue(Name));
			case EMutableParameterType::Texture:
				return MakeObjectPathJson(Object->GetTextureParameterDefaultValue(Name));
			case EMutableParameterType::SkeletalMesh:
				return MakeObjectPathJson(Object->GetSkeletalMeshParameterDefaultValue(Name));
			case EMutableParameterType::Material:
				return MakeObjectPathJson(Object->GetMaterialParameterDefaultValue(Name));
			case EMutableParameterType::InstancedStruct:
			{
				TSharedPtr<FJsonValue> Json;
				return InstancedStructToJson(Object->GetExternalTypeParameterDefaultValue(Name), Json) ? Json : nullptr;
			}
			default:
				return nullptr;
			}
		}

		bool TryGetNumberMember(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Name, double& OutNumber)
		{
			if (!Obj.IsValid())
			{
				return false;
			}
			const TSharedPtr<FJsonValue> Value = Obj->TryGetField(Name);
			if (!Value.IsValid() || Value->Type != EJson::Number)
			{
				return false;
			}
			return Value->TryGetNumber(OutNumber);
		}

		FParamValidation ValidateParameterValue(
			UCustomizableObjectInstance* Instance,
			UCustomizableObject* Object,
			const FString& Name,
			const TSharedPtr<FJsonValue>& JsonValue,
			bool bForWrite)
		{
			FParamValidation Result;
			Result.ErrorCode = CortexErrorCodes::InvalidValue;

			if (Object == nullptr)
			{
				Result.ErrorCode = CortexErrorCodes::InvalidOperation;
				Result.Reason = TEXT("invalid_operation");
				Result.Message = TEXT("Instance has no CustomizableObject");
				return Result;
			}
			if (!Object->IsCompiled())
			{
				Result.ErrorCode = CortexCustomizableObjectErrorCodes::ObjectNotCompiled;
				Result.Reason = TEXT("object_not_compiled");
				Result.Message = TEXT("CustomizableObject is not compiled; run compile and get_job first");
				return Result;
			}
			if (!Object->ContainsParameter(Name))
			{
				Result.ErrorCode = CortexErrorCodes::ParameterNotFound;
				Result.Reason = TEXT("unknown_parameter");
				Result.Message = FString::Printf(TEXT("Parameter '%s' was not found"), *Name);
				return Result;
			}

			const EMutableParameterType Type = Object->GetParameterTypeByName(Name);
			Result.Type = Type;
			Result.TypeString = ParameterTypeToString(Type);

			if (bForWrite && IsParameterMultidimensional(*Object, Name))
			{
				Result.ErrorCode = CortexErrorCodes::UnsupportedOperation;
				Result.Reason = TEXT("unsupported_type");
				Result.Message = TEXT("Multidimensional parameter writes are not supported");
				return Result;
			}

			if (!bForWrite
				&& (Type == EMutableParameterType::Transform || Type == EMutableParameterType::Projector
					|| Type == EMutableParameterType::InstancedStruct))
			{
				const bool bReadable = Instance != nullptr
					&& [&]()
					{
						TSharedPtr<FJsonValue> Temp;
						return ReadParameterJsonFromInstance(Instance, Object, Name, Type, Temp);
					}();
				Result.bValid = bReadable || Type == EMutableParameterType::InstancedStruct;
				if (!Result.bValid)
				{
					Result.ErrorCode = CortexErrorCodes::InvalidValue;
					Result.Reason = TEXT("type_mismatch");
					Result.Message = TEXT("Stored parameter value could not be read");
				}
				return Result;
			}

			if (!JsonValue.IsValid())
			{
				Result.ErrorCode = CortexErrorCodes::InvalidValue;
				Result.Reason = TEXT("type_mismatch");
				Result.Message = TEXT("Parameter value is missing");
				return Result;
			}

			switch (Type)
			{
			case EMutableParameterType::Bool:
			{
				if (JsonValue->Type != EJson::Boolean || !JsonValue->TryGetBool(Result.BoolValue))
				{
					Result.ErrorCode = CortexErrorCodes::InvalidValue;
					Result.Reason = TEXT("type_mismatch");
					Result.Expected = TEXT("boolean");
					Result.Message = TEXT("Value must be a boolean");
					return Result;
				}
				Result.bValid = true;
				return Result;
			}
			case EnumParameterType:
			{
				if (JsonValue->Type != EJson::String || !JsonValue->TryGetString(Result.StringValue))
				{
					Result.ErrorCode = CortexErrorCodes::InvalidValue;
					Result.Reason = TEXT("type_mismatch");
					Result.Expected = TEXT("string option name");
					Result.Message = TEXT("Enum value must be an option name string");
					return Result;
				}
				GetEnumOptions(Object, Name, Result.Allowed);
				// UCustomizableObject::ContainsEnumParameterValue returns MinValueIndex when the
				// value is missing, which is 0 (not INDEX_NONE) for ordinary enums. Check the
				// option table directly instead.
				bool bOptionValid = false;
				for (const FString& Option : Result.Allowed)
				{
					if (Option.Equals(Result.StringValue, ESearchCase::IgnoreCase))
					{
						bOptionValid = true;
						break;
					}
				}
				if (!bOptionValid)
				{
					Result.ErrorCode = CortexCustomizableObjectErrorCodes::InvalidOption;
					Result.Reason = TEXT("invalid_option");
					Result.Message = FString::Printf(TEXT("'%s' is not a valid option for parameter '%s'"), *Result.StringValue, *Name);
					return Result;
				}
				Result.bValid = true;
				return Result;
			}
			case EMutableParameterType::Float:
			{
				if (JsonValue->Type != EJson::Number || !JsonValue->TryGetNumber(Result.NumberValue)
					|| !FMath::IsFinite(Result.NumberValue))
				{
					Result.ErrorCode = CortexErrorCodes::InvalidValue;
					Result.Reason = TEXT("type_mismatch");
					Result.Expected = TEXT("number");
					Result.Message = TEXT("Value must be a finite number");
					return Result;
				}
				Result.bValid = true;
				return Result;
			}
			case EMutableParameterType::Color:
			{
				const TSharedPtr<FJsonObject>* Obj = nullptr;
				double R = 0.0;
				double G = 0.0;
				double B = 0.0;
				double A = 1.0;
				if (JsonValue->Type != EJson::Object || !JsonValue->TryGetObject(Obj) || Obj == nullptr || !Obj->IsValid()
					|| !TryGetNumberMember(*Obj, TEXT("r"), R)
					|| !TryGetNumberMember(*Obj, TEXT("g"), G)
					|| !TryGetNumberMember(*Obj, TEXT("b"), B)
					|| ((*Obj)->HasField(TEXT("a")) && !TryGetNumberMember(*Obj, TEXT("a"), A)))
				{
					Result.ErrorCode = CortexErrorCodes::InvalidValue;
					Result.Reason = TEXT("type_mismatch");
					Result.Expected = TEXT("object {r,g,b,a}");
					Result.Message = TEXT("Color value must be an object with r, g, b and optional a numbers");
					return Result;
				}
				Result.ColorValue = FLinearColor(R, G, B, A);
				Result.bValid = true;
				return Result;
			}
			case EMutableParameterType::Transform:
			{
				Result.Expected = TEXT("object {location:[x,y,z], rotation:[pitch,yaw,roll], scale:[x,y,z]}");
				if (!TryParseTransformJson(JsonValue, Result.TransformValue))
				{
					Result.ErrorCode = CortexErrorCodes::InvalidValue;
					Result.Reason = TEXT("type_mismatch");
					Result.Message = TEXT("Transform value must be an object with location, rotation and scale, each an array of three finite numbers");
					return Result;
				}
				Result.bValid = true;
				return Result;
			}
			case EMutableParameterType::Projector:
			{
				Result.Expected = TEXT("object {position, direction, up, scale: [x,y,z], angle: number, type?: string}");
				bool bTypeMismatch = false;
				const ECustomizableObjectProjectorType StoredType = Instance != nullptr
					? Instance->GetProjectorParameterSelectedOption(Name).ProjectionType
					: ECustomizableObjectProjectorType::Planar;
				if (!TryParseProjectorJson(JsonValue, StoredType, Result.ProjectorValue, bTypeMismatch))
				{
					Result.ErrorCode = CortexErrorCodes::InvalidValue;
					Result.Reason = TEXT("type_mismatch");
					Result.Message = TEXT("Projector value must be an object with position, direction, up and scale (arrays of three finite numbers), a finite angle and an optional known type");
					return Result;
				}
				if (bTypeMismatch)
				{
					Result.ErrorCode = CortexErrorCodes::InvalidValue;
					Result.Reason = TEXT("type_immutable");
					Result.Message = TEXT("The projection type of a compiled projector parameter cannot be changed; edit the Projector Parameter node and recompile");
					return Result;
				}
				Result.bValid = true;
				return Result;
			}
			case EMutableParameterType::InstancedStruct:
			{
				// The struct type is fixed by the parameter's default; omitted fields keep the stored values.
				const FInstancedStruct Default = Object->GetExternalTypeParameterDefaultValue(Name);
				FInstancedStruct Seed = Instance != nullptr ? Instance->GetExternalTypeParameterSelectedOption(Name) : FInstancedStruct();
				if (!Seed.IsValid() || Seed.GetScriptStruct() != Default.GetScriptStruct())
				{
					Seed = Default;
				}
				Result.Expected = Default.GetScriptStruct() != nullptr
					? FString::Printf(TEXT("JSON object of %s fields"), *Default.GetScriptStruct()->GetPathName())
					: FString(TEXT("JSON object"));
				FString ParseReason;
				if (!ParseInstancedStructJson(Seed, JsonValue, Result.StructValue, ParseReason))
				{
					Result.ErrorCode = CortexErrorCodes::InvalidValue;
					Result.Reason = TEXT("type_mismatch");
					Result.Message = ParseReason;
					return Result;
				}
				Result.bValid = true;
				return Result;
			}
			case EMutableParameterType::Texture:
			case EMutableParameterType::SkeletalMesh:
			case EMutableParameterType::Material:
			{
				UClass* ExpectedClass = ParameterAssetClass(Type);
				Result.Expected = ExpectedClass != nullptr ? ExpectedClass->GetPathName() : FString();
				if (JsonValue->IsNull())
				{
					Result.AssetValue = nullptr;
					Result.bValid = true;
					return Result;
				}
				FString Path;
				if (JsonValue->Type != EJson::String || !JsonValue->TryGetString(Path))
				{
					Result.ErrorCode = CortexErrorCodes::InvalidValue;
					Result.Reason = TEXT("type_mismatch");
					Result.Message = TEXT("Asset parameter value must be an object path string or null");
					return Result;
				}
				UObject* Resolved = nullptr;
				FString RefCode;
				FString RefError;
				if (!ResolveObjectReferencePath(Path, ExpectedClass, Resolved, RefCode, RefError))
				{
					Result.ErrorCode = RefCode;
					Result.Reason = RefCode == CortexErrorCodes::AssetNotFound ? TEXT("asset_not_found") : TEXT("type_mismatch");
					Result.Message = RefError;
					return Result;
				}
				Result.AssetValue = Resolved;
				Result.bValid = true;
				return Result;
			}
			default:
				Result.ErrorCode = CortexErrorCodes::UnsupportedOperation;
				Result.Reason = TEXT("unsupported_type");
				Result.Message = TEXT("Parameter type is not supported");
				return Result;
			}
		}

		void ApplyValidatedToInstance(UCustomizableObjectInstance* Instance, const FString& Name, const FParamValidation& Validation)
		{
			if (Instance == nullptr || !Validation.bValid)
			{
				return;
			}
			switch (Validation.Type)
			{
			case EMutableParameterType::Bool:
				Instance->SetBoolParameterSelectedOption(Name, Validation.BoolValue);
				break;
			case EnumParameterType:
				Instance->SetEnumParameterSelectedOption(Name, Validation.StringValue);
				break;
			case EMutableParameterType::Float:
				Instance->SetFloatParameterSelectedOption(Name, static_cast<float>(Validation.NumberValue));
				break;
			case EMutableParameterType::Color:
				Instance->SetColorParameterSelectedOption(Name, Validation.ColorValue);
				break;
			case EMutableParameterType::Transform:
				Instance->SetTransformParameterSelectedOption(Name, Validation.TransformValue);
				break;
			case EMutableParameterType::Projector:
				Instance->SetProjectorParameterSelectedOption(Name, Validation.ProjectorValue);
				break;
			case EMutableParameterType::InstancedStruct:
				Instance->SetExternalTypeParameterSelectedOption(Name, Validation.StructValue);
				break;
			case EMutableParameterType::Texture:
				Instance->SetTextureParameterSelectedOption(Name, Cast<UTexture>(Validation.AssetValue));
				break;
			case EMutableParameterType::SkeletalMesh:
				Instance->SetSkeletalMeshParameterSelectedOption(Name, Cast<USkeletalMesh>(Validation.AssetValue));
				break;
			case EMutableParameterType::Material:
				Instance->SetMaterialParameterSelectedOption(Name, Cast<UMaterialInterface>(Validation.AssetValue));
				break;
			default:
				break;
			}
		}

		TSharedPtr<FJsonObject> MakeIgnoredRow(const FString& Name, const TSharedPtr<FJsonValue>& Value, const FParamValidation& Validation)
		{
			TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
			Row->SetStringField(TEXT("name"), Name);
			if (Value.IsValid())
			{
				Row->SetField(TEXT("value"), Value);
			}
			else
			{
				Row->SetField(TEXT("value"), MakeShared<FJsonValueNull>());
			}
			Row->SetStringField(TEXT("reason"), Validation.Reason);
			if (Validation.Allowed.Num() > 0)
			{
				TArray<TSharedPtr<FJsonValue>> AllowedValues;
				for (const FString& Option : Validation.Allowed)
				{
					AllowedValues.Add(MakeShared<FJsonValueString>(Option));
				}
				Row->SetArrayField(TEXT("allowed"), AllowedValues);
			}
			if (!Validation.Expected.IsEmpty())
			{
				Row->SetStringField(TEXT("expected"), Validation.Expected);
			}
			if (!Validation.Message.IsEmpty())
			{
				Row->SetStringField(TEXT("message"), Validation.Message);
			}
			return Row;
		}

		TArray<TSharedPtr<FJsonValue>> BuildComponentsJson(UCustomizableObjectInstance* Instance, UCustomizableObject* Object)
		{
			TArray<TSharedPtr<FJsonValue>> Components;
			if (Instance == nullptr || Object == nullptr)
			{
				return Components;
			}
			const int32 Count = Object->GetComponentCount();
			for (int32 Index = 0; Index < Count; ++Index)
			{
				const FName ComponentName = Object->GetComponentName(Index);
				USkeletalMesh* Mesh = Object->IsCompiled()
					? Instance->GetSkeletalMeshComponentSkeletalMesh(ComponentName)
					: nullptr;
				TSharedPtr<FJsonObject> Component = MakeShared<FJsonObject>();
				Component->SetStringField(TEXT("name"), ComponentName.ToString());
				if (Mesh != nullptr)
				{
					Component->SetStringField(TEXT("skeletal_mesh"), Mesh->GetPathName());
				}
				else
				{
					Component->SetField(TEXT("skeletal_mesh"), MakeShared<FJsonValueNull>());
				}
				Components.Add(MakeShared<FJsonValueObject>(Component));
			}
			return Components;
		}

		FString UpdateResultToString(EUpdateResult Result)
		{
			switch (Result)
			{
			case EUpdateResult::Success:
				return TEXT("success");
			case EUpdateResult::Warning:
				return TEXT("warning");
			case EUpdateResult::Error:
				return TEXT("error");
			case EUpdateResult::ErrorOptimized:
				return TEXT("error_optimized");
			case EUpdateResult::ErrorReplaced:
				return TEXT("error_replaced");
			case EUpdateResult::ErrorDiscarded:
				return TEXT("error_discarded");
			case EUpdateResult::Error16BitBoneIndex:
				return TEXT("error_16_bit_bone_index");
			case EUpdateResult::ErrorUncompiled:
				return TEXT("error_uncompiled");
			default:
				return TEXT("unknown");
			}
		}

		void FinalizeUpdateJob(
			const TSharedPtr<FCortexCOJob>& Job,
			const TSharedPtr<FCortexCOJobRegistry>& Registry,
			const FUpdateContext& UpdateContext)
		{
			if (!Job.IsValid() || Job->bTerminal)
			{
				return;
			}
			UCustomizableObjectInstance* Instance = Job->InstanceObject.Get();
			UCustomizableObject* Object = Instance != nullptr ? Instance->GetCustomizableObject() : nullptr;
			if (Instance == nullptr || Object == nullptr)
			{
				if (Registry.IsValid())
				{
					Registry->MarkTerminal(Job, false, TEXT("Instance or CustomizableObject is no longer valid"));
				}
				return;
			}

			const FString UpdateResult = UpdateResultToString(UpdateContext.UpdateResult);
			UCustomizableInstancePrivate* InstancePrivate = Instance->GetPrivate();
			const FDescriptorHash PostHash = InstancePrivate != nullptr
				? InstancePrivate->CommittedDescriptorHash
				: FDescriptorHash();
			const bool bPostHashValid = PostHash != FDescriptorHash();
			const bool bCommittedChanged = bPostHashValid
				&& (!Job->bPreHasCommittedHash || !(PostHash == Job->PreCommittedHash));
			const bool bWasSuccess = UpdateContext.UpdateResult == EUpdateResult::Success
				|| UpdateContext.UpdateResult == EUpdateResult::Warning;

			bool bSucceeded = bWasSuccess;
			bool bAlreadyCurrent = false;
			bool bSuperseded = false;
			if (UpdateContext.UpdateResult == EUpdateResult::ErrorOptimized)
			{
				if (bPostHashValid && Job->ExpectedCapturedHash == PostHash)
				{
					bSucceeded = true;
					bAlreadyCurrent = true;
				}
				else
				{
					bSucceeded = false;
					bSuperseded = true;
				}
			}

			// Components from the current instance state.
			Job->Components = BuildComponentsJson(Instance, Object);

			// Enrich applied entries with effective/relevant values.
			if (bSucceeded && bPostHashValid && InstancePrivate != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Value : Job->Applied)
				{
					const TSharedPtr<FJsonObject>* AppliedObj = nullptr;
					if (!Value.IsValid() || !Value->TryGetObject(AppliedObj) || AppliedObj == nullptr || !AppliedObj->IsValid())
					{
						continue;
					}
					FString Name;
					if (!(*AppliedObj)->TryGetStringField(TEXT("name"), Name))
					{
						continue;
					}
					if (Object->ContainsParameter(Name))
					{
						const EMutableParameterType Type = Object->GetParameterTypeByName(Name);
						TSharedPtr<FJsonValue> Effective;
						const FCustomizableObjectInstanceDescriptor* Committed = GetCommittedDescriptor(*InstancePrivate);
						if (Committed != nullptr && ReadParameterJsonFromDescriptor(
							*Committed, Object, Name, Type, Effective) && Effective.IsValid())
						{
							(*AppliedObj)->SetField(TEXT("effective_value"), Effective);
						}
						if (Instance->GetBuildParameterRelevancy())
						{
							(*AppliedObj)->SetBoolField(TEXT("relevant"), Instance->IsParameterRelevant(Name));
						}
					}
				}
			}

			TSharedPtr<FJsonObject> Scalars = MakeShared<FJsonObject>();
			Scalars->SetStringField(TEXT("update_result"), UpdateResult);
			Scalars->SetBoolField(TEXT("committed_changed"), bCommittedChanged);
			if (bAlreadyCurrent)
			{
				Scalars->SetBoolField(TEXT("already_current"), true);
			}
			if (bSuperseded)
			{
				Scalars->SetBoolField(TEXT("superseded"), true);
			}
			Job->ResultScalars = Scalars;

			const FString FailureMessage = bSucceeded
				? FString()
				: (bSuperseded ? TEXT("Update request was superseded by a newer update") : FString::Printf(TEXT("Update finished with %s"), *UpdateResult));
			if (Registry.IsValid())
			{
				Registry->MarkTerminal(Job, bSucceeded, FailureMessage);
			}
		}

		/** Object-level descriptor of one compiled parameter: name, type, default, enum options, allowed class, multidimensional. */
		TSharedPtr<FJsonObject> BuildObjectLevelParameterRow(
			UCustomizableObject* Object,
			const FString& Name,
			EMutableParameterType Type,
			int32 OptionOffset,
			int32 OptionLimit)
		{
			TSharedPtr<FJsonObject> Param = MakeShared<FJsonObject>();
			Param->SetStringField(TEXT("name"), Name);
			Param->SetStringField(TEXT("type"), ParameterTypeToString(Type));
			const TSharedPtr<FJsonValue> Default = MakeDefaultValueJson(Object, Name, Type);
			if (Default.IsValid())
			{
				Param->SetField(TEXT("default"), Default);
			}
			if (Type == EnumParameterType)
			{
				TArray<FString> Options;
				GetEnumOptions(Object, Name, Options);
				const int32 OptionsTotal = Options.Num();
				const int32 ClampedOptionOffset = FMath::Clamp(OptionOffset, 0, OptionsTotal);
				const int32 OptionCount = FMath::Min(OptionLimit, OptionsTotal - ClampedOptionOffset);
				TArray<TSharedPtr<FJsonValue>> OptionValues;
				for (int32 Index = 0; Index < OptionCount; ++Index)
				{
					OptionValues.Add(MakeShared<FJsonValueString>(Options[ClampedOptionOffset + Index]));
				}
				Param->SetArrayField(TEXT("options"), OptionValues);
				Param->SetNumberField(TEXT("options_total"), OptionsTotal);
				const bool bOptTruncated = ClampedOptionOffset + OptionCount < OptionsTotal;
				Param->SetBoolField(TEXT("options_truncated"), bOptTruncated);
				if (bOptTruncated)
				{
					Param->SetNumberField(TEXT("options_next_offset"), ClampedOptionOffset + OptionCount);
				}
			}
			if (UClass* AssetClass = ParameterAssetClass(Type))
			{
				Param->SetStringField(TEXT("allowed_class"), AssetClass->GetPathName());
			}
			if (Type == EMutableParameterType::InstancedStruct)
			{
				if (const UScriptStruct* Struct = Object->GetExternalTypeParameterDefaultValue(Name).GetScriptStruct())
				{
					Param->SetStringField(TEXT("struct"), Struct->GetPathName());
				}
			}
			Param->SetBoolField(TEXT("multidimensional"), IsParameterMultidimensional(*Object, Name));
			return Param;
		}

		/**
		 * Pick the parameter indices of one page, or the single selected parameter. Fails with PARAMETER_NOT_FOUND
		 * (listing available names) for an unknown selection.
		 */
		bool SelectParameterIndices(
			UCustomizableObject* Object,
			bool bSelected,
			const FString& SelectedName,
			int32 Offset,
			int32 Limit,
			TArray<int32>& OutIndices,
			int32& OutTotal,
			int32& OutUsedOffset,
			int32& OutUsedLimit,
			FCortexCommandResult& OutError)
		{
			const int32 TotalParameters = Object->GetParameterCount();
			if (bSelected)
			{
				int32 FoundIndex = INDEX_NONE;
				for (int32 Index = 0; Index < TotalParameters; ++Index)
				{
					if (Object->GetParameterName(Index) == SelectedName)
					{
						FoundIndex = Index;
						break;
					}
				}
				if (FoundIndex == INDEX_NONE)
				{
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					TArray<TSharedPtr<FJsonValue>> Values;
					for (int32 Index = 0; Index < TotalParameters; ++Index)
					{
						Values.Add(MakeShared<FJsonValueString>(Object->GetParameterName(Index)));
					}
					Details->SetArrayField(TEXT("available"), Values);
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::ParameterNotFound, TEXT("Parameter was not found"), Details);
					return false;
				}
				OutIndices.Add(FoundIndex);
				OutTotal = 1;
				OutUsedOffset = 0;
				OutUsedLimit = 1;
				return true;
			}
			OutTotal = TotalParameters;
			OutUsedOffset = FMath::Clamp(Offset, 0, OutTotal);
			OutUsedLimit = Limit;
			const int32 Count = FMath::Min(Limit, OutTotal - OutUsedOffset);
			for (int32 Index = 0; Index < Count; ++Index)
			{
				OutIndices.Add(OutUsedOffset + Index);
			}
			return true;
		}

		// Returns true when the instance has a valid committed descriptor hash.
		bool HasCommittedDescriptor(UCustomizableObjectInstance* Instance)
		{
			return Instance != nullptr && Instance->GetPrivate() != nullptr
				&& Instance->GetPrivate()->CommittedDescriptorHash != FDescriptorHash();
		}
	}

	FCortexCommandResult ListInstances(const TSharedPtr<FJsonObject>& Params)
	{
		FString PathFilter = TEXT("/Game");
		FString Error;
		if (Params.IsValid() && Params->HasField(TEXT("path_filter")))
		{
			if (!Params->TryGetStringField(TEXT("path_filter"), PathFilter) || PathFilter.IsEmpty())
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("path_filter must be a non-empty string"));
			}
		}
		const FString NormalizedFilter = FCortexEditorUtils::NormalizeMountedContentPath(PathFilter);
		FText PathReason;
		if (NormalizedFilter.IsEmpty()
			|| NormalizedFilter.Contains(TEXT(".."))
			|| NormalizedFilter.Contains(TEXT("//"))
			|| NormalizedFilter.Contains(TEXT(":"))
			|| !FPackageName::IsValidLongPackageName(NormalizedFilter, /*bIncludeReadOnlyRoots=*/true, &PathReason))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Invalid mounted content path '%s': %s"), *PathFilter, *PathReason.ToString()));
		}
		PathFilter = NormalizedFilter;

		int32 Limit = 200;
		int32 Offset = 0;
		if (!InstanceReadOptionalInt(Params, TEXT("limit"), 200, 1, 200, Limit, Error)
			|| !InstanceReadOptionalInt(Params, TEXT("offset"), 0, 0, MAX_int32, Offset, Error))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Error);
		}

		FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();
		FARFilter Filter;
		Filter.ClassPaths.Add(UCustomizableObjectInstance::StaticClass()->GetClassPathName());
		Filter.bRecursiveClasses = false;
		Filter.PackagePaths.Add(FName(*PathFilter));
		Filter.bRecursivePaths = true;

		TArray<FAssetData> Assets;
		AssetRegistry.GetAssets(Filter, Assets);
		Assets.Sort([](const FAssetData& A, const FAssetData& B)
		{
			return A.GetSoftObjectPath().ToString() < B.GetSoftObjectPath().ToString();
		});

		const int32 Total = Assets.Num();
		const int32 ClampedOffset = FMath::Clamp(Offset, 0, Total);
		const int32 Count = FMath::Min(Limit, Total - ClampedOffset);

		TArray<TSharedPtr<FJsonValue>> InstanceValues;
		InstanceValues.Reserve(Count);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const FAssetData& Asset = Assets[ClampedOffset + Index];
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("asset_path"), Asset.GetSoftObjectPath().ToString());
			Entry->SetStringField(TEXT("name"), Asset.AssetName.ToString());
			InstanceValues.Add(MakeShared<FJsonValueObject>(Entry));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetArrayField(TEXT("instances"), InstanceValues);
		Data->SetNumberField(TEXT("total"), Total);
		Data->SetNumberField(TEXT("count"), Count);
		Data->SetNumberField(TEXT("offset"), ClampedOffset);
		Data->SetNumberField(TEXT("limit"), Limit);
		Data->SetNumberField(TEXT("returned_count"), Count);
		const bool bHasMore = ClampedOffset + Count < Total;
		Data->SetBoolField(TEXT("has_more"), bHasMore);
		if (bHasMore)
		{
			Data->SetNumberField(TEXT("next_offset"), ClampedOffset + Count);
		}
		else
		{
			Data->SetField(TEXT("next_offset"), MakeShared<FJsonValueNull>());
		}
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult GetInstance(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path is required"));
		}
		UCustomizableObjectInstance* Instance = nullptr;
		FString ErrorCode;
		FString Error;
		if (!LoadInstance(AssetPath, Instance, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}

		FString FieldError;
		int32 Limit = 100;
		int32 Offset = 0;
		int32 OptionOffset = 0;
		int32 OptionLimit = 200;
		if (!InstanceReadOptionalInt(Params, TEXT("limit"), 100, 1, 200, Limit, FieldError)
			|| !InstanceReadOptionalInt(Params, TEXT("offset"), 0, 0, MAX_int32, Offset, FieldError)
			|| !InstanceReadOptionalInt(Params, TEXT("option_offset"), 0, 0, MAX_int32, OptionOffset, FieldError)
			|| !InstanceReadOptionalInt(Params, TEXT("option_limit"), 200, 1, 200, OptionLimit, FieldError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FieldError);
		}
		FString SelectedParameter;
		const bool bSelectedParameter = Params->TryGetStringField(TEXT("parameter"), SelectedParameter) && !SelectedParameter.IsEmpty();

		UCustomizableObject* Object = Instance->GetCustomizableObject();
		const bool bCompiled = Object != nullptr && Object->IsCompiled();
		bool bCompiling = false;
		if (Object != nullptr)
		{
			if (ICustomizableObjectEditorModule* EditorModule = ICustomizableObjectEditorModule::Get())
			{
				bCompiling = EditorModule->IsCompiling(*Object);
			}
		}

		TArray<FString> AvailableStates;
		if (bCompiled)
		{
			const int32 StateCount = Object->GetStateCount();
			for (int32 StateIndex = 0; StateIndex < StateCount; ++StateIndex)
			{
				AvailableStates.Add(Object->GetStateName(StateIndex));
			}
		}

		const bool bHasCommitted = HasCommittedDescriptor(Instance);
		TArray<TSharedPtr<FJsonValue>> ParameterValues;
		int32 ParameterTotal = 0;
		int32 UsedOffset = Offset;
		int32 UsedLimit = Limit;

		if (bCompiled)
		{
			TArray<int32> Indices;
			FCortexCommandResult SelectionError;
			if (!SelectParameterIndices(
				Object, bSelectedParameter, SelectedParameter, Offset, Limit, Indices, ParameterTotal, UsedOffset, UsedLimit, SelectionError))
			{
				return SelectionError;
			}

			for (int32 ParamIndex : Indices)
			{
				const FString Name = Object->GetParameterName(ParamIndex);
				const EMutableParameterType Type = Object->GetParameterTypeByName(Name);
				TSharedPtr<FJsonObject> Param = BuildObjectLevelParameterRow(Object, Name, Type, OptionOffset, OptionLimit);

				TSharedPtr<FJsonValue> Value;
				if (ReadParameterJsonFromInstance(Instance, Object, Name, Type, Value) && Value.IsValid())
				{
					Param->SetField(TEXT("value"), Value);
				}
				else
				{
					Param->SetField(TEXT("value"), MakeShared<FJsonValueNull>());
				}
				if (bHasCommitted)
				{
					TSharedPtr<FJsonValue> Effective;
					const FCustomizableObjectInstanceDescriptor* Committed = GetCommittedDescriptor(*Instance->GetPrivate());
					if (Committed != nullptr && ReadParameterJsonFromDescriptor(*Committed, Object, Name, Type, Effective)
						&& Effective.IsValid())
					{
						Param->SetField(TEXT("effective_value"), Effective);
					}
				}
#if UE_VERSION_OLDER_THAN(5, 9, 0) // 5.9 no longer supports parameter ranges
				const bool bMultidimensional = IsParameterMultidimensional(*Object, Name);
				if (bMultidimensional && (Type == EnumParameterType || Type == EMutableParameterType::Float))
				{
					TArray<TSharedPtr<FJsonValue>> RangeValues;
					if (Type == EnumParameterType)
					{
						const int32 Range = Instance->GetIntValueRange(Name);
						for (int32 RangeIndex = 0; RangeIndex < Range; ++RangeIndex)
						{
							RangeValues.Add(MakeShared<FJsonValueString>(Instance->GetEnumParameterSelectedOption(Name, RangeIndex)));
						}
					}
					else
					{
						const int32 Range = Instance->GetFloatValueRange(Name);
						for (int32 RangeIndex = 0; RangeIndex < Range; ++RangeIndex)
						{
							RangeValues.Add(MakeShared<FJsonValueNumber>(Instance->GetFloatParameterSelectedOption(Name, RangeIndex)));
						}
					}
					Param->SetArrayField(TEXT("range_values"), RangeValues);
				}
#endif
				ParameterValues.Add(MakeShared<FJsonValueObject>(Param));
			}
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), AssetPath);
		if (Object != nullptr)
		{
			Data->SetStringField(TEXT("customizable_object"), Object->GetPathName());
		}
		else
		{
			Data->SetField(TEXT("customizable_object"), MakeShared<FJsonValueNull>());
		}
		Data->SetBoolField(TEXT("compiled"), bCompiled);
		Data->SetBoolField(TEXT("compiling"), bCompiling);

		TSharedPtr<FJsonObject> State = MakeShared<FJsonObject>();
		// An uncompiled object has no states, and 5.9 warns when asked for the default one.
		State->SetStringField(TEXT("current"), bCompiled ? Instance->GetCurrentState() : FString());
		TArray<TSharedPtr<FJsonValue>> StateValues;
		for (const FString& StateName : AvailableStates)
		{
			StateValues.Add(MakeShared<FJsonValueString>(StateName));
		}
		State->SetArrayField(TEXT("available"), StateValues);
		Data->SetObjectField(TEXT("state"), State);

		Data->SetNumberField(TEXT("parameter_count"), bCompiled ? ParameterTotal : 0);
		Data->SetArrayField(TEXT("parameters"), ParameterValues);
		Data->SetArrayField(TEXT("components"), BuildComponentsJson(Instance, Object));
		Data->SetNumberField(TEXT("offset"), UsedOffset);
		Data->SetNumberField(TEXT("limit"), UsedLimit);
		Data->SetNumberField(TEXT("returned_count"), ParameterValues.Num());
		const int32 PageTotal = bCompiled ? ParameterTotal : 0;
		const bool bHasMore = bCompiled && UsedOffset + ParameterValues.Num() < PageTotal;
		Data->SetBoolField(TEXT("has_more"), bHasMore);
		if (bHasMore)
		{
			Data->SetNumberField(TEXT("next_offset"), UsedOffset + ParameterValues.Num());
		}
		else
		{
			Data->SetField(TEXT("next_offset"), MakeShared<FJsonValueNull>());
		}
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult SetParameter(const TSharedPtr<FJsonObject>& Params)
	{
		FString InstancePath;
		FString Name;
		if (!Params.IsValid()
			|| !Params->TryGetStringField(TEXT("instance"), InstancePath) || InstancePath.IsEmpty()
			|| !Params->TryGetStringField(TEXT("name"), Name) || Name.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("instance and name are required"));
		}
		const TSharedPtr<FJsonValue> JsonValue = Params->TryGetField(TEXT("value"));
		if (!JsonValue.IsValid())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("value is required"));
		}
		bool bSave = false;
		FString Error;
		if (!InstanceReadOptionalBool(Params, TEXT("save"), false, bSave, Error))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Error);
		}

		UCustomizableObjectInstance* Instance = nullptr;
		FString ErrorCode;
		if (!LoadInstance(InstancePath, Instance, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}
		UCustomizableObject* Object = Instance->GetCustomizableObject();
		const FParamValidation Validation = ValidateParameterValue(Instance, Object, Name, JsonValue, true);

		if (!Validation.bValid)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("name"), Name);
			if (Validation.Allowed.Num() > 0)
			{
				TArray<TSharedPtr<FJsonValue>> AllowedValues;
				for (const FString& Option : Validation.Allowed)
				{
					AllowedValues.Add(MakeShared<FJsonValueString>(Option));
				}
				Details->SetArrayField(TEXT("allowed"), AllowedValues);
			}
			if (!Validation.Expected.IsEmpty())
			{
				Details->SetStringField(TEXT("expected"), Validation.Expected);
			}
			if (Object != nullptr && Object->IsCompiled() && Object->ContainsParameter(Name)
				&& Validation.Reason != TEXT("object_not_compiled"))
			{
				GRejectedAttempts.Record(Instance, Name, MakeIgnoredRow(Name, JsonValue, Validation));
			}
			return FCortexCommandRouter::Error(Validation.ErrorCode, Validation.Message, Details);
		}

		const EMutableParameterType Type = Validation.Type;
		TSharedPtr<FJsonValue> PreviousJson;
		ReadParameterJsonFromInstance(Instance, Object, Name, Type, PreviousJson);

		FCortexCOTransaction Transaction(TEXT("Cortex: Set CustomizableObject Parameter"), { Instance });
		Instance->Modify();
		ApplyValidatedToInstance(Instance, Name, Validation);

		TSharedPtr<FJsonValue> ReadbackJson;
		const bool bReadable = ReadParameterJsonFromInstance(Instance, Object, Name, Type, ReadbackJson);
		bool bMatches = false;
		if (bReadable && ReadbackJson.IsValid())
		{
			switch (Type)
			{
			case EMutableParameterType::Bool:
				bMatches = Instance->GetBoolParameterSelectedOption(Name) == Validation.BoolValue;
				break;
			case EnumParameterType:
				bMatches = Instance->GetEnumParameterSelectedOption(Name) == Validation.StringValue;
				break;
			case EMutableParameterType::Float:
				bMatches = FMath::IsNearlyEqual(
					static_cast<double>(Instance->GetFloatParameterSelectedOption(Name)), Validation.NumberValue, 1e-4);
				break;
			case EMutableParameterType::Color:
			{
				const FLinearColor Color = Instance->GetColorParameterSelectedOption(Name);
				bMatches = Color.Equals(Validation.ColorValue, 1e-4f);
				break;
			}
			case EMutableParameterType::Transform:
				bMatches = Instance->GetTransformParameterSelectedOption(Name).Equals(Validation.TransformValue, 1e-4f);
				break;
			case EMutableParameterType::Projector:
			{
				const FCustomizableObjectProjector Stored = Instance->GetProjectorParameterSelectedOption(Name);
				bMatches = Stored.Position.Equals(Validation.ProjectorValue.Position, 1e-4f)
					&& Stored.Direction.Equals(Validation.ProjectorValue.Direction, 1e-4f)
					&& Stored.Up.Equals(Validation.ProjectorValue.Up, 1e-4f)
					&& Stored.Scale.Equals(Validation.ProjectorValue.Scale, 1e-4f)
					&& FMath::IsNearlyEqual(Stored.Angle, Validation.ProjectorValue.Angle, 1e-4f)
					&& Stored.ProjectionType == Validation.ProjectorValue.ProjectionType;
				break;
			}
			case EMutableParameterType::InstancedStruct:
				bMatches = InstancedStructEquals(Instance->GetExternalTypeParameterSelectedOption(Name), Validation.StructValue);
				break;
			case EMutableParameterType::Texture:
				bMatches = Instance->GetTextureParameterSelectedOption(Name) == Cast<UTexture>(Validation.AssetValue);
				break;
			case EMutableParameterType::SkeletalMesh:
				bMatches = Instance->GetSkeletalMeshParameterSelectedOption(Name) == Cast<USkeletalMesh>(Validation.AssetValue);
				break;
			case EMutableParameterType::Material:
				bMatches = Instance->GetMaterialParameterSelectedOption(Name) == Cast<UMaterialInterface>(Validation.AssetValue);
				break;
			default:
				break;
			}
		}

		if (!bMatches)
		{
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("Parameter readback did not match the written value"), Details);
		}

		if (bSave)
		{
			FString SaveError;
			if (!SaveAssetPackage(Instance, SaveError))
			{
				const bool bRolledBack = Transaction.Rollback();
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
				return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError, Details);
			}
		}

		NotifyModified(Instance);
		Transaction.Commit();
		GRejectedAttempts.Clear(Instance, Name);

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("instance"), InstancePath);
		Data->SetStringField(TEXT("name"), Name);
		Data->SetStringField(TEXT("type"), Validation.TypeString);
		if (PreviousJson.IsValid())
		{
			Data->SetField(TEXT("previous"), PreviousJson);
		}
		if (ReadbackJson.IsValid())
		{
			Data->SetField(TEXT("value"), ReadbackJson);
		}
		Data->SetBoolField(TEXT("applied"), true);
		Data->SetBoolField(TEXT("needs_update"), true);
		if (bSave)
		{
			TArray<TSharedPtr<FJsonValue>> Saved;
			Saved.Add(MakeShared<FJsonValueString>(Instance->GetOutermost()->GetName()));
			Data->SetArrayField(TEXT("saved_packages"), Saved);
		}
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult UpdateInstance(const TSharedPtr<FJsonObject>& Params, FCortexCOJobRegistry& Registry)
	{
		FString InstancePath;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("instance"), InstancePath) || InstancePath.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("instance is required"));
		}
		bool bSave = false;
		FString Error;
		if (!InstanceReadOptionalBool(Params, TEXT("save"), false, bSave, Error))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Error);
		}

		UCustomizableObjectInstance* Instance = nullptr;
		FString ErrorCode;
		if (!LoadInstance(InstancePath, Instance, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}
		UCustomizableObject* Object = Instance->GetCustomizableObject();
		if (Object == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Instance has no CustomizableObject assigned"));
		}
		if (!Object->IsCompiled())
		{
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::ObjectNotCompiled,
				TEXT("CustomizableObject is not compiled; run compile and get_job first"));
		}
		if (!IsMutableActive())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, TEXT("Mutable is not active"));
		}
		UCustomizableObjectSystem* System = UCustomizableObjectSystem::GetInstance();
		if (System == nullptr || System->GetPrivate() == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, TEXT("CustomizableObjectSystem is not available"));
		}
		UCustomizableObject* Root = nullptr;
		if (!ResolveRootObjectGuarded(Object, Root, Error))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("object"), Object->GetPathName());
			return FCortexCommandRouter::Error(CortexCustomizableObjectErrorCodes::ParentGraphInvalid, Error, Details);
		}

		if (TSharedPtr<FCortexCOJob> ActiveRoot = Registry.FindActiveForRoot(Root, true, ECortexCOJobKind::Update))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("job_id"), ActiveRoot->IdString);
			Details->SetStringField(TEXT("job_kind"), ActiveRoot->KindToString());
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::JobInProgress,
				TEXT("Another job is active for this CustomizableObject root"),
				Details);
		}
		if (TSharedPtr<FCortexCOJob> ActiveInstance = Registry.FindActiveForInstanceAny(Instance))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("job_id"), ActiveInstance->IdString);
			Details->SetStringField(TEXT("job_kind"), ActiveInstance->KindToString());
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::JobInProgress,
				TEXT("Another job is active for this instance"),
				Details);
		}
		if (ICustomizableObjectEditorModule* EditorModule = ICustomizableObjectEditorModule::Get())
		{
			if (EditorModule->IsCompiling(*Root))
			{
				return FCortexCommandRouter::Error(
					CortexCustomizableObjectErrorCodes::CompileInProgress,
					TEXT("The CustomizableObject is compiling"));
			}
		}

		const TSharedPtr<FJsonObject>* SuppliedObject = nullptr;
		if (Params->HasField(TEXT("parameters")))
		{
			if (!Params->TryGetObjectField(TEXT("parameters"), SuppliedObject) || SuppliedObject == nullptr || !SuppliedObject->IsValid())
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("parameters must be an object"));
			}
		}

		TArray<TSharedPtr<FJsonValue>> IgnoredRows;
		GRejectedAttempts.Consume(Instance, IgnoredRows);

		struct FValidSupplied
		{
			FString Name;
			TSharedPtr<FJsonValue> JsonValue;
			FParamValidation Validation;
		};
		TArray<FValidSupplied> ValidSupplied;
		TMap<FString, int32> ValidIndexByName;

		if (SuppliedObject != nullptr && SuppliedObject->IsValid())
		{
			for (const auto& Pair : (*SuppliedObject)->Values)
			{
				const FString Name = CortexEngineCompat::JsonKeyToString(Pair.Key);
				const TSharedPtr<FJsonValue>& JsonValue = Pair.Value;
				FParamValidation Validation = ValidateParameterValue(Instance, Object, Name, JsonValue, true);
				if (!Validation.bValid)
				{
					IgnoredRows.Add(MakeShared<FJsonValueObject>(MakeIgnoredRow(Name, JsonValue, Validation)));
				}
				else
				{
					FValidSupplied Supplied{ Name, JsonValue, Validation };
					if (const int32* Existing = ValidIndexByName.Find(Name))
					{
						ValidSupplied[*Existing] = Supplied;
					}
					else
					{
						ValidIndexByName.Add(Name, ValidSupplied.Num());
						ValidSupplied.Add(Supplied);
					}
				}
			}
		}

		// Validate the stored descriptor (after considering valid supplied overrides) before mutating.
		bool bHasStoredInvalid = false;
		FString FirstStoredErrorCode;
		FString FirstStoredErrorMessage;
		const int32 TotalParams = Object->GetParameterCount();
		for (int32 ParamIndex = 0; ParamIndex < TotalParams; ++ParamIndex)
		{
			const FString Name = Object->GetParameterName(ParamIndex);
			if (ValidIndexByName.Contains(Name))
			{
				continue;
			}
			const EMutableParameterType Type = Object->GetParameterTypeByName(Name);
			TSharedPtr<FJsonValue> StoredJson;
			if (!ReadParameterJsonFromInstance(Instance, Object, Name, Type, StoredJson))
			{
				continue;
			}
			const FParamValidation StoredValidation = ValidateParameterValue(Instance, Object, Name, StoredJson, false);
			if (!StoredValidation.bValid)
			{
				bHasStoredInvalid = true;
				if (FirstStoredErrorCode.IsEmpty())
				{
					FirstStoredErrorCode = StoredValidation.ErrorCode;
					FirstStoredErrorMessage = StoredValidation.Message;
				}
				IgnoredRows.Add(MakeShared<FJsonValueObject>(MakeIgnoredRow(Name, StoredJson, StoredValidation)));
			}
		}

		if (bHasStoredInvalid)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetArrayField(TEXT("ignored"), IgnoredRows);
			return FCortexCommandRouter::Error(FirstStoredErrorCode, FirstStoredErrorMessage, Details);
		}

		TSharedPtr<FJsonObject> SavedPackagesJson;
		if (ValidSupplied.Num() > 0)
		{
			FCortexCOTransaction Transaction(TEXT("Cortex: Apply CustomizableObject Instance Parameters"), { Instance });
			Instance->Modify();
			for (const FValidSupplied& Supplied : ValidSupplied)
			{
				ApplyValidatedToInstance(Instance, Supplied.Name, Supplied.Validation);
			}
			if (bSave)
			{
				FString SaveError;
				if (!SaveAssetPackage(Instance, SaveError))
				{
					const bool bRolledBack = Transaction.Rollback();
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
					Details->SetArrayField(TEXT("ignored"), IgnoredRows);
					return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError, Details);
				}
			}
			NotifyModified(Instance);
			Transaction.Commit();
		}
		else if (bSave)
		{
			FString SaveError;
			if (!SaveAssetPackage(Instance, SaveError))
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetArrayField(TEXT("ignored"), IgnoredRows);
				return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError, Details);
			}
		}

		if (bSave)
		{
			SavedPackagesJson = MakeShared<FJsonObject>();
			TArray<TSharedPtr<FJsonValue>> Saved;
			Saved.Add(MakeShared<FJsonValueString>(Instance->GetOutermost()->GetName()));
			SavedPackagesJson->SetArrayField(TEXT("saved_packages"), Saved);
		}

		TSharedPtr<FCortexCOJob> Job = Registry.CreateJob(ECortexCOJobKind::Update, InstancePath);
		Job->RootObjectPath = Root->GetPathName();
		Job->InstancePath = InstancePath;
		Job->RootObject.Reset(Root);
		Job->InstanceObject.Reset(Instance);
		Job->PreCommittedHash = Instance->GetPrivate()->CommittedDescriptorHash;
		Job->bPreHasCommittedHash = Job->PreCommittedHash != FDescriptorHash();
		{
			FCustomizableObjectInstanceDescriptor Captured = Instance->GetPrivate()->GetDescriptor();
			Object->GetPrivate()->ApplyStateForcedValuesToParameters(Captured);
			Job->ExpectedCapturedHash = FDescriptorHash(Captured);
		}
		for (const FValidSupplied& Supplied : ValidSupplied)
		{
			TSharedPtr<FJsonObject> Applied = MakeShared<FJsonObject>();
			Applied->SetStringField(TEXT("name"), Supplied.Name);
			Applied->SetField(TEXT("value"), Supplied.JsonValue);
			Job->Applied.Add(MakeShared<FJsonValueObject>(Applied));
		}
		Job->Ignored = IgnoredRows;
		Registry.RegisterJob(Job);
		Job->Status = TEXT("running");

		TSharedRef<FUpdateContextPrivate> Context = MakeShared<FUpdateContextPrivate>();
		Context->Instance = Instance;
		Context->bIsHighPriority = true;
		Context->bForce = true;
		TWeakPtr<FCortexCOJob> WeakJob = Job;
		TWeakPtr<FCortexCOJobRegistry> WeakRegistry = Job->Registry;
		Context->UpdateNativeCallback.AddLambda(
			[WeakJob, WeakRegistry](const FUpdateContext& UpdateContext)
			{
				TSharedPtr<FCortexCOJob> JobPtr = WeakJob.Pin();
				TSharedPtr<FCortexCOJobRegistry> RegistryPtr = WeakRegistry.Pin();
				if (JobPtr.IsValid())
				{
					FinalizeUpdateJob(JobPtr, RegistryPtr, UpdateContext);
				}
			});

		System->GetPrivate()->EnqueueUpdateSkeletalMesh(Context);

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("job_id"), Job->IdString);
		Data->SetStringField(TEXT("kind"), TEXT("update"));
		Data->SetStringField(TEXT("status"), Job->Status);
		Data->SetStringField(TEXT("instance"), InstancePath);
		Data->SetArrayField(TEXT("applied"), Job->Applied);
		Data->SetArrayField(TEXT("ignored"), Job->Ignored);
		if (SavedPackagesJson.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Saved = nullptr;
			if (SavedPackagesJson->TryGetArrayField(TEXT("saved_packages"), Saved) && Saved != nullptr)
			{
				Data->SetArrayField(TEXT("saved_packages"), *Saved);
			}
		}
		if (Job->bTerminal)
		{
			TSharedPtr<FJsonObject> Summary = BuildJobSummary(*Job);
			const TSharedPtr<FJsonObject>* Result = nullptr;
			if (Summary.IsValid() && Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr)
			{
				Data->SetObjectField(TEXT("result"), *Result);
			}
		}
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult ListParameters(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path is required"));
		}
		int32 Limit = 100;
		int32 Offset = 0;
		int32 OptionOffset = 0;
		int32 OptionLimit = 200;
		FString FieldError;
		if (!InstanceReadOptionalInt(Params, TEXT("limit"), 100, 1, 200, Limit, FieldError)
			|| !InstanceReadOptionalInt(Params, TEXT("offset"), 0, 0, MAX_int32, Offset, FieldError)
			|| !InstanceReadOptionalInt(Params, TEXT("option_offset"), 0, 0, MAX_int32, OptionOffset, FieldError)
			|| !InstanceReadOptionalInt(Params, TEXT("option_limit"), 200, 1, 200, OptionLimit, FieldError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FieldError);
		}
		FString SelectedParameter;
		const bool bSelectedParameter = Params->TryGetStringField(TEXT("parameter"), SelectedParameter) && !SelectedParameter.IsEmpty();

		UCustomizableObject* Object = nullptr;
		FString ErrorCode;
		FString Error;
		if (!LoadCustomizableObject(AssetPath, Object, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}
		if (!Object->IsCompiled())
		{
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::ObjectNotCompiled,
				TEXT("CustomizableObject is not compiled; run compile and get_job first"));
		}

		TArray<int32> Indices;
		int32 Total = 0;
		int32 UsedOffset = Offset;
		int32 UsedLimit = Limit;
		FCortexCommandResult SelectionError;
		if (!SelectParameterIndices(Object, bSelectedParameter, SelectedParameter, Offset, Limit, Indices, Total, UsedOffset, UsedLimit, SelectionError))
		{
			return SelectionError;
		}

		TArray<TSharedPtr<FJsonValue>> Rows;
		for (const int32 ParamIndex : Indices)
		{
			const FString Name = Object->GetParameterName(ParamIndex);
			Rows.Add(MakeShared<FJsonValueObject>(BuildObjectLevelParameterRow(
				Object, Name, Object->GetParameterTypeByName(Name), OptionOffset, OptionLimit)));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), AssetPath);
		Data->SetStringField(TEXT("object"), Object->GetPathName());
		Data->SetNumberField(TEXT("parameter_count"), Total);
		Data->SetArrayField(TEXT("parameters"), Rows);
		Data->SetNumberField(TEXT("offset"), UsedOffset);
		Data->SetNumberField(TEXT("limit"), UsedLimit);
		Data->SetNumberField(TEXT("returned_count"), Rows.Num());
		const bool bHasMore = UsedOffset + Rows.Num() < Total;
		Data->SetBoolField(TEXT("has_more"), bHasMore);
		if (bHasMore)
		{
			Data->SetNumberField(TEXT("next_offset"), UsedOffset + Rows.Num());
		}
		else
		{
			Data->SetField(TEXT("next_offset"), MakeShared<FJsonValueNull>());
		}
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult SetInstanceState(const TSharedPtr<FJsonObject>& Params)
	{
		FString InstancePath;
		FString State;
		if (!Params.IsValid()
			|| !Params->TryGetStringField(TEXT("instance"), InstancePath) || InstancePath.IsEmpty()
			|| !Params->TryGetStringField(TEXT("state"), State) || State.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("instance and a non-empty state are required"));
		}
		bool bSave = false;
		FString Error;
		if (!InstanceReadOptionalBool(Params, TEXT("save"), false, bSave, Error))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Error);
		}

		UCustomizableObjectInstance* Instance = nullptr;
		FString ErrorCode;
		if (!LoadInstance(InstancePath, Instance, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}
		UCustomizableObject* Object = Instance->GetCustomizableObject();
		if (Object == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Instance has no CustomizableObject assigned"));
		}
		if (!Object->IsCompiled())
		{
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::ObjectNotCompiled,
				TEXT("CustomizableObject is not compiled; run compile and get_job first"));
		}

		TArray<TSharedPtr<FJsonValue>> Allowed;
		bool bKnown = false;
		const int32 StateCount = Object->GetStateCount();
		for (int32 StateIndex = 0; StateIndex < StateCount; ++StateIndex)
		{
			const FString StateName = Object->GetStateName(StateIndex);
			Allowed.Add(MakeShared<FJsonValueString>(StateName));
			bKnown |= StateName == State;
		}
		if (!bKnown)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetArrayField(TEXT("allowed"), Allowed);
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue,
				FString::Printf(TEXT("'%s' is not a state of this CustomizableObject"), *State),
				Details);
		}

		const FString Previous = Instance->GetCurrentState();
		FCortexCOTransaction Transaction(TEXT("Cortex: Set CustomizableObject Instance State"), { Instance });
		Instance->Modify();
		Instance->SetCurrentState(State);
		if (Instance->GetCurrentState() != State)
		{
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("The instance state did not read back"), Details);
		}

		if (bSave)
		{
			FString SaveError;
			if (!SaveAssetPackage(Instance, SaveError))
			{
				const bool bRolledBack = Transaction.Rollback();
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
				return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError, Details);
			}
		}

		NotifyModified(Instance);
		Transaction.Commit();

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("instance"), InstancePath);
		Data->SetStringField(TEXT("previous"), Previous);
		Data->SetStringField(TEXT("state"), Instance->GetCurrentState());
		Data->SetArrayField(TEXT("available"), Allowed);
		Data->SetBoolField(TEXT("needs_update"), true);
		if (bSave)
		{
			TArray<TSharedPtr<FJsonValue>> Saved;
			Saved.Add(MakeShared<FJsonValueString>(Instance->GetOutermost()->GetName()));
			Data->SetArrayField(TEXT("saved_packages"), Saved);
		}
		return FCortexCommandRouter::Success(Data);
	}
}
