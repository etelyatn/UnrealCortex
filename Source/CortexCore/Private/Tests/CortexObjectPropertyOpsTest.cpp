// Issue 375: generic reflected-property access (object.describe/get/set) for any loaded UObject.

#include "Misc/AutomationTest.h"

#include "Animation/AnimSequence.h"
#include "Components/LightComponent.h"
#include "CortexCommandRouter.h"
#include "CortexObjectCommandHandler.h"
#include "CortexObjectPropertyOpsTestTypes.h"
#include "CortexSettings.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/PointLight.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "CortexTestRetire.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace
{
	FCortexCommandResult ExecuteObjectCommand(
		FCortexCommandRouter& Router,
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params)
	{
		return Router.Execute(FString::Printf(TEXT("object.%s"), *Command), Params);
	}

	TUniquePtr<FCortexCommandRouter> MakeObjectRouter()
	{
		TUniquePtr<FCortexCommandRouter> Router = MakeUnique<FCortexCommandRouter>();
		Router->RegisterDomain(
			TEXT("object"),
			TEXT("Cortex Object"),
			TEXT("1.0.0"),
			MakeShared<FCortexObjectCommandHandler>());
		return Router;
	}

	UCortexObjectTestDataAsset* CreateTestDataAsset(const TCHAR* Suffix, UPackage*& OutPackage)
	{
		const FString PackageName = FString::Printf(TEXT("/Temp/CortexObjectOps_%s"), Suffix);
		OutPackage = CreatePackage(*PackageName);
		UCortexObjectTestDataAsset* Asset = NewObject<UCortexObjectTestDataAsset>(
			OutPackage,
			MakeUniqueObjectName(OutPackage, UCortexObjectTestDataAsset::StaticClass()),
			RF_Public | RF_Standalone | RF_Transactional);
		Asset->NestedArray.SetNum(3);
		Asset->NestedArray[0].Number = 1;
		Asset->NestedArray[1].Number = 2;
		Asset->NestedArray[2].Number = 3;
		return Asset;
	}


	struct FScopedTestAsset
	{
		UCortexObjectTestDataAsset* Asset = nullptr;
		UPackage* Package = nullptr;

		~FScopedTestAsset()
		{
			if (Asset != nullptr)
			{
				Asset->MarkAsGarbage();
			}
			if (Package != nullptr)
			{
				CortexTest::Retire(Package);
			}
		}
	};

	TSharedPtr<FJsonObject> MakeSetParams(
		const UObject* Object,
		const FString& PropertyPath,
		const TSharedPtr<FJsonValue>& Value)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("object_path"), Object->GetPathName());
		Params->SetStringField(TEXT("property_path"), PropertyPath);
		Params->SetField(TEXT("value"), Value);
		return Params;
	}

	TSharedPtr<FJsonObject> MakeStringSetParams(
		const UObject* Object,
		const FString& PropertyPath,
		const FString& Value)
	{
		return MakeSetParams(Object, PropertyPath, MakeShared<FJsonValueString>(Value));
	}

	TSharedPtr<FJsonObject> FindPropertyRow(const FCortexCommandResult& Result, const FString& Path)
	{
		const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
		if (!Result.bSuccess || !Result.Data.IsValid()
			|| !Result.Data->TryGetArrayField(TEXT("properties"), Rows) || Rows == nullptr)
		{
			return nullptr;
		}

		for (const TSharedPtr<FJsonValue>& Value : *Rows)
		{
			const TSharedPtr<FJsonObject>* Row = nullptr;
			FString RowPath;
			if (Value.IsValid() && Value->TryGetObject(Row) && Row != nullptr
				&& (*Row)->TryGetStringField(TEXT("path"), RowPath) && RowPath == Path)
			{
				return *Row;
			}
		}

		return nullptr;
	}

	void TestPropertyRow(
		FAutomationTestBase& Test,
		const FCortexCommandResult& Result,
		const FString& Path,
		const FString& ExpectedCategory)
	{
		const TSharedPtr<FJsonObject> Row = FindPropertyRow(Result, Path);
		Test.TestTrue(FString::Printf(TEXT("describe lists %s"), *Path), Row.IsValid());
		if (!Row.IsValid())
		{
			return;
		}

		FString Category;
		FString Type;
		bool bEditable = false;
		Test.TestTrue(FString::Printf(TEXT("%s reports a category"), *Path),
			Row->TryGetStringField(TEXT("category"), Category));
		Test.TestEqual(FString::Printf(TEXT("%s category"), *Path), Category, ExpectedCategory);
		Test.TestTrue(FString::Printf(TEXT("%s reports a type"), *Path),
			Row->TryGetStringField(TEXT("type"), Type));
		Test.TestFalse(FString::Printf(TEXT("%s type is non-empty"), *Path), Type.IsEmpty());
		Test.TestTrue(FString::Printf(TEXT("%s reports editability"), *Path),
			Row->TryGetBoolField(TEXT("editable"), bEditable));
		Test.TestTrue(FString::Printf(TEXT("%s is editable"), *Path), bEditable);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectDescribeComponentTest,
	"Cortex.Core.Object.Describe.Component",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectDescribeComponentTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (World == nullptr)
	{
		AddInfo(TEXT("No editor world available - skipping"));
		return true;
	}

	APointLight* Light = World->SpawnActor<APointLight>(APointLight::StaticClass(), FTransform::Identity);
	if (Light == nullptr || Light->GetLightComponent() == nullptr)
	{
		AddError(TEXT("Failed to spawn a PointLight with a light component"));
		return false;
	}

	ULightComponent* Component = Light->GetLightComponent();
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("object_path"), Component->GetPathName());
	Params->SetNumberField(TEXT("depth"), 2);
	Params->SetNumberField(TEXT("max_properties"), 2000);

	const FCortexCommandResult Result = ExecuteObjectCommand(*Router, TEXT("describe"), Params);
	TestTrue(TEXT("describe succeeds"), Result.bSuccess);
	if (Result.bSuccess)
	{
		const TSharedPtr<FJsonObject> RelativeRow = FindPropertyRow(Result, TEXT("RelativeLocation"));
		TestPropertyRow(*this, Result, TEXT("RelativeLocation"), TEXT("Transform"));
		TestPropertyRow(*this, Result, TEXT("Mobility"), TEXT("Mobility"));
		TestPropertyRow(*this, Result, TEXT("bVisible"), TEXT("Rendering"));

		FString RelativeValue;
		TestTrue(TEXT("RelativeLocation exports its engine text value"),
			RelativeRow.IsValid() && RelativeRow->TryGetStringField(TEXT("value"), RelativeValue));
		TestTrue(TEXT("RelativeLocation value is a vector struct"), RelativeValue.StartsWith(TEXT("(")));
	}
	else
	{
		AddError(FString::Printf(TEXT("describe failed: %s"), *Result.ErrorMessage));
	}

	Light->Destroy();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectDescribeLimitsTest,
	"Cortex.Core.Object.Describe.Limits",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectDescribeLimitsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = nullptr;
	UCortexObjectTestDataAsset* Asset = CreateTestDataAsset(TEXT("DescribeLimits"), Package);
	FScopedTestAsset Cleanup{Asset, Package};
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	TSharedPtr<FJsonObject> LimitParams = MakeShared<FJsonObject>();
	LimitParams->SetStringField(TEXT("object_path"), Asset->GetPathName());
	LimitParams->SetNumberField(TEXT("max_properties"), 3);

	const FCortexCommandResult LimitResult = ExecuteObjectCommand(*Router, TEXT("describe"), LimitParams);
	TestTrue(TEXT("capped describe succeeds"), LimitResult.bSuccess);
	if (LimitResult.bSuccess && LimitResult.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
		TestTrue(TEXT("capped describe returns properties"),
			LimitResult.Data->TryGetArrayField(TEXT("properties"), Rows) && Rows != nullptr);
		if (Rows != nullptr)
		{
			TestEqual(TEXT("max_properties caps the rows"), Rows->Num(), 3);
		}
		bool bTruncated = false;
		TestTrue(TEXT("capped describe reports truncation"),
			LimitResult.Data->TryGetBoolField(TEXT("truncated"), bTruncated));
		TestTrue(TEXT("truncated is true"), bTruncated);
	}

	TSharedPtr<FJsonObject> FilterParams = MakeShared<FJsonObject>();
	FilterParams->SetStringField(TEXT("object_path"), Asset->GetPathName());
	FilterParams->SetNumberField(TEXT("depth"), 2);
	FilterParams->SetStringField(TEXT("filter"), TEXT("Nested"));

	const FCortexCommandResult FilterResult = ExecuteObjectCommand(*Router, TEXT("describe"), FilterParams);
	TestTrue(TEXT("filtered describe succeeds"), FilterResult.bSuccess);
	if (FilterResult.bSuccess && FilterResult.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
		FilterResult.Data->TryGetArrayField(TEXT("properties"), Rows);
		if (Rows != nullptr)
		{
			TestTrue(TEXT("filter returns at least one row"), Rows->Num() > 0);
			for (const TSharedPtr<FJsonValue>& RowValue : *Rows)
			{
				const TSharedPtr<FJsonObject>* Row = nullptr;
				FString Path;
				if (RowValue.IsValid() && RowValue->TryGetObject(Row) && Row != nullptr
					&& (*Row)->TryGetStringField(TEXT("path"), Path))
				{
					TestTrue(FString::Printf(TEXT("filtered path %s matches"), *Path),
						Path.Contains(TEXT("Nested"), ESearchCase::IgnoreCase));
				}
			}
		}
		TestTrue(TEXT("filter exposes a struct member"),
			FindPropertyRow(FilterResult, TEXT("Nested.Number")).IsValid());
		TestTrue(TEXT("filter exposes an array element member"),
			FindPropertyRow(FilterResult, TEXT("NestedArray[2].Number")).IsValid());
	}

	TSharedPtr<FJsonObject> BadDepthParams = MakeShared<FJsonObject>();
	BadDepthParams->SetStringField(TEXT("object_path"), Asset->GetPathName());
	BadDepthParams->SetNumberField(TEXT("depth"), 9);
	const FCortexCommandResult BadDepth = ExecuteObjectCommand(*Router, TEXT("describe"), BadDepthParams);
	TestFalse(TEXT("out-of-range depth is refused"), BadDepth.bSuccess);
	TestEqual(TEXT("out-of-range depth error code"), BadDepth.ErrorCode, TEXT("INVALID_FIELD"));

	TSharedPtr<FJsonObject> BadCountParams = MakeShared<FJsonObject>();
	BadCountParams->SetStringField(TEXT("object_path"), Asset->GetPathName());
	BadCountParams->SetNumberField(TEXT("max_properties"), 0);
	const FCortexCommandResult BadCount = ExecuteObjectCommand(*Router, TEXT("describe"), BadCountParams);
	TestFalse(TEXT("out-of-range max_properties is refused"), BadCount.bSuccess);
	TestEqual(TEXT("out-of-range max_properties error code"), BadCount.ErrorCode, TEXT("INVALID_FIELD"));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetScalarTest,
	"Cortex.Core.Object.Set.Scalar",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetScalarTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = nullptr;
	UCortexObjectTestDataAsset* Asset = CreateTestDataAsset(TEXT("SetScalar"), Package);
	FScopedTestAsset Cleanup{Asset, Package};
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	const FCortexCommandResult Result = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeSetParams(Asset, TEXT("Scalar"), MakeShared<FJsonValueNumber>(42)));
	TestTrue(TEXT("scalar set succeeds"), Result.bSuccess);
	if (Result.bSuccess && Result.Data.IsValid())
	{
		FString OldValue;
		FString NewValue;
		bool bApplied = false;
		TestTrue(TEXT("scalar set reports old"), Result.Data->TryGetStringField(TEXT("old"), OldValue));
		TestTrue(TEXT("scalar set reports new"), Result.Data->TryGetStringField(TEXT("new"), NewValue));
		TestTrue(TEXT("scalar set reports applied"), Result.Data->TryGetBoolField(TEXT("applied"), bApplied));
		TestEqual(TEXT("scalar old value"), OldValue, TEXT("1"));
		TestEqual(TEXT("scalar new value"), NewValue, TEXT("42"));
		TestTrue(TEXT("scalar was applied"), bApplied);
	}
	else if (!Result.bSuccess)
	{
		AddError(FString::Printf(TEXT("set failed: %s"), *Result.ErrorMessage));
	}
	TestEqual(TEXT("scalar live value"), Asset->Scalar, 42);

	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("object_path"), Asset->GetPathName());
	GetParams->SetStringField(TEXT("property_path"), TEXT("Scalar"));
	const FCortexCommandResult GetResult = ExecuteObjectCommand(*Router, TEXT("get"), GetParams);
	TestTrue(TEXT("scalar get succeeds"), GetResult.bSuccess);
	if (GetResult.bSuccess && GetResult.Data.IsValid())
	{
		TestEqual(TEXT("scalar get value"), GetResult.Data->GetStringField(TEXT("value")), TEXT("42"));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetStructTest,
	"Cortex.Core.Object.Set.StructMember",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetStructTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = nullptr;
	UCortexObjectTestDataAsset* Asset = CreateTestDataAsset(TEXT("SetStruct"), Package);
	FScopedTestAsset Cleanup{Asset, Package};
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	const FCortexCommandResult MemberResult = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeSetParams(Asset, TEXT("Nested.Number"), MakeShared<FJsonValueNumber>(3)));
	TestTrue(TEXT("struct member set succeeds"), MemberResult.bSuccess);
	if (!MemberResult.bSuccess)
	{
		AddError(FString::Printf(TEXT("struct member set failed: %s"), *MemberResult.ErrorMessage));
	}
	TestEqual(TEXT("struct member live value"), Asset->Nested.Number, 3);

	TSharedPtr<FJsonObject> WholeStruct = MakeShared<FJsonObject>();
	WholeStruct->SetNumberField(TEXT("Number"), 4);
	WholeStruct->SetStringField(TEXT("Label"), TEXT("nested"));
	const FCortexCommandResult WholeResult = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeSetParams(Asset, TEXT("Nested"), MakeShared<FJsonValueObject>(WholeStruct)));
	TestTrue(TEXT("whole struct set succeeds"), WholeResult.bSuccess);
	if (!WholeResult.bSuccess)
	{
		AddError(FString::Printf(TEXT("whole struct set failed: %s"), *WholeResult.ErrorMessage));
	}
	TestEqual(TEXT("whole struct Number"), Asset->Nested.Number, 4);
	TestEqual(TEXT("whole struct Label"), Asset->Nested.Label, TEXT("nested"));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetEnumTest,
	"Cortex.Core.Object.Set.Enum",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetEnumTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = nullptr;
	UCortexObjectTestDataAsset* Asset = CreateTestDataAsset(TEXT("SetEnum"), Package);
	FScopedTestAsset Cleanup{Asset, Package};
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	const FCortexCommandResult Result = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeStringSetParams(Asset, TEXT("EnumValue"), TEXT("Two")));
	TestTrue(TEXT("enum set succeeds"), Result.bSuccess);
	if (!Result.bSuccess)
	{
		AddError(FString::Printf(TEXT("enum set failed: %s"), *Result.ErrorMessage));
	}
	TestTrue(TEXT("enum live value"), Asset->EnumValue == ECortexObjectTestEnum::Two);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetObjectRefTest,
	"Cortex.Core.Object.Set.ObjectRef",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetObjectRefTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = nullptr;
	UCortexObjectTestDataAsset* Asset = CreateTestDataAsset(TEXT("SetObjectRef"), Package);
	FScopedTestAsset Cleanup{Asset, Package};
	UCortexObjectTestDataAsset* Target = NewObject<UCortexObjectTestDataAsset>(
		Package, TEXT("CortexObjectRefTarget"), RF_Transactional);
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	const FCortexCommandResult Result = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeStringSetParams(Asset, TEXT("ObjectRef"), Target->GetPathName()));
	TestTrue(TEXT("object reference set succeeds"), Result.bSuccess);
	if (!Result.bSuccess)
	{
		AddError(FString::Printf(TEXT("object reference set failed: %s"), *Result.ErrorMessage));
	}
	TestTrue(TEXT("object reference live value"), Asset->ObjectRef == Target);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetArrayElementTest,
	"Cortex.Core.Object.Set.ArrayElement",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetArrayElementTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = nullptr;
	UCortexObjectTestDataAsset* Asset = CreateTestDataAsset(TEXT("SetArrayElement"), Package);
	FScopedTestAsset Cleanup{Asset, Package};
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	const FCortexCommandResult Result = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeSetParams(Asset, TEXT("NestedArray[2].Number"), MakeShared<FJsonValueNumber>(9)));
	TestTrue(TEXT("array element set succeeds"), Result.bSuccess);
	if (!Result.bSuccess)
	{
		AddError(FString::Printf(TEXT("array element set failed: %s"), *Result.ErrorMessage));
	}
	TestEqual(TEXT("array element live value"), Asset->NestedArray[2].Number, 9);

	const FCortexCommandResult OutOfBounds = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeSetParams(Asset, TEXT("NestedArray[9].Number"), MakeShared<FJsonValueNumber>(1)));
	TestFalse(TEXT("out-of-bounds array element is refused"), OutOfBounds.bSuccess);
	TestEqual(TEXT("out-of-bounds error code"), OutOfBounds.ErrorCode, TEXT("PROPERTY_NOT_FOUND"));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetComponentTest,
	"Cortex.Core.Object.Set.Component",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetComponentTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (World == nullptr)
	{
		AddInfo(TEXT("No editor world available - skipping"));
		return true;
	}

	APointLight* Light = World->SpawnActor<APointLight>(APointLight::StaticClass(), FTransform::Identity);
	if (Light == nullptr || Light->GetLightComponent() == nullptr)
	{
		AddError(TEXT("Failed to spawn a PointLight with a light component"));
		return false;
	}

	ULightComponent* Component = Light->GetLightComponent();
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	const FCortexCommandResult Result = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeStringSetParams(Component, TEXT("RelativeLocation"), TEXT("(X=250.0,Y=0.0,Z=0.0)")));
	TestTrue(TEXT("component property set succeeds"), Result.bSuccess);
	if (!Result.bSuccess)
	{
		AddError(FString::Printf(TEXT("component property set failed: %s"), *Result.ErrorMessage));
	}
	TestEqual(TEXT("component live value"), Component->GetRelativeLocation().X, 250.0);

	Light->Destroy();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetAnimSequenceTest,
	"Cortex.Core.Object.Set.AnimSequence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetAnimSequenceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	// A skeleton-less transient sequence requests animation compression in PostEditChangeProperty
	// and logs a warning; use a content sequence that already owns a skeleton and compressed data.
	const FString AnimObjectPath = TEXT("/Game/Characters/Mannequins/Anims/Pistol/Jump/MM_Pistol_Jump_Start.MM_Pistol_Jump_Start");
	const FString AnimPackageName = FPackageName::ObjectPathToPackageName(AnimObjectPath);
	if (FindPackage(nullptr, *AnimPackageName) == nullptr && !FPackageName::DoesPackageExist(AnimPackageName))
	{
		AddInfo(TEXT("Animation test asset is unavailable - skipping"));
		return true;
	}

	UAnimSequence* Sequence = LoadObject<UAnimSequence>(nullptr, *AnimObjectPath);
	if (Sequence == nullptr)
	{
		AddInfo(TEXT("Animation test asset did not load - skipping"));
		return true;
	}
	const bool bOldRootMotion = Sequence->bEnableRootMotion;
	const bool bWasDirty = Sequence->GetOutermost()->IsDirty();

	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();
	const FCortexCommandResult Result = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeSetParams(Sequence, TEXT("bEnableRootMotion"), MakeShared<FJsonValueBoolean>(!bOldRootMotion)));
	TestTrue(TEXT("anim sequence set succeeds"), Result.bSuccess);
	if (!Result.bSuccess)
	{
		AddError(FString::Printf(TEXT("anim sequence set failed: %s"), *Result.ErrorMessage));
	}
	TestEqual(TEXT("anim sequence live value"), Sequence->bEnableRootMotion, !bOldRootMotion);
	Sequence->bEnableRootMotion = bOldRootMotion;
	// Tracked content: left dirty, a later save would write it.
	Sequence->GetOutermost()->SetDirtyFlag(bWasDirty);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetPluginSettingsTest,
	"Cortex.Core.Object.Set.PluginSettings",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetPluginSettingsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UCortexSettings* Settings = GetMutableDefault<UCortexSettings>();
	TestNotNull(TEXT("plugin settings CDO exists"), Settings);
	if (Settings == nullptr)
	{
		return false;
	}

	const int32 OldPort = Settings->Port;
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();
	const FCortexCommandResult Result = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeSetParams(Settings, TEXT("Port"), MakeShared<FJsonValueNumber>(9876)));
	TestTrue(TEXT("plugin settings set succeeds"), Result.bSuccess);
	if (!Result.bSuccess)
	{
		AddError(FString::Printf(TEXT("plugin settings set failed: %s"), *Result.ErrorMessage));
	}
	TestEqual(TEXT("plugin settings live value"), Settings->Port, 9876);
	Settings->Port = OldPort;

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetDryRunTest,
	"Cortex.Core.Object.Set.DryRun",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetDryRunTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = nullptr;
	UCortexObjectTestDataAsset* Asset = CreateTestDataAsset(TEXT("SetDryRun"), Package);
	FScopedTestAsset Cleanup{Asset, Package};
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	TSharedPtr<FJsonObject> Params = MakeSetParams(
		Asset, TEXT("Scalar"), MakeShared<FJsonValueNumber>(50));
	Params->SetBoolField(TEXT("dry_run"), true);

	const FCortexCommandResult Result = ExecuteObjectCommand(*Router, TEXT("set"), Params);
	TestTrue(TEXT("dry run succeeds"), Result.bSuccess);
	if (Result.bSuccess && Result.Data.IsValid())
	{
		FString OldValue;
		FString NewValue;
		bool bApplied = true;
		bool bDryRun = false;
		TestTrue(TEXT("dry run reports old"), Result.Data->TryGetStringField(TEXT("old"), OldValue));
		TestTrue(TEXT("dry run reports new"), Result.Data->TryGetStringField(TEXT("new"), NewValue));
		TestTrue(TEXT("dry run reports applied"), Result.Data->TryGetBoolField(TEXT("applied"), bApplied));
		TestTrue(TEXT("dry run reports dry_run"), Result.Data->TryGetBoolField(TEXT("dry_run"), bDryRun));
		TestEqual(TEXT("dry run old value"), OldValue, TEXT("1"));
		TestEqual(TEXT("dry run new value"), NewValue, TEXT("50"));
		TestFalse(TEXT("dry run is not applied"), bApplied);
		TestTrue(TEXT("dry run flag is true"), bDryRun);
	}
	else if (!Result.bSuccess)
	{
		AddError(FString::Printf(TEXT("dry run failed: %s"), *Result.ErrorMessage));
	}
	TestEqual(TEXT("dry run leaves the live value unchanged"), Asset->Scalar, 1);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetUndoTest,
	"Cortex.Core.Object.Set.Undo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetUndoTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	if (GEditor == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Object Undo Test Setup")));

	UPackage* Package = nullptr;
	UCortexObjectTestDataAsset* Asset = CreateTestDataAsset(TEXT("SetUndo"), Package);
	FScopedTestAsset Cleanup{Asset, Package};
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	const FCortexCommandResult Result = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeSetParams(Asset, TEXT("Scalar"), MakeShared<FJsonValueNumber>(77)));
	TestTrue(TEXT("undo test set succeeds"), Result.bSuccess);
	TestEqual(TEXT("value before undo"), Asset->Scalar, 77);

	const bool bUndone = GEditor->UndoTransaction();
	TestTrue(TEXT("undo succeeds"), bUndone);
	TestEqual(TEXT("value after undo"), Asset->Scalar, 1);

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex Object Undo Test Cleanup")));
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetBlueprintCDOTest,
	"Cortex.Core.Object.Set.BlueprintCDO",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetBlueprintCDOTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FString BlueprintPath = TEXT("/Game/Blueprints/BP_SimpleActor.BP_SimpleActor");
	const FString BlueprintPackage = FPackageName::ObjectPathToPackageName(BlueprintPath);
	if (FindPackage(nullptr, *BlueprintPackage) == nullptr && !FPackageName::DoesPackageExist(BlueprintPackage))
	{
		AddInfo(TEXT("Blueprint CDO test asset is unavailable - skipping"));
		return true;
	}

	UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *BlueprintPath);
	if (Blueprint == nullptr || Blueprint->GeneratedClass == nullptr)
	{
		AddInfo(TEXT("Blueprint CDO test asset did not load - skipping"));
		return true;
	}

	AActor* CDO = Cast<AActor>(Blueprint->GeneratedClass->GetDefaultObject());
	if (CDO == nullptr)
	{
		AddInfo(TEXT("Blueprint CDO is not an Actor - skipping"));
		return true;
	}

	UPackage* Package = Blueprint->GetOutermost();
	const bool bWasDirty = Package->IsDirty();
	const TArray<FName> OldTags = CDO->Tags;

	TArray<TSharedPtr<FJsonValue>> NewTags;
	NewTags.Add(MakeShared<FJsonValueString>(TEXT("CortexObjectCDOTest")));

	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();
	const FCortexCommandResult Result = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeSetParams(CDO, TEXT("Tags"), MakeShared<FJsonValueArray>(NewTags)));
	TestTrue(TEXT("Blueprint CDO set succeeds"), Result.bSuccess);
	if (!Result.bSuccess)
	{
		AddError(FString::Printf(TEXT("Blueprint CDO set failed: %s"), *Result.ErrorMessage));
	}
	TestEqual(TEXT("Blueprint CDO tag count"), CDO->Tags.Num(), 1);
	if (CDO->Tags.Num() == 1)
	{
		TestEqual(TEXT("Blueprint CDO live value"), CDO->Tags[0], FName(TEXT("CortexObjectCDOTest")));
	}
	TestTrue(TEXT("Blueprint CDO write dirties its package"), Package->IsDirty());

	CDO->Tags = OldTags;
	Package->SetDirtyFlag(bWasDirty);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectSetRefusalTest,
	"Cortex.Core.Object.Set.Refusal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectSetRefusalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = nullptr;
	UCortexObjectTestDataAsset* Asset = CreateTestDataAsset(TEXT("SetRefusal"), Package);
	FScopedTestAsset Cleanup{Asset, Package};
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	const FCortexCommandResult Refused = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeSetParams(Asset, TEXT("ReadOnly"), MakeShared<FJsonValueNumber>(9)));
	TestFalse(TEXT("read-only property is refused"), Refused.bSuccess);
	TestEqual(TEXT("read-only error code"), Refused.ErrorCode, TEXT("PROPERTY_NOT_EDITABLE"));
	TestTrue(TEXT("refusal names the property"), Refused.ErrorMessage.Contains(TEXT("ReadOnly")));
	if (Refused.ErrorDetails.IsValid())
	{
		FString Reason;
		bool bForceRequired = false;
		TestTrue(TEXT("refusal reports a reason"),
			Refused.ErrorDetails->TryGetStringField(TEXT("reason"), Reason));
		TestTrue(TEXT("reason names EditConst"), Reason.Contains(TEXT("EditConst")));
		TestTrue(TEXT("refusal reports force_required"),
			Refused.ErrorDetails->TryGetBoolField(TEXT("force_required"), bForceRequired));
		TestTrue(TEXT("force is required"), bForceRequired);
	}
	else
	{
		AddError(TEXT("read-only refusal has no details"));
	}
	TestEqual(TEXT("refused write leaves the value unchanged"), Asset->ReadOnly, 7);

	TSharedPtr<FJsonObject> ForcedParams = MakeSetParams(
		Asset, TEXT("ReadOnly"), MakeShared<FJsonValueNumber>(9));
	ForcedParams->SetBoolField(TEXT("force"), true);
	const FCortexCommandResult Forced = ExecuteObjectCommand(*Router, TEXT("set"), ForcedParams);
	TestTrue(TEXT("forced write succeeds"), Forced.bSuccess);
	TestEqual(TEXT("forced write applies"), Asset->ReadOnly, 9);
	TestTrue(TEXT("forced write reports warnings"), Forced.Warnings.Num() > 0);
	if (Forced.Data.IsValid())
	{
		bool bForced = false;
		TestTrue(TEXT("forced write reports forced"), Forced.Data->TryGetBoolField(TEXT("forced"), bForced));
		TestTrue(TEXT("forced is true"), bForced);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectErrorsTest,
	"Cortex.Core.Object.Errors",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectErrorsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = nullptr;
	UCortexObjectTestDataAsset* Asset = CreateTestDataAsset(TEXT("Errors"), Package);
	FScopedTestAsset Cleanup{Asset, Package};
	const TUniquePtr<FCortexCommandRouter> Router = MakeObjectRouter();

	TSharedPtr<FJsonObject> MissingObjectParams = MakeShared<FJsonObject>();
	MissingObjectParams->SetStringField(TEXT("object_path"), TEXT("/Game/CortexNoSuchObject.CortexNoSuchObject"));
	MissingObjectParams->SetStringField(TEXT("property_path"), TEXT("Scalar"));
	const FCortexCommandResult MissingObject = ExecuteObjectCommand(*Router, TEXT("get"), MissingObjectParams);
	TestFalse(TEXT("unknown object is refused"), MissingObject.bSuccess);
	TestEqual(TEXT("unknown object error code"), MissingObject.ErrorCode, TEXT("OBJECT_NOT_FOUND"));

	TSharedPtr<FJsonObject> MissingPropertyParams = MakeShared<FJsonObject>();
	MissingPropertyParams->SetStringField(TEXT("object_path"), Asset->GetPathName());
	MissingPropertyParams->SetStringField(TEXT("property_path"), TEXT("NoSuchProperty"));
	const FCortexCommandResult MissingProperty = ExecuteObjectCommand(*Router, TEXT("get"), MissingPropertyParams);
	TestFalse(TEXT("unknown property is refused"), MissingProperty.bSuccess);
	TestEqual(TEXT("unknown property error code"), MissingProperty.ErrorCode, TEXT("PROPERTY_NOT_FOUND"));

	TSharedPtr<FJsonObject> MalformedParams = MakeShared<FJsonObject>();
	MalformedParams->SetStringField(TEXT("object_path"), Asset->GetPathName());
	MalformedParams->SetStringField(TEXT("property_path"), TEXT("NestedArray[bad].Number"));
	const FCortexCommandResult Malformed = ExecuteObjectCommand(*Router, TEXT("get"), MalformedParams);
	TestFalse(TEXT("malformed index is refused"), Malformed.bSuccess);
	TestEqual(TEXT("malformed index error code"), Malformed.ErrorCode, TEXT("INVALID_PROPERTY_PATH"));

	TSharedPtr<FJsonObject> BadValue = MakeShared<FJsonObject>();
	BadValue->SetNumberField(TEXT("Bogus"), 1);
	const FCortexCommandResult InvalidValue = ExecuteObjectCommand(
		*Router, TEXT("set"),
		MakeSetParams(Asset, TEXT("Scalar"), MakeShared<FJsonValueObject>(BadValue)));
	TestFalse(TEXT("invalid value is refused"), InvalidValue.bSuccess);
	TestEqual(TEXT("invalid value error code"), InvalidValue.ErrorCode, TEXT("INVALID_PROPERTY_VALUE"));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObjectDescriptionTest,
	"Cortex.Core.Object.Description",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexObjectDescriptionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FCortexObjectCommandHandler Handler;
	const TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();
	for (const TCHAR* CommandName : { TEXT("describe"), TEXT("get"), TEXT("set") })
	{
		const FCortexCommandInfo* Info = Commands.FindByPredicate(
			[CommandName](const FCortexCommandInfo& Candidate)
			{
				return Candidate.Name == CommandName;
			});
		if (!TestNotNull(*FString::Printf(TEXT("%s command is declared"), CommandName), Info))
		{
			continue;
		}

		const FCortexParamInfo* ObjectPath = Info->Params.FindByPredicate(
			[](const FCortexParamInfo& Param)
			{
				return Param.Name == TEXT("object_path");
			});
		if (!TestNotNull(*FString::Printf(TEXT("%s declares object_path"), CommandName), ObjectPath))
		{
			continue;
		}

		TestTrue(
			*FString::Printf(TEXT("%s object_path description includes a concrete actor path example"), CommandName),
			ObjectPath->Description.Contains(TEXT(":PersistentLevel.")));
		TestTrue(
			*FString::Printf(TEXT("%s object_path description includes a concrete CDO path example"), CommandName),
			ObjectPath->Description.Contains(TEXT("Default__")));
	}

	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
