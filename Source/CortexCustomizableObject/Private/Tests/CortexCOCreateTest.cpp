#include "Misc/AutomationTest.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "CortexTypes.h"
#include "Misc/PackageName.h"
#include "MuCO/CustomizableObject.h"
#include "MuCO/CustomizableObjectInstance.h"
#include "Tests/CortexCOTestUtils.h"

namespace
{
	FString CortexCOCreateString(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		FString Value;
		if (Object.IsValid())
		{
			Object->TryGetStringField(Field, Value);
		}
		return Value;
	}

	TSharedPtr<FJsonObject> CortexCOCreateParams(const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		return Params;
	}

	UCustomizableObject* CortexCOCreateTrackObject(CortexCOTest::FScope& Scope, const TSharedPtr<FJsonObject>& Data)
	{
		UCustomizableObject* Object = Cast<UCustomizableObject>(
			StaticFindObject(UCustomizableObject::StaticClass(), nullptr, *CortexCOCreateString(Data, TEXT("object_path"))));
		Scope.Track(Object);
		return Object;
	}

	UCustomizableObjectInstance* CortexCOCreateTrackInstance(CortexCOTest::FScope& Scope, const TSharedPtr<FJsonObject>& Data)
	{
		UCustomizableObjectInstance* Instance = Cast<UCustomizableObjectInstance>(
			StaticFindObject(UCustomizableObjectInstance::StaticClass(), nullptr, *CortexCOCreateString(Data, TEXT("object_path"))));
		Scope.Track(Instance);
		return Instance;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOCreateObjectTest,
	"Cortex.CustomizableObject.Create.ObjectWithBaseNode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOCreateObjectTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;

	const FString AssetPath = Folder / TEXT("CO_Created");
	TSharedPtr<FJsonObject> Params = CortexCOCreateParams(AssetPath);
	Params->SetStringField(TEXT("root_object_name"), TEXT("Hero"));
	const FCortexCommandResult Result = CortexCOTest::Run(Handler, TEXT("create_object"), Params);
	if (!TestTrue(*FString::Printf(TEXT("create_object succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		return false;
	}
	UCustomizableObject* Object = CortexCOCreateTrackObject(Scope, Result.Data);
	if (!TestNotNull(TEXT("created object exists in memory"), Object))
	{
		return false;
	}
	TestEqual(TEXT("asset_path is the package name"), CortexCOCreateString(Result.Data, TEXT("asset_path")), AssetPath);
	TestTrue(TEXT("created package is dirty and unsaved"), Object->GetOutermost()->IsDirty());
	TestFalse(TEXT("package was not written without save"), FPackageName::DoesPackageExist(AssetPath));
	TestFalse(TEXT("new object is not compiled"), Object->IsCompiled());

	// The factory's graph is readable and carries the base Object node named by root_object_name.
	const TSharedPtr<FJsonObject> Graph = CortexCOTest::ReadGraph(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> BaseNode = CortexCOTest::FindNodeByClass(Graph, TEXT("CustomizableObjectNodeObject"), true);
	if (TestNotNull(TEXT("graph has a base Object node"), BaseNode.Get()))
	{
		FString EditableName;
		const TArray<TSharedPtr<FJsonValue>>* Pins = CortexCOTest::ArrayField(BaseNode, TEXT("pins"));
		if (Pins != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& PinValue : *Pins)
			{
				const TSharedPtr<FJsonObject> Pin = PinValue.IsValid() ? PinValue->AsObject() : nullptr;
				FString PinName;
				if (Pin.IsValid() && Pin->TryGetStringField(TEXT("pin_name"), PinName) && PinName == TEXT("Name"))
				{
					Pin->TryGetStringField(TEXT("editable_name"), EditableName);
				}
			}
		}
		TestEqual(TEXT("root_object_name sets the base Object node name"), EditableName, FString(TEXT("Hero")));
	}

	// A default create leaves the factory's own base-node name untouched (no root_object_name).
	const FCortexCommandResult Plain = CortexCOTest::Run(Handler, TEXT("create_object"), CortexCOCreateParams(Folder / TEXT("CO_Plain")));
	TestTrue(TEXT("create_object without root_object_name succeeds"), Plain.bSuccess);
	CortexCOCreateTrackObject(Scope, Plain.Data);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOCreateRefusalsTest,
	"Cortex.CustomizableObject.Create.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOCreateRefusalsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;

	const FString AssetPath = Folder / TEXT("CO_Once");
	const FCortexCommandResult First = CortexCOTest::Run(Handler, TEXT("create_object"), CortexCOCreateParams(AssetPath));
	TestTrue(TEXT("first create succeeds"), First.bSuccess);
	UCustomizableObject* Object = CortexCOCreateTrackObject(Scope, First.Data);

	const FCortexCommandResult Duplicate = CortexCOTest::Run(Handler, TEXT("create_object"), CortexCOCreateParams(AssetPath));
	TestFalse(TEXT("existing in-memory asset is refused"), Duplicate.bSuccess);
	TestEqual(TEXT("duplicate is ASSET_ALREADY_EXISTS"), Duplicate.ErrorCode, CortexErrorCodes::AssetAlreadyExists);
	TestTrue(TEXT("original object survives the refused create"), IsValid(Object));

	const FCortexCommandResult ReadOnlyRoot = CortexCOTest::Run(Handler, TEXT("create_object"),
		CortexCOCreateParams(TEXT("/Engine/CortexTemp/CO_Nope")));
	TestFalse(TEXT("non-writable mounted root is refused"), ReadOnlyRoot.bSuccess);
	TestEqual(TEXT("read-only root is INVALID_VALUE"), ReadOnlyRoot.ErrorCode, CortexErrorCodes::InvalidValue);
	TestFalse(TEXT("refused create leaves no package"), FindPackage(nullptr, TEXT("/Engine/CortexTemp/CO_Nope")) != nullptr);

	const FCortexCommandResult BadPath = CortexCOTest::Run(Handler, TEXT("create_object"),
		CortexCOCreateParams(TEXT("not a package/..//x")));
	TestFalse(TEXT("malformed path is refused"), BadPath.bSuccess);
	TestEqual(TEXT("malformed path is INVALID_VALUE"), BadPath.ErrorCode, CortexErrorCodes::InvalidValue);

	TSharedPtr<FJsonObject> EmptyName = CortexCOCreateParams(Folder / TEXT("CO_EmptyName"));
	EmptyName->SetStringField(TEXT("root_object_name"), TEXT(""));
	const FCortexCommandResult EmptyNameResult = CortexCOTest::Run(Handler, TEXT("create_object"), EmptyName);
	TestFalse(TEXT("empty root_object_name is refused"), EmptyNameResult.bSuccess);
	TestEqual(TEXT("empty root_object_name is INVALID_FIELD"), EmptyNameResult.ErrorCode, CortexErrorCodes::InvalidField);
	TestTrue(TEXT("refused create leaves no package"), FindPackage(nullptr, *(Folder / TEXT("CO_EmptyName"))) == nullptr);

	const FCortexCommandResult Missing = CortexCOTest::Run(Handler, TEXT("create_object"), CortexCOTest::MakeJson());
	TestEqual(TEXT("missing asset_path is INVALID_FIELD"), Missing.ErrorCode, CortexErrorCodes::InvalidField);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOCreateInstanceTest,
	"Cortex.CustomizableObject.Create.InstanceOwnsObjectAndIsListed",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOCreateInstanceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;

	const FString ObjectPath = Folder / TEXT("CO_Owner");
	const FCortexCommandResult ObjectResult = CortexCOTest::Run(Handler, TEXT("create_object"), CortexCOCreateParams(ObjectPath));
	if (!TestTrue(TEXT("create_object succeeds"), ObjectResult.bSuccess))
	{
		return false;
	}
	UCustomizableObject* Object = CortexCOCreateTrackObject(Scope, ObjectResult.Data);

	const FString InstancePath = Folder / TEXT("Inst_Created");
	TSharedPtr<FJsonObject> Params = CortexCOCreateParams(InstancePath);
	Params->SetStringField(TEXT("customizable_object"), ObjectPath);
	const FCortexCommandResult Result = CortexCOTest::Run(Handler, TEXT("create_instance"), Params);
	if (!TestTrue(*FString::Printf(TEXT("create_instance succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		return false;
	}
	UCustomizableObjectInstance* Instance = CortexCOCreateTrackInstance(Scope, Result.Data);
	if (!TestNotNull(TEXT("instance exists in memory"), Instance))
	{
		return false;
	}
	TestTrue(TEXT("instance owning object is the requested object"), Instance->GetCustomizableObject() == Object);
	TestEqual(TEXT("response names the owning object"),
		CortexCOCreateString(Result.Data, TEXT("customizable_object")), Object->GetPathName());
	TestFalse(TEXT("owning object is not compiled yet"), Result.Data->GetBoolField(TEXT("compiled")));

	// The new asset is discoverable by the existing read surface without run_python.
	TSharedPtr<FJsonObject> ListParams = CortexCOTest::MakeJson();
	ListParams->SetStringField(TEXT("path_filter"), Folder);
	const FCortexCommandResult Listed = CortexCOTest::Run(Handler, TEXT("list_instances"), ListParams);
	if (TestTrue(TEXT("list_instances succeeds"), Listed.bSuccess))
	{
		const TArray<TSharedPtr<FJsonValue>>* Instances = CortexCOTest::ArrayField(Listed.Data, TEXT("instances"));
		bool bFound = false;
		if (Instances != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Instances)
			{
				const TSharedPtr<FJsonObject> Entry = Value.IsValid() ? Value->AsObject() : nullptr;
				FString Path;
				if (Entry.IsValid() && Entry->TryGetStringField(TEXT("asset_path"), Path) && Path.StartsWith(InstancePath))
				{
					bFound = true;
				}
			}
		}
		TestTrue(TEXT("created instance appears in list_instances"), bFound);
	}
	const TSharedPtr<FJsonObject> InstanceData = CortexCOTest::GetInstanceData(*this, Handler, InstancePath);
	if (TestNotNull(TEXT("get_instance reads the created instance"), InstanceData.Get()))
	{
		TestFalse(TEXT("get_instance reports uncompiled"), InstanceData->GetBoolField(TEXT("compiled")));
	}

	// Refusals.
	const FCortexCommandResult Duplicate = CortexCOTest::Run(Handler, TEXT("create_instance"), Params);
	TestEqual(TEXT("duplicate instance is ASSET_ALREADY_EXISTS"), Duplicate.ErrorCode, CortexErrorCodes::AssetAlreadyExists);

	TSharedPtr<FJsonObject> MissingObject = CortexCOCreateParams(Folder / TEXT("Inst_Orphan"));
	MissingObject->SetStringField(TEXT("customizable_object"), Folder / TEXT("CO_DoesNotExist"));
	const FCortexCommandResult MissingResult = CortexCOTest::Run(Handler, TEXT("create_instance"), MissingObject);
	TestEqual(TEXT("missing object is ASSET_NOT_FOUND"), MissingResult.ErrorCode, CortexErrorCodes::AssetNotFound);
	TestTrue(TEXT("refused create_instance leaves no package"), FindPackage(nullptr, *(Folder / TEXT("Inst_Orphan"))) == nullptr);

	TSharedPtr<FJsonObject> UnsavedOwner = CortexCOCreateParams(Folder / TEXT("Inst_UnsavedOwner"));
	UnsavedOwner->SetStringField(TEXT("customizable_object"), ObjectPath);
	UnsavedOwner->SetBoolField(TEXT("save"), true);
	const FCortexCommandResult UnsavedResult = CortexCOTest::Run(Handler, TEXT("create_instance"), UnsavedOwner);
	TestFalse(TEXT("saving an instance of an unsaved object is refused"), UnsavedResult.bSuccess);
	TestEqual(TEXT("unsaved owner is INVALID_OPERATION"), UnsavedResult.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestTrue(TEXT("the refusal leaves no package"), FindPackage(nullptr, *(Folder / TEXT("Inst_UnsavedOwner"))) == nullptr);

	TSharedPtr<FJsonObject> WrongClass = CortexCOCreateParams(Folder / TEXT("Inst_Wrong"));
	WrongClass->SetStringField(TEXT("customizable_object"), InstancePath);
	const FCortexCommandResult WrongClassResult = CortexCOTest::Run(Handler, TEXT("create_instance"), WrongClass);
	TestEqual(TEXT("an instance is not a customizable_object"), WrongClassResult.ErrorCode, CortexErrorCodes::AssetNotFound);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOCreateSaveTest,
	"Cortex.CustomizableObject.Create.SavePersistsPackages",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOCreateSaveTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;

	const FString ObjectPath = Folder / TEXT("CO_Saved");
	TSharedPtr<FJsonObject> ObjectParams = CortexCOCreateParams(ObjectPath);
	ObjectParams->SetBoolField(TEXT("save"), true);
	const FCortexCommandResult ObjectResult = CortexCOTest::Run(Handler, TEXT("create_object"), ObjectParams);
	if (!TestTrue(*FString::Printf(TEXT("create_object save succeeds: %s"), *ObjectResult.ErrorMessage), ObjectResult.bSuccess))
	{
		return false;
	}
	// Saved packages are cleaned up by package (not AssetDeleted) like the bake tests: the directory watcher reports
	// the just-written files after an immediate AssetDeleted, which logs an asset registry warning.
	Scope.TrackPackage(ObjectPath);
	TestTrue(TEXT("object package exists on disk"), FPackageName::DoesPackageExist(ObjectPath));
	const TArray<TSharedPtr<FJsonValue>>* SavedObject = CortexCOTest::ArrayField(ObjectResult.Data, TEXT("saved_packages"));
	TestTrue(TEXT("saved_packages names the object package"), SavedObject != nullptr && SavedObject->Num() == 1);

	const FString InstancePath = Folder / TEXT("Inst_Saved");
	TSharedPtr<FJsonObject> InstanceParams = CortexCOCreateParams(InstancePath);
	InstanceParams->SetStringField(TEXT("customizable_object"), ObjectPath);
	InstanceParams->SetBoolField(TEXT("save"), true);
	const FCortexCommandResult InstanceResult = CortexCOTest::Run(Handler, TEXT("create_instance"), InstanceParams);
	if (!TestTrue(*FString::Printf(TEXT("create_instance save succeeds: %s"), *InstanceResult.ErrorMessage), InstanceResult.bSuccess))
	{
		return false;
	}
	Scope.TrackPackage(InstancePath);
	TestTrue(TEXT("instance package exists on disk"), FPackageName::DoesPackageExist(InstancePath));
	return true;
}
