#include "Operations/CortexCOGraphAuthorOps.h"

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "CortexSerializer.h"
#include "CortexTypes.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraph/EdGraphSchema.h"
#include "MuCO/CustomizableObject.h"
#include "MuCOE/EdGraphSchema_CustomizableObject.h"
#include "MuCOE/Nodes/CustomizableObjectNode.h"
#include "Operations/CortexCOAddress.h"
#include "MuCO/ICustomizableObjectEditorModule.h"
#include "Operations/CortexCOAsset.h"
#include "Operations/CortexCOGraphReadOps.h"
#include "Operations/CortexCONodeTypeOps.h"
#include "Operations/CortexCOPropertyPath.h"
#include "Modules/ModuleManager.h"
#include "ScopedTransaction.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

namespace CortexCO
{
	namespace
	{
		FString CompactJson(const TSharedPtr<FJsonObject>& Object)
		{
			if (!Object.IsValid())
			{
				return FString();
			}
			FString Text;
			TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
				TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text);
			FJsonSerializer::Serialize(Object.ToSharedRef(), Writer);
			return Text;
		}

		FString ValueToCompactJson(const TSharedPtr<FJsonValue>& Value)
		{
			if (!Value.IsValid())
			{
				return FString();
			}
			TSharedPtr<FJsonObject> Wrapper = MakeShared<FJsonObject>();
			Wrapper->SetField(TEXT("v"), Value);
			return CompactJson(Wrapper);
		}

		bool ReadOptionalBool(
			const TSharedPtr<FJsonObject>& Params,
			const TCHAR* Name,
			bool Default,
			bool& OutValue,
			FString& OutError)
		{
			OutValue = Default;
			if (!Params.IsValid() || !Params->HasField(Name))
			{
				return true;
			}
			if (!Params->TryGetBoolField(Name, OutValue))
			{
				OutError = FString::Printf(TEXT("%s must be a boolean"), Name);
				return false;
			}
			return true;
		}

		FCortexCommandResult MakeErrorWithDetails(
			const FString& Code,
			const FString& Message,
			TSharedPtr<FJsonObject> Details = nullptr)
		{
			return FCortexCommandRouter::Error(Code, Message, Details);
		}

		FCortexCommandResult MakeCandidatesError(
			const FString& Code,
			const FString& Message,
			const TArray<FString>& Candidates)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			TArray<TSharedPtr<FJsonValue>> Values;
			const int32 Max = FMath::Min(50, Candidates.Num());
			for (int32 Index = 0; Index < Max; ++Index)
			{
				Values.Add(MakeShared<FJsonValueString>(Candidates[Index]));
			}
			Details->SetArrayField(TEXT("candidates"), Values);
			return MakeErrorWithDetails(Code, Message, Details);
		}

		bool ResolveNodeClass(
			UEdGraph* Graph,
			const FString& ClassToken,
			UClass*& OutClass,
			FCortexCommandResult& OutError)
		{
			OutClass = nullptr;
			TArray<UClass*> Derived;
			GetDerivedClasses(UCustomizableObjectNode::StaticClass(), Derived, true);

			TArray<UClass*> Matches;
			TArray<FString> CandidateNames;
			for (UClass* Class : Derived)
			{
				if (!IsInstantiableNodeClass(Class, Graph))
				{
					continue;
				}
				const FString ShortName = Class->GetName();
				const FString FullName = Class->GetPathName();
				if (ShortName == ClassToken || FullName == ClassToken)
				{
					Matches.AddUnique(Class);
				}
				else if (ShortName.Contains(ClassToken, ESearchCase::IgnoreCase)
					|| FullName.Contains(ClassToken, ESearchCase::IgnoreCase))
				{
					CandidateNames.AddUnique(FullName);
				}
			}

			if (Matches.Num() == 0)
			{
				OutError = MakeCandidatesError(
					CortexErrorCodes::ClassNotFound,
					FString::Printf(TEXT("CustomizableObject node class '%s' was not found"), *ClassToken),
					CandidateNames);
				return false;
			}
			if (Matches.Num() > 1)
			{
				TArray<FString> Paths;
				for (UClass* Match : Matches)
				{
					Paths.Add(Match->GetPathName());
				}
				OutError = MakeCandidatesError(
					CortexErrorCodes::AmbiguousClass,
					FString::Printf(TEXT("Node class '%s' is ambiguous"), *ClassToken),
					Paths);
				return false;
			}

			OutClass = Matches[0];
			return true;
		}

		UEdGraphNode* CreateTransientTemplate(UClass* NodeClass, bool& bOutRequiresConfiguration, FString& OutReason)
		{
			bOutRequiresConfiguration = false;
			OutReason.Reset();
			UCustomizableObjectNode* Template = NewObject<UCustomizableObjectNode>(GetTransientPackage(), NodeClass);
			if (Template == nullptr)
			{
				OutReason = TEXT("Could not construct a node template");
				return nullptr;
			}
			ConstructNodeTemplate(Template, bOutRequiresConfiguration, OutReason);
			return Template;
		}

		/** Template for a menu entry of list_node_types: a transient copy of the editor's configured template. */
		UEdGraphNode* CreateMenuTemplate(
			UEdGraph* Graph,
			const FString& NodeType,
			UClass*& OutClass,
			bool& bOutRequiresConfiguration,
			FString& OutReason,
			FCortexCommandResult& OutError)
		{
			bOutRequiresConfiguration = false;
			OutClass = nullptr;
			TArray<FMenuNodeType> Menu;
			FString ErrorCode;
			FString Error;
			if (!EnumerateMenuNodeTypes(Graph, Menu, ErrorCode, Error))
			{
				OutError = FCortexCommandRouter::Error(ErrorCode, Error);
				return nullptr;
			}
			const FMenuNodeType* Match = Menu.FindByPredicate([&NodeType](const FMenuNodeType& Entry)
			{
				return Entry.NodeType == NodeType;
			});
			if (Match == nullptr)
			{
				TArray<FString> Candidates;
				for (const FMenuNodeType& Entry : Menu)
				{
					if (Entry.NodeType.Contains(NodeType, ESearchCase::IgnoreCase))
					{
						Candidates.Add(Entry.NodeType);
					}
				}
				OutError = MakeCandidatesError(
					CortexErrorCodes::ClassNotFound,
					FString::Printf(TEXT("node_type '%s' is not offered for this graph; use list_node_types"), *NodeType),
					Candidates);
				return nullptr;
			}
			OutClass = Match->Template->GetClass();
			UCustomizableObjectNode* Copy = DuplicateObject<UCustomizableObjectNode>(Match->Template, GetTransientPackage());
			if (Copy == nullptr)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Could not copy the node template"));
				return nullptr;
			}
			ConstructNodeTemplate(Copy, bOutRequiresConfiguration, OutReason);
			return Copy;
		}

		/** Menu ids that configure the given class, offered as hints when the plain class needs configuration. */
		TSharedPtr<FJsonObject> MakeConfiguredTypeHints(UEdGraph* Graph, const UClass* NodeClass)
		{
			TArray<FMenuNodeType> Menu;
			FString ErrorCode;
			FString Error;
			if (!EnumerateMenuNodeTypes(Graph, Menu, ErrorCode, Error))
			{
				return nullptr;
			}
			TArray<TSharedPtr<FJsonValue>> Hints;
			for (const FMenuNodeType& Entry : Menu)
			{
				if (Entry.Template->GetClass() == NodeClass)
				{
					Hints.Add(MakeShared<FJsonValueString>(Entry.NodeType));
				}
			}
			if (Hints.Num() == 0)
			{
				return nullptr;
			}
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetArrayField(TEXT("node_types"), Hints);
			return Details;
		}

		UEdGraphNode* CreateNodeInGraph(
			UEdGraph* Graph,
			UEdGraphNode* Template,
			const FVector2D& Position)
		{
			UEdGraphNode* Result = DuplicateObject<UEdGraphNode>(Template, Graph);
			if (Result == nullptr)
			{
				return nullptr;
			}
			Result->SetFlags(RF_Transactional);
			Graph->AddNode(Result, true, false);
			Result->CreateNewGuid();
			Result->PostPlacedNewNode();
			if (UCustomizableObjectNode* Typed = Cast<UCustomizableObjectNode>(Result))
			{
				Typed->BeginConstruct();
				Typed->PostBackwardsCompatibleFixup();
			}
			Result->ReconstructNode();
			Result->NodePosX = FMath::RoundToInt(Position.X);
			Result->NodePosY = FMath::RoundToInt(Position.Y);
			return Result;
		}

		TArray<UEdGraphNode*> GetNodeGroupChildren(UEdGraphNode* GroupNode)
		{
			TArray<UEdGraphNode*> Children;
			UEdGraphPin* ObjectsPin = FindRawPinByName(GroupNode, TEXT("Objects"));
			if (ObjectsPin != nullptr)
			{
				for (UEdGraphPin* Linked : ObjectsPin->LinkedTo)
				{
					if (Linked != nullptr && Linked->GetOwningNode() != nullptr)
					{
						Children.AddUnique(Linked->GetOwningNode());
					}
				}
			}
			return Children;
		}

		struct FPinRemapCapture
		{
			TMap<UEdGraphPin*, UEdGraphPin*> Pairs;
			struct FBinding
			{
				TWeakObjectPtr<UCustomizableObjectNode> Node;
				FDelegateHandle Handle;
			};
			TArray<FBinding> Bindings;

			explicit FPinRemapCapture(UEdGraph* Graph)
			{
				if (Graph == nullptr)
				{
					return;
				}
				for (UEdGraphNode* Node : Graph->Nodes)
				{
					UCustomizableObjectNode* CustomNode = Cast<UCustomizableObjectNode>(Node);
					if (CustomNode == nullptr)
					{
						continue;
					}
					FDelegateHandle Handle = CustomNode->RemapPinsDelegate.AddLambda(
						[this](const TMap<UEdGraphPin*, UEdGraphPin*>& Map)
						{
							for (const TPair<UEdGraphPin*, UEdGraphPin*>& Pair : Map)
							{
								Pairs.Add(Pair.Key, Pair.Value);
							}
						});
					Bindings.Add({ TWeakObjectPtr<UCustomizableObjectNode>(CustomNode), Handle });
				}
			}

			~FPinRemapCapture()
			{
				for (const FBinding& Binding : Bindings)
				{
					if (UCustomizableObjectNode* Node = Binding.Node.Get())
					{
						Node->RemapPinsDelegate.Remove(Binding.Handle);
					}
				}
			}

			UEdGraphPin* Map(UEdGraphPin* Pin) const
			{
				UEdGraphPin* Current = Pin;
				for (int32 Depth = 0; Depth < 16; ++Depth)
				{
					UEdGraphPin* const* Found = Pairs.Find(Current);
					if (Found == nullptr || *Found == nullptr || *Found == Current)
					{
						return Current;
					}
					Current = *Found;
				}
				return Current;
			}
		};

		bool IsPinInNode(UEdGraphPin* Pin)
		{
			if (Pin == nullptr || Pin->GetOwningNode() == nullptr)
			{
				return false;
			}
			return Pin->GetOwningNode()->Pins.Contains(Pin);
		}

		TSharedPtr<FJsonObject> MakeBrokenLinksList(const TArray<TPair<FString, FString>>& Links)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			TArray<TSharedPtr<FJsonValue>> Values;
			for (const TPair<FString, FString>& Link : Links)
			{
				TSharedPtr<FJsonObject> LinkObj = MakeShared<FJsonObject>();
				LinkObj->SetStringField(TEXT("from"), Link.Key);
				LinkObj->SetStringField(TEXT("to"), Link.Value);
				Values.Add(MakeShared<FJsonValueObject>(LinkObj));
			}
			Details->SetArrayField(TEXT("broken_links"), Values);
			return Details;
		}

		struct FPreexistingPinLink
		{
			UEdGraphPin* FromPin = nullptr;
			UEdGraphPin* ToPin = nullptr;
			FString FromAddress;
			FString ToAddress;
		};

		void CollectLinksOnPin(
			UEdGraphPin* Pin,
			bool bPinIsInput,
			TArray<FPreexistingPinLink>& OutLinks)
		{
			if (Pin == nullptr)
			{
				return;
			}
			for (UEdGraphPin* Partner : Pin->LinkedTo)
			{
				if (Partner == nullptr)
				{
					continue;
				}
				UEdGraphPin* FromPin = bPinIsInput ? Partner : Pin;
				UEdGraphPin* ToPin = bPinIsInput ? Pin : Partner;
				FPreexistingPinLink Link;
				Link.FromPin = FromPin;
				Link.ToPin = ToPin;
				Link.FromAddress = MakePinAddress(FromPin->GetOwningNode(), FromPin);
				Link.ToAddress = MakePinAddress(ToPin->GetOwningNode(), ToPin);
				OutLinks.Add(MoveTemp(Link));
			}
		}

		TArray<TPair<FString, FString>> ToLinkPairs(const TArray<FPreexistingPinLink>& Links)
		{
			TArray<TPair<FString, FString>> Pairs;
			Pairs.Reserve(Links.Num());
			for (const FPreexistingPinLink& Link : Links)
			{
				Pairs.Emplace(Link.FromAddress, Link.ToAddress);
			}
			return Pairs;
		}

		bool GetNamePin(UEdGraphNode* Node, UEdGraphPin*& OutPin)
		{
			OutPin = nullptr;
			if (Node == nullptr)
			{
				return false;
			}
			for (UEdGraphPin* Pin : Node->Pins)
			{
				if (Pin != nullptr && Pin->PinName == FName(TEXT("Name")))
				{
					OutPin = Pin;
					return true;
				}
			}
			return false;
		}

		bool GetReflectedStringPropertyValue(const UObject* Object, const TCHAR* Name, FString& OutValue)
		{
			if (Object == nullptr)
			{
				return false;
			}
			if (const FStrProperty* Property = FindFProperty<FStrProperty>(Object->GetClass(), Name))
			{
				OutValue = Property->GetPropertyValue_InContainer(Object);
				return true;
			}
			return false;
		}

		bool SetReflectedStringPropertyValue(UObject* Object, const TCHAR* Name, const FString& Value)
		{
			if (Object == nullptr)
			{
				return false;
			}
			if (FStrProperty* Property = FindFProperty<FStrProperty>(Object->GetClass(), Name))
			{
				Property->SetPropertyValue_InContainer(Object, Value);
				return true;
			}
			return false;
		}

		void CollectReachedRootNodes(
			UEdGraphNode* GroupNode,
			TArray<UEdGraphNode*>& OutRootNodes,
			bool& bOutCrossAsset)
		{
			bOutCrossAsset = false;
			if (GroupNode == nullptr)
			{
				return;
			}
			UEdGraphPin* GroupOutputPin = FindRawPinByName(GroupNode, TEXT("Group"));
			if (GroupOutputPin == nullptr)
			{
				for (UEdGraphPin* Pin : GroupNode->Pins)
				{
					if (Pin != nullptr && Pin->Direction == EGPD_Output && Pin->PinType.PinCategory == UEdGraphSchema_CustomizableObject::PC_Object)
					{
						GroupOutputPin = Pin;
						break;
					}
				}
			}
			if (GroupOutputPin == nullptr)
			{
				return;
			}

			TSet<UEdGraphNode*> VisitedNodes;
			TArray<UEdGraphNode*> Queue;
			for (UEdGraphPin* Linked : GroupOutputPin->LinkedTo)
			{
				if (Linked != nullptr && Linked->GetOwningNode() != nullptr)
				{
					Queue.AddUnique(Linked->GetOwningNode());
				}
			}

			while (Queue.Num() > 0)
			{
				UEdGraphNode* Current = Queue.Pop(EAllowShrinking::No);
				if (Current == nullptr || VisitedNodes.Contains(Current))
				{
					continue;
				}
				VisitedNodes.Add(Current);

				if (const FProperty* StatesProperty = FindFProperty<FArrayProperty>(Current->GetClass(), TEXT("States")))
				{
					(void)StatesProperty;
					const FObjectProperty* ParentProperty = FindFProperty<FObjectProperty>(Current->GetClass(), TEXT("ParentObject"));
					if (ParentProperty != nullptr)
					{
						UObject* ParentObject = ParentProperty->GetObjectPropertyValue_InContainer(Current);
						if (ParentObject != nullptr)
						{
							bOutCrossAsset = true;
							return;
						}
					}
					if (Current->GetOuter() != nullptr && Current->GetOuter()->GetOuter() != GroupNode->GetOuter()->GetOuter())
					{
						bOutCrossAsset = true;
						return;
					}
					OutRootNodes.AddUnique(Current);
					continue;
				}

				for (UEdGraphPin* Pin : Current->Pins)
				{
					if (Pin == nullptr)
					{
						continue;
					}
					for (UEdGraphPin* Linked : Pin->LinkedTo)
					{
						if (Linked != nullptr && Linked->GetOwningNode() != nullptr)
						{
							Queue.AddUnique(Linked->GetOwningNode());
						}
					}
				}
			}
		}
	}

