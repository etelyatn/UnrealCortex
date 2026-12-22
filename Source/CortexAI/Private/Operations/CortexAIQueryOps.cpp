#include "Operations/CortexAIQueryOps.h"

#include "AIGraph.h"
#include "AIGraphNode.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexEngineCompat.h"
#include "CortexSerializer.h"
#include "DataProviders/AIDataProvider.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraph/EdGraphSchema.h"
#include "EnvironmentQuery/EnvQuery.h"
#include "EnvironmentQuery/EnvQueryContext.h"
#include "EnvironmentQuery/EnvQueryGenerator.h"
#include "EnvironmentQuery/EnvQueryOption.h"
#include "EnvironmentQuery/EnvQueryTest.h"
#include "EnvironmentQuery/EnvQueryTypes.h"
#include "EnvironmentQuery/Generators/EnvQueryGenerator_Composite.h"
#include "Operations/CortexAIAsset.h"
#include "ScopedTransaction.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"

namespace
{
/**
 * Context classes named by any TSubclassOf<UEnvQueryContext> of an object, including inside structs, arrays
 * and subobjects (a composite generator holds its generators that way).
 */
struct FContextWalk
{
	const UObject* Owner;
	TSet<FString>& Out;
	TSet<const UObject*> Visited;

	void Fields(const UStruct* Struct, const void* Container)
	{
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			for (int32 Index = 0; Index < It->ArrayDim; ++Index)
			{
				Value(*It, It->ContainerPtrToValuePtr<void>(Container, Index));
			}
		}
	}

	void Value(const FProperty* Property, const void* Data)
	{
		if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
		{
			const UClass* Context = Cast<UClass>(ClassProperty->GetObjectPropertyValue(Data));
			if (Context && ClassProperty->MetaClass && ClassProperty->MetaClass->IsChildOf(UEnvQueryContext::StaticClass()))
			{
				Out.Add(Context->GetPathName());
			}
		}
		else if (const FObjectProperty* ObjectProperty = CastField<FObjectProperty>(Property))
		{
			const UObject* Inner = ObjectProperty->GetObjectPropertyValue(Data);
			// Generators are subobjects of the query or of the composite that lists them.
			if (Inner && Inner->IsIn(Owner->GetOutermost()) && Inner->IsA<UEnvQueryGenerator>() && !Visited.Contains(Inner))
			{
				Visited.Add(Inner);
				Fields(Inner->GetClass(), Inner);
			}
		}
		else if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			Fields(StructProperty->Struct, Data);
		}
		else if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			FScriptArrayHelper Helper(ArrayProperty, Data);
			for (int32 Index = 0; Index < Helper.Num(); ++Index)
			{
				Value(ArrayProperty->Inner, Helper.GetRawPtr(Index));
			}
		}
	}
};

TArray<TSharedPtr<FJsonValue>> Strings(const TSet<FString>& Values)
{
	TArray<FString> Sorted = Values.Array();
	Sorted.Sort();
	TArray<TSharedPtr<FJsonValue>> Result;
	for (const FString& Value : Sorted)
	{
		Result.Add(MakeShared<FJsonValueString>(Value));
	}
	return Result;
}

/** Class, name, non-default properties and contexts of a generator or test. */
TSharedRef<FJsonObject> QueryNodeToJson(const UObject* Node, TSet<FString>& AllContexts)
{
	TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetStringField(TEXT("class"), Node->GetClass()->GetName());
	Json->SetStringField(TEXT("class_path"), Node->GetClass()->GetPathName());
	Json->SetObjectField(TEXT("properties"), CortexAI::EditedProperties(Node, false));

	TSet<FString> Contexts;
	FContextWalk{ Node, Contexts, {} }.Fields(Node->GetClass(), Node);
	AllContexts.Append(Contexts);
	Json->SetArrayField(TEXT("contexts"), Strings(Contexts));
	return Json;
}

FString EnumName(const UObject* Object, const TCHAR* Field)
{
	const FByteProperty* Property = FindFProperty<FByteProperty>(Object->GetClass(), Field);
	return Property && Property->Enum
		? Property->Enum->GetNameStringByValue(Property->GetPropertyValue_InContainer(Object))
		: FString();
}

/** EQS graph classes are not exported by their module, and the plugin may be disabled. */
UClass* QueryGraphClass(const TCHAR* Name)
{
	return FindObject<UClass>(nullptr, *(FString(TEXT("/Script/EnvironmentQueryEditor.")) + Name));
}

UAIGraphNode* QueryRootNode(const UAIGraph* Graph)
{
	const UClass* RootClass = QueryGraphClass(TEXT("EnvironmentQueryGraphNode_Root"));
	if (Graph && RootClass)
	{
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node && Node->IsA(RootClass))
			{
				return Cast<UAIGraphNode>(Node);
			}
		}
	}
	return nullptr;
}

/** Option nodes linked to the root in the order the engine compiles them. */
TArray<UAIGraphNode*> QueryOptionNodes(const UAIGraph* Graph)
{
	TArray<UAIGraphNode*> Result;
	const UAIGraphNode* Root = QueryRootNode(Graph);
	if (const UEdGraphPin* Pin = Root ? Root->GetOutputPin() : nullptr)
	{
		for (const UEdGraphPin* Linked : Pin->LinkedTo)
		{
			if (UAIGraphNode* Node = Cast<UAIGraphNode>(Linked->GetOwningNode()))
			{
				Result.Add(Node);
			}
		}
	}
	Result.StableSort([](const UAIGraphNode& A, const UAIGraphNode& B) { return A.NodePosX < B.NodePosX; });
	return Result;
}

