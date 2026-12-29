// CortexBPSerializationExtTest.cpp
#include "Misc/AutomationTest.h"
#include "CortexConversionTypes.h"
#include "Operations/CortexBPSerializationOps.h"
#include "Engine/Blueprint.h"
#include "EdGraphSchema_K2.h"
#include "Factories/BlueprintFactory.h"
#include "GameFramework/Actor.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "CortexTestRetire.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializationNodeMappingTest,
	"Cortex.Blueprint.Serialization.NodeIdMapping",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexSerializationNodeMappingTest::RunTest(const FString& Parameters)
{
	// Create a test Blueprint
	UBlueprintFactory* Factory = NewObject<UBlueprintFactory>();
	Factory->ParentClass = AActor::StaticClass();

	const FString PackagePath = TEXT("/Game/__CortexTest/SerExt_Mapping");
	UPackage* Package = CreatePackage(*PackagePath);
	UBlueprint* TestBP = Cast<UBlueprint>(Factory->FactoryCreateNew(
		UBlueprint::StaticClass(), Package, TEXT("SerExt_Mapping"),
		RF_Transient, nullptr, GWarn));

	TestNotNull(TEXT("Test Blueprint created"), TestBP);
	if (!TestBP) return false;

	// Request serialization with node ID mapping
	FCortexSerializationRequest Request;
	Request.BlueprintPath = TestBP->GetPathName();
	Request.Scope = ECortexConversionScope::EntireBlueprint;
	Request.bConversionMode = true;  // Use compact format
	Request.bBuildNodeIdMapping = true;

	bool bGotResult = false;
	FCortexBPSerializationOps::Serialize(Request,
		FOnSerializationComplete::CreateLambda(
			[&](const FCortexSerializationResult& Result)
			{
				bGotResult = true;
				TestTrue(TEXT("Serialization succeeded"), Result.bSuccess);
				TestTrue(TEXT("JSON is non-empty"), Result.JsonPayload.Len() > 0);
				TestTrue(TEXT("NodeIdMapping is non-empty"), Result.NodeIdMapping.Num() > 0);
				TestTrue(TEXT("NodeDisplayNames is non-empty"), Result.NodeDisplayNames.Num() > 0);
				TestEqual(TEXT("Mapping and display names have same count"),
					Result.NodeIdMapping.Num(), Result.NodeDisplayNames.Num());

				// Verify all mapped GUIDs are valid (non-zero)
				for (const auto& Pair : Result.NodeIdMapping)
				{
					TestTrue(
						FString::Printf(TEXT("Node %d has valid GUID"), Pair.Key),
						Pair.Value.IsValid());
				}
			}));

	TestTrue(TEXT("Callback was invoked"), bGotResult);

	// Cleanup
	CortexTest::Retire(TestBP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializationEditSpecifierTest,
	"Cortex.Blueprint.Serialization.VariableEditSpecifiers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexSerializationEditSpecifierTest::RunTest(const FString& Parameters)
{
	UBlueprintFactory* Factory = NewObject<UBlueprintFactory>();
	Factory->ParentClass = AActor::StaticClass();

	const FString Name = TEXT("SerExt_Specifiers_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	UPackage* Package = CreatePackage(*(TEXT("/Game/__CortexTest/") + Name));
	UBlueprint* TestBP = Cast<UBlueprint>(Factory->FactoryCreateNew(
		UBlueprint::StaticClass(), Package, *Name,
		RF_Transient, nullptr, GWarn));
	if (!TestNotNull(TEXT("Test Blueprint created"), TestBP))
	{
		return false;
	}

	// Variable name -> expected edit specifier (empty: none)
	const TMap<FString, FString> Expected = {
		{TEXT("Anywhere"), TEXT("EditAnywhere")},
		{TEXT("DefaultsOnly"), TEXT("EditDefaultsOnly")},
		{TEXT("InstanceOnly"), TEXT("EditInstanceOnly")},
		{TEXT("NotEditable"), TEXT("")}};

	FEdGraphPinType BoolType;
	BoolType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
	for (const TPair<FString, FString>& Pair : Expected)
	{
		FBlueprintEditorUtils::AddMemberVariable(TestBP, FName(*Pair.Key), BoolType);
	}
	for (FBPVariableDescription& Var : TestBP->NewVariables)
	{
		Var.PropertyFlags |= CPF_Edit;
		Var.PropertyFlags &= ~(CPF_DisableEditOnInstance | CPF_DisableEditOnTemplate);
		if (Var.VarName == TEXT("DefaultsOnly"))
		{
			Var.PropertyFlags |= CPF_DisableEditOnInstance | CPF_BlueprintReadOnly;
		}
		else if (Var.VarName == TEXT("InstanceOnly"))
		{
			Var.PropertyFlags |= CPF_DisableEditOnTemplate;
		}
		else if (Var.VarName == TEXT("NotEditable"))
		{
			Var.PropertyFlags &= ~(CPF_Edit | CPF_BlueprintVisible);
			// A read-only flag without visibility grants no access
			Var.PropertyFlags |= CPF_BlueprintReadOnly;
		}
	}

	// Variable name -> expected Blueprint access specifier (empty: none)
	const TMap<FString, FString> ExpectedAccess = {
		{TEXT("Anywhere"), TEXT("BlueprintReadWrite")},
		{TEXT("DefaultsOnly"), TEXT("BlueprintReadOnly")},
		{TEXT("InstanceOnly"), TEXT("BlueprintReadWrite")},
		{TEXT("NotEditable"), TEXT("")}};

	// Full and conversion formats share the variable listing
	for (const bool bConversionMode : {false, true})
	{
		FCortexSerializationRequest Request;
		Request.BlueprintPath = TestBP->GetPathName();
		Request.Scope = ECortexConversionScope::EntireBlueprint;
		Request.bConversionMode = bConversionMode;

		TSharedPtr<FJsonObject> Root;
		FCortexBPSerializationOps::Serialize(Request, FOnSerializationComplete::CreateLambda(
			[&Root](const FCortexSerializationResult& Result)
			{
				const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Result.JsonPayload);
				FJsonSerializer::Deserialize(Reader, Root);
			}));

		const TArray<TSharedPtr<FJsonValue>>* Vars = nullptr;
		if (!TestTrue(TEXT("Serialization lists variables"),
			Root.IsValid() && Root->TryGetArrayField(TEXT("variables"), Vars)))
		{
			continue;
		}

		int32 Checked = 0;
		for (const TSharedPtr<FJsonValue>& Value : *Vars)
		{
			const TSharedPtr<FJsonObject> Var = Value->AsObject();
			const FString VarName = Var->GetStringField(TEXT("name"));
			const FString* Specifier = Expected.Find(VarName);
			if (!Specifier)
			{
				continue;
			}
			++Checked;

			TArray<FString> EditSpecifiers;
			TArray<FString> AccessSpecifiers;
			const TArray<TSharedPtr<FJsonValue>>* Specifiers = nullptr;
			if (Var->TryGetArrayField(TEXT("specifiers"), Specifiers))
			{
				for (const TSharedPtr<FJsonValue>& Entry : *Specifiers)
				{
					if (Entry->AsString().StartsWith(TEXT("Edit")))
					{
						EditSpecifiers.Add(Entry->AsString());
					}
					else if (Entry->AsString().StartsWith(TEXT("BlueprintRead")))
					{
						AccessSpecifiers.Add(Entry->AsString());
					}
				}
			}
			TestEqual(FString::Printf(TEXT("Edit specifier of %s"), *VarName),
				FString::Join(EditSpecifiers, TEXT(",")), *Specifier);
			TestEqual(FString::Printf(TEXT("Access specifier of %s"), *VarName),
				FString::Join(AccessSpecifiers, TEXT(",")), ExpectedAccess.FindChecked(VarName));
		}
		TestEqual(TEXT("Checked every variable"), Checked, Expected.Num());
	}

	CortexTest::Retire(TestBP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializationPositionsTest,
	"Cortex.Blueprint.Serialization.IncludePositions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexSerializationPositionsTest::RunTest(const FString& Parameters)
{
	UBlueprintFactory* Factory = NewObject<UBlueprintFactory>();
	Factory->ParentClass = AActor::StaticClass();

	const FString PackagePath = TEXT("/Game/__CortexTest/SerExt_Positions");
	UPackage* Package = CreatePackage(*PackagePath);
	UBlueprint* TestBP = Cast<UBlueprint>(Factory->FactoryCreateNew(
		UBlueprint::StaticClass(), Package, TEXT("SerExt_Positions"),
		RF_Transient, nullptr, GWarn));

	TestNotNull(TEXT("Test Blueprint created"), TestBP);
	if (!TestBP) return false;

	// Without positions
	FCortexSerializationRequest ReqNoPos;
	ReqNoPos.BlueprintPath = TestBP->GetPathName();
	ReqNoPos.Scope = ECortexConversionScope::EntireBlueprint;
	ReqNoPos.bConversionMode = true;
	ReqNoPos.bIncludePositions = false;

	FString JsonNoPos;
	FCortexBPSerializationOps::Serialize(ReqNoPos,
		FOnSerializationComplete::CreateLambda(
			[&](const FCortexSerializationResult& Result)
			{
				JsonNoPos = Result.JsonPayload;
			}));

	// With positions
	FCortexSerializationRequest ReqWithPos;
	ReqWithPos.BlueprintPath = TestBP->GetPathName();
	ReqWithPos.Scope = ECortexConversionScope::EntireBlueprint;
	ReqWithPos.bConversionMode = true;
	ReqWithPos.bIncludePositions = true;

	FString JsonWithPos;
	FCortexBPSerializationOps::Serialize(ReqWithPos,
		FOnSerializationComplete::CreateLambda(
			[&](const FCortexSerializationResult& Result)
			{
				JsonWithPos = Result.JsonPayload;
			}));

	// JSON with positions should contain "x" and "y" fields
	TestTrue(TEXT("Positions JSON contains 'x' field"), JsonWithPos.Contains(TEXT("\"x\"")));
	TestTrue(TEXT("Positions JSON contains 'y' field"), JsonWithPos.Contains(TEXT("\"y\"")));
	TestFalse(TEXT("No-positions JSON lacks 'x' field"), JsonNoPos.Contains(TEXT("\"x\"")));

	// Cleanup
	CortexTest::Retire(TestBP);
	return true;
}
