#include "Operations/CortexMaterialParamOps.h"
#include "Operations/CortexMaterialAssetOps.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "ScopedTransaction.h"

namespace
{
	FString FormatParameterNameList(const TArray<FString>& Names)
	{
		TArray<FString> Quoted;
		Quoted.Reserve(Names.Num());
		for (const FString& Name : Names)
		{
			Quoted.Add(FString::Printf(TEXT("'%s'"), *Name));
		}
		return FString::Printf(TEXT("[%s]"), *FString::Join(Quoted, TEXT(", ")));
	}

	void CollectGlobalParameterNames(UMaterialInterface* Parent, EMaterialParameterType Type, TArray<FString>& OutNames)
	{
		OutNames.Reset();
		if (Parent == nullptr)
		{
			return;
		}

		TArray<FMaterialParameterInfo> Infos;
		TArray<FGuid> Guids;
		if (Type == EMaterialParameterType::Scalar)
		{
			Parent->GetAllScalarParameterInfo(Infos, Guids);
		}
		else if (Type == EMaterialParameterType::Vector)
		{
			Parent->GetAllVectorParameterInfo(Infos, Guids);
		}
		else if (Type == EMaterialParameterType::Texture)
		{
			Parent->GetAllTextureParameterInfo(Infos, Guids);
		}
		else
		{
			return;
		}

		for (const FMaterialParameterInfo& Info : Infos)
		{
			// set_parameter writes global parameters (FName converts with GlobalParameter/INDEX_NONE).
			if (Info.Association == EMaterialParameterAssociation::GlobalParameter)
			{
				OutNames.AddUnique(Info.Name.ToString());
			}
		}
		OutNames.Sort();
	}

	struct FCortexParentParameterNames
	{
		TArray<FString> Scalar;
		TArray<FString> Vector;
		TArray<FString> Texture;

		static bool Contains(const TArray<FString>& Names, const FString& Name)
		{
			return Names.ContainsByPredicate([&Name](const FString& Candidate)
			{
				return Candidate.Equals(Name, ESearchCase::IgnoreCase);
			});
		}
	};

	void CollectParentParameterNames(UMaterialInterface* Parent, FCortexParentParameterNames& OutNames)
	{
		CollectGlobalParameterNames(Parent, EMaterialParameterType::Scalar, OutNames.Scalar);
		CollectGlobalParameterNames(Parent, EMaterialParameterType::Vector, OutNames.Vector);
		CollectGlobalParameterNames(Parent, EMaterialParameterType::Texture, OutNames.Texture);
	}

	void RefreshParentParameterCacheInBatch(UMaterialInterface* Parent)
	{
		if (Parent == nullptr || !FCortexCommandRouter::IsInBatch())
		{
			return;
		}

		UMaterial* BaseMaterial = Parent->GetMaterial();
		if (BaseMaterial == nullptr || BaseMaterial->GetPackage() == nullptr
			|| BaseMaterial->GetPackage()->HasAnyPackageFlags(PKG_Cooked))
		{
			return;
		}

		// Batch graph edits defer PostEditChange until batch exit; refresh the parameter cache so
		// same-batch compositions validate against parameters authored earlier in the batch.
		BaseMaterial->UpdateCachedExpressionData();
	}
}