FString QueryNodeId(const UAIGraphNode* Node)
{
	return Node->NodeGuid.ToString(EGuidFormats::DigitsWithHyphens);
}

/** OptionNode is null for a query without a graph; Index then is the position among the runtime tests. */
TSharedRef<FJsonObject> TestToJson(
	const UEnvQueryTest* Test, int32 Index, const UAIGraphNode* OptionNode, TSet<FString>& AllContexts)
{
	TSharedRef<FJsonObject> Json = QueryNodeToJson(Test, AllContexts);
	const int32 Position = OptionNode
		? OptionNode->SubNodes.IndexOfByPredicate([Test](const UAIGraphNode* Node) { return Node && Node->NodeInstance == Test; })
		: INDEX_NONE;
	Json->SetNumberField(TEXT("index"), Position == INDEX_NONE ? Index : Position);
	if (Position != INDEX_NONE)
	{
		Json->SetStringField(TEXT("node_id"), QueryNodeId(OptionNode->SubNodes[Position]));
	}
	Json->SetStringField(TEXT("test_purpose"), EnumName(Test, TEXT("TestPurpose")));
	Json->SetStringField(TEXT("filter_type"), EnumName(Test, TEXT("FilterType")));
	Json->SetStringField(TEXT("scoring_equation"), EnumName(Test, TEXT("ScoringEquation")));
	Json->SetNumberField(TEXT("scoring_factor"), Test->ScoringFactor.DefaultValue);
	return Json;
}

/** Tests switched off in the editor exist only on the option's graph node; the runtime option omits them. */
TArray<TSharedPtr<FJsonValue>> DisabledTests(const UAIGraphNode* OptionNode, TSet<FString>& AllContexts)
{
	TArray<TSharedPtr<FJsonValue>> Result;
	for (int32 Index = 0; OptionNode && Index < OptionNode->SubNodes.Num(); ++Index)
	{
		const UAIGraphNode* TestNode = OptionNode->SubNodes[Index];
		const FBoolProperty* Enabled = TestNode ? FindFProperty<FBoolProperty>(TestNode->GetClass(), TEXT("bTestEnabled")) : nullptr;
		const UEnvQueryTest* Test = TestNode ? Cast<UEnvQueryTest>(TestNode->NodeInstance) : nullptr;
		if (Enabled && Test && !Enabled->GetPropertyValue_InContainer(TestNode))
		{
			Result.Add(MakeShared<FJsonValueObject>(TestToJson(Test, Index, OptionNode, AllContexts)));
		}
	}
	return Result;
}

TSharedRef<FJsonObject> OptionToJson(
	const UEnvQueryOption* Option, int32 Index, const UAIGraphNode* OptionNode, TSet<FString>& AllContexts)
{
	TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetNumberField(TEXT("index"), Index);
	if (OptionNode)
	{
		Json->SetStringField(TEXT("node_id"), QueryNodeId(OptionNode));
	}
	if (Option->Generator)
	{
		TSharedRef<FJsonObject> Generator = QueryNodeToJson(Option->Generator, AllContexts);
		Generator->SetStringField(TEXT("name"), Option->Generator->OptionName);
		Json->SetObjectField(TEXT("generator"), Generator);
	}
	TArray<TSharedPtr<FJsonValue>> Tests;
	for (const UEnvQueryTest* Test : Option->Tests)
	{
		if (Test)
		{
			Tests.Add(MakeShared<FJsonValueObject>(TestToJson(Test, Tests.Num(), OptionNode, AllContexts)));
		}
	}
	Json->SetArrayField(TEXT("tests"), Tests);
	Json->SetArrayField(TEXT("disabled_tests"), DisabledTests(OptionNode, AllContexts));
	return Json;
}

/** The generator of an option node or the test of a test node; null when its class is missing. */
UEnvQueryNode* QueryNodeInstance(const UAIGraphNode* Node)
{
	const UEnvQueryOption* Option = Cast<UEnvQueryOption>(Node->NodeInstance);
	return Option ? Option->Generator.Get() : Cast<UEnvQueryNode>(Node->NodeInstance);
}

TSharedPtr<FJsonValue> NormalizeQueryValue(const FProperty* Property, const TSharedPtr<FJsonValue>& Value, FString& OutProblem);

TSharedRef<FJsonObject> NormalizeQueryFields(const UStruct* Struct, const FJsonObject& Fields, FString& OutProblem)
{
	TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
	bool bTraceChannel = false;
	for (const auto& Pair : Fields.Values)
	{
		const FString Name = CortexEngineCompat::JsonKeyToString(Pair.Key);
		const FProperty* Property = Struct->FindPropertyByName(FName(*Name));
		if (Property && Struct->IsA<UClass>()
			&& (!Property->HasAnyPropertyFlags(CPF_Edit) || Property->HasAnyPropertyFlags(CPF_EditConst)))
		{
			// Readback of a nested object includes engine-derived state such as ItemType; a caller must not set it.
			continue;
		}
		Result->SetField(Name, Property ? NormalizeQueryValue(Property, Pair.Value, OutProblem) : Pair.Value);
		bTraceChannel |= Property && Struct == FEnvTraceData::StaticStruct()
			&& Property->GetFName() == GET_MEMBER_NAME_CHECKED(FEnvTraceData, TraceChannel);
	}
	if (bTraceChannel)
	{
		// Makes OnPostLoad derive SerializedChannel from TraceChannel instead of the other way round.
		Result->SetNumberField(TEXT("VersionNum"), 0);
	}
	return Result;
}