#if WITH_DEV_AUTOMATION_TESTS
	ECortexCOFaultPoint GFaultPoint = ECortexCOFaultPoint::None;

	void SetGraphAuthorFaultPointForTest(ECortexCOFaultPoint Point)
	{
		GFaultPoint = Point;
	}
#endif

	FCortexCommandResult AddNode(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		FString ClassToken;
		FString NodeTypeToken;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path is required"));
		}
		const bool bHasClass = Params->HasField(TEXT("class"));
		const bool bHasNodeType = Params->HasField(TEXT("node_type"));
		if (bHasClass == bHasNodeType)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("exactly one of class or node_type is required"));
		}
		if (bHasClass && (!Params->TryGetStringField(TEXT("class"), ClassToken) || ClassToken.IsEmpty()))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("class must be a non-empty string"));
		}
		if (bHasNodeType && (!Params->TryGetStringField(TEXT("node_type"), NodeTypeToken) || NodeTypeToken.IsEmpty()))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("node_type must be a non-empty string"));
		}

		UCustomizableObject* Object = nullptr;
		FString ErrorCode;
		FString Error;
		if (!LoadCustomizableObject(AssetPath, Object, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}
		UEdGraph* Graph = GetSourceGraph(Object);
		if (Graph == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::GraphNotFound, TEXT("CustomizableObject has no graph"));
		}

		TSharedPtr<FJsonObject> CurrentFingerprint;
		TSharedPtr<FJsonObject> FingerprintDetails;
		if (!VerifyGraphFingerprint(Object, Params, CurrentFingerprint, ErrorCode, Error, FingerprintDetails))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error, FingerprintDetails);
		}

		bool bDryRun = false;
		bool bSave = false;
		if (!ReadOptionalBool(Params, TEXT("dry_run"), false, bDryRun, Error)
			|| !ReadOptionalBool(Params, TEXT("save"), false, bSave, Error))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Error);
		}

		FString GroupName;
		const bool bHasGroup = Params->TryGetStringField(TEXT("group"), GroupName) && !GroupName.IsEmpty();
		UEdGraphNode* GroupNode = nullptr;
		if (bHasGroup)
		{
			TArray<FString> Candidates;
			FString NodeErrorCode;
			FString NodeError;
			GroupNode = FindNodeByName(Graph, GroupName, NodeErrorCode, NodeError, &Candidates);
			if (GroupNode == nullptr)
			{
				return MakeCandidatesError(NodeErrorCode, NodeError, Candidates);
			}
			if (!IsObjectGroupNode(GroupNode))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("group must name an Object Group node; '%s' is not one"), *GroupName));
			}
			UEdGraphPin* NamePin = nullptr;
			if (GetNamePin(GroupNode, NamePin) && NamePin != nullptr && NamePin->LinkedTo.Num() > 0)
			{
				return FCortexCommandRouter::Error(
					CortexCustomizableObjectErrorCodes::NameDrivenByPin,
					TEXT("The Object Group's Name pin is driven by a linked StaticString node"));
			}
		}

		FVector2D Position(0.0, 0.0);
		if (const TArray<TSharedPtr<FJsonValue>>* PositionArray = nullptr;
			Params->TryGetArrayField(TEXT("position"), PositionArray) && PositionArray != nullptr)
		{
			if (PositionArray->Num() != 2
				|| !(*PositionArray)[0].IsValid() || !(*PositionArray)[1].IsValid()
				|| (*PositionArray)[0]->Type != EJson::Number || (*PositionArray)[1]->Type != EJson::Number)
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("position must be [x, y] numbers"));
			}
			double X = 0.0;
			double Y = 0.0;
			(*PositionArray)[0]->TryGetNumber(X);
			(*PositionArray)[1]->TryGetNumber(Y);
			Position = FVector2D(X, Y);
		}
		else
		{
			float MinX = 0.0f;
			bool bHasNodes = false;
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node != nullptr)
				{
					if (!bHasNodes || Node->NodePosX < MinX)
					{
						MinX = Node->NodePosX;
						bHasNodes = true;
					}
				}
			}
			Position = FVector2D((bHasNodes ? MinX : 0.0f) - 400.0f, 0.0f);
		}

		UClass* NodeClass = nullptr;
		bool bRequiresConfiguration = false;
		FString TemplateReason;
		UEdGraphNode* Template = nullptr;
		if (bHasNodeType)
		{
			FCortexCommandResult TypeError;
			Template = CreateMenuTemplate(Graph, NodeTypeToken, NodeClass, bRequiresConfiguration, TemplateReason, TypeError);
			if (Template == nullptr)
			{
				return TypeError;
			}
		}
		else
		{
			FCortexCommandResult ClassError;
			if (!ResolveNodeClass(Graph, ClassToken, NodeClass, ClassError))
			{
				return ClassError;
			}
			Template = CreateTransientTemplate(NodeClass, bRequiresConfiguration, TemplateReason);
			if (Template == nullptr)
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TemplateReason);
			}
		}
		if (bRequiresConfiguration)
		{
			Template->MarkAsGarbage();
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::ClassRequiresConfiguration,
				TemplateReason,
				bHasNodeType ? nullptr : MakeConfiguredTypeHints(Graph, NodeClass));
		}

		if (const FBoolProperty* IsBaseProperty = FindFProperty<FBoolProperty>(NodeClass, TEXT("bIsBase")))
		{
			if (IsBaseProperty->GetPropertyValue_InContainer(Template) && FindBaseObjectNode(Object) != nullptr)
			{
				Template->MarkAsGarbage();
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					TEXT("The graph already has a base Object node; add CustomizableObjectNodeObjectChild for a child object"));
			}
		}

		TArray<FExposedPin> TemplatePins;
		BuildExposedPins(Template, TemplatePins);
		UEdGraphPin* TemplateOutput = nullptr;
		int32 OutputCount = 0;
		for (const FExposedPin& Entry : TemplatePins)
		{
			if (Entry.Pin != nullptr && Entry.Pin->Direction == EGPD_Output
				&& Entry.Pin->PinType.PinCategory == UEdGraphSchema_CustomizableObject::PC_Object)
			{
				TemplateOutput = Entry.Pin;
				++OutputCount;
			}
		}

		if (bHasGroup && OutputCount != 1)
		{
			Template->MarkAsGarbage();
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("The new node must have exactly one output pin of category object to be linked into a group"));
		}

		if (bDryRun)
		{
			TSharedPtr<FJsonObject> NodeJson = BuildNodeJson(Graph, Template, false, true, 0, 200);
			if (NodeJson.IsValid())
			{
				NodeJson->SetStringField(TEXT("class"), GetNodeClassShortName(Template));
			}
			Template->MarkAsGarbage();

			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetBoolField(TEXT("dry_run"), true);
			Data->SetNumberField(TEXT("changed"), 0);
			if (NodeJson.IsValid())
			{
				Data->SetObjectField(TEXT("node"), NodeJson);
			}
			if (bHasGroup)
			{
				Data->SetStringField(TEXT("grouped_into"), FString::Printf(TEXT("%s.Objects"), *GroupNode->GetName()));
			}
			Data->SetObjectField(TEXT("fingerprint"), CurrentFingerprint);
			return FCortexCommandRouter::Success(Data);
		}

		FCortexCOTransaction Transaction(TEXT("Cortex: Add CustomizableObject Node"), { Object });
		Graph->Modify();

		UEdGraphNode* NewNode = CreateNodeInGraph(Graph, Template, Position);
		Template->MarkAsGarbage();
		if (NewNode == nullptr)
		{
			Transaction.Rollback();
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Failed to create the node"));
		}

		TArray<FExposedPin> NewPins;
		BuildExposedPins(NewNode, NewPins);
		UEdGraphPin* NewOutputPin = nullptr;
		int32 NewOutputCount = 0;
		for (const FExposedPin& Entry : NewPins)
		{
			if (Entry.Pin != nullptr && Entry.Pin->Direction == EGPD_Output
				&& Entry.Pin->PinType.PinCategory == UEdGraphSchema_CustomizableObject::PC_Object)
			{
				NewOutputPin = Entry.Pin;
				++NewOutputCount;
			}
		}

		TSharedPtr<FJsonObject> BrokenLinksDetails;
		if (bHasGroup)
		{
			if (NewOutputCount != 1)
			{
				Transaction.Rollback();
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					TEXT("The new node must have exactly one output pin of category object to be linked into a group"));
			}
			GroupNode->Modify();
			UEdGraphPin* GroupObjectsPin = FindRawPinByName(GroupNode, TEXT("Objects"));
			const UEdGraphSchema* Schema = Graph->GetSchema();
			if (GroupObjectsPin == nullptr || Schema == nullptr)
			{
				Transaction.Rollback();
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Object Group has no Objects pin"));
			}
			const FPinConnectionResponse Response = Schema->CanCreateConnection(NewOutputPin, GroupObjectsPin);
			if (Response.Response == CONNECT_RESPONSE_DISALLOW)
			{
				Transaction.Rollback();
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidConnection, Response.Message.ToString());
			}
			if (Response.Response != CONNECT_RESPONSE_MAKE)
			{
				Transaction.Rollback();
				return FCortexCommandRouter::Error(
					CortexCustomizableObjectErrorCodes::LinkWouldReplace,
					TEXT("Linking into the group would replace an existing link"));
			}
			if (!Schema->TryCreateConnection(NewOutputPin, GroupObjectsPin))
			{
				Transaction.Rollback();
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidConnection, TEXT("Failed to link the node into the group"));
			}
		}

