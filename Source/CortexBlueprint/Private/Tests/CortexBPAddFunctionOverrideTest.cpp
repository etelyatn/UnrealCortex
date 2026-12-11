#include "Misc/AutomationTest.h"
#include "CortexBPAddFunctionOverrideTestTypes.h"
#include "CortexBPAdoptTestTypes.h"
#include "CortexBPCommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "K2Node_Event.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "UObject/Package.h"

/**
 * Issue 354: an overridable function with a return value must be implemented as an override
 * function graph bound to the parent declaration, not as a user function with no signature.
 * blueprint.add_function_override is the route; blueprint.add_function must refuse the name.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAddFunctionOverrideTest,
	"Cortex.Blueprint.AddFunctionOverride",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAddFunctionOverrideGuardsTest,
	"Cortex.Blueprint.AddFunctionOverrideGuards",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

namespace CortexBPAddFunctionOverrideTest
{
static const TCHAR* TestDirectory = TEXT("/Game/Temp/CortexBPTest_AddFunctionOverride");

static UBlueprint* CreateBlueprint(FCortexBPCommandHandler& Handler, const TCHAR* Name, UClass* ParentClass)
{
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("name"), Name);
	Params->SetStringField(TEXT("path"), TestDirectory);
	Params->SetStringField(TEXT("type"), TEXT("Actor"));
	if (ParentClass != nullptr)
	{
		Params->SetStringField(TEXT("parent_class"), ParentClass->GetPathName());
	}

	const FCortexCommandResult Result = Handler.Execute(TEXT("create"), Params);
	if (!Result.bSuccess || !Result.Data.IsValid())
	{
		return nullptr;
	}

	FString AssetPath;
	Result.Data->TryGetStringField(TEXT("asset_path"), AssetPath);
	if (AssetPath.IsEmpty())
	{
		return nullptr;
	}
	const FString ObjectPath = AssetPath.Contains(TEXT("."))
		? AssetPath
		: FString::Printf(TEXT("%s.%s"), *AssetPath, Name);
	UBlueprint* Blueprint = FindObject<UBlueprint>(nullptr, *ObjectPath);
	return Blueprint != nullptr ? Blueprint : LoadObject<UBlueprint>(nullptr, *ObjectPath);
}

static void Discard(UBlueprint* Blueprint)
{
	if (Blueprint == nullptr)
	{
		return;
	}
	if (UPackage* Package = Blueprint->GetOutermost())
	{
		Blueprint->ClearFlags(RF_Standalone);
		Blueprint->MarkAsGarbage();
		Package->ClearFlags(RF_Standalone);
		Package->MarkAsGarbage();
	}
}

static UEdGraph* FindFunctionGraph(UBlueprint* Blueprint, const FName Name)
{
	for (UEdGraph* Graph : Blueprint->FunctionGraphs)
	{
		if (Graph != nullptr && Graph->GetFName() == Name)
		{
			return Graph;
		}
	}
	return nullptr;
}

static UK2Node_FunctionEntry* FindEntryNode(const UEdGraph* Graph)
{
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (UK2Node_FunctionEntry* Entry = Cast<UK2Node_FunctionEntry>(Node))
		{
			return Entry;
		}
	}
	return nullptr;
}

static UK2Node_FunctionResult* FindResultNode(const UEdGraph* Graph)
{
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (UK2Node_FunctionResult* Result = Cast<UK2Node_FunctionResult>(Node))
		{
			return Result;
		}
	}
	return nullptr;
}

static UEdGraphPin* FindPin(const TArray<UEdGraphPin*>& Pins, const TCHAR* Name)
{
	for (UEdGraphPin* Pin : Pins)
	{
		if (Pin != nullptr && Pin->PinName.ToString() == Name)
		{
			return Pin;
		}
	}
	return nullptr;
}

static bool FindResponsePin(
	const TSharedPtr<FJsonObject>& Data,
	const TCHAR* Field,
	const TCHAR* PinName,
	FString& OutType,
	FString& OutDirection)
{
	const TArray<TSharedPtr<FJsonValue>>* Pins = nullptr;
	if (!Data.IsValid() || !Data->TryGetArrayField(Field, Pins) || Pins == nullptr)
	{
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Pins)
	{
		const TSharedPtr<FJsonObject> Pin = Value->AsObject();
		if (!Pin.IsValid())
		{
			continue;
		}
		FString Name;
		if (!Pin->TryGetStringField(TEXT("name"), Name) || Name != PinName)
		{
			continue;
		}
		Pin->TryGetStringField(TEXT("type"), OutType);
		Pin->TryGetStringField(TEXT("direction"), OutDirection);
		return true;
	}
	return false;
}

static UK2Node_Event* AddEventOverride(UBlueprint* Blueprint, const FName FunctionName, UClass* ParentClass)
{
	if (Blueprint->UbergraphPages.Num() == 0 || Blueprint->UbergraphPages[0] == nullptr)
	{
		return nullptr;
	}
	UEdGraph* Ubergraph = Blueprint->UbergraphPages[0];
	UK2Node_Event* EventNode = NewObject<UK2Node_Event>(Ubergraph);
	EventNode->EventReference.SetExternalMember(FunctionName, ParentClass);
	EventNode->bOverrideFunction = true;
	EventNode->NodePosX = 0;
	EventNode->NodePosY = 0;
	Ubergraph->AddNode(EventNode, false, false);
	EventNode->AllocateDefaultPins();
	return EventNode;
}

/** Reproduces the graph shape the defect left behind: a user function with no parent signature. */
static UEdGraph* AddShadowFunctionGraph(UBlueprint* Blueprint, const FName FunctionName)
{
	UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(
		Blueprint,
		FunctionName,
		UEdGraph::StaticClass(),
		UEdGraphSchema_K2::StaticClass());
	if (Graph == nullptr)
	{
		return nullptr;
	}
	FBlueprintEditorUtils::AddFunctionGraph<UClass>(Blueprint, Graph, true, nullptr);
	return Graph;
}
}

bool FCortexBPAddFunctionOverrideTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	using namespace CortexBPAddFunctionOverrideTest;

	FCortexBPCommandHandler Handler;
	UBlueprint* Blueprint = CreateBlueprint(Handler, TEXT("BP_OverrideParent"), ACortexBPOverrideParent::StaticClass());
	if (!TestNotNull(TEXT("override Blueprint created"), Blueprint))
	{
		Discard(Blueprint);
		return false;
	}

	const FString ObjectPath = Blueprint->GetPathName();
	const FName FunctionName(TEXT("ReceiveGetSomething"));
	const FString ParentClassPath = ACortexBPOverrideParent::StaticClass()->GetPathName();
	const int32 GraphsBefore = Blueprint->FunctionGraphs.Num();

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), ObjectPath);
		Params->SetStringField(TEXT("name"), FunctionName.ToString());

		const FCortexCommandResult Shadow = Handler.Execute(TEXT("add_function"), Params);
		TestFalse(TEXT("add_function refuses an overridable inherited name"), Shadow.bSuccess);
		TestEqual(TEXT("add_function refusal error code"), Shadow.ErrorCode, CortexErrorCodes::FunctionExists);
		TestTrue(TEXT("add_function refusal names the override route"),
			Shadow.ErrorMessage.Contains(TEXT("add_function_override")));
		if (TestTrue(TEXT("add_function refusal carries details"), Shadow.ErrorDetails.IsValid()))
		{
			FString DeclaringClass;
			FString SuggestedCommand;
			Shadow.ErrorDetails->TryGetStringField(TEXT("declaring_class"), DeclaringClass);
			Shadow.ErrorDetails->TryGetStringField(TEXT("suggested_command"), SuggestedCommand);
			TestEqual(TEXT("add_function refusal declaring class"), DeclaringClass, ParentClassPath);
			TestEqual(TEXT("add_function refusal suggested command"), SuggestedCommand,
				TEXT("blueprint.add_function_override"));
		}
		TestEqual(TEXT("add_function refusal creates no graph"), Blueprint->FunctionGraphs.Num(), GraphsBefore);
	}

	const FCortexCommandResult Override = [&Handler, &ObjectPath, &FunctionName]()
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), ObjectPath);
		Params->SetStringField(TEXT("name"), FunctionName.ToString());
		return Handler.Execute(TEXT("add_function_override"), Params);
	}();

	if (!TestTrue(TEXT("add_function_override succeeds"), Override.bSuccess)
		|| !TestTrue(TEXT("add_function_override returns data"), Override.Data.IsValid()))
	{
		Discard(Blueprint);
		return false;
	}

	const TSharedPtr<FJsonObject> Data = Override.Data;
	TestTrue(TEXT("added"), Data->GetBoolField(TEXT("added")));
	TestTrue(TEXT("override flag"), Data->GetBoolField(TEXT("override")));
	TestEqual(TEXT("function name"), Data->GetStringField(TEXT("name")), FunctionName.ToString());
	TestEqual(TEXT("graph name"), Data->GetStringField(TEXT("graph_name")), FunctionName.ToString());
	TestEqual(TEXT("parent class"), Data->GetStringField(TEXT("parent_class")), ParentClassPath);
	TestEqual(TEXT("parent function"), Data->GetStringField(TEXT("parent_function")), FunctionName.ToString());
	TestFalse(TEXT("parent class is not an interface"), Data->GetBoolField(TEXT("is_interface")));

	FString PinType;
	FString PinDirection;
	if (TestTrue(TEXT("entry pin Input reported"),
		FindResponsePin(Data, TEXT("entry_pins"), TEXT("Input"), PinType, PinDirection)))
	{
		TestEqual(TEXT("entry pin type"), PinType, AActor::StaticClass()->GetName());
		TestEqual(TEXT("entry pin direction"), PinDirection, TEXT("input"));
	}
	if (TestTrue(TEXT("result pin ReturnValue reported"),
		FindResponsePin(Data, TEXT("result_pins"), TEXT("ReturnValue"), PinType, PinDirection)))
	{
		TestEqual(TEXT("result pin type"), PinType, AActor::StaticClass()->GetName());
		TestEqual(TEXT("result pin direction"), PinDirection, TEXT("output"));
	}

	const TArray<TSharedPtr<FJsonValue>>* EntryPins = nullptr;
	if (TestTrue(TEXT("entry_pins is an array"),
		Data->TryGetArrayField(TEXT("entry_pins"), EntryPins) && EntryPins != nullptr))
	{
		TestEqual(TEXT("entry_pins excludes exec/self pins"), EntryPins->Num(), 1);
		if (EntryPins->Num() == 1)
		{
			FString EntryPinName;
			(*EntryPins)[0]->AsObject()->TryGetStringField(TEXT("name"), EntryPinName);
			TestEqual(TEXT("entry_pins carries only the parent input"), EntryPinName, TEXT("Input"));
		}
	}
	const TArray<TSharedPtr<FJsonValue>>* ResultPins = nullptr;
	if (TestTrue(TEXT("result_pins is an array"),
		Data->TryGetArrayField(TEXT("result_pins"), ResultPins) && ResultPins != nullptr))
	{
		TestEqual(TEXT("result_pins excludes exec pins"), ResultPins->Num(), 1);
		if (ResultPins->Num() == 1)
		{
			FString ResultPinName;
			(*ResultPins)[0]->AsObject()->TryGetStringField(TEXT("name"), ResultPinName);
			TestEqual(TEXT("result_pins carries only the parent return"), ResultPinName, TEXT("ReturnValue"));
		}
	}

	UEdGraph* Graph = FindFunctionGraph(Blueprint, FunctionName);
	if (TestNotNull(TEXT("override function graph created"), Graph))
	{
		UK2Node_FunctionEntry* Entry = FindEntryNode(Graph);
		if (TestNotNull(TEXT("override function entry created"), Entry))
		{
			TestEqual(TEXT("entry references the parent function"), Entry->FunctionReference.GetMemberName(), FunctionName);
			TestTrue(TEXT("entry references the declaring class"),
				Entry->FunctionReference.GetMemberParentClass() == ACortexBPOverrideParent::StaticClass());
			TestNotNull(TEXT("entry carries the parent input pin"), FindPin(Entry->Pins, TEXT("Input")));
		}
		UK2Node_FunctionResult* ResultNode = FindResultNode(Graph);
		if (TestNotNull(TEXT("override function result node created"), ResultNode))
		{
			TestNotNull(TEXT("result node carries the parent return pin"),
				FindPin(ResultNode->Pins, TEXT("ReturnValue")));
		}
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), ObjectPath);
		TestTrue(TEXT("override Blueprint compiles"), Handler.Execute(TEXT("compile"), Params).bSuccess);
	}

	TestTrue(TEXT("override Blueprint is up to date"),
		Blueprint->Status == BS_UpToDate || Blueprint->Status == BS_UpToDateWithWarnings);

	UFunction* GeneratedFunction = Blueprint->GeneratedClass != nullptr
		? Blueprint->GeneratedClass->FindFunctionByName(FunctionName)
		: nullptr;
	if (TestNotNull(TEXT("generated override function exists"), GeneratedFunction))
	{
		FProperty* ReturnProperty = GeneratedFunction->GetReturnProperty();
		if (TestNotNull(TEXT("generated override keeps the parent return property"), ReturnProperty))
		{
			TestEqual(TEXT("generated return property name"), ReturnProperty->GetName(), TEXT("ReturnValue"));
		}
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), ObjectPath);
		Params->SetStringField(TEXT("name"), TEXT("LocalHelper"));
		TestTrue(TEXT("a unique user function is still accepted"), Handler.Execute(TEXT("add_function"), Params).bSuccess);
	}

	Discard(Blueprint);
	return true;
}