/**
 * Rewrites a requested value into what the serializer takes: class names become checked class paths (the
 * serializer would store a class of any family), and a literal for a data provider value becomes its default
 * without a binding. Leaves malformed values to the serializer.
 */
TSharedPtr<FJsonValue> NormalizeQueryValue(const FProperty* Property, const TSharedPtr<FJsonValue>& Value, FString& OutProblem)
{
	auto ResolveClassPath = [&OutProblem, Property](const FString& Name, const UClass* Base, bool bAllowAbstract) -> FString
	{
		const UClass* Class = CortexAI::ResolveClass(Name, Base, bAllowAbstract);
		if (!Class)
		{
			OutProblem = FString::Printf(TEXT("'%s' is not a usable %s class for '%s'"), *Name, *Base->GetName(), *Property->GetName());
		}
		return GetPathNameSafe(Class);
	};

	const bool bNamesObject = Value->Type == EJson::String && !Value->AsString().IsEmpty() && Value->AsString() != TEXT("None");
	const FStructProperty* Struct = CastField<FStructProperty>(Property);
	if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
	{
		if (bNamesObject)
		{
			// Read as the editor's class picker does: the bare specifier has an empty value.
			const FString* AllowAbstract = Property->FindMetaData(TEXT("AllowAbstract"));
			return MakeShared<FJsonValueString>(ResolveClassPath(
				Value->AsString(), ClassProperty->MetaClass, AllowAbstract && (AllowAbstract->IsEmpty() || AllowAbstract->ToBool())));
		}
	}
	else if (Struct && Value->Type == EJson::Object)
	{
		return MakeShared<FJsonValueObject>(NormalizeQueryFields(Struct->Struct, *Value->AsObject(), OutProblem));
	}
	else if (Struct && !Value->IsNull() && Struct->Struct->IsChildOf(FAIDataProviderValue::StaticStruct()))
	{
		TSharedRef<FJsonObject> Literal = MakeShared<FJsonObject>();
		Literal->SetField(TEXT("DefaultValue"), Value);
		Literal->SetField(GET_MEMBER_NAME_STRING_CHECKED(FAIDataProviderValue, DataBinding), MakeShared<FJsonValueNull>());
		Literal->SetStringField(GET_MEMBER_NAME_STRING_CHECKED(FAIDataProviderValue, DataField), TEXT("None"));
		return MakeShared<FJsonValueObject>(Literal);
	}
	else if (const FArrayProperty* Array = CastField<FArrayProperty>(Property))
	{
		if (Value->Type == EJson::Array)
		{
			TArray<TSharedPtr<FJsonValue>> Elements;
			for (const TSharedPtr<FJsonValue>& Element : Value->AsArray())
			{
				Elements.Add(NormalizeQueryValue(Array->Inner, Element, OutProblem));
			}
			return MakeShared<FJsonValueArray>(Elements);
		}
	}
	else if (const FObjectProperty* ObjectProperty = CastField<FObjectProperty>(Property))
	{
		FString ClassName;
		if (Property->HasAllPropertyFlags(CPF_InstancedReference) && bNamesObject)
		{
			// A path would share another node's subobject, or make a composite contain itself.
			OutProblem = FString::Printf(TEXT("'%s' takes an object with _class, not a path"), *Property->GetName());
		}
		else if (Property->HasAllPropertyFlags(CPF_InstancedReference) && Value->Type == EJson::Object
			&& Value->AsObject()->TryGetStringField(TEXT("_class"), ClassName))
		{
			TSharedRef<FJsonObject> Instance = MakeShared<FJsonObject>();
			const FString ClassPath = ResolveClassPath(ClassName, ObjectProperty->PropertyClass, false);
			Instance->SetStringField(TEXT("_class"), ClassPath);
			const TSharedPtr<FJsonObject>* Fields = nullptr;
			const UClass* Class = OutProblem.IsEmpty() ? FindObject<UClass>(nullptr, *ClassPath) : nullptr;
			if (Class && Value->AsObject()->TryGetObjectField(TEXT("properties"), Fields))
			{
				Instance->SetObjectField(TEXT("properties"), NormalizeQueryFields(Class, **Fields, OutProblem));
			}
			return MakeShared<FJsonValueObject>(Instance);
		}
	}
	return Value;
}

void NotifyQueryPropertyChanged(UEnvQueryNode* Node, FProperty* Property)
{
	FPropertyChangedEvent Event(Property);
	Event.MemberProperty = Property;
	Node->PostEditChangeProperty(Event);
}

/**
 * Brings a node into the state a reload would leave it in. Existing holds the subobjects it had before the
 * edit: newer nested generators come from the serializer, which neither versions nor notifies them.
 * Returns what is wrong with a requested trace channel, or an empty string.
 */
