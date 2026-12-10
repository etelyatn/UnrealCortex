// Issue 343 items 3 and 4: interface_path accepts the package path and the generated-class path of the
// same interface, and set_class_defaults accepts the Editor's own "None" text for object references.

#include "Misc/AutomationTest.h"

#include "Operations/CortexBPClassDefaultsOps.h"
#include "Operations/CortexBPClassSettingsOps.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "UObject/UnrealType.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexBPIssue343Test
{
	inline UPackage* Issue343CreatePackage(const TCHAR* Name)
	{
		return CreatePackage(*FString::Printf(
			TEXT("/Game/Temp/%s_%s"),
			Name,
			*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8)));
	}

	inline void Issue343Cleanup(TArray<UBlueprint*> Blueprints, TArray<UPackage*> Packages)
	{
		if (GEditor && GEditor->Trans)
		{
			GEditor->Trans->Reset(FText::FromString(TEXT("CortexBPIssue343Cleanup")));
		}
		for (UBlueprint* Blueprint : Blueprints)
		{
			if (Blueprint)
			{
				Blueprint->ClearFlags(RF_Standalone);
				Blueprint->MarkAsGarbage();
			}
		}
		for (UPackage* Package : Packages)
		{
			if (Package)
			{
				Package->ClearFlags(RF_Standalone);
				Package->MarkAsGarbage();
			}
		}
	}

	inline UBlueprint* Issue343MakeActor(const TCHAR* Name)
	{
		UPackage* Package = Issue343CreatePackage(Name);
		return FKismetEditorUtilities::CreateBlueprint(
			AActor::StaticClass(), Package, FName(Name), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	}

	inline UBlueprint* Issue343MakeInterface(const TCHAR* Name)
	{
		UPackage* Package = Issue343CreatePackage(Name);
		UBlueprint* Interface = FKismetEditorUtilities::CreateBlueprint(
			UInterface::StaticClass(), Package, FName(Name), BPTYPE_Interface,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		if (Interface)
		{
			FKismetEditorUtilities::CompileBlueprint(Interface);
		}
		return Interface;
	}

	inline FCortexCommandResult Issue343AddInterface(UBlueprint* Blueprint, const FString& InterfacePath)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Params->SetStringField(TEXT("interface_path"), InterfacePath);
		Params->SetBoolField(TEXT("compile"), true);
		return FCortexBPClassSettingsOps::AddInterface(Params);
	}

	inline FCortexCommandResult Issue343RemoveInterfaceDryRun(UBlueprint* Blueprint, const FString& InterfacePath)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Params->SetStringField(TEXT("interface_path"), InterfacePath);
		Params->SetBoolField(TEXT("preserve_implementations"), true);
		Params->SetBoolField(TEXT("dry_run"), true);
		Params->SetBoolField(TEXT("compile"), false);
		return FCortexBPClassSettingsOps::RemoveInterface(Params);
	}

	inline UObject* Issue343ReadObjectDefault(UBlueprint* Blueprint, const TCHAR* PropertyName)
	{
		UClass* GeneratedClass = Blueprint ? Blueprint->GeneratedClass : nullptr;
		UObject* CDO = GeneratedClass ? GeneratedClass->GetDefaultObject() : nullptr;
		FProperty* Property = CDO ? CDO->GetClass()->FindPropertyByName(FName(PropertyName)) : nullptr;
		const FObjectProperty* ObjectProperty = CastField<FObjectProperty>(Property);
		return ObjectProperty
			? ObjectProperty->GetObjectPropertyValue(ObjectProperty->ContainerPtrToValuePtr<void>(CDO))
			: nullptr;
	}
}

