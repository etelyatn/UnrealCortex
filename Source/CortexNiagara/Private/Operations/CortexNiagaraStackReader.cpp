#include "Operations/CortexNiagaraStackReader.h"

#include "CortexCommandRouter.h"
#include "CortexNiagaraErrorCodes.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "NiagaraCommon.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraGraph.h"
#include "NiagaraNodeAssignment.h"
#include "NiagaraNodeFunctionCall.h"
#include "NiagaraParameterMapHistory.h"
#include "NiagaraParameterStore.h"
#include "NiagaraScript.h"
#include "NiagaraScriptSource.h"
#include "NiagaraSystem.h"
#include "NiagaraTypes.h"
#include "NiagaraUserRedirectionParameterStore.h"
#include "Operations/CortexNiagaraValue.h"
#include "ViewModels/Stack/NiagaraParameterHandle.h"
#include "ViewModels/Stack/NiagaraStackGraphUtilities.h"

namespace
{
	struct FStackScript
	{
		UNiagaraScript* Script = nullptr;
		FName StackName;
	};

	void CollectStackScripts(const FNiagaraEmitterHandle& Handle, TArray<FStackScript>& OutScripts)
	{
		const FVersionedNiagaraEmitterData* EmitterData = Handle.GetEmitterData();
		if (EmitterData == nullptr)
		{
			return;
		}

		TArray<UNiagaraScript*> Scripts;
		EmitterData->GetScripts(Scripts, /*bCompilableOnly*/ false);

		struct FUsageName
		{
			ENiagaraScriptUsage Usage;
			const TCHAR* Name;
		};
		static const FUsageName StackUsages[] = {
			{ ENiagaraScriptUsage::EmitterSpawnScript, TEXT("EmitterSpawnScript") },
			{ ENiagaraScriptUsage::EmitterUpdateScript, TEXT("EmitterUpdateScript") },
			{ ENiagaraScriptUsage::ParticleSpawnScript, TEXT("ParticleSpawnScript") },
			{ ENiagaraScriptUsage::ParticleUpdateScript, TEXT("ParticleUpdateScript") },
		};

		for (const FUsageName& Entry : StackUsages)
		{
			for (UNiagaraScript* Script : Scripts)
			{
				if (Script != nullptr && Script->GetUsage() == Entry.Usage)
				{
					FStackScript& Added = OutScripts.AddDefaulted_GetRef();
					Added.Script = Script;
					Added.StackName = Entry.Name;
					break;
				}
			}
		}
	}

	UNiagaraGraph* GetScriptGraph(UNiagaraScript* Script)
	{
		if (Script == nullptr)
		{
			return nullptr;
		}
		UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(Script->GetLatestSource());
		return Source != nullptr ? Source->NodeGraph : nullptr;
	}

	void CollectModuleNodes(
		UNiagaraScript* Script,
		UNiagaraGraph* Graph,
		TArray<UNiagaraNodeFunctionCall*>& OutModules)
	{
		if (Script == nullptr || Graph == nullptr)
		{
			return;
		}

		TArray<UNiagaraNode*> Traversal;
		Graph->BuildTraversal(Traversal, Script->GetUsage(), Script->GetUsageId(), false);

		for (UNiagaraNode* Node : Traversal)
		{
			UNiagaraNodeFunctionCall* FunctionCall = Cast<UNiagaraNodeFunctionCall>(Node);
			if (FunctionCall == nullptr)
			{
				continue;
			}
			const UNiagaraScript* CalledScript = FunctionCall->FunctionScript;
			if (CalledScript != nullptr && CalledScript->GetUsage() == ENiagaraScriptUsage::DynamicInput)
			{
				continue;
			}
			OutModules.Add(FunctionCall);
		}
	}

