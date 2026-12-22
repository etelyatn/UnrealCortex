#include "Operations/CortexCONodeTypeOps.h"

#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraph/EdGraphSchema.h"
#include "MuCO/CustomizableObject.h"
#include "MuCOE/Nodes/CustomizableObjectNode.h"
#include "Operations/CortexCOAddress.h"
#include "Operations/CortexCOAsset.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"

namespace CortexCO
{
	namespace
	{
		/** Same class and same reflected configuration, ignoring the engine graph node identity (guid, position). */
		bool TemplatesIdentical(const UCustomizableObjectNode* A, const UCustomizableObjectNode* B)
		{
			if (A == nullptr || B == nullptr || A->GetClass() != B->GetClass())
			{
				return false;
			}
			for (TFieldIterator<FProperty> It(A->GetClass()); It; ++It)
			{
				const UClass* Owner = It->GetOwnerClass();
				if (Owner == UEdGraphNode::StaticClass() || Owner == UObject::StaticClass())
				{
					continue;
				}
				if (!It->Identical_InContainer(A, B))
				{
					return false;
				}
			}
			return true;
		}

		const TCHAR* GPasteActionTypeId = TEXT("FCustomizableObjectSchemaAction_Paste");
		const TCHAR* GNewNodeStructName = TEXT("CustomizableObjectSchemaAction_NewNode");

		bool ReadInt(
			const TSharedPtr<FJsonObject>& Params,
			const TCHAR* Name,
			int32 Default,
			int32 Min,
			int32 Max,
			int32& OutValue,
			FString& OutError)
		{
			OutValue = Default;
			if (!Params.IsValid() || !Params->HasField(Name))
			{
				return true;
			}
			double Number = 0.0;
			if (!Params->TryGetNumberField(Name, Number) || FMath::FloorToDouble(Number) != Number || Number < Min || Number > Max)
			{
				OutError = FString::Printf(TEXT("%s must be an integer between %d and %d"), Name, Min, Max);
				return false;
			}
			OutValue = static_cast<int32>(Number);
			return true;
		}

		struct FListedType
		{
			FString NodeType;
			FString ClassName;
			FString ClassPath;
			FString Title;
			FString Category;
			FString Tooltip;
			bool bMenu = false;
			UClass* Class = nullptr;
			UCustomizableObjectNode* Template = nullptr;
		};

		TArray<TSharedPtr<FJsonValue>> SummarizePins(const UEdGraphNode* Node, EEdGraphPinDirection Direction)
		{
			TArray<TSharedPtr<FJsonValue>> Out;
			TArray<FExposedPin> Pins;
			BuildExposedPins(Node, Pins);
			for (const FExposedPin& Entry : Pins)
			{
				if (Entry.Pin != nullptr && Entry.Pin->Direction == Direction && !Entry.Pin->bHidden)
				{
					Out.Add(MakeShared<FJsonValueString>(
						FString::Printf(TEXT("%s (%s)"), *Entry.Name, *Entry.Pin->PinType.PinCategory.ToString())));
				}
			}
			return Out;
		}
	}

	void ConstructNodeTemplate(UCustomizableObjectNode* Template, bool& bOutRequiresConfiguration, FString& OutReason)
	{
		bOutRequiresConfiguration = false;
		OutReason.Reset();
		if (Template == nullptr)
		{
			bOutRequiresConfiguration = true;
			OutReason = TEXT("Could not construct a node template");
			return;
		}

		Template->SetFlags(RF_Transactional);
		Template->BeginConstruct();
		Template->PostBackwardsCompatibleFixup();
		Template->ReconstructNode();

		const FString ClassName = Template->GetClass()->GetName();
		if (Template->Pins.Num() == 0)
		{
			bOutRequiresConfiguration = true;
			OutReason = FString::Printf(TEXT("Node class '%s' produced no pins from a fresh template"), *ClassName);
			return;
		}
		for (const UEdGraphPin* Pin : Template->Pins)
		{
			if (Pin == nullptr || Pin->PinType.PinCategory.IsNone())
			{
				bOutRequiresConfiguration = true;
				OutReason = FString::Printf(
					TEXT("Node class '%s' requires template configuration before it can create valid pins"), *ClassName);
				return;
			}
		}
	}

