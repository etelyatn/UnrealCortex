#include "CortexObjectCommandHandler.h"
#include "CortexCommandRouter.h"
#include "Operations/CortexObjectPropertyOps.h"

FCortexCommandResult FCortexObjectCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	(void)DeferredCallback;

	if (Command == TEXT("describe"))
	{
		return FCortexObjectPropertyOps::Describe(Params);
	}
	if (Command == TEXT("get"))
	{
		return FCortexObjectPropertyOps::Get(Params);
	}
	if (Command == TEXT("set"))
	{
		return FCortexObjectPropertyOps::Set(Params);
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown object command: %s"), *Command));
}

TArray<FCortexCommandInfo> FCortexObjectCommandHandler::GetSupportedCommands() const
{
	const TCHAR* const ObjectPathDescription = TEXT(
		"Object path, e.g. asset /Game/Data/DA_Balance.DA_Balance, map actor "
		"/Game/Maps/Demo.Demo:PersistentLevel.PointLight_0, component "
		"/Game/Maps/Demo.Demo:PersistentLevel.PointLight_0.LightComponent0, or Blueprint CDO "
		"/Game/Blueprints/BP_Lift.Default__BP_Lift_C. level replies return object_path values usable here");
	return {
		FCortexCommandInfo{ TEXT("describe"), TEXT("Enumerate an object's reflected property tree: path, type, export-text value, editability (CPF_Edit without EditConst/Transient/Deprecated), category and the blocking reason. Descends into struct members and array elements up to `depth`; object references are not descended") }
			.Required(TEXT("object_path"), TEXT("string"), ObjectPathDescription)
			.Optional(TEXT("depth"), TEXT("integer"), TEXT("Traversal depth below the object (1-4, default 1); 1 lists direct properties only"))
			.Optional(TEXT("max_properties"), TEXT("integer"), TEXT("Maximum property rows (1-2000, default 200); a capped walk reports truncated=true"))
			.Optional(TEXT("filter"), TEXT("string"), TEXT("Case-insensitive substring match against the fully qualified property path"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("get"), TEXT("Read one property path on any loaded object as engine export text") }
			.Required(TEXT("object_path"), TEXT("string"), ObjectPathDescription)
			.Required(TEXT("property_path"), TEXT("string"), TEXT("Dotted path with optional array indices, e.g. LightComponent.Intensity or NestedArray[2].Number"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("set"), TEXT("Set one property path on any loaded object. Non-CDO writes are one undo step; CDO writes apply without a transaction and are not undoable. Values are engine text when the JSON value is a string and structured JSON otherwise. Refuses EditConst, Transient and Deprecated properties unless force is true; dry_run validates and reports old/new without writing") }
			.Required(TEXT("object_path"), TEXT("string"), ObjectPathDescription)
			.Required(TEXT("property_path"), TEXT("string"), TEXT("Dotted path with optional array indices, e.g. LightComponent.Intensity or NestedArray[2].Number"))
			.Required(TEXT("value"), TEXT("any"), TEXT("Engine text string, or structured JSON for structs, arrays, enums, object references and FText"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate and return old/new without Modify, transaction or write"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Apply even when the property is EditConst, Transient or Deprecated; the bypass is reported in warnings and forced=true"))
			.StrictParams(),
	};
}