FString SettleQueryNode(UEnvQueryNode* Node, const TSet<UObject*>& Existing, const TSet<FName>& Requested)
{
	TArray<UEnvQueryNode*> Changed = { Node };
	TArray<UObject*> Owned;
	GetObjectsWithOuter(Node, Owned);
	for (UObject* Object : Owned)
	{
		if (!IsValid(Object) || Existing.Contains(Object))
		{
			continue;
		}
		Object->SetFlags(RF_Transactional);
		if (UEnvQueryNode* Nested = Cast<UEnvQueryNode>(Object))
		{
			Changed.Add(Nested);
			Nested->UpdateNodeVersion();
			for (TFieldIterator<FProperty> It(Nested->GetClass()); It; ++It)
			{
				if (It->HasAnyPropertyFlags(CPF_Edit) && !It->Identical_InContainer(Nested, Nested->GetClass()->GetDefaultObject()))
				{
					NotifyQueryPropertyChanged(Nested, *It);
				}
			}
		}
	}
	for (UEnvQueryNode* Member : Changed)
	{
		for (TFieldIterator<FStructProperty> It(Member->GetClass()); It; ++It)
		{
			if (It->Struct != FEnvTraceData::StaticStruct())
			{
				continue;
			}
			FEnvTraceData* Trace = It->ContainerPtrToValuePtr<FEnvTraceData>(Member);
			Trace->OnPostLoad();
			if (Trace->TraceChannel == TraceTypeQuery_MAX && (Member != Node || Requested.Contains(It->GetFName())))
			{
				return FString::Printf(TEXT("The project has no such trace channel for '%s'"), *It->GetName());
			}
		}
	}
	return FString();
}

/**
 * Derives the item types of a composite from its generators, nested composites first because the engine only
 * ever does the outermost. Returns why the engine could not run it, or an empty string.
 */
FString VerifyComposite(UEnvQueryGenerator_Composite* Composite)
{
	for (UEnvQueryGenerator* Generator : Composite->Generators)
	{
		// VerifyItemTypes asserts on these, here and whenever the graph compiles.
		if (Generator && Generator->CanRunAsync())
		{
			return TEXT("Composite generators cannot hold async generators");
		}
		UEnvQueryGenerator_Composite* Nested = Cast<UEnvQueryGenerator_Composite>(Generator);
		const FString Problem = Nested ? VerifyComposite(Nested) : FString();
		if (!Problem.IsEmpty())
		{
			return Problem;
		}
	}
	Composite->VerifyItemTypes();
	return Composite->bHasMatchingItemType ? FString()
		: FString(TEXT("Nested generators must produce the same item type, or set bAllowDifferentItemTypes with ForcedItemType"));
}

/** Assigns JSON values to editable node properties. Run on a scratch copy first: a refusal must not reach the asset. */
bool ApplyQueryProperties(UEnvQueryNode* Node, const FJsonObject& Properties, FCortexCommandResult& OutError)
{
	auto Refuse = [&OutError](const FString& Message)
	{
		OutError = CortexAI::Fail(CortexErrorCodes::InvalidPropertyValue, Message);
		return false;
	};
	const FName FilterType = GET_MEMBER_NAME_CHECKED(UEnvQueryTest, FilterType);
	const FName ScoringEquation = GET_MEMBER_NAME_CHECKED(UEnvQueryTest, ScoringEquation);

	TArray<TPair<FProperty*, TSharedPtr<FJsonValue>>> Values;
	TSet<FName> Requested;
	for (const auto& Pair : Properties.Values)
	{
		const FString Name = CortexEngineCompat::JsonKeyToString(Pair.Key);
		// EditDefaultsOnly included: the EQS editor edits those on the node itself.
		FProperty* Property = FindFProperty<FProperty>(Node->GetClass(), *Name);
		if (!Property || !Property->HasAnyPropertyFlags(CPF_Edit) || Property->HasAnyPropertyFlags(CPF_EditConst))
		{
			OutError = CortexAI::Fail(CortexErrorCodes::InvalidPropertyPath,
				FString::Printf(TEXT("%s has no editable property '%s'"), *Node->GetClass()->GetName(), *Name));
			return false;
		}
		FString Problem;
		Values.Emplace(Property, NormalizeQueryValue(Property, Pair.Value, Problem));
		Requested.Add(Property->GetFName());
		if (!Problem.IsEmpty())
		{
			return Refuse(Problem);
		}
	}
	// Last, because a test's own mode property resets both.
	Values.StableSort([FilterType, ScoringEquation](const auto& A, const auto& B)
	{
		auto IsLast = [FilterType, ScoringEquation](const FProperty* Property)
		{
			return Property->GetFName() == FilterType || Property->GetFName() == ScoringEquation;
		};
		return !IsLast(A.Key) && IsLast(B.Key);
	});

	TArray<UObject*> Owned;
	GetObjectsWithOuter(Node, Owned);
	const TSet<UObject*> Existing(Owned);
	for (const TPair<FProperty*, TSharedPtr<FJsonValue>>& Pair : Values)
	{
		TArray<FString> Warnings;
		Node->PreEditChange(Pair.Key);
		const bool bAssigned = FCortexSerializer::JsonToProperty(
			Pair.Value, Pair.Key, Pair.Key->ContainerPtrToValuePtr<void>(Node), Node, Warnings);
		if (!bAssigned || !Warnings.IsEmpty())
		{
			return Refuse(FString::Printf(TEXT("Cannot set '%s': %s"), *Pair.Key->GetName(),
				Warnings.IsEmpty() ? TEXT("unsupported value") : *FString::Join(Warnings, TEXT("; "))));
		}
		NotifyQueryPropertyChanged(Node, Pair.Key);
	}
	const FString TraceProblem = SettleQueryNode(Node, Existing, Requested);
	if (!TraceProblem.IsEmpty())
	{
		return Refuse(TraceProblem);
	}

	if (const UEnvQueryTest* Test = Cast<UEnvQueryTest>(Node))
	{
		const bool bFloat = Test->GetWorkOnFloatValues();
		if (Requested.Contains(FilterType) && bFloat == (Test->FilterType == EEnvTestFilterType::Match))
		{
			return Refuse(bFloat ? TEXT("FilterType Match is for bool tests; use Minimum, Maximum or Range")
				: TEXT("This test yields a bool; FilterType must be Match"));
		}
		if (Requested.Contains(ScoringEquation) && !bFloat && Test->ScoringEquation != EEnvTestScoreEquation::Constant)
		{
			return Refuse(TEXT("This test yields a bool; ScoringEquation must be Constant"));
		}
	}
	UEnvQueryGenerator_Composite* Composite = Cast<UEnvQueryGenerator_Composite>(Node);
	if (Composite && (Requested.Contains(GET_MEMBER_NAME_CHECKED(UEnvQueryGenerator_Composite, Generators))
		|| Requested.Contains(TEXT("bAllowDifferentItemTypes"))
		|| Requested.Contains(GET_MEMBER_NAME_CHECKED(UEnvQueryGenerator_Composite, ForcedItemType))))
	{
		const FString Problem = VerifyComposite(Composite);
		if (!Problem.IsEmpty())
		{
			return Refuse(Problem);
		}
	}
	return true;
}

