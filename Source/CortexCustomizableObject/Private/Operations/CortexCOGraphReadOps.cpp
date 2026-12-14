#include "Operations/CortexCOGraphReadOps.h"

#include "CortexAssetFingerprint.h"
#include "CortexBatchMutation.h"
#include "CortexCommandRouter.h"
#include "CortexSerializer.h"
#include "CortexTypes.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "Operations/CortexCOAddress.h"
#include "Operations/CortexCOAsset.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "MuCO/CustomizableObject.h"
#include "MuCO/ICustomizableObjectEditorModule.h"
#include "MuCOE/Nodes/CustomizableObjectNode.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UnrealType.h"

namespace CortexCO
{
	namespace
	{
		bool GraphReadOptionalBool(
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

		bool GraphReadOptionalInt(
			const TSharedPtr<FJsonObject>& Params,
			const TCHAR* Name,
			int32 Default,
			int32 MinValue,
			int32 MaxValue,
			int32& OutValue,
			FString& OutError)
		{
			OutValue = Default;
			if (!Params.IsValid() || !Params->HasField(Name))
			{
				return true;
			}
			double Number = 0.0;
			if (!Params->TryGetNumberField(Name, Number) || FMath::FloorToDouble(Number) != Number)
			{
				OutError = FString::Printf(TEXT("%s must be an integer"), Name);
				return false;
			}
			if (Number < MinValue || Number > MaxValue)
			{
				OutError = FString::Printf(TEXT("%s must be between %d and %d"), Name, MinValue, MaxValue);
				return false;
			}
			OutValue = static_cast<int32>(Number);
			return true;
		}

		bool IsEditableTopLevelProperty(const FProperty* Property)
		{
			if (Property == nullptr || !Property->HasAnyPropertyFlags(CPF_Edit))
			{
				return false;
			}
			return !Property->HasAnyPropertyFlags(
				CPF_EditConst | CPF_Deprecated | CPF_Transient | CPF_DisableEditOnInstance);
		}

		void CollectEditableProperties(const UObject* Object, TArray<const FProperty*>& OutProperties)
		{
			if (Object == nullptr || Object->GetClass() == nullptr)
			{
				return;
			}
			for (TFieldIterator<FProperty> It(Object->GetClass(), EFieldIteratorFlags::IncludeSuper); It; ++It)
			{
				const FProperty* Property = *It;
				if (IsEditableTopLevelProperty(Property))
				{
					OutProperties.Add(Property);
				}
			}
		}

		FString CompactJsonRead(const TSharedPtr<FJsonObject>& Object)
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

		FString PropertyJsonText(const UObject* Object, const FProperty* Property)
		{
			if (Object == nullptr || Property == nullptr)
			{
				return FString();
			}
			const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Object);
			const TSharedPtr<FJsonValue> Value = FCortexSerializer::PropertyToJson(Property, ValuePtr);
			if (!Value.IsValid())
			{
				return FString();
			}
			TSharedPtr<FJsonObject> Wrapper = MakeShared<FJsonObject>();
			Wrapper->SetField(TEXT("v"), Value);
			return CompactJsonRead(Wrapper);
		}

		FString PinExposedAddressInMap(
			const UEdGraphNode* Node,
			const UEdGraphPin* Pin,
			const TMap<const UEdGraphNode*, TArray<FExposedPin>>& Map)
		{
			if (Node == nullptr || Pin == nullptr)
			{
				return FString();
			}
			const TArray<FExposedPin>* Pins = Map.Find(Node);
			if (Pins != nullptr)
			{
				for (const FExposedPin& Entry : *Pins)
				{
					if (Entry.Pin == Pin)
					{
						return Entry.Address;
					}
				}
				return FString();
			}
			TArray<FExposedPin> Local;
			BuildExposedPins(Node, Local);
			for (const FExposedPin& Entry : Local)
			{
				if (Entry.Pin == Pin)
				{
					return Entry.Address;
				}
			}
			return FString();
		}

		FString BuildGraphContentText(UCustomizableObject* Object)
		{
			UEdGraph* Graph = GetSourceGraph(Object);
			if (Graph == nullptr)
			{
				return FString();
			}

			TMap<const UEdGraphNode*, TArray<FExposedPin>> ExposedByNode;
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node != nullptr)
				{
					TArray<FExposedPin>& Entries = ExposedByNode.Add(Node);
					BuildExposedPins(Node, Entries);
				}
			}

