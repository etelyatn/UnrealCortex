#include "Misc/AutomationTest.h"

#include "CortexCommandRouter.h"
#include "CortexEditorCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"

/**
 * Issue 341 item 1: a loaded Blueprint in an error state makes the engine open its modal "Blueprints have
 * compile errors" prompt while PlayInEditor applies the queued session. That dialog blocks the game thread, so the
 * deferred start_pie response never arrives and every later command stalls behind it. start_pie refuses up front and
 * names the Blueprints that would trigger the prompt, so nothing is queued and no dialog can open.
 */
namespace CortexEditorIssue341Test
{
	struct FFixture
	{
		UPackage* ErroredPackage = nullptr;
		UBlueprint* Errored = nullptr;
		UPackage* CleanPackage = nullptr;
		UBlueprint* Clean = nullptr;
	};

	UBlueprint* CreateBlueprint(UPackage* Package, const TCHAR* Name)
	{
		return FKismetEditorUtilities::CreateBlueprint(
			AActor::StaticClass(), Package, FName(Name), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	}

	bool Build(FAutomationTestBase& Test, FFixture& Out)
	{
		Out.ErroredPackage = CreatePackage(TEXT("/Game/Temp/CortexEditorIssue341Errored"));
		Out.ErroredPackage->SetPackageFlags(PKG_PlayInEditor);
		Out.Errored = CreateBlueprint(Out.ErroredPackage, TEXT("BP_Issue341Errored"));

		Out.CleanPackage = CreatePackage(TEXT("/Game/Temp/CortexEditorIssue341Clean"));
		Out.CleanPackage->SetPackageFlags(PKG_PlayInEditor);
		Out.Clean = CreateBlueprint(Out.CleanPackage, TEXT("BP_Issue341Clean"));

		if (!Test.TestTrue(TEXT("fixture Blueprints created"), Out.Errored != nullptr && Out.Clean != nullptr))
		{
			return false;
		}

		// The editor's pre-play scan selects the errored Blueprints by status; the reported scenario left them failing
		// to compile, so this is the state the prompt is shown for.
		Out.Errored->Status = BS_Error;
		return Test.TestEqual(TEXT("the errored fixture Blueprint is in an error state"),
			static_cast<int32>(Out.Errored->Status), static_cast<int32>(BS_Error));
	}

	void Release(FFixture& Fixture)
	{
		UBlueprint* Blueprints[] = { Fixture.Errored, Fixture.Clean };
		for (UBlueprint* Blueprint : Blueprints)
		{
			if (Blueprint)
			{
				Blueprint->Status = BS_UpToDate;
				Blueprint->ClearFlags(RF_Standalone | RF_Public);
				Blueprint->MarkAsGarbage();
			}
		}
		UPackage* Packages[] = { Fixture.ErroredPackage, Fixture.CleanPackage };
		for (UPackage* Package : Packages)
		{
			if (Package)
			{
				Package->ClearFlags(RF_Standalone);
				Package->MarkAsGarbage();
			}
		}
	}

	/** The asset paths named by details.blueprints[]. */
	TArray<FString> ListedAssetPaths(const FCortexCommandResult& Result)
	{
		TArray<FString> Paths;
		const TArray<TSharedPtr<FJsonValue>>* Blueprints = nullptr;
		if (!Result.ErrorDetails.IsValid()
			|| !Result.ErrorDetails->TryGetArrayField(TEXT("blueprints"), Blueprints)
			|| Blueprints == nullptr)
		{
			return Paths;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Blueprints)
		{
			const TSharedPtr<FJsonObject>* Object = nullptr;
			FString AssetPath;
			if (Value.IsValid() && Value->TryGetObject(Object) && Object != nullptr
				&& (*Object)->TryGetStringField(TEXT("asset_path"), AssetPath))
			{
				Paths.Add(AssetPath);
			}
		}
		return Paths;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue341StartPIERefusesCompileErrorsTest,
	"Cortex.Editor.Issue341.StartPIE.RefusesCompileErrors",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue341StartPIERefusesCompileErrorsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue341Test;

	if (GEditor == nullptr)
	{
		AddError(TEXT("the refusal test requires a running editor"));
		return false;
	}
	if (GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddError(TEXT("the refusal test requires an editor with no PIE session"));
		return false;
	}

	FFixture Fixture;
	if (!Build(*this, Fixture))
	{
		Release(Fixture);
		return false;
	}

	FCortexEditorCommandHandler Handler;
	bool bCallbackRan = false;
	FDeferredResponseCallback Callback = [&bCallbackRan](FCortexCommandResult Result)
	{
		(void)Result;
		bCallbackRan = true;
	};

	const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("mode"), TEXT("selected_viewport"));
	const FCortexCommandResult Result = Handler.Execute(TEXT("start_pie"), Params, MoveTemp(Callback));

	TestFalse(TEXT("start_pie refuses while a loaded Blueprint has compile errors"), Result.bSuccess);
	TestEqual(TEXT("the refusal is COMPILE_FAILED"), Result.ErrorCode, CortexErrorCodes::CompileFailed);
	TestFalse(TEXT("the refusal is answered immediately, not deferred"), Result.bIsDeferred);
	TestFalse(TEXT("nothing is left waiting on a PIE transition"), bCallbackRan);

	const TArray<FString> Listed = ListedAssetPaths(Result);
	TestTrue(TEXT("the errored Blueprint is named"), Listed.Contains(Fixture.Errored->GetPathName()));
	TestFalse(TEXT("a healthy Blueprint is not named"), Listed.Contains(Fixture.Clean->GetPathName()));
	if (Result.ErrorDetails.IsValid())
	{
		const int32 Count = static_cast<int32>(Result.ErrorDetails->GetNumberField(TEXT("count")));
		TestEqual(TEXT("count matches the listed Blueprints"), Count, Listed.Num());
		TestTrue(TEXT("count covers the errored Blueprint"), Count >= 1);
	}

	TestTrue(TEXT("no PIE session was requested"), GEditor->PlayWorld == nullptr && !GEditor->IsPlaySessionInProgress());

	// The whole point of the refusal: the editor and its command router stay alive and answerable afterwards.
	const FCortexCommandResult After = Handler.Execute(TEXT("get_pie_state"), MakeShared<FJsonObject>());
	TestTrue(TEXT("the editor still answers after the refusal"), After.bSuccess);
	if (After.Data.IsValid())
	{
		TestEqual(TEXT("PIE is still stopped"), After.Data->GetStringField(TEXT("state")), FString(TEXT("stopped")));
	}

	// Never leave a queued or running session behind: a refused call queues nothing, and a run that did queue one
	// must not contaminate the tests that follow.
	if (GEditor->PlayWorld != nullptr)
	{
		GEditor->RequestEndPlayMap();
	}
	else
	{
		GEditor->CancelRequestPlaySession();
	}

	Release(Fixture);
	return true;
}