/** Whether compiling this generator fails a check in the engine. The details panel lets a user get there. */
bool AssertsOnCompile(const UEnvQueryNode* Node)
{
	const UEnvQueryGenerator_Composite* Composite = Cast<UEnvQueryGenerator_Composite>(Node);
	return Composite && !Composite->bAllowDifferentItemTypes && Composite->Generators.ContainsByPredicate(
		[](const UEnvQueryGenerator* Generator) { return Generator && Generator->CanRunAsync(); });
}

/** An addressed graph node. Option is the node itself or the option holding the test. */
struct FQueryRef
{
	UAIGraphNode* Node = nullptr;
	UAIGraphNode* Option = nullptr;
};

struct FQueryWrite
{
	UEnvQuery* Query = nullptr;
	UAIGraph* Graph = nullptr;
	bool bDryRun = false;
	bool bSave = false;

	bool Open(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
	{
		Query = CortexAI::LoadAsset<UEnvQuery>(Params, OutError);
		if (!Query || !CortexAI::CheckWrite(Query, Params, OutError))
		{
			return false;
		}
		bDryRun = CortexAI::GetBool(Params, TEXT("dry_run"));
		bSave = CortexAI::GetBool(Params, TEXT("save"));
		Graph = Cast<UAIGraph>(Query->EdGraph);
		const TCHAR* Problem = !QueryGraphClass(TEXT("EnvironmentQueryGraph"))
			? TEXT("Enable the EnvironmentQueryEditor plugin to author queries")
			: Graph && !QueryRootNode(Graph) ? TEXT("Query graph has no Root node")
			: !GraphHoldsRuntime() ? TEXT("The query has options or tests without an editor graph node; open it in the EQS editor and save it first")
			: nullptr;
		if (Problem)
		{
			OutError = CortexAI::Fail(CortexErrorCodes::InvalidOperation, Problem);
			return false;
		}
		return true;
	}

	/** Compiling rebuilds the runtime options from the graph and would drop anything only they have. */
	bool GraphHoldsRuntime() const
	{
		const TArray<UAIGraphNode*> Options = QueryOptionNodes(Graph);
		for (const UEnvQueryOption* Option : Query->GetOptions())
		{
			if (!Option || !Option->Generator)
			{
				continue;
			}
			UAIGraphNode* const* Node = Options.FindByPredicate([Option](const UAIGraphNode* Candidate) { return Candidate->NodeInstance == Option; });
			if (!Node)
			{
				return false;
			}
			for (const UEnvQueryTest* Test : Option->Tests)
			{
				if (Test && !(*Node)->SubNodes.ContainsByPredicate([Test](const UAIGraphNode* Sub) { return Sub && Sub->NodeInstance == Test; }))
				{
					return false;
				}
			}
		}
		return true;
	}

	bool Find(
		const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, bool bOptions, bool bTests,
		FQueryRef& Out, FCortexCommandResult& OutError) const
	{
		FString Id;
		if (!CortexAI::GetString(Params, Field, Id, OutError))
		{
			return false;
		}
		FGuid Guid;
		if (FGuid::Parse(Id, Guid))
		{
			for (UAIGraphNode* Option : QueryOptionNodes(Graph))
			{
				if (bOptions && Option->NodeGuid == Guid)
				{
					Out = { Option, Option };
					return true;
				}
				for (UAIGraphNode* Test : Option->SubNodes)
				{
					if (bTests && Test && Test->NodeGuid == Guid)
					{
						Out = { Test, Option };
						return true;
					}
				}
			}
		}
		OutError = CortexAI::Fail(CortexErrorCodes::NodeNotFound, FString::Printf(TEXT("No %s with id: %s"),
			bOptions && bTests ? TEXT("option or test") : bOptions ? TEXT("option") : TEXT("test"), *Id));
		return false;
	}

	/** Refuses while an option would crash the compile. Repaired is the option this write removes or fixes, if any. */
	bool CheckCompiles(const UAIGraphNode* Repaired, FCortexCommandResult& OutError) const
	{
		for (const UAIGraphNode* Option : QueryOptionNodes(Graph))
		{
			if (Option != Repaired && AssertsOnCompile(QueryNodeInstance(Option)))
			{
				OutError = CortexAI::Fail(CortexErrorCodes::InvalidOperation, FString::Printf(
					TEXT("The composite generator of option %s holds an async generator, which the engine cannot compile; replace its Generators or remove the option first"),
					*QueryNodeId(Option)));
				return false;
			}
		}
		return true;
	}

	/**
	 * Records everything a compile may touch, first creating the graph the asset editor would. Compiling
	 * changes every option, test and composite generator without recording them. Call inside a transaction.
	 */
	void Begin()
	{
		Query->Modify();
		if (!Graph)
		{
			// Built unrecorded, then recorded once complete; see FTreeWrite::EnsureGraph.
			TGuardValue<ITransaction*> NotRecorded(GUndo, nullptr);
			Graph = NewObject<UAIGraph>(Query, QueryGraphClass(TEXT("EnvironmentQueryGraph")), NAME_None, RF_Transactional);
			Query->EdGraph = Graph;
			Graph->GetSchema()->CreateDefaultNodesForGraph(*Graph);
			Graph->OnCreated();
		}
		Graph->Modify();

		auto Record = [](UObject* Object)
		{
			if (IsValid(Object))
			{
				Object->SetFlags(RF_Transactional);
				Object->Modify();
			}
		};
		auto RecordNode = [&Record](UAIGraphNode* Node)
		{
			Record(Node);
			UEnvQueryNode* Instance = Node ? QueryNodeInstance(Node) : nullptr;
			if (Instance)
			{
				Record(Node->NodeInstance);
				Record(Instance);
				TArray<UObject*> Owned;
				GetObjectsWithOuter(Instance, Owned);
				for (UObject* Object : Owned)
				{
					Record(Object);
				}
			}
		};
		for (UEdGraphNode* GraphNode : Graph->Nodes)
		{
			if (UAIGraphNode* Node = Cast<UAIGraphNode>(GraphNode))
			{
				RecordNode(Node);
				for (UAIGraphNode* Sub : Node->SubNodes)
				{
					RecordNode(Sub);
				}
			}
		}
	}

	/** Regenerates the runtime options from the edited graph. Call inside the write transaction. */
	void Compile()
	{
		Graph->UpdateAsset();
		for (const UAIGraphNode* Option : QueryOptionNodes(Graph))
		{
			if (!Option->SubNodes.IsEmpty() && Option->SubNodes[0])
			{
				// The engine's test node recalculates the displayed weights of all its siblings here.
				Option->SubNodes[0]->InitializeInstance();
			}
		}
		Graph->NotifyGraphChanged();
		Query->MarkPackageDirty();
		FCortexEditorUtils::NotifyAssetModified(Query);
	}

	/** Adds the common response fields, saving first when requested. Guid adds that node's readback. */
	FCortexCommandResult Finish(const TSharedRef<FJsonObject>& Data, const FGuid& Guid = FGuid()) const
	{
		bool bSaved = false;
		if (!bDryRun && bSave)
		{
			FCortexCommandResult Error;
			if (!CortexAI::SaveAsset(Query, Error))
			{
				return Error;
			}
			bSaved = true;
		}
		if (Guid.IsValid())
		{
			Data->SetStringField(TEXT("node_id"), Guid.ToString(EGuidFormats::DigitsWithHyphens));
			TSet<FString> Contexts;
			const TArray<UAIGraphNode*> Options = QueryOptionNodes(Graph);
			for (int32 Index = 0; Index < Options.Num(); ++Index)
			{
				const UEnvQueryOption* Option = Cast<UEnvQueryOption>(Options[Index]->NodeInstance);
				if (Option && Options[Index]->NodeGuid == Guid)
				{
					Data->SetObjectField(TEXT("node"), OptionToJson(Option, Index, Options[Index], Contexts));
				}
				for (const UAIGraphNode* Sub : Options[Index]->SubNodes)
				{
					const UEnvQueryTest* Test = Sub && Sub->NodeGuid == Guid ? Cast<UEnvQueryTest>(Sub->NodeInstance) : nullptr;
					if (Test)
					{
						Data->SetObjectField(TEXT("node"), TestToJson(Test, 0, Options[Index], Contexts));
					}
				}
			}
		}
		Data->SetStringField(TEXT("asset_path"), Query->GetPathName());
		Data->SetBoolField(TEXT("dry_run"), bDryRun);
		Data->SetBoolField(TEXT("saved"), bSaved);
		Data->SetObjectField(TEXT("fingerprint"), CortexAI::MakeFingerprint(Query));
		return FCortexCommandRouter::Success(Data);
	}
};

/** The checked request of add_option or add_test. */
struct FQueryAddition
{
	UClass* Class = nullptr;
	int32 Index = 0;
	TSharedPtr<FJsonObject> Properties;