// ============================================================================
// Interface paths: package path and generated-class path are interchangeable.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPIssue343InterfacePathTest,
	"Cortex.Blueprint.Issue343.InterfacePathForms",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPIssue343InterfacePathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPIssue343Test;

	UBlueprint* Interface = Issue343MakeInterface(TEXT("BPI_Issue343Paths"));
	UBlueprint* PackageFormActor = Issue343MakeActor(TEXT("BP_Issue343PackagePath"));
	UBlueprint* ClassFormActor = Issue343MakeActor(TEXT("BP_Issue343ClassPath"));
	TArray<UBlueprint*> Blueprints = { Interface, PackageFormActor, ClassFormActor };
	TArray<UPackage*> Packages = { Interface ? Interface->GetOutermost() : nullptr,
		PackageFormActor ? PackageFormActor->GetOutermost() : nullptr,
		ClassFormActor ? ClassFormActor->GetOutermost() : nullptr };
	if (!TestTrue(TEXT("fixtures created"),
		Interface && Interface->GeneratedClass && PackageFormActor && ClassFormActor))
	{
		Issue343Cleanup(Blueprints, Packages);
		return false;
	}

	const FString PackagePath = Interface->GetOutermost()->GetName();
	const FString ClassPath = Interface->GeneratedClass->GetPathName();
	TestTrue(TEXT("the interface class path ends in _C"), ClassPath.EndsWith(TEXT("_C")));

	const FCortexCommandResult AddedByPackage = Issue343AddInterface(PackageFormActor, PackagePath);
	TestTrue(FString::Printf(TEXT("add_interface accepts the package path (code %s: %s)"),
		*AddedByPackage.ErrorCode, *AddedByPackage.ErrorMessage), AddedByPackage.bSuccess);

	const FCortexCommandResult AddedByClass = Issue343AddInterface(ClassFormActor, ClassPath);
	TestTrue(FString::Printf(TEXT("add_interface accepts the _C class path (code %s: %s)"),
		*AddedByClass.ErrorCode, *AddedByClass.ErrorMessage), AddedByClass.bSuccess);

	const FCortexCommandResult RemovedByClass = Issue343RemoveInterfaceDryRun(PackageFormActor, ClassPath);
	TestTrue(FString::Printf(TEXT("remove_interface accepts the _C class path (code %s: %s)"),
		*RemovedByClass.ErrorCode, *RemovedByClass.ErrorMessage), RemovedByClass.bSuccess);

	const FCortexCommandResult RemovedByPackage = Issue343RemoveInterfaceDryRun(ClassFormActor, PackagePath);
	TestTrue(FString::Printf(TEXT("remove_interface accepts the package path (code %s: %s)"),
		*RemovedByPackage.ErrorCode, *RemovedByPackage.ErrorMessage), RemovedByPackage.bSuccess);

	const FCortexCommandResult RemovedByObject = Issue343RemoveInterfaceDryRun(ClassFormActor, Interface->GetPathName());
	TestTrue(FString::Printf(TEXT("remove_interface accepts the Blueprint object path (code %s: %s)"),
		*RemovedByObject.ErrorCode, *RemovedByObject.ErrorMessage), RemovedByObject.bSuccess);

	// A wrong object name is refused instead of falling back to the package's only Blueprint.
	const FCortexCommandResult WrongObjectName = Issue343AddInterface(PackageFormActor, PackagePath + TEXT(".Typo"));
	TestFalse(TEXT("A wrong interface object name is refused"), WrongObjectName.bSuccess);
	TestEqual(TEXT("The wrong interface object name is CLASS_NOT_FOUND"),
		WrongObjectName.ErrorCode, FString(CortexErrorCodes::ClassNotFound));

	// A resolved non-interface Blueprint maps to INVALID_OPERATION, not CLASS_NOT_FOUND.
	const FCortexCommandResult NotAnInterface = Issue343AddInterface(PackageFormActor, PackageFormActor->GetPathName());
	TestFalse(TEXT("A non-interface Blueprint is refused"), NotAnInterface.bSuccess);
	TestEqual(TEXT("The non-interface Blueprint is INVALID_OPERATION"),
		NotAnInterface.ErrorCode, FString(CortexErrorCodes::InvalidOperation));

	Issue343Cleanup(Blueprints, Packages);
	return true;
}

