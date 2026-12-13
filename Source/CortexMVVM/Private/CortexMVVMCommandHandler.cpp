#include "CortexMVVMCommandHandler.h"

#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Operations/CortexMVVMBindingOps.h"
#include "Operations/CortexMVVMReadOps.h"
#include "Operations/CortexMVVMViewModelOps.h"

FCortexCommandResult FCortexMVVMCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	(void)DeferredCallback;
	using namespace CortexMVVM;

	if (Command == TEXT("create_viewmodel"))
	{
		return CreateViewModel(Params);
	}
	if (Command == TEXT("add_property"))
	{
		return AddProperty(Params);
	}
	if (Command == TEXT("attach"))
	{
		return Attach(Params);
	}
	if (Command == TEXT("bind_property"))
	{
		return BindProperty(Params);
	}
	if (Command == TEXT("bind_event"))
	{
		return BindEvent(Params);
	}
	if (Command == TEXT("add_list_extension"))
	{
		return AddListExtension(Params);
	}
	if (Command == TEXT("add_condition"))
	{
		return AddCondition(Params);
	}
	if (Command == TEXT("repair"))
	{
		return Repair(Params);
	}
	if (Command == TEXT("list_bindings"))
	{
		return ListBindings(Params);
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown mvvm command: %s"), *Command));
}