	/** Count is the number of siblings. Rehearses the properties on a scratch node. */
	bool Read(const TSharedPtr<FJsonObject>& Params, const UClass* Base, int32 Count, FCortexCommandResult& OutError)
	{
		FString ClassName;
		if (!CortexAI::GetString(Params, TEXT("class"), ClassName, OutError))
		{
			return false;
		}
		auto Refuse = [&OutError](const FString& Message)
		{
			OutError = CortexAI::Fail(CortexErrorCodes::InvalidValue, Message);
			return false;
		};
		Class = CortexAI::ResolveClass(ClassName, Base);
		if (!Class)
		{
			return Refuse(FString::Printf(TEXT("Not a usable %s class: %s"), *Base->GetName(), *ClassName));
		}
		Index = Count;
		if (Params->HasField(TEXT("index")) && (!Params->TryGetNumberField(TEXT("index"), Index) || Index < 0 || Index > Count))
		{
			return Refuse(FString::Printf(TEXT("index must be an integer from 0 to %d"), Count));
		}
		Properties = MakeShared<FJsonObject>();
		const TSharedPtr<FJsonObject>* Requested = nullptr;
		if (Params->HasField(TEXT("properties")))
		{
			if (!Params->TryGetObjectField(TEXT("properties"), Requested))
			{
				return Refuse(TEXT("properties must be an object"));
			}
			Properties = *Requested;
		}
		UEnvQueryNode* Scratch = NewObject<UEnvQueryNode>(GetTransientPackage(), Class);
		const bool bAccepted = ApplyQueryProperties(Scratch, *Properties, OutError);
		Scratch->MarkAsGarbage();
		return bAccepted;
	}
};

FCortexCommandResult RemoveQueryNode(const TSharedPtr<FJsonObject>& Params, bool bOption)
{
	FCortexCommandResult Error;
	FQueryWrite Write;
	FQueryRef Target;
	if (!Write.Open(Params, Error)
		|| !Write.Find(Params, bOption ? TEXT("option") : TEXT("test"), bOption, !bOption, Target, Error)
		|| !Write.CheckCompiles(bOption ? Target.Node : nullptr, Error))
	{
		return Error;
	}
	TArray<TSharedPtr<FJsonValue>> Removed = { MakeShared<FJsonValueString>(QueryNodeId(Target.Node)) };
	for (const UAIGraphNode* Sub : Target.Node->SubNodes)
	{
		if (Sub)
		{
			Removed.Add(MakeShared<FJsonValueString>(QueryNodeId(Sub)));
		}
	}
	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("removed_node_ids"), Removed);
	if (!Write.bDryRun)
	{
		FScopedTransaction Transaction(bOption
			? NSLOCTEXT("CortexAI", "RemoveOption", "Cortex: Remove EQS option")
			: NSLOCTEXT("CortexAI", "RemoveTest", "Cortex: Remove EQS test"));
		Write.Begin();
		if (bOption)
		{
			for (UEdGraphPin* Pin : Target.Node->Pins)
			{
				Pin->BreakAllPinLinks();
			}
			Target.Node->DestroyNode();
		}
		else
		{
			Target.Option->RemoveSubNode(Target.Node);
			// PostEditUndo also runs on redo and adds the node back to a parent it still names.
			Target.Node->ParentNode = nullptr;
		}
		Write.Compile();
	}
	return Write.Finish(Data);
}
}

