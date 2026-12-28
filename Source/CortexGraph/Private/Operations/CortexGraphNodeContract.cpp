#include "Operations/CortexGraphNodeContract.h"
#include "Operations/CortexGraphSymbolResolver.h"
#include "Operations/CortexGraphPropertyAccess.h"
#include "K2Node_CallFunction.h"
#include "K2Node_IfThenElse.h"
#include "K2Node_Variable.h"
#include "K2Node_VariableSet.h"
#include "K2Node_VariableGet.h"
#include "K2Node_Event.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_ActorBoundEvent.h"
#include "K2Node_ExecutionSequence.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_Self.h"
#include "K2Node_Knot.h"
#include "K2Node_Message.h"
#include "K2Node_MakeArray.h"
#include "K2Node_Timeline.h"
#include "K2Node_SpawnActorFromClass.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_GenericCreateObject.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_Composite.h"
#include "K2Node_SwitchEnum.h"
#include "K2Node_SwitchString.h"
#include "K2Node_SwitchInteger.h"
#include "K2Node_AddDelegate.h"
#include "K2Node_RemoveDelegate.h"
#include "K2Node_ClearDelegate.h"
#include "K2Node_BaseMCDelegate.h"
#include "K2Node_CreateDelegate.h"
#include "UObject/UnrealType.h"
#include "CortexEngineCompat.h"
#include "WidgetBlueprint.h"
#include "Components/Widget.h"
#include "Blueprint/WidgetTree.h"
#include "GameFramework/Actor.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "EdGraphSchema_K2.h"
#include "Engine/TimelineTemplate.h"
#include "Components/ActorComponent.h"

namespace
{
const FString VarGetPrerequisite = TEXT("Referenced UMG designer widgets must have is_variable=true; call umg.set_widget_variable before referencing them from a graph.");
const FString VarGetNonRetryable = TEXT("VARIABLE_NOT_FOUND, INVALID_FIELD");
const FString CallFunctionNonRetryable = TEXT("INVALID_FIELD");


/**
 * Mirrors UE 5.8 UK2Node_GenericCreateObject::CanSpawnObjectOfClass(..., false):
 * ConstructObject always names a concrete class, so abstract classes are not allowed.
 */
bool IsConstructObjectClassAllowed(const UClass* ObjectClass)
{
	bool bCanSpawnObject = ObjectClass
		&& !ObjectClass->HasAnyClassFlags(CLASS_Abstract)
		&& !ObjectClass->HasAnyClassFlags(CLASS_Deprecated | CLASS_NewerVersionExists);

	if (bCanSpawnObject)
	{
		static const FName BlueprintTypeName(TEXT("BlueprintType"));
		static const FName NotBlueprintTypeName(TEXT("NotBlueprintType"));
		static const FName DontUseGenericSpawnObjectName(TEXT("DontUseGenericSpawnObject"));

		auto IsClassAllowed = [](const UClass* Class)
		{
			return Class != AActor::StaticClass()
				&& Class != UActorComponent::StaticClass();
		};

		bCanSpawnObject = false;
		const UClass* CurrentClass = ObjectClass;
		while (!bCanSpawnObject && CurrentClass
			&& !CurrentClass->GetBoolMetaData(NotBlueprintTypeName)
			&& IsClassAllowed(CurrentClass))
		{
			bCanSpawnObject = CurrentClass->GetBoolMetaData(BlueprintTypeName);
			if (bCanSpawnObject && CurrentClass->GetBoolMetaData(DontUseGenericSpawnObjectName))
			{
				bCanSpawnObject = false;
				break;
			}
			CurrentClass = CurrentClass->GetSuperClass();
		}

		while (bCanSpawnObject && CurrentClass)
		{
			bCanSpawnObject &= IsClassAllowed(CurrentClass);
			CurrentClass = CurrentClass->GetSuperClass();
		}
	}

	return bCanSpawnObject;
}

enum class ECortexComponentBoundEventField : uint8
{
	Component,
	Delegate
};

/**
 * Resolves the object property and the BlueprintAssignable delegate a component-bound event binds.
 * The property lookup walks the class hierarchy (as the engine's IsDelegateValid and UMG
 * BindToEventProperty do) and requires Blueprint visibility; the delegate must be a multicast
 * delegate with a signature function. `OutField` attributes the failure to the request field.
 */
bool ResolveComponentBoundEventTarget(
	UBlueprint* Blueprint,
	const FString& ComponentName,
	const FString& DelegateName,
	FObjectProperty*& OutComponentProperty,
	FMulticastDelegateProperty*& OutDelegateProperty,
	ECortexComponentBoundEventField& OutField,
	FString& OutError)
{
	OutComponentProperty = nullptr;
	OutDelegateProperty = nullptr;
	OutField = ECortexComponentBoundEventField::Component;
	OutError.Reset();

	if (Blueprint == nullptr)
	{
		OutError = TEXT("ComponentBoundEvent requires a Blueprint context");
		return false;
	}

	UClass* SelfClass = Blueprint->SkeletonGeneratedClass
		? Blueprint->SkeletonGeneratedClass
		: Blueprint->GeneratedClass;
	if (SelfClass == nullptr)
	{
		OutError = FString::Printf(
			TEXT("Blueprint '%s' has no generated class; compile it before binding a component event"),
			*Blueprint->GetName());
		return false;
	}

	const FName ComponentFName(*ComponentName);
	FObjectProperty* ComponentProperty = FindFProperty<FObjectProperty>(SelfClass, ComponentFName);
	if (ComponentProperty == nullptr)
	{
		// A designer widget exists in the tree before its generated variable property exists: the
		// property appears only after is_variable and the skeleton compile it triggers.
		if (const UWidgetBlueprint* WidgetBlueprint = Cast<UWidgetBlueprint>(Blueprint))
		{
			if (const UWidget* Widget = WidgetBlueprint->WidgetTree
				? WidgetBlueprint->WidgetTree->FindWidget(ComponentFName)
				: nullptr)
			{
				OutError = Widget->bIsVariable
					? FString::Printf(
						TEXT("Designer widget '%s' is a variable but its generated property is not on the Blueprint's compiled class yet; compile the Blueprint and retry."),
						*ComponentName)
					: FString::Printf(
						TEXT("Designer widget '%s' has is_variable=false and cannot be bound; call umg.set_widget_variable first."),
						*ComponentName);
				return false;
			}
		}

		if (FindFProperty<FProperty>(SelfClass, ComponentFName) != nullptr)
		{
			OutError = FString::Printf(
				TEXT("Property '%s' on class '%s' is not an object property; a component-bound event binds a Blueprint-visible object property"),
				*ComponentName, *SelfClass->GetName());
			return false;
		}

		OutError = FString::Printf(
			TEXT("Component property '%s' was not found on class '%s'; a component-bound event binds a Blueprint-visible object property of the Blueprint's class (a Blueprint variable, a designer widget with is_variable=true, an SCS component, or an inherited component property)"),
			*ComponentName, *SelfClass->GetName());
		return false;
	}

	if (!ComponentProperty->HasAnyPropertyFlags(CPF_BlueprintVisible))
	{
		OutError = FString::Printf(
			TEXT("Component property '%s' on class '%s' is not Blueprint-visible"),
			*ComponentName, *SelfClass->GetName());
		return false;
	}

	UClass* ComponentClass = ComponentProperty->PropertyClass;
	FMulticastDelegateProperty* DelegateProperty = ComponentClass
		? FindFProperty<FMulticastDelegateProperty>(ComponentClass, FName(*DelegateName))
		: nullptr;
	if (DelegateProperty == nullptr && ComponentClass != nullptr)
	{
		// A native BindWidget property can be typed wider than the widget that fills it. The runtime binds on the
		// live object's class, so a delegate that only the designer widget's class declares is bindable too.
		UClass* WidgetClass = FCortexGraphNodeContract::FindDesignerWidgetClass(Blueprint, ComponentFName);
		if (WidgetClass != nullptr && WidgetClass->IsChildOf(ComponentClass))
		{
			ComponentClass = WidgetClass;
			DelegateProperty = FindFProperty<FMulticastDelegateProperty>(ComponentClass, FName(*DelegateName));
		}
	}
	if (DelegateProperty == nullptr)
	{
		OutField = ECortexComponentBoundEventField::Delegate;
		OutError = FString::Printf(
			TEXT("Multicast delegate '%s' was not found on component class '%s' (component '%s')"),
			*DelegateName, ComponentClass ? *ComponentClass->GetName() : TEXT("<unknown>"), *ComponentName);
		return false;
	}

	if (!DelegateProperty->HasAnyPropertyFlags(CPF_BlueprintAssignable))
	{
		OutField = ECortexComponentBoundEventField::Delegate;
		OutError = FString::Printf(
			TEXT("Delegate '%s' on class '%s' is not BlueprintAssignable"),
			*DelegateName, *ComponentClass->GetName());
		return false;
	}

	if (DelegateProperty->SignatureFunction == nullptr)
	{
		OutField = ECortexComponentBoundEventField::Delegate;
		OutError = FString::Printf(
			TEXT("Delegate '%s' on class '%s' has no signature function; the event node cannot allocate its pins"),
			*DelegateName, *ComponentClass->GetName());
		return false;
	}

	OutComponentProperty = ComponentProperty;
	OutDelegateProperty = DelegateProperty;
	return true;
}

struct FCortexFamilyMapping
{
	FName FamilyName;
	FString ResolvedClass;
	UClass* (*GetClassFunc)();
	TArray<FString> Aliases;
};
}

