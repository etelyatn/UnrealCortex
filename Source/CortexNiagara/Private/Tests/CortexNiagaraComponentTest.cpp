#include "Misc/AutomationTest.h"

#include "CortexNiagaraTestUtils.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"
#include "NiagaraActor.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "NiagaraUserRedirectionParameterStore.h"
#include "Editor/Transactor.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	TSharedPtr<FJsonObject> ListVars(
		FAutomationTestBase& Test,
		FCortexNiagaraCommandHandler& Handler,
		const FString& ActorName)
	{
		TSharedPtr<FJsonObject> Params = CortexNiagaraTest::Params();
		Params->SetStringField(TEXT("actor"), ActorName);
		const FCortexCommandResult Result = CortexNiagaraTest::Run(Handler, TEXT("list_component_vars"), Params);
		Test.TestTrue(*FString::Printf(TEXT("list_component_vars succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	TSharedPtr<FJsonObject> FindParam(const TSharedPtr<FJsonObject>& Data, const FString& Type)
	{
		const TArray<TSharedPtr<FJsonValue>>* Params = nullptr;
		if (!Data.IsValid() || !Data->TryGetArrayField(TEXT("user_params"), Params) || Params == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Params)
		{
			const TSharedPtr<FJsonObject> Param = Value.IsValid() ? Value->AsObject() : nullptr;
			FString ParamType;
			if (Param.IsValid() && Param->TryGetStringField(TEXT("type"), ParamType) && ParamType == Type)
			{
				return Param;
			}
		}
		return nullptr;
	}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraComponentVarsTest,
	"Cortex.Niagara.Component.Vars",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraComponentVarsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UNiagaraSystem* System = LoadObject<UNiagaraSystem>(nullptr, CortexNiagaraTest::SystemTemplateFountain);
	if (!TestNotNull(TEXT("the template system loads"), System))
	{
		return false;
	}
	System->WaitForCompilationComplete(true);

	UWorld* World = GEditor->GetEditorWorldContext().World();
	if (!TestNotNull(TEXT("the editor world exists"), World))
	{
		return false;
	}

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ANiagaraActor* Actor = World->SpawnActor<ANiagaraActor>(
		FVector::ZeroVector, FRotator::ZeroRotator, SpawnParameters);
	if (!TestNotNull(TEXT("a Niagara actor spawns"), Actor))
	{
		return false;
	}

	UNiagaraComponent* Component = Actor->GetNiagaraComponent();
	if (!TestNotNull(TEXT("the actor owns a Niagara component"), Component))
	{
		World->DestroyActor(Actor);
		return false;
	}
	Component->SetAsset(System);

	FCortexNiagaraCommandHandler Handler;
	TSharedPtr<FJsonObject> Data = ListVars(*this, Handler, Actor->GetName());
	if (!TestNotNull(TEXT("list_component_vars returns data"), Data.Get()))
	{
		World->DestroyActor(Actor);
		return false;
	}

	const TSharedPtr<FJsonObject> FloatParam = FindParam(Data, TEXT("float"));
	if (FloatParam == nullptr)
	{
		AddInfo(TEXT("the template has no float user parameter; component write skipped"));
		World->DestroyActor(Actor);
		return true;
	}

	FString ParamName;
	FloatParam->TryGetStringField(TEXT("name"), ParamName);
	TestFalse(TEXT("an untouched user parameter is not overridden"), FloatParam->GetBoolField(TEXT("override_set")));

	const bool bRequestedBefore = System->NeedsRequestCompile();

	TSharedPtr<FJsonObject> SetParams = CortexNiagaraTest::Params();
	SetParams->SetStringField(TEXT("actor"), Actor->GetName());
	SetParams->SetStringField(TEXT("name"), ParamName);
	SetParams->SetNumberField(TEXT("value"), 0.75);
	const FCortexCommandResult SetResult = CortexNiagaraTest::Run(Handler, TEXT("set_component_var"), SetParams);
	TestTrue(*FString::Printf(TEXT("set_component_var succeeds: %s"), *SetResult.ErrorMessage), SetResult.bSuccess);
	TestTrue(TEXT("set_component_var does not request a compile"), System->NeedsRequestCompile() == bRequestedBefore);

	Data = ListVars(*this, Handler, Actor->GetName());
	const TSharedPtr<FJsonObject> NewFloatParam = Data.IsValid() ? FindParam(Data, TEXT("float")) : nullptr;
	if (TestNotNull(TEXT("the float parameter is still reported"), NewFloatParam.Get()))
	{
		TestTrue(TEXT("the parameter is now overridden"), NewFloatParam->GetBoolField(TEXT("override_set")));
	}

	TSharedPtr<FJsonObject> ShapeParams = CortexNiagaraTest::Params();
	ShapeParams->SetStringField(TEXT("actor"), Actor->GetName());
	ShapeParams->SetStringField(TEXT("name"), ParamName);
	ShapeParams->SetObjectField(TEXT("value"), MakeShared<FJsonObject>());
	const FCortexCommandResult ShapeResult = CortexNiagaraTest::Run(Handler, TEXT("set_component_var"), ShapeParams);
	TestEqual(TEXT("a wrong value shape reports UNSUPPORTED_VALUE_TYPE"), ShapeResult.ErrorCode, TEXT("UNSUPPORTED_VALUE_TYPE"));

	TSharedPtr<FJsonObject> UnknownParams = CortexNiagaraTest::Params();
	UnknownParams->SetStringField(TEXT("actor"), Actor->GetName());
	UnknownParams->SetStringField(TEXT("name"), TEXT("User.DoesNotExist"));
	UnknownParams->SetNumberField(TEXT("value"), 1.0);
	const FCortexCommandResult UnknownResult = CortexNiagaraTest::Run(Handler, TEXT("set_component_var"), UnknownParams);
	TestEqual(TEXT("an unknown user parameter reports INPUT_NOT_FOUND"), UnknownResult.ErrorCode, TEXT("INPUT_NOT_FOUND"));

	World->DestroyActor(Actor);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraComponentPositionTest,
	"Cortex.Niagara.Component.PositionOverride",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraComponentPositionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const FString AssetPath = CortexNiagaraTest::MakeAssetPath(TEXT("NS_ComponentPosition"));
	if (!TestNotNull(TEXT("create_system returns data"),
		CortexNiagaraTest::CreateSystem(*this, Handler, AssetPath, nullptr, false).Get()))
	{
		return false;
	}

	UNiagaraSystem* System = LoadObject<UNiagaraSystem>(nullptr, *AssetPath);
	if (!TestNotNull(TEXT("the created system loads"), System))
	{
		return false;
	}

	// The engine templates ship no user parameters; add the types under test to the copied asset.
	FNiagaraUserRedirectionParameterStore& Exposed = System->GetExposedParameters();
	const FNiagaraVariable PositionVariable(FNiagaraTypeDefinition::GetPositionDef(), FName(TEXT("User.TestPosition")));
	const FNiagaraVariable ColorVariable(FNiagaraTypeDefinition::GetColorDef(), FName(TEXT("User.TestColor")));
	TestTrue(TEXT("the Position user parameter is added"), Exposed.AddParameter(PositionVariable));
	TestTrue(TEXT("the LinearColor user parameter is added"), Exposed.AddParameter(ColorVariable));
	const FNiagaraPosition InitialPosition(1.0f, 2.0f, 3.0f);
	Exposed.SetParameterValue(InitialPosition, PositionVariable);
	Exposed.SetParameterValue(FLinearColor::Red, ColorVariable);
	System->RequestCompile(false);
	System->WaitForCompilationComplete(true);
	System->MarkPackageDirty();

	UWorld* World = GEditor->GetEditorWorldContext().World();
	if (!TestNotNull(TEXT("the editor world exists"), World))
	{
		CortexNiagaraTest::DeleteAsset(AssetPath);
		CortexNiagaraTest::DeleteFolder(AssetPath);
		return false;
	}

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ANiagaraActor* Actor = World->SpawnActor<ANiagaraActor>(
		FVector::ZeroVector, FRotator::ZeroRotator, SpawnParameters);
	if (!TestNotNull(TEXT("a Niagara actor spawns"), Actor))
	{
		CortexNiagaraTest::DeleteAsset(AssetPath);
		CortexNiagaraTest::DeleteFolder(AssetPath);
		return false;
	}
	UNiagaraComponent* Component = Actor->GetNiagaraComponent();
	if (!TestNotNull(TEXT("the actor owns a Niagara component"), Component))
	{
		World->DestroyActor(Actor);
		CortexNiagaraTest::DeleteAsset(AssetPath);
		CortexNiagaraTest::DeleteFolder(AssetPath);
		return false;
	}
	Component->SetAsset(System);

	// Editor-world writes author the level instance override: undo must restore it.
	UPackage* const OwningPackage = Actor->GetOutermost();
	const bool bPackageWasDirty = OwningPackage->IsDirty();
	if (bPackageWasDirty)
	{
		AddInfo(TEXT("the open map already had unsaved changes; dirty-flag assertions are informational"));
	}
	else
	{
		TestFalse(TEXT("the actor package is clean before the write"), bPackageWasDirty);
	}
	const int32 UndoBefore = GEditor->Trans->GetQueueLength();

	TSharedPtr<FJsonObject> SetParams = CortexNiagaraTest::Params();
	SetParams->SetStringField(TEXT("actor"), Actor->GetName());
	SetParams->SetStringField(TEXT("world"), TEXT("editor"));
	SetParams->SetStringField(TEXT("name"), TEXT("User.TestPosition"));
	TArray<TSharedPtr<FJsonValue>> PositionValues;
	PositionValues.Add(MakeShared<FJsonValueNumber>(4.0));
	PositionValues.Add(MakeShared<FJsonValueNumber>(5.0));
	PositionValues.Add(MakeShared<FJsonValueNumber>(6.0));
	SetParams->SetArrayField(TEXT("value"), PositionValues);
	const FCortexCommandResult SetResult = CortexNiagaraTest::Run(Handler, TEXT("set_component_var"), SetParams);
	TestTrue(*FString::Printf(TEXT("set_component_var writes a Position: %s"), *SetResult.ErrorMessage), SetResult.bSuccess);
	if (SetResult.bSuccess)
	{
		const TSharedPtr<FJsonValue> CurrentValue = SetResult.Data->TryGetField(TEXT("current_value"));
		const TArray<TSharedPtr<FJsonValue>>* CurrentNumbers = nullptr;
		if (TestNotNull(TEXT("the Position readback is an array"), CurrentValue.Get())
			&& TestTrue(TEXT("the readback is a numeric array"), CurrentValue->Type == EJson::Array))
		{
			CurrentNumbers = &CurrentValue->AsArray();
			TestEqual(TEXT("the readback reports three components"), CurrentNumbers->Num(), 3);
			if (CurrentNumbers->Num() == 3)
			{
				TestEqual(TEXT("X is preserved"), (*CurrentNumbers)[0]->AsNumber(), 4.0, 0.001);
				TestEqual(TEXT("Y is preserved"), (*CurrentNumbers)[1]->AsNumber(), 5.0, 0.001);
				TestEqual(TEXT("Z is preserved"), (*CurrentNumbers)[2]->AsNumber(), 6.0, 0.001);
			}
		}
		TestTrue(TEXT("the override is reported"), SetResult.Data->GetBoolField(TEXT("override_set")));
	}

	bool bPositionValid = false;
	const FVector Written = Component->GetVariablePosition(FName(TEXT("User.TestPosition")), bPositionValid);
	TestTrue(TEXT("the component resolves the Position override"), bPositionValid);
	TestTrue(TEXT("the engine stores the Position at full width"), Written.Equals(FVector(4.0, 5.0, 6.0), 0.001));
	if (!bPackageWasDirty)
	{
		TestTrue(TEXT("an editor-world write dirties the level package"), OwningPackage->IsDirty());
	}
	const bool bEditorStep = GEditor->Trans->GetQueueLength() == UndoBefore + 1;
	TestTrue(TEXT("the editor write is one undo step"), bEditorStep);
	if (bEditorStep)
	{
		GEditor->UndoTransaction();
	}
	TestFalse(TEXT("undo removes the editor override"), Component->HasParameterOverride(PositionVariable));

	TSharedPtr<FJsonObject> ColorParams = CortexNiagaraTest::Params();
	ColorParams->SetStringField(TEXT("actor"), Actor->GetName());
	ColorParams->SetStringField(TEXT("world"), TEXT("editor"));
	ColorParams->SetStringField(TEXT("name"), TEXT("User.TestColor"));
	TArray<TSharedPtr<FJsonValue>> ColorValues;
	ColorValues.Add(MakeShared<FJsonValueNumber>(0.0));
	ColorValues.Add(MakeShared<FJsonValueNumber>(1.0));
	ColorValues.Add(MakeShared<FJsonValueNumber>(0.0));
	ColorValues.Add(MakeShared<FJsonValueNumber>(1.0));
	ColorParams->SetArrayField(TEXT("value"), ColorValues);
	const FCortexCommandResult ColorResult = CortexNiagaraTest::Run(Handler, TEXT("set_component_var"), ColorParams);
	TestTrue(*FString::Printf(TEXT("set_component_var writes a LinearColor: %s"), *ColorResult.ErrorMessage), ColorResult.bSuccess);
	const bool bColorStep = GEditor->Trans->GetQueueLength() == UndoBefore + 1;
	TestTrue(TEXT("the color write is one undo step"), bColorStep);
	if (bColorStep)
	{
		GEditor->UndoTransaction();
	}

	World->DestroyActor(Actor);
	System->WaitForCompilationComplete(true);
	CortexNiagaraTest::DeleteAsset(AssetPath);
	CortexNiagaraTest::DeleteFolder(AssetPath);
	// The test must not leave the user's open map dirty when it started clean.
	if (!bPackageWasDirty)
	{
		OwningPackage->SetDirtyFlag(false);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraComponentSharedLabelTest,
	"Cortex.Niagara.Component.SharedLabelIsRefused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraComponentSharedLabelTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UWorld* World = GEditor->GetEditorWorldContext().World();
	if (!TestNotNull(TEXT("the editor world exists"), World))
	{
		return false;
	}

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ANiagaraActor* First = World->SpawnActor<ANiagaraActor>(FVector::ZeroVector, FRotator::ZeroRotator, SpawnParameters);
	ANiagaraActor* Second = World->SpawnActor<ANiagaraActor>(FVector::ZeroVector, FRotator::ZeroRotator, SpawnParameters);
	ON_SCOPE_EXIT
	{
		if (First != nullptr)
		{
			World->DestroyActor(First);
		}
		if (Second != nullptr)
		{
			World->DestroyActor(Second);
		}
	};
	if (!TestNotNull(TEXT("the first actor spawns"), First) || !TestNotNull(TEXT("the second actor spawns"), Second))
	{
		return false;
	}
	First->SetActorLabel(TEXT("CortexNiagaraSharedLabel"));
	Second->SetActorLabel(TEXT("CortexNiagaraSharedLabel"));

	FCortexNiagaraCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = CortexNiagaraTest::Params();
	// Selectors ignore case, so a differently cased label matches the same two actors.
	Params->SetStringField(TEXT("actor"), TEXT("cortexniagarasharedlabel"));
	Params->SetStringField(TEXT("world"), TEXT("editor"));
	const FCortexCommandResult Result = CortexNiagaraTest::Run(Handler, TEXT("list_component_vars"), Params);

	TestFalse(TEXT("a shared label is refused"), Result.bSuccess);
	TestEqual(TEXT("error code"), Result.ErrorCode, CortexErrorCodes::AmbiguousActor);
	const TArray<TSharedPtr<FJsonValue>>* Matches = nullptr;
	if (TestTrue(TEXT("the error lists the matches"),
		Result.ErrorDetails.IsValid() && Result.ErrorDetails->TryGetArrayField(TEXT("matches"), Matches)))
	{
		TestEqual(TEXT("both actors are listed"), Matches->Num(), 2);
	}
	return true;
}