FCortexCommandResult FCortexAIQueryOps::List(const TSharedPtr<FJsonObject>& Params)
{
	return CortexAI::ListAssets(Params, UEnvQuery::StaticClass(), TEXT("queries"));
}

FCortexCommandResult FCortexAIQueryOps::Get(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	UEnvQuery* Query = CortexAI::LoadAsset<UEnvQuery>(Params, Error);
	if (!Query)
	{
		return Error;
	}

	const UAIGraph* Graph = Cast<UAIGraph>(Query->EdGraph);
	const TArray<UAIGraphNode*> OptionNodes = QueryOptionNodes(Graph);
	TSet<FString> AllContexts;
	TArray<TSharedPtr<FJsonValue>> Options;
	for (const UEnvQueryOption* Option : Query->GetOptions())
	{
		if (!Option)
		{
			continue;
		}
		const int32 Position = OptionNodes.IndexOfByPredicate([Option](const UAIGraphNode* Node) { return Node->NodeInstance == Option; });
		Options.Add(MakeShared<FJsonValueObject>(OptionToJson(
			Option, Position == INDEX_NONE ? Options.Num() : Position,
			Position == INDEX_NONE ? nullptr : OptionNodes[Position], AllContexts)));
	}

	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Query->GetPathName());
	Data->SetBoolField(TEXT("has_graph"), Graph != nullptr);
	Data->SetArrayField(TEXT("options"), Options);
	Data->SetArrayField(TEXT("contexts"), Strings(AllContexts));
	Data->SetObjectField(TEXT("fingerprint"), CortexAI::MakeFingerprint(Query));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexAIQueryOps::AddOption(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FQueryWrite Write;
	FQueryAddition Addition;
	if (!Write.Open(Params, Error)
		|| !Addition.Read(Params, UEnvQueryGenerator::StaticClass(), QueryOptionNodes(Write.Graph).Num(), Error)
		|| !Write.CheckCompiles(nullptr, Error))
	{
		return Error;
	}
	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("class"), Addition.Class->GetPathName());
	if (Write.bDryRun)
	{
		return Write.Finish(Data);
	}

	FGuid Guid;
	{
		FScopedTransaction Transaction(NSLOCTEXT("CortexAI", "AddOption", "Cortex: Add EQS option"));
		Write.Begin();
		UAIGraphNode* Root = QueryRootNode(Write.Graph);
		TArray<UAIGraphNode*> Options = QueryOptionNodes(Write.Graph);

		UAIGraphNode* Node = NewObject<UAIGraphNode>(
			Write.Graph, QueryGraphClass(TEXT("EnvironmentQueryGraphNode_Option")), NAME_None, RF_Transactional);
		UAIGraphNode::UpdateNodeClassDataFrom(Addition.Class, Node->ClassData);
		Write.Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->PostPlacedNewNode();
		Node->AllocateDefaultPins();
		Guid = Node->NodeGuid;

		// Option order is node X. Later options move only when they are in the way.
		constexpr int32 OptionSpacing = 500;
		constexpr int32 OptionDepth = 100;
		Node->NodePosY = Options.IsEmpty() ? Root->NodePosY + OptionDepth : Options[0]->NodePosY;
		Node->NodePosX = Options.IsEmpty() ? Root->NodePosX
			: Addition.Index == 0 ? Options[0]->NodePosX - OptionSpacing
			: Options[Addition.Index - 1]->NodePosX + OptionSpacing;
		if (Options.IsValidIndex(Addition.Index))
		{
			const int32 Shift = FMath::Max(0, Node->NodePosX + OptionSpacing - Options[Addition.Index]->NodePosX);
			for (int32 Index = Addition.Index; Index < Options.Num(); ++Index)
			{
				Options[Index]->NodePosX += Shift;
			}
		}
		Root->GetOutputPin()->MakeLinkTo(Node->GetInputPin());

		if (!ApplyQueryProperties(QueryNodeInstance(Node), *Addition.Properties, Error))
		{
			return Error;
		}
		Write.Compile();
	}
	return Write.Finish(Data, Guid);
}