bool FCortexGraphNodeContract::ResolveFamily(
	const FString& NodeClassOrAlias,
	FName& OutFamilyName,
	UClass*& OutNodeClass)
{
	OutFamilyName = NAME_None;
	OutNodeClass = nullptr;

	if (NodeClassOrAlias.IsEmpty())
	{
		return false;
	}

	static const FCortexFamilyMapping Registry[] = {
		{
			FName("CallFunction"),
			TEXT("K2Node_CallFunction"),
			[]() -> UClass* { return UK2Node_CallFunction::StaticClass(); },
			{ TEXT("CallFunction"), TEXT("UK2Node_CallFunction"), TEXT("K2Node_CallFunction"), TEXT("/Script/BlueprintGraph.K2Node_CallFunction") }
		},
		{
			FName("IfThenElse"),
			TEXT("K2Node_IfThenElse"),
			[]() -> UClass* { return UK2Node_IfThenElse::StaticClass(); },
			{ TEXT("IfThenElse"), TEXT("UK2Node_IfThenElse"), TEXT("K2Node_IfThenElse"), TEXT("Branch"), TEXT("/Script/BlueprintGraph.K2Node_IfThenElse") }
		},
		{
			FName("VariableSet"),
			TEXT("K2Node_VariableSet"),
			[]() -> UClass* { return UK2Node_VariableSet::StaticClass(); },
			{ TEXT("VariableSet"), TEXT("UK2Node_VariableSet"), TEXT("K2Node_VariableSet"), TEXT("/Script/BlueprintGraph.K2Node_VariableSet") }
		},
		{
			FName("VariableGet"),
			TEXT("K2Node_VariableGet"),
			[]() -> UClass* { return UK2Node_VariableGet::StaticClass(); },
			{ TEXT("VariableGet"), TEXT("UK2Node_VariableGet"), TEXT("K2Node_VariableGet"), TEXT("/Script/BlueprintGraph.K2Node_VariableGet") }
		},
		{
			FName("Event"),
			TEXT("K2Node_Event"),
			[]() -> UClass* { return UK2Node_Event::StaticClass(); },
			{ TEXT("Event"), TEXT("UK2Node_Event"), TEXT("K2Node_Event"), TEXT("/Script/BlueprintGraph.K2Node_Event") }
		},
		{
			FName("ComponentBoundEvent"),
			TEXT("K2Node_ComponentBoundEvent"),
			[]() -> UClass* { return UK2Node_ComponentBoundEvent::StaticClass(); },
			{ TEXT("ComponentBoundEvent"), TEXT("UK2Node_ComponentBoundEvent"), TEXT("K2Node_ComponentBoundEvent"), TEXT("/Script/BlueprintGraph.K2Node_ComponentBoundEvent") }
		},
		{
			FName("ExecutionSequence"),
			TEXT("K2Node_ExecutionSequence"),
			[]() -> UClass* { return UK2Node_ExecutionSequence::StaticClass(); },
			{ TEXT("ExecutionSequence"), TEXT("UK2Node_ExecutionSequence"), TEXT("K2Node_ExecutionSequence"), TEXT("Sequence"), TEXT("/Script/BlueprintGraph.K2Node_ExecutionSequence") }
		},
		{
			FName("CustomEvent"),
			TEXT("K2Node_CustomEvent"),
			[]() -> UClass* { return UK2Node_CustomEvent::StaticClass(); },
			{ TEXT("CustomEvent"), TEXT("UK2Node_CustomEvent"), TEXT("K2Node_CustomEvent"), TEXT("/Script/BlueprintGraph.K2Node_CustomEvent") }
		},
		{
			FName("Self"),
			TEXT("K2Node_Self"),
			[]() -> UClass* { return UK2Node_Self::StaticClass(); },
			{ TEXT("Self"), TEXT("UK2Node_Self"), TEXT("K2Node_Self"), TEXT("/Script/BlueprintGraph.K2Node_Self") }
		},
		{
			FName("Knot"),
			TEXT("K2Node_Knot"),
			[]() -> UClass* { return UK2Node_Knot::StaticClass(); },
			{ TEXT("Knot"), TEXT("UK2Node_Knot"), TEXT("K2Node_Knot"), TEXT("Reroute"), TEXT("/Script/BlueprintGraph.K2Node_Knot") }
		},
		{
			FName("MakeArray"),
			TEXT("K2Node_MakeArray"),
			[]() -> UClass* { return UK2Node_MakeArray::StaticClass(); },
			{ TEXT("MakeArray"), TEXT("UK2Node_MakeArray"), TEXT("K2Node_MakeArray"), TEXT("/Script/BlueprintGraph.K2Node_MakeArray") }
		},
		{
			FName("Timeline"),
			TEXT("K2Node_Timeline"),
			[]() -> UClass* { return UK2Node_Timeline::StaticClass(); },
			{ TEXT("Timeline"), TEXT("UK2Node_Timeline"), TEXT("K2Node_Timeline"), TEXT("/Script/BlueprintGraph.K2Node_Timeline") }
		},
		{
			FName("SpawnActorFromClass"),
			TEXT("K2Node_SpawnActorFromClass"),
			[]() -> UClass* { return UK2Node_SpawnActorFromClass::StaticClass(); },
			{ TEXT("SpawnActorFromClass"), TEXT("UK2Node_SpawnActorFromClass"), TEXT("K2Node_SpawnActorFromClass"), TEXT("SpawnActor"), TEXT("/Script/BlueprintGraph.K2Node_SpawnActorFromClass") }
		},
		{
			FName("DynamicCast"),
			TEXT("K2Node_DynamicCast"),
			[]() -> UClass* { return UK2Node_DynamicCast::StaticClass(); },
			{ TEXT("DynamicCast"), TEXT("UK2Node_DynamicCast"), TEXT("K2Node_DynamicCast"), TEXT("CastTo"), TEXT("Cast"), TEXT("/Script/BlueprintGraph.K2Node_DynamicCast") }
		},
		{
			FName("MacroInstance"),
			TEXT("K2Node_MacroInstance"),
			[]() -> UClass* { return UK2Node_MacroInstance::StaticClass(); },
			{ TEXT("MacroInstance"), TEXT("UK2Node_MacroInstance"), TEXT("K2Node_MacroInstance"), TEXT("/Script/BlueprintGraph.K2Node_MacroInstance") }
		},
		{
			FName("SwitchEnum"),
			TEXT("K2Node_SwitchEnum"),
			[]() -> UClass* { return UK2Node_SwitchEnum::StaticClass(); },
			{ TEXT("SwitchEnum"), TEXT("UK2Node_SwitchEnum"), TEXT("K2Node_SwitchEnum"), TEXT("/Script/BlueprintGraph.K2Node_SwitchEnum") }
		},
		{
			FName("SwitchString"),
			TEXT("K2Node_SwitchString"),
			[]() -> UClass* { return UK2Node_SwitchString::StaticClass(); },
			{ TEXT("SwitchString"), TEXT("UK2Node_SwitchString"), TEXT("K2Node_SwitchString"), TEXT("/Script/BlueprintGraph.K2Node_SwitchString") }
		},
		{
			FName("SwitchInteger"),
			TEXT("K2Node_SwitchInteger"),
			[]() -> UClass* { return UK2Node_SwitchInteger::StaticClass(); },
			{ TEXT("SwitchInteger"), TEXT("UK2Node_SwitchInteger"), TEXT("K2Node_SwitchInteger"), TEXT("/Script/BlueprintGraph.K2Node_SwitchInteger") }
		},
		{
			FName("AddDelegate"),
			TEXT("K2Node_AddDelegate"),
			[]() -> UClass* { return UK2Node_AddDelegate::StaticClass(); },
			{ TEXT("AddDelegate"), TEXT("UK2Node_AddDelegate"), TEXT("K2Node_AddDelegate"), TEXT("BindEvent"), TEXT("/Script/BlueprintGraph.K2Node_AddDelegate") }
		},
		{
			FName("RemoveDelegate"),
			TEXT("K2Node_RemoveDelegate"),
			[]() -> UClass* { return UK2Node_RemoveDelegate::StaticClass(); },
			{ TEXT("RemoveDelegate"), TEXT("UK2Node_RemoveDelegate"), TEXT("K2Node_RemoveDelegate"), TEXT("UnbindEvent"), TEXT("/Script/BlueprintGraph.K2Node_RemoveDelegate") }
		},
		{
			FName("ClearDelegate"),
			TEXT("K2Node_ClearDelegate"),
			[]() -> UClass* { return UK2Node_ClearDelegate::StaticClass(); },
			{ TEXT("ClearDelegate"), TEXT("UK2Node_ClearDelegate"), TEXT("K2Node_ClearDelegate"), TEXT("UnbindAllEvents"), TEXT("/Script/BlueprintGraph.K2Node_ClearDelegate") }
		},
		{
			FName("CreateDelegate"),
			TEXT("K2Node_CreateDelegate"),
			[]() -> UClass* { return UK2Node_CreateDelegate::StaticClass(); },
			{ TEXT("CreateDelegate"), TEXT("UK2Node_CreateDelegate"), TEXT("K2Node_CreateDelegate"), TEXT("CreateEvent"), TEXT("/Script/BlueprintGraph.K2Node_CreateDelegate") }
		},
		{
			FName("Message"),
			TEXT("K2Node_Message"),
			[]() -> UClass* { return UK2Node_Message::StaticClass(); },
			{ TEXT("Message"), TEXT("InterfaceMessage"), TEXT("UK2Node_Message"), TEXT("K2Node_Message"), TEXT("/Script/BlueprintGraph.K2Node_Message") }
		},
		{
			FName("Composite"),
			TEXT("K2Node_Composite"),
			[]() -> UClass* { return UK2Node_Composite::StaticClass(); },
			{ TEXT("Composite"), TEXT("UK2Node_Composite"), TEXT("K2Node_Composite"), TEXT("/Script/BlueprintGraph.K2Node_Composite") }
		},
		{
			FName("ConstructObject"),
			TEXT("K2Node_GenericCreateObject"),
			[]() -> UClass* { return UK2Node_GenericCreateObject::StaticClass(); },
			{ TEXT("ConstructObject"), TEXT("GenericCreateObject"), TEXT("UK2Node_GenericCreateObject"), TEXT("K2Node_GenericCreateObject"), TEXT("/Script/BlueprintGraph.K2Node_GenericCreateObject") }
		},
		{
			FName("PropertyAccess"),
			TEXT("K2Node_PropertyAccess"),
			[]() -> UClass* { return FCortexGraphPropertyAccess::GetNodeClass(); },
			{ TEXT("PropertyAccess"), TEXT("UK2Node_PropertyAccess"), TEXT("K2Node_PropertyAccess"), TEXT("/Script/PropertyAccessNode.K2Node_PropertyAccess") }
		}
	};

	for (const FCortexFamilyMapping& Mapping : Registry)
	{
		for (const FString& Alias : Mapping.Aliases)
		{
			if (Alias.Equals(NodeClassOrAlias, ESearchCase::IgnoreCase))
			{
				// A family whose class lives in an optional plugin that is not loaded does not resolve.
				UClass* MappedClass = Mapping.GetClassFunc();
				if (MappedClass == nullptr)
				{
					return false;
				}
				OutFamilyName = Mapping.FamilyName;
				OutNodeClass = MappedClass;
				return true;
			}
		}
	}

	// Not in registry: try resolving canonical class path
	FCortexCommandResult Error;
	UClass* Resolved = nullptr;
	if (FCortexGraphSymbolResolver::ResolveClass(NodeClassOrAlias, Resolved, Error))
	{
		if (Resolved && Resolved->IsChildOf(UEdGraphNode::StaticClass()))
		{
			OutFamilyName = Resolved->GetFName();
			OutNodeClass = Resolved;
			return true;
		}
	}

	return false;
}