#if WITH_DEV_AUTOMATION_TESTS
		if (GFaultPoint == ECortexCOFaultPoint::AfterAddNode)
		{
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("Injected add_node fault after mutation"), Details);
		}
#endif

		if (bSave)
		{
			FString SaveError;
			if (!SaveAssetPackage(Object, SaveError))
			{
				const bool bRolledBack = Transaction.Rollback();
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
				return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError, Details);
			}
		}

		Graph->NotifyGraphChanged();
		NotifyModified(Object);
		Transaction.Commit();

		TSharedPtr<FJsonObject> NodeJson = BuildNodeJson(Graph, NewNode, false, true, 0, 100);
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetBoolField(TEXT("dry_run"), false);
		Data->SetNumberField(TEXT("changed"), 1);
		if (NodeJson.IsValid())
		{
			Data->SetObjectField(TEXT("node"), NodeJson);
		}
		if (bHasGroup)
		{
			Data->SetStringField(TEXT("grouped_into"), FString::Printf(TEXT("%s.Objects"), *GroupNode->GetName()));
		}
		if (bSave)
		{
			TArray<TSharedPtr<FJsonValue>> Saved;
			Saved.Add(MakeShared<FJsonValueString>(Object->GetOutermost()->GetName()));
			Data->SetArrayField(TEXT("saved_packages"), Saved);
		}
		Data->SetObjectField(TEXT("fingerprint"), BuildGraphFingerprint(Object));
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult Link(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		FString FromAddress;
		FString ToAddress;
		if (!Params.IsValid()
			|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty()
			|| !Params->TryGetStringField(TEXT("from"), FromAddress) || FromAddress.IsEmpty()
			|| !Params->TryGetStringField(TEXT("to"), ToAddress) || ToAddress.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path, from and to are required"));
		}

		UCustomizableObject* Object = nullptr;
		FString ErrorCode;
		FString Error;
		if (!LoadCustomizableObject(AssetPath, Object, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}
		UEdGraph* Graph = GetSourceGraph(Object);
		if (Graph == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::GraphNotFound, TEXT("CustomizableObject has no graph"));
		}

		TSharedPtr<FJsonObject> CurrentFingerprint;
		TSharedPtr<FJsonObject> FingerprintDetails;
		if (!VerifyGraphFingerprint(Object, Params, CurrentFingerprint, ErrorCode, Error, FingerprintDetails))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error, FingerprintDetails);
		}

		bool bReplaceExisting = false;
		bool bDryRun = false;
		bool bSave = false;
		if (!ReadOptionalBool(Params, TEXT("replace_existing"), false, bReplaceExisting, Error)
			|| !ReadOptionalBool(Params, TEXT("dry_run"), false, bDryRun, Error)
			|| !ReadOptionalBool(Params, TEXT("save"), false, bSave, Error))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Error);
		}

		TArray<FString> AvailablePins;
		FResolvedPin FromPin;
		FResolvedPin ToPin;
		if (!ResolvePinAddress(Graph, FromAddress, FromPin, ErrorCode, Error, &AvailablePins))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("address"), FromAddress);
			if (AvailablePins.Num() > 0)
			{
				TArray<TSharedPtr<FJsonValue>> Values;
				for (const FString& Name : AvailablePins)
				{
					Values.Add(MakeShared<FJsonValueString>(Name));
				}
				Details->SetArrayField(TEXT("available_pins"), Values);
			}
			return FCortexCommandRouter::Error(ErrorCode, Error, Details);
		}
		AvailablePins.Reset();
		if (!ResolvePinAddress(Graph, ToAddress, ToPin, ErrorCode, Error, &AvailablePins))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("address"), ToAddress);
			if (AvailablePins.Num() > 0)
			{
				TArray<TSharedPtr<FJsonValue>> Values;
				for (const FString& Name : AvailablePins)
				{
					Values.Add(MakeShared<FJsonValueString>(Name));
				}
				Details->SetArrayField(TEXT("available_pins"), Values);
			}
			return FCortexCommandRouter::Error(ErrorCode, Error, Details);
		}

		if (FromPin.Pin->Direction != EGPD_Output || ToPin.Pin->Direction != EGPD_Input)
		{
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::PinDirection,
				TEXT("from must be an output pin and to must be an input pin"));
		}

		if (FromPin.Pin->bHidden || FromPin.Pin->bOrphanedPin || FromPin.Pin->bNotConnectable
			|| ToPin.Pin->bHidden || ToPin.Pin->bOrphanedPin || ToPin.Pin->bNotConnectable)
		{
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::PinNotConnectable,
				TEXT("Hidden, orphaned or non-connectable pins cannot be linked"));
		}

		if (FromPin.Pin->LinkedTo.Contains(ToPin.Pin))
		{
			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("from"), FromAddress);
			Data->SetStringField(TEXT("to"), ToAddress);
			Data->SetNumberField(TEXT("changed"), 0);
			Data->SetArrayField(TEXT("broken_links"), {});
			Data->SetBoolField(TEXT("dry_run"), bDryRun);
			Data->SetObjectField(TEXT("fingerprint"), CurrentFingerprint);
			return FCortexCommandRouter::Success(Data);
		}

		const UEdGraphSchema* Schema = Graph->GetSchema();
		if (Schema == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Graph has no schema"));
		}
		const FPinConnectionResponse Response = Schema->CanCreateConnection(FromPin.Pin, ToPin.Pin);
		if (Response.Response == CONNECT_RESPONSE_DISALLOW)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidConnection, Response.Message.ToString());
		}

		const bool bBreaksOthers = Response.Response == CONNECT_RESPONSE_BREAK_OTHERS_A
			|| Response.Response == CONNECT_RESPONSE_BREAK_OTHERS_B
			|| Response.Response == CONNECT_RESPONSE_BREAK_OTHERS_AB;
		const bool bBreaksOutputSide = Response.Response == CONNECT_RESPONSE_BREAK_OTHERS_A
			|| Response.Response == CONNECT_RESPONSE_BREAK_OTHERS_AB;
		const bool bBreaksInputSide = Response.Response == CONNECT_RESPONSE_BREAK_OTHERS_B
			|| Response.Response == CONNECT_RESPONSE_BREAK_OTHERS_AB;

		TArray<FPreexistingPinLink> OutputLinks;
		TArray<FPreexistingPinLink> InputLinks;
		CollectLinksOnPin(FromPin.Pin, false, OutputLinks);
		CollectLinksOnPin(ToPin.Pin, true, InputLinks);
		TArray<FPreexistingPinLink> AllPreexistingLinks = OutputLinks;
		AllPreexistingLinks.Append(InputLinks);
		TArray<FPreexistingPinLink> PredictedBrokenLinks;
		if (bBreaksOutputSide)
		{
			PredictedBrokenLinks.Append(OutputLinks);
		}
		if (bBreaksInputSide)
		{
			PredictedBrokenLinks.Append(InputLinks);
		}

		if (bBreaksOthers && !bReplaceExisting)
		{
			TSharedPtr<FJsonObject> Details = MakeBrokenLinksList(ToLinkPairs(PredictedBrokenLinks));
			Details->SetObjectField(TEXT("current_fingerprint"), CurrentFingerprint);
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::LinkWouldReplace,
				TEXT("Linking would break existing links; pass replace_existing=true to allow it"),
				Details);
		}

		if (bDryRun)
		{
			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("from"), FromAddress);
			Data->SetStringField(TEXT("to"), ToAddress);
			Data->SetNumberField(TEXT("changed"), 1);
			TArray<TSharedPtr<FJsonValue>> BrokenValues;
			for (const TPair<FString, FString>& LinkPair : ToLinkPairs(PredictedBrokenLinks))
			{
				TSharedPtr<FJsonObject> LinkObj = MakeShared<FJsonObject>();
				LinkObj->SetStringField(TEXT("from"), LinkPair.Key);
				LinkObj->SetStringField(TEXT("to"), LinkPair.Value);
				BrokenValues.Add(MakeShared<FJsonValueObject>(LinkObj));
			}
			Data->SetArrayField(TEXT("broken_links"), BrokenValues);
			Data->SetBoolField(TEXT("dry_run"), true);
			Data->SetObjectField(TEXT("fingerprint"), CurrentFingerprint);
			return FCortexCommandRouter::Success(Data);
		}

		FCortexCOTransaction Transaction(TEXT("Cortex: Link CustomizableObject Pins"), { Object });
		Graph->SetFlags(RF_Transactional);
		Graph->Modify();
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node != nullptr)
			{
				Node->SetFlags(RF_Transactional);
				Node->Modify();
			}
		}

		FPinRemapCapture RemapCapture(Graph);
		const bool bConnected = Schema->TryCreateConnection(FromPin.Pin, ToPin.Pin);
		UEdGraphPin* MappedFrom = RemapCapture.Map(FromPin.Pin);
		UEdGraphPin* MappedTo = RemapCapture.Map(ToPin.Pin);
		const bool bEndpointsValid = IsPinInNode(MappedFrom) && IsPinInNode(MappedTo);
		const bool bVerified = bConnected && bEndpointsValid
			&& MappedFrom->LinkedTo.Contains(MappedTo) && MappedTo->LinkedTo.Contains(MappedFrom);