FCortexCommandResult FCortexAIQueryOps::RemoveOption(const TSharedPtr<FJsonObject>& Params)
{
	return RemoveQueryNode(Params, true);
}

FCortexCommandResult FCortexAIQueryOps::AddTest(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FQueryWrite Write;
	FQueryRef Target;
	FQueryAddition Addition;
	if (!Write.Open(Params, Error) || !Write.Find(Params, TEXT("option"), true, false, Target, Error)
		|| !Addition.Read(Params, UEnvQueryTest::StaticClass(), Target.Option->SubNodes.Num(), Error)
		|| !Write.CheckCompiles(nullptr, Error))
	{
		return Error;
	}
	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("class"), Addition.Class->GetPathName());
	if (Write.bDryRun)
	{
		return Write.Finish(Data);
	}

	FGuid Guid;
	{
		FScopedTransaction Transaction(NSLOCTEXT("CortexAI", "AddTest", "Cortex: Add EQS test"));
		Write.Begin();
		UAIGraphNode* Node = NewObject<UAIGraphNode>(
			Write.Graph, QueryGraphClass(TEXT("EnvironmentQueryGraphNode_Test")), NAME_None, RF_Transactional);
		UAIGraphNode::UpdateNodeClassDataFrom(Addition.Class, Node->ClassData);
		Target.Option->AddSubNode(Node, Write.Graph);
		Target.Option->SubNodes.RemoveSingle(Node);
		Target.Option->SubNodes.Insert(Node, Addition.Index);
		Guid = Node->NodeGuid;

		if (!ApplyQueryProperties(QueryNodeInstance(Node), *Addition.Properties, Error))
		{
			return Error;
		}
		Write.Compile();
	}
	return Write.Finish(Data, Guid);
}

FCortexCommandResult FCortexAIQueryOps::RemoveTest(const TSharedPtr<FJsonObject>& Params)
{
	return RemoveQueryNode(Params, false);
}

FCortexCommandResult FCortexAIQueryOps::SetNodeProperties(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FQueryWrite Write;
	FQueryRef Target;
	if (!Write.Open(Params, Error) || !Write.Find(Params, TEXT("node"), true, true, Target, Error))
	{
		return Error;
	}
	const TSharedPtr<FJsonObject>* Properties = nullptr;
	if (!Params->TryGetObjectField(TEXT("properties"), Properties) || (*Properties)->Values.IsEmpty())
	{
		return CortexAI::Fail(CortexErrorCodes::InvalidField, TEXT("properties must be a non-empty object"));
	}
	UEnvQueryNode* Instance = QueryNodeInstance(Target.Node);
	if (!Instance)
	{
		return CortexAI::Fail(CortexErrorCodes::InvalidOperation, TEXT("The node's class is missing"));
	}
	UEnvQueryNode* Scratch = DuplicateObject<UEnvQueryNode>(Instance, GetTransientPackage());
	const bool bAccepted = ApplyQueryProperties(Scratch, **Properties, Error);
	const bool bRepaired = Target.Node == Target.Option && !AssertsOnCompile(Scratch);
	Scratch->MarkAsGarbage();
	if (!bAccepted || !Write.CheckCompiles(bRepaired ? Target.Node : nullptr, Error))
	{
		return Error;
	}

	if (!Write.bDryRun)
	{
		FScopedTransaction Transaction(NSLOCTEXT("CortexAI", "SetQueryProperties", "Cortex: Set EQS node properties"));
		Write.Begin();
		if (!ApplyQueryProperties(Instance, **Properties, Error))
		{
			return Error;
		}
		Write.Compile();
	}
	return Write.Finish(MakeShared<FJsonObject>(), Target.Node->NodeGuid);
}
