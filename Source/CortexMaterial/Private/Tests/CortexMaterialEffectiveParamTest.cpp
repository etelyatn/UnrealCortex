#include "Misc/AutomationTest.h"
#include "CortexEditorUtils.h"
#include "CortexMaterialCommandHandler.h"
#include "CortexTypes.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionStaticSwitchParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "HAL/FileManager.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialEffectiveParamTest,
	"Cortex.Material.EffectiveParam.ChildInstance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

namespace
{
/** Issue-377 instance-chain fixture. */
struct FIssue377EffectiveParamFixture
{
	FString Dir;
	FString MaterialPath;
	FString ParentPath;
	FString ChildPath;

	explicit FIssue377EffectiveParamFixture()
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
		Dir = FString::Printf(TEXT("/Game/Temp/CortexMatEffective_%s"), *Suffix);
		MaterialPath = FString::Printf(TEXT("%s/M_Effective_%s"), *Dir, *Suffix);
		ParentPath = FString::Printf(TEXT("%s/MI_Parent_%s"), *Dir, *Suffix);
		ChildPath = FString::Printf(TEXT("%s/MI_Child_%s"), *Dir, *Suffix);
	}

	FString MaterialObjectPath() const
	{
		return FString::Printf(TEXT("%s.%s"), *MaterialPath, *FPackageName::GetShortName(MaterialPath));
	}

	FString ParentObjectPath() const
	{
		return FString::Printf(TEXT("%s.%s"), *ParentPath, *FPackageName::GetShortName(ParentPath));
	}

	FString ChildObjectPath() const
	{
		return FString::Printf(TEXT("%s.%s"), *ChildPath, *FPackageName::GetShortName(ChildPath));
	}

	~FIssue377EffectiveParamFixture()
	{
		TArray<UObject*> Assets;
		if (UMaterialInstanceConstant* Child = FindObject<UMaterialInstanceConstant>(nullptr, *ChildObjectPath()))
		{
			Assets.Add(Child);
		}
		if (UMaterialInstanceConstant* Parent = FindObject<UMaterialInstanceConstant>(nullptr, *ParentObjectPath()))
		{
			Assets.Add(Parent);
		}
		if (UMaterial* Material = FindObject<UMaterial>(nullptr, *MaterialObjectPath()))
		{
			Assets.Add(Material);
		}
		if (Assets.Num() > 0)
		{
			FCortexEditorUtils::DeleteLoadedAssets(Assets);
		}
		IFileManager::Get().DeleteDirectory(
			*FPackageName::LongPackageNameToFilename(Dir), false, true);
	}
};

const TSharedPtr<FJsonObject>* FindParameterEntry(
	const FCortexCommandResult& Result,
	const TCHAR* Type,
	const TCHAR* Name)
{
	if (!Result.Data.IsValid())
	{
		return nullptr;
	}

	const TSharedPtr<FJsonObject>* Parameters = nullptr;
	if (!Result.Data->TryGetObjectField(TEXT("parameters"), Parameters) || Parameters == nullptr)
	{
		return nullptr;
	}

	const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
	if (!(*Parameters)->TryGetArrayField(Type, Entries) || Entries == nullptr)
	{
		return nullptr;
	}

	for (const TSharedPtr<FJsonValue>& Value : *Entries)
	{
		const TSharedPtr<FJsonObject>* Entry = nullptr;
		if (!Value.IsValid() || !Value->TryGetObject(Entry) || Entry == nullptr)
		{
			continue;
		}
		FString EntryName;
		if ((*Entry)->TryGetStringField(TEXT("name"), EntryName) && EntryName.Equals(Name))
		{
			return Entry;
		}
	}

	return nullptr;
}

