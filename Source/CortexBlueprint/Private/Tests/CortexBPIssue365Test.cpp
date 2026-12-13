// Issue 365: asset_path accepts the package path, the Blueprint object path and the generated class
// path of the same Blueprint asset, and a real asset whose own name ends in _C keeps priority over
// the generated-class convention.

#include "Misc/AutomationTest.h"

#include "CortexBPCommandHandler.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexBPIssue365Test
{
	/** The package's short name matches the asset name, the one-asset-per-package convention LoadObject relies on. */
	UPackage* CreateFixturePackage(const TCHAR* Name)
	{
		return CreatePackage(*FString::Printf(
			TEXT("/Game/Temp/BPIssue365_%s/%s"),
			*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8),
			Name));
	}

	UBlueprint* MakeActorBlueprint(const TCHAR* Name)
	{
		UPackage* Package = CreateFixturePackage(Name);
		UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
			AActor::StaticClass(), Package, FName(Name), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		if (Blueprint != nullptr)
		{
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
		}
		return Blueprint;
	}

	void AddMarkerVariable(UBlueprint* Blueprint)
	{
		FEdGraphPinType BoolType;
		BoolType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
		FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("bIssue365Marker"), BoolType, TEXT("true"));
	}

	void Cleanup(TArray<UBlueprint*> Blueprints)
	{
		if (GEditor && GEditor->Trans)
		{
			GEditor->Trans->Reset(FText::FromString(TEXT("CortexBPIssue365Cleanup")));
		}
		for (UBlueprint* Blueprint : Blueprints)
		{
			if (Blueprint != nullptr)
			{
				UPackage* Package = Blueprint->GetOutermost();
				Blueprint->ClearFlags(RF_Standalone);
				Blueprint->MarkAsGarbage();
				if (Package != nullptr)
				{
					Package->ClearFlags(RF_Standalone);
					Package->MarkAsGarbage();
				}
			}
		}
	}

	FCortexCommandResult Execute(FCortexBPCommandHandler& Handler, const TCHAR* Command, const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		return Handler.Execute(Command, Params);
	}

	FCortexCommandResult AddComponent(FCortexBPCommandHandler& Handler, const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("component_class"), TEXT("StaticMeshComponent"));
		return Handler.Execute(TEXT("add_scs_component"), Params);
	}

	bool HasVariable(const FCortexCommandResult& Result, const TCHAR* Name)
	{
		const TArray<TSharedPtr<FJsonValue>>* Variables = nullptr;
		if (!Result.Data.IsValid() || !Result.Data->TryGetArrayField(TEXT("variables"), Variables) || Variables == nullptr)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Variables)
		{
			const TSharedPtr<FJsonObject> Variable = Value.IsValid() ? Value->AsObject() : nullptr;
			if (Variable.IsValid() && Variable->GetStringField(TEXT("name")) == Name)
			{
				return true;
			}
		}
		return false;
	}

	FString FailureText(const FCortexCommandResult& Result)
	{
		return FString::Printf(TEXT("%s: %s"), *Result.ErrorCode, *Result.ErrorMessage);
	}
}