TSharedRef<FJsonObject> FCortexNodeConstructionContract::ToJson() const
{
	TSharedRef<FJsonObject> Contract = MakeShared<FJsonObject>();
	Contract->SetStringField(TEXT("node_class"), NodeClass);
	Contract->SetStringField(TEXT("resolved_class"), ResolvedClass);
	Contract->SetBoolField(TEXT("supported"), bSupported);

	auto ParamToJson = [](const FCortexNodeConstructionParam& Param) -> TSharedRef<FJsonObject>
	{
		TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("name"), Param.Name);
		Obj->SetStringField(TEXT("type"), Param.Type);
		Obj->SetBoolField(TEXT("required"), Param.bRequired);
		Obj->SetStringField(TEXT("description"), Param.Description);
		return Obj;
	};

	TArray<TSharedPtr<FJsonValue>> RequiredJson;
	for (const FCortexNodeConstructionParam& Param : RequiredParams)
	{
		RequiredJson.Add(MakeShared<FJsonValueObject>(ParamToJson(Param)));
	}
	Contract->SetArrayField(TEXT("required_params"), RequiredJson);

	TArray<TSharedPtr<FJsonValue>> OptionalJson;
	for (const FCortexNodeConstructionParam& Param : OptionalParams)
	{
		OptionalJson.Add(MakeShared<FJsonValueObject>(ParamToJson(Param)));
	}
	Contract->SetArrayField(TEXT("optional_params"), OptionalJson);

	TArray<TSharedPtr<FJsonValue>> SelectorJson;
	for (const FString& Selector : Selectors)
	{
		SelectorJson.Add(MakeShared<FJsonValueString>(Selector));
	}
	Contract->SetArrayField(TEXT("selectors"), SelectorJson);

	TArray<TSharedPtr<FJsonValue>> PinJson;
	for (const FCortexNodePinPreview& Pin : ExpectedPins)
	{
		TSharedRef<FJsonObject> PinObj = MakeShared<FJsonObject>();
		PinObj->SetStringField(TEXT("name"), Pin.Name);
		PinObj->SetStringField(TEXT("direction"), Pin.Direction);
		PinObj->SetStringField(TEXT("type"), Pin.Type);
		PinJson.Add(MakeShared<FJsonValueObject>(PinObj));
	}
	Contract->SetArrayField(TEXT("expected_pins"), PinJson);
	Contract->SetBoolField(TEXT("pins_allocated"), bPinsAllocated);
	Contract->SetStringField(TEXT("prerequisites"), Prerequisites);
	Contract->SetStringField(TEXT("non_retryable_errors"), NonRetryableErrors);
	return Contract;
}

