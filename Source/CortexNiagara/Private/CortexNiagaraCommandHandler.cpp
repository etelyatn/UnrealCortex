#include "CortexNiagaraCommandHandler.h"

#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Operations/CortexNiagaraAuthorOps.h"
#include "Operations/CortexNiagaraReadOps.h"

FCortexCommandResult FCortexNiagaraCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	if (Command == TEXT("list_systems"))
	{
		return FCortexNiagaraReadOps::ListSystems(Params);
	}
	if (Command == TEXT("get_system"))
	{
		return FCortexNiagaraReadOps::GetSystem(Params);
	}
	if (Command == TEXT("get_emitter"))
	{
		return FCortexNiagaraReadOps::GetEmitter(Params);
	}
	if (Command == TEXT("get_compile_state"))
	{
		return FCortexNiagaraReadOps::GetCompileState(Params);
	}
	if (Command == TEXT("list_component_vars"))
	{
		return FCortexNiagaraReadOps::ListComponentVars(Params);
	}
	if (Command == TEXT("create_system"))
	{
		return FCortexNiagaraAuthorOps::CreateSystem(Params);
	}
	if (Command == TEXT("add_emitter"))
	{
		return FCortexNiagaraAuthorOps::AddEmitter(Params);
	}
	if (Command == TEXT("add_module"))
	{
		return FCortexNiagaraAuthorOps::AddModule(Params);
	}
	if (Command == TEXT("set_module_input"))
	{
		return FCortexNiagaraAuthorOps::SetModuleInput(Params);
	}
	if (Command == TEXT("set_user_parameter"))
	{
		return FCortexNiagaraAuthorOps::SetUserParameter(Params);
	}
	if (Command == TEXT("compile"))
	{
		return FCortexNiagaraAuthorOps::Compile(Params, MoveTemp(DeferredCallback));
	}
	if (Command == TEXT("set_component_var"))
	{
		return FCortexNiagaraAuthorOps::SetComponentVar(Params);
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown niagara command: %s"), *Command));
}