#if WITH_DEV_AUTOMATION_TESTS
		if (GFaultPoint == ECortexCOFaultPoint::AfterLink)
		{
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("Injected link fault after mutation"), Details);
		}
#endif

		if (!bVerified)
		{
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(
				bConnected ? CortexErrorCodes::ReadbackMismatch : CortexErrorCodes::InvalidConnection,
				bConnected ? TEXT("Link readback failed after mutation") : TEXT("Failed to create the connection"),
				Details);
		}

		if (bSave)
		{
			FString SaveError;
			if (!SaveAssetPackage(Object, SaveError))
			{
				const bool bRolledBack = Transaction.Rollback();
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
				return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError, Details);
			}
		}

		Graph->NotifyGraphChanged();
		NotifyModified(Object);
		Transaction.Commit();

		TArray<TPair<FString, FString>> BrokenLinks;
		for (const FPreexistingPinLink& Link : AllPreexistingLinks)
		{
			UEdGraphPin* MappedFromLinkPin = RemapCapture.Map(Link.FromPin);
			UEdGraphPin* MappedToLinkPin = RemapCapture.Map(Link.ToPin);
			const bool bStillLinked = IsPinInNode(MappedFromLinkPin) && IsPinInNode(MappedToLinkPin)
				&& MappedFromLinkPin->LinkedTo.Contains(MappedToLinkPin)
				&& MappedToLinkPin->LinkedTo.Contains(MappedFromLinkPin);
			if (!bStillLinked)
			{
				BrokenLinks.Emplace(Link.FromAddress, Link.ToAddress);
			}
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("from"), MakePinAddress(MappedFrom->GetOwningNode(), MappedFrom));
		Data->SetStringField(TEXT("to"), MakePinAddress(MappedTo->GetOwningNode(), MappedTo));
		Data->SetNumberField(TEXT("changed"), 1);
		TArray<TSharedPtr<FJsonValue>> BrokenValues;
		for (const TPair<FString, FString>& LinkPair : BrokenLinks)
		{
			TSharedPtr<FJsonObject> LinkObj = MakeShared<FJsonObject>();
			LinkObj->SetStringField(TEXT("from"), LinkPair.Key);
			LinkObj->SetStringField(TEXT("to"), LinkPair.Value);
			BrokenValues.Add(MakeShared<FJsonValueObject>(LinkObj));
		}
		Data->SetArrayField(TEXT("broken_links"), BrokenValues);
		Data->SetBoolField(TEXT("dry_run"), false);
		if (bSave)
		{
			TArray<TSharedPtr<FJsonValue>> Saved;
			Saved.Add(MakeShared<FJsonValueString>(Object->GetOutermost()->GetName()));
			Data->SetArrayField(TEXT("saved_packages"), Saved);
		}
		Data->SetObjectField(TEXT("fingerprint"), BuildGraphFingerprint(Object));
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult SetNodeProps(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		FString NodeName;
		if (!Params.IsValid()
			|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty()
			|| !Params->TryGetStringField(TEXT("node"), NodeName) || NodeName.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path and node are required"));
		}

		UCustomizableObject* Object = nullptr;
		FString ErrorCode;
		FString Error;
		if (!LoadCustomizableObject(AssetPath, Object, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}
		UEdGraph* Graph = GetSourceGraph(Object);
		if (Graph == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::GraphNotFound, TEXT("CustomizableObject has no graph"));
		}

		TSharedPtr<FJsonObject> CurrentFingerprint;
		TSharedPtr<FJsonObject> FingerprintDetails;
		if (!VerifyGraphFingerprint(Object, Params, CurrentFingerprint, ErrorCode, Error, FingerprintDetails))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error, FingerprintDetails);
		}

		TArray<FString> Candidates;
		UEdGraphNode* Node = FindNodeByName(Graph, NodeName, ErrorCode, Error, &Candidates);
		if (Node == nullptr)
		{
			return MakeCandidatesError(ErrorCode, Error, Candidates);
		}

		const TSharedPtr<FJsonObject>* PropsObject = nullptr;
		const TSharedPtr<FJsonObject>* PinNamesObject = nullptr;
		Params->TryGetObjectField(TEXT("props"), PropsObject);
		Params->TryGetObjectField(TEXT("pin_names"), PinNamesObject);
		if ((PropsObject == nullptr || !PropsObject->IsValid() || (*PropsObject)->Values.Num() == 0)
			&& (PinNamesObject == nullptr || !PinNamesObject->IsValid() || (*PinNamesObject)->Values.Num() == 0))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("At least one of props or pin_names is required"));
		}

		bool bDryRun = false;
		bool bSave = false;
		if (!ReadOptionalBool(Params, TEXT("dry_run"), false, bDryRun, Error)
			|| !ReadOptionalBool(Params, TEXT("save"), false, bSave, Error))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Error);
		}

		struct FStagedProp
		{
			FString RequestedPath;
			FResolvedCOProperty Resolved;
			TSharedPtr<FJsonValue> JsonValue;
			TArray<uint8> Scratch;
			bool bScratchInitialized = false;
			TSharedPtr<FJsonValue> Readback;
			bool bAdjusted = false;
		};
		TArray<FStagedProp> StagedProps;
		struct FStagedPinName
		{
			UEdGraphPin* Pin = nullptr;
			FString ExposedName;
			FString NewName;
			FString FinalExposedName;
		};
		TArray<FStagedPinName> StagedPinNames;

		if (PropsObject != nullptr && PropsObject->IsValid())
		{
			if ((*PropsObject)->Values.Num() > 50)
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::LimitExceeded, TEXT("props is limited to 50 entries"));
			}
			for (const auto& Pair : (*PropsObject)->Values)
			{
				const FString Path = CortexEngineCompat::JsonKeyToString(Pair.Key);
				const TSharedPtr<FJsonValue>& JsonValue = Pair.Value;

				FResolvedCOProperty Resolved;
				FString Reason;
				const ECortexCOPathStatus Status = ResolveNodePropertyPath(Node, Path, Resolved, Reason);
				if (Status != ECortexCOPathStatus::Ok)
				{
					const FString Code = Reason.Contains(TEXT("structural"))
						? CortexErrorCodes::PropertyNotEditable
						: (Status == ECortexCOPathStatus::Malformed ? CortexErrorCodes::InvalidPropertyPath : CortexErrorCodes::PropertyNotFound);
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					Details->SetStringField(TEXT("property_path"), Path);
					Details->SetStringField(TEXT("reason"), Reason);
					return FCortexCommandRouter::Error(Code, Reason, Details);
				}

				if (Resolved.RootProperty == nullptr || !IsEditableProperty(Resolved.RootProperty))
				{
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					Details->SetStringField(TEXT("property_path"), Path);
					return FCortexCommandRouter::Error(CortexErrorCodes::PropertyNotEditable, TEXT("Property is not editable"), Details);
				}
				for (const FProperty* ChainProp : Resolved.Chain)
				{
					if (!IsEditableProperty(ChainProp))
					{
						TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
						Details->SetStringField(TEXT("property_path"), Path);
						return FCortexCommandRouter::Error(CortexErrorCodes::PropertyNotEditable, TEXT("Property chain contains a non-editable member"), Details);
					}
				}
				if (!Node->CanEditChange(Resolved.RootProperty))
				{
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					Details->SetStringField(TEXT("property_path"), Path);
					return FCortexCommandRouter::Error(CortexErrorCodes::PropertyNotEditable, TEXT("Node refuses editing this property"), Details);
				}
				if (!IsSafePropertyType(Resolved.LeafProperty, Reason, true))
				{
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					Details->SetStringField(TEXT("property_path"), Path);
					Details->SetStringField(TEXT("reason"), Reason);
					return FCortexCommandRouter::Error(CortexErrorCodes::UnsupportedOperation, Reason, Details);
				}
				if (!ValidateJsonPropertyValue(Resolved.LeafProperty, JsonValue, ErrorCode, Error))
				{
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					Details->SetStringField(TEXT("property_path"), Path);
					return FCortexCommandRouter::Error(ErrorCode, Error, Details);
				}
				if (!CheckNumericClampMetadata(Resolved.LeafProperty, JsonValue, Error))
				{
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					Details->SetStringField(TEXT("property_path"), Path);
					return FCortexCommandRouter::Error(CortexErrorCodes::InvalidPropertyValue, Error, Details);
				}

				FStagedProp Staged;
				Staged.RequestedPath = Path;
				Staged.Resolved = Resolved;
				Staged.JsonValue = JsonValue;
				const int32 ValueSize = Resolved.LeafProperty->GetSize();
				Staged.Scratch.SetNumZeroed(ValueSize);
				Resolved.LeafProperty->InitializeValue(Staged.Scratch.GetData());
				Staged.bScratchInitialized = true;
				TArray<FString> Warnings;
				const bool bImported = FCortexSerializer::JsonToProperty(
					JsonValue, Resolved.LeafProperty, Staged.Scratch.GetData(), Node, Warnings);
				if (!bImported || Warnings.Num() > 0)
				{
					Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
					Staged.bScratchInitialized = false;
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					Details->SetStringField(TEXT("property_path"), Path);
					if (Warnings.Num() > 0)
					{
						TArray<TSharedPtr<FJsonValue>> WarningValues;
						for (const FString& Warning : Warnings)
						{
							WarningValues.Add(MakeShared<FJsonValueString>(Warning));
						}
						Details->SetArrayField(TEXT("warnings"), WarningValues);
					}
					return FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidPropertyValue,
						Warnings.Num() > 0 ? Warnings[0] : FString::Printf(TEXT("Invalid JSON value for property '%s'"), *Path),
						Details);
				}
				StagedProps.Add(MoveTemp(Staged));
			}
		}

		// Group rename canonical handling.
		const bool bIsGroupNode = IsObjectGroupNode(Node);
		FString GroupOldName;
		FString GroupNewName;
		bool bGroupNameChange = false;
		TArray<UEdGraphNode*> AffectedRootNodes;

		UEdGraphPin* GroupNamePin = nullptr;
		if (bIsGroupNode && GetNamePin(Node, GroupNamePin) && GroupNamePin != nullptr && GroupNamePin->LinkedTo.Num() > 0)
		{
			// Any name change on a StaticString-driven group is refused; check whether name is being changed.
			bool bWantsNameChange = false;
			if (PropsObject != nullptr && PropsObject->IsValid())
			{
				for (const auto& Pair : (*PropsObject)->Values)
				{
					const FString Path = CortexEngineCompat::JsonKeyToString(Pair.Key);
					if (Path == TEXT("GroupName"))
					{
						bWantsNameChange = true;
					}
				}
			}
			if (PinNamesObject != nullptr && PinNamesObject->IsValid())
			{
				for (const auto& Pair : (*PinNamesObject)->Values)
				{
					if (CortexEngineCompat::JsonKeyToString(Pair.Key) == TEXT("Name"))
					{
						bWantsNameChange = true;
					}
				}
			}
			if (bWantsNameChange)
			{
				for (FStagedProp& Staged : StagedProps)
				{
					if (Staged.bScratchInitialized)
					{
						Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
					}
				}
				return FCortexCommandRouter::Error(
					CortexCustomizableObjectErrorCodes::NameDrivenByPin,
					TEXT("The group's Name pin is driven by a linked StaticString node"));
			}
		}

		if (bIsGroupNode)
		{
			GroupOldName = GetNodeEditableName(Node);
			for (FStagedProp& Staged : StagedProps)
			{
				if (Staged.Resolved.RootProperty != nullptr && Staged.Resolved.RootProperty->GetName() == TEXT("GroupName"))
				{
					const TSharedPtr<FJsonValue> Value = FCortexSerializer::PropertyToJson(
						Staged.Resolved.LeafProperty, Staged.Scratch.GetData());
					FString NewName;
					if (Value.IsValid() && Value->TryGetString(NewName))
					{
						GroupNewName = NewName;
						bGroupNameChange = true;
					}
				}
			}
		}

		if (PinNamesObject != nullptr && PinNamesObject->IsValid())
		{
			if ((*PinNamesObject)->Values.Num() > 20)
			{
				for (FStagedProp& Staged : StagedProps)
				{
					if (Staged.bScratchInitialized)
					{
						Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
					}
				}
				return FCortexCommandRouter::Error(CortexErrorCodes::LimitExceeded, TEXT("pin_names is limited to 20 entries"));
			}
			for (const auto& Pair : (*PinNamesObject)->Values)
			{
				const FString PinKey = CortexEngineCompat::JsonKeyToString(Pair.Key);
				FString NewText;
				if (!Pair.Value.IsValid() || Pair.Value->Type != EJson::String || !Pair.Value->TryGetString(NewText))
				{
					for (FStagedProp& Staged : StagedProps)
					{
						if (Staged.bScratchInitialized)
						{
							Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
						}
					}
					return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, TEXT("pin_names values must be strings"));
				}
				UEdGraphPin* Pin = FindPinByExposedName(Node, PinKey, ErrorCode, Error);
				if (Pin == nullptr)
				{
					for (FStagedProp& Staged : StagedProps)
					{
						if (Staged.bScratchInitialized)
						{
							Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
						}
					}
					return FCortexCommandRouter::Error(ErrorCode, Error);
				}
				UCustomizableObjectNode* CustomNode = Cast<UCustomizableObjectNode>(Node);
				if (CustomNode == nullptr || !CustomNode->CanRenamePin(*Pin))
				{
					for (FStagedProp& Staged : StagedProps)
					{
						if (Staged.bScratchInitialized)
						{
							Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
						}
					}
					return FCortexCommandRouter::Error(
						CortexCustomizableObjectErrorCodes::PinNotRenameable,
						FString::Printf(TEXT("Pin '%s' is not renameable"), *PinKey));
				}
				if (NewText.Len() >= NAME_SIZE)
				{
					for (FStagedProp& Staged : StagedProps)
					{
						if (Staged.bScratchInitialized)
						{
							Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
						}
					}
					return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, TEXT("Pin name exceeds NAME_SIZE"));
				}
				if (Pin->PinName == FName(TEXT("Name")) && Pin->LinkedTo.Num() > 0)
				{
					for (FStagedProp& Staged : StagedProps)
					{
						if (Staged.bScratchInitialized)
						{
							Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
						}
					}
					return FCortexCommandRouter::Error(
						CortexCustomizableObjectErrorCodes::NameDrivenByPin,
						TEXT("Name pin is driven by a linked StaticString node"));
				}
				if (bIsGroupNode && Pin->PinName == FName(TEXT("Name")))
				{
					GroupNewName = NewText;
					bGroupNameChange = true;
				}
				else
				{
					StagedPinNames.Add({ Pin, PinKey, NewText, PinKey });
				}
			}
		}

		if (bGroupNameChange && !GroupNewName.Equals(GroupOldName))
		{
			bool bCrossAsset = false;
			CollectReachedRootNodes(Node, AffectedRootNodes, bCrossAsset);
			if (bCrossAsset)
			{
				for (FStagedProp& Staged : StagedProps)
				{
					if (Staged.bScratchInitialized)
					{
						Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
					}
				}
				return FCortexCommandRouter::Error(
					CortexCustomizableObjectErrorCodes::CrossAssetEdit,
					TEXT("Renaming this group would rewrite state references in another CustomizableObject asset"));
			}
		}

		if (bDryRun)
		{
			TArray<TSharedPtr<FJsonValue>> PropValues;
			for (FStagedProp& Staged : StagedProps)
			{
				TSharedPtr<FJsonObject> PropJson = MakeShared<FJsonObject>();
				PropJson->SetStringField(TEXT("path"), Staged.RequestedPath);
				const TSharedPtr<FJsonValue> Value = FCortexSerializer::PropertyToJson(
					Staged.Resolved.LeafProperty, Staged.Scratch.GetData());
				if (Value.IsValid())
				{
					PropJson->SetField(TEXT("value"), Value);
				}
				PropJson->SetBoolField(TEXT("adjusted"), false);
				PropValues.Add(MakeShared<FJsonValueObject>(PropJson));
				if (Staged.bScratchInitialized)
				{
					Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
				}
			}
			TArray<TSharedPtr<FJsonValue>> PinValues;
			for (const FStagedPinName& Entry : StagedPinNames)
			{
				TSharedPtr<FJsonObject> PinJson = MakeShared<FJsonObject>();
				PinJson->SetStringField(TEXT("pin"), Entry.ExposedName);
				PinJson->SetStringField(TEXT("editable_name"), Entry.NewName);
				PinValues.Add(MakeShared<FJsonValueObject>(PinJson));
			}
			if (bGroupNameChange)
			{
				TSharedPtr<FJsonObject> PinJson = MakeShared<FJsonObject>();
				PinJson->SetStringField(TEXT("pin"), TEXT("Name"));
				PinJson->SetStringField(TEXT("editable_name"), GroupNewName);
				PinValues.Add(MakeShared<FJsonValueObject>(PinJson));
			}
			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("node"), Node->GetName());
			Data->SetArrayField(TEXT("props"), PropValues);
			Data->SetArrayField(TEXT("pin_names"), PinValues);
			Data->SetNumberField(TEXT("changed"), StagedProps.Num() + StagedPinNames.Num() + (bGroupNameChange ? 1 : 0));
			Data->SetBoolField(TEXT("dry_run"), true);
			Data->SetObjectField(TEXT("fingerprint"), CurrentFingerprint);
			return FCortexCommandRouter::Success(Data);
		}

		FCortexCOTransaction Transaction(TEXT("Cortex: Set CustomizableObject Node Properties"), { Object });
		Graph->SetFlags(RF_Transactional);
		Graph->Modify();
		Node->SetFlags(RF_Transactional);
		Node->Modify();
		for (UEdGraphNode* RootNode : AffectedRootNodes)
		{
			if (RootNode != nullptr)
			{
				RootNode->SetFlags(RF_Transactional);
				RootNode->Modify();
			}
		}

		FPinRemapCapture RemapCapture(Graph);

		// Apply property edits. Earlier handlers may reallocate a containing array, so re-resolve
		// the requested path immediately before every write and readback instead of trusting
		// pointers resolved during staging.
		bool bStalePropPointer = false;
		for (FStagedProp& Staged : StagedProps)
		{
			FResolvedCOProperty Fresh;
			FString ResolveReason;
			if (ResolveNodePropertyPath(Node, Staged.RequestedPath, Fresh, ResolveReason) != ECortexCOPathStatus::Ok
				|| Fresh.LeafProperty != Staged.Resolved.LeafProperty)
			{
				bStalePropPointer = true;
				break;
			}
			const FProperty* LeafProperty = Fresh.LeafProperty;
			FEditPropertyChain Chain;
			for (const FProperty* ChainProp : Fresh.Chain)
			{
				Chain.AddTail(const_cast<FProperty*>(ChainProp));
			}
			Chain.SetActiveMemberPropertyNode(const_cast<FProperty*>(Fresh.RootProperty));
			Chain.SetActivePropertyNode(const_cast<FProperty*>(LeafProperty));
			Node->PreEditChange(Chain);

			LeafProperty->CopyCompleteValue(Fresh.ValuePtr, Staged.Scratch.GetData());

			FPropertyChangedEvent Event(const_cast<FProperty*>(LeafProperty), EPropertyChangeType::ValueSet);
			TMap<FString, int32> ArrayIndices;
			for (const TPair<FString, int32>& Pair : Fresh.ArrayIndices)
			{
				ArrayIndices.Add(Pair.Key, Pair.Value);
			}
			TArray<TMap<FString, int32>> IndicesPerObject;
			IndicesPerObject.Add(ArrayIndices);
			Event.SetArrayIndexPerObject(IndicesPerObject);
			Event.ObjectIteratorIndex = 0;
			FPropertyChangedChainEvent ChainEvent(Chain, Event);
			Node->PostEditChangeChainProperty(ChainEvent);

			FResolvedCOProperty AfterWrite;
			if (ResolveNodePropertyPath(Node, Staged.RequestedPath, AfterWrite, ResolveReason) != ECortexCOPathStatus::Ok
				|| AfterWrite.LeafProperty != LeafProperty)
			{
				bStalePropPointer = true;
				break;
			}
			Staged.Resolved = AfterWrite;
			Staged.Readback = FCortexSerializer::PropertyToJson(AfterWrite.LeafProperty, AfterWrite.ValuePtr);
			Staged.bAdjusted = ValueToCompactJson(Staged.JsonValue) != ValueToCompactJson(Staged.Readback);
		}
		if (bStalePropPointer)
		{
			for (FStagedProp& Staged : StagedProps)
			{
				if (Staged.bScratchInitialized)
				{
					Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
				}
			}
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("Property path became invalid during the edit batch"), Details);
		}

		// Canonical group name change (prop or Name pin) goes through the property + handler path.
		if (bGroupNameChange)
		{
			FStrProperty* GroupNameProperty = FindFProperty<FStrProperty>(Node->GetClass(), TEXT("GroupName"));
			if (GroupNameProperty == nullptr)
			{
				for (FStagedProp& Staged : StagedProps)
				{
					if (Staged.bScratchInitialized)
					{
						Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
					}
				}
				const bool bRolledBack = Transaction.Rollback();
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Group node has no GroupName property"), Details);
			}
			FEditPropertyChain Chain;
			Chain.AddTail(GroupNameProperty);
			Chain.SetActiveMemberPropertyNode(GroupNameProperty);
			Chain.SetActivePropertyNode(GroupNameProperty);
			Node->PreEditChange(Chain);
			GroupNameProperty->SetPropertyValue_InContainer(Node, GroupNewName);
			FPropertyChangedEvent Event(GroupNameProperty, EPropertyChangeType::ValueSet);
			FPropertyChangedChainEvent ChainEvent(Chain, Event);
			Node->PostEditChangeChainProperty(ChainEvent);
		}

		// Apply pin names (non-group canonical path). Property handlers may have reconstructed
		// the node and orphaned the staged pins, so map through the captured remap first.
		for (FStagedPinName& Entry : StagedPinNames)
		{
			UCustomizableObjectNode* CustomNode = Cast<UCustomizableObjectNode>(Node);
			if (CustomNode == nullptr || Entry.Pin == nullptr)
			{
				continue;
			}
			UEdGraphPin* MappedPin = RemapCapture.Map(Entry.Pin);
			if (IsPinInNode(MappedPin))
			{
				CustomNode->SetPinEditableName(*MappedPin, FText::FromString(Entry.NewName));
			}
		}