FCortexNodeConstructionContract FCortexGraphNodeContract::Describe(const FString& NodeClassName)
{
	FCortexNodeConstructionContract Contract;
	Contract.NodeClass = NodeClassName;

	FName FamilyName;
	UClass* NodeClass = nullptr;
	if (!ResolveFamily(NodeClassName, FamilyName, NodeClass))
	{
		Contract.ResolvedClass = TEXT("");
		Contract.bSupported = false;
		return Contract;
	}

	auto Set = [&Contract](const FString& ResolvedClass) -> void
	{
		Contract.ResolvedClass = ResolvedClass;
		Contract.bSupported = true;
	};

	if (FamilyName == FName("CallFunction"))
	{
		Set(TEXT("K2Node_CallFunction"));
		Contract.RequiredParams.Add({ TEXT("function_name"), TEXT("string"), true, TEXT("Canonical owner/function selector in ClassName.FunctionName format, e.g. KismetSystemLibrary.PrintString, or separate owner_class + function_name") });
		Contract.OptionalParams.Add({ TEXT("owner_class"), TEXT("string"), false, TEXT("Canonical owner class path, e.g. /Script/Engine.KismetSystemLibrary") });
		Contract.OptionalParams.Add({ TEXT("call_kind"), TEXT("string"), false, TEXT("Call kind: ordinary, interface_message") });
		Contract.Prerequisites = TEXT("Resolve the function selector with describe_node before wiring pins.");
		Contract.NonRetryableErrors = CallFunctionNonRetryable;
	}
	else if (FamilyName == FName("Message"))
	{
		Set(TEXT("K2Node_Message"));
		Contract.RequiredParams.Add({ TEXT("function_name"), TEXT("string"), true, TEXT("Interface function selector in InterfaceName.FunctionName format, or separate owner_class + function_name; the function must be declared by a Blueprint interface") });
		Contract.OptionalParams.Add({ TEXT("owner_class"), TEXT("string"), false, TEXT("Canonical owner interface class path") });
		Contract.OptionalParams.Add({ TEXT("call_kind"), TEXT("string"), false, TEXT("Call kind: interface_message (the only accepted value for a message node)") });
		Contract.Prerequisites = TEXT("Resolve the interface function selector with describe_node before wiring pins.");
		Contract.NonRetryableErrors = CallFunctionNonRetryable;
	}
	else if (FamilyName == FName("IfThenElse"))
	{
		Set(TEXT("K2Node_IfThenElse"));
	}
	else if (FamilyName == FName("VariableSet") || FamilyName == FName("VariableGet"))
	{
		Set(FamilyName == FName("VariableSet") ? TEXT("K2Node_VariableSet") : TEXT("K2Node_VariableGet"));
		Contract.RequiredParams.Add({ TEXT("variable_name"), TEXT("string"), true, TEXT("Property or Blueprint variable name to reference") });
		Contract.OptionalParams.Add({ TEXT("variable_class"), TEXT("string"), false, TEXT("Owner class for external class properties, e.g. Actor for bHidden") });
		Contract.OptionalParams.Add({ TEXT("owner_class"), TEXT("string"), false, TEXT("Canonical owner class path, e.g. /Script/Engine.Actor") });
		Contract.OptionalParams.Add({ TEXT("context"), TEXT("string"), false, TEXT("Reference form: self (hidden self pin) or external (visible Target pin for another instance). Omitted: self when the member resolves on the Blueprint's own class hierarchy, as the editor does; external otherwise. self is refused for an unrelated owner") });
		Contract.Prerequisites = VarGetPrerequisite;
		Contract.NonRetryableErrors = VarGetNonRetryable;
	}
	else if (FamilyName == FName("Event"))
	{
		Set(TEXT("K2Node_Event"));
		Contract.OptionalParams.Add({ TEXT("function_name"), TEXT("string"), false, TEXT("Event selector in ClassName.EventName format, e.g. Actor.ReceiveBeginPlay") });
		Contract.OptionalParams.Add({ TEXT("owner_class"), TEXT("string"), false, TEXT("Canonical owner class path, e.g. /Script/Engine.Actor") });
		Contract.NonRetryableErrors = TEXT("INVALID_FIELD");
	}
	else if (FamilyName == FName("ComponentBoundEvent"))
	{
		Set(TEXT("K2Node_ComponentBoundEvent"));
		Contract.RequiredParams.Add({ TEXT("component_name"), TEXT("string"), true, TEXT("Blueprint-visible object property the event binds to: a Blueprint variable, a designer widget with is_variable=true, an SCS component, or an inherited component property") });
		Contract.RequiredParams.Add({ TEXT("delegate_name"), TEXT("string"), true, TEXT("BlueprintAssignable multicast delegate, e.g. OnClicked for a UButton. It is looked up on the component property's class, then on the class of the designer widget that fills a wider-typed Widget Blueprint property (a native BindWidget)") });
		Contract.Prerequisites = TEXT("A designer widget must be exposed with umg.set_widget_variable before it has a bindable property. The component must be a Blueprint-visible object property of the Blueprint's class and the delegate a BlueprintAssignable multicast delegate of that property's class or of the designer widget that fills it; the event is refused when the same component/delegate binding already exists.");
		Contract.NonRetryableErrors = TEXT("INVALID_FIELD, INVALID_OPERATION");
	}
	else if (FamilyName == FName("ExecutionSequence"))
	{
		Set(TEXT("K2Node_ExecutionSequence"));
	}
	else if (FamilyName == FName("CustomEvent"))
	{
		Set(TEXT("K2Node_CustomEvent"));
	}
	else if (FamilyName == FName("Self"))
	{
		Set(TEXT("K2Node_Self"));
	}
	else if (FamilyName == FName("Knot"))
	{
		Set(TEXT("K2Node_Knot"));
	}
	else if (FamilyName == FName("MakeArray"))
	{
		Set(TEXT("K2Node_MakeArray"));
	}
	else if (FamilyName == FName("Timeline"))
	{
		Set(TEXT("K2Node_Timeline"));
		Contract.RequiredParams.Add({ TEXT("timeline_name"), TEXT("string"), true, TEXT("Name of the UTimelineTemplate already present on the Blueprint") });
		Contract.NonRetryableErrors = TEXT("INVALID_FIELD, VARIABLE_NOT_FOUND");
	}
	else if (FamilyName == FName("SpawnActorFromClass"))
	{
		Set(TEXT("K2Node_SpawnActorFromClass"));
	}
	else if (FamilyName == FName("DynamicCast"))
	{
		Set(TEXT("K2Node_DynamicCast"));
		Contract.RequiredParams.Add({ TEXT("class"), TEXT("string"), true, TEXT("Cast target class; alias target_class accepted") });
		Contract.OptionalParams.Add({ TEXT("is_pure"), TEXT("bool"), false, TEXT("Pure cast mode (no execution pins); alias bIsPureCast, pure; requires a target class") });
		Contract.NonRetryableErrors = TEXT("INVALID_FIELD, CLASS_NOT_FOUND");
	}
	else if (FamilyName == FName("ConstructObject"))
	{
		Set(TEXT("K2Node_GenericCreateObject"));
		Contract.RequiredParams.Add({ TEXT("class"), TEXT("string"), true, TEXT("Class to construct") });
		Contract.NonRetryableErrors = TEXT("INVALID_FIELD, CLASS_NOT_FOUND");
	}
	else if (FamilyName == FName("MacroInstance"))
	{
		Set(TEXT("K2Node_MacroInstance"));
		Contract.RequiredParams.Add({ TEXT("macro_path"), TEXT("string"), true, TEXT("Asset path to the macro Blueprint graph") });
		Contract.NonRetryableErrors = TEXT("INVALID_FIELD, ASSET_NOT_FOUND");
	}
	else if (FamilyName == FName("SwitchEnum"))
	{
		Set(TEXT("K2Node_SwitchEnum"));
		Contract.OptionalParams.Add({ TEXT("enum_name"), TEXT("string"), false, TEXT("Reflected enum to switch on; pins allocate from its entries") });
		Contract.NonRetryableErrors = TEXT("INVALID_FIELD, CLASS_NOT_FOUND");
	}
	else if (FamilyName == FName("SwitchString"))
	{
		Set(TEXT("K2Node_SwitchString"));
	}
	else if (FamilyName == FName("SwitchInteger"))
	{
		Set(TEXT("K2Node_SwitchInteger"));
	}
	else if (FamilyName == FName("AddDelegate") || FamilyName == FName("RemoveDelegate") || FamilyName == FName("ClearDelegate"))
	{
		Set(FamilyName == FName("AddDelegate") ? TEXT("K2Node_AddDelegate")
			: FamilyName == FName("RemoveDelegate") ? TEXT("K2Node_RemoveDelegate") : TEXT("K2Node_ClearDelegate"));
		Contract.RequiredParams.Add({ TEXT("delegate_name"), TEXT("string"), true, TEXT("Multicast delegate name") });
		Contract.OptionalParams.Add({ TEXT("delegate_class"), TEXT("string"), false, TEXT("Owner class for external delegates; omit for self-context event dispatchers") });
		Contract.OptionalParams.Add({ TEXT("owner_class"), TEXT("string"), false, TEXT("Canonical owner class path") });
		Contract.NonRetryableErrors = TEXT("INVALID_FIELD, VARIABLE_NOT_FOUND");
	}
	else if (FamilyName == FName("CreateDelegate"))
	{
		Set(TEXT("K2Node_CreateDelegate"));
		Contract.OptionalParams.Add({ TEXT("function_name"), TEXT("string"), false, TEXT("Target function name (bare name)") });
		Contract.NonRetryableErrors = TEXT("INVALID_FIELD");
	}
	else if (FamilyName == FName("Composite"))
	{
		Set(TEXT("K2Node_Composite"));
	}
	else if (FamilyName == FName("PropertyAccess"))
	{
		Set(TEXT("K2Node_PropertyAccess"));
		Contract.RequiredParams.Add({ TEXT("path"), TEXT("array"), true, TEXT("Property access path segments (strings) from the Anim Blueprint class, e.g. [\"GetOwningActor\", \"bHidden\"]; a segment is a property (optionally Name[N] for an array element) or a getter function with one return value and no parameters") });
		Contract.Prerequisites = TEXT("Animation Blueprints only (not child Anim Blueprints). The path is resolved from the Blueprint's class; compile the Blueprint after adding new member variables the path reads.");
		Contract.NonRetryableErrors = TEXT("INVALID_FIELD, INVALID_OPERATION");
	}
	else if (NodeClass != nullptr && NodeClass->IsChildOf<UK2Node_ActorBoundEvent>())
	{
		// An actor-bound event binds a live level actor in its level script graph. graph.add_node
		// addresses a Blueprint asset by path and has no actor/level-package contract, so the
		// generic class-path fallback must not mint an unconfigured "None (None)" node.
		Contract.Prerequisites = TEXT("Actor-bound events bind a live level actor in its level script graph and cannot be addressed by graph.add_node; create the event in the Editor (TD-GRAPH-012).");
		Contract.bSupported = false;
		return Contract;
	}
	else
	{
		Set(NodeClass ? NodeClass->GetName() : NodeClassName);
	}

	return Contract;
}