	UEdGraphPin* FindPinByName(UEdGraphNode* Node, const FString& Name)
	{
		if (Node == nullptr)
		{
			return nullptr;
		}
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin != nullptr && Pin->Direction == EGPD_Input && Pin->PinName.ToString().Equals(Name, ESearchCase::CaseSensitive))
			{
				return Pin;
			}
		}
		return nullptr;
	}

	UEdGraphPin* FindOverridePin(UNiagaraNodeFunctionCall* ModuleNode, const FString& AliasedName)
	{
		if (ModuleNode == nullptr)
		{
			return nullptr;
		}
		for (UEdGraphPin* Pin : ModuleNode->Pins)
		{
			if (Pin == nullptr || Pin->Direction != EGPD_Output || Pin->LinkedTo.Num() == 0)
			{
				continue;
			}
			UEdGraphNode* NextNode = Pin->LinkedTo[0] != nullptr ? Pin->LinkedTo[0]->GetOwningNode() : nullptr;
			if (UEdGraphPin* OverridePin = FindPinByName(NextNode, AliasedName))
			{
				return OverridePin;
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonValue> ParsePinDefaultValue(const FNiagaraTypeDefinition& Type, const FString& DefaultValue)
	{
		if (DefaultValue.IsEmpty())
		{
			return nullptr;
		}

		if (Type.IsEnum())
		{
			return MakeShared<FJsonValueString>(DefaultValue);
		}

		if (Type == FNiagaraTypeDefinition::GetFloatDef())
		{
			return MakeShared<FJsonValueNumber>(FCString::Atod(*DefaultValue));
		}
		if (Type == FNiagaraTypeDefinition::GetIntDef())
		{
			return MakeShared<FJsonValueNumber>(FCString::Atoi(*DefaultValue));
		}
		if (Type == FNiagaraTypeDefinition::GetBoolDef())
		{
			return MakeShared<FJsonValueBoolean>(DefaultValue.Equals(TEXT("true"), ESearchCase::IgnoreCase));
		}

		if (Type.GetScriptStruct() != nullptr)
		{
			TArray<FString> Parts;
			DefaultValue.ParseIntoArray(Parts, TEXT(","), true);
			if (Parts.Num() >= 2 && Parts.Num() <= 4)
			{
				TArray<TSharedPtr<FJsonValue>> Numbers;
				for (const FString& Part : Parts)
				{
					Numbers.Add(MakeShared<FJsonValueNumber>(FCString::Atod(*Part.TrimStartAndEnd())));
				}
				return MakeShared<FJsonValueArray>(Numbers);
			}
			if (Parts.Num() == 1 && Type.GetScriptStruct() != nullptr)
			{
				bool bAllNumeric = true;
				for (const TCHAR Character : Parts[0])
				{
					if (!FChar::IsDigit(Character) && Character != TEXT('.') && Character != TEXT('-') && Character != TEXT('+') && Character != TEXT('e') && Character != TEXT('E'))
					{
						bAllNumeric = false;
						break;
					}
				}
				if (bAllNumeric)
				{
					return MakeShared<FJsonValueNumber>(FCString::Atod(*Parts[0]));
				}
			}
		}

		return MakeShared<FJsonValueString>(DefaultValue);
	}

	struct FResolvedInputState
	{
		FString Mode = TEXT("default");
		TSharedPtr<FJsonValue> Value;
		bool bStaticSwitch = false;
		bool bLinked = false;
		FString LinkedNodeClass;
	};

	void ResolveInputState(
		UNiagaraNodeFunctionCall* ModuleNode,
		UNiagaraScript* Script,
		const FVersionedNiagaraEmitter& VersionedEmitter,
		const FNiagaraVariable& InputVariable,
		FResolvedInputState& OutState)
	{
		const FNiagaraTypeDefinition& Type = InputVariable.GetType();
		const FNiagaraParameterHandle InputHandle(InputVariable.GetName());
		const FString InputName = InputHandle.GetName().ToString();

		const FNiagaraParameterHandle AliasedHandle = FNiagaraParameterHandle::CreateAliasedModuleParameterHandle(InputHandle, ModuleNode);
		const FString AliasedName = AliasedHandle.GetParameterHandleString().ToString();

		UEdGraphPin* ValuePin = FindPinByName(ModuleNode, InputName);
		OutState.bStaticSwitch = ValuePin != nullptr;
		if (ValuePin == nullptr)
		{
			ValuePin = FindOverridePin(ModuleNode, AliasedName);
		}

		if (ValuePin != nullptr)
		{
			if (ValuePin->LinkedTo.Num() > 0)
			{
				OutState.Mode = TEXT("linked");
				OutState.bLinked = true;
				if (ValuePin->LinkedTo[0] != nullptr && ValuePin->LinkedTo[0]->GetOwningNode() != nullptr)
				{
					OutState.LinkedNodeClass = ValuePin->LinkedTo[0]->GetOwningNode()->GetClass()->GetName();
				}
				return;
			}
			if (const TSharedPtr<FJsonValue> PinValue = ParsePinDefaultValue(Type, ValuePin->DefaultValue))
			{
				OutState.Mode = TEXT("local");
				OutState.Value = PinValue;
				return;
			}
		}

		if (Type.GetScriptStruct() != nullptr && Script != nullptr)
		{
			const FString UniqueEmitterName = VersionedEmitter.Emitter != nullptr ? VersionedEmitter.Emitter->GetUniqueEmitterName() : FString();
			const FNiagaraVariable InputVariableForRi(Type, FName(*AliasedName));
			const FNiagaraVariable RapidIterationVariable = FNiagaraUtilities::ConvertVariableToRapidIterationConstantName(
				InputVariableForRi,
				UniqueEmitterName.IsEmpty() ? nullptr : *UniqueEmitterName,
				Script->GetUsage());

			if (const uint8* Data = Script->RapidIterationParameters.GetParameterData(RapidIterationVariable))
			{
				OutState.Mode = TEXT("local");
				OutState.Value = FCortexNiagaraValue::LocalStructToJson(Type.GetScriptStruct(), Data);
				return;
			}
		}
	}

	TSharedPtr<FJsonObject> BuildInputJson(
		UNiagaraNodeFunctionCall* ModuleNode,
		UNiagaraScript* Script,
		const FVersionedNiagaraEmitter& VersionedEmitter,
		const FNiagaraVariable& InputVariable,
		const FName& EmitterName)
	{
		(void)EmitterName;

		const FNiagaraTypeDefinition& Type = InputVariable.GetType();
		FResolvedInputState State;
		ResolveInputState(ModuleNode, Script, VersionedEmitter, InputVariable, State);

		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetStringField(TEXT("name"), FNiagaraParameterHandle(InputVariable.GetName()).GetName().ToString());
		Json->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(Type));
		Json->SetBoolField(TEXT("visible"), true);
		Json->SetBoolField(TEXT("editable"), true);
		Json->SetBoolField(TEXT("static_switch"), State.bStaticSwitch);
		Json->SetStringField(TEXT("mode"), State.Mode);
		if (State.bLinked)
		{
			Json->SetBoolField(TEXT("linked"), true);
			if (!State.LinkedNodeClass.IsEmpty())
			{
				Json->SetStringField(TEXT("linked_node_class"), State.LinkedNodeClass);
			}
		}
		if (State.Value.IsValid())
		{
			Json->SetField(TEXT("value"), State.Value);
		}
		return Json;
	}

	TSharedPtr<FJsonObject> BuildModuleJson(
		UNiagaraNodeFunctionCall* ModuleNode,
		UNiagaraScript* Script,
		const FVersionedNiagaraEmitter& VersionedEmitter,
		const FName& EmitterName,
		const FCortexNiagaraReadLimits& Limits,
		bool& bOutTruncated)
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetStringField(TEXT("name"), ModuleNode->GetFunctionName());
		Json->SetBoolField(TEXT("enabled"), ModuleNode->IsNodeEnabled());
		Json->SetBoolField(TEXT("set_parameters"), Cast<UNiagaraNodeAssignment>(ModuleNode) != nullptr);
		if (ModuleNode->FunctionScript != nullptr)
		{
			Json->SetStringField(TEXT("script_path"), ModuleNode->FunctionScript->GetPathName());
		}

		TArray<FNiagaraVariable> Inputs;
		FCompileConstantResolver Resolver(VersionedEmitter, Script->GetUsage());
		FNiagaraStackGraphUtilities::GetStackFunctionInputs(
			*ModuleNode, Inputs, Resolver, FNiagaraStackGraphUtilities::ENiagaraGetStackFunctionInputPinsOptions::ModuleInputsOnly);

		TArray<TSharedPtr<FJsonValue>> InputJson;
		const int32 Count = FMath::Min(Inputs.Num(), Limits.InputLimit);
		bOutTruncated |= Inputs.Num() > Count;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			InputJson.Add(MakeShared<FJsonValueObject>(BuildInputJson(
				ModuleNode, Script, VersionedEmitter, Inputs[Index], EmitterName)));
		}
		Json->SetArrayField(TEXT("inputs"), InputJson);
		return Json;
	}

	bool SearchGraphForEvent(
		UNiagaraGraph* Graph,
		const FGuid& NodeGuid,
		const FGuid& PinGuid,
		TArray<FString>& OutChain,
		FString& OutPinName,
		FString& OutInput,
		int32 Depth)
	{
		if (Graph == nullptr || Depth > 4)
		{
			return false;
		}

		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node == nullptr || Node->NodeGuid != NodeGuid)
			{
				continue;
			}

			UNiagaraNodeFunctionCall* FunctionCall = Cast<UNiagaraNodeFunctionCall>(Node);
			if (FunctionCall != nullptr)
			{
				OutChain.Add(FunctionCall->GetFunctionName());
			}

			if (PinGuid.IsValid())
			{
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin == nullptr || (Pin->PinId != PinGuid && Pin->PersistentGuid != PinGuid))
					{
						continue;
					}
					OutPinName = Pin->PinName.ToString();
					if (FunctionCall != nullptr)
					{
						OutInput = OutPinName;
					}
					break;
				}
			}
			return true;
		}

		for (UEdGraphNode* Node : Graph->Nodes)
		{
			UNiagaraNodeFunctionCall* FunctionCall = Cast<UNiagaraNodeFunctionCall>(Node);
			if (FunctionCall == nullptr)
			{
				continue;
			}
			UNiagaraGraph* CalledGraph = FunctionCall->GetCalledGraph();
			if (CalledGraph == nullptr)
			{
				continue;
			}

			TArray<FString> NestedChain;
			FString NestedPinName;
			FString NestedInput;
			if (SearchGraphForEvent(CalledGraph, NodeGuid, PinGuid, NestedChain, NestedPinName, NestedInput, Depth + 1))
			{
				OutChain.Add(FunctionCall->GetFunctionName());
				OutChain.Append(NestedChain);
				OutPinName = NestedPinName;
				OutInput = NestedInput;
				return true;
			}
		}

		return false;
	}

	void GatherRootGraphs(UNiagaraSystem* System, TArray<UNiagaraGraph*>& OutGraphs)
	{
		TSet<UNiagaraGraph*> Seen;
		auto AddGraph = [&OutGraphs, &Seen](UNiagaraScript* Script)
		{
			UNiagaraGraph* Graph = GetScriptGraph(Script);
			if (Graph != nullptr && !Seen.Contains(Graph))
			{
				Seen.Add(Graph);
				OutGraphs.Add(Graph);
			}
		};

		AddGraph(System->GetSystemSpawnScript());
		AddGraph(System->GetSystemUpdateScript());
		for (const FNiagaraEmitterHandle& Handle : System->GetEmitterHandles())
		{
			const FVersionedNiagaraEmitterData* EmitterData = Handle.GetEmitterData();
			if (EmitterData == nullptr)
			{
				continue;
			}
			UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(EmitterData->GraphSource);
			if (Source != nullptr && Source->NodeGraph != nullptr && !Seen.Contains(Source->NodeGraph))
			{
				Seen.Add(Source->NodeGraph);
				OutGraphs.Add(Source->NodeGraph);
			}
		}
	}

	const FNiagaraExt_ScriptCompileInfo* FindScriptState(
		const FNiagaraExt_SystemCompileState* State,
		const FString& EmitterName,
		const FString& ScriptName)
	{
		if (State == nullptr)
		{
			return nullptr;
		}
		for (const FNiagaraExt_ScriptCompileInfo& Script : State->Scripts)
		{
			if (Script.ScriptName.ToString() == ScriptName
				&& (EmitterName.IsEmpty() ? Script.EmitterName.IsNone() : Script.EmitterName.ToString() == EmitterName))
			{
				return &Script;
			}
		}
		return nullptr;
	}
} // namespace