// ============================================================================
// The generated class path names the same Blueprint asset in every asset command.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPIssue365AssetPathFormsTest,
	"Cortex.Blueprint.Issue365.AssetPathForms",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPIssue365AssetPathFormsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPIssue365Test;

	UBlueprint* Blueprint = MakeActorBlueprint(TEXT("BP_Issue365Forms"));
	if (!TestNotNull(TEXT("Blueprint fixture created"), Blueprint) || Blueprint->GeneratedClass == nullptr)
	{
		Cleanup({ Blueprint });
		return false;
	}
	AddMarkerVariable(Blueprint);

	const FString PackagePath = Blueprint->GetOutermost()->GetName();
	const FString ObjectPath = Blueprint->GetPathName();
	const FString ClassPath = Blueprint->GeneratedClass->GetPathName();

	FCortexBPCommandHandler Handler;

	// Package and object forms are the existing contract; keep them covered at the named commands.
	const FCortexCommandResult PackageInfo = Execute(Handler, TEXT("get_info"), PackagePath);
	TestTrue(*FString::Printf(TEXT("get_info accepts the package path (%s)"), *FailureText(PackageInfo)),
		PackageInfo.bSuccess && HasVariable(PackageInfo, TEXT("bIssue365Marker")));

	const FCortexCommandResult ObjectInfo = Execute(Handler, TEXT("get_info"), ObjectPath);
	TestTrue(*FString::Printf(TEXT("get_info accepts the object path (%s)"), *FailureText(ObjectInfo)),
		ObjectInfo.bSuccess && HasVariable(ObjectInfo, TEXT("bIssue365Marker")));

	// The generated class path that Cortex class outputs carry names the same asset.
	const FCortexCommandResult ClassInfo = Execute(Handler, TEXT("get_info"), ClassPath);
	TestTrue(*FString::Printf(TEXT("get_info accepts the generated class path (%s)"), *FailureText(ClassInfo)),
		ClassInfo.bSuccess && HasVariable(ClassInfo, TEXT("bIssue365Marker")));

	const FCortexCommandResult ClassCompile = Execute(Handler, TEXT("compile"), ClassPath);
	TestTrue(*FString::Printf(TEXT("compile accepts the generated class path (%s)"), *FailureText(ClassCompile)),
		ClassCompile.bSuccess);

	const FCortexCommandResult ClassAddComponent = AddComponent(Handler, ClassPath);
	TestTrue(*FString::Printf(TEXT("add_scs_component accepts the generated class path (%s)"), *FailureText(ClassAddComponent)),
		ClassAddComponent.bSuccess);

	Cleanup({ Blueprint });
	return true;
}

// ============================================================================
// A real asset whose own name ends in _C is not mistaken for a generated class.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPIssue365SuffixAssetTest,
	"Cortex.Blueprint.Issue365.SuffixAssetName",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPIssue365SuffixAssetTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPIssue365Test;

	UBlueprint* Blueprint = MakeActorBlueprint(TEXT("BP_Issue365Suffix_C"));
	if (!TestNotNull(TEXT("suffix Blueprint fixture created"), Blueprint) || Blueprint->GeneratedClass == nullptr)
	{
		Cleanup({ Blueprint });
		return false;
	}
	AddMarkerVariable(Blueprint);

	const FString ObjectPath = Blueprint->GetPathName();
	const FString ClassPath = Blueprint->GeneratedClass->GetPathName();
	TestEqual(TEXT("the generated class appends one more _C to the asset name"),
		ClassPath, ObjectPath + TEXT("_C"));

	FCortexBPCommandHandler Handler;

	const FCortexCommandResult ObjectInfo = Execute(Handler, TEXT("get_info"), ObjectPath);
	TestTrue(*FString::Printf(TEXT("the _C-named asset resolves by its object path (%s)"), *FailureText(ObjectInfo)),
		ObjectInfo.bSuccess && HasVariable(ObjectInfo, TEXT("bIssue365Marker")));

	const FCortexCommandResult ClassInfo = Execute(Handler, TEXT("get_info"), ClassPath);
	TestTrue(*FString::Printf(TEXT("the _C-named asset resolves by its generated class path (%s)"), *FailureText(ClassInfo)),
		ClassInfo.bSuccess && HasVariable(ClassInfo, TEXT("bIssue365Marker")));

	Cleanup({ Blueprint });
	return true;
}

// ============================================================================
// A wrong object name is refused; it never falls back to another asset in the package.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPIssue365WrongObjectNameTest,
	"Cortex.Blueprint.Issue365.WrongObjectName",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPIssue365WrongObjectNameTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPIssue365Test;

	UBlueprint* Blueprint = MakeActorBlueprint(TEXT("BP_Issue365WrongName"));
	if (!TestNotNull(TEXT("Blueprint fixture created"), Blueprint))
	{
		Cleanup({ Blueprint });
		return false;
	}

	const FString WrongObjectPath = FString::Printf(TEXT("%s.WrongName"), *Blueprint->GetOutermost()->GetName());

	FCortexBPCommandHandler Handler;
	const FCortexCommandResult Result = Execute(Handler, TEXT("get_info"), WrongObjectPath);
	TestFalse(TEXT("a wrong object name is refused"), Result.bSuccess);
	TestEqual(TEXT("the refusal is BLUEPRINT_NOT_FOUND"), Result.ErrorCode, FString(CortexErrorCodes::BlueprintNotFound));

	Cleanup({ Blueprint });
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