#if WITH_DEV_AUTOMATION_TESTS
		if (GFaultPoint == ECortexCOFaultPoint::AfterNodeProps)
		{
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("Injected set_node_props fault after mutation"), Details);
		}
#endif

		// Verify readbacks.
		bool bReadbackOk = true;
		for (FStagedProp& Staged : StagedProps)
		{
			FResolvedCOProperty Fresh;
			FString ResolveReason;
			if (ResolveNodePropertyPath(Node, Staged.RequestedPath, Fresh, ResolveReason) != ECortexCOPathStatus::Ok
				|| Fresh.LeafProperty != Staged.Resolved.LeafProperty)
			{
				bReadbackOk = false;
				break;
			}
			Staged.Readback = FCortexSerializer::PropertyToJson(Fresh.LeafProperty, Fresh.ValuePtr);
			if (ValueToCompactJson(Staged.JsonValue) != ValueToCompactJson(Staged.Readback))
			{
				Staged.bAdjusted = true;
				// A handler may legitimately adjust a value; still verify the property is readable.
			}
		}
		UCustomizableObjectNode* CustomNode = Cast<UCustomizableObjectNode>(Node);

		TArray<TSharedPtr<FJsonValue>> PinNameValues;
		for (FStagedPinName& Entry : StagedPinNames)
		{
			if (CustomNode == nullptr || Entry.Pin == nullptr)
			{
				bReadbackOk = false;
				break;
			}
			UEdGraphPin* MappedPin = RemapCapture.Map(Entry.Pin);
			if (!IsPinInNode(MappedPin))
			{
				bReadbackOk = false;
				break;
			}
			const FString CurrentName = CustomNode->GetPinEditableName(*MappedPin).ToString();
			if (CurrentName != Entry.NewName)
			{
				bReadbackOk = false;
				break;
			}
			Entry.FinalExposedName = MakePinAddress(Node, MappedPin);
			TSharedPtr<FJsonObject> PinJson = MakeShared<FJsonObject>();
			PinJson->SetStringField(TEXT("pin"), Entry.ExposedName);
			PinJson->SetStringField(TEXT("editable_name"), CurrentName);
			PinNameValues.Add(MakeShared<FJsonValueObject>(PinJson));
		}
		if (bGroupNameChange)
		{
			const FString CurrentGroupName = GetNodeEditableName(Node);
			if (!CurrentGroupName.Equals(GroupNewName))
			{
				bReadbackOk = false;
			}
			else
			{
				TSharedPtr<FJsonObject> PinJson = MakeShared<FJsonObject>();
				PinJson->SetStringField(TEXT("pin"), TEXT("Name"));
				PinJson->SetStringField(TEXT("editable_name"), CurrentGroupName);
				PinNameValues.Add(MakeShared<FJsonValueObject>(PinJson));
			}
		}

		if (!bReadbackOk)
		{
			for (FStagedProp& Staged : StagedProps)
			{
				if (Staged.bScratchInitialized)
				{
					Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
				}
			}
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("set_node_props readback mismatch"), Details);
		}

		if (bSave)
		{
			FString SaveError;
			if (!SaveAssetPackage(Object, SaveError))
			{
				for (FStagedProp& Staged : StagedProps)
				{
					if (Staged.bScratchInitialized)
					{
						Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
					}
				}
				const bool bRolledBack = Transaction.Rollback();
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
				return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError, Details);
			}
		}

		TArray<TSharedPtr<FJsonValue>> PropValues;
		for (FStagedProp& Staged : StagedProps)
		{
			TSharedPtr<FJsonObject> PropJson = MakeShared<FJsonObject>();
			PropJson->SetStringField(TEXT("path"), Staged.RequestedPath);
			if (Staged.Readback.IsValid())
			{
				PropJson->SetField(TEXT("value"), Staged.Readback);
			}
			PropJson->SetBoolField(TEXT("adjusted"), Staged.bAdjusted);
			PropValues.Add(MakeShared<FJsonValueObject>(PropJson));
			if (Staged.bScratchInitialized)
			{
				Staged.Resolved.LeafProperty->DestroyValue(Staged.Scratch.GetData());
			}
		}

		TArray<TSharedPtr<FJsonValue>> AffectedNames;
		for (UEdGraphNode* RootNode : AffectedRootNodes)
		{
			if (RootNode != nullptr)
			{
				AffectedNames.Add(MakeShared<FJsonValueString>(RootNode->GetName()));
			}
		}

		Graph->NotifyGraphChanged();
		NotifyModified(Object);
		Transaction.Commit();

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("node"), Node->GetName());
		Data->SetArrayField(TEXT("props"), PropValues);
		Data->SetArrayField(TEXT("pin_names"), PinNameValues);
		if (AffectedNames.Num() > 0)
		{
			Data->SetArrayField(TEXT("affected_nodes"), AffectedNames);
		}
		Data->SetNumberField(TEXT("changed"), StagedProps.Num() + StagedPinNames.Num() + (bGroupNameChange ? 1 : 0));
		Data->SetBoolField(TEXT("dry_run"), false);
		if (bSave)
		{
			TArray<TSharedPtr<FJsonValue>> Saved;
			Saved.Add(MakeShared<FJsonValueString>(Object->GetOutermost()->GetName()));
			Data->SetArrayField(TEXT("saved_packages"), Saved);
		}
		Data->SetObjectField(TEXT("fingerprint"), BuildGraphFingerprint(Object));
		return FCortexCommandRouter::Success(Data);
	}

	namespace
	{
		TArray<TSharedPtr<FJsonValue>> LinksToJson(const TArray<FPreexistingPinLink>& Links)
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			for (const FPreexistingPinLink& Link : Links)
			{
				TSharedPtr<FJsonObject> LinkObj = MakeShared<FJsonObject>();
				LinkObj->SetStringField(TEXT("from"), Link.FromAddress);
				LinkObj->SetStringField(TEXT("to"), Link.ToAddress);
				Values.Add(MakeShared<FJsonValueObject>(LinkObj));
			}
			return Values;
		}

		/** Mesh section nodes: modifiers select them by an internal tag built from the node guid. */
		bool IsTaggableSection(const UEdGraphNode* Node)
		{
			const FString ClassName = GetNodeClassShortName(Node);
			return ClassName == TEXT("CONodeSkeletalMeshSection") || ClassName == TEXT("CONodeModifierExtendSkeletalMeshSection");
		}

		/** Node classes other CustomizableObjects can refer to by node guid or internal tag. */
		bool IsCrossAssetReferenceTarget(const UEdGraphNode* Node)
		{
			const FString ClassName = GetNodeClassShortName(Node);
			return ClassName == TEXT("CustomizableObjectNodeObjectGroup") || ClassName == TEXT("CustomizableObjectNodeExposePin")
				|| IsTaggableSection(Node);
		}

		/** The modifier tag list (`RequiredTags`) of a node, or null when the node has none. */
		const FArrayProperty* FindRequiredTagsProperty(const UEdGraphNode* Node)
		{
			const FArrayProperty* Property = FindFProperty<FArrayProperty>(Node->GetClass(), TEXT("RequiredTags"));
			return Property != nullptr && CastField<FStrProperty>(Property->Inner) != nullptr ? Property : nullptr;
		}

		bool HasRequiredTag(const UEdGraphNode* Node, const FString& Tag)
		{
			const FArrayProperty* Property = FindRequiredTagsProperty(Node);
			if (Property == nullptr)
			{
				return false;
			}
			const TArray<FString>& Tags = *Property->ContainerPtrToValuePtr<TArray<FString>>(Node);
			return Tags.Contains(Tag);
		}

		int32 RequiredTagCount(const UEdGraphNode* Node)
		{
			const FArrayProperty* Property = FindRequiredTagsProperty(Node);
			return Property != nullptr ? Property->ContainerPtrToValuePtr<TArray<FString>>(Node)->Num() : 0;
		}

		/** Modifier policy "all tags required": it applies only to surfaces that carry every tag in its list. */
		bool RequiresAllTags(const UEdGraphNode* Node)
		{
			const FProperty* Property = FindFProperty<FProperty>(Node->GetClass(), TEXT("MultipleTagPolicy"));
			const UEnum* Enum = nullptr;
			int64 Value = 0;
			if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
			{
				Enum = EnumProperty->GetEnum();
				Value = EnumProperty->GetUnderlyingProperty()->GetSignedIntPropertyValue(EnumProperty->ContainerPtrToValuePtr<void>(Node));
			}
			else if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
			{
				Enum = ByteProperty->Enum;
				Value = ByteProperty->GetPropertyValue_InContainer(Node);
			}
			return Enum != nullptr && Enum->GetNameStringByValue(Value).EndsWith(TEXT("AllRequired"));
		}

		void RemoveRequiredTag(UEdGraphNode* Node, const FString& Tag)
		{
			if (const FArrayProperty* Property = FindRequiredTagsProperty(Node))
			{
				Property->ContainerPtrToValuePtr<TArray<FString>>(Node)->Remove(Tag);
			}
		}

		bool ReadGuidProperty(const UObject* Object, const TCHAR* Name, FGuid& OutGuid)
		{
			const FStructProperty* Property = FindFProperty<FStructProperty>(Object->GetClass(), Name);
			if (Property == nullptr || Property->Struct != TBaseStructure<FGuid>::Get())
			{
				return false;
			}
			OutGuid = *Property->ContainerPtrToValuePtr<FGuid>(Object);
			return true;
		}

		/** Does Node point at Target and the given guid through its (Object property, Guid property) pair? */
		bool PointsAt(const UEdGraphNode* Node, const TCHAR* ObjectProperty, const TCHAR* GuidProperty, const UObject* Target, const FGuid& Guid)
		{
			const FObjectProperty* Reference = FindFProperty<FObjectProperty>(Node->GetClass(), ObjectProperty);
			FGuid Stored;
			return Reference != nullptr
				&& Reference->GetObjectPropertyValue_InContainer(Node) == Target
				&& ReadGuidProperty(Node, GuidProperty, Stored)
				&& Stored == Guid;
		}

		/**
		 * Other CustomizableObjects that refer to the node: by guid (loaded objects and registered referencers), or,
		 * for a mesh section (InternalTag set), by the tag a modifier selects it with. A tag is a plain string, so it
		 * creates no package dependency; the editor's own tag picker offers a section to every object of the
		 * hierarchy, and so does this scan.
		 */
		TArray<FString> FindCrossAssetReferencers(UCustomizableObject* Object, const FGuid& NodeGuid, const FString& InternalTag)
		{
			if (!InternalTag.IsEmpty())
			{
				TSet<UCustomizableObject*> Hierarchy;
				if (ICustomizableObjectEditorModule* EditorModule = ICustomizableObjectEditorModule::Get())
				{
					EditorModule->GetAllObjectsInGraph(Object, Hierarchy);
				}
				// Loaded objects the registry does not know yet (unsaved children) belong to the hierarchy
				// when their parent chain ends in the same root.
				UCustomizableObject* Root = nullptr;
				FString RootError;
				if (ResolveRootObjectGuarded(Object, Root, RootError))
				{
					for (TObjectIterator<UCustomizableObject> It; It; ++It)
					{
						UCustomizableObject* OtherRoot = nullptr;
						if (IsValid(*It) && *It != Object && ResolveRootObjectGuarded(*It, OtherRoot, RootError) && OtherRoot == Root)
						{
							Hierarchy.Add(*It);
						}
					}
				}
				TArray<FString> TagReferencers;
				for (UCustomizableObject* Candidate : Hierarchy)
				{
					const UEdGraph* CandidateGraph = Candidate != Object && IsValid(Candidate) ? GetSourceGraph(Candidate) : nullptr;
					if (CandidateGraph == nullptr)
					{
						continue;
					}
					for (const UEdGraphNode* Node : CandidateGraph->Nodes)
					{
						if (Node != nullptr && HasRequiredTag(Node, InternalTag))
						{
							TagReferencers.AddUnique(Candidate->GetPathName());
							break;
						}
					}
				}
				TagReferencers.Sort();
				return TagReferencers;
			}

			TSet<UCustomizableObject*> Candidates;
			for (TObjectIterator<UCustomizableObject> It; It; ++It)
			{
				if (*It != Object && IsValid(*It))
				{
					Candidates.Add(*It);
				}
			}
			FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
			TArray<FName> ReferencerPackages;
			AssetRegistryModule.Get().GetReferencers(
				Object->GetOutermost()->GetFName(), ReferencerPackages, UE::AssetRegistry::EDependencyCategory::Package);
			for (const FName& PackageName : ReferencerPackages)
			{
				TArray<FAssetData> Assets;
				AssetRegistryModule.Get().GetAssetsByPackageName(PackageName, Assets);
				for (const FAssetData& Asset : Assets)
				{
					if (Asset.GetClass() == UCustomizableObject::StaticClass())
					{
						if (UCustomizableObject* Loaded = Cast<UCustomizableObject>(Asset.GetAsset()); Loaded != nullptr && Loaded != Object)
						{
							Candidates.Add(Loaded);
						}
					}
				}
			}

			TArray<FString> Referencers;
			for (UCustomizableObject* Candidate : Candidates)
			{
				const UEdGraph* CandidateGraph = GetSourceGraph(Candidate);
				if (CandidateGraph == nullptr)
				{
					continue;
				}
				for (const UEdGraphNode* Node : CandidateGraph->Nodes)
				{
					if (Node != nullptr
						&& (PointsAt(Node, TEXT("ParentObject"), TEXT("ParentObjectGroupId"), Object, NodeGuid)
							|| PointsAt(Node, TEXT("ExternalObject"), TEXT("ExternalObjectNodeId"), Object, NodeGuid)))
					{
						Referencers.AddUnique(Candidate->GetPathName());
						break;
					}
				}
			}
			Referencers.Sort();
			return Referencers;
		}

		bool GraphHasLinksTo(const UEdGraph* Graph, const UEdGraphNode* Target)
		{
			for (const UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node == nullptr || Node == Target)
				{
					continue;
				}
				for (const UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin == nullptr)
					{
						continue;
					}
					for (const UEdGraphPin* Linked : Pin->LinkedTo)
					{
						if (Linked != nullptr && Linked->GetOwningNodeUnchecked() == Target)
						{
							return true;
						}
					}
				}
			}
			return false;
		}

		bool ReadPositionParam(
			const TSharedPtr<FJsonObject>& Params,
			FVector2D& OutPosition,
			FString& OutError)
		{
			const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
			if (!Params->TryGetArrayField(TEXT("position"), Values) || Values == nullptr || Values->Num() != 2
				|| !(*Values)[0].IsValid() || !(*Values)[1].IsValid()
				|| (*Values)[0]->Type != EJson::Number || (*Values)[1]->Type != EJson::Number)
			{
				OutError = TEXT("position must be [x, y] numbers");
				return false;
			}
			OutPosition = FVector2D((*Values)[0]->AsNumber(), (*Values)[1]->AsNumber());
			return true;
		}
	}

	FCortexCommandResult RemoveNode(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		FString NodeName;
		if (!Params.IsValid()
			|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty()
			|| !Params->TryGetStringField(TEXT("node"), NodeName) || NodeName.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path and node are required"));
		}

		UCustomizableObject* Object = nullptr;
		FString ErrorCode;
		FString Error;
		if (!LoadCustomizableObject(AssetPath, Object, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}
		UEdGraph* Graph = GetSourceGraph(Object);
		if (Graph == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::GraphNotFound, TEXT("CustomizableObject has no graph"));
		}

		TSharedPtr<FJsonObject> CurrentFingerprint;
		TSharedPtr<FJsonObject> FingerprintDetails;
		if (!VerifyGraphFingerprint(Object, Params, CurrentFingerprint, ErrorCode, Error, FingerprintDetails))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error, FingerprintDetails);
		}

		bool bDryRun = false;
		bool bSave = false;
		if (!ReadOptionalBool(Params, TEXT("dry_run"), false, bDryRun, Error)
			|| !ReadOptionalBool(Params, TEXT("save"), false, bSave, Error))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Error);
		}

		TArray<FString> Candidates;
		UEdGraphNode* Node = FindNodeByName(Graph, NodeName, ErrorCode, Error, &Candidates);
		if (Node == nullptr)
		{
			return MakeCandidatesError(ErrorCode, Error, Candidates);
		}
		if (!Node->CanUserDeleteNode())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Node '%s' cannot be removed (the base Object node is permanent)"), *NodeName));
		}
		const UEdGraphSchema* Schema = Graph->GetSchema();
		if (Schema == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Graph has no schema"));
		}

		if (IsCrossAssetReferenceTarget(Node))
		{
			const UCustomizableObjectNode* CONode = Cast<UCustomizableObjectNode>(Node);
			const FString InternalTag = (IsTaggableSection(Node) && CONode != nullptr) ? CONode->GetInternalTag() : FString();
			const TArray<FString> Referencers = FindCrossAssetReferencers(Object, Node->NodeGuid, InternalTag);
			if (Referencers.Num() > 0)
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				TArray<TSharedPtr<FJsonValue>> Values;
				for (const FString& Referencer : Referencers)
				{
					Values.Add(MakeShared<FJsonValueString>(Referencer));
				}
				Details->SetArrayField(TEXT("referenced_by"), Values);
				return FCortexCommandRouter::Error(
					CortexCustomizableObjectErrorCodes::CrossAssetEdit,
					FString::Printf(TEXT("Node '%s' is referenced by other CustomizableObjects and cannot be removed here"), *NodeName),
					Details);
			}
		}

		// Everything the removal will break, recorded before anything is touched.
		TArray<FPreexistingPinLink> Links;
		for (UEdGraphPin* Pin : Node->Pins)
		{
			CollectLinksOnPin(Pin, Pin != nullptr && Pin->Direction == EGPD_Input, Links);
		}
		TArray<UEdGraphNode*> Importers;
		if (GetNodeClassShortName(Node) == TEXT("CustomizableObjectNodeExposePin"))
		{
			for (UEdGraphNode* Other : Graph->Nodes)
			{
				if (Other != nullptr && Other != Node && PointsAt(Other, TEXT("ExternalObject"), TEXT("ExternalObjectNodeId"), Object, Node->NodeGuid))
				{
					Importers.Add(Other);
				}
			}
		}

		// Modifiers of this graph that select the removed mesh section by its internal tag. Dropping the tag is
		// right for "any tag" modifiers, but a modifier that requires ALL its tags would start matching every
		// surface that carries the remaining tags; its tag stays (it then matches nothing) and is reported.
		TArray<UEdGraphNode*> TagHolders;
		TArray<UEdGraphNode*> KeptTagHolders;
		FString SectionTag;
		if (IsTaggableSection(Node))
		{
			if (const UCustomizableObjectNode* CONode = Cast<UCustomizableObjectNode>(Node))
			{
				SectionTag = CONode->GetInternalTag();
				for (UEdGraphNode* Other : Graph->Nodes)
				{
					if (Other != nullptr && Other != Node && HasRequiredTag(Other, SectionTag))
					{
						(RequiresAllTags(Other) && RequiredTagCount(Other) > 1 ? KeptTagHolders : TagHolders).Add(Other);
					}
				}
			}
		}

		const FString RemovedName = Node->GetName();
		TSharedPtr<FJsonObject> Removed = MakeShared<FJsonObject>();
		Removed->SetStringField(TEXT("node"), RemovedName);
		Removed->SetStringField(TEXT("class"), GetNodeClassShortName(Node));
		Removed->SetArrayField(TEXT("links"), LinksToJson(Links));
		TArray<TSharedPtr<FJsonValue>> ClearedImports;
		for (const UEdGraphNode* Importer : Importers)
		{
			ClearedImports.Add(MakeShared<FJsonValueString>(Importer->GetName()));
		}
		Removed->SetArrayField(TEXT("cleared_imports"), ClearedImports);
		TArray<TSharedPtr<FJsonValue>> ClearedTags;
		for (const UEdGraphNode* Holder : TagHolders)
		{
			ClearedTags.Add(MakeShared<FJsonValueString>(Holder->GetName()));
		}
		Removed->SetArrayField(TEXT("cleared_tags"), ClearedTags);
		TArray<TSharedPtr<FJsonValue>> KeptTags;
		for (const UEdGraphNode* Holder : KeptTagHolders)
		{
			KeptTags.Add(MakeShared<FJsonValueString>(Holder->GetName()));
		}
		Removed->SetArrayField(TEXT("kept_tags"), KeptTags);

		if (bDryRun)
		{
			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetBoolField(TEXT("dry_run"), true);
			Data->SetNumberField(TEXT("changed"), 0);
			Data->SetObjectField(TEXT("removed"), Removed);
			Data->SetObjectField(TEXT("fingerprint"), CurrentFingerprint);
			return FCortexCommandRouter::Success(Data);
		}

		FCortexCOTransaction Transaction(TEXT("Cortex: Remove CustomizableObject Node"), { Object });
		// Neighbours may rebuild their pins when a link breaks, so every node is recorded up front
		// (as link does) and a rollback restores all of them.
		Graph->SetFlags(RF_Transactional);
		Graph->Modify();
		for (UEdGraphNode* GraphNode : Graph->Nodes)
		{
			if (GraphNode != nullptr)
			{
				GraphNode->SetFlags(RF_Transactional);
				GraphNode->Modify();
			}
		}
		for (UEdGraphNode* Holder : TagHolders)
		{
			RemoveRequiredTag(Holder, SectionTag);
		}
		for (UEdGraphNode* Importer : Importers)
		{
			Importer->Modify();
			if (FStructProperty* GuidProperty = FindFProperty<FStructProperty>(Importer->GetClass(), TEXT("ExternalObjectNodeId")))
			{
				*GuidProperty->ContainerPtrToValuePtr<FGuid>(Importer) = FGuid();
			}
		}
		Schema->BreakNodeLinks(*Node);
		Node->DestroyNode();

		const bool bGone = !Graph->Nodes.Contains(Node);
		const bool bClean = bGone && !GraphHasLinksTo(Graph, Node);
		if (!bClean)
		{
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(
				CortexErrorCodes::ReadbackMismatch, TEXT("The node or a link to it survived the removal"), Details);
		}