bool FCortexNiagaraStackReader::UserVariablesToJson(
	UNiagaraSystem* System,
	const int32 Limit,
	TArray<TSharedPtr<FJsonValue>>& OutVariables,
	bool& bOutTruncated,
	FCortexCommandResult& OutError)
{
	OutVariables.Reset();
	bOutTruncated = false;

	FNiagaraExternalEditContext Context;
	FNiagaraExt_UserVariables Variables;
	UNiagaraExternalEditUtilities::GetUserVariables(System, Variables, Context);
	if (Context.HasErrors())
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Reading user parameters failed: %s"), *Context.Errors[0].ToString()));
		return false;
	}

	const int32 Count = FMath::Min(Variables.UserVariables.Num(), Limit);
	bOutTruncated = Variables.UserVariables.Num() > Count;
	OutVariables.Reserve(Count);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const FNiagaraExt_UserVariable& Variable = Variables.UserVariables[Index];
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), Variable.Name.ToString());
		Entry->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(Variable.Type));
		if (const TSharedPtr<FJsonValue> DefaultJson = VariableValueToJson(Variable.Type, Variable.DefaultValue))
		{
			Entry->SetField(TEXT("default"), DefaultJson);
		}
		OutVariables.Add(MakeShared<FJsonValueObject>(Entry));
	}
	return true;
}