bool FCortexBPAddFunctionOverrideGuardsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	using namespace CortexBPAddFunctionOverrideTest;

	FCortexBPCommandHandler Handler;
	UBlueprint* Guard = CreateBlueprint(Handler, TEXT("BP_OverrideGuard"), ACortexBPOverrideParent::StaticClass());
	UBlueprint* Shadow = CreateBlueprint(Handler, TEXT("BP_OverrideShadow"), ACortexBPOverrideParent::StaticClass());
	UBlueprint* Event = CreateBlueprint(Handler, TEXT("BP_OverrideEvent"), ACortexBPOverrideParent::StaticClass());
	UBlueprint* Interface = CreateBlueprint(Handler, TEXT("BP_OverrideInterface"), AActor::StaticClass());

	if (!TestNotNull(TEXT("guard Blueprint created"), Guard)
		|| !TestNotNull(TEXT("shadow Blueprint created"), Shadow)
		|| !TestNotNull(TEXT("event Blueprint created"), Event)
		|| !TestNotNull(TEXT("interface Blueprint created"), Interface))
	{
		Discard(Guard);
		Discard(Shadow);
		Discard(Event);
		Discard(Interface);
		return false;
	}

	const FName FunctionName(TEXT("ReceiveGetSomething"));
	const FString ParentClassPath = ACortexBPOverrideParent::StaticClass()->GetPathName();

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Guard->GetPathName());
		Params->SetStringField(TEXT("name"), FunctionName.ToString());
		TestTrue(TEXT("guard override succeeds"), Handler.Execute(TEXT("add_function_override"), Params).bSuccess);

		const FCortexCommandResult Duplicate = Handler.Execute(TEXT("add_function_override"), Params);
		TestFalse(TEXT("a second override is refused"), Duplicate.bSuccess);
		TestEqual(TEXT("duplicate override error code"), Duplicate.ErrorCode, CortexErrorCodes::FunctionExists);
		if (TestTrue(TEXT("duplicate override carries details"), Duplicate.ErrorDetails.IsValid()))
		{
			bool bOverride = false;
			TestTrue(TEXT("duplicate override existing graph is an override"),
				Duplicate.ErrorDetails->TryGetBoolField(TEXT("override"), bOverride) && bOverride);
		}
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Guard->GetPathName());
		Params->SetStringField(TEXT("name"), TEXT("PlainCallable"));
		const FCortexCommandResult Result = Handler.Execute(TEXT("add_function_override"), Params);
		TestFalse(TEXT("a non-overridable function is refused"), Result.bSuccess);
		TestEqual(TEXT("non-overridable error code"), Result.ErrorCode, CortexErrorCodes::InvalidOperation);
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Guard->GetPathName());
		Params->SetStringField(TEXT("name"), TEXT("FunctionThatDoesNotExist"));
		const FCortexCommandResult Result = Handler.Execute(TEXT("add_function_override"), Params);
		TestFalse(TEXT("an unknown function is refused"), Result.bSuccess);
		TestEqual(TEXT("unknown function error code"), Result.ErrorCode, CortexErrorCodes::InvalidOperation);
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Guard->GetPathName());
		Params->SetStringField(TEXT("name"), TEXT(""));
		const FCortexCommandResult Result = Handler.Execute(TEXT("add_function_override"), Params);
		TestFalse(TEXT("an empty function name is refused"), Result.bSuccess);
		TestEqual(TEXT("empty function name error code"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Guard->GetPathName());
		Params->SetStringField(TEXT("name"), TEXT("PlainCallable"));
		const FCortexCommandResult Result = Handler.Execute(TEXT("add_function"), Params);
		TestTrue(TEXT("add_function still accepts a non-overridable inherited name"), Result.bSuccess);
	}

	if (TestNotNull(TEXT("shadow function graph created"),
		AddShadowFunctionGraph(Shadow, FunctionName)))
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Shadow->GetPathName());
		Params->SetStringField(TEXT("name"), FunctionName.ToString());
		const FCortexCommandResult Result = Handler.Execute(TEXT("add_function_override"), Params);
		TestFalse(TEXT("a pre-existing shadow graph is refused"), Result.bSuccess);
		TestEqual(TEXT("shadow graph error code"), Result.ErrorCode, CortexErrorCodes::FunctionExists);
		if (TestTrue(TEXT("shadow graph carries details"), Result.ErrorDetails.IsValid()))
		{
			bool bOverride = true;
			FString SuggestedCommand;
			Result.ErrorDetails->TryGetBoolField(TEXT("override"), bOverride);
			Result.ErrorDetails->TryGetStringField(TEXT("suggested_command"), SuggestedCommand);
			TestFalse(TEXT("shadow graph is not reported as an override"), bOverride);
			TestEqual(TEXT("shadow graph suggests remove_graph"), SuggestedCommand, TEXT("blueprint.remove_graph"));
		}
	}

	if (TestNotNull(TEXT("event override node created"),
		AddEventOverride(Event, FName(TEXT("ReceiveNotify")), ACortexBPOverrideParent::StaticClass())))
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Event->GetPathName());
		Params->SetStringField(TEXT("name"), TEXT("ReceiveNotify"));
		const FCortexCommandResult Result = Handler.Execute(TEXT("add_function_override"), Params);
		TestFalse(TEXT("an existing event override is refused"), Result.bSuccess);
		TestEqual(TEXT("event override error code"), Result.ErrorCode, CortexErrorCodes::FunctionExists);
		if (TestTrue(TEXT("event override carries details"), Result.ErrorDetails.IsValid()))
		{
			FString Form;
			Result.ErrorDetails->TryGetStringField(TEXT("form"), Form);
			TestEqual(TEXT("event override form"), Form, TEXT("event"));
		}

		// A compiled event override puts its function on the Blueprint skeleton class. The inherited
		// guard must still resolve the parent declaration and refuse add_function (the shadow route).
		TSharedPtr<FJsonObject> CompileParams = MakeShared<FJsonObject>();
		CompileParams->SetStringField(TEXT("asset_path"), Event->GetPathName());
		TestTrue(TEXT("event override Blueprint compiles"),
			Handler.Execute(TEXT("compile"), CompileParams).bSuccess);

		const FCortexCommandResult AddResult = Handler.Execute(TEXT("add_function"), Params);
		TestFalse(TEXT("add_function refuses a compiled event override name"), AddResult.bSuccess);
		TestEqual(TEXT("compiled event override add_function error code"),
			AddResult.ErrorCode, CortexErrorCodes::FunctionExists);
		if (TestTrue(TEXT("compiled event refusal carries details"), AddResult.ErrorDetails.IsValid()))
		{
			FString DeclaringClass;
			AddResult.ErrorDetails->TryGetStringField(TEXT("declaring_class"), DeclaringClass);
			TestEqual(TEXT("compiled event refusal declaring class"), DeclaringClass, ParentClassPath);
		}
		TestTrue(TEXT("compiled event refusal creates no shadow graph"),
			FindFunctionGraph(Event, FName(TEXT("ReceiveNotify"))) == nullptr);
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Interface->GetPathName());
		Params->SetStringField(TEXT("interface_path"), UCortexBPAdoptInterface::StaticClass()->GetPathName());
		const FCortexCommandResult AddInterface = Handler.Execute(TEXT("add_interface"), Params);
		TestTrue(TEXT("interface added to the Blueprint"), AddInterface.bSuccess);

		const FName InterfaceFunction(TEXT("CortexAdoptGetValue"));
		Params->SetStringField(TEXT("name"), InterfaceFunction.ToString());
		const FCortexCommandResult AddFunctionResult = Handler.Execute(TEXT("add_function"), Params);
		TestFalse(TEXT("add_function refuses an interface overridable name"), AddFunctionResult.bSuccess);
		TestEqual(TEXT("interface add_function error code"), AddFunctionResult.ErrorCode,
			CortexErrorCodes::FunctionExists);
		if (TestTrue(TEXT("interface add_function carries details"), AddFunctionResult.ErrorDetails.IsValid()))
		{
			FString DeclaringClass;
			AddFunctionResult.ErrorDetails->TryGetStringField(TEXT("declaring_class"), DeclaringClass);
			TestEqual(TEXT("interface declaring class"), DeclaringClass,
				UCortexBPAdoptInterface::StaticClass()->GetPathName());
		}

		const FCortexCommandResult OverrideResult = Handler.Execute(TEXT("add_function_override"), Params);
		TestFalse(TEXT("the conformed interface graph is refused as an existing override"), OverrideResult.bSuccess);
		TestEqual(TEXT("interface override error code"), OverrideResult.ErrorCode,
			CortexErrorCodes::FunctionExists);

		int32 InterfaceGraphCount = 0;
		TArray<UEdGraph*> AllGraphs;
		Interface->GetAllGraphs(AllGraphs);
		for (UEdGraph* Graph : AllGraphs)
		{
			if (Graph != nullptr && Graph->GetFName() == InterfaceFunction)
			{
				++InterfaceGraphCount;
			}
		}
		TestEqual(TEXT("conformance did not create a second interface graph"), InterfaceGraphCount, 1);
	}

	int32 ShadowGraphCount = 0;
	for (UEdGraph* Graph : Shadow->FunctionGraphs)
	{
		if (Graph != nullptr && Graph->GetFName() == FunctionName)
		{
			++ShadowGraphCount;
		}
	}
	TestEqual(TEXT("shadow graph is still the only graph with that name"), ShadowGraphCount, 1);

	Discard(Guard);
	Discard(Shadow);
	Discard(Event);
	Discard(Interface);
	return true;
}