#if WITH_DEV_AUTOMATION_TESTS
		if (GFaultPoint == ECortexCOFaultPoint::AfterRemoveNode)
		{
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("Injected remove_node fault after mutation"), Details);
		}
#endif

		if (bSave)
		{
			FString SaveError;
			if (!SaveAssetPackage(Object, SaveError))
			{
				const bool bRolledBack = Transaction.Rollback();
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
				return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError, Details);
			}
		}

		Graph->NotifyGraphChanged();
		NotifyModified(Object);
		Transaction.Commit();

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetBoolField(TEXT("dry_run"), false);
		Data->SetNumberField(TEXT("changed"), 1);
		Data->SetObjectField(TEXT("removed"), Removed);
		if (bSave)
		{
			TArray<TSharedPtr<FJsonValue>> Saved;
			Saved.Add(MakeShared<FJsonValueString>(Object->GetOutermost()->GetName()));
			Data->SetArrayField(TEXT("saved_packages"), Saved);
		}
		Data->SetObjectField(TEXT("fingerprint"), BuildGraphFingerprint(Object));
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult MoveNode(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		FString NodeName;
		if (!Params.IsValid()
			|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty()
			|| !Params->TryGetStringField(TEXT("node"), NodeName) || NodeName.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path and node are required"));
		}

		FString Error;
		const bool bHasPosition = Params->HasField(TEXT("position"));
		const bool bHasParent = Params->HasField(TEXT("parent"));
		if (!bHasPosition && !bHasParent)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("at least one of position or parent is required"));
		}
		FVector2D NewPosition = FVector2D::ZeroVector;
		if (bHasPosition && !ReadPositionParam(Params, NewPosition, Error))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Error);
		}
		FString ParentName;
		if (bHasParent && (!Params->TryGetStringField(TEXT("parent"), ParentName) || ParentName.IsEmpty()))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("parent must be the name of an Object Group node"));
		}
		bool bDryRun = false;
		bool bSave = false;
		if (!ReadOptionalBool(Params, TEXT("dry_run"), false, bDryRun, Error)
			|| !ReadOptionalBool(Params, TEXT("save"), false, bSave, Error))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Error);
		}

		UCustomizableObject* Object = nullptr;
		FString ErrorCode;
		if (!LoadCustomizableObject(AssetPath, Object, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}
		UEdGraph* Graph = GetSourceGraph(Object);
		if (Graph == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::GraphNotFound, TEXT("CustomizableObject has no graph"));
		}

		TSharedPtr<FJsonObject> CurrentFingerprint;
		TSharedPtr<FJsonObject> FingerprintDetails;
		if (!VerifyGraphFingerprint(Object, Params, CurrentFingerprint, ErrorCode, Error, FingerprintDetails))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error, FingerprintDetails);
		}

		TArray<FString> Candidates;
		UEdGraphNode* Node = FindNodeByName(Graph, NodeName, ErrorCode, Error, &Candidates);
		if (Node == nullptr)
		{
			return MakeCandidatesError(ErrorCode, Error, Candidates);
		}

		UEdGraphNode* ParentNode = nullptr;
		UEdGraphPin* ObjectOutput = nullptr;
		UEdGraphPin* ParentObjects = nullptr;
		TArray<FPreexistingPinLink> ToUnlink;
		bool bAlreadyParented = false;
		if (bHasParent)
		{
			TArray<FString> ParentCandidates;
			ParentNode = FindNodeByName(Graph, ParentName, ErrorCode, Error, &ParentCandidates);
			if (ParentNode == nullptr)
			{
				return MakeCandidatesError(ErrorCode, Error, ParentCandidates);
			}
			if (!IsObjectGroupNode(ParentNode))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("parent must name an Object Group node; '%s' is not one"), *ParentName));
			}
			if (ParentNode == Node)
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("A node cannot be its own parent"));
			}
			if (!Node->CanUserDeleteNode())
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("The base Object node cannot be re-parented"));
			}

			int32 OutputCount = 0;
			for (UEdGraphPin* Pin : Node->Pins)
			{
				if (Pin != nullptr && Pin->Direction == EGPD_Output && !Pin->bHidden && !Pin->bOrphanedPin
					&& Pin->PinType.PinCategory == UEdGraphSchema_CustomizableObject::PC_Object)
				{
					ObjectOutput = Pin;
					++OutputCount;
				}
			}
			if (OutputCount != 1)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					TEXT("The node must have exactly one visible Object output pin to be moved into a group"));
			}
			ParentObjects = FindRawPinByName(ParentNode, TEXT("Objects"));
			if (ParentObjects == nullptr)
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Object Group has no Objects pin"));
			}

			// Cycle: the parent must not already sit below the node.
			TSet<const UEdGraphNode*> Visited;
			TArray<const UEdGraphNode*> Stack;
			Stack.Add(ParentNode);
			while (Stack.Num() > 0)
			{
				const UEdGraphNode* Current = Stack.Pop(EAllowShrinking::No);
				if (Visited.Contains(Current))
				{
					continue;
				}
				Visited.Add(Current);
				if (Current == Node)
				{
					return FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidOperation,
						FString::Printf(TEXT("Moving '%s' into '%s' would create a cycle"), *NodeName, *ParentName));
				}
				for (const UEdGraphPin* Pin : Current->Pins)
				{
					if (Pin == nullptr || Pin->Direction != EGPD_Output || Pin->PinType.PinCategory != UEdGraphSchema_CustomizableObject::PC_Object)
					{
						continue;
					}
					for (const UEdGraphPin* Linked : Pin->LinkedTo)
					{
						if (Linked != nullptr && Linked->GetOwningNodeUnchecked() != nullptr)
						{
							Stack.Add(Linked->GetOwningNodeUnchecked());
						}
					}
				}
			}

			bAlreadyParented = ObjectOutput->LinkedTo.Contains(ParentObjects);
			TArray<FPreexistingPinLink> OutputLinks;
			CollectLinksOnPin(ObjectOutput, false, OutputLinks);
			for (const FPreexistingPinLink& Link : OutputLinks)
			{
				if (Link.ToPin != ParentObjects)
				{
					ToUnlink.Add(Link);
				}
			}
			if (!bAlreadyParented)
			{
				const UEdGraphSchema* Schema = Graph->GetSchema();
				const FPinConnectionResponse Response = Schema != nullptr
					? Schema->CanCreateConnection(ObjectOutput, ParentObjects)
					: FPinConnectionResponse(CONNECT_RESPONSE_DISALLOW, TEXT("Graph has no schema"));
				if (Response.Response == CONNECT_RESPONSE_DISALLOW)
				{
					return FCortexCommandRouter::Error(CortexErrorCodes::InvalidConnection, Response.Message.ToString());
				}
			}
		}

		const bool bPositionChange = bHasPosition
			&& (Node->NodePosX != FMath::RoundToInt(NewPosition.X) || Node->NodePosY != FMath::RoundToInt(NewPosition.Y));
		const bool bParentChange = bHasParent && (!bAlreadyParented || ToUnlink.Num() > 0);

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("node"), Node->GetName());
		Data->SetArrayField(TEXT("unlinked"), LinksToJson(ToUnlink));
		if (bHasParent)
		{
			Data->SetStringField(TEXT("parent"), ParentNode->GetName());
		}
		if (bDryRun || (!bPositionChange && !bParentChange))
		{
			Data->SetBoolField(TEXT("dry_run"), bDryRun);
			Data->SetNumberField(TEXT("changed"), 0);
			Data->SetObjectField(TEXT("fingerprint"), CurrentFingerprint);
			return FCortexCommandRouter::Success(Data);
		}

		FCortexCOTransaction Transaction(TEXT("Cortex: Move CustomizableObject Node"), { Object });
		FPinRemapCapture RemapCapture(Graph);
		Graph->SetFlags(RF_Transactional);
		Graph->Modify();
		for (UEdGraphNode* GraphNode : Graph->Nodes)
		{
			if (GraphNode != nullptr)
			{
				GraphNode->SetFlags(RF_Transactional);
				GraphNode->Modify();
			}
		}
		if (bPositionChange)
		{
			Node->NodePosX = FMath::RoundToInt(NewPosition.X);
			Node->NodePosY = FMath::RoundToInt(NewPosition.Y);
		}

		bool bRelinked = true;
		if (bParentChange)
		{
			const UEdGraphSchema* Schema = Graph->GetSchema();
			ParentNode->Modify();
			for (const FPreexistingPinLink& Link : ToUnlink)
			{
				if (Link.ToPin != nullptr && Link.ToPin->GetOwningNodeUnchecked() != nullptr)
				{
					Link.ToPin->GetOwningNode()->Modify();
				}
				Schema->BreakSinglePinLink(Link.FromPin, Link.ToPin);
			}
			if (!bAlreadyParented)
			{
				bRelinked = Schema->TryCreateConnection(ObjectOutput, ParentObjects);
			}
			UEdGraphPin* MappedOutput = RemapCapture.Map(ObjectOutput);
			UEdGraphPin* MappedParent = RemapCapture.Map(ParentObjects);
			bRelinked = bRelinked && IsPinInNode(MappedOutput) && IsPinInNode(MappedParent)
				&& MappedOutput->LinkedTo.Contains(MappedParent) && MappedOutput->LinkedTo.Num() == 1;
		}

		const bool bPositionOk = !bPositionChange
			|| (Node->NodePosX == FMath::RoundToInt(NewPosition.X) && Node->NodePosY == FMath::RoundToInt(NewPosition.Y));
		if (!bRelinked || !bPositionOk)
		{
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("The move did not read back"), Details);
		}

