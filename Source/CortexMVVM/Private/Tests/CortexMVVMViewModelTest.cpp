#include "CortexMVVMTestUtils.h"

#include "FieldNotificationDeclaration.h"
#include "INotifyFieldValueChanged.h"
#include "MVVMViewModelBase.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMVVMViewModelAuthoringTest,
	"Cortex.MVVM.ViewModelAuthoring",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMVVMViewModelAuthoringTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	MVVMTest::FFixture Fixture;
	if (!Fixture.Init(*this))
	{
		return false;
	}

	UBlueprint* ViewModel = FindObject<UBlueprint>(nullptr, *(Fixture.ViewModelPath + TEXT(".") + FPackageName::GetShortName(Fixture.ViewModelPath)));
	if (!TestNotNull(TEXT("viewmodel Blueprint exists in memory"), ViewModel) || !TestNotNull(TEXT("viewmodel has a generated class"), ViewModel->GeneratedClass.Get()))
	{
		return false;
	}
	TestTrue(TEXT("the viewmodel derives from MVVMViewModelBase"), ViewModel->GeneratedClass->IsChildOf(UMVVMViewModelBase::StaticClass()));

	// Both properties are registered as notifiable fields of the compiled class (what makes a bound widget update).
	const INotifyFieldValueChanged* Notifier = Cast<INotifyFieldValueChanged>(ViewModel->GeneratedClass->GetDefaultObject());
	TArray<FName> Fields;
	if (TestNotNull(TEXT("the default object notifies field changes"), Notifier))
	{
		Notifier->GetFieldNotificationDescriptor().ForEachField(
			ViewModel->GeneratedClass,
			[&Fields](UE::FieldNotification::FFieldId FieldId)
			{
				Fields.Add(FieldId.GetName());
				return true;
			});
	}
	TestTrue(TEXT("Title is a notifiable field"), Fields.Contains(FName(TEXT("Title"))));
	TestTrue(TEXT("Count is a notifiable field"), Fields.Contains(FName(TEXT("Count"))));

	// notify=false adds a plain variable that is not notifiable.
	const FCortexCommandResult Plain = MVVMTest::Run(
		TEXT("add_property"),
		MVVMTest::Params({{TEXT("viewmodel"), Fixture.ViewModelPath}, {TEXT("name"), TEXT("Quiet")}, {TEXT("type"), TEXT("bool")}}, {{TEXT("notify"), false}}));
	if (MVVMTest::ExpectOk(*this, TEXT("add_property notify=false"), Plain))
	{
		TestFalse(TEXT("a non-notify property is not registered as a field"), Plain.Data->GetBoolField(TEXT("field_notify_registered")));
	}

	MVVMTest::ExpectError(
		*this, TEXT("duplicate property"),
		MVVMTest::Run(TEXT("add_property"), MVVMTest::Params({{TEXT("viewmodel"), Fixture.ViewModelPath}, {TEXT("name"), TEXT("Title")}, {TEXT("type"), TEXT("int")}})),
		TEXT("PROPERTY_EXISTS"));
	MVVMTest::ExpectError(
		*this, TEXT("unknown type"),
		MVVMTest::Run(TEXT("add_property"), MVVMTest::Params({{TEXT("viewmodel"), Fixture.ViewModelPath}, {TEXT("name"), TEXT("Odd")}, {TEXT("type"), TEXT("NoSuchTypeAnywhere")}})),
		CortexErrorCodes::InvalidField);
	MVVMTest::ExpectError(
		*this, TEXT("a widget blueprint is not a viewmodel"),
		MVVMTest::Run(TEXT("add_property"), MVVMTest::Params({{TEXT("viewmodel"), Fixture.WidgetPath()}, {TEXT("name"), TEXT("X")}, {TEXT("type"), TEXT("int")}})),
		TEXT("VIEWMODEL_NOT_FOUND"));
	MVVMTest::ExpectError(
		*this, TEXT("create over an existing asset"),
		MVVMTest::Run(TEXT("create_viewmodel"), MVVMTest::Params({{TEXT("asset_path"), Fixture.ViewModelPath}}, {{TEXT("save"), false}})),
		CortexErrorCodes::BlueprintAlreadyExists);
	return true;
}