bool FCortexGraphNodeContract::Validate(
	const FString& NodeClassName,
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& NodeParams,
	FCortexCommandResult& OutError)
{
	const FCortexNodeConstructionContract Contract = Describe(NodeClassName);
	if (!Contract.bSupported)
	{
		const FString Message = Contract.Prerequisites.IsEmpty()
			? FString::Printf(TEXT("Node class not supported: %s"), *NodeClassName)
			: FString::Printf(TEXT("Node class not supported: %s. %s"), *NodeClassName, *Contract.Prerequisites);
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("field"), TEXT("node_class"));
		Details->SetStringField(TEXT("message"), Message);
		Details->SetObjectField(TEXT("describe_node"), Contract.ToJson());
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message, Details);
		return false;
	}

	auto Fail = [&OutError, &Contract](const FString& Field, const FString& Message) -> bool
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("field"), Field);
		Details->SetStringField(TEXT("message"), Message);
		Details->SetObjectField(TEXT("describe_node"), Contract.ToJson());
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message, Details);
		return false;
	};

	auto FailWithError = [&OutError, &Contract](const FString& DefaultField, const FCortexCommandResult& InError) -> bool
	{
		TSharedPtr<FJsonObject> Details = InError.ErrorDetails.IsValid()
			? InError.ErrorDetails
			: MakeShared<FJsonObject>();
		if (!Details->HasField(TEXT("field")) && !DefaultField.IsEmpty())
		{
			Details->SetStringField(TEXT("field"), DefaultField);
		}
		if (!Details->HasField(TEXT("message")))
		{
			Details->SetStringField(TEXT("message"), InError.ErrorMessage);
		}
		Details->SetObjectField(TEXT("describe_node"), Contract.ToJson());
		OutError = FCortexCommandRouter::Error(
			InError.ErrorCode.IsEmpty() ? CortexErrorCodes::InvalidField : InError.ErrorCode,
			InError.ErrorMessage,
			Details);
		return false;
	};

	FName FamilyName;
	UClass* ResolvedClass = nullptr;
	ResolveFamily(NodeClassName, FamilyName, ResolvedClass);

	if (FamilyName == FName("CallFunction"))
	{
		FString CallKind;
		if (NodeParams.IsValid() && NodeParams->TryGetStringField(TEXT("call_kind"), CallKind))
		{
			if (CallKind.Equals(TEXT("parent"), ESearchCase::IgnoreCase))
			{
				return Fail(TEXT("params.call_kind"), TEXT("CallFunction does not support parent calls; use explicit parent call"));
			}
		}

		FCortexResolvedSymbol Symbol;
		if (!FCortexGraphSymbolResolver::ResolveFunction(Blueprint, NodeParams, Symbol, OutError))
		{
			return FailWithError(TEXT("params.function_name"), OutError);
		}

		if (!UEdGraphSchema_K2::CanUserKismetCallFunction(Symbol.Function))
		{
			return Fail(TEXT("params.function_name"), FString::Printf(TEXT("Function '%s' on class '%s' is not callable in Blueprints"), *Symbol.MemberName.ToString(), *Symbol.ContextClass->GetName()));
		}
	}
	else if (FamilyName == FName("Message"))
	{
		FCortexResolvedSymbol Symbol;
		if (!FCortexGraphSymbolResolver::ResolveFunction(Blueprint, NodeParams, Symbol, OutError))
		{
			return FailWithError(TEXT("params.function_name"), OutError);
		}
		if (Symbol.CallKind != ECortexCallKind::InterfaceMessage)
		{
			return Fail(TEXT("params.function_name"), FString::Printf(TEXT("Function '%s' on class '%s' is not declared by an interface; a message node needs an interface function"), *Symbol.MemberName.ToString(), *Symbol.ContextClass->GetName()));
		}
		if (!UEdGraphSchema_K2::CanUserKismetCallFunction(Symbol.Function))
		{
			return Fail(TEXT("params.function_name"), FString::Printf(TEXT("Function '%s' on class '%s' is not callable in Blueprints"), *Symbol.MemberName.ToString(), *Symbol.ContextClass->GetName()));
		}
	}
	else if (FamilyName == FName("VariableSet") || FamilyName == FName("VariableGet"))
	{
		const bool bIsWrite = (FamilyName == FName("VariableSet"));
		FCortexResolvedSymbol Symbol;
		if (!FCortexGraphSymbolResolver::ResolveProperty(Blueprint, NodeParams, bIsWrite, Symbol, OutError))
		{
			return FailWithError(TEXT("params.variable_name"), OutError);
		}
	}
	else if (FamilyName == FName("Timeline"))
	{
		FString TimelineName;
		if (!NodeParams.IsValid() || !NodeParams->TryGetStringField(TEXT("timeline_name"), TimelineName) || TimelineName.IsEmpty())
		{
			return Fail(TEXT("params.timeline_name"), TEXT("Timeline requires params.timeline_name"));
		}
		if (Blueprint && Blueprint->FindTimelineTemplateByVariableName(FName(*TimelineName)) == nullptr)
		{
			return Fail(TEXT("params.timeline_name"), FString::Printf(TEXT("Timeline template not found on Blueprint: %s"), *TimelineName));
		}
	}
	else if (FamilyName == FName("MacroInstance"))
	{
		FString MacroPath;
		if (!NodeParams.IsValid() || !NodeParams->TryGetStringField(TEXT("macro_path"), MacroPath) || MacroPath.IsEmpty())
		{
			return Fail(TEXT("params.macro_path"), TEXT("MacroInstance requires params.macro_path"));
		}
		UEdGraph* MacroGraph = ResolveMacroGraph(Blueprint, MacroPath);
		if (MacroGraph == nullptr)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("field"), TEXT("params.macro_path"));
			Details->SetStringField(TEXT("message"), FString::Printf(TEXT("Macro graph not found: %s"), *MacroPath));
			Details->SetObjectField(TEXT("describe_node"), Contract.ToJson());
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::AssetNotFound, FString::Printf(TEXT("Macro graph not found: %s"), *MacroPath), Details);
			return false;
		}
	}
	else if (FamilyName == FName("AddDelegate") || FamilyName == FName("RemoveDelegate") || FamilyName == FName("ClearDelegate"))
	{
		FString DelegateName;
		if (!NodeParams.IsValid() || !NodeParams->TryGetStringField(TEXT("delegate_name"), DelegateName) || DelegateName.IsEmpty())
		{
			return Fail(TEXT("params.delegate_name"), FString::Printf(TEXT("%s requires params.delegate_name"), *NodeClassName));
		}
		FString DelegateClass;
		if (!NodeParams->TryGetStringField(TEXT("delegate_class"), DelegateClass) && !NodeParams->TryGetStringField(TEXT("owner_class"), DelegateClass))
		{
			DelegateClass.Reset();
		}
		if (!DelegateClass.IsEmpty())
		{
			UClass* OwnerClass = nullptr;
			if (!FCortexGraphSymbolResolver::ResolveClass(DelegateClass, OwnerClass, OutError))
			{
				return FailWithError(TEXT("params.delegate_class"), OutError);
			}
			if (OwnerClass == nullptr || CastField<FMulticastDelegateProperty>(OwnerClass->FindPropertyByName(FName(*DelegateName))) == nullptr)
			{
				return Fail(TEXT("params.delegate_name"), FString::Printf(TEXT("Multicast delegate property not found: %s on class %s"), *DelegateName, *DelegateClass));
			}
		}
		else
		{
			UClass* SelfClass = Blueprint ? (Blueprint->SkeletonGeneratedClass ? Blueprint->SkeletonGeneratedClass : Blueprint->GeneratedClass) : nullptr;
			if (SelfClass == nullptr || CastField<FMulticastDelegateProperty>(SelfClass->FindPropertyByName(FName(*DelegateName))) == nullptr)
			{
				return Fail(TEXT("params.delegate_name"), FString::Printf(TEXT("Self delegate property not found: %s"), *DelegateName));
			}
		}
	}
	else if (FamilyName == FName("DynamicCast"))
	{
		FString TargetClassIdentifier;
		const bool bHasClass = NodeParams.IsValid() && (
			NodeParams->TryGetStringField(TEXT("class"), TargetClassIdentifier)
			|| NodeParams->TryGetStringField(TEXT("target_class"), TargetClassIdentifier));
		if (bHasClass)
		{
			UClass* TargetClass = nullptr;
			if (!FCortexGraphSymbolResolver::ResolveClass(TargetClassIdentifier, TargetClass, OutError))
			{
				return FailWithError(TEXT("params.class"), OutError);
			}
		}
		// Purity is only meaningful together with a cast target: a purity-only request describes a
		// node whose identity can never be verified, so it is refused instead of being accepted and
		// then failing after mutation.
		const bool bDeclaresPurity = NodeParams.IsValid() && (
			NodeParams->HasField(TEXT("is_pure")) || NodeParams->HasField(TEXT("pure"))
			|| NodeParams->HasField(TEXT("bIsPureCast")));
		if (!bHasClass && bDeclaresPurity)
		{
			return Fail(TEXT("params.class"), TEXT("DynamicCast purity requires a target class: params.class or target_class"));
		}
	}
	else if (FamilyName == FName("ConstructObject"))
	{
		FString ClassIdentifier;
		if (!NodeParams.IsValid() || !NodeParams->TryGetStringField(TEXT("class"), ClassIdentifier) || ClassIdentifier.IsEmpty())
		{
			return Fail(TEXT("params.class"), TEXT("ConstructObject requires params.class"));
		}
		UClass* ConstructClass = nullptr;
		if (!FCortexGraphSymbolResolver::ResolveClass(ClassIdentifier, ConstructClass, OutError))
		{
			return FailWithError(TEXT("params.class"), OutError);
		}
		if (!IsConstructObjectClassAllowed(ConstructClass))
		{
			return Fail(TEXT("params.class"), FString::Printf(
				TEXT("Class '%s' cannot be constructed by the Generic Create Object node"),
				*ClassIdentifier));
		}
	}
	else if (FamilyName == FName("SwitchEnum"))
	{
		FString EnumName;
		if (NodeParams.IsValid() && NodeParams->TryGetStringField(TEXT("enum_name"), EnumName) && !EnumName.IsEmpty())
		{
			if (FindFirstObject<UEnum>(*EnumName) == nullptr)
			{
				return Fail(TEXT("params.enum_name"), FString::Printf(TEXT("Enum not found: %s"), *EnumName));
			}
		}
	}
	else if (FamilyName == FName("Event"))
	{
		FString FunctionName;
		if (NodeParams.IsValid() && NodeParams->TryGetStringField(TEXT("function_name"), FunctionName) && !FunctionName.IsEmpty())
		{
			FCortexResolvedSymbol Symbol;
			if (!FCortexGraphSymbolResolver::ResolveFunction(Blueprint, NodeParams, Symbol, OutError))
			{
				return FailWithError(TEXT("params.function_name"), OutError);
			}
			if (Symbol.Function && !UEdGraphSchema_K2::FunctionCanBePlacedAsEvent(Symbol.Function))
			{
				return Fail(TEXT("params.function_name"), FString::Printf(TEXT("Function '%s' cannot be placed as an event"), *Symbol.MemberName.ToString()));
			}
		}
	}
	else if (FamilyName == FName("ComponentBoundEvent"))
	{
		if (!NodeParams.IsValid())
		{
			return Fail(TEXT("params.component_name"), TEXT("ComponentBoundEvent requires params.component_name"));
		}

		// The family is initializer-driven: every field is applied by
		// InitializeComponentBoundEventParams, so an extra field (notably function_name, which the
		// generic event branch would apply) is refused instead of silently ignored.
		for (const auto& Pair : NodeParams->Values)
		{
			const FString Name = CortexEngineCompat::JsonKeyToString(Pair.Key);
			if (Name != TEXT("component_name") && Name != TEXT("delegate_name"))
			{
				return Fail(
					FString::Printf(TEXT("params.%s"), *Name),
					FString::Printf(TEXT("ComponentBoundEvent accepts only params.component_name and params.delegate_name; '%s' is not a construction parameter for this node"), *Name));
			}
		}

		FString ComponentName;
		FString DelegateName;
		if (!NodeParams->TryGetStringField(TEXT("component_name"), ComponentName) || ComponentName.IsEmpty())
		{
			return Fail(TEXT("params.component_name"), TEXT("ComponentBoundEvent requires params.component_name"));
		}
		if (!NodeParams->TryGetStringField(TEXT("delegate_name"), DelegateName) || DelegateName.IsEmpty())
		{
			return Fail(TEXT("params.delegate_name"), TEXT("ComponentBoundEvent requires params.delegate_name"));
		}

		FObjectProperty* ComponentProperty = nullptr;
		FMulticastDelegateProperty* DelegateProperty = nullptr;
		ECortexComponentBoundEventField Field = ECortexComponentBoundEventField::Component;
		FString ResolveError;
		if (!ResolveComponentBoundEventTarget(Blueprint, ComponentName, DelegateName,
			ComponentProperty, DelegateProperty, Field, ResolveError))
		{
			return Fail(
				Field == ECortexComponentBoundEventField::Component ? TEXT("params.component_name") : TEXT("params.delegate_name"),
				ResolveError);
		}
	}
	else if (FamilyName == FName("PropertyAccess"))
	{
		if (!FCortexGraphPropertyAccess::ValidateBlueprint(Blueprint, OutError))
		{
			return FailWithError(TEXT(""), OutError);
		}
		TArray<FString> Path;
		FString PathError;
		if (!FCortexGraphPropertyAccess::ParsePathParam(NodeParams, Path, PathError))
		{
			return Fail(TEXT("params.path"), PathError);
		}
		if (!FCortexGraphPropertyAccess::ValidatePath(Blueprint, Path, OutError))
		{
			return FailWithError(TEXT("params.path"), OutError);
		}
	}

	return true;
}