#if WITH_DEV_AUTOMATION_TESTS
		if (GFaultPoint == ECortexCOFaultPoint::AfterMoveNode)
		{
			const bool bRolledBack = Transaction.Rollback();
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
			return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("Injected move_node fault after mutation"), Details);
		}
#endif

		if (bSave)
		{
			FString SaveError;
			if (!SaveAssetPackage(Object, SaveError))
			{
				const bool bRolledBack = Transaction.Rollback();
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("rollback_status"), bRolledBack ? TEXT("restored") : TEXT("failed"));
				return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError, Details);
			}
		}

		Graph->NotifyGraphChanged();
		NotifyModified(Object);
		Transaction.Commit();

		Data->SetBoolField(TEXT("dry_run"), false);
		Data->SetNumberField(TEXT("changed"), (bPositionChange ? 1 : 0) + (bParentChange ? 1 : 0));
		TArray<TSharedPtr<FJsonValue>> Position;
		Position.Add(MakeShared<FJsonValueNumber>(Node->NodePosX));
		Position.Add(MakeShared<FJsonValueNumber>(Node->NodePosY));
		Data->SetArrayField(TEXT("position"), Position);
		if (bSave)
		{
			TArray<TSharedPtr<FJsonValue>> Saved;
			Saved.Add(MakeShared<FJsonValueString>(Object->GetOutermost()->GetName()));
			Data->SetArrayField(TEXT("saved_packages"), Saved);
		}
		Data->SetObjectField(TEXT("fingerprint"), BuildGraphFingerprint(Object));
		return FCortexCommandRouter::Success(Data);
	}
}