TSharedPtr<FJsonObject> FCortexNiagaraStackReader::CompileStateToJson(
	UNiagaraSystem* System,
	const FNiagaraExt_SystemCompileState& State,
	const FCortexNiagaraReadLimits& Limits,
	bool& bOutTruncated)
{
	bOutTruncated = false;

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("is_compiling"), State.bIsCompiling);
	Data->SetBoolField(TEXT("is_stale"), State.bIsStale);
	Data->SetBoolField(TEXT("has_errors"), State.bHasErrors);
	Data->SetBoolField(TEXT("has_warnings"), State.bHasWarnings);
	Data->SetBoolField(TEXT("requested"), System != nullptr && System->NeedsRequestCompile());
	Data->SetStringField(TEXT("status"), FCortexNiagaraValue::CompileStatusName(static_cast<uint8>(State.AggregateStatus)));

	int32 ErrorCount = 0;
	int32 WarningCount = 0;
	for (const FNiagaraExt_ScriptCompileInfo& Script : State.Scripts)
	{
		for (const FNiagaraExt_CompileEvent& Event : Script.CompileEvents)
		{
			if (Event.Severity == ENiagaraExt_CompileEventSeverity::Error)
			{
				++ErrorCount;
			}
			else if (Event.Severity == ENiagaraExt_CompileEventSeverity::Warning)
			{
				++WarningCount;
			}
		}
	}
	Data->SetNumberField(TEXT("error_count"), ErrorCount);
	Data->SetNumberField(TEXT("warning_count"), WarningCount);

	TArray<TSharedPtr<FJsonValue>> Scripts;
	int32 RemainingEvents = Limits.EventLimit;

	for (const FNiagaraExt_ScriptCompileInfo& Script : State.Scripts)
	{
		TSharedPtr<FJsonObject> ScriptJson = MakeShared<FJsonObject>();
		if (!Script.EmitterName.IsNone())
		{
			ScriptJson->SetStringField(TEXT("emitter"), Script.EmitterName.ToString());
		}
		ScriptJson->SetStringField(TEXT("script"), Script.ScriptName.ToString());
		ScriptJson->SetStringField(TEXT("status"), FCortexNiagaraValue::CompileStatusName(static_cast<uint8>(Script.LastCompileStatus)));
		if (!Script.ErrorSummary.IsEmpty())
		{
			ScriptJson->SetStringField(TEXT("error_summary"), Script.ErrorSummary);
		}

		TArray<TSharedPtr<FJsonValue>> Events;
		for (const FNiagaraExt_CompileEvent& Event : Script.CompileEvents)
		{
			const bool bAllowed =
				(Event.Severity == ENiagaraExt_CompileEventSeverity::Error && Limits.bErrors)
				|| (Event.Severity == ENiagaraExt_CompileEventSeverity::Warning && Limits.bWarnings)
				|| ((Event.Severity == ENiagaraExt_CompileEventSeverity::Log || Event.Severity == ENiagaraExt_CompileEventSeverity::Display) && Limits.bLog);
			if (!bAllowed)
			{
				continue;
			}
			if (RemainingEvents <= 0)
			{
				bOutTruncated = true;
				continue;
			}
			--RemainingEvents;

			TSharedPtr<FJsonObject> EventJson = MakeShared<FJsonObject>();
			EventJson->SetStringField(TEXT("severity"), FCortexNiagaraValue::EventSeverityName(static_cast<uint8>(Event.Severity)));
			EventJson->SetStringField(TEXT("message"), Event.Message);
			EventJson->SetStringField(TEXT("short_description"), Event.ShortDescription);
			EventJson->SetBoolField(TEXT("from_script_dependency"), Event.bFromScriptDependency);
			if (Event.NodeGuid.IsValid())
			{
				EventJson->SetStringField(TEXT("node_guid"), Event.NodeGuid.ToString());
			}
			if (Event.PinGuid.IsValid())
			{
				EventJson->SetStringField(TEXT("pin_guid"), Event.PinGuid.ToString());
			}

			FString Module;
			FString StackPath;
			FString PinName;
			FString Input;
			ResolveEventAttribution(System, Event.NodeGuid, Event.PinGuid, Module, StackPath, PinName, Input);
			if (!Module.IsEmpty())
			{
				EventJson->SetStringField(TEXT("module"), Module);
			}
			if (!StackPath.IsEmpty())
			{
				EventJson->SetStringField(TEXT("stack_path"), StackPath);
			}
			if (!PinName.IsEmpty())
			{
				EventJson->SetStringField(TEXT("pin_name"), PinName);
			}
			if (!Input.IsEmpty())
			{
				EventJson->SetStringField(TEXT("input"), Input);
			}
			Events.Add(MakeShared<FJsonValueObject>(EventJson));
		}

		ScriptJson->SetArrayField(TEXT("events"), Events);
		Scripts.Add(MakeShared<FJsonValueObject>(ScriptJson));
	}

	Data->SetArrayField(TEXT("scripts"), Scripts);
	return Data;
}

