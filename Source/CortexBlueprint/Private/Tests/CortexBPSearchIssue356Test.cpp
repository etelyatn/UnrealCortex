// Issue 356: blueprint.search must match a delegate node by its member name, not only by the
// spaced node title ("Bind Event to On Done").

#include "Misc/AutomationTest.h"

#include "CortexBPCommandHandler.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "K2Node_AddDelegate.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexBPSearchIssue356Test
{
	void AddDispatcher(UBlueprint* Blueprint, const TCHAR* Name)
	{
		FEdGraphPinType DelegateType;
		DelegateType.PinCategory = UEdGraphSchema_K2::PC_MCDelegate;
		FBlueprintEditorUtils::AddMemberVariable(Blueprint, FName(Name), DelegateType);

		const UEdGraphSchema_K2* K2Schema = GetDefault<UEdGraphSchema_K2>();
		UEdGraph* Signature = FBlueprintEditorUtils::CreateNewGraph(
			Blueprint, FName(Name), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		Signature->bEditable = false;
		K2Schema->CreateDefaultNodesForGraph(*Signature);
		K2Schema->CreateFunctionGraphTerminators(*Signature, static_cast<UClass*>(nullptr));
		K2Schema->AddExtraFunctionFlags(Signature, FUNC_BlueprintCallable | FUNC_BlueprintEvent | FUNC_Public);
		K2Schema->MarkFunctionEntryAsEditable(Signature, true);
		Blueprint->DelegateSignatureGraphs.Add(Signature);
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
	}

	void RetireBlueprint(UBlueprint* Blueprint)
	{
		if (!Blueprint)
		{
			return;
		}
		if (GEditor && GEditor->Trans)
		{
			GEditor->Trans->Reset(FText::FromString(TEXT("Retire issue 356 search fixture")));
		}
		if (Blueprint->GeneratedClass)
		{
			Blueprint->GeneratedClass->MarkAsGarbage();
		}
		if (Blueprint->SkeletonGeneratedClass)
		{
			Blueprint->SkeletonGeneratedClass->MarkAsGarbage();
		}
		Blueprint->ClearFlags(RF_Public | RF_Standalone);
		UPackage* Package = Blueprint->GetOutermost();
		Package->ClearDirtyFlag();
		Blueprint->MarkAsGarbage();
		Package->MarkAsGarbage();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPSearchIssue356DelegateTest,
	"Cortex.Blueprint.Search.DelegateMemberName",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPSearchIssue356DelegateTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPSearchIssue356Test;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString PackageName = FString::Printf(TEXT("/Game/Temp/CortexIssue356Search_%s"), *Suffix);
	UPackage* Package = CreatePackage(*PackageName);
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), Package, FName(*FString::Printf(TEXT("BP_Search_%s"), *Suffix)),
		BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!TestNotNull(TEXT("search Blueprint"), Blueprint))
	{
		return false;
	}

	AddDispatcher(Blueprint, TEXT("OnDone"));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	UEdGraph* Graph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
	if (!TestNotNull(TEXT("event graph"), Graph))
	{
		RetireBlueprint(Blueprint);
		return false;
	}

	FGraphNodeCreator<UK2Node_AddDelegate> Creator(*Graph);
	UK2Node_AddDelegate* Bind = Creator.CreateNode();
	Bind->DelegateReference.SetSelfMember(FName(TEXT("OnDone")));
	Creator.Finalize();

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("blueprint"), TEXT("Cortex Blueprint"), TEXT("1.0.0"),
		MakeShared<FCortexBPCommandHandler>());

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Params->SetStringField(TEXT("query"), TEXT("OnDone"));
	Params->SetArrayField(TEXT("search_in"), { MakeShared<FJsonValueString>(TEXT("nodes")) });
	const FCortexCommandResult Result = Router.Execute(TEXT("blueprint.search"), Params);

	bool bFound = false;
	if (TestTrue(TEXT("search succeeds"), Result.bSuccess) && Result.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Matches = nullptr;
		if (Result.Data->TryGetArrayField(TEXT("matches"), Matches) && Matches)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Matches)
			{
				const TSharedPtr<FJsonObject> Match = Value->AsObject();
				if (Match.IsValid()
					&& Match->GetStringField(TEXT("property")) == TEXT("OnDone")
					&& Match->GetStringField(TEXT("type")) == TEXT("add_delegate"))
				{
					bFound = true;
					break;
				}
			}
		}
	}
	TestTrue(TEXT("the bind node is matched by its exact delegate member name"), bFound);

	RetireBlueprint(Blueprint);
	CollectGarbage(RF_NoFlags);
	return true;
}

#endif