FCortexCommandResult FCortexMaterialParamOps::ListParameters(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
	}

	FCortexCommandResult LoadError;
	UMaterialInterface* MaterialInterface = FCortexMaterialAssetOps::LoadMaterialInterface(AssetPath, LoadError);
	if (MaterialInterface == nullptr)
	{
		return LoadError;
	}

	// Get all parameter info
	TArray<FMaterialParameterInfo> ScalarInfos;
	TArray<FGuid> ScalarGuids;
	MaterialInterface->GetAllScalarParameterInfo(ScalarInfos, ScalarGuids);

	TArray<FMaterialParameterInfo> VectorInfos;
	TArray<FGuid> VectorGuids;
	MaterialInterface->GetAllVectorParameterInfo(VectorInfos, VectorGuids);

	TArray<FMaterialParameterInfo> TextureInfos;
	TArray<FGuid> TextureGuids;
	MaterialInterface->GetAllTextureParameterInfo(TextureInfos, TextureGuids);

	UMaterialInstance* Instance = Cast<UMaterialInstance>(MaterialInterface);
	bool bIsInstance = (Instance != nullptr);

	// Build scalar array with full metadata
	TArray<TSharedPtr<FJsonValue>> ScalarArray;
	for (int32 i = 0; i < ScalarInfos.Num(); ++i)
	{
		const FMaterialParameterInfo& Info = ScalarInfos[i];
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), Info.Name.ToString());

		float DefaultValue = 0.0f;
		MaterialInterface->GetScalarParameterDefaultValue(Info, DefaultValue);
		Entry->SetNumberField(TEXT("default_value"), DefaultValue);

		Entry->SetStringField(TEXT("group"), StaticEnum<EMaterialParameterAssociation>()->GetNameStringByValue((int64)Info.Association.GetValue()));
		Entry->SetNumberField(TEXT("sort_priority"), Info.Index);

		if (bIsInstance)
		{
			FMaterialParameterMetadata OwnValue;
			const bool bOverridden =
				Instance->GetParameterOverrideValue(EMaterialParameterType::Scalar, Info, OwnValue);
			Entry->SetBoolField(TEXT("is_overridden"), bOverridden);

			float OwnScalar = 0.0f;
			if (bOverridden)
			{
				OwnScalar = OwnValue.Value.AsScalar();
				Entry->SetNumberField(TEXT("current_value"), OwnScalar);
			}

			bool bHasParent = false;
			float ParentValue = 0.0f;
			if (Instance->Parent != nullptr)
			{
				bHasParent = Instance->Parent->GetScalarParameterValue(Info, ParentValue);
			}
			if (bHasParent)
			{
				Entry->SetNumberField(TEXT("parent_value"), ParentValue);
			}
			else
			{
				Entry->SetField(TEXT("parent_value"), MakeShared<FJsonValueNull>());
			}
			Entry->SetNumberField(TEXT("effective_value"),
				bOverridden ? OwnScalar : (bHasParent ? ParentValue : DefaultValue));
		}

		ScalarArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	// Build vector array with full metadata
	TArray<TSharedPtr<FJsonValue>> VectorArray;
	for (int32 i = 0; i < VectorInfos.Num(); ++i)
	{
		const FMaterialParameterInfo& Info = VectorInfos[i];
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), Info.Name.ToString());

		FLinearColor DefaultValue;
		MaterialInterface->GetVectorParameterDefaultValue(Info, DefaultValue);
		TArray<TSharedPtr<FJsonValue>> DefaultArray;
		DefaultArray.Add(MakeShared<FJsonValueNumber>(DefaultValue.R));
		DefaultArray.Add(MakeShared<FJsonValueNumber>(DefaultValue.G));
		DefaultArray.Add(MakeShared<FJsonValueNumber>(DefaultValue.B));
		DefaultArray.Add(MakeShared<FJsonValueNumber>(DefaultValue.A));
		Entry->SetArrayField(TEXT("default_value"), DefaultArray);

		Entry->SetStringField(TEXT("group"), StaticEnum<EMaterialParameterAssociation>()->GetNameStringByValue((int64)Info.Association.GetValue()));
		Entry->SetNumberField(TEXT("sort_priority"), Info.Index);

		if (bIsInstance)
		{
			FMaterialParameterMetadata OwnValue;
			const bool bOverridden =
				Instance->GetParameterOverrideValue(EMaterialParameterType::Vector, Info, OwnValue);
			Entry->SetBoolField(TEXT("is_overridden"), bOverridden);

			auto ColorArray = [](const FLinearColor& Color)
			{
				TArray<TSharedPtr<FJsonValue>> Values;
				Values.Add(MakeShared<FJsonValueNumber>(Color.R));
				Values.Add(MakeShared<FJsonValueNumber>(Color.G));
				Values.Add(MakeShared<FJsonValueNumber>(Color.B));
				Values.Add(MakeShared<FJsonValueNumber>(Color.A));
				return Values;
			};

			FLinearColor OwnColor = FLinearColor::Transparent;
			if (bOverridden)
			{
				OwnColor = OwnValue.Value.AsLinearColor();
				Entry->SetArrayField(TEXT("current_value"), ColorArray(OwnColor));
			}

			bool bHasParent = false;
			FLinearColor ParentColor = FLinearColor::Transparent;
			if (Instance->Parent != nullptr)
			{
				bHasParent = Instance->Parent->GetVectorParameterValue(Info, ParentColor);
			}
			if (bHasParent)
			{
				Entry->SetArrayField(TEXT("parent_value"), ColorArray(ParentColor));
			}
			else
			{
				Entry->SetField(TEXT("parent_value"), MakeShared<FJsonValueNull>());
			}
			const FLinearColor EffectiveColor =
				bOverridden ? OwnColor : (bHasParent ? ParentColor : DefaultValue);
			Entry->SetArrayField(TEXT("effective_value"), ColorArray(EffectiveColor));
		}

		VectorArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	// Build texture array with full metadata
	TArray<TSharedPtr<FJsonValue>> TextureArray;
	for (int32 i = 0; i < TextureInfos.Num(); ++i)
	{
		const FMaterialParameterInfo& Info = TextureInfos[i];
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), Info.Name.ToString());

		UTexture* DefaultTexture = nullptr;
		MaterialInterface->GetTextureParameterDefaultValue(Info, DefaultTexture);
		if (DefaultTexture)
		{
			Entry->SetStringField(TEXT("default_value"), DefaultTexture->GetPathName());
		}
		else
		{
			Entry->SetStringField(TEXT("default_value"), TEXT(""));
		}

		Entry->SetStringField(TEXT("group"), StaticEnum<EMaterialParameterAssociation>()->GetNameStringByValue((int64)Info.Association.GetValue()));
		Entry->SetNumberField(TEXT("sort_priority"), Info.Index);

		if (bIsInstance)
		{
			FMaterialParameterMetadata OwnValue;
			const bool bOverridden =
				Instance->GetParameterOverrideValue(EMaterialParameterType::Texture, Info, OwnValue);
			Entry->SetBoolField(TEXT("is_overridden"), bOverridden);

			UTexture* OwnTexture = bOverridden ? OwnValue.Value.Texture : nullptr;
			if (bOverridden)
			{
				Entry->SetStringField(TEXT("current_value"),
					OwnTexture != nullptr ? OwnTexture->GetPathName() : FString());
			}

			bool bHasParent = false;
			UTexture* ParentTexture = nullptr;
			if (Instance->Parent != nullptr)
			{
				bHasParent = Instance->Parent->GetTextureParameterValue(Info, ParentTexture);
			}
			if (bHasParent)
			{
				Entry->SetStringField(TEXT("parent_value"),
					ParentTexture != nullptr ? ParentTexture->GetPathName() : FString());
			}
			else
			{
				Entry->SetField(TEXT("parent_value"), MakeShared<FJsonValueNull>());
			}

			if (bOverridden)
			{
				Entry->SetStringField(TEXT("effective_value"),
					OwnTexture != nullptr ? OwnTexture->GetPathName() : FString());
			}
			else if (bHasParent)
			{
				Entry->SetStringField(TEXT("effective_value"),
					ParentTexture != nullptr ? ParentTexture->GetPathName() : FString());
			}
			else
			{
				Entry->SetStringField(TEXT("effective_value"),
					DefaultTexture != nullptr ? DefaultTexture->GetPathName() : FString());
			}
		}

		TextureArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	// Build static switch array
	TArray<FMaterialParameterInfo> StaticSwitchInfos;
	TArray<FGuid> StaticSwitchGuids;
	MaterialInterface->GetAllStaticSwitchParameterInfo(StaticSwitchInfos, StaticSwitchGuids);

	TArray<TSharedPtr<FJsonValue>> StaticSwitchArray;
	for (int32 i = 0; i < StaticSwitchInfos.Num(); ++i)
	{
		const FMaterialParameterInfo& Info = StaticSwitchInfos[i];
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), Info.Name.ToString());

		bool DefaultValue = false;
		FGuid OutGuid;
		MaterialInterface->GetStaticSwitchParameterDefaultValue(Info, DefaultValue, OutGuid);
		Entry->SetBoolField(TEXT("default_value"), DefaultValue);

		Entry->SetStringField(TEXT("group"), StaticEnum<EMaterialParameterAssociation>()->GetNameStringByValue((int64)Info.Association.GetValue()));
		Entry->SetNumberField(TEXT("sort_priority"), Info.Index);

		if (bIsInstance)
		{
			FMaterialParameterMetadata OwnValue;
			const bool bOverridden =
				Instance->GetParameterOverrideValue(EMaterialParameterType::StaticSwitch, Info, OwnValue);
			Entry->SetBoolField(TEXT("is_overridden"), bOverridden);

			bool OwnSwitch = false;
			if (bOverridden)
			{
				OwnSwitch = OwnValue.Value.AsStaticSwitch();
				Entry->SetBoolField(TEXT("current_value"), OwnSwitch);
			}

			bool bHasParent = false;
			bool ParentSwitch = false;
			FGuid ParentGuid;
			if (Instance->Parent != nullptr)
			{
				bHasParent = Instance->Parent->GetStaticSwitchParameterValue(Info, ParentSwitch, ParentGuid);
			}
			if (bHasParent)
			{
				Entry->SetBoolField(TEXT("parent_value"), ParentSwitch);
			}
			else
			{
				Entry->SetField(TEXT("parent_value"), MakeShared<FJsonValueNull>());
			}
			Entry->SetBoolField(TEXT("effective_value"),
				bOverridden ? OwnSwitch : (bHasParent ? ParentSwitch : DefaultValue));
		}

		StaticSwitchArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	// Build response structure matching design doc
	TSharedPtr<FJsonObject> ParametersObj = MakeShared<FJsonObject>();
	ParametersObj->SetArrayField(TEXT("scalar"), ScalarArray);
	ParametersObj->SetArrayField(TEXT("vector"), VectorArray);
	ParametersObj->SetArrayField(TEXT("texture"), TextureArray);
	ParametersObj->SetArrayField(TEXT("static_switch"), StaticSwitchArray);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetObjectField(TEXT("parameters"), ParametersObj);
	Data->SetNumberField(TEXT("count"), ScalarArray.Num() + VectorArray.Num() + TextureArray.Num() + StaticSwitchArray.Num());

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialParamOps::GetParameter(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FString ParameterName;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath)
		|| !Params->TryGetStringField(TEXT("parameter_name"), ParameterName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: asset_path and parameter_name"));
	}

	FCortexCommandResult LoadError;
	UMaterialInterface* MaterialInterface = FCortexMaterialAssetOps::LoadMaterialInterface(AssetPath, LoadError);
	if (MaterialInterface == nullptr)
	{
		return LoadError;
	}

	FName ParamName(*ParameterName);

	// Try scalar
	float ScalarValue;
	if (MaterialInterface->GetScalarParameterValue(ParamName, ScalarValue))
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("name"), ParameterName);
		Data->SetStringField(TEXT("type"), TEXT("scalar"));
		Data->SetNumberField(TEXT("value"), ScalarValue);
		return FCortexCommandRouter::Success(Data);
	}

	// Try vector
	FLinearColor VectorValue;
	if (MaterialInterface->GetVectorParameterValue(ParamName, VectorValue))
	{
		TArray<TSharedPtr<FJsonValue>> ColorArray;
		ColorArray.Add(MakeShared<FJsonValueNumber>(VectorValue.R));
		ColorArray.Add(MakeShared<FJsonValueNumber>(VectorValue.G));
		ColorArray.Add(MakeShared<FJsonValueNumber>(VectorValue.B));
		ColorArray.Add(MakeShared<FJsonValueNumber>(VectorValue.A));

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("name"), ParameterName);
		Data->SetStringField(TEXT("type"), TEXT("vector"));
		Data->SetArrayField(TEXT("value"), ColorArray);
		return FCortexCommandRouter::Success(Data);
	}

	// Try texture
	UTexture* TextureValue = nullptr;
	if (MaterialInterface->GetTextureParameterValue(ParamName, TextureValue))
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("name"), ParameterName);
		Data->SetStringField(TEXT("type"), TEXT("texture"));
		if (TextureValue)
		{
			Data->SetStringField(TEXT("value"), TextureValue->GetPathName());
		}
		else
		{
			Data->SetStringField(TEXT("value"), TEXT(""));
		}
		return FCortexCommandRouter::Success(Data);
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::ParameterNotFound,
		FString::Printf(TEXT("Parameter not found: %s"), *ParameterName));
}