void AddParameterNode(
	FCortexMaterialCommandHandler& Handler,
	const FString& MaterialPath,
	const TCHAR* ClassName,
	const TCHAR* ParameterName,
	const TCHAR* OutputInput)
{
	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MaterialPath);
	AddParams->SetStringField(TEXT("expression_class"), ClassName);
	const FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
	if (!AddResult.bSuccess || !AddResult.Data.IsValid())
	{
		return;
	}

	FString NodeId;
	AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	if (NodeId.IsEmpty())
	{
		return;
	}

	TSharedPtr<FJsonObject> NameParams = MakeShared<FJsonObject>();
	NameParams->SetStringField(TEXT("asset_path"), MaterialPath);
	NameParams->SetStringField(TEXT("node_id"), NodeId);
	NameParams->SetStringField(TEXT("property_name"), TEXT("ParameterName"));
	NameParams->SetStringField(TEXT("value"), ParameterName);
	Handler.Execute(TEXT("set_node_property"), NameParams);

	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), MaterialPath);
	ConnectParams->SetStringField(TEXT("source_node"), NodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), OutputInput);
	Handler.Execute(TEXT("connect"), ConnectParams);
}
}

bool FCortexMaterialEffectiveParamTest::RunTest(const FString& Parameters)
{
	FCortexMaterialCommandHandler Handler;
	FIssue377EffectiveParamFixture Fixture;

	TSharedPtr<FJsonObject> CreateMaterialParams = MakeShared<FJsonObject>();
	CreateMaterialParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateMaterialParams->SetStringField(TEXT("name"), FPackageName::GetShortName(Fixture.MaterialPath));
	const FCortexCommandResult CreateMaterial = Handler.Execute(TEXT("create_material"), CreateMaterialParams);
	TestTrue(TEXT("material creation succeeds"), CreateMaterial.bSuccess);

	AddParameterNode(Handler, Fixture.MaterialPath,
		TEXT("MaterialExpressionScalarParameter"), TEXT("Roughness"), TEXT("Roughness"));
	AddParameterNode(Handler, Fixture.MaterialPath,
		TEXT("MaterialExpressionVectorParameter"), TEXT("Color"), TEXT("BaseColor"));
	AddParameterNode(Handler, Fixture.MaterialPath,
		TEXT("MaterialExpressionStaticSwitchParameter"), TEXT("UseDetail"), TEXT("Metallic"));
	AddParameterNode(Handler, Fixture.MaterialPath,
		TEXT("MaterialExpressionTextureSampleParameter2D"), TEXT("Tex"), TEXT("EmissiveColor"));

	// Set defaults through the node property route; the parsed material supplies the expression ids.
	if (const UMaterial* Material = FindObject<UMaterial>(nullptr, *Fixture.MaterialObjectPath()))
	{
		for (const TObjectPtr<UMaterialExpression>& Expression : Material->GetEditorOnlyData()->ExpressionCollection.Expressions)
		{
			if (Expression == nullptr)
			{
				continue;
			}
			if (Expression->IsA<UMaterialExpressionScalarParameter>())
			{
				TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
				Params->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
				Params->SetStringField(TEXT("node_id"), Expression->GetName());
				Params->SetStringField(TEXT("property_name"), TEXT("DefaultValue"));
				Params->SetNumberField(TEXT("value"), 0.4);
				Handler.Execute(TEXT("set_node_property"), Params);
			}
			else if (Expression->IsA<UMaterialExpressionVectorParameter>())
			{
				TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
				Params->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
				Params->SetStringField(TEXT("node_id"), Expression->GetName());
				Params->SetStringField(TEXT("property_name"), TEXT("DefaultValue"));
				TSharedPtr<FJsonObject> DefaultColor = MakeShared<FJsonObject>();
				DefaultColor->SetNumberField(TEXT("R"), 1.0);
				DefaultColor->SetNumberField(TEXT("G"), 1.0);
				DefaultColor->SetNumberField(TEXT("B"), 1.0);
				DefaultColor->SetNumberField(TEXT("A"), 1.0);
				Params->SetObjectField(TEXT("value"), DefaultColor);
				TestTrue(TEXT("vector parameter default is set"),
					Handler.Execute(TEXT("set_node_property"), Params).bSuccess);
			}
			else if (Expression->IsA<UMaterialExpressionTextureSampleParameter2D>())
			{
				TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
				Params->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
				Params->SetStringField(TEXT("node_id"), Expression->GetName());
				Params->SetStringField(TEXT("property_name"), TEXT("Texture"));
				Params->SetStringField(TEXT("value"), TEXT("/Engine/EngineResources/DefaultTexture"));
				Handler.Execute(TEXT("set_node_property"), Params);
			}
		}
	}

	if (UMaterial* Material = FindObject<UMaterial>(nullptr, *Fixture.MaterialObjectPath()))
	{
		Material->UpdateCachedExpressionData();
	}

	// Create the parent instance and override the scalar.
	TSharedPtr<FJsonObject> CreateParentParams = MakeShared<FJsonObject>();
	CreateParentParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateParentParams->SetStringField(TEXT("name"), FPackageName::GetShortName(Fixture.ParentPath));
	CreateParentParams->SetStringField(TEXT("parent_material"), Fixture.MaterialPath);
	const FCortexCommandResult CreateParent = Handler.Execute(TEXT("create_instance"), CreateParentParams);
	TestTrue(TEXT("parent instance creation succeeds"), CreateParent.bSuccess);

	TSharedPtr<FJsonObject> SetScalarParams = MakeShared<FJsonObject>();
	SetScalarParams->SetStringField(TEXT("asset_path"), Fixture.ParentPath);
	SetScalarParams->SetStringField(TEXT("parameter_name"), TEXT("Roughness"));
	SetScalarParams->SetStringField(TEXT("parameter_type"), TEXT("scalar"));
	SetScalarParams->SetNumberField(TEXT("value"), 0.3);
	const FCortexCommandResult SetScalar = Handler.Execute(TEXT("set_parameter"), SetScalarParams);
	TestTrue(TEXT("parent scalar override succeeds"), SetScalar.bSuccess);

	TSharedPtr<FJsonObject> CreateChildParams = MakeShared<FJsonObject>();
	CreateChildParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateChildParams->SetStringField(TEXT("name"), FPackageName::GetShortName(Fixture.ChildPath));
	CreateChildParams->SetStringField(TEXT("parent_material"), Fixture.ParentPath);
	const FCortexCommandResult CreateChild = Handler.Execute(TEXT("create_instance"), CreateChildParams);
	TestTrue(TEXT("child instance creation succeeds"), CreateChild.bSuccess);

	// Author the static switch on the parent after the child exists: SetParentEditorOnly may
	// ConditionalPostLoad the parent, so this keeps the fixture's engine-authored override stable.
	if (UMaterialInstanceConstant* Parent = FindObject<UMaterialInstanceConstant>(
		nullptr, *Fixture.ParentObjectPath()))
	{
		TArray<FMaterialParameterInfo> SwitchInfos;
		TArray<FGuid> SwitchGuids;
		Parent->GetAllStaticSwitchParameterInfo(SwitchInfos, SwitchGuids);
		for (int32 Index = 0; Index < SwitchInfos.Num(); ++Index)
		{
			if (SwitchInfos[Index].Name == TEXT("UseDetail"))
			{
				FMaterialInstanceParameterUpdateContext UpdateContext(Parent);
				FMaterialParameterMetadata SwitchValue;
				SwitchValue.Value = FMaterialParameterValue(true);
				UpdateContext.SetParameterValueEditorOnly(SwitchInfos[Index], SwitchValue);
				UpdateContext.SetForceStaticPermutationUpdate(true);
				Parent->MarkPackageDirty();
				break;
			}
		}

		bool bParentSwitch = false;
		FGuid ParentSwitchGuid;
		const bool bFoundSwitch = Parent->GetStaticSwitchParameterValue(
			FMaterialParameterInfo(TEXT("UseDetail")), bParentSwitch, ParentSwitchGuid);
		TestTrue(TEXT("parent static-switch fixture reports an override"), bFoundSwitch && bParentSwitch);
	}

	TSharedPtr<FJsonObject> SetVectorParams = MakeShared<FJsonObject>();
	SetVectorParams->SetStringField(TEXT("asset_path"), Fixture.ChildPath);
	SetVectorParams->SetStringField(TEXT("parameter_name"), TEXT("Color"));
	SetVectorParams->SetStringField(TEXT("parameter_type"), TEXT("vector"));
	TArray<TSharedPtr<FJsonValue>> ColorValue;
	ColorValue.Add(MakeShared<FJsonValueNumber>(0.2));
	ColorValue.Add(MakeShared<FJsonValueNumber>(0.4));
	ColorValue.Add(MakeShared<FJsonValueNumber>(0.6));
	ColorValue.Add(MakeShared<FJsonValueNumber>(1.0));
	SetVectorParams->SetArrayField(TEXT("value"), ColorValue);
	const FCortexCommandResult SetVector = Handler.Execute(TEXT("set_parameter"), SetVectorParams);
	TestTrue(TEXT("child vector override succeeds"), SetVector.bSuccess);

	UMaterialInstanceConstant* Child =
		FindObject<UMaterialInstanceConstant>(nullptr, *Fixture.ChildObjectPath());
	UMaterialInstanceConstant* Parent =
		FindObject<UMaterialInstanceConstant>(nullptr, *Fixture.ParentObjectPath());
	if (Child != nullptr && Parent != nullptr)
	{
		TestTrue(TEXT("child parent is the parent instance"), Child->Parent == Parent);
		bool bSwitchNow = false;
		FGuid SwitchNowGuid;
		TestTrue(TEXT("parent static switch is still true after child creation"),
			Parent->GetStaticSwitchParameterValue(FMaterialParameterInfo(TEXT("UseDetail")), bSwitchNow, SwitchNowGuid)
			&& bSwitchNow);
	}

	TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>();
	ListParams->SetStringField(TEXT("asset_path"), Fixture.ChildPath);
	const FCortexCommandResult List = Handler.Execute(TEXT("list_parameters"), ListParams);
	TestTrue(TEXT("list_parameters succeeds"), List.bSuccess);

	if (const TSharedPtr<FJsonObject>* Scalar = FindParameterEntry(List, TEXT("scalar"), TEXT("Roughness")))
	{
		bool bOverridden = true;
		(*Scalar)->TryGetBoolField(TEXT("is_overridden"), bOverridden);
		TestFalse(TEXT("inherited scalar is not overridden on the child"), bOverridden);

		double ParentValue = 0.0;
		TestTrue(TEXT("scalar parent_value is present"), (*Scalar)->TryGetNumberField(TEXT("parent_value"), ParentValue));
		TestEqual(TEXT("scalar parent_value is the parent override"), static_cast<float>(ParentValue), 0.3f);

		double EffectiveValue = 0.0;
		TestTrue(TEXT("scalar effective_value is present"), (*Scalar)->TryGetNumberField(TEXT("effective_value"), EffectiveValue));
		TestEqual(TEXT("scalar effective_value follows the parent"), static_cast<float>(EffectiveValue), 0.3f);

		double DefaultValue = 0.0;
		TestTrue(TEXT("scalar default_value is present"), (*Scalar)->TryGetNumberField(TEXT("default_value"), DefaultValue));
		TestEqual(TEXT("scalar default_value follows the inherited chain"), static_cast<float>(DefaultValue), 0.3f);
	}

	if (const TSharedPtr<FJsonObject>* Vector = FindParameterEntry(List, TEXT("vector"), TEXT("Color")))
	{
		bool bOverridden = false;
		(*Vector)->TryGetBoolField(TEXT("is_overridden"), bOverridden);
		TestTrue(TEXT("child vector override is overridden"), bOverridden);

		const TArray<TSharedPtr<FJsonValue>>* ParentColor = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* DefaultColor = nullptr;
		TestTrue(TEXT("vector parent_value is present"),
			(*Vector)->TryGetArrayField(TEXT("parent_value"), ParentColor) && ParentColor);
		TestTrue(TEXT("vector default_value is present"),
			(*Vector)->TryGetArrayField(TEXT("default_value"), DefaultColor) && DefaultColor);
		if (ParentColor && DefaultColor && ParentColor->Num() == 4 && DefaultColor->Num() == 4)
		{
			for (int32 Component = 0; Component < 4; ++Component)
			{
				TestEqual(*FString::Printf(TEXT("inherited vector component %d equals the chain default"), Component),
					static_cast<float>((*ParentColor)[Component]->AsNumber()),
					static_cast<float>((*DefaultColor)[Component]->AsNumber()));
			}
		}

		const TArray<TSharedPtr<FJsonValue>>* CurrentColor = nullptr;
		TestTrue(TEXT("vector current_value is present"),
			(*Vector)->TryGetArrayField(TEXT("current_value"), CurrentColor) && CurrentColor);
		if (CurrentColor && CurrentColor->Num() == 4)
		{
			TestEqual(TEXT("vector current_value is the child override"),
				static_cast<float>((*CurrentColor)[1]->AsNumber()), 0.4f);
		}
	}

	if (const TSharedPtr<FJsonObject>* Texture = FindParameterEntry(List, TEXT("texture"), TEXT("Tex")))
	{
		bool bOverridden = true;
		(*Texture)->TryGetBoolField(TEXT("is_overridden"), bOverridden);
		TestFalse(TEXT("inherited texture is not overridden on the child"), bOverridden);

		FString ParentValue;
		TestTrue(TEXT("texture parent_value is present"),
			(*Texture)->TryGetStringField(TEXT("parent_value"), ParentValue));
		TestTrue(TEXT("texture parent_value is the default texture"),
			ParentValue.Contains(TEXT("DefaultTexture")));
	}

	if (const TSharedPtr<FJsonObject>* StaticSwitch =
		FindParameterEntry(List, TEXT("static_switch"), TEXT("UseDetail")))
	{
		bool bOverridden = true;
		(*StaticSwitch)->TryGetBoolField(TEXT("is_overridden"), bOverridden);
		TestFalse(TEXT("inherited static switch is not overridden on the child"), bOverridden);

		bool bParentValue = false;
		TestTrue(TEXT("static switch parent_value is present"),
			(*StaticSwitch)->TryGetBoolField(TEXT("parent_value"), bParentValue));
		TestTrue(TEXT("static switch parent_value is the parent override"), bParentValue);
	}

	TSharedPtr<FJsonObject> GetChildParams = MakeShared<FJsonObject>();
	GetChildParams->SetStringField(TEXT("asset_path"), Fixture.ChildPath);
	const FCortexCommandResult GetChild = Handler.Execute(TEXT("get_instance"), GetChildParams);
	TestTrue(TEXT("get_instance succeeds on the child"), GetChild.bSuccess);
	if (GetChild.Data.IsValid())
	{
		const TSharedPtr<FJsonObject>* Overrides = nullptr;
		if (GetChild.Data->TryGetObjectField(TEXT("overrides"), Overrides) && Overrides)
		{
			const TArray<TSharedPtr<FJsonValue>>* Scalars = nullptr;
			(*Overrides)->TryGetArrayField(TEXT("scalar"), Scalars);
			TestTrue(TEXT("child has no own scalar override"), Scalars && Scalars->Num() == 0);

			const TArray<TSharedPtr<FJsonValue>>* Vectors = nullptr;
			(*Overrides)->TryGetArrayField(TEXT("vector"), Vectors);
			TestTrue(TEXT("child reports its own vector override"), Vectors && Vectors->Num() == 1);

			const TArray<TSharedPtr<FJsonValue>>* Switches = nullptr;
			TestTrue(TEXT("static_switch overrides section is present"),
				(*Overrides)->TryGetArrayField(TEXT("static_switch"), Switches) && Switches);
			TestTrue(TEXT("child has no own static-switch override"), Switches && Switches->Num() == 0);
		}
	}

	TSharedPtr<FJsonObject> GetParentParams = MakeShared<FJsonObject>();
	GetParentParams->SetStringField(TEXT("asset_path"), Fixture.ParentPath);
	const FCortexCommandResult GetParent = Handler.Execute(TEXT("get_instance"), GetParentParams);
	TestTrue(TEXT("get_instance succeeds on the parent"), GetParent.bSuccess);
	if (GetParent.Data.IsValid())
	{
		const TSharedPtr<FJsonObject>* Overrides = nullptr;
		if (GetParent.Data->TryGetObjectField(TEXT("overrides"), Overrides) && Overrides)
		{
			const TArray<TSharedPtr<FJsonValue>>* Switches = nullptr;
			if ((*Overrides)->TryGetArrayField(TEXT("static_switch"), Switches) && Switches)
			{
				TestEqual(TEXT("parent reports its static-switch override"), Switches->Num(), 1);
			}
		}
	}

	return true;
}