UClass* FCortexGraphNodeContract::FindDesignerWidgetClass(const UBlueprint* Blueprint, const FName WidgetName)
{
	for (const UWidgetBlueprint* WidgetBlueprint = Cast<UWidgetBlueprint>(Blueprint); WidgetBlueprint != nullptr;
		WidgetBlueprint = Cast<UWidgetBlueprint>(UBlueprint::GetBlueprintFromClass(WidgetBlueprint->ParentClass)))
	{
		if (const UWidget* Widget = WidgetBlueprint->WidgetTree
			? WidgetBlueprint->WidgetTree->FindWidget(WidgetName)
			: nullptr)
		{
			return Widget->GetClass();
		}
	}
	return nullptr;
}

UClass* FCortexGraphNodeContract::ResolveConstructionClass(
	UClass* FamilyClass,
	const TSharedPtr<FJsonObject>& NodeParams)
{
	if (FamilyClass != UK2Node_CallFunction::StaticClass() || !NodeParams.IsValid())
	{
		return FamilyClass;
	}
	FString CallKindText;
	ECortexCallKind CallKind = ECortexCallKind::Ordinary;
	if (NodeParams->TryGetStringField(TEXT("call_kind"), CallKindText)
		&& FCortexGraphSymbolResolver::TryParseCallKind(CallKindText, CallKind)
		&& CallKind == ECortexCallKind::InterfaceMessage)
	{
		return UK2Node_Message::StaticClass();
	}
	return FamilyClass;
}