static FCortexCommandResult SetParameterImpl(const TSharedPtr<FJsonObject>& Params, bool bRefreshParentCache)
{
	FString AssetPath;
	FString ParameterName;
	FString ParameterType;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: asset_path"));
	}
	// Accept "name" as alias for "parameter_name"
	if (!Params->TryGetStringField(TEXT("parameter_name"), ParameterName))
	{
		if (!Params->TryGetStringField(TEXT("name"), ParameterName))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("Missing required param: parameter_name (or name)"));
		}
	}

	// Only instances can have parameters set
	FCortexCommandResult LoadError;
	UMaterialInstanceConstant* Instance = FCortexMaterialAssetOps::LoadInstance(AssetPath, LoadError);
	if (Instance == nullptr)
	{
		return LoadError;
	}

	FName ParamName(*ParameterName);
	UMaterialInterface* Parent = Instance->Parent;
	if (bRefreshParentCache)
	{
		RefreshParentParameterCacheInBatch(Parent);
	}

	const bool bHasExplicitType = Params->TryGetStringField(TEXT("parameter_type"), ParameterType);
	if (bHasExplicitType
		&& ParameterType != TEXT("scalar")
		&& ParameterType != TEXT("vector")
		&& ParameterType != TEXT("texture"))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidParameter,
			FString::Printf(TEXT("Unknown parameter type: %s"), *ParameterType));
	}

	FCortexParentParameterNames ParentParameters;
	CollectParentParameterNames(Parent, ParentParameters);
	const bool bHasScalar = FCortexParentParameterNames::Contains(ParentParameters.Scalar, ParameterName);
	const bool bHasVector = FCortexParentParameterNames::Contains(ParentParameters.Vector, ParameterName);
	const bool bHasTexture = FCortexParentParameterNames::Contains(ParentParameters.Texture, ParameterName);

	if (!bHasExplicitType)
	{
		if (bHasScalar)
		{
			ParameterType = TEXT("scalar");
		}
		else if (bHasVector)
		{
			ParameterType = TEXT("vector");
		}
		else if (bHasTexture)
		{
			ParameterType = TEXT("texture");
		}
	}

	if (!bHasScalar && !bHasVector && !bHasTexture)
	{
		TArray<FString> AvailableNames = ParentParameters.Scalar;
		for (const FString& Name : ParentParameters.Vector)
		{
			AvailableNames.AddUnique(Name);
		}
		for (const FString& Name : ParentParameters.Texture)
		{
			AvailableNames.AddUnique(Name);
		}
		AvailableNames.Sort();

		return FCortexCommandRouter::Error(
			CortexErrorCodes::ParameterNotFound,
			FString::Printf(
				TEXT("Parameter '%s' not found in parent material. Available: %s"),
				*ParameterName, *FormatParameterNameList(AvailableNames)));
	}

	const bool bTypeMatches =
		(ParameterType == TEXT("scalar") && bHasScalar)
		|| (ParameterType == TEXT("vector") && bHasVector)
		|| (ParameterType == TEXT("texture") && bHasTexture);
	if (!bTypeMatches)
	{
		TArray<FString> FoundTypes;
		if (bHasScalar)
		{
			FoundTypes.Add(TEXT("scalar"));
		}
		if (bHasVector)
		{
			FoundTypes.Add(TEXT("vector"));
		}
		if (bHasTexture)
		{
			FoundTypes.Add(TEXT("texture"));
		}

		const TArray<FString>& AvailableOfType =
			ParameterType == TEXT("scalar") ? ParentParameters.Scalar
			: ParameterType == TEXT("vector") ? ParentParameters.Vector
			: ParentParameters.Texture;

		return FCortexCommandRouter::Error(
			CortexErrorCodes::ParameterNotFound,
			FString::Printf(
				TEXT("Parameter '%s' is not a %s parameter on parent material (found as %s). Available %s parameters: %s"),
				*ParameterName,
				*ParameterType,
				*FString::Join(FoundTypes, TEXT(", ")),
				*ParameterType,
				*FormatParameterNameList(AvailableOfType)));
	}

	// Refusals below leave the transaction empty, so it records nothing. Instances saved by create_instance
	// are not transactional, and Modify() records nothing without the flag.
	FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Set Material Parameter")), !FCortexCommandRouter::IsInBatch());
	Instance->SetFlags(RF_Transactional);

	if (ParameterType == TEXT("scalar"))
	{
		if (!Params->HasField(TEXT("value")))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("Missing required param: value"));
		}

		double Value = 0.0;
		if (!Params->TryGetNumberField(TEXT("value"), Value))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidParameter, TEXT("Scalar value must be a number"));
		}

		Instance->Modify();
		Instance->SetScalarParameterValueEditorOnly(ParamName, static_cast<float>(Value));
		Instance->PostEditChange();
		Instance->MarkPackageDirty();
	}
	else if (ParameterType == TEXT("vector"))
	{
		if (!Params->HasField(TEXT("value")))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("Missing required param: value"));
		}

		FLinearColor Color = FLinearColor::Transparent;
		bool bParsedColor = false;

		const TArray<TSharedPtr<FJsonValue>>* ColorArray = nullptr;
		if (Params->TryGetArrayField(TEXT("value"), ColorArray) && ColorArray->Num() == 4)
		{
			Color = FLinearColor(
				(*ColorArray)[0]->AsNumber(),
				(*ColorArray)[1]->AsNumber(),
				(*ColorArray)[2]->AsNumber(),
				(*ColorArray)[3]->AsNumber()
			);
			bParsedColor = true;
		}
		else
		{
			const TSharedPtr<FJsonObject>* ColorObject = nullptr;
			if (Params->TryGetObjectField(TEXT("value"), ColorObject)
				&& ColorObject != nullptr
				&& (*ColorObject).IsValid()
				&& (*ColorObject)->TryGetNumberField(TEXT("R"), Color.R)
				&& (*ColorObject)->TryGetNumberField(TEXT("G"), Color.G)
				&& (*ColorObject)->TryGetNumberField(TEXT("B"), Color.B)
				&& (*ColorObject)->TryGetNumberField(TEXT("A"), Color.A))
			{
				bParsedColor = true;
			}
		}

		if (!bParsedColor)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidParameter,
				TEXT("Vector value must be [R, G, B, A] or {R,G,B,A}"));
		}

		Instance->Modify();
		Instance->SetVectorParameterValueEditorOnly(ParamName, Color);
		Instance->PostEditChange();
		Instance->MarkPackageDirty();
	}
	else if (ParameterType == TEXT("texture"))
	{
		if (!Params->HasField(TEXT("value")))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("Missing required param: value"));
		}

		FString TexturePath;
		if (!Params->TryGetStringField(TEXT("value"), TexturePath))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidParameter, TEXT("Texture value must be an asset path string"));
		}

		UTexture* Texture = nullptr;
		if (!TexturePath.IsEmpty())
		{
			// Guard LoadObject to prevent SkipPackage warnings
			FString PkgName = FPackageName::ObjectPathToPackageName(TexturePath);
			if (!FindPackage(nullptr, *PkgName) && !FPackageName::DoesPackageExist(PkgName))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::AssetNotFound,
					FString::Printf(TEXT("Texture not found: %s"), *TexturePath));
			}

			Texture = LoadObject<UTexture>(nullptr, *TexturePath);
			if (!Texture)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::AssetNotFound,
					FString::Printf(TEXT("Texture not found: %s"), *TexturePath));
			}
		}

		Instance->Modify();
		Instance->SetTextureParameterValueEditorOnly(ParamName, Texture);
		Instance->PostEditChange();
		Instance->MarkPackageDirty();
	}
	else
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidParameter,
			FString::Printf(TEXT("Unknown parameter type: %s"), *ParameterType));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("parameter_name"), ParameterName);
	Data->SetStringField(TEXT("parameter_type"), ParameterType);
	Data->SetBoolField(TEXT("success"), true);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialParamOps::SetParameter(const TSharedPtr<FJsonObject>& Params)
{
	return SetParameterImpl(Params, true);
}