TSharedPtr<FJsonObject> FCortexNiagaraStackReader::CompileSummaryToJson(const FNiagaraExt_SystemCompileState& State)
{
	TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetStringField(TEXT("status"), FCortexNiagaraValue::CompileStatusName(static_cast<uint8>(State.AggregateStatus)));
	Json->SetBoolField(TEXT("is_compiling"), State.bIsCompiling);
	Json->SetBoolField(TEXT("is_stale"), State.bIsStale);
	Json->SetBoolField(TEXT("has_errors"), State.bHasErrors);
	Json->SetBoolField(TEXT("has_warnings"), State.bHasWarnings);

	TArray<TSharedPtr<FJsonValue>> Scripts;
	int32 ErrorCount = 0;
	int32 WarningCount = 0;
	for (const FNiagaraExt_ScriptCompileInfo& Script : State.Scripts)
	{
		TSharedPtr<FJsonObject> ScriptJson = MakeShared<FJsonObject>();
		if (!Script.EmitterName.IsNone())
		{
			ScriptJson->SetStringField(TEXT("emitter"), Script.EmitterName.ToString());
		}
		ScriptJson->SetStringField(TEXT("script"), Script.ScriptName.ToString());
		ScriptJson->SetStringField(TEXT("status"), FCortexNiagaraValue::CompileStatusName(static_cast<uint8>(Script.LastCompileStatus)));
		Scripts.Add(MakeShared<FJsonValueObject>(ScriptJson));

		for (const FNiagaraExt_CompileEvent& Event : Script.CompileEvents)
		{
			if (Event.Severity == ENiagaraExt_CompileEventSeverity::Error)
			{
				++ErrorCount;
			}
			else if (Event.Severity == ENiagaraExt_CompileEventSeverity::Warning)
			{
				++WarningCount;
			}
		}
	}

	Json->SetNumberField(TEXT("error_count"), ErrorCount);
	Json->SetNumberField(TEXT("warning_count"), WarningCount);
	Json->SetArrayField(TEXT("scripts"), Scripts);
	return Json;
}

TArray<TSharedPtr<FJsonValue>> FCortexNiagaraStackReader::EmitterStacksToJson(
	UNiagaraSystem* System,
	const FNiagaraEmitterHandle& Handle,
	const FNiagaraExt_SystemCompileState* State,
	const FCortexNiagaraReadLimits& Limits,
	bool& bOutTruncated)
{
	(void)System;

	TArray<TSharedPtr<FJsonValue>> Stacks;
	const FVersionedNiagaraEmitter VersionedEmitter = Handle.GetInstance();
	if (Handle.GetEmitterData() == nullptr)
	{
		return Stacks;
	}

	TArray<FStackScript> Scripts;
	CollectStackScripts(Handle, Scripts);

	for (const FStackScript& StackScript : Scripts)
	{
		UNiagaraScript* Script = StackScript.Script;
		UNiagaraGraph* Graph = GetScriptGraph(Script);
		if (Graph == nullptr)
		{
			continue;
		}

		TSharedPtr<FJsonObject> StackJson = MakeShared<FJsonObject>();
		StackJson->SetStringField(TEXT("script"), StackScript.StackName.ToString());
		if (const FNiagaraExt_ScriptCompileInfo* ScriptState = FindScriptState(State, Handle.GetName().ToString(), StackScript.StackName.ToString()))
		{
			StackJson->SetStringField(TEXT("status"), FCortexNiagaraValue::CompileStatusName(static_cast<uint8>(ScriptState->LastCompileStatus)));
		}
		else
		{
			StackJson->SetStringField(TEXT("status"), FCortexNiagaraValue::CompileStatusName(static_cast<uint8>(Script->GetLastCompileStatus())));
		}

		TArray<UNiagaraNodeFunctionCall*> Modules;
		CollectModuleNodes(Script, Graph, Modules);

		TArray<TSharedPtr<FJsonValue>> ModuleJson;
		const int32 ModuleCount = FMath::Min(Modules.Num(), Limits.ModuleLimit);
		bOutTruncated |= Modules.Num() > ModuleCount;
		for (int32 Index = 0; Index < ModuleCount; ++Index)
		{
			ModuleJson.Add(MakeShared<FJsonValueObject>(BuildModuleJson(
				Modules[Index], Script, VersionedEmitter, Handle.GetName(), Limits, bOutTruncated)));
		}

		StackJson->SetArrayField(TEXT("modules"), ModuleJson);
		Stacks.Add(MakeShared<FJsonValueObject>(StackJson));
	}

	return Stacks;
}