bool FCortexGraphNodeContract::ApplyNodeConstructionParams(
	UEdGraph* Graph,
	UEdGraphNode* NewNode,
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& NodeParams,
	FString& OutError)
{
	(void)Graph;
	if (!NodeParams.IsValid())
	{
		return true;
	}

	if (UK2Node_ComponentBoundEvent* BoundEventNode = Cast<UK2Node_ComponentBoundEvent>(NewNode))
	{
		// The engine's editor spawner path: resolve the component property and its delegate, then
		// let InitializeComponentBoundEventParams name the binding and wire the event reference.
		// This returns here because a component-bound event is an event subclass and the generic
		// event branch below must never overwrite the binding with function_name/bOverrideFunction.
		FString ComponentName;
		FString DelegateName;
		if (!NodeParams->TryGetStringField(TEXT("component_name"), ComponentName) || ComponentName.IsEmpty()
			|| !NodeParams->TryGetStringField(TEXT("delegate_name"), DelegateName) || DelegateName.IsEmpty())
		{
			OutError = TEXT("ComponentBoundEvent requires params.component_name and params.delegate_name");
			return false;
		}

		FObjectProperty* ComponentProperty = nullptr;
		FMulticastDelegateProperty* DelegateProperty = nullptr;
		ECortexComponentBoundEventField Field = ECortexComponentBoundEventField::Component;
		FString ResolveError;
		if (!ResolveComponentBoundEventTarget(Blueprint, ComponentName, DelegateName,
			ComponentProperty, DelegateProperty, Field, ResolveError))
		{
			OutError = ResolveError;
			return false;
		}

		BoundEventNode->InitializeComponentBoundEventParams(ComponentProperty, DelegateProperty);
		return true;
	}

	if (UK2Node_Message* MessageNode = Cast<UK2Node_Message>(NewNode))
	{
		// Same wiring as the editor's message spawner: the interface function is an external
		// member (never a self-context reference). UK2Node_Message derives from UK2Node_CallFunction,
		// so this branch must precede the ordinary call branch.
		FCortexResolvedSymbol Symbol;
		FCortexCommandResult Error;
		if (!FCortexGraphSymbolResolver::ResolveFunction(Blueprint, NodeParams, Symbol, Error))
		{
			OutError = Error.ErrorMessage;
			return false;
		}
		if (Symbol.CallKind != ECortexCallKind::InterfaceMessage)
		{
			OutError = FString::Printf(TEXT("Function '%s' is not declared by an interface; a message node needs an interface function"), *Symbol.MemberName.ToString());
			return false;
		}
		MessageNode->FunctionReference.SetFromField<UFunction>(Symbol.Function, false);
	}
	else if (UK2Node_CallFunction* CallNode = Cast<UK2Node_CallFunction>(NewNode))
	{
		FCortexResolvedSymbol Symbol;
		FCortexCommandResult Error;
		if (FCortexGraphSymbolResolver::ResolveFunction(Blueprint, NodeParams, Symbol, Error))
		{
			CallNode->SetFromFunction(Symbol.Function);
			CallNode->PostPlacedNewNode();
		}
		else
		{
			OutError = Error.ErrorMessage;
			return false;
		}
	}

	if (UK2Node_Variable* VarNode = Cast<UK2Node_Variable>(NewNode))
	{
		const bool bIsWrite = VarNode->IsA<UK2Node_VariableSet>();
		FCortexResolvedSymbol Symbol;
		FCortexCommandResult Error;
		if (FCortexGraphSymbolResolver::ResolveProperty(Blueprint, NodeParams, bIsWrite, Symbol, Error))
		{
			if (Symbol.Property)
			{
				VarNode->SetFromProperty(Symbol.Property, Symbol.bSelfContext, Symbol.ContextClass);
			}
			else if (Symbol.bSelfContext)
			{
				VarNode->VariableReference.SetSelfMember(Symbol.MemberName);
			}
			else
			{
				VarNode->VariableReference.SetExternalMember(Symbol.MemberName, Symbol.ContextClass->GetAuthoritativeClass());
			}
		}
		else
		{
			OutError = Error.ErrorMessage;
			return false;
		}
	}

	if (UK2Node_DynamicCast* CastNode = Cast<UK2Node_DynamicCast>(NewNode))
	{
		bool bIsPure = false;
		if (NodeParams->TryGetBoolField(TEXT("is_pure"), bIsPure)
			|| NodeParams->TryGetBoolField(TEXT("pure"), bIsPure)
			|| NodeParams->TryGetBoolField(TEXT("bIsPureCast"), bIsPure))
		{
			CastNode->SetPurity(bIsPure);
		}

		FString TargetClassIdentifier;
		const bool bHasClass =
			NodeParams->TryGetStringField(TEXT("class"), TargetClassIdentifier)
			|| NodeParams->TryGetStringField(TEXT("target_class"), TargetClassIdentifier);
		if (bHasClass)
		{
			UClass* TargetClass = nullptr;
			FCortexCommandResult Error;
			if (!FCortexGraphSymbolResolver::ResolveClass(TargetClassIdentifier, TargetClass, Error))
			{
				OutError = Error.ErrorMessage;
				return false;
			}
			CastNode->TargetType = TargetClass;
			CastNode->ReconstructNode();
		}
	}

	if (UK2Node_GenericCreateObject* CreateNode = Cast<UK2Node_GenericCreateObject>(NewNode))
	{
		FString ClassIdentifier;
		if (NodeParams->TryGetStringField(TEXT("class"), ClassIdentifier))
		{
			UClass* ConstructClass = nullptr;
			FCortexCommandResult Error;
			if (!FCortexGraphSymbolResolver::ResolveClass(ClassIdentifier, ConstructClass, Error))
			{
				OutError = Error.ErrorMessage;
				return false;
			}
			if (CreateNode->Pins.Num() == 0)
			{
				CreateNode->AllocateDefaultPins();
			}
			UEdGraphPin* ClassPin = CreateNode->GetClassPin();
			if (ClassPin)
			{
				ClassPin->DefaultObject = ConstructClass;
				CreateNode->PinDefaultValueChanged(ClassPin);
				CreateNode->ReconstructNode();
			}
		}
	}

	if (UK2Node_Event* EventNode = Cast<UK2Node_Event>(NewNode))
	{
		FString FunctionName;
		if (NodeParams.IsValid() && NodeParams->TryGetStringField(TEXT("function_name"), FunctionName) && !FunctionName.IsEmpty())
		{
			FCortexResolvedSymbol Symbol;
			FCortexCommandResult Error;
			if (FCortexGraphSymbolResolver::ResolveFunction(Blueprint, NodeParams, Symbol, Error))
			{
				// Without an explicit owner, ResolveFunction defaults ContextClass to the Blueprint's own
				// skeleton class; override events must point at the declaring ancestor/interface class so
				// UK2Node_Event::CanPasteHere recognizes them as valid overrides.
				FString OwnerClassParam;
				FString VarClassParam;
				FString DelegateClassParam;
				const bool bOwnerDeclared =
					(NodeParams->TryGetStringField(TEXT("owner_class"), OwnerClassParam) && !OwnerClassParam.IsEmpty())
					|| (NodeParams->TryGetStringField(TEXT("variable_class"), VarClassParam) && !VarClassParam.IsEmpty())
					|| (NodeParams->TryGetStringField(TEXT("delegate_class"), DelegateClassParam) && !DelegateClassParam.IsEmpty())
					|| FunctionName.Contains(TEXT("."));
				UClass* EventOwner = bOwnerDeclared ? Symbol.ContextClass : Symbol.DeclaringClass;
				UClass* ResolvedEventOwner = EventOwner ? EventOwner->GetAuthoritativeClass() : nullptr;
				EventNode->EventReference.SetExternalMember(
					Symbol.MemberName,
					ResolvedEventOwner ? ResolvedEventOwner : (Symbol.ContextClass ? Symbol.ContextClass->GetAuthoritativeClass() : nullptr));
				EventNode->bOverrideFunction = true;
			}
			else
			{
				OutError = Error.ErrorMessage;
				return false;
			}
		}
	}

	if (UK2Node_BaseMCDelegate* DelegateNode = Cast<UK2Node_BaseMCDelegate>(NewNode))
	{
		FString DelegateName;
		if (NodeParams->TryGetStringField(TEXT("delegate_name"), DelegateName))
		{
			FString DelegateClass;
			if (!NodeParams->TryGetStringField(TEXT("delegate_class"), DelegateClass) && !NodeParams->TryGetStringField(TEXT("owner_class"), DelegateClass))
			{
				DelegateClass.Reset();
			}
			if (!DelegateClass.IsEmpty())
			{
				UClass* OwnerClass = nullptr;
				FCortexCommandResult Error;
				if (FCortexGraphSymbolResolver::ResolveClass(DelegateClass, OwnerClass, Error) && OwnerClass)
				{
					FMulticastDelegateProperty* DelegateProp = CastField<FMulticastDelegateProperty>(OwnerClass->FindPropertyByName(FName(*DelegateName)));
					if (DelegateProp == nullptr)
					{
						OutError = FString::Printf(TEXT("Multicast delegate property not found: %s on class %s"), *DelegateName, *DelegateClass);
						return false;
					}
					DelegateNode->SetFromProperty(DelegateProp, false, OwnerClass);
				}
				else
				{
					OutError = Error.ErrorMessage;
					return false;
				}
			}
			else
			{
				UClass* SelfClass = Blueprint->SkeletonGeneratedClass
					? Blueprint->SkeletonGeneratedClass
					: Blueprint->GeneratedClass;
				FMulticastDelegateProperty* DelegateProp = SelfClass
					? CastField<FMulticastDelegateProperty>(SelfClass->FindPropertyByName(FName(*DelegateName)))
					: nullptr;
				if (DelegateProp == nullptr)
				{
					OutError = FString::Printf(TEXT("Self delegate property not found: %s"), *DelegateName);
					return false;
				}
				DelegateNode->SetFromProperty(DelegateProp, true, SelfClass);
			}
		}
	}

	if (UK2Node_CreateDelegate* CreateDelegateNode = Cast<UK2Node_CreateDelegate>(NewNode))
	{
		FString FunctionName;
		if (NodeParams->TryGetStringField(TEXT("function_name"), FunctionName))
		{
			CreateDelegateNode->SetFunction(FName(*FunctionName));
		}
	}

	if (UK2Node_SwitchEnum* SwitchEnumNode = Cast<UK2Node_SwitchEnum>(NewNode))
	{
		FString EnumName;
		if (NodeParams->TryGetStringField(TEXT("enum_name"), EnumName) && !EnumName.IsEmpty())
		{
			UEnum* Enum = FindFirstObject<UEnum>(*EnumName);
			if (Enum == nullptr)
			{
				OutError = FString::Printf(TEXT("Enum not found: %s"), *EnumName);
				return false;
			}
			SwitchEnumNode->SetEnum(Enum);
		}
	}

	if (UK2Node_Timeline* TimelineNode = Cast<UK2Node_Timeline>(NewNode))
	{
		FString TimelineName;
		if (NodeParams->TryGetStringField(TEXT("timeline_name"), TimelineName))
		{
			TimelineNode->TimelineName = FName(*TimelineName);
			if (Blueprint)
			{
				if (UTimelineTemplate* Template = Blueprint->FindTimelineTemplateByVariableName(TimelineNode->TimelineName))
				{
					TimelineNode->TimelineGuid = Template->TimelineGuid;
				}
			}
		}
	}

	if (UK2Node_MacroInstance* MacroNode = Cast<UK2Node_MacroInstance>(NewNode))
	{
		FString MacroPath;
		if (NodeParams->TryGetStringField(TEXT("macro_path"), MacroPath))
		{
			UEdGraph* MacroGraph = ResolveMacroGraph(Blueprint, MacroPath);
			if (MacroGraph)
			{
				MacroNode->SetMacroGraph(MacroGraph);
			}
		}
	}

	if (FCortexGraphPropertyAccess::IsPropertyAccessNode(NewNode))
	{
		TArray<FString> Path;
		if (!FCortexGraphPropertyAccess::ParsePathParam(NodeParams, Path, OutError))
		{
			return false;
		}
		// Pins are allocated by the caller afterwards; AllocatePins resolves Path, sets TextPath and types Value.
		if (!FCortexGraphPropertyAccess::WritePath(NewNode, Path))
		{
			OutError = TEXT("Property Access node has no writable Path property in this engine version");
			return false;
		}
	}

	return true;
}

UEdGraph* FCortexGraphNodeContract::ResolveMacroGraph(
	UBlueprint* Blueprint,
	const FString& MacroPath)
{
	if (MacroPath.IsEmpty())
	{
		return nullptr;
	}

	if (Blueprint != nullptr)
	{
		for (UEdGraph* G : Blueprint->MacroGraphs)
		{
			if (G && (G->GetName() == MacroPath || G->GetPathName() == MacroPath))
			{
				return G;
			}
		}
	}

	const FString LongPackageName = FPackageName::ObjectPathToPackageName(MacroPath);
	if (!LongPackageName.IsEmpty() && (FindPackage(nullptr, *LongPackageName) != nullptr || FPackageName::DoesPackageExist(LongPackageName)))
	{
		return LoadObject<UEdGraph>(nullptr, *MacroPath);
	}

	return nullptr;
}


namespace
{
FString ExportOwnerClassPath(const UClass* OwnerClass)
{
	if (!OwnerClass)
	{
		return FString();
	}
	if (const UBlueprint* OwningBlueprint = Cast<UBlueprint>(OwnerClass->ClassGeneratedBy))
	{
		if (OwningBlueprint->GeneratedClass)
		{
			return OwningBlueprint->GeneratedClass->GetPathName();
		}
	}
	return OwnerClass->GetPathName();
}

bool DescribeLiveNodeFailure(FString& OutReason, const FString& Reason)
{
	OutReason = Reason;
	return false;
}
}

