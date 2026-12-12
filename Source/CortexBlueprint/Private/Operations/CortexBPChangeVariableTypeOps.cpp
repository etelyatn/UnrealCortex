#include "Operations/CortexBPChangeVariableTypeOps.h"

#include "CortexBlueprintModule.h"
#include "CortexCommandRouter.h"
#include "CortexGraphMemberReferences.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "GameFramework/Actor.h"
#include "K2Node.h"
#include "K2Node_Knot.h"
#include "K2Node_Variable.h"
#include "K2Node_VariableSet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Operations/CortexBPAssetOps.h"
#include "Operations/CortexBPCommandParams.h"
#include "Operations/CortexBPDependentScan.h"
#include "Operations/CortexBPEmbeddedTemplates.h"
#include "Operations/CortexBPGuardedRun.h"
#include "Operations/CortexBPMigrationGuard.h"
#include "Operations/CortexBPSaveGameGuard.h"
#include "Operations/CortexBPSCSSupport.h"
#include "Operations/CortexBPTypeUtils.h"
#include "Operations/CortexBPVariableDefaults.h"
#include "UObject/UnrealType.h"

namespace
{
	using CortexBPParams::ReadExpectedFingerprint;
	using CortexBPParams::ReadOptionalBool;
	using CortexBPParams::ReadRequiredString;
	using CortexBPParams::ReadStringArray;
	using CortexBPSCSSupport::FindNodeByGuid;

	/** Everything the dry run, every refusal detail and the apply readback describe. */
	struct FChangePlan
	{
		FEdGraphPinType NewType;
		FString OldType;
		TArray<FCortexMemberReference> References;
		TArray<FGuid> NodeGuids;
		TArray<FCortexBPDependentHit> Dependents;
		TArray<FCortexBPSaveGameGuard::FFinding> SaveGameFindings;
		TArray<FString> RequiredAcknowledgment;
		TArray<TSharedPtr<FJsonValue>> InvalidLinks;
		TArray<TSharedPtr<FJsonValue>> EmbeddedOverrides;
		FString DefaultValueBefore;
		bool bHasReferencingDependents = false;
		bool bHasUnscannedDependents = false;
	};

	struct FLinkRecord
	{
		FGuid NodeGuid;
		FName PinName;
		EEdGraphPinDirection Direction = EGPD_Output;
		FGuid LinkedNodeGuid;
		FName LinkedPinName;
	};

	struct FChangeApplyState
	{
		FString DefaultText;
		bool bHaveDefault = false;
		TArray<FLinkRecord> Links;
	};

#if WITH_DEV_AUTOMATION_TESTS
	/** Test hook run at the end of the apply step, after every node was reconstructed (fault injection). */
	TFunction<void(UBlueprint*)> GPostApplyHookForTest;
#endif