TArray<FCortexCommandInfo> FCortexNiagaraCommandHandler::GetSupportedCommands() const
{
	TArray<FCortexCommandInfo> Commands;

	Commands.Add(
		FCortexCommandInfo{
			TEXT("list_systems"),
			TEXT("List Niagara system assets by path and query through the Asset Registry. Read-only.")
		}
			.Optional(TEXT("path_filter"), TEXT("string"), TEXT("Package path prefix such as /Game/VFX"))
			.Optional(TEXT("query"), TEXT("string"), TEXT("Case-insensitive substring matched against the object and package path"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum systems returned; default 50, max 200"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("get_system"),
			TEXT("Inspect a Niagara system summary: emitters with versions and renderers, user parameters with defaults, fixed bounds, warmup, effect type, compile summary and fingerprint. Read-only; pass include=[\"stacks\"] or use get_emitter for module stacks and input values.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Niagara system asset path"))
			.Optional(TEXT("include"), TEXT("array"), TEXT("Opt-in sections: emitters, stacks, user_params, bounds, compile. Unknown entries are INVALID_FIELD; absent returns the summary (emitters, user_params, bounds, compile) and omits stacks; pass 'stacks' for full module/input details"))
			.Optional(TEXT("emitter_limit"), TEXT("number"), TEXT("Maximum emitters returned; default 50, max 200"))
			.Optional(TEXT("module_limit"), TEXT("number"), TEXT("Maximum modules per stack returned; default 100, max 300"))
			.Optional(TEXT("input_limit"), TEXT("number"), TEXT("Maximum inputs per module returned; default 64, max 200"))
			.Optional(TEXT("param_limit"), TEXT("number"), TEXT("Maximum user parameters returned; default 200, max 500"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("get_emitter"),
			TEXT("Inspect one emitter's stacks: modules per script usage with input names, types, value modes and local values. Read-only.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Niagara system asset path"))
			.Required(TEXT("emitter"), TEXT("string"), TEXT("Emitter id GUID, id name or handle name"))
			.Optional(TEXT("usage"), TEXT("string"), TEXT("emitter_spawn, emitter_update, particle_spawn or particle_update; absent reads every script"))
			.Optional(TEXT("module_limit"), TEXT("number"), TEXT("Maximum modules per stack returned; default 100, max 300"))
			.Optional(TEXT("input_limit"), TEXT("number"), TEXT("Maximum inputs per module returned; default 64, max 200"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("get_compile_state"),
			TEXT("Read per-script compile status and compile events attributed to their module and pin. Read-only.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Niagara system asset path"))
			.Optional(TEXT("severity"), TEXT("string"), TEXT("error, warning or all; default all"))
			.Optional(TEXT("event_limit"), TEXT("number"), TEXT("Maximum events returned across all scripts; default 100, max 500"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("list_component_vars"),
			TEXT("List a Niagara component's system user parameters, their declared defaults and the current runtime overrides. Read-only.")
		}
			.Required(TEXT("actor"), TEXT("string"), TEXT("Actor label, object name or path; PIE world first when PIE is active"))
			.Optional(TEXT("component"), TEXT("string"), TEXT("Niagara component name; default: the actor's only Niagara component"))
			.Optional(TEXT("world"), TEXT("string"), TEXT("pie, editor or auto; default auto (pie when PIE is active, else editor)"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("create_system"),
			TEXT("Create a Niagara system asset, empty or duplicated from a system template. Saves by default. Mutating.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("New system object or package path"))
			.Optional(TEXT("template"), TEXT("string"), TEXT("Existing Niagara system asset to duplicate"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the new package to disk; default true"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_emitter"),
			TEXT("Add an emitter from a template asset to a Niagara system. Mutating; inspect first, pass the current fingerprint; defaults dry_run=false, save=false. The engine context asks for a compile, which it may coalesce while another is outstanding.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Niagara system asset path"))
			.Optional(TEXT("template"), TEXT("string"), TEXT("Emitter template path or short name under /Niagara/DefaultAssets/Templates/Emitters; default Minimal"))
			.Optional(TEXT("name"), TEXT("string"), TEXT("Emitter handle name; default derived from the template"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Shared Cortex asset fingerprint from niagara.get_system"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating or dirtying; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; default false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_module"),
			TEXT("Add a module script to one emitter stack usage and apply optional input values. Mutating; inspect first, pass the current fingerprint; defaults dry_run=false, save=false. The engine context asks for a compile, which it may coalesce while another is outstanding.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Niagara system asset path"))
			.Required(TEXT("emitter"), TEXT("string"), TEXT("Emitter handle name or id GUID"))
			.Required(TEXT("source"), TEXT("string"), TEXT("Module script path or short name under /Niagara/Modules"))
			.Optional(TEXT("usage"), TEXT("string"), TEXT("Target stack: emitter_spawn, emitter_update, particle_spawn or particle_update; default emitter_update"))
			.Optional(TEXT("after"), TEXT("string"), TEXT("Existing module name in that stack to insert after; absent appends"))
			.Optional(TEXT("enabled"), TEXT("boolean"), TEXT("Module enabled state; default true"))
			.Optional(TEXT("inputs"), TEXT("object"), TEXT("Input name to value map applied after the module is added"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Shared Cortex asset fingerprint from niagara.get_system"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating or dirtying; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; default false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("set_module_input"),
			TEXT("Write one local module input value using the editor's rapid-iteration or override-pin path. Refuses linked, data, object and dynamic inputs. Mutating; inspect first, pass the current fingerprint; defaults dry_run=false, save=false. The engine context asks for a compile, which it may coalesce while another is outstanding.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Niagara system asset path"))
			.Required(TEXT("emitter"), TEXT("string"), TEXT("Emitter handle name or id GUID"))
			.Required(TEXT("module"), TEXT("string"), TEXT("Module function name in the emitter stack"))
			.Required(TEXT("input"), TEXT("string"), TEXT("Module input name"))
			.Required(TEXT("value"), TEXT("any"), TEXT("Local value: number, boolean, enum entry name, or array of two to four numbers"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Shared Cortex asset fingerprint from niagara.get_system"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating or dirtying; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; default false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("set_user_parameter"),
			TEXT("Write a system user parameter's default value. Mutating; inspect first, pass the current fingerprint; defaults dry_run=false, save=false.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Niagara system asset path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("User parameter name, User.Foo or Foo"))
			.Required(TEXT("value"), TEXT("any"), TEXT("Value: number, boolean, enum entry name, or array of two to four numbers"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Shared Cortex asset fingerprint from niagara.get_system"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating or dirtying; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; default false"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("compile"),
			TEXT("Request a Niagara system compile and optionally wait for it without blocking the game thread, returning per-script diagnostics. Mutating only through the compile request.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Niagara system asset path"))
			.Optional(TEXT("wait"), TEXT("boolean"), TEXT("Wait for completion through a game-thread-safe poll; default true"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Force a full recompile; default false"))
			.Optional(TEXT("timeout_seconds"), TEXT("number"), TEXT("Wait budget in seconds; default 60, max 600"))
			.Optional(TEXT("severity"), TEXT("string"), TEXT("error, warning or all; default all"))
			.Optional(TEXT("event_limit"), TEXT("number"), TEXT("Maximum events returned across all scripts; default 100, max 500"))
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("set_component_var"),
			TEXT("Set a user parameter on a Niagara component with the type-directed setter; never recompiles the system. A PIE write drives the running instance; an editor-world write is one undoable level instance override.")
		}
			.Required(TEXT("actor"), TEXT("string"), TEXT("Actor label, object name or path; PIE world first when PIE is active"))
			.Optional(TEXT("component"), TEXT("string"), TEXT("Niagara component name; default: the actor's only Niagara component"))
			.Required(TEXT("name"), TEXT("string"), TEXT("User parameter name, User.Foo or Foo"))
			.Required(TEXT("value"), TEXT("any"), TEXT("Value: number, boolean, enum entry name, or array of two to four numbers"))
			.Optional(TEXT("world"), TEXT("string"), TEXT("pie, editor or auto; default auto (pie when PIE is active, else editor)"))
			.Optional(TEXT("restart"), TEXT("boolean"), TEXT("Reinitialize the component system after the write; default false"))
	);

	return Commands;
}