			FString Text;
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node == nullptr)
				{
					continue;
				}
				Text += FString::Printf(TEXT("N|%s|%s|%s|%d,%d\n"),
					*Node->GetName(), *Node->GetClass()->GetPathName(),
					*Node->NodeGuid.ToString(EGuidFormats::DigitsWithHyphens),
					Node->NodePosX, Node->NodePosY);

				TArray<const FProperty*> Properties;
				CollectEditableProperties(Node, Properties);
				for (const FProperty* Property : Properties)
				{
					Text += FString::Printf(TEXT("P|%s|%s\n"), *Property->GetName(), *PropertyJsonText(Node, Property));
				}

				const TArray<FExposedPin>* Entries = ExposedByNode.Find(Node);
				if (Entries != nullptr)
				{
					for (const FExposedPin& Entry : *Entries)
					{
						const UEdGraphPin* Pin = Entry.Pin;
						const UCustomizableObjectNode* CustomNode = Cast<UCustomizableObjectNode>(Node);
						const FString Editable = CustomNode != nullptr && CustomNode->CanRenamePin(*Pin)
							? CustomNode->GetPinEditableName(*Pin).ToString()
							: FString();
						Text += FString::Printf(TEXT("Q|%s|%s|%s|%s|%d|%d|%d|%d|%s"),
							*Entry.Name,
							Pin->Direction == EGPD_Input ? TEXT("in") : TEXT("out"),
							*Pin->PinType.PinCategory.ToString(),
							*Pin->PinType.PinSubCategory.ToString(),
							static_cast<int32>(Pin->PinType.ContainerType),
							Pin->bHidden ? 1 : 0,
							Pin->bOrphanedPin ? 1 : 0,
							Pin->bNotConnectable ? 1 : 0,
							*Editable);
						for (const UEdGraphPin* Linked : Pin->LinkedTo)
						{
							const UEdGraphNode* PartnerNode = Linked != nullptr ? Linked->GetOwningNode() : nullptr;
							Text += FString::Printf(TEXT("|->%s"), *PinExposedAddressInMap(PartnerNode, Linked, ExposedByNode));
						}
						Text += TEXT("\n");
					}
				}
			}
			return Text;
		}

		FString GetReflectedStringProperty(const UObject* Object, const TCHAR* Names[], int32 NumNames)
		{
			if (Object == nullptr)
			{
				return FString();
			}
			for (int32 Index = 0; Index < NumNames; ++Index)
			{
				if (const FStrProperty* Property = FindFProperty<FStrProperty>(Object->GetClass(), Names[Index]))
				{
					return Property->GetPropertyValue_InContainer(Object);
				}
			}
			return FString();
		}

		FString GetGroupTypeName(const UEdGraphNode* Node)
		{
			if (Node == nullptr)
			{
				return FString();
			}
			if (const FEnumProperty* EnumProperty = FindFProperty<FEnumProperty>(Node->GetClass(), TEXT("GroupType")))
			{
				const void* ValuePtr = EnumProperty->ContainerPtrToValuePtr<void>(Node);
				const int64 Value = EnumProperty->GetUnderlyingProperty()->GetSignedIntPropertyValue(ValuePtr);
				if (const UEnum* Enum = EnumProperty->GetEnum())
				{
					return Enum->GetNameStringByValue(Value);
				}
			}
			if (const FByteProperty* ByteProperty = FindFProperty<FByteProperty>(Node->GetClass(), TEXT("GroupType")))
			{
				const uint8 Value = ByteProperty->GetPropertyValue_InContainer(Node);
				if (const UEnum* Enum = ByteProperty->GetIntPropertyEnum())
				{
					return Enum->GetNameStringByValue(Value);
				}
			}
			return FString();
		}

		TArray<UEdGraphNode*> GetGroupChildren(UEdGraphNode* GroupNode)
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

		bool GetNodeLinksPage(
			UEdGraph* Graph,
			const TArray<UEdGraphNode*>& NodesInPage,
			int32 LinkOffset,
			int32 LinkLimit,
			TArray<TSharedPtr<FJsonValue>>& OutLinks,
			int32& OutTotal,
			int32& OutOffset,
			int32& OutLimit,
			bool& bOutTruncated,
			bool& bOutHasMore,
			int32& OutNextOffset)
		{
			TArray<TSharedPtr<FJsonValue>> AllLinks;
			for (UEdGraphNode* Node : NodesInPage)
			{
				if (Node == nullptr)
				{
					continue;
				}
				TArray<FExposedPin> Pins;
				BuildExposedPins(Node, Pins);
				for (const FExposedPin& Entry : Pins)
				{
					UEdGraphPin* Pin = Entry.Pin;
					if (Pin == nullptr || Pin->Direction != EGPD_Output)
					{
						continue;
					}
					for (UEdGraphPin* Linked : Pin->LinkedTo)
					{
						if (Linked == nullptr)
						{
							continue;
						}
						const FString ToAddress = MakePinAddress(Linked->GetOwningNode(), Linked);
						if (ToAddress.IsEmpty())
						{
							continue;
						}
						TSharedPtr<FJsonObject> Link = MakeShared<FJsonObject>();
						Link->SetStringField(TEXT("from"), Entry.Address);
						Link->SetStringField(TEXT("to"), ToAddress);
						AllLinks.Add(MakeShared<FJsonValueObject>(Link));
					}
				}
			}

			OutTotal = AllLinks.Num();
			OutOffset = FMath::Clamp(LinkOffset, 0, OutTotal);
			OutLimit = FMath::Clamp(LinkLimit, 1, 200);
			const int32 Count = FMath::Min(OutLimit, OutTotal - OutOffset);
			OutLinks.Reset();
			OutLinks.Reserve(Count);
			for (int32 Index = 0; Index < Count; ++Index)
			{
				OutLinks.Add(AllLinks[OutOffset + Index]);
			}
			bOutTruncated = OutOffset + Count < OutTotal;
			bOutHasMore = bOutTruncated;
			OutNextOffset = bOutHasMore ? OutOffset + Count : INDEX_NONE;
			return true;
		}
	}

	FCortexCommandResult GetGraph(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		FString FieldError;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path is required"));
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

		bool bIncludeProperties = false;
		bool bIncludePins = true;
		int32 Limit = 50;
		int32 Offset = 0;
		int32 PinOffset = 0;
		int32 PinLimit = 100;
		int32 LinkOffset = 0;
		int32 LinkLimit = 100;

		if (!GraphReadOptionalBool(Params, TEXT("include_properties"), false, bIncludeProperties, FieldError)
			|| !GraphReadOptionalBool(Params, TEXT("include_pins"), true, bIncludePins, FieldError)
			|| !GraphReadOptionalInt(Params, TEXT("limit"), 50, 1, 200, Limit, FieldError)
			|| !GraphReadOptionalInt(Params, TEXT("offset"), 0, 0, MAX_int32, Offset, FieldError)
			|| !GraphReadOptionalInt(Params, TEXT("pin_offset"), 0, 0, MAX_int32, PinOffset, FieldError)
			|| !GraphReadOptionalInt(Params, TEXT("pin_limit"), 100, 1, 200, PinLimit, FieldError)
			|| !GraphReadOptionalInt(Params, TEXT("link_offset"), 0, 0, MAX_int32, LinkOffset, FieldError)
			|| !GraphReadOptionalInt(Params, TEXT("link_limit"), 100, 1, 200, LinkLimit, FieldError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FieldError);
		}

		FString SelectedNodeName;
		const bool bHasSelectedNode = Params->TryGetStringField(TEXT("node"), SelectedNodeName) && !SelectedNodeName.IsEmpty();
		if (!bHasSelectedNode && PinOffset != 0)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("pin_offset requires the node selector"));
		}

		TArray<UEdGraphNode*> PageNodes;
		int32 Total = 0;
		int32 UsedOffset = Offset;
		int32 UsedLimit = Limit;

		if (bHasSelectedNode)
		{
			TArray<FString> Candidates;
			FString NodeErrorCode;
			FString NodeError;
			UEdGraphNode* Node = FindNodeByName(Graph, SelectedNodeName, NodeErrorCode, NodeError, &Candidates);
			if (Node == nullptr)
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				if (Candidates.Num() > 0)
				{
					TArray<TSharedPtr<FJsonValue>> CandidateValues;
					for (const FString& Candidate : Candidates)
					{
						CandidateValues.Add(MakeShared<FJsonValueString>(Candidate));
					}
					Details->SetArrayField(TEXT("candidates"), CandidateValues);
				}
				return FCortexCommandRouter::Error(NodeErrorCode, NodeError, Details);
			}
			PageNodes.Add(Node);
			Total = 1;
			UsedOffset = 0;
			UsedLimit = 1;
		}
		else
		{
			Total = Graph->Nodes.Num();
			UsedOffset = FMath::Clamp(Offset, 0, Total);
			UsedLimit = FMath::Clamp(Limit, 1, 200);
			const int32 Count = FMath::Min(UsedLimit, Total - UsedOffset);
			PageNodes.Reserve(Count);
			for (int32 Index = 0; Index < Count; ++Index)
			{
				PageNodes.Add(Graph->Nodes[UsedOffset + Index]);
			}
		}

		TArray<TSharedPtr<FJsonValue>> NodeValues;
		TArray<TSharedPtr<FJsonValue>> GroupValues;
		TArray<TSharedPtr<FJsonValue>> ParameterValues;

		for (UEdGraphNode* Node : PageNodes)
		{
			if (Node == nullptr)
			{
				continue;
			}
			NodeValues.Add(MakeShared<FJsonValueObject>(
				BuildNodeJson(Graph, Node, bIncludeProperties, bIncludePins, PinOffset, PinLimit)));

			if (IsObjectGroupNode(Node))
			{
				TSharedPtr<FJsonObject> GroupJson = MakeShared<FJsonObject>();
				GroupJson->SetStringField(TEXT("node"), Node->GetName());
				GroupJson->SetStringField(TEXT("name"), GetNodeEditableName(Node));
				GroupJson->SetStringField(TEXT("group_type"), GetGroupTypeName(Node));
				TArray<TSharedPtr<FJsonValue>> ObjectValues;
				for (UEdGraphNode* Child : GetGroupChildren(Node))
				{
					if (Child != nullptr)
					{
						ObjectValues.Add(MakeShared<FJsonValueString>(Child->GetName()));
					}
				}
				GroupJson->SetArrayField(TEXT("objects"), ObjectValues);
				GroupValues.Add(MakeShared<FJsonValueObject>(GroupJson));

				const FString GroupType = GetGroupTypeName(Node);
				const FString GroupName = GetNodeEditableName(Node);
				if (GroupType.Contains(TEXT("COGT_ONE")))
				{
					TSharedPtr<FJsonObject> Param = MakeShared<FJsonObject>();
					Param->SetStringField(TEXT("name"), GroupName);
					Param->SetStringField(TEXT("node"), Node->GetName());
					Param->SetStringField(TEXT("kind"), TEXT("group"));
					Param->SetStringField(TEXT("type"), TEXT("enum"));
					ParameterValues.Add(MakeShared<FJsonValueObject>(Param));
				}
				else if (GroupType.Contains(TEXT("COGT_TOGGLE")))
				{
					for (UEdGraphNode* Child : GetGroupChildren(Node))
					{
						if (Child == nullptr)
						{
							continue;
						}
						TSharedPtr<FJsonObject> Param = MakeShared<FJsonObject>();
						Param->SetStringField(TEXT("name"), GetNodeEditableName(Child));
						Param->SetStringField(TEXT("node"), Node->GetName());
						Param->SetStringField(TEXT("kind"), TEXT("group"));
						Param->SetStringField(TEXT("type"), TEXT("bool"));
						Param->SetStringField(TEXT("group"), GroupName);
						Param->SetStringField(TEXT("child"), Child->GetName());
						ParameterValues.Add(MakeShared<FJsonValueObject>(Param));
					}
				}
			}
			else if (IsParameterNode(Node))
			{
				TSharedPtr<FJsonObject> Param = MakeShared<FJsonObject>();
				Param->SetStringField(TEXT("name"), GetNodeEditableName(Node));
				Param->SetStringField(TEXT("node"), Node->GetName());
				Param->SetStringField(TEXT("kind"), TEXT("parameter"));
				FString Type;
				for (const UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin != nullptr && Pin->Direction == EGPD_Output)
					{
						Type = Pin->PinType.PinCategory.ToString();
						break;
					}
				}
				Param->SetStringField(TEXT("type"), Type);
				ParameterValues.Add(MakeShared<FJsonValueObject>(Param));
			}
		}

		TArray<TSharedPtr<FJsonValue>> LinkValues;
		int32 LinksTotal = 0;
		int32 LinksOffset = 0;
		int32 LinksLimit = 0;
		bool bLinksTruncated = false;
		bool bLinksHasMore = false;
		int32 LinksNextOffset = INDEX_NONE;
		GetNodeLinksPage(Graph, PageNodes, LinkOffset, LinkLimit, LinkValues, LinksTotal,
			LinksOffset, LinksLimit, bLinksTruncated, bLinksHasMore, LinksNextOffset);

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), AssetPath);
		Data->SetBoolField(TEXT("is_child_object"), Object->IsChildObject());
		Data->SetBoolField(TEXT("compiled"), Object->IsCompiled());
		bool bCompiling = false;
		if (ICustomizableObjectEditorModule* EditorModule = ICustomizableObjectEditorModule::Get())
		{
			bCompiling = EditorModule->IsCompiling(*Object);
		}
		Data->SetBoolField(TEXT("compiling"), bCompiling);
		Data->SetArrayField(TEXT("nodes"), NodeValues);
		Data->SetArrayField(TEXT("links"), LinkValues);
		Data->SetNumberField(TEXT("links_total"), LinksTotal);
		Data->SetNumberField(TEXT("links_offset"), LinksOffset);
		Data->SetNumberField(TEXT("links_limit"), LinksLimit);
		Data->SetBoolField(TEXT("links_truncated"), bLinksTruncated);
		if (bLinksHasMore)
		{
			Data->SetNumberField(TEXT("links_next_offset"), LinksNextOffset);
		}
		else
		{
			Data->SetField(TEXT("links_next_offset"), MakeShared<FJsonValueNull>());
		}
		Data->SetArrayField(TEXT("groups"), GroupValues);
		Data->SetArrayField(TEXT("parameters"), ParameterValues);
		Data->SetNumberField(TEXT("total"), Total);
		Data->SetNumberField(TEXT("offset"), UsedOffset);
		Data->SetNumberField(TEXT("limit"), UsedLimit);
		Data->SetNumberField(TEXT("returned_count"), NodeValues.Num());
		const bool bHasMore = UsedOffset + NodeValues.Num() < Total;
		Data->SetBoolField(TEXT("has_more"), bHasMore);
		if (bHasMore)
		{
			Data->SetNumberField(TEXT("next_offset"), UsedOffset + NodeValues.Num());
		}
		else
		{
			Data->SetField(TEXT("next_offset"), MakeShared<FJsonValueNull>());
		}
		Data->SetObjectField(TEXT("fingerprint"), BuildGraphFingerprint(Object));
		return FCortexCommandRouter::Success(Data);
	}

	TSharedPtr<FJsonObject> BuildGraphFingerprint(UCustomizableObject* Object)
	{
		if (Object == nullptr)
		{
			return nullptr;
		}
		const FString Content = BuildGraphContentText(Object);
		const uint32 Crc = FCrc::StrCrc32(*Content);
		return MakeObjectAssetFingerprint(Object, TOptional<uint32>(Crc)).ToJson();
	}

	bool VerifyGraphFingerprint(
		UCustomizableObject* Object,
		const TSharedPtr<FJsonObject>& Params,
		TSharedPtr<FJsonObject>& OutCurrentFingerprint,
		FString& OutErrorCode,
		FString& OutError,
		TSharedPtr<FJsonObject>& OutDetails)
	{
		OutCurrentFingerprint = BuildGraphFingerprint(Object);
		OutDetails = nullptr;
		if (OutCurrentFingerprint.IsValid())
		{
			OutDetails = MakeShared<FJsonObject>();
			OutDetails->SetObjectField(TEXT("current_fingerprint"), OutCurrentFingerprint);
		}

		const TSharedPtr<FJsonObject>* Expected = nullptr;
		if (!Params.IsValid() || !Params->TryGetObjectField(TEXT("expected_fingerprint"), Expected)
			|| Expected == nullptr || !Expected->IsValid())
		{
			OutErrorCode = CortexErrorCodes::InvalidField;
			OutError = TEXT("expected_fingerprint is required; read it from get_graph");
			return false;
		}

		if (!(*Expected)->HasTypedField<EJson::Number>(TEXT("compiled_signature_crc")))
		{
			OutErrorCode = CortexErrorCodes::StalePrecondition;
			OutError = TEXT("expected_fingerprint must include compiled_signature_crc from get_graph");
			return false;
		}

		if (!FCortexBatchMutation::FingerprintsMatch(OutCurrentFingerprint, *Expected))
		{
			OutErrorCode = CortexErrorCodes::StalePrecondition;
			OutError = TEXT("The CustomizableObject changed since the fingerprint was captured; re-read get_graph");
			return false;
		}
		return true;
	}

	bool IsObjectGroupNode(const UEdGraphNode* Node)
	{
		if (Node == nullptr)
		{
			return false;
		}
		static TWeakObjectPtr<UClass> GroupClassPtr;
		UClass* GroupClass = GroupClassPtr.Get();
		if (GroupClass == nullptr)
		{
			GroupClass = FindObject<UClass>(nullptr, TEXT("/Script/CustomizableObjectEditor.CustomizableObjectNodeObjectGroup"));
			GroupClassPtr = GroupClass;
		}
		return GroupClass != nullptr && Node->IsA(GroupClass);
	}

	bool IsParameterNode(const UEdGraphNode* Node)
	{
		if (Node == nullptr)
		{
			return false;
		}
		static TWeakObjectPtr<UClass> ParameterClassPtr;
		UClass* ParameterClass = ParameterClassPtr.Get();
		if (ParameterClass == nullptr)
		{
			ParameterClass = FindObject<UClass>(nullptr, TEXT("/Script/CustomizableObjectEditor.CustomizableObjectNodeParameter"));
			ParameterClassPtr = ParameterClass;
		}
		return ParameterClass != nullptr && Node->IsA(ParameterClass);
	}

	FString GetNodeEditableName(const UEdGraphNode* Node)
	{
		if (Node == nullptr)
		{
			return FString();
		}
		UEdGraphNode* MutableNode = const_cast<UEdGraphNode*>(Node);
		if (const UCustomizableObjectNode* CustomNode = Cast<UCustomizableObjectNode>(MutableNode))
		{
			for (UEdGraphPin* Pin : MutableNode->Pins)
			{
				if (Pin != nullptr && Pin->PinName == FName(TEXT("Name")) && CustomNode->CanRenamePin(*Pin))
				{
					return CustomNode->GetPinEditableName(*Pin).ToString();
				}
			}
		}
		const TCHAR* Names[] = { TEXT("ObjectName"), TEXT("GroupName"), TEXT("ParameterName") };
		return GetReflectedStringProperty(Node, Names, UE_ARRAY_COUNT(Names));
	}

	UEdGraphPin* FindRawPinByName(UEdGraphNode* Node, const FName& PinName)
	{
		if (Node == nullptr)
		{
			return nullptr;
		}
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin != nullptr && Pin->PinName == PinName)
			{
				return Pin;
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> BuildNodeJson(
		UEdGraph* Graph,
		UEdGraphNode* Node,
		bool bIncludeProperties,
		bool bIncludePins,
		int32 PinOffset,
		int32 PinLimit)
	{
		if (Node == nullptr)
		{
			return nullptr;
		}

		TSharedPtr<FJsonObject> NodeJson = MakeShared<FJsonObject>();
		NodeJson->SetStringField(TEXT("name"), Node->GetName());
		NodeJson->SetStringField(TEXT("class"), GetNodeClassShortName(Node));
		NodeJson->SetStringField(TEXT("title"), Node->GetNodeTitle(ENodeTitleType::ListView).ToString());
		NodeJson->SetStringField(TEXT("guid"), Node->NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));

		TArray<TSharedPtr<FJsonValue>> Position;
		Position.Add(MakeShared<FJsonValueNumber>(Node->NodePosX));
		Position.Add(MakeShared<FJsonValueNumber>(Node->NodePosY));
		NodeJson->SetArrayField(TEXT("position"), Position);

		if (const FBoolProperty* IsBaseProperty = FindFProperty<FBoolProperty>(Node->GetClass(), TEXT("bIsBase")))
		{
			NodeJson->SetBoolField(TEXT("is_base"), IsBaseProperty->GetPropertyValue_InContainer(Node));
		}

		if (bIncludeProperties)
		{
			TArray<const FProperty*> Properties;
			CollectEditableProperties(Node, Properties);
			TSharedPtr<FJsonObject> PropsJson = MakeShared<FJsonObject>();
			for (const FProperty* Property : Properties)
			{
				const TSharedPtr<FJsonValue> Value = FCortexSerializer::PropertyToJson(
					Property, Property->ContainerPtrToValuePtr<void>(Node));
				if (Value.IsValid())
				{
					PropsJson->SetField(Property->GetName(), Value);
				}
			}
			NodeJson->SetObjectField(TEXT("properties"), PropsJson);
		}

		if (bIncludePins)
		{
			TArray<FExposedPin> AllPins;
			BuildExposedPins(Node, AllPins);
			const int32 PinsTotal = AllPins.Num();
			const int32 ClampedOffset = FMath::Clamp(PinOffset, 0, PinsTotal);
			const int32 ClampedLimit = FMath::Clamp(PinLimit, 1, 200);
			const int32 Count = FMath::Min(ClampedLimit, PinsTotal - ClampedOffset);

			TArray<TSharedPtr<FJsonValue>> PinValues;
			PinValues.Reserve(Count);
			for (int32 PinIndex = 0; PinIndex < Count; ++PinIndex)
			{
				const FExposedPin& Entry = AllPins[ClampedOffset + PinIndex];
				UEdGraphPin* Pin = Entry.Pin;
				TSharedPtr<FJsonObject> PinJson = MakeShared<FJsonObject>();
				PinJson->SetStringField(TEXT("name"), Entry.Name);
				PinJson->SetStringField(TEXT("address"), Entry.Address);
				PinJson->SetStringField(TEXT("pin_name"), Pin->PinName.ToString());
				PinJson->SetStringField(TEXT("direction"), Pin->Direction == EGPD_Input ? TEXT("input") : TEXT("output"));
				PinJson->SetStringField(TEXT("category"), Pin->PinType.PinCategory.ToString());
				if (!Pin->PinType.PinSubCategory.IsNone())
				{
					PinJson->SetStringField(TEXT("sub_category"), Pin->PinType.PinSubCategory.ToString());
				}
				PinJson->SetBoolField(TEXT("is_array"), Pin->PinType.ContainerType == EPinContainerType::Array);
				PinJson->SetBoolField(TEXT("hidden"), Pin->bHidden != 0);
				PinJson->SetBoolField(TEXT("orphaned"), Pin->bOrphanedPin != 0);
				PinJson->SetBoolField(TEXT("connectable"), Pin->bNotConnectable == 0);

				if (const UCustomizableObjectNode* CustomNode = Cast<UCustomizableObjectNode>(Node))
				{
					if (CustomNode->CanRenamePin(*Pin))
					{
						PinJson->SetStringField(TEXT("editable_name"), CustomNode->GetPinEditableName(*Pin).ToString());
					}
				}

				TArray<TSharedPtr<FJsonValue>> LinkValues;
				for (UEdGraphPin* Linked : Pin->LinkedTo)
				{
					if (Linked != nullptr)
					{
						const FString PartnerAddress = MakePinAddress(Linked->GetOwningNode(), Linked);
						if (!PartnerAddress.IsEmpty())
						{
							LinkValues.Add(MakeShared<FJsonValueString>(PartnerAddress));
						}
					}
				}
				PinJson->SetArrayField(TEXT("links"), LinkValues);
				PinValues.Add(MakeShared<FJsonValueObject>(PinJson));
			}

			NodeJson->SetArrayField(TEXT("pins"), PinValues);
			NodeJson->SetNumberField(TEXT("pins_total"), PinsTotal);
			NodeJson->SetNumberField(TEXT("pins_offset"), ClampedOffset);
			NodeJson->SetNumberField(TEXT("pins_limit"), ClampedLimit);
			const bool bPinsTruncated = ClampedOffset + Count < PinsTotal;
			if (bPinsTruncated)
			{
				NodeJson->SetBoolField(TEXT("pins_truncated"), true);
				NodeJson->SetNumberField(TEXT("pins_next_offset"), ClampedOffset + Count);
			}
			else
			{
				NodeJson->SetBoolField(TEXT("pins_truncated"), false);
				NodeJson->SetField(TEXT("pins_next_offset"), MakeShared<FJsonValueNull>());
			}
		}
		return NodeJson;
	}
}
