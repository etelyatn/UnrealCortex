#include "CortexSTNodeTypes.h"

#include "Blueprint/StateTreeConditionBlueprintBase.h"
#include "Blueprint/StateTreeConsiderationBlueprintBase.h"
#include "Blueprint/StateTreeEvaluatorBlueprintBase.h"
#include "Blueprint/StateTreeTaskBlueprintBase.h"
#include "CortexSTCompat.h"
#include "Misc/PackageName.h"
#include "StateTreeConditionBase.h"
#include "StateTreeConsiderationBase.h"
#include "StateTreeEditorNode.h"
#include "StateTreeEvaluatorBase.h"
#include "StateTreeTaskBase.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"

namespace
{
/** LoadObject on a missing package logs SkipPackage warnings, so content paths are checked first. */
bool NodeTypePathMayExist(const FString& Path)
{
	if (!Path.StartsWith(TEXT("/")) || Path.StartsWith(TEXT("/Script/")))
	{
		return true;
	}
	const FString PackageName = FPackageName::ObjectPathToPackageName(Path);
	return FPackageName::IsValidLongPackageName(PackageName)
		&& (FindPackage(nullptr, *PackageName) != nullptr || FPackageName::DoesPackageExist(PackageName));
}
}

namespace CortexST
{
const UScriptStruct* GetSlotBaseStruct(const ECortexSTNodeSlot Slot)
{
	switch (Slot)
	{
	case ECortexSTNodeSlot::GlobalTask:
	case ECortexSTNodeSlot::Task:
	case ECortexSTNodeSlot::SingleTask:
		return FStateTreeTaskBase::StaticStruct();
	case ECortexSTNodeSlot::Evaluator:
		return FStateTreeEvaluatorBase::StaticStruct();
	case ECortexSTNodeSlot::EnterCondition:
	case ECortexSTNodeSlot::TransitionCondition:
		return FStateTreeConditionBase::StaticStruct();
	case ECortexSTNodeSlot::Consideration:
		return FStateTreeConsiderationBase::StaticStruct();
	default:
		return nullptr;
	}
}

const UClass* GetSlotBaseClass(const ECortexSTNodeSlot Slot)
{
	switch (Slot)
	{
	case ECortexSTNodeSlot::GlobalTask:
	case ECortexSTNodeSlot::Task:
	case ECortexSTNodeSlot::SingleTask:
		return UStateTreeTaskBlueprintBase::StaticClass();
	case ECortexSTNodeSlot::Evaluator:
		return UStateTreeEvaluatorBlueprintBase::StaticClass();
	case ECortexSTNodeSlot::EnterCondition:
	case ECortexSTNodeSlot::TransitionCondition:
		return UStateTreeConditionBlueprintBase::StaticClass();
	case ECortexSTNodeSlot::Consideration:
		return UStateTreeConsiderationBlueprintBase::StaticClass();
	default:
		return nullptr;
	}
}

UScriptStruct* FindNodeStruct(const FString& Path)
{
	if (!NodeTypePathMayExist(Path))
	{
		return nullptr;
	}
	if (UScriptStruct* Struct = LoadObject<UScriptStruct>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet))
	{
		return Struct;
	}
	return FindFirstObject<UScriptStruct>(*Path, EFindFirstObjectOptions::NativeFirst);
}

UClass* FindNodeClass(const FString& Path)
{
	if (!NodeTypePathMayExist(Path))
	{
		return nullptr;
	}
	if (UClass* Class = LoadClass<UObject>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet))
	{
		return Class;
	}
	return FindFirstObject<UClass>(*Path, EFindFirstObjectOptions::NativeFirst);
}

bool IsBlueprintWrapperStruct(const UScriptStruct* Struct)
{
	return Struct != nullptr
		&& (Struct->IsChildOf(FStateTreeBlueprintTaskWrapper::StaticStruct())
			|| Struct->IsChildOf(FStateTreeBlueprintEvaluatorWrapper::StaticStruct())
			|| Struct->IsChildOf(FStateTreeBlueprintConditionWrapper::StaticStruct())
			|| Struct->IsChildOf(FStateTreeBlueprintConsiderationWrapper::StaticStruct()));
}

bool SetWrapperClass(FStateTreeEditorNode& Node, const UClass* NewClass)
{
	const UScriptStruct* Wrapper = Node.Node.GetScriptStruct();
	if (Wrapper == nullptr || NewClass == nullptr)
	{
		return false;
	}
	const FClassProperty* ClassProperty = nullptr;
	for (const TCHAR* Candidate : { TEXT("TaskClass"), TEXT("ConditionClass"), TEXT("EvaluatorClass"), TEXT("ConsiderationClass") })
	{
		ClassProperty = FindFProperty<FClassProperty>(Wrapper, FName(Candidate));
		if (ClassProperty != nullptr)
		{
			break;
		}
	}
	if (ClassProperty == nullptr || ClassProperty->MetaClass == nullptr || !NewClass->IsChildOf(ClassProperty->MetaClass))
	{
		return false;
	}
	ClassProperty->SetObjectPropertyValue_InContainer(Node.Node.GetMutableMemory(), const_cast<UClass*>(NewClass));
	return true;
}

bool EditorNodeContentMatches(const FStateTreeEditorNode& Live, const FStateTreeEditorNode& Copy)
{
	if (Live.ID != Copy.ID || Live.ExpressionIndent != Copy.ExpressionIndent || Live.ExpressionOperand != Copy.ExpressionOperand)
	{
		return false;
	}
	if (Live.Node.GetScriptStruct() != Copy.Node.GetScriptStruct()
		|| Live.Instance.GetScriptStruct() != Copy.Instance.GetScriptStruct()
		|| !CortexSTCompat::EditorNodeRuntimeDataMatches(Live, Copy)
		|| Live.InstanceObject != Copy.InstanceObject
		|| (Live.Node.IsValid() && Live.GetName() != Copy.GetName()))
	{
		return false;
	}

	const auto ContentsMatch = [](const UStruct* Struct, const void* LiveMemory, const void* CopyMemory)
	{
		if (Struct == nullptr)
		{
			return true;
		}
		if (LiveMemory == nullptr || CopyMemory == nullptr)
		{
			return LiveMemory == CopyMemory;
		}
		for (const FProperty* Property : TFieldRange<FProperty>(Struct, EFieldIteratorFlags::IncludeSuper))
		{
			if (Property->HasAnyPropertyFlags(CPF_Transient))
			{
				continue;
			}
			if (!Property->Identical(
				Property->ContainerPtrToValuePtr<void>(LiveMemory),
				Property->ContainerPtrToValuePtr<void>(const_cast<void*>(CopyMemory)),
				PPF_None))
			{
				return false;
			}
		}
		return true;
	};

	return ContentsMatch(Copy.Node.GetScriptStruct(), Live.Node.GetMemory(), Copy.Node.GetMemory())
		&& ContentsMatch(Copy.Instance.GetScriptStruct(), Live.Instance.GetMemory(), Copy.Instance.GetMemory())
		&& (Copy.InstanceObject == nullptr
			|| ContentsMatch(Copy.InstanceObject->GetClass(), Live.InstanceObject, Copy.InstanceObject));
}
}
