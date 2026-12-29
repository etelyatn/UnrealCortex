#include "CortexObjectCommandHandler.h"
#include "CortexCommandRouter.h"
#include "Operations/CortexObjectLiveOps.h"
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
	if (Command == TEXT("find"))
	{
		return FCortexObjectLiveOps::Find(Params);
	}
	if (Command == TEXT("call"))
	{
		return FCortexObjectLiveOps::Call(Params);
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
		"/Game/Blueprints/BP_Lift.Default__BP_Lift_C. Level and object.find replies return object_path values "
		"usable here. In a play session also: player_controller, pawn, game_instance, game_state or "
		"subsystem:<Class>");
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
		FCortexCommandInfo{ TEXT("find"), TEXT("Find live objects by class (subclasses included) in the play session or the editor world. Returns object_path, name, class, actor label and optionally property values, sorted by path") }
			.Required(TEXT("class"), TEXT("string"), TEXT("Short class name (CharacterMovementComponent, BP_Door), /Script/Module.Class, or a Blueprint asset path"))
			.Optional(TEXT("world"), TEXT("string"), TEXT("\"pie\" (default) or \"editor\""))
			.Optional(TEXT("name_contains"), TEXT("string"), TEXT("Case-insensitive substring of the object name or actor label"))
			.Optional(TEXT("outer"), TEXT("string"), TEXT("Only objects inside this one (object path or selector)"))
			.Optional(TEXT("properties"), TEXT("array"), TEXT("Up to 20 property paths to read on each result"))
			.Optional(TEXT("limit"), TEXT("integer"), TEXT("Maximum objects returned (1-200, default 50); total counts every match"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("call"), TEXT("Call a BlueprintCallable or BlueprintPure function on an object of the running play session and return ReturnValue and out params. Not undoable") }
			.Required(TEXT("object_path"), TEXT("string"), ObjectPathDescription)
			.Required(TEXT("function"), TEXT("string"), TEXT("Function name; Blueprint display names of K2_ functions work, e.g. GetActorLocation"))
			.Optional(TEXT("args"), TEXT("object"), TEXT("Parameter name to value, in the forms object.set accepts; C++ defaults fill omitted ones"))
			.StrictParams(),
	};
}