FNiagaraEmitterHandle* FCortexNiagaraStackReader::FindEmitterHandle(
	UNiagaraSystem* System,
	const FString& Selector,
	FCortexCommandResult& OutError)
{
	if (System == nullptr)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::AssetNotFound, TEXT("The Niagara system is not loaded"));
		return nullptr;
	}

	const FString Requested = Selector.TrimStartAndEnd();
	if (Requested.IsEmpty())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: emitter"));
		return nullptr;
	}

	FNiagaraEmitterHandle* NameMatch = nullptr;
	for (FNiagaraEmitterHandle& Handle : System->GetEmitterHandles())
	{
		if (Handle.GetId().ToString().Equals(Requested, ESearchCase::IgnoreCase)
			|| Handle.GetIdName().ToString().Equals(Requested, ESearchCase::IgnoreCase))
		{
			return &Handle;
		}
		if (Handle.GetName().ToString().Equals(Requested, ESearchCase::IgnoreCase))
		{
			NameMatch = &Handle;
		}
	}

	if (NameMatch != nullptr)
	{
		return NameMatch;
	}

	OutError = FCortexCommandRouter::Error(
		CortexNiagaraErrorCodes::EmitterNotFound,
		FString::Printf(TEXT("Emitter '%s' was not found in %s"), *Requested, *System->GetName()));
	return nullptr;
}

TSharedPtr<FJsonValue> FCortexNiagaraStackReader::VariableValueToJson(
	const FNiagaraTypeDefinition& Type,
	const FInstancedStruct& Value)
{
	(void)Type;
	if (!Value.IsValid())
	{
		return nullptr;
	}

	if (const FNiagaraExt_VariableValue_Enum* EnumValue = Value.GetPtr<FNiagaraExt_VariableValue_Enum>())
	{
		if (EnumValue->Enum != nullptr)
		{
			const int64 RawValue = EnumValue->Enum->GetValueByName(EnumValue->EnumName);
			return MakeShared<FJsonValueString>(EnumValue->Enum->GetNameStringByValue(RawValue));
		}
		return MakeShared<FJsonValueString>(EnumValue->EnumName.ToString());
	}

	if (const FNiagaraExt_VariableValue_DataInterface* DataValue = Value.GetPtr<FNiagaraExt_VariableValue_DataInterface>())
	{
		return MakeShared<FJsonValueString>(
			DataValue->DataInterface != nullptr ? DataValue->DataInterface->GetClass()->GetName() : TEXT("null"));
	}

	if (const FNiagaraExt_VariableValue_Object* ObjectValue = Value.GetPtr<FNiagaraExt_VariableValue_Object>())
	{
		return ObjectValue->Object != nullptr
			? MakeShared<FJsonValueString>(ObjectValue->Object->GetPathName())
			: MakeShared<FJsonValueString>(TEXT("null"));
	}

	return FCortexNiagaraValue::InstancedValueToJson(Value);
}

TSharedPtr<FJsonObject> FCortexNiagaraStackReader::StackInputValueToJson(
	const FName& InputName,
	const FNiagaraTypeDefinition& InputType,
	const FNiagaraExt_StackInputValue& Value)
{
	TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetStringField(TEXT("name"), InputName.ToString());
	Json->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(InputType));

	if (const FNiagaraExt_StackInputData_Enum* EnumValue = Value.GetPtr<FNiagaraExt_StackInputData_Enum>())
	{
		Json->SetStringField(TEXT("mode"), TEXT("local"));
		if (EnumValue->Enum != nullptr)
		{
			const int64 RawValue = EnumValue->Enum->GetValueByName(EnumValue->EnumName);
			Json->SetStringField(TEXT("value"), EnumValue->Enum->GetNameStringByValue(RawValue));
		}
		else
		{
			Json->SetStringField(TEXT("value"), EnumValue->EnumName.ToString());
		}
		return Json;
	}

	if (const FNiagaraExt_StackInputData_Linked* Linked = Value.GetPtr<FNiagaraExt_StackInputData_Linked>())
	{
		Json->SetStringField(TEXT("mode"), TEXT("linked"));
		Json->SetBoolField(TEXT("linked"), true);
		TSharedPtr<FJsonObject> LinkedJson = MakeShared<FJsonObject>();
		LinkedJson->SetStringField(TEXT("name"), Linked->LinkedVariable.Name.ToString());
		LinkedJson->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(Linked->LinkedVariable.Type));
		Json->SetObjectField(TEXT("linked"), LinkedJson);
		return Json;
	}

	if (const FNiagaraExt_StackInputData_HlslExpression* Expression = Value.GetPtr<FNiagaraExt_StackInputData_HlslExpression>())
	{
		Json->SetStringField(TEXT("mode"), TEXT("expression"));
		Json->SetStringField(TEXT("value"), Expression->HlslExpression);
		return Json;
	}

	if (const FNiagaraExt_StackInputData_DataInterface* Data = Value.GetPtr<FNiagaraExt_StackInputData_DataInterface>())
	{
		(void)Data;
		Json->SetStringField(TEXT("mode"), TEXT("data"));
		return Json;
	}

	if (const FNiagaraExt_StackInputData_DynamicInput* Dynamic = Value.GetPtr<FNiagaraExt_StackInputData_DynamicInput>())
	{
		Json->SetStringField(TEXT("mode"), TEXT("dynamic"));
		if (Dynamic->DynamicInputAsset != nullptr)
		{
			Json->SetStringField(TEXT("value"), Dynamic->DynamicInputAsset->GetPathName());
		}
		return Json;
	}

	if (Value.GetPtr<FNiagaraExt_StackInputData_Unsupported>() != nullptr)
	{
		Json->SetStringField(TEXT("mode"), TEXT("unsupported"));
		return Json;
	}

	if (Value.IsValid())
	{
		Json->SetStringField(TEXT("mode"), TEXT("local"));
		if (const TSharedPtr<FJsonValue> ValueJson = FCortexNiagaraValue::InstancedValueToJson(Value))
		{
			Json->SetField(TEXT("value"), ValueJson);
		}
		return Json;
	}

	Json->SetStringField(TEXT("mode"), TEXT("unknown"));
	return Json;
}

