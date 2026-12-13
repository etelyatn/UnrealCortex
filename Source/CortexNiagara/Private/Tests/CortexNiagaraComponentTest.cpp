#include "Misc/AutomationTest.h"

#include "CortexNiagaraTestUtils.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/World.h"
#include "NiagaraActor.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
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