	TArray<TSharedPtr<FJsonValue>> MemberReferencesToJson(const TArray<FCortexMemberReference>& References)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FCortexMemberReference& Reference : References)
		{
			Values.Add(MakeShared<FJsonValueObject>(FCortexGraphMemberReferences::ReferenceToJson(Reference)));
		}
		return Values;
	}

	TArray<TSharedPtr<FJsonValue>> DependentsToJson(const TArray<FCortexBPDependentHit>& Dependents)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FCortexBPDependentHit& Dependent : Dependents)
		{
			Values.Add(MakeShared<FJsonValueObject>(Dependent.ToJson()));
		}
		return Values;
	}

	TArray<TSharedPtr<FJsonValue>> StringsToJson(const TArray<FString>& Strings)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FString& String : Strings)
		{
			Values.Add(MakeShared<FJsonValueString>(String));
		}
		return Values;
	}

	/**
	 * The data pins of a variable node whose type follows the variable: the getter's output, and the
	 * setter's input plus its data output. UK2Node_VariableSet names that output "Output_Get"
	 * (K2Node_VariableSet.cpp:400); the accessor is not exported, so the literal is used here. A
	 * variable named like a built-in pin ("Execute", "Self") is matched by name plus the node's actual
	 * self pin, so the exec/self pin is never collected as the value pin.
	 */
	void CollectVariablePins(UK2Node* Node, const FName VarName, TArray<UEdGraphPin*>& OutPins)
	{
		if (Node == nullptr)
		{
			return;
		}
		const UEdGraphSchema_K2* K2Schema = GetDefault<UEdGraphSchema_K2>();
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin == nullptr || Pin->PinName != VarName || Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
			{
				continue;
			}
			if (Pin == K2Schema->FindSelfPin(*Node, Pin->Direction))
			{
				continue;
			}
			OutPins.Add(Pin);
		}
		if (UK2Node_VariableSet* Setter = Cast<UK2Node_VariableSet>(Node))
		{
			if (UEdGraphPin* Output = Setter->FindPin(TEXT("Output_Get"), EGPD_Output))
			{
				OutPins.Add(Output);
			}
		}
	}

	/** Consumer input pins of a variable output pin, reroute knots passed through. */
	void CollectConsumers(const UEdGraphPin* Source, TArray<const UEdGraphPin*>& OutPins)
	{
		TSet<const UK2Node_Knot*> SeenKnots;
		TArray<const UEdGraphPin*> Work;
		Work.Add(Source);
		for (int32 Index = 0; Index < Work.Num(); ++Index)
		{
			for (const UEdGraphPin* Linked : Work[Index]->LinkedTo)
			{
				const UEdGraphNode* Owner = Linked != nullptr ? Linked->GetOwningNodeUnchecked() : nullptr;
				if (Owner == nullptr)
				{
					continue;
				}
				if (const UK2Node_Knot* Knot = Cast<UK2Node_Knot>(Owner))
				{
					if (!SeenKnots.Contains(Knot) && Knot->GetOutputPin() != nullptr)
					{
						SeenKnots.Add(Knot);
						Work.Add(Knot->GetOutputPin());
					}
					continue;
				}
				OutPins.Add(Linked);
			}
		}
	}

	/** Producer output pins feeding a variable input pin, reroute knots passed through. */
	void CollectProducers(const UEdGraphPin* Sink, TArray<const UEdGraphPin*>& OutPins)
	{
		TSet<const UK2Node_Knot*> SeenKnots;
		TArray<const UEdGraphPin*> Work;
		Work.Add(Sink);
		for (int32 Index = 0; Index < Work.Num(); ++Index)
		{
			for (const UEdGraphPin* Linked : Work[Index]->LinkedTo)
			{
				const UEdGraphNode* Owner = Linked != nullptr ? Linked->GetOwningNodeUnchecked() : nullptr;
				if (Owner == nullptr)
				{
					continue;
				}
				if (const UK2Node_Knot* Knot = Cast<UK2Node_Knot>(Owner))
				{
					if (!SeenKnots.Contains(Knot) && Knot->GetInputPin() != nullptr)
					{
						SeenKnots.Add(Knot);
						Work.Add(Knot->GetInputPin());
					}
					continue;
				}
				OutPins.Add(Linked);
			}
		}
	}

	TSharedPtr<FJsonObject> MakeLinkRow(
		const UEdGraph* Graph, const UEdGraphPin* VariablePin, const UEdGraphPin* LinkedPin, const TCHAR* Reason)
	{
		TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
		Row->SetStringField(TEXT("graph_name"), Graph != nullptr ? Graph->GetName() : FString());
		const UEdGraphNode* VariableNode = VariablePin->GetOwningNodeUnchecked();
		if (VariableNode != nullptr)
		{
			Row->SetStringField(TEXT("node_guid"), VariableNode->NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
			Row->SetStringField(TEXT("node_class"), VariableNode->GetClass()->GetName());
		}
		Row->SetStringField(TEXT("pin"), VariablePin->PinName.ToString());
		Row->SetStringField(TEXT("direction"), VariablePin->Direction == EGPD_Output ? TEXT("output") : TEXT("input"));
		const UEdGraphNode* LinkedNode = LinkedPin != nullptr ? LinkedPin->GetOwningNodeUnchecked() : nullptr;
		if (LinkedNode != nullptr)
		{
			Row->SetStringField(TEXT("linked_node_guid"), LinkedNode->NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
			Row->SetStringField(TEXT("linked_node_class"), LinkedNode->GetClass()->GetName());
		}
		if (LinkedPin != nullptr)
		{
			Row->SetStringField(TEXT("linked_pin"), LinkedPin->PinName.ToString());
		}
		Row->SetStringField(TEXT("reason"), Reason);
		return Row;
	}

	/**
	 * The type a link partner's pin will carry after the run: a value pin of another node that the same run
	 * reconstructs (a getter feeding a setter of the same variable) takes NewType too, every other pin keeps
	 * its current type.
	 */
	FEdGraphPinType EffectivePinType(
		const UEdGraphPin* Pin,
		const TSet<FGuid>& ChangingNodes,
		const FName VarName,
		const FEdGraphPinType& NewType)
	{
		const UEdGraphNode* Owner = Pin != nullptr ? Pin->GetOwningNodeUnchecked() : nullptr;
		if (Owner != nullptr && ChangingNodes.Contains(Owner->NodeGuid) && Cast<UK2Node_Variable>(Owner) != nullptr
			&& (Pin->PinName == VarName || Pin->PinName == TEXT("Output_Get")))
		{
			return NewType;
		}
		return Pin->PinType;
	}

	/** Every existing link of a variable pin that would stop being connectable under NewType. */
	void AppendInvalidLinks(
		UK2Node* Node,
		const FName VarName,
		const FEdGraphPinType& NewType,
		const TSet<FGuid>& ChangingNodes,
		const UEdGraphSchema_K2* K2Schema,
		TArray<TSharedPtr<FJsonValue>>& OutInvalidLinks)
	{
		if (Node == nullptr || K2Schema == nullptr)
		{
			return;
		}
		const UEdGraph* Graph = Node->GetGraph();
		UClass* Context = Node->GetBlueprintClassFromNode();
		TArray<UEdGraphPin*> ValuePins;
		CollectVariablePins(Node, VarName, ValuePins);

		for (UEdGraphPin* ValuePin : ValuePins)
		{
			if (ValuePin->Direction == EGPD_Output)
			{
				TArray<const UEdGraphPin*> Consumers;
				CollectConsumers(ValuePin, Consumers);
				for (const UEdGraphPin* Consumer : Consumers)
				{
					if (Consumer == nullptr || Consumer->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
					{
						continue;
					}
					if (!K2Schema->ArePinTypesCompatible(NewType, EffectivePinType(Consumer, ChangingNodes, VarName, NewType), Context))
					{
						OutInvalidLinks.Add(MakeShared<FJsonValueObject>(
							MakeLinkRow(Graph, ValuePin, Consumer, TEXT("incompatible_consumer"))));
					}
				}
			}
			else
			{
				TArray<const UEdGraphPin*> Producers;
				CollectProducers(ValuePin, Producers);
				for (const UEdGraphPin* Producer : Producers)
				{
					if (Producer == nullptr || Producer->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
					{
						continue;
					}
					if (!K2Schema->ArePinTypesCompatible(EffectivePinType(Producer, ChangingNodes, VarName, NewType), NewType, Context))
					{
						OutInvalidLinks.Add(MakeShared<FJsonValueObject>(
							MakeLinkRow(Graph, ValuePin, Producer, TEXT("incompatible_producer"))));
					}
				}
			}
		}

		// Split sub-pins live in Pin->SubPins (not in Node->Pins) and are re-created from the new type; their links
		// are orphaned by the reconstruction, so any link on one of them makes the change unsafe.
		TFunction<void(UEdGraphPin*)> FlagSplitMemberLinks = [&OutInvalidLinks, &Graph, &FlagSplitMemberLinks](UEdGraphPin* Parent)
		{
			if (Parent == nullptr)
			{
				return;
			}
			for (UEdGraphPin* SubPin : Parent->SubPins)
			{
				if (SubPin->LinkedTo.Num() > 0)
				{
					OutInvalidLinks.Add(MakeShared<FJsonValueObject>(
						MakeLinkRow(Graph, Parent, SubPin->LinkedTo[0], TEXT("split_struct_member"))));
				}
				FlagSplitMemberLinks(SubPin);
			}
		};
		for (UEdGraphPin* ValuePin : ValuePins)
		{
			FlagSplitMemberLinks(ValuePin);
		}
	}

	void AppendPlan(
		const TSharedRef<FJsonObject>& Data, UBlueprint* Blueprint, const FName VarName, const FChangePlan& Plan)
	{
		Data->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Data->SetStringField(TEXT("variable"), VarName.ToString());
		Data->SetStringField(TEXT("old_type"), Plan.OldType);
		Data->SetStringField(TEXT("new_type"), CortexBPTypeUtils::FriendlyTypeName(Plan.NewType));
		Data->SetNumberField(TEXT("reference_count"), Plan.References.Num());
		Data->SetArrayField(TEXT("referencing_nodes"), MemberReferencesToJson(Plan.References));
		Data->SetNumberField(TEXT("reconstructed_node_count"), Plan.NodeGuids.Num());
		Data->SetNumberField(TEXT("invalid_link_count"), Plan.InvalidLinks.Num());
		Data->SetArrayField(TEXT("invalid_links"), Plan.InvalidLinks);
		Data->SetNumberField(TEXT("dependent_count"), Plan.Dependents.Num());
		Data->SetArrayField(TEXT("dependents"), DependentsToJson(Plan.Dependents));
		TArray<TSharedPtr<FJsonValue>> SaveGameFindings;
		for (const FCortexBPSaveGameGuard::FFinding& Finding : Plan.SaveGameFindings)
		{
			SaveGameFindings.Add(MakeShared<FJsonValueObject>(Finding.ToJson()));
		}
		Data->SetArrayField(TEXT("save_game_findings"), SaveGameFindings);
		Data->SetArrayField(TEXT("required_acknowledgment"), StringsToJson(Plan.RequiredAcknowledgment));
		Data->SetStringField(TEXT("default_value_before"), Plan.DefaultValueBefore);
		Data->SetNumberField(TEXT("embedded_instance_override_count"), Plan.EmbeddedOverrides.Num());
		Data->SetArrayField(TEXT("embedded_instance_overrides"), Plan.EmbeddedOverrides);
		if (!Plan.EmbeddedOverrides.IsEmpty())
		{
			Data->SetStringField(TEXT("embedded_instruction"),
				TEXT("Loaded Widget Blueprints embed this class and override this variable; the type change does not carry those values. "
					"Re-set them in the new type and recompile the outer Blueprints before saving them."));
		}
	}

	bool HasPlanBlockers(const FChangePlan& Plan)
	{
		return Plan.bHasReferencingDependents || Plan.bHasUnscannedDependents || Plan.InvalidLinks.Num() > 0;
	}

	FCortexCommandResult RefuseWithPlan(
		const FString& Code,
		const FString& Message,
		UBlueprint* Blueprint,
		const FName VarName,
		const FChangePlan& Plan)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		AppendPlan(Details.ToSharedRef(), Blueprint, VarName, Plan);
		Details->SetBoolField(TEXT("type_changed"), false);
		Details->SetBoolField(TEXT("can_apply"), false);
		return FCortexCommandRouter::Error(Code, Message, Details);
	}
}

FCortexCommandResult FCortexBPChangeVariableTypeOps::Execute(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params object"));
	}

	FCortexCommandResult ParamError;
	FString AssetPath;
	FString VariableName;
	FString TypeString;
	bool bDryRun = false;
	bool bCompile = true;
	bool bSave = false;
	if (!ReadRequiredString(Params, TEXT("asset_path"), AssetPath, ParamError)
		|| !ReadRequiredString(Params, TEXT("variable"), VariableName, ParamError)
		|| !ReadRequiredString(Params, TEXT("type"), TypeString, ParamError)
		|| !ReadOptionalBool(Params, TEXT("dry_run"), false, bDryRun, ParamError)
		|| !ReadOptionalBool(Params, TEXT("compile"), true, bCompile, ParamError)
		|| !ReadOptionalBool(Params, TEXT("save"), false, bSave, ParamError))
	{
		return ParamError;
	}

	TSharedPtr<FJsonObject> Expected;
	if (!ReadExpectedFingerprint(Params, Expected, ParamError))
	{
		return ParamError;
	}

	TArray<FString> Acknowledged;
	bool bAcknowledgedPresent = false;
	if (!ReadStringArray(Params, TEXT("acknowledged_losses"), Acknowledged, bAcknowledgedPresent, ParamError))
	{
		return ParamError;
	}
	Acknowledged = TSet<FString>(Acknowledged).Array();
	Acknowledged.Sort();

	if (bDryRun && bSave)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("A dry run must use save=false"));
	}
	if (bSave && !bCompile)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("save=true requires compile=true"));
	}

	FString ValidationError;
	if (!FCortexBPAssetOps::ValidateWritableBlueprintAssetPath(AssetPath, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
	}
	FString LoadError;
	UBlueprint* Blueprint = FCortexBPAssetOps::LoadBlueprint(AssetPath, LoadError);
	if (Blueprint == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, LoadError);
	}

	const FName VarName(*VariableName);
	const int32 VariableIndex = FBlueprintEditorUtils::FindNewVariableIndex(Blueprint, VarName);
	if (VariableIndex == INDEX_NONE)
	{
		if (Blueprint->SimpleConstructionScript != nullptr)
		{
			for (const USCS_Node* Node : Blueprint->SimpleConstructionScript->GetAllNodes())
			{
				if (Node != nullptr && Node->GetVariableName() == VarName)
				{
					return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
						FString::Printf(TEXT("'%s' is a component variable; use swap_scs_component_class"), *VariableName));
				}
			}
		}
		const UClass* Scope = Blueprint->SkeletonGeneratedClass != nullptr ? Blueprint->SkeletonGeneratedClass.Get()
			: (Blueprint->GeneratedClass != nullptr ? Blueprint->GeneratedClass.Get() : Blueprint->ParentClass.Get());
		const FProperty* Property = Scope != nullptr ? FindFProperty<FProperty>(Scope, VarName) : nullptr;
		if (Property != nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("'%s' is declared by %s; only a variable this Blueprint declares can be retyped"),
					*VariableName, *GetPathNameSafe(Property->GetOwnerClass())));
		}
		return FCortexCommandRouter::Error(CortexErrorCodes::VariableNotFound,
			FString::Printf(TEXT("Variable '%s' not found in %s"), *VariableName, *AssetPath));
	}

	const FBPVariableDescription& Variable = Blueprint->NewVariables[VariableIndex];
	const FEdGraphPinType& OldType = Variable.VarType;
	if (OldType.PinCategory == UEdGraphSchema_K2::PC_MCDelegate || OldType.PinCategory == UEdGraphSchema_K2::PC_Delegate)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("'%s' is an event dispatcher or delegate variable; remove and re-add it to change its type"),
				*VariableName));
	}

	if (Expected.IsValid())
	{
		FCortexCommandResult ExpectedError;
		if (!FCortexBPMigrationGuard::CheckExpected(Blueprint, Expected, ExpectedError))
		{
			return ExpectedError;
		}
	}

	FEdGraphPinType NewType = CortexBPTypeUtils::ResolveVariableType(TypeString);
	if (NewType.PinCategory == UEdGraphSchema_K2::PC_Wildcard)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue,
			FString::Printf(TEXT("Unknown type '%s'; use a primitive, FVector/FRotator/FLinearColor, a struct name, or a native/Blueprint class name or full object path"),
				*TypeString));
	}
	if (NewType.PinCategory == UEdGraphSchema_K2::PC_MCDelegate || NewType.PinCategory == UEdGraphSchema_K2::PC_Delegate)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue,
			TEXT("Delegate and event dispatcher types cannot be created by a type change; use add_variable or remove_variable"));
	}
	if (OldType == NewType)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue,
			FString::Printf(TEXT("Variable '%s' is already of type %s"), *VariableName, *CortexBPTypeUtils::FriendlyTypeName(OldType)));
	}

	FChangePlan Plan;
	Plan.NewType = NewType;
	Plan.OldType = CortexBPTypeUtils::FriendlyTypeName(OldType);

	FCortexGraphMemberReferences::FindVariableReferences(Blueprint, VarName, Plan.References);
	for (const FCortexMemberReference& Reference : Plan.References)
	{
		if (FindNodeByGuid(Blueprint, Reference.NodeGuid) != nullptr)
		{
			Plan.NodeGuids.Add(Reference.NodeGuid);
		}
	}

	const UEdGraphSchema_K2* K2Schema = GetDefault<UEdGraphSchema_K2>();
	const TSet<FGuid> ChangingNodes(Plan.NodeGuids);
	for (const FCortexMemberReference& Reference : Plan.References)
	{
		AppendInvalidLinks(Cast<UK2Node>(FindNodeByGuid(Blueprint, Reference.NodeGuid)), VarName, NewType, ChangingNodes, K2Schema, Plan.InvalidLinks);
	}

	FCortexBPDependentScan::Find(Blueprint, VarName, FCortexBPDependentScan::EMemberKind::Variable, Plan.Dependents,
		FCortexBPDependentScan::EScanScope::All);
	for (const FCortexBPDependentHit& Dependent : Plan.Dependents)
	{
		Plan.bHasUnscannedDependents |= Dependent.bUnscanned;
		Plan.bHasReferencingDependents |= Dependent.References.Num() > 0;
	}

	FCortexBPSaveGameGuard::EvaluateTypeChange(Variable, Plan.SaveGameFindings);
	Plan.RequiredAcknowledgment = FCortexBPSaveGameGuard::RequiredAcknowledgment(Plan.SaveGameFindings);

	bool bHaveDefault = false;
	Plan.DefaultValueBefore = CortexBPVariableDefaults::ReadCdoText(Blueprint, VarName, bHaveDefault);

	const FCortexBPEmbeddedTemplates::FPreState Embedded = FCortexBPEmbeddedTemplates::Capture(Blueprint);
	for (const FCortexBPEmbeddedTemplates::FPreState::FOverride& Override : Embedded.Overrides)
	{
		if (Override.Property != VarName)
		{
			continue;
		}
		TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
		Row->SetStringField(TEXT("asset_path"), Override.OuterPath);
		Row->SetStringField(TEXT("widget_name"), Override.WidgetName);
		Row->SetStringField(TEXT("property"), Override.Property.ToString());
		Row->SetStringField(TEXT("value"), Override.Value);
		Plan.EmbeddedOverrides.Add(MakeShared<FJsonValueObject>(Row));
	}

	if (bDryRun)
	{
		FCortexBPGuardedRun::FSpec Spec;
		Spec.OpName = TEXT("change_variable_type");
		Spec.Blueprint = Blueprint;
		Spec.bDryRun = true;
		Spec.bCompile = bCompile;
		Spec.Expected = Expected;
		FCortexCommandResult Result = FCortexBPGuardedRun::Execute(Spec);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			AppendPlan(Result.Data.ToSharedRef(), Blueprint, VarName, Plan);
			Result.Data->SetBoolField(TEXT("type_changed"), false);
			Result.Data->SetBoolField(TEXT("can_apply"), !HasPlanBlockers(Plan));
		}
		return Result;
	}

	if (Plan.bHasUnscannedDependents)
	{
		return RefuseWithPlan(CortexErrorCodes::InvalidOperation,
			TEXT("Some dependent Blueprints could not be inspected, so the type change cannot be proven safe."), Blueprint, VarName, Plan);
	}
	if (Plan.bHasReferencingDependents)
	{
		return RefuseWithPlan(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Other Blueprints reference '%s'; their get/set pins would keep the old type. Retarget or remove those references first."),
				*VariableName), Blueprint, VarName, Plan);
	}
	if (!Plan.InvalidLinks.IsEmpty())
	{
		return RefuseWithPlan(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Changing '%s' to %s breaks %d existing link(s); fix or replace them first (see invalid_links)."),
				*VariableName, *CortexBPTypeUtils::FriendlyTypeName(NewType), Plan.InvalidLinks.Num()), Blueprint, VarName, Plan);
	}

	FCortexCommandResult AcknowledgmentError;
	if (!FCortexBPSaveGameGuard::Check(Plan.SaveGameFindings, Acknowledged, AcknowledgmentError))
	{
		if (!AcknowledgmentError.ErrorDetails.IsValid())
		{
			AcknowledgmentError.ErrorDetails = MakeShared<FJsonObject>();
		}
		AppendPlan(AcknowledgmentError.ErrorDetails.ToSharedRef(), Blueprint, VarName, Plan);
		AcknowledgmentError.ErrorDetails->SetBoolField(TEXT("type_changed"), false);
		AcknowledgmentError.ErrorDetails->SetBoolField(TEXT("can_apply"), false);
		return AcknowledgmentError;
	}

	const TSharedRef<FChangeApplyState> State = MakeShared<FChangeApplyState>();
	const TArray<FGuid> NodeGuids = Plan.NodeGuids;

	FCortexBPGuardedRun::FSpec Spec;
	Spec.OpName = TEXT("change_variable_type");
	Spec.Blueprint = Blueprint;
	Spec.bCompile = bCompile;
	Spec.bSave = bSave;
	Spec.Expected = Expected;

	Spec.Capture = [State, NodeGuids, VarName](UBlueprint* Target, FString& OutError)
	{
		State->bHaveDefault = false;
		State->DefaultText = CortexBPVariableDefaults::ReadCdoText(Target, VarName, State->bHaveDefault);
		State->Links.Reset();
		for (const FGuid& NodeGuid : NodeGuids)
		{
			UK2Node* Node = Cast<UK2Node>(FindNodeByGuid(Target, NodeGuid));
			if (Node == nullptr)
			{
				OutError = FString::Printf(TEXT("Referencing node %s vanished before the type change"),
					*NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
				return false;
			}
			TArray<UEdGraphPin*> Pins;
			CollectVariablePins(Node, VarName, Pins);
			for (const UEdGraphPin* Pin : Pins)
			{
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					const UEdGraphNode* LinkedNode = Linked != nullptr ? Linked->GetOwningNodeUnchecked() : nullptr;
					if (LinkedNode == nullptr)
					{
						continue;
					}
					FLinkRecord& Record = State->Links.AddDefaulted_GetRef();
					Record.NodeGuid = Node->NodeGuid;
					Record.PinName = Pin->PinName;
					Record.Direction = Pin->Direction;
					Record.LinkedNodeGuid = LinkedNode->NodeGuid;
					Record.LinkedPinName = Linked->PinName;
				}
			}
		}
		return true;
	};

	Spec.Apply = [NodeGuids, VarName, NewType, K2Schema](UBlueprint* Target, FString& OutError)
	{
		const int32 Index = FBlueprintEditorUtils::FindNewVariableIndex(Target, VarName);
		if (Index == INDEX_NONE)
		{
			OutError = FString::Printf(TEXT("Variable '%s' vanished before the type change"), *VarName.ToString());
			return false;
		}
		FBPVariableDescription& VariableToChange = Target->NewVariables[Index];

		if (NewType.PinCategory == UEdGraphSchema_K2::PC_Object || NewType.PinCategory == UEdGraphSchema_K2::PC_Interface)
		{
			const UClass* ClassObject = Cast<UClass>(NewType.PinSubCategoryObject.Get());
			if (ClassObject != nullptr && ClassObject->IsChildOf(AActor::StaticClass()))
			{
				VariableToChange.PropertyFlags |= CPF_DisableEditOnTemplate;
			}
			else
			{
				VariableToChange.PropertyFlags &= ~CPF_DisableEditOnTemplate;
			}
		}
		else
		{
			VariableToChange.PropertyFlags &= ~CPF_DisableEditOnTemplate;
		}

		const bool bBecameBoolean = VariableToChange.VarType.PinCategory != UEdGraphSchema_K2::PC_Boolean
			&& NewType.PinCategory == UEdGraphSchema_K2::PC_Boolean;
		const bool bBecameNotBoolean = VariableToChange.VarType.PinCategory == UEdGraphSchema_K2::PC_Boolean
			&& NewType.PinCategory != UEdGraphSchema_K2::PC_Boolean;
		if (bBecameBoolean || bBecameNotBoolean)
		{
			VariableToChange.FriendlyName = FName::NameToDisplayString(VariableToChange.VarName.ToString(), bBecameBoolean);
		}

		VariableToChange.VarType = NewType;
		// A full compile would import a stale default text into the new type and warn; the new property keeps the type default.
		VariableToChange.DefaultValue.Empty();

		// Regenerates the skeleton so GetPropertyForVariable resolves the new type while the generated class still has the old one.
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Target);

		for (const FGuid& NodeGuid : NodeGuids)
		{
			UEdGraphNode* Node = FindNodeByGuid(Target, NodeGuid);
			if (Node == nullptr)
			{
				OutError = FString::Printf(TEXT("Referencing node %s vanished during the type change"),
					*NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
				return false;
			}
			K2Schema->ReconstructNode(*Node, /*bIsBatchRequest=*/true);
		}
		FBlueprintEditorUtils::MarkBlueprintAsModified(Target);
#if WITH_DEV_AUTOMATION_TESTS
		if (GPostApplyHookForTest)
		{
			GPostApplyHookForTest(Target);
		}
#endif
		return true;
	};

	Spec.VerifyBeforeCompile = [VarName, NewType](UBlueprint* Target, FString& OutError)
	{
		const int32 Index = FBlueprintEditorUtils::FindNewVariableIndex(Target, VarName);
		if (Index == INDEX_NONE || !(Target->NewVariables[Index].VarType == NewType))
		{
			OutError = FString::Printf(TEXT("The declared type of '%s' was not updated"), *VarName.ToString());
			return false;
		}
		const UClass* SkeletonClass = Target->SkeletonGeneratedClass;
		const FProperty* SkeletonProperty = SkeletonClass != nullptr ? FindFProperty<FProperty>(SkeletonClass, VarName) : nullptr;
		if (SkeletonProperty == nullptr || SkeletonProperty->GetOwnerClass() != SkeletonClass)
		{
			OutError = FString::Printf(TEXT("The skeleton class does not declare '%s' after the type change"), *VarName.ToString());
			return false;
		}
		FEdGraphPinType SkeletonType;
		if (!GetDefault<UEdGraphSchema_K2>()->ConvertPropertyToPinType(SkeletonProperty, SkeletonType) || !(SkeletonType == NewType))
		{
			OutError = FString::Printf(TEXT("The skeleton property '%s' does not carry the new type"), *VarName.ToString());
			return false;
		}
		return true;
	};

	Spec.Verify = [State, NodeGuids, VarName, NewType](UBlueprint* Target, bool bCompiled, FString& OutError)
	{
		const int32 Index = FBlueprintEditorUtils::FindNewVariableIndex(Target, VarName);
		if (Index == INDEX_NONE || !(Target->NewVariables[Index].VarType == NewType))
		{
			OutError = FString::Printf(TEXT("The declared type of '%s' is not the requested type after the run"), *VarName.ToString());
			return false;
		}

		for (const FGuid& NodeGuid : NodeGuids)
		{
			UK2Node* Node = Cast<UK2Node>(FindNodeByGuid(Target, NodeGuid));
			if (Node == nullptr)
			{
				OutError = FString::Printf(TEXT("Referencing node %s is missing after the run"),
					*NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
				return false;
			}
			if (Node->IsA<UK2Node_Variable>())
			{
				TArray<UEdGraphPin*> Pins;
				CollectVariablePins(Node, VarName, Pins);
				if (Pins.Num() == 0)
				{
					OutError = FString::Printf(TEXT("Variable node %s has no pin named '%s'"),
						*NodeGuid.ToString(EGuidFormats::DigitsWithHyphens), *VarName.ToString());
					return false;
				}
				for (const UEdGraphPin* Pin : Pins)
				{
					if (!(Pin->PinType == NewType))
					{
						OutError = FString::Printf(TEXT("Pin '%s' of node %s kept the old type"),
							*Pin->PinName.ToString(), *NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
						return false;
					}
				}
			}
		}

		for (const FLinkRecord& Record : State->Links)
		{
			const UEdGraphNode* Node = FindNodeByGuid(Target, Record.NodeGuid);
			const UEdGraphNode* LinkedNode = FindNodeByGuid(Target, Record.LinkedNodeGuid);
			UEdGraphPin* Pin = Node != nullptr ? Node->FindPin(Record.PinName, Record.Direction) : nullptr;
			UEdGraphPin* LinkedPin = LinkedNode != nullptr
				? LinkedNode->FindPin(Record.LinkedPinName, Record.Direction == EGPD_Output ? EGPD_Input : EGPD_Output)
				: nullptr;
			if (Pin == nullptr || LinkedPin == nullptr || !Pin->LinkedTo.Contains(LinkedPin))
			{
				OutError = FString::Printf(TEXT("The link %s.%s to %s.%s was not preserved"),
					*Record.NodeGuid.ToString(EGuidFormats::DigitsWithHyphens), *Record.PinName.ToString(),
					*Record.LinkedNodeGuid.ToString(EGuidFormats::DigitsWithHyphens), *Record.LinkedPinName.ToString());
				return false;
			}
		}

		if (bCompiled)
		{
			if (Target->Status != BS_UpToDate && Target->Status != BS_UpToDateWithWarnings)
			{
				OutError = TEXT("The Blueprint is not up to date after the compile");
				return false;
			}
			const UClass* GeneratedClass = Target->GeneratedClass;
			const FProperty* Property = GeneratedClass != nullptr ? FindFProperty<FProperty>(GeneratedClass, VarName) : nullptr;
			if (Property == nullptr || Property->GetOwnerClass() != GeneratedClass)
			{
				OutError = FString::Printf(TEXT("The generated class does not declare '%s' after the compile"), *VarName.ToString());
				return false;
			}
			FEdGraphPinType CompiledType;
			if (!GetDefault<UEdGraphSchema_K2>()->ConvertPropertyToPinType(Property, CompiledType) || !(CompiledType == NewType))
			{
				OutError = FString::Printf(TEXT("The compiled property '%s' does not carry the new type"), *VarName.ToString());
				return false;
			}
		}
		return true;
	};

	Spec.PostRecovery = [State, VarName](UBlueprint* Target, FString& OutError)
	{
		if (State->bHaveDefault && !CortexBPVariableDefaults::WriteCdoText(Target, VarName, State->DefaultText))
		{
			OutError = FString::Printf(TEXT("Could not restore the compiled default of '%s'"), *VarName.ToString());
			return false;
		}
		return true;
	};

	FCortexCommandResult Result = FCortexBPGuardedRun::Execute(Spec);
	if (!Result.bSuccess)
	{
		if (!Result.ErrorDetails.IsValid())
		{
			Result.ErrorDetails = MakeShared<FJsonObject>();
		}
		AppendPlan(Result.ErrorDetails.ToSharedRef(), Blueprint, VarName, Plan);
		Result.ErrorDetails->SetBoolField(TEXT("type_changed"), false);
		Result.ErrorDetails->SetBoolField(TEXT("can_apply"), false);
		return Result;
	}

	const TSharedRef<FJsonObject> Data = Result.Data.ToSharedRef();
	AppendPlan(Data, Blueprint, VarName, Plan);
	Data->SetBoolField(TEXT("type_changed"), true);
	Data->SetBoolField(TEXT("default_value_reset"), true);
	TArray<TSharedPtr<FJsonValue>> ReconstructedNodes;
	for (const FCortexMemberReference& Reference : Plan.References)
	{
		ReconstructedNodes.Add(MakeShared<FJsonValueObject>(FCortexGraphMemberReferences::ReferenceToJson(Reference)));
	}
	Data->SetArrayField(TEXT("reconstructed_nodes"), ReconstructedNodes);
	const int32 IndexAfter = FBlueprintEditorUtils::FindNewVariableIndex(Blueprint, VarName);
	if (IndexAfter != INDEX_NONE)
	{
		Data->SetStringField(TEXT("variable_type_after"),
			CortexBPTypeUtils::FriendlyTypeName(Blueprint->NewVariables[IndexAfter].VarType));
	}

	UE_LOG(LogCortexBlueprint, Log, TEXT("Changed '%s' from %s to %s in %s (%d referencing node(s))"),
		*VariableName, *Plan.OldType, *CortexBPTypeUtils::FriendlyTypeName(NewType), *AssetPath, Plan.NodeGuids.Num());

	return Result;
}

#if WITH_DEV_AUTOMATION_TESTS
void FCortexBPChangeVariableTypeOps::SetPostApplyHookForTest(TFunction<void(UBlueprint*)> Hook)
{
	GPostApplyHookForTest = MoveTemp(Hook);
}

void FCortexBPChangeVariableTypeOps::ClearPostApplyHookForTest()
{
	GPostApplyHookForTest = nullptr;
}
#endif
