#include "CortexMVVMTestUtils.h"

#include "Components/ListView.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "FieldNotificationDeclaration.h"
#include "INotifyFieldValueChanged.h"
#include "Extensions/UserWidgetExtension.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Extensions/WidgetBlueprintGeneratedClassExtension.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "MVVMEditorSubsystem.h"
#include "MVVMBlueprintView.h"
#include "View/MVVMView.h"
#include "View/MVVMViewClass.h"

namespace
{
	TSharedPtr<FJsonObject> MVVMBindParams(const MVVMTest::FFixture& Fixture, const TCHAR* Widget, const TCHAR* WidgetProperty, const TCHAR* VmProperty)
	{
		return MVVMTest::Params({
			{TEXT("widget_blueprint"), Fixture.WidgetPath()}, {TEXT("widget"), Widget}, {TEXT("widget_property"), WidgetProperty},
			{TEXT("viewmodel"), TEXT("PlayerVM")}, {TEXT("vm_property"), VmProperty}});
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMVVMBindPropertyRuntimeTest,
	"Cortex.MVVM.BindPropertyRuntime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMVVMBindPropertyRuntimeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	MVVMTest::FFixture Fixture;
	if (!Fixture.Init(*this) || !MVVMTest::ExpectOk(*this, TEXT("attach"), Fixture.Attach()))
	{
		return false;
	}

	const FCortexCommandResult Bound = MVVMTest::Run(TEXT("bind_property"), MVVMBindParams(Fixture, TEXT("TitleText"), TEXT("Text"), TEXT("Title")));
	if (!MVVMTest::ExpectOk(*this, TEXT("bind Title to TextBlock.Text"), Bound))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> Compile = MVVMTest::Sub(Bound.Data, TEXT("compile"));
	TestTrue(TEXT("the binding compiled"), Compile.IsValid() && Compile->GetBoolField(TEXT("compiled")));
	TestEqual(TEXT("the binding reports ok"), MVVMTest::Str(MVVMTest::Sub(Bound.Data, TEXT("binding")), TEXT("state")), FString(TEXT("ok")));

	// The compiled widget updates its text when the viewmodel property changes: the acceptance behaviour.
	UWorld* World = GEditor != nullptr ? GEditor->GetEditorWorldContext().World() : nullptr;
	UWidgetBlueprint* Blueprint = Fixture.Widget.Get();
	if (!TestNotNull(TEXT("an editor world"), World) || !TestNotNull(TEXT("generated class"), Blueprint->GeneratedClass.Get()))
	{
		return false;
	}
	Blueprint->bCanCallInitializedWithoutPlayerContext = true;
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	UUserWidget* Instance = CreateWidget<UUserWidget>(World, TSubclassOf<UUserWidget>(Blueprint->GeneratedClass));
	if (!TestNotNull(TEXT("widget instance"), Instance))
	{
		return false;
	}
	TStrongObjectPtr<UUserWidget> Hold(Instance);
	const TSharedRef<SWidget> SlateHold = Instance->TakeWidget();

	// NativeConstruct is protected and only runs for a widget on a viewport; run the class-extension hook it would run (it constructs the view).
	UWidgetBlueprintGeneratedClass* GeneratedClass = Cast<UWidgetBlueprintGeneratedClass>(Instance->GetClass());
	GeneratedClass->ForEachExtension([Instance](UWidgetBlueprintGeneratedClassExtension* Extension) { Extension->Construct(Instance); });
	UMVVMView* View = Instance->GetExtension<UMVVMView>();
	UObject* ViewModel = View != nullptr ? View->GetViewModel(TEXT("PlayerVM")).GetObject() : nullptr;
	UTextBlock* Title = Cast<UTextBlock>(Instance->WidgetTree->FindWidget(TEXT("TitleText")));
	if (!TestNotNull(TEXT("the view exists"), View) || !TestNotNull(TEXT("the viewmodel instance exists"), ViewModel) || !TestNotNull(TEXT("the text block"), Title))
	{
		return false;
	}

	FTextProperty* TitleProperty = CastField<FTextProperty>(ViewModel->GetClass()->FindPropertyByName(TEXT("Title")));
	INotifyFieldValueChanged* Notifier = Cast<INotifyFieldValueChanged>(ViewModel);
	if (!TestNotNull(TEXT("Title property"), TitleProperty) || !TestNotNull(TEXT("notifier"), Notifier))
	{
		return false;
	}
	UE::FieldNotification::FFieldId TitleField;
	Notifier->GetFieldNotificationDescriptor().ForEachField(
		ViewModel->GetClass(),
		[&TitleField](UE::FieldNotification::FFieldId FieldId)
		{
			if (FieldId.GetName() == TEXT("Title"))
			{
				TitleField = FieldId;
				return false;
			}
			return true;
		});
	TestTrue(TEXT("Title is a notifiable field of the instance"), TitleField.IsValid());

	TitleProperty->SetPropertyValue_InContainer(ViewModel, FText::FromString(TEXT("First")));
	Notifier->BroadcastFieldValueChanged(TitleField);
	TestEqual(TEXT("the bound text follows the viewmodel"), Title->GetText().ToString(), FString(TEXT("First")));
	TitleProperty->SetPropertyValue_InContainer(ViewModel, FText::FromString(TEXT("Second")));
	Notifier->BroadcastFieldValueChanged(TitleField);
	TestEqual(TEXT("the bound text follows a later change"), Title->GetText().ToString(), FString(TEXT("Second")));

	GeneratedClass->ForEachExtension([Instance](UWidgetBlueprintGeneratedClassExtension* Extension) { Extension->Destruct(Instance); });
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMVVMConversionTest,
	"Cortex.MVVM.Conversion",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMVVMConversionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	MVVMTest::FFixture Fixture;
	if (!Fixture.Init(*this) || !MVVMTest::ExpectOk(*this, TEXT("attach"), Fixture.Attach()))
	{
		return false;
	}

	// int -> FText without a conversion is refused, naming candidates, and leaves no binding behind.
	const FCortexCommandResult Refused = MVVMTest::Run(TEXT("bind_property"), MVVMBindParams(Fixture, TEXT("CountText"), TEXT("Text"), TEXT("Count")));
	MVVMTest::ExpectError(*this, TEXT("mismatched types"), Refused, TEXT("CONVERSION_REQUIRED"));
	if (Refused.ErrorDetails.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Candidates = nullptr;
		TestTrue(TEXT("candidates are listed"), Refused.ErrorDetails->TryGetArrayField(TEXT("candidates"), Candidates) && Candidates->Num() > 0);
	}
	const FCortexCommandResult Empty = MVVMTest::Run(TEXT("list_bindings"), MVVMTest::Params({{TEXT("widget_blueprint"), Fixture.WidgetPath()}}));
	if (MVVMTest::ExpectOk(*this, TEXT("list after refusal"), Empty))
	{
		TestEqual(TEXT("the refused binding was not created"), MVVMTest::Objects(Empty.Data, TEXT("bindings")).Num(), 0);
	}

	TSharedPtr<FJsonObject> Wrong = MVVMBindParams(Fixture, TEXT("CountText"), TEXT("Text"), TEXT("Count"));
	Wrong->SetStringField(TEXT("conversion"), TEXT("KismetMathLibrary:Add_IntInt"));
	MVVMTest::ExpectError(*this, TEXT("a conversion with the wrong return type"), MVVMTest::Run(TEXT("bind_property"), Wrong), TEXT("INVALID_CONVERSION"));
	TSharedPtr<FJsonObject> Missing = MVVMBindParams(Fixture, TEXT("CountText"), TEXT("Text"), TEXT("Count"));
	Missing->SetStringField(TEXT("conversion"), TEXT("KismetTextLibrary:NoSuchFunction"));
	MVVMTest::ExpectError(*this, TEXT("an unknown conversion"), MVVMTest::Run(TEXT("bind_property"), Missing), TEXT("INVALID_CONVERSION"));

	TSharedPtr<FJsonObject> Good = MVVMBindParams(Fixture, TEXT("CountText"), TEXT("Text"), TEXT("Count"));
	Good->SetStringField(TEXT("conversion"), TEXT("KismetTextLibrary:Conv_IntToText"));
	const FCortexCommandResult Bound = MVVMTest::Run(TEXT("bind_property"), Good);
	if (!MVVMTest::ExpectOk(*this, TEXT("a valid conversion"), Bound))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> Binding = MVVMTest::Sub(Bound.Data, TEXT("binding"));
	TestEqual(TEXT("the binding reads the viewmodel property through the conversion"), MVVMTest::Str(MVVMTest::Sub(Binding, TEXT("source")), TEXT("text")), FString(TEXT("PlayerVM.Count")));
	TestEqual(TEXT("the conversion is reported"), MVVMTest::Str(MVVMTest::Sub(Binding, TEXT("conversion")), TEXT("source_to_destination")), FString(TEXT("Conv_IntToText")));
	TestEqual(TEXT("the binding is healthy"), MVVMTest::Str(Binding, TEXT("state")), FString(TEXT("ok")));

	MVVMTest::ExpectError(*this, TEXT("binding the same pair twice"), MVVMTest::Run(TEXT("bind_property"), Good), TEXT("BINDING_EXISTS"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMVVMEventAndConditionTest,
	"Cortex.MVVM.EventAndCondition",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMVVMEventAndConditionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	MVVMTest::FFixture Fixture;
	if (!Fixture.Init(*this) || !MVVMTest::ExpectOk(*this, TEXT("attach"), Fixture.Attach()))
	{
		return false;
	}

	// A handler that does not exist on the viewmodel is refused.
	const TSharedPtr<FJsonObject> EventParams = MVVMTest::Params({
		{TEXT("widget_blueprint"), Fixture.WidgetPath()}, {TEXT("widget"), TEXT("Btn")}, {TEXT("event"), TEXT("OnClicked")},
		{TEXT("viewmodel"), TEXT("PlayerVM")}, {TEXT("handler"), TEXT("OnPressed")}});
	MVVMTest::ExpectError(*this, TEXT("a missing handler"), MVVMTest::Run(TEXT("bind_event"), EventParams), TEXT("PROPERTY_NOT_FOUND"));
	// A widget property is not an event delegate.
	const TSharedPtr<FJsonObject> NotEvent = MVVMTest::Params({
		{TEXT("widget_blueprint"), Fixture.WidgetPath()}, {TEXT("widget"), TEXT("Btn")}, {TEXT("event"), TEXT("bIsEnabled")},
		{TEXT("viewmodel"), TEXT("PlayerVM")}, {TEXT("handler"), TEXT("OnPressed")}});
	MVVMTest::ExpectError(*this, TEXT("a property used as an event"), MVVMTest::Run(TEXT("bind_event"), NotEvent), TEXT("PROPERTY_NOT_FOUND"));

	UBlueprint* ViewModel = FindObject<UBlueprint>(nullptr, *(Fixture.ViewModelPath + TEXT(".") + FPackageName::GetShortName(Fixture.ViewModelPath)));
	if (!TestNotNull(TEXT("viewmodel Blueprint"), ViewModel))
	{
		return false;
	}
	UEdGraph* Handler = FBlueprintEditorUtils::CreateNewGraph(ViewModel, TEXT("OnPressed"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddFunctionGraph<UClass>(ViewModel, Handler, true, nullptr);

	const FCortexCommandResult Bound = MVVMTest::Run(TEXT("bind_event"), EventParams);
	if (MVVMTest::ExpectOk(*this, TEXT("bind_event once the handler exists (recompiled on demand)"), Bound))
	{
		const TSharedPtr<FJsonObject> Event = MVVMTest::Sub(Bound.Data, TEXT("event"));
		TestEqual(TEXT("the event is bound"), MVVMTest::Str(MVVMTest::Sub(Event, TEXT("event")), TEXT("text")), FString(TEXT("Btn.OnClicked")));
		TestEqual(TEXT("the handler is the viewmodel function"), MVVMTest::Str(MVVMTest::Sub(Event, TEXT("handler")), TEXT("text")), FString(TEXT("PlayerVM.OnPressed")));
		TestEqual(TEXT("the event is healthy"), MVVMTest::Str(Event, TEXT("state")), FString(TEXT("ok")));
	}

	TSharedPtr<FJsonObject> Condition = MVVMTest::Params({
		{TEXT("widget_blueprint"), Fixture.WidgetPath()}, {TEXT("viewmodel"), TEXT("PlayerVM")}, {TEXT("vm_property"), TEXT("Count")},
		{TEXT("op"), TEXT(">")}, {TEXT("widget"), TEXT("CountText")}, {TEXT("widget_property"), TEXT("bIsEnabled")}});
	MVVMTest::ExpectError(*this, TEXT("a condition without a value"), MVVMTest::Run(TEXT("add_condition"), Condition), CortexErrorCodes::InvalidField);
	Condition->SetNumberField(TEXT("value"), 3);
	const FCortexCommandResult Added = MVVMTest::Run(TEXT("add_condition"), Condition);
	if (MVVMTest::ExpectOk(*this, TEXT("add_condition"), Added))
	{
		const TSharedPtr<FJsonObject> Described = MVVMTest::Sub(Added.Data, TEXT("condition"));
		TestEqual(TEXT("the operation"), MVVMTest::Str(Described, TEXT("op")), FString(TEXT("more_than")));
		TestEqual(TEXT("the value"), Described->GetNumberField(TEXT("value")), 3.0);
	}
	Condition->SetStringField(TEXT("vm_property"), TEXT("Title"));
	MVVMTest::ExpectError(*this, TEXT("a text property as a condition source"), MVVMTest::Run(TEXT("add_condition"), Condition), TEXT("INVALID_BINDING"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMVVMOrphanRepairTest,
	"Cortex.MVVM.OrphanRepair",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMVVMOrphanRepairTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	MVVMTest::FFixture Fixture;
	if (!Fixture.Init(*this) || !MVVMTest::ExpectOk(*this, TEXT("attach"), Fixture.Attach()))
	{
		return false;
	}
	if (!MVVMTest::ExpectOk(*this, TEXT("bind Title"), MVVMTest::Run(TEXT("bind_property"), MVVMBindParams(Fixture, TEXT("TitleText"), TEXT("Text"), TEXT("Title")))))
	{
		return false;
	}

	// An unattached viewmodel name and an unknown widget never create a binding.
	TSharedPtr<FJsonObject> BadVm = MVVMBindParams(Fixture, TEXT("TitleText"), TEXT("ToolTipText"), TEXT("Title"));
	BadVm->SetStringField(TEXT("viewmodel"), TEXT("Nope"));
	MVVMTest::ExpectError(*this, TEXT("an unattached viewmodel"), MVVMTest::Run(TEXT("bind_property"), BadVm), TEXT("VIEWMODEL_NOT_FOUND"));
	MVVMTest::ExpectError(
		*this, TEXT("an unknown widget"),
		MVVMTest::Run(TEXT("bind_property"), MVVMBindParams(Fixture, TEXT("NoSuchWidget"), TEXT("Text"), TEXT("Title"))),
		CortexErrorCodes::WidgetNotFound);

	// Deleting the bound widget leaves an orphan that list_bindings and repair report; nothing is removed.
	UWidget* Title = Fixture.Widget->WidgetTree->FindWidget(TEXT("TitleText"));
	if (!TestNotNull(TEXT("title text"), Title))
	{
		return false;
	}
	// Compiling a binding whose widget is gone is an engine-reported error, once per compile.
	AddExpectedError(TEXT("Could not find the targeted widget: TitleText"), EAutomationExpectedErrorFlags::Contains, 0);
	// The same removal the designer performs: out of the tree, out of the name table, renamed away.
	Fixture.Widget->WidgetTree->RemoveWidget(Title);
	Title->Rename(nullptr, GetTransientPackage());
	Fixture.Widget->OnVariableRemoved(TEXT("TitleText"));
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Fixture.Widget.Get());

	const FCortexCommandResult Listed = MVVMTest::Run(TEXT("list_bindings"), MVVMTest::Params({{TEXT("widget_blueprint"), Fixture.WidgetPath()}}));
	if (MVVMTest::ExpectOk(*this, TEXT("list_bindings"), Listed))
	{
		TestEqual(TEXT("one orphaned binding is counted"), static_cast<int32>(Listed.Data->GetNumberField(TEXT("orphaned_count"))), 1);
		const TArray<TSharedPtr<FJsonObject>> Bindings = MVVMTest::Objects(Listed.Data, TEXT("bindings"));
		if (TestEqual(TEXT("the binding is still listed"), Bindings.Num(), 1))
		{
			TestEqual(TEXT("its state"), MVVMTest::Str(Bindings[0], TEXT("state")), FString(TEXT("orphaned")));
			TestTrue(TEXT("its reason names the widget"), MVVMTest::Str(Bindings[0], TEXT("orphan_reason")).Contains(TEXT("TitleText")));
		}
	}

	const FCortexCommandResult Repaired = MVVMTest::Run(TEXT("repair"), MVVMTest::Params({{TEXT("widget_blueprint"), Fixture.WidgetPath()}}));
	if (MVVMTest::ExpectOk(*this, TEXT("repair"), Repaired))
	{
		TestEqual(TEXT("repair reports the orphan"), static_cast<int32>(Repaired.Data->GetNumberField(TEXT("orphaned_count"))), 1);
		const TSharedPtr<FJsonObject> Compile = MVVMTest::Sub(Repaired.Data, TEXT("compile"));
		TestTrue(TEXT("repair compiled and the compile reports the missing widget"), Compile.IsValid() && Compile->GetNumberField(TEXT("error_count")) > 0);
	}
	const FCortexCommandResult After = MVVMTest::Run(TEXT("list_bindings"), MVVMTest::Params({{TEXT("widget_blueprint"), Fixture.WidgetPath()}}));
	if (MVVMTest::ExpectOk(*this, TEXT("list after repair"), After))
	{
		TestEqual(TEXT("repair did not delete the orphan"), MVVMTest::Objects(After.Data, TEXT("bindings")).Num(), 1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMVVMCompileStateTest,
	"Cortex.MVVM.CompileState",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMVVMCompileStateTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	MVVMTest::FFixture Fixture;
	if (!Fixture.Init(*this) || !MVVMTest::ExpectOk(*this, TEXT("attach"), Fixture.Attach()))
	{
		return false;
	}

	// compile=false leaves the widget dirty, and both the mutation and list_bindings say so.
	TSharedPtr<FJsonObject> Params = MVVMBindParams(Fixture, TEXT("TitleText"), TEXT("Text"), TEXT("Title"));
	Params->SetBoolField(TEXT("compile"), false);
	const FCortexCommandResult Bound = MVVMTest::Run(TEXT("bind_property"), Params);
	if (!MVVMTest::ExpectOk(*this, TEXT("bind without compiling"), Bound))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> Skipped = MVVMTest::Sub(Bound.Data, TEXT("compile"));
	TestTrue(TEXT("the mutation reports it did not compile"), Skipped.IsValid() && !Skipped->GetBoolField(TEXT("compiled")));

	const FCortexCommandResult Dirty = MVVMTest::Run(TEXT("list_bindings"), MVVMTest::Params({{TEXT("widget_blueprint"), Fixture.WidgetPath()}}));
	if (MVVMTest::ExpectOk(*this, TEXT("list_bindings on a dirty widget"), Dirty))
	{
		TestFalse(TEXT("a dirty widget is not compiled"), Dirty.Data->GetBoolField(TEXT("compiled")));
		TestFalse(TEXT("so the binding messages are stale"), Dirty.Data->GetBoolField(TEXT("messages_current")));
	}

	const FCortexCommandResult Fresh = MVVMTest::Run(TEXT("list_bindings"), MVVMTest::Params({{TEXT("widget_blueprint"), Fixture.WidgetPath()}}, {{TEXT("compile"), true}}));
	if (MVVMTest::ExpectOk(*this, TEXT("list_bindings compile=true"), Fresh))
	{
		TestTrue(TEXT("compile=true compiles"), Fresh.Data->GetBoolField(TEXT("compiled")));
		TestTrue(TEXT("and the messages are current"), Fresh.Data->GetBoolField(TEXT("messages_current")));
	}

	// A list_bindings on a widget without a view reports it instead of failing.
	MVVMTest::FFixture Bare;
	Bare.Widget = TStrongObjectPtr<UWidgetBlueprint>(MVVMTest::FFixture::MakeWidgetBlueprint(FString::Printf(TEXT("WBP_MVVM_Bare_%s"), *Bare.Suffix), false));
	const FCortexCommandResult NoView = MVVMTest::Run(TEXT("list_bindings"), MVVMTest::Params({{TEXT("widget_blueprint"), Bare.WidgetPath()}}));
	if (MVVMTest::ExpectOk(*this, TEXT("list_bindings without a view"), NoView))
	{
		TestFalse(TEXT("no view"), NoView.Data->GetBoolField(TEXT("has_view")));
	}
	MVVMTest::ExpectError(
		*this, TEXT("repair without a view"),
		MVVMTest::Run(TEXT("repair"), MVVMTest::Params({{TEXT("widget_blueprint"), Bare.WidgetPath()}})),
		TEXT("NO_VIEW"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMVVMListExtensionTest,
	"Cortex.MVVM.ListExtension",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMVVMListExtensionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	MVVMTest::FFixture Fixture;
	MVVMTest::FFixture Entry;
	if (!Fixture.Init(*this) || !Entry.Init(*this) || !MVVMTest::ExpectOk(*this, TEXT("attach the host viewmodel"), Fixture.Attach()))
	{
		return false;
	}
	UCanvasPanel* Root = Cast<UCanvasPanel>(Fixture.Widget->WidgetTree->RootWidget);
	Root->AddChild(Fixture.Widget->WidgetTree->ConstructWidget<UListView>(UListView::StaticClass(), TEXT("Items")));
	Fixture.Widget->OnVariableAdded(TEXT("Items"));

	const TSharedPtr<FJsonObject> ExtensionParams = MVVMTest::Params({
		{TEXT("widget_blueprint"), Fixture.WidgetPath()}, {TEXT("list_widget"), TEXT("Items")}, {TEXT("entry_widget"), Entry.WidgetPath()}});
	MVVMTest::ExpectError(
		*this, TEXT("an entry widget without a viewmodel"),
		MVVMTest::Run(TEXT("add_list_extension"), ExtensionParams), TEXT("NO_VIEW"));

	if (!MVVMTest::ExpectOk(*this, TEXT("attach the entry viewmodel"), Entry.Attach(TEXT("ItemVM"))))
	{
		return false;
	}
	TSharedPtr<FJsonObject> NotAList = MVVMTest::Params({
		{TEXT("widget_blueprint"), Fixture.WidgetPath()}, {TEXT("list_widget"), TEXT("TitleText")}, {TEXT("entry_widget"), Entry.WidgetPath()}});
	MVVMTest::ExpectError(*this, TEXT("a widget that is not a list view"), MVVMTest::Run(TEXT("add_list_extension"), NotAList), CortexErrorCodes::WidgetNotFound);

	const FCortexCommandResult Added = MVVMTest::Run(TEXT("add_list_extension"), ExtensionParams);
	if (!MVVMTest::ExpectOk(*this, TEXT("add_list_extension"), Added))
	{
		return false;
	}
	// Without the items binding the compiler warns; binding an array of entry viewmodels to SetListItems clears it.
	const TSharedPtr<FJsonObject> WarnedCompile = MVVMTest::Sub(Added.Data, TEXT("compile"));
	TestEqual(TEXT("the extension alone warns about the missing items binding"), WarnedCompile->GetNumberField(TEXT("warning_count")), 1.0);

	const FString EntryClassPath = Entry.ViewModelPath + TEXT(".") + FPackageName::GetShortName(Entry.ViewModelPath) + TEXT("_C");
	MVVMTest::ExpectOk(*this, TEXT("add the items array property"), MVVMTest::Run(TEXT("add_property"), MVVMTest::Params({
		{TEXT("viewmodel"), Fixture.ViewModelPath}, {TEXT("name"), TEXT("Items")}, {TEXT("type"), FString::Printf(TEXT("array<%s>"), *EntryClassPath)}})));
	TSharedPtr<FJsonObject> ItemsBinding = MVVMBindParams(Fixture, TEXT("Items"), TEXT("SetListItems"), TEXT("Items"));
	const FCortexCommandResult ItemsBound = MVVMTest::Run(TEXT("bind_property"), ItemsBinding);
	if (MVVMTest::ExpectOk(*this, TEXT("bind the items array to SetListItems"), ItemsBound))
	{
		const TSharedPtr<FJsonObject> Compile = MVVMTest::Sub(ItemsBound.Data, TEXT("compile"));
		TestEqual(TEXT("the missing-items-binding warning is gone"), Compile->GetNumberField(TEXT("warning_count")), 0.0);
		TestEqual(TEXT("no compile errors"), Compile->GetNumberField(TEXT("error_count")), 0.0);
	}
	TestEqual(TEXT("the only entry viewmodel is chosen"), MVVMTest::Str(Added.Data, TEXT("entry_viewmodel")), FString(TEXT("ItemVM")));
	TestTrue(TEXT("the entry widget gained the list entry interface"), Added.Data->GetBoolField(TEXT("entry_interface_added")));

	// Repeating is idempotent: the extension exists once and the interface is not added again.
	const FCortexCommandResult Again = MVVMTest::Run(TEXT("add_list_extension"), ExtensionParams);
	if (MVVMTest::ExpectOk(*this, TEXT("add_list_extension again"), Again))
	{
		TestFalse(TEXT("no second interface"), Again.Data->GetBoolField(TEXT("entry_interface_added")));
	}
	const FCortexCommandResult Listed = MVVMTest::Run(TEXT("list_bindings"), MVVMTest::Params({{TEXT("widget_blueprint"), Fixture.WidgetPath()}}));
	if (MVVMTest::ExpectOk(*this, TEXT("list_bindings"), Listed))
	{
		const TArray<TSharedPtr<FJsonObject>> Extensions = MVVMTest::Objects(Listed.Data, TEXT("extensions"));
		if (TestEqual(TEXT("one list extension"), Extensions.Num(), 1))
		{
			TestEqual(TEXT("it targets the list"), MVVMTest::Str(Extensions[0], TEXT("widget")), FString(TEXT("Items")));
			TestFalse(TEXT("and names an entry viewmodel"), MVVMTest::Str(Extensions[0], TEXT("entry_viewmodel_id")).IsEmpty());
		}
	}
	return true;
}
