#include "Operations/CortexAIQueryOps.h"

#include "AIGraphNode.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraph.h"
#include "EnvironmentQuery/EnvQuery.h"
#include "EnvironmentQuery/EnvQueryContext.h"
#include "EnvironmentQuery/EnvQueryGenerator.h"
#include "EnvironmentQuery/EnvQueryOption.h"
#include "EnvironmentQuery/EnvQueryTest.h"
#include "Operations/CortexAIAsset.h"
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

TSharedRef<FJsonObject> TestToJson(const UEnvQueryTest* Test, TSet<FString>& AllContexts)
{
	TSharedRef<FJsonObject> Json = QueryNodeToJson(Test, AllContexts);
	Json->SetStringField(TEXT("test_purpose"), EnumName(Test, TEXT("TestPurpose")));
	Json->SetStringField(TEXT("filter_type"), EnumName(Test, TEXT("FilterType")));
	Json->SetStringField(TEXT("scoring_equation"), EnumName(Test, TEXT("ScoringEquation")));
	Json->SetNumberField(TEXT("scoring_factor"), Test->ScoringFactor.DefaultValue);
	return Json;
}

/** Tests switched off in the editor exist only on the option's graph node; the runtime option omits them. */
TArray<TSharedPtr<FJsonValue>> DisabledTests(const UEnvQuery* Query, const UEnvQueryOption* Option, TSet<FString>& AllContexts)
{
	TArray<TSharedPtr<FJsonValue>> Result;
	const FObjectProperty* GraphProperty = FindFProperty<FObjectProperty>(UEnvQuery::StaticClass(), TEXT("EdGraph"));
	const UEdGraph* Graph = GraphProperty ? Cast<UEdGraph>(GraphProperty->GetObjectPropertyValue_InContainer(Query)) : nullptr;
	if (!Graph)
	{
		return Result;
	}
	for (const UEdGraphNode* GraphNode : Graph->Nodes)
	{
		const UAIGraphNode* OptionNode = Cast<UAIGraphNode>(GraphNode);
		if (!OptionNode || OptionNode->NodeInstance != Option)
		{
			continue;
		}
		for (const UAIGraphNode* TestNode : OptionNode->SubNodes)
		{
			const FBoolProperty* Enabled = TestNode ? FindFProperty<FBoolProperty>(TestNode->GetClass(), TEXT("bTestEnabled")) : nullptr;
			const UEnvQueryTest* Test = TestNode ? Cast<UEnvQueryTest>(TestNode->NodeInstance) : nullptr;
			if (Enabled && Test && !Enabled->GetPropertyValue_InContainer(TestNode))
			{
				Result.Add(MakeShared<FJsonValueObject>(TestToJson(Test, AllContexts)));
			}
		}
	}
	return Result;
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

	TSet<FString> AllContexts;
	TArray<TSharedPtr<FJsonValue>> Options;
	for (const UEnvQueryOption* Option : Query->GetOptions())
	{
		if (!Option)
		{
			continue;
		}
		TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetNumberField(TEXT("index"), Options.Num());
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
				Tests.Add(MakeShared<FJsonValueObject>(TestToJson(Test, AllContexts)));
			}
		}
		Json->SetArrayField(TEXT("tests"), Tests);
		Json->SetArrayField(TEXT("disabled_tests"), DisabledTests(Query, Option, AllContexts));
		Options.Add(MakeShared<FJsonValueObject>(Json));
	}

	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Query->GetPathName());
	Data->SetArrayField(TEXT("options"), Options);
	Data->SetArrayField(TEXT("contexts"), Strings(AllContexts));
	return FCortexCommandRouter::Success(Data);
}