FCortexCommandResult FCortexMaterialParamOps::SetParameters(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	const TArray<TSharedPtr<FJsonValue>>* ParametersArray = nullptr;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath)
		|| !Params->TryGetArrayField(TEXT("parameters"), ParametersArray))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: asset_path and parameters array"));
	}

	// Only instances can have parameters set
	FCortexCommandResult LoadError;
	UMaterialInstanceConstant* Instance = FCortexMaterialAssetOps::LoadInstance(AssetPath, LoadError);
	if (Instance == nullptr)
	{
		return LoadError;
	}

	if (ParametersArray->IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("parameters must contain at least one entry"));
	}

	// One undo step for every parameter this call sets.
	FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Set Material Parameters")), !FCortexCommandRouter::IsInBatch());
	RefreshParentParameterCacheInBatch(Instance->Parent);

	int32 SuccessCount = 0;
	TArray<FString> Errors;
	FString FirstErrorCode;

	for (const TSharedPtr<FJsonValue>& ParamValue : *ParametersArray)
	{
		const TSharedPtr<FJsonObject>* ParamObj = nullptr;
		if (!ParamValue->TryGetObject(ParamObj))
		{
			Errors.Add(TEXT("Invalid parameter object in array"));
			if (FirstErrorCode.IsEmpty())
			{
				FirstErrorCode = CortexErrorCodes::InvalidField;
			}
			continue;
		}

		// Build a params object for single set_parameter call
		TSharedPtr<FJsonObject> SingleParams = MakeShared<FJsonObject>();
		SingleParams->SetStringField(TEXT("asset_path"), AssetPath);

		// Copy all fields from the parameter object
		for (auto& Pair : (*ParamObj)->Values)
		{
			SingleParams->Values.Add(Pair.Key, Pair.Value);
		}

		FCortexCommandResult Result = SetParameterImpl(SingleParams, false);
		if (Result.bSuccess)
		{
			SuccessCount++;
		}
		else
		{
			Errors.Add(FString::Printf(TEXT("%s: %s"),
				*Result.ErrorCode, *Result.ErrorMessage));
			if (FirstErrorCode.IsEmpty())
			{
				FirstErrorCode = Result.ErrorCode;
			}
		}
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetNumberField(TEXT("success_count"), SuccessCount);
	Data->SetNumberField(TEXT("total_count"), ParametersArray->Num());

	if (Errors.Num() > 0)
	{
		TArray<TSharedPtr<FJsonValue>> ErrorsArray;
		for (const FString& Error : Errors)
		{
			ErrorsArray.Add(MakeShared<FJsonValueString>(Error));
		}
		Data->SetArrayField(TEXT("errors"), ErrorsArray);
	}

	if (SuccessCount == 0)
	{
		return FCortexCommandRouter::Error(
			FirstErrorCode,
			FString::Printf(TEXT("No parameters were set (%d failed)"), Errors.Num()),
			Data);
	}

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialParamOps::ResetParameter(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FString ParameterName;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath)
		|| !Params->TryGetStringField(TEXT("parameter_name"), ParameterName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: asset_path and parameter_name"));
	}

	// Only instances can have parameters reset
	FCortexCommandResult LoadError;
	UMaterialInstanceConstant* Instance = FCortexMaterialAssetOps::LoadInstance(AssetPath, LoadError);
	if (Instance == nullptr)
	{
		return LoadError;
	}

	FName ParamName(*ParameterName);
	bool bFound = false;

	// Refusals below leave the transaction empty, so it records nothing.
	FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Reset Material Parameter")), !FCortexCommandRouter::IsInBatch());
	Instance->SetFlags(RF_Transactional);

	// Try removing from scalar parameters
	for (int32 i = Instance->ScalarParameterValues.Num() - 1; i >= 0; --i)
	{
		if (Instance->ScalarParameterValues[i].ParameterInfo.Name == ParamName)
		{
			Instance->Modify();
			Instance->ScalarParameterValues.RemoveAt(i);
			bFound = true;
			break;
		}
	}

	// Try removing from vector parameters
	if (!bFound)
	{
		for (int32 i = Instance->VectorParameterValues.Num() - 1; i >= 0; --i)
		{
			if (Instance->VectorParameterValues[i].ParameterInfo.Name == ParamName)
			{
				Instance->Modify();
				Instance->VectorParameterValues.RemoveAt(i);
				bFound = true;
				break;
			}
		}
	}

	// Try removing from texture parameters
	if (!bFound)
	{
		for (int32 i = Instance->TextureParameterValues.Num() - 1; i >= 0; --i)
		{
			if (Instance->TextureParameterValues[i].ParameterInfo.Name == ParamName)
			{
				Instance->Modify();
				Instance->TextureParameterValues.RemoveAt(i);
				bFound = true;
				break;
			}
		}
	}

	if (!bFound)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::ParameterNotFound,
			FString::Printf(TEXT("Parameter not found: %s"), *ParameterName));
	}

	Instance->PostEditChange();
	Instance->MarkPackageDirty();

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("parameter_name"), ParameterName);
	Data->SetBoolField(TEXT("reset"), true);

	return FCortexCommandRouter::Success(Data);
}
