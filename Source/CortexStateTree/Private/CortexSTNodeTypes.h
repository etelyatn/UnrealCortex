#pragma once

#include "CoreMinimal.h"
#include "CortexSTNodeLocator.h"

struct FStateTreeEditorNode;

// Node type rules shared by the commands that create, move or replace editor nodes.
namespace CortexST
{
/** The node struct every node of this slot derives (task, evaluator, condition or consideration base). */
const UScriptStruct* GetSlotBaseStruct(ECortexSTNodeSlot Slot);

/** The Blueprint base class every wrapped class of this slot derives. */
const UClass* GetSlotBaseClass(ECortexSTNodeSlot Slot);

/** Struct / class by path or name; nullptr (without load warnings) when the package does not exist. */
UScriptStruct* FindNodeStruct(const FString& Path);
UClass* FindNodeClass(const FString& Path);

/** True for the engine's Blueprint wrapper node structs. */
bool IsBlueprintWrapperStruct(const UScriptStruct* Struct);

/** Points a wrapper node struct at a Blueprint-base class (TaskClass/ConditionClass/EvaluatorClass/ConsiderationClass). */
bool SetWrapperClass(FStateTreeEditorNode& Node, const UClass* NewClass);

/** Full content equality of a live editor node and a journaled copy: ID, structs, values, instance object identity and expression fields. */
bool EditorNodeContentMatches(const FStateTreeEditorNode& Live, const FStateTreeEditorNode& Copy);
}