TArray<FCortexCommandInfo> FCortexMVVMCommandHandler::GetSupportedCommands() const
{
	TArray<FCortexCommandInfo> Commands;

	Commands.Add(
		FCortexCommandInfo{
			TEXT("create_viewmodel"),
			TEXT("Create a viewmodel Blueprint (parent MVVMViewModelBase unless given), compile it and save it. Mutating.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("New Blueprint asset path, e.g. /Game/UI/VM_Player"))
			.Optional(TEXT("parent"), TEXT("string"), TEXT("Parent viewmodel class path (/Script/... or Blueprint asset path); default MVVMViewModelBase"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the new package; default true"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_property"),
			TEXT("Add a typed variable to a viewmodel Blueprint, field-notify by default so setters broadcast to bound widgets, then compile. Mutating.")
		}
			.Required(TEXT("viewmodel"), TEXT("string"), TEXT("Viewmodel Blueprint asset path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("New property name"))
			.Required(TEXT("type"), TEXT("string"), TEXT("bool, int, float, double, string, name, text, a class or struct name, or array<T>"))
			.Optional(TEXT("notify"), TEXT("boolean"), TEXT("Mark the property Field Notify; default true"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the Blueprint; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("attach"),
			TEXT("Attach a viewmodel class or Blueprint to a Widget Blueprint's view (creating the view when needed). Mutating; compiles by default.")
		}
			.Required(TEXT("widget_blueprint"), TEXT("string"), TEXT("Widget Blueprint asset path"))
			.Required(TEXT("viewmodel"), TEXT("string"), TEXT("Viewmodel Blueprint asset path or /Script class path"))
			.Optional(TEXT("name"), TEXT("string"), TEXT("Name of the viewmodel in the widget; default derived from the class"))
			.Optional(TEXT("creation_type"), TEXT("string"), TEXT("How the widget gets its viewmodel instance: manual (engine default; set it at runtime), create_instance (the widget creates one) or global (from the global viewmodel collection; needs global_identifier)"))
			.Optional(TEXT("global_identifier"), TEXT("string"), TEXT("Global viewmodel collection identifier; required for creation_type global"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the change; default true"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save after the change (implies compile); default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("bind_property"),
			TEXT("Bind a widget property (or one-argument function) to a viewmodel property. Refuses a type mismatch without a valid conversion function. Mutating; compiles by default and reports the binding's compile state.")
		}
			.Required(TEXT("widget_blueprint"), TEXT("string"), TEXT("Widget Blueprint asset path"))
			.Required(TEXT("widget"), TEXT("string"), TEXT("Widget name in the widget tree"))
			.Required(TEXT("widget_property"), TEXT("string"), TEXT("Widget property or function name, e.g. Text"))
			.Required(TEXT("viewmodel"), TEXT("string"), TEXT("Attached viewmodel name"))
			.Required(TEXT("vm_property"), TEXT("string"), TEXT("Viewmodel property or getter name"))
			.Optional(TEXT("conversion"), TEXT("string"), TEXT("Conversion function as ClassName:FunctionName; required when the types differ"))
			.Optional(TEXT("mode"), TEXT("string"), TEXT("one_time, one_way (default) or two_way; a conversion needs one_time or one_way"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the change; default true"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save after the change (implies compile); default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("bind_event"),
			TEXT("Bind a widget event delegate (e.g. OnClicked) to a viewmodel function. Mutating; compiles by default.")
		}
			.Required(TEXT("widget_blueprint"), TEXT("string"), TEXT("Widget Blueprint asset path"))
			.Required(TEXT("widget"), TEXT("string"), TEXT("Widget name in the widget tree"))
			.Required(TEXT("event"), TEXT("string"), TEXT("Widget event delegate name"))
			.Required(TEXT("viewmodel"), TEXT("string"), TEXT("Attached viewmodel name"))
			.Required(TEXT("handler"), TEXT("string"), TEXT("Viewmodel function name"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the change; default true"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save after the change (implies compile); default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_list_extension"),
			TEXT("Make a list view create one entry widget per item: set the list's entry widget class and bind each entry to one of the entry widget's viewmodels. Mutating; compiles by default.")
		}
			.Required(TEXT("widget_blueprint"), TEXT("string"), TEXT("Widget Blueprint asset path that contains the list"))
			.Required(TEXT("list_widget"), TEXT("string"), TEXT("List view widget name"))
			.Required(TEXT("entry_widget"), TEXT("string"), TEXT("Entry Widget Blueprint asset path (it must have a viewmodel)"))
			.Optional(TEXT("entry_viewmodel"), TEXT("string"), TEXT("Entry widget viewmodel name; required when it has several"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the change; default true"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save after the change (implies compile); default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_condition"),
			TEXT("Add a condition: a viewmodel numeric or bool value compared with a constant drives a widget field. Mutating; compiles by default.")
		}
			.Required(TEXT("widget_blueprint"), TEXT("string"), TEXT("Widget Blueprint asset path"))
			.Required(TEXT("viewmodel"), TEXT("string"), TEXT("Attached viewmodel name"))
			.Required(TEXT("vm_property"), TEXT("string"), TEXT("Numeric or bool viewmodel property"))
			.Required(TEXT("op"), TEXT("string"), TEXT("equal, not_equal, more_than, more_than_or_equal, less_than, less_than_or_equal or between_inclusive (symbols == != > >= < <= accepted)"))
			.Required(TEXT("value"), TEXT("number"), TEXT("Constant to compare with"))
			.Optional(TEXT("max_value"), TEXT("number"), TEXT("Upper bound for between_inclusive"))
			.Required(TEXT("widget"), TEXT("string"), TEXT("Destination widget name"))
			.Required(TEXT("widget_property"), TEXT("string"), TEXT("Destination widget property or function"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the change; default true"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save after the change (implies compile); default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("repair"),
			TEXT("Rebuild the binding wrapper graphs, report bindings whose widget, viewmodel or field no longer exists (they are left untouched), then compile. Mutating.")
		}
			.Required(TEXT("widget_blueprint"), TEXT("string"), TEXT("Widget Blueprint asset path"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save after the repair; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("list_bindings"),
			TEXT("List a Widget Blueprint's viewmodels, property bindings, event bindings, conditions and list extensions with source, destination, conversion, orphan state and compile state. Read-only unless compile=true.")
		}
			.Required(TEXT("widget_blueprint"), TEXT("string"), TEXT("Widget Blueprint asset path"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile first so the messages are current; default false"))
			.StrictParams()
	);

	return Commands;
}