TSharedPtr<FJsonObject> FCortexNiagaraStackReader::EmitterIdentityJson(UNiagaraSystem* System, const FNiagaraEmitterHandle& Handle)
{
	(void)System;

	TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetStringField(TEXT("id"), Handle.GetId().ToString());
	Json->SetStringField(TEXT("name"), Handle.GetName().ToString());
	Json->SetBoolField(TEXT("enabled"), Handle.GetIsEnabled());
	Json->SetStringField(TEXT("mode"), Handle.GetEmitterMode() == ENiagaraEmitterMode::Stateless ? TEXT("stateless") : TEXT("standard"));

	const FVersionedNiagaraEmitter Instance = Handle.GetInstance();
	const FVersionedNiagaraEmitterData* EmitterData = Instance.GetEmitterData();

	TSharedPtr<FJsonObject> Version = MakeShared<FJsonObject>();
	Version->SetStringField(TEXT("guid"), Instance.Version.ToString());
	Version->SetNumberField(TEXT("major"), EmitterData != nullptr ? EmitterData->Version.MajorVersion : 0);
	Version->SetNumberField(TEXT("minor"), EmitterData != nullptr ? EmitterData->Version.MinorVersion : 0);
	Json->SetObjectField(TEXT("version"), Version);

	if (EmitterData != nullptr)
	{
		Json->SetStringField(TEXT("sim_target"), SimTargetName(EmitterData->SimTarget));
		TArray<TSharedPtr<FJsonValue>> Renderers;
		for (UNiagaraRendererProperties* Renderer : EmitterData->GetRenderers())
		{
			if (Renderer != nullptr)
			{
				Renderers.Add(MakeShared<FJsonValueString>(Renderer->GetClass()->GetName()));
			}
		}
		Json->SetArrayField(TEXT("renderers"), Renderers);
	}
	else
	{
		Json->SetStringField(TEXT("sim_target"), TEXT("unknown"));
		Json->SetArrayField(TEXT("renderers"), TArray<TSharedPtr<FJsonValue>>());
	}

	return Json;
}

FString FCortexNiagaraStackReader::SimTargetName(const ENiagaraSimTarget SimTarget)
{
	return SimTarget == ENiagaraSimTarget::GPUComputeSim ? TEXT("gpu") : TEXT("cpu");
}

const TCHAR* FCortexNiagaraStackReader::StackScriptName(const FName& ScriptName)
{
	if (ScriptName == TEXT("EmitterSpawnScript"))
	{
		return TEXT("emitter_spawn");
	}
	if (ScriptName == TEXT("EmitterUpdateScript"))
	{
		return TEXT("emitter_update");
	}
	if (ScriptName == TEXT("ParticleSpawnScript"))
	{
		return TEXT("particle_spawn");
	}
	if (ScriptName == TEXT("ParticleUpdateScript"))
	{
		return TEXT("particle_update");
	}
	return nullptr;
}

bool FCortexNiagaraStackReader::FindModuleNode(
	UNiagaraSystem* System,
	const FNiagaraEmitterHandle& Handle,
	const FString& ModuleName,
	FName& OutScriptName,
	FString& OutScriptPath,
	FCortexCommandResult& OutError)
{
	(void)System;

	if (Handle.GetEmitterData() == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexNiagaraErrorCodes::ModuleNotFound,
			TEXT("Stateless emitters have no editable stack"));
		return false;
	}

	TArray<FStackScript> Scripts;
	CollectStackScripts(Handle, Scripts);

	for (const FStackScript& StackScript : Scripts)
	{
		UNiagaraGraph* Graph = GetScriptGraph(StackScript.Script);
		TArray<UNiagaraNodeFunctionCall*> Modules;
		CollectModuleNodes(StackScript.Script, Graph, Modules);
		for (UNiagaraNodeFunctionCall* Module : Modules)
		{
			if (Module != nullptr && Module->GetFunctionName().Equals(ModuleName, ESearchCase::IgnoreCase))
			{
				OutScriptName = StackScript.StackName;
				OutScriptPath = Module->FunctionScript != nullptr ? Module->FunctionScript->GetPathName() : FString();
				return true;
			}
		}
	}

	OutError = FCortexCommandRouter::Error(
		CortexNiagaraErrorCodes::ModuleNotFound,
		FString::Printf(TEXT("Module '%s' was not found in emitter '%s'"), *ModuleName, *Handle.GetName().ToString()));
	return false;
}