	bool IsInstantiableNodeClass(const UClass* Class, UEdGraph* Graph)
	{
		if (Class == nullptr || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
		{
			return false;
		}
		// Macro Input/Output tunnels belong to a macro graph and dereference their parent macro when pins are
		// allocated, which crashes outside one. They are never placed by hand.
		static const UClass* TunnelClass = FindFirstObject<UClass>(TEXT("CustomizableObjectNodeTunnel"), EFindFirstObjectOptions::NativeFirst);
		if (TunnelClass != nullptr && Class->IsChildOf(TunnelClass))
		{
			return false;
		}
		const UCustomizableObjectNode* CDO = Cast<UCustomizableObjectNode>(Class->GetDefaultObject());
		return CDO != nullptr && !CDO->IsDeprecated() && CDO->IsCompatibleWithGraph(Graph);
	}

	bool EnumerateMenuNodeTypes(
		UEdGraph* Graph,
		TArray<FMenuNodeType>& OutEntries,
		FString& OutErrorCode,
		FString& OutError)
	{
		OutEntries.Reset();
		const UEdGraphSchema* Schema = Graph != nullptr ? Graph->GetSchema() : nullptr;
		if (Schema == nullptr)
		{
			OutErrorCode = CortexErrorCodes::GraphNotFound;
			OutError = TEXT("The CustomizableObject graph has no schema");
			return false;
		}

		// FCustomizableObjectSchemaAction_NewNode is declared in a Private engine header, so its NodeTemplate
		// property is read by reflection.
		const UScriptStruct* NewNodeStruct = FindFirstObject<UScriptStruct>(GNewNodeStructName, EFindFirstObjectOptions::NativeFirst);
		const FObjectProperty* TemplateProperty = NewNodeStruct != nullptr
			? FindFProperty<FObjectProperty>(NewNodeStruct, TEXT("NodeTemplate"))
			: nullptr;
		if (TemplateProperty == nullptr)
		{
			OutErrorCode = CortexErrorCodes::NotAvailable;
			OutError = TEXT("The engine's CustomizableObject new-node menu action is not available");
			return false;
		}

		FGraphContextMenuBuilder Builder(Graph);
		Schema->GetGraphContextActions(Builder);

		TArray<FMenuNodeType> Raw;
		for (int32 Index = 0; Index < Builder.GetNumActions(); ++Index)
		{
			const TSharedPtr<FEdGraphSchemaAction>& Action = Builder.GetSchemaAction(Index);
			if (!Action.IsValid() || Action->GetTypeId() == FName(GPasteActionTypeId))
			{
				continue;
			}
			UObject* TemplateObject = TemplateProperty->GetObjectPropertyValue(
				TemplateProperty->ContainerPtrToValuePtr<void>(Action.Get()));
			UCustomizableObjectNode* Template = Cast<UCustomizableObjectNode>(TemplateObject);
			if (Template == nullptr)
			{
				continue;
			}

			FMenuNodeType Entry;
			Entry.ClassName = GetNodeClassShortName(Template);
			Entry.Title = Action->GetMenuDescription().ToString();
			Entry.Category = Action->GetCategory().ToString();
			Entry.Template = Template;

			// The schema can offer the same template twice; two entries that only look alike (same
			// class, title and category but a different configuration) both stay listed (`#k`).
			bool bDuplicate = false;
			for (const FMenuNodeType& Existing : Raw)
			{
				if (Existing.ClassName == Entry.ClassName && Existing.Title == Entry.Title && Existing.Category == Entry.Category
					&& TemplatesIdentical(Existing.Template, Entry.Template))
				{
					bDuplicate = true;
					break;
				}
			}
			if (!bDuplicate)
			{
				Raw.Add(MoveTemp(Entry));
			}
		}

		TMap<FString, int32> PerClass;
		for (const FMenuNodeType& Entry : Raw)
		{
			++PerClass.FindOrAdd(Entry.ClassName);
		}
		TMap<FString, int32> IdUse;
		for (FMenuNodeType& Entry : Raw)
		{
			FString Id = PerClass[Entry.ClassName] == 1
				? Entry.ClassName
				: FString::Printf(TEXT("%s|%s|%s"), *Entry.ClassName, *Entry.Category, *Entry.Title);
			int32& Use = IdUse.FindOrAdd(Id);
			++Use;
			Entry.NodeType = Use == 1 ? Id : FString::Printf(TEXT("%s#%d"), *Id, Use);
		}

		Raw.Sort([](const FMenuNodeType& A, const FMenuNodeType& B)
		{
			if (A.Category != B.Category)
			{
				return A.Category < B.Category;
			}
			if (A.Title != B.Title)
			{
				return A.Title < B.Title;
			}
			return A.NodeType < B.NodeType;
		});
		OutEntries = MoveTemp(Raw);
		return true;
	}

	FCortexCommandResult ListNodeTypes(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path is required"));
		}

		bool bRecommendedOnly = true;
		if (Params->HasField(TEXT("recommended_only")) && !Params->TryGetBoolField(TEXT("recommended_only"), bRecommendedOnly))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("recommended_only must be a boolean"));
		}
		FString Search;
		if (Params->HasField(TEXT("search")) && !Params->TryGetStringField(TEXT("search"), Search))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("search must be a string"));
		}
		int32 Limit = 50;
		int32 Offset = 0;
		FString FieldError;
		if (!ReadInt(Params, TEXT("limit"), 50, 1, 200, Limit, FieldError)
			|| !ReadInt(Params, TEXT("offset"), 0, 0, MAX_int32, Offset, FieldError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FieldError);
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

		TArray<FMenuNodeType> Menu;
		if (!EnumerateMenuNodeTypes(Graph, Menu, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}

		TArray<FListedType> Listed;
		TSet<const UClass*> MenuClasses;
		for (const FMenuNodeType& Entry : Menu)
		{
			FListedType Row;
			Row.NodeType = Entry.NodeType;
			Row.ClassName = Entry.ClassName;
			Row.Class = Entry.Template->GetClass();
			Row.ClassPath = Row.Class->GetPathName();
			Row.Title = Entry.Title;
			Row.Category = Entry.Category;
			Row.bMenu = true;
			Row.Template = Entry.Template;
			MenuClasses.Add(Row.Class);
			Listed.Add(MoveTemp(Row));
		}

		if (!bRecommendedOnly)
		{
			TArray<UClass*> Derived;
			GetDerivedClasses(UCustomizableObjectNode::StaticClass(), Derived, true);
			TArray<FListedType> Extra;
			for (UClass* Class : Derived)
			{
				if (MenuClasses.Contains(Class) || !IsInstantiableNodeClass(Class, Graph))
				{
					continue;
				}
				FListedType Row;
				Row.ClassName = Class->GetName();
				Row.Class = Class;
				Row.ClassPath = Class->GetPathName();
				Row.Title = Class->GetDisplayNameText().ToString();
				Row.Category = TEXT("Other classes");
				Extra.Add(MoveTemp(Row));
			}
			Extra.Sort([](const FListedType& A, const FListedType& B) { return A.ClassName < B.ClassName; });
			Listed.Append(MoveTemp(Extra));
		}

		if (!Search.IsEmpty())
		{
			Listed.RemoveAll([&Search](const FListedType& Row)
			{
				return !(Row.ClassName.Contains(Search, ESearchCase::IgnoreCase)
					|| Row.Title.Contains(Search, ESearchCase::IgnoreCase)
					|| Row.Category.Contains(Search, ESearchCase::IgnoreCase)
					|| Row.NodeType.Contains(Search, ESearchCase::IgnoreCase));
			});
		}

		const int32 Total = Listed.Num();
		const int32 ClampedOffset = FMath::Clamp(Offset, 0, Total);
		const int32 Count = FMath::Min(Limit, Total - ClampedOffset);
		TArray<TSharedPtr<FJsonValue>> Rows;
		Rows.Reserve(Count);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			FListedType& Row = Listed[ClampedOffset + Index];

			// Class-level check: does a plain template of the class (what add_node class does) have valid pins?
			bool bClassRequires = false;
			FString Reason;
			UCustomizableObjectNode* ClassTemplate = NewObject<UCustomizableObjectNode>(GetTransientPackage(), Row.Class);
			ConstructNodeTemplate(ClassTemplate, bClassRequires, Reason);

			bool bEntryRequires = bClassRequires;
			UCustomizableObjectNode* PinSource = ClassTemplate;
			if (Row.bMenu)
			{
				ConstructNodeTemplate(Row.Template, bEntryRequires, Reason);
				PinSource = Row.Template;
			}
			// The editor's menu actions carry no tooltip; the node's own tooltip is only reliable once its pins exist.
			Row.Tooltip = PinSource->GetTooltipText().ToString();

			TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
			if (Row.bMenu)
			{
				Json->SetStringField(TEXT("node_type"), Row.NodeType);
			}
			Json->SetStringField(TEXT("class"), Row.ClassName);
			Json->SetStringField(TEXT("class_path"), Row.ClassPath);
			Json->SetStringField(TEXT("title"), Row.Title);
			Json->SetStringField(TEXT("category"), Row.Category);
			Json->SetStringField(TEXT("tooltip"), Row.Tooltip);
			Json->SetStringField(TEXT("source"), Row.bMenu ? TEXT("menu") : TEXT("class"));
			Json->SetBoolField(TEXT("self_initializing"), !bClassRequires);
			Json->SetBoolField(TEXT("instantiable"), !bEntryRequires);
			Json->SetArrayField(TEXT("inputs"), SummarizePins(PinSource, EGPD_Input));
			Json->SetArrayField(TEXT("outputs"), SummarizePins(PinSource, EGPD_Output));
			Rows.Add(MakeShared<FJsonValueObject>(Json));
			ClassTemplate->MarkAsGarbage();
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetArrayField(TEXT("node_types"), Rows);
		Data->SetNumberField(TEXT("total"), Total);
		Data->SetNumberField(TEXT("count"), Count);
		Data->SetNumberField(TEXT("returned_count"), Count);
		Data->SetNumberField(TEXT("offset"), ClampedOffset);
		Data->SetNumberField(TEXT("limit"), Limit);
		Data->SetBoolField(TEXT("recommended_only"), bRecommendedOnly);
		const bool bHasMore = ClampedOffset + Count < Total;
		Data->SetBoolField(TEXT("has_more"), bHasMore);
		if (bHasMore)
		{
			Data->SetNumberField(TEXT("next_offset"), ClampedOffset + Count);
		}
		else
		{
			Data->SetField(TEXT("next_offset"), MakeShared<FJsonValueNull>());
		}
		return FCortexCommandRouter::Success(Data);
	}
}