bool FCortexGraphNodeContract::DescribeLiveNode(
	UBlueprint* Blueprint,
	UEdGraphNode* LiveNode,
	FString& OutFamily,
	TSharedPtr<FJsonObject>& OutParams,
	FString& OutReason)
{
	OutFamily.Reset();
	OutParams = MakeShared<FJsonObject>();
	OutReason.Reset();
	if (!Blueprint || !LiveNode)
	{
		return DescribeLiveNodeFailure(OutReason, TEXT("node has no Blueprint context"));
	}
	UClass* const NodeClass = LiveNode->GetClass();

	if (NodeClass == UK2Node_CallFunction::StaticClass() || NodeClass == UK2Node_Message::StaticClass())
	{
		const UK2Node_CallFunction* Call = CastChecked<UK2Node_CallFunction>(LiveNode);
		const UFunction* Target = Call->GetTargetFunction();
		if (!Target || !Target->GetOwnerClass())
		{
			return DescribeLiveNodeFailure(OutReason, TEXT("call node has no resolvable target function"));
		}
		const FString OwnerClassPath = ExportOwnerClassPath(Target->GetOwnerClass());
		if (OwnerClassPath.IsEmpty())
		{
			return DescribeLiveNodeFailure(OutReason, TEXT("call target owner class has no resolvable path"));
		}
		OutFamily = TEXT("CallFunction");
		OutParams->SetStringField(TEXT("function_name"), Target->GetName());
		OutParams->SetStringField(TEXT("owner_class"), OwnerClassPath);
		if (NodeClass == UK2Node_Message::StaticClass())
		{
			OutParams->SetStringField(TEXT("call_kind"), TEXT("interface_message"));
		}
		return true;
	}

	if (NodeClass == UK2Node_VariableGet::StaticClass() || NodeClass == UK2Node_VariableSet::StaticClass())
	{
		const UK2Node_Variable* Variable = CastChecked<UK2Node_Variable>(LiveNode);
		const FName VariableName = Variable->VariableReference.GetMemberName();
		if (VariableName.IsNone())
		{
			return DescribeLiveNodeFailure(OutReason, TEXT("variable node has no member name"));
		}
		OutFamily = NodeClass == UK2Node_VariableSet::StaticClass() ? TEXT("VariableSet") : TEXT("VariableGet");
		OutParams->SetStringField(TEXT("variable_name"), VariableName.ToString());
		if (Variable->VariableReference.IsSelfContext())
		{
			OutParams->SetStringField(TEXT("context"), TEXT("self"));
			return true;
		}
		const FString OwnerClassPath = ExportOwnerClassPath(Variable->VariableReference.GetMemberParentClass());
		if (OwnerClassPath.IsEmpty())
		{
			return DescribeLiveNodeFailure(OutReason, TEXT("external variable node has no owner class"));
		}
		OutParams->SetStringField(TEXT("owner_class"), OwnerClassPath);
		OutParams->SetStringField(TEXT("context"), TEXT("external"));
		return true;
	}

	if (NodeClass == UK2Node_ComponentBoundEvent::StaticClass())
	{
		const UK2Node_ComponentBoundEvent* BoundEvent = CastChecked<UK2Node_ComponentBoundEvent>(LiveNode);
		if (BoundEvent->ComponentPropertyName.IsNone() || BoundEvent->DelegatePropertyName.IsNone())
		{
			return DescribeLiveNodeFailure(OutReason, TEXT("component-bound event is missing its component or delegate name"));
		}
		OutFamily = TEXT("ComponentBoundEvent");
		OutParams->SetStringField(TEXT("component_name"), BoundEvent->ComponentPropertyName.ToString());
		OutParams->SetStringField(TEXT("delegate_name"), BoundEvent->DelegatePropertyName.ToString());
		return true;
	}

	if (NodeClass == UK2Node_Event::StaticClass())
	{
		const UK2Node_Event* Event = CastChecked<UK2Node_Event>(LiveNode);
		const FName FunctionName = Event->EventReference.GetMemberName();
		if (FunctionName.IsNone())
		{
			return DescribeLiveNodeFailure(OutReason, TEXT("event node has no function name"));
		}
		OutFamily = TEXT("Event");
		OutParams->SetStringField(TEXT("function_name"), FunctionName.ToString());
		if (const UClass* ParentClass = Event->EventReference.GetMemberParentClass())
		{
			const FString OwnerClassPath = ExportOwnerClassPath(ParentClass);
			if (!OwnerClassPath.IsEmpty())
			{
				OutParams->SetStringField(TEXT("owner_class"), OwnerClassPath);
			}
		}
		return true;
	}

	if (NodeClass == UK2Node_DynamicCast::StaticClass())
	{
		const UK2Node_DynamicCast* CastNode = CastChecked<UK2Node_DynamicCast>(LiveNode);
		if (!CastNode->TargetType)
		{
			return DescribeLiveNodeFailure(OutReason, TEXT("dynamic cast node has no target class"));
		}
		OutFamily = TEXT("DynamicCast");
		OutParams->SetStringField(TEXT("class"), CastNode->TargetType->GetPathName());
		OutParams->SetBoolField(TEXT("is_pure"), CastNode->IsNodePure());
		return true;
	}

	if (NodeClass == UK2Node_GenericCreateObject::StaticClass())
	{
		const UK2Node_GenericCreateObject* Create = CastChecked<UK2Node_GenericCreateObject>(LiveNode);
		const UEdGraphPin* ClassPin = Create->GetClassPin();
		if (!ClassPin || ClassPin->LinkedTo.Num() > 0)
		{
			return DescribeLiveNodeFailure(OutReason, TEXT("construct node class pin is connected or missing"));
		}
		const UClass* ConstructClass = Cast<UClass>(ClassPin->DefaultObject);
		if (!ConstructClass)
		{
			return DescribeLiveNodeFailure(OutReason, TEXT("construct node class pin names no class"));
		}
		OutFamily = TEXT("ConstructObject");
		OutParams->SetStringField(TEXT("class"), ConstructClass->GetPathName());
		return true;
	}

	if (NodeClass == UK2Node_MacroInstance::StaticClass())
	{
		const UK2Node_MacroInstance* Macro = CastChecked<UK2Node_MacroInstance>(LiveNode);
		const UEdGraph* MacroGraph = Macro->GetMacroGraph();
		if (!MacroGraph)
		{
			return DescribeLiveNodeFailure(OutReason, TEXT("macro instance node has no macro graph"));
		}
		OutFamily = TEXT("MacroInstance");
		OutParams->SetStringField(TEXT("macro_path"), MacroGraph->GetPathName());
		return true;
	}

	if (NodeClass == UK2Node_SwitchEnum::StaticClass())
	{
		const UK2Node_SwitchEnum* SwitchEnum = CastChecked<UK2Node_SwitchEnum>(LiveNode);
		const UEnum* Enum = SwitchEnum->GetEnum();
		if (!Enum)
		{
			return DescribeLiveNodeFailure(OutReason, TEXT("switch enum node has no enum"));
		}
		OutFamily = TEXT("SwitchEnum");
		OutParams->SetStringField(TEXT("enum_name"), Enum->GetPathName());
		return true;
	}

	struct FTrivialFamily
	{
		UClass* Class;
		const TCHAR* Family;
	};
	static const FTrivialFamily TrivialFamilies[] = {
		{ UK2Node_IfThenElse::StaticClass(), TEXT("IfThenElse") },
		{ UK2Node_ExecutionSequence::StaticClass(), TEXT("ExecutionSequence") },
		{ UK2Node_Self::StaticClass(), TEXT("Self") },
		{ UK2Node_Knot::StaticClass(), TEXT("Knot") },
		{ UK2Node_MakeArray::StaticClass(), TEXT("MakeArray") },
		{ UK2Node_SwitchString::StaticClass(), TEXT("SwitchString") },
		{ UK2Node_SwitchInteger::StaticClass(), TEXT("SwitchInteger") },
	};
	for (const FTrivialFamily& Entry : TrivialFamilies)
	{
		if (NodeClass == Entry.Class)
		{
			OutFamily = Entry.Family;
			return true;
		}
	}

	return DescribeLiveNodeFailure(OutReason,
		FString::Printf(TEXT("node class %s is not text-authorable"), *NodeClass->GetName()));
}

bool FCortexGraphNodeContract::RejectDuplicateComponentBoundEvent(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& NodeParams,
	FCortexCommandResult& OutError)
{
	if (Blueprint == nullptr || !NodeParams.IsValid())
	{
		return true;
	}

	FString ComponentName;
	FString DelegateName;
	if (!NodeParams->TryGetStringField(TEXT("component_name"), ComponentName) || ComponentName.IsEmpty()
		|| !NodeParams->TryGetStringField(TEXT("delegate_name"), DelegateName) || DelegateName.IsEmpty())
	{
		// A missing selector belongs to Validate's field errors; nothing to compare yet.
		return true;
	}

	const UK2Node_ComponentBoundEvent* Existing = FKismetEditorUtilities::FindBoundEventForComponent(
		Blueprint, FName(*DelegateName), FName(*ComponentName));
	if (Existing == nullptr)
	{
		return true;
	}

	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetStringField(TEXT("field"), TEXT("params.component_name"));
	Details->SetStringField(TEXT("component_name"), ComponentName);
	Details->SetStringField(TEXT("delegate_name"), DelegateName);
	Details->SetStringField(TEXT("existing_node_id"), Existing->GetName());
	Details->SetStringField(TEXT("existing_node_guid"), Existing->NodeGuid.ToString());
	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::InvalidOperation,
		FString::Printf(
			TEXT("Component '%s' already binds delegate '%s' in this Blueprint (node '%s', %s); remove or reuse that event"),
			*ComponentName, *DelegateName, *Existing->GetName(), *Existing->NodeGuid.ToString()),
		Details);
	return false;
}