bool FCortexNiagaraStackReader::FindInputType(
	UNiagaraSystem* System,
	const FNiagaraEmitterHandle& Handle,
	const FName& ScriptName,
	const FName& ModuleName,
	const FString& InputName,
	FNiagaraTypeDefinition& OutType,
	FCortexCommandResult& OutError)
{
	(void)System;

	TArray<FStackScript> Scripts;
	CollectStackScripts(Handle, Scripts);

	for (const FStackScript& StackScript : Scripts)
	{
		if (StackScript.StackName != ScriptName)
		{
			continue;
		}

		UNiagaraGraph* Graph = GetScriptGraph(StackScript.Script);
		TArray<UNiagaraNodeFunctionCall*> Modules;
		CollectModuleNodes(StackScript.Script, Graph, Modules);
		for (UNiagaraNodeFunctionCall* Module : Modules)
		{
			if (Module == nullptr || !Module->GetFunctionName().Equals(ModuleName.ToString(), ESearchCase::IgnoreCase))
			{
				continue;
			}

			TArray<FNiagaraVariable> Inputs;
			FCompileConstantResolver Resolver(Handle.GetInstance(), StackScript.Script->GetUsage());
			FNiagaraStackGraphUtilities::GetStackFunctionInputs(
				*Module, Inputs, Resolver, FNiagaraStackGraphUtilities::ENiagaraGetStackFunctionInputPinsOptions::ModuleInputsOnly);
			for (const FNiagaraVariable& Input : Inputs)
			{
				const FString ShortInputName = FNiagaraParameterHandle(Input.GetName()).GetName().ToString();
				if (ShortInputName.Equals(InputName, ESearchCase::IgnoreCase)
					|| Input.GetName().ToString().Equals(InputName, ESearchCase::IgnoreCase))
				{
					OutType = Input.GetType();
					return true;
				}
			}

			OutError = FCortexCommandRouter::Error(
				CortexNiagaraErrorCodes::InputNotFound,
				FString::Printf(TEXT("Module '%s' has no input named '%s'"), *ModuleName.ToString(), *InputName));
			return false;
		}
	}

	OutError = FCortexCommandRouter::Error(
		CortexNiagaraErrorCodes::ModuleNotFound,
		FString::Printf(TEXT("Module '%s' was not found in emitter '%s'"), *ModuleName.ToString(), *Handle.GetName().ToString()));
	return false;
}

bool FCortexNiagaraStackReader::ReadInputState(
	UNiagaraSystem* System,
	const FNiagaraEmitterHandle& Handle,
	const FName& ScriptName,
	const FName& ModuleName,
	const FString& InputName,
	FNiagaraTypeDefinition& OutType,
	FString& OutMode,
	bool& bOutStaticSwitch,
	FCortexCommandResult& OutError)
{
	(void)System;
	OutMode.Reset();
	bOutStaticSwitch = false;

	TArray<FStackScript> Scripts;
	CollectStackScripts(Handle, Scripts);

	for (const FStackScript& StackScript : Scripts)
	{
		if (StackScript.StackName != ScriptName)
		{
			continue;
		}

		UNiagaraGraph* Graph = GetScriptGraph(StackScript.Script);
		TArray<UNiagaraNodeFunctionCall*> Modules;
		CollectModuleNodes(StackScript.Script, Graph, Modules);
		for (UNiagaraNodeFunctionCall* Module : Modules)
		{
			if (Module == nullptr || !Module->GetFunctionName().Equals(ModuleName.ToString(), ESearchCase::IgnoreCase))
			{
				continue;
			}

			TArray<FNiagaraVariable> Inputs;
			FCompileConstantResolver Resolver(Handle.GetInstance(), StackScript.Script->GetUsage());
			FNiagaraStackGraphUtilities::GetStackFunctionInputs(
				*Module, Inputs, Resolver, FNiagaraStackGraphUtilities::ENiagaraGetStackFunctionInputPinsOptions::ModuleInputsOnly);
			for (const FNiagaraVariable& Input : Inputs)
			{
				const FString ShortInputName = FNiagaraParameterHandle(Input.GetName()).GetName().ToString();
				if (!ShortInputName.Equals(InputName, ESearchCase::IgnoreCase)
					&& !Input.GetName().ToString().Equals(InputName, ESearchCase::IgnoreCase))
				{
					continue;
				}

				FResolvedInputState State;
				ResolveInputState(Module, StackScript.Script, Handle.GetInstance(), Input, State);
				OutType = Input.GetType();
				OutMode = State.Mode;
				bOutStaticSwitch = State.bStaticSwitch;
				return true;
			}

			OutError = FCortexCommandRouter::Error(
				CortexNiagaraErrorCodes::InputNotFound,
				FString::Printf(TEXT("Module '%s' has no input named '%s'"), *ModuleName.ToString(), *InputName));
			return false;
		}
	}

	OutError = FCortexCommandRouter::Error(
		CortexNiagaraErrorCodes::ModuleNotFound,
		FString::Printf(TEXT("Module '%s' was not found in the %s stack"), *ModuleName.ToString(), *ScriptName.ToString()));
	return false;
}

void FCortexNiagaraStackReader::ResolveEventAttribution(
	UNiagaraSystem* System,
	const FGuid& NodeGuid,
	const FGuid& PinGuid,
	FString& OutModule,
	FString& OutStackPath,
	FString& OutPinName,
	FString& OutInput)
{
	OutModule.Reset();
	OutStackPath.Reset();
	OutPinName.Reset();
	OutInput.Reset();

	if (System == nullptr || !NodeGuid.IsValid())
	{
		return;
	}

	TArray<UNiagaraGraph*> Graphs;
	GatherRootGraphs(System, Graphs);

	for (UNiagaraGraph* Graph : Graphs)
	{
		TArray<FString> Chain;
		FString PinName;
		FString Input;
		if (SearchGraphForEvent(Graph, NodeGuid, PinGuid, Chain, PinName, Input, 0))
		{
			if (Chain.Num() > 0)
			{
				OutModule = Chain.Last();
				OutStackPath = FString::Join(Chain, TEXT("/"));
			}
			OutPinName = PinName;
			OutInput = Input;
			return;
		}
	}
}