// Follow-up to issue 343 item 3: an interface Blueprint whose own asset name ends in _C must resolve
// by package and object path; the trailing _C is not stripped from a path that names the asset.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPIssue343SuffixPathTest,
	"Cortex.Blueprint.Issue343.SuffixPathForms",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPIssue343SuffixPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPIssue343Test;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	UPackage* InterfacePackage = CreatePackage(*FString::Printf(
		TEXT("/Game/Temp/BPI_Issue343Suffix_%s_C"), *Suffix));
	UBlueprint* Interface = FKismetEditorUtilities::CreateBlueprint(
		UInterface::StaticClass(), InterfacePackage, FName(TEXT("BPI_Issue343Suffix_C")), BPTYPE_Interface,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (Interface)
	{
		FKismetEditorUtilities::CompileBlueprint(Interface);
	}
	UBlueprint* PackageFormActor = Issue343MakeActor(TEXT("BP_Issue343SuffixPackagePath"));
	UBlueprint* ObjectFormActor = Issue343MakeActor(TEXT("BP_Issue343SuffixObjectPath"));
	TArray<UBlueprint*> Blueprints = { Interface, PackageFormActor, ObjectFormActor };
	TArray<UPackage*> Packages = { InterfacePackage,
		PackageFormActor ? PackageFormActor->GetOutermost() : nullptr,
		ObjectFormActor ? ObjectFormActor->GetOutermost() : nullptr };
	if (!TestTrue(TEXT("suffix fixtures created"),
		Interface && Interface->GeneratedClass && PackageFormActor && ObjectFormActor))
	{
		Issue343Cleanup(Blueprints, Packages);
		return false;
	}

	const FString PackagePath = InterfacePackage->GetName();
	const FString ObjectPath = Interface->GetPathName();
	TestTrue(TEXT("the suffix interface package path ends in _C"), PackagePath.EndsWith(TEXT("_C")));
	TestTrue(TEXT("the suffix interface object path ends in _C"), ObjectPath.EndsWith(TEXT("_C")));

	const FCortexCommandResult AddedByPackage = Issue343AddInterface(PackageFormActor, PackagePath);
	TestTrue(FString::Printf(TEXT("add_interface accepts the suffix package path (code %s: %s)"),
		*AddedByPackage.ErrorCode, *AddedByPackage.ErrorMessage), AddedByPackage.bSuccess);

	const FCortexCommandResult AddedByObject = Issue343AddInterface(ObjectFormActor, ObjectPath);
	TestTrue(FString::Printf(TEXT("add_interface accepts the suffix object path (code %s: %s)"),
		*AddedByObject.ErrorCode, *AddedByObject.ErrorMessage), AddedByObject.bSuccess);

	const FCortexCommandResult RemovedByPackage = Issue343RemoveInterfaceDryRun(PackageFormActor, PackagePath);
	TestTrue(FString::Printf(TEXT("remove_interface accepts the suffix package path (code %s: %s)"),
		*RemovedByPackage.ErrorCode, *RemovedByPackage.ErrorMessage), RemovedByPackage.bSuccess);

	const FCortexCommandResult RemovedByObject = Issue343RemoveInterfaceDryRun(ObjectFormActor, ObjectPath);
	TestTrue(FString::Printf(TEXT("remove_interface accepts the suffix object path (code %s: %s)"),
		*RemovedByObject.ErrorCode, *RemovedByObject.ErrorMessage), RemovedByObject.bSuccess);

	Issue343Cleanup(Blueprints, Packages);
	return true;
}

// ============================================================================
// set_class_defaults accepts "None" as the null object reference.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPIssue343ClassDefaultsNoneTest,
	"Cortex.Blueprint.Issue343.ClassDefaultsNone",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPIssue343ClassDefaultsNoneTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPIssue343Test;

	UBlueprint* Blueprint = Issue343MakeActor(TEXT("BP_Issue343None"));
	TArray<UBlueprint*> Blueprints = { Blueprint };
	TArray<UPackage*> Packages = { Blueprint ? Blueprint->GetOutermost() : nullptr };
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint))
	{
		Issue343Cleanup(Blueprints, Packages);
		return false;
	}

	FEdGraphPinType ObjectType;
	ObjectType.PinCategory = UEdGraphSchema_K2::PC_Object;
	ObjectType.PinSubCategoryObject = UObject::StaticClass();
	FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Issue343Object"), ObjectType);
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	if (!TestNotNull(TEXT("generated class exists"), Blueprint->GeneratedClass.Get()))
	{
		Issue343Cleanup(Blueprints, Packages);
		return false;
	}

	TSharedPtr<FJsonObject> SetAssetProperties = MakeShared<FJsonObject>();
	SetAssetProperties->SetStringField(TEXT("Issue343Object"), TEXT("/Engine/EngineMaterials/DefaultMaterial.DefaultMaterial"));
	TSharedPtr<FJsonObject> SetAssetParams = MakeShared<FJsonObject>();
	SetAssetParams->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	SetAssetParams->SetObjectField(TEXT("properties"), SetAssetProperties);
	SetAssetParams->SetBoolField(TEXT("compile"), false);
	const FCortexCommandResult SetAsset = FCortexBPClassDefaultsOps::SetClassDefaults(SetAssetParams);
	TestTrue(FString::Printf(TEXT("A real object path sets the default (code %s: %s)"),
		*SetAsset.ErrorCode, *SetAsset.ErrorMessage), SetAsset.bSuccess);
	TestNotNull(TEXT("the object default is set"), Issue343ReadObjectDefault(Blueprint, TEXT("Issue343Object")));

	TSharedPtr<FJsonObject> NoneProperties = MakeShared<FJsonObject>();
	NoneProperties->SetStringField(TEXT("Issue343Object"), TEXT("None"));
	TSharedPtr<FJsonObject> NoneParams = MakeShared<FJsonObject>();
	NoneParams->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	NoneParams->SetObjectField(TEXT("properties"), NoneProperties);
	NoneParams->SetBoolField(TEXT("compile"), false);
	const FCortexCommandResult SetNone = FCortexBPClassDefaultsOps::SetClassDefaults(NoneParams);
	TestTrue(FString::Printf(TEXT("The string None clears the default (code %s: %s)"),
		*SetNone.ErrorCode, *SetNone.ErrorMessage), SetNone.bSuccess);
	TestNull(TEXT("the object default is cleared"), Issue343ReadObjectDefault(Blueprint, TEXT("Issue343Object")));

	Issue343Cleanup(Blueprints, Packages);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
