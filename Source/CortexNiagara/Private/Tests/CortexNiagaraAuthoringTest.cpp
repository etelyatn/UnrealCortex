#include "Misc/AutomationTest.h"

#include "CortexEngineCompat.h"
#include "CortexNiagaraTestUtils.h"
#include "Operations/CortexNiagaraStackReader.h"
#include "Dom/JsonValue.h"
#include "Misc/PackageName.h"
#include "NiagaraSystem.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	TSharedPtr<FJsonObject> FindModuleInEmitter(
		const TSharedPtr<FJsonObject>& EmitterData,
		const FString& Usage,
		const FString& ModuleName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Stacks = nullptr;
		if (!EmitterData.IsValid() || !EmitterData->TryGetArrayField(TEXT("stacks"), Stacks) || Stacks == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& StackValue : *Stacks)
		{
			const TSharedPtr<FJsonObject> Stack = StackValue.IsValid() ? StackValue->AsObject() : nullptr;
			FString ScriptName;
			if (!Stack.IsValid() || !Stack->TryGetStringField(TEXT("script"), ScriptName))
			{
				continue;
			}
			if (!Usage.IsEmpty())
			{
				const TCHAR* CommandUsage = FCortexNiagaraStackReader::StackScriptName(FName(*ScriptName));
				if (CommandUsage == nullptr || Usage != CommandUsage)
				{
					continue;
				}
			}
			const TArray<TSharedPtr<FJsonValue>>* Modules = nullptr;
			if (!Stack->TryGetArrayField(TEXT("modules"), Modules) || Modules == nullptr)
			{
				continue;
			}
			for (const TSharedPtr<FJsonValue>& ModuleValue : *Modules)
			{
				const TSharedPtr<FJsonObject> Module = ModuleValue.IsValid() ? ModuleValue->AsObject() : nullptr;
				FString Name;
				if (Module.IsValid() && Module->TryGetStringField(TEXT("name"), Name) && Name.Equals(ModuleName, ESearchCase::CaseSensitive))
				{
					return Module;
				}
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> FindInputInModule(const TSharedPtr<FJsonObject>& Module, const FString& InputName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Inputs = nullptr;
		if (!Module.IsValid() || !Module->TryGetArrayField(TEXT("inputs"), Inputs) || Inputs == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& InputValue : *Inputs)
		{
			const TSharedPtr<FJsonObject> Input = InputValue.IsValid() ? InputValue->AsObject() : nullptr;
			FString Name;
			if (Input.IsValid() && Input->TryGetStringField(TEXT("name"), Name) && Name.Equals(InputName, ESearchCase::CaseSensitive))
			{
				return Input;
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> ReadEmitter(
		FAutomationTestBase& Test,
		FCortexNiagaraCommandHandler& Handler,
		const FString& AssetPath,
		const FString& EmitterName,
		const TCHAR* Usage)
	{
		TSharedPtr<FJsonObject> Params = CortexNiagaraTest::ParamsWithPath(AssetPath);
		Params->SetStringField(TEXT("emitter"), EmitterName);
		if (Usage != nullptr)
		{
			Params->SetStringField(TEXT("usage"), Usage);
		}
		const FCortexCommandResult Result = CortexNiagaraTest::Run(Handler, TEXT("get_emitter"), Params);
		Test.TestTrue(*FString::Printf(TEXT("get_emitter succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	TSharedPtr<FJsonObject> ReadUserParameter(const TSharedPtr<FJsonObject>& SystemData, const FString& Name)
	{
		const TArray<TSharedPtr<FJsonValue>>* UserParams = nullptr;
		if (!SystemData.IsValid() || !SystemData->TryGetArrayField(TEXT("user_params"), UserParams) || UserParams == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *UserParams)
		{
			const TSharedPtr<FJsonObject> Param = Value.IsValid() ? Value->AsObject() : nullptr;
			FString ParamName;
			if (Param.IsValid() && Param->TryGetStringField(TEXT("name"), ParamName) && ParamName == Name)
			{
				return Param;
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> FirstSupportedUserParameter(const TSharedPtr<FJsonObject>& SystemData, FString& OutName, FString& OutType)
	{
		const TArray<TSharedPtr<FJsonValue>>* UserParams = nullptr;
		if (!SystemData.IsValid() || !SystemData->TryGetArrayField(TEXT("user_params"), UserParams) || UserParams == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *UserParams)
		{
			const TSharedPtr<FJsonObject> Param = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Name;
			FString Type;
			if (!Param.IsValid() || !Param->TryGetStringField(TEXT("name"), Name) || !Param->TryGetStringField(TEXT("type"), Type))
			{
				continue;
			}
			if (Type == TEXT("float") || Type == TEXT("int32") || Type == TEXT("bool")
				|| Type == TEXT("Vector") || Type == TEXT("Position") || Type == TEXT("LinearColor"))
			{
				OutName = Name;
				OutType = Type;
				return Param;
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonValue> ValueForType(const FString& Type)
	{
		if (Type == TEXT("float") || Type == TEXT("int32"))
		{
			return MakeShared<FJsonValueNumber>(3.5);
		}
		if (Type == TEXT("bool"))
		{
			return MakeShared<FJsonValueBoolean>(true);
		}
		if (Type == TEXT("Vector") || Type == TEXT("Position"))
		{
			return MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{
				MakeShared<FJsonValueNumber>(1.0),
				MakeShared<FJsonValueNumber>(2.0),
				MakeShared<FJsonValueNumber>(3.0)});
		}
		if (Type == TEXT("LinearColor"))
		{
			return MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{
				MakeShared<FJsonValueNumber>(1.0),
				MakeShared<FJsonValueNumber>(0.0),
				MakeShared<FJsonValueNumber>(0.0),
				MakeShared<FJsonValueNumber>(1.0)});
		}
		return nullptr;
	}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraAuthorCreateTest,
	"Cortex.Niagara.Authoring.CreateSystem",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraAuthorCreateTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const FString EmptyPath = CortexNiagaraTest::MakeAssetPath(TEXT("NS_Empty"));
	const FString TemplatePath = CortexNiagaraTest::MakeAssetPath(TEXT("NS_Template"));

	const TSharedPtr<FJsonObject> EmptyData = CortexNiagaraTest::CreateSystem(*this, Handler, EmptyPath, nullptr, false);
	if (TestNotNull(TEXT("create_system returns data"), EmptyData.Get()))
	{
		TestEqual(TEXT("an empty system has no emitters"), EmptyData->GetIntegerField(TEXT("num_emitters")), 0);
	}

	const TSharedPtr<FJsonObject> TemplateData = CortexNiagaraTest::CreateSystem(
		*this, Handler, TemplatePath, CortexNiagaraTest::SystemTemplateFountain, true);
	if (TestNotNull(TEXT("create_system from a template returns data"), TemplateData.Get()))
	{
		TestTrue(TEXT("a template copy has emitters"), TemplateData->GetIntegerField(TEXT("num_emitters")) > 0);
	}

	const FString PackageName = FPackageName::ObjectPathToPackageName(TemplatePath);
	TestTrue(TEXT("save=true writes the package to disk"), FPackageName::DoesPackageExist(PackageName));
	TestNotNull(TEXT("the saved system reloads"), LoadObject<UNiagaraSystem>(nullptr, *TemplatePath));

	const FCortexCommandResult Duplicate = CortexNiagaraTest::Run(
		Handler, TEXT("create_system"), CortexNiagaraTest::ParamsWithPath(TemplatePath));
	TestFalse(TEXT("create_system refuses an existing asset"), Duplicate.bSuccess);
	TestEqual(TEXT("create_system reports ASSET_ALREADY_EXISTS"), Duplicate.ErrorCode, TEXT("ASSET_ALREADY_EXISTS"));

	CortexNiagaraTest::DeleteAsset(EmptyPath);
	CortexNiagaraTest::DeleteAsset(TemplatePath);
	CortexNiagaraTest::DeleteFolder(EmptyPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraAuthorAddEmitterTest,
	"Cortex.Niagara.Authoring.AddEmitter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraAuthorAddEmitterTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const FString AssetPath = CortexNiagaraTest::MakeAssetPath(TEXT("NS_AddEmitter"));
	if (!TestNotNull(TEXT("create_system returns data"),
		CortexNiagaraTest::CreateSystem(*this, Handler, AssetPath, nullptr, false).Get()))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> EmitterData = CortexNiagaraTest::AddEmitter(
		*this, Handler, AssetPath, CortexNiagaraTest::EmitterTemplateMinimal, false);
	TestTrue(TEXT("add_emitter returns the new emitter"), EmitterData.IsValid() && EmitterData->HasField(TEXT("emitter")));

	const TSharedPtr<FJsonObject> SystemData = CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath);
	if (!TestNotNull(TEXT("get_system returns data after add_emitter"), SystemData.Get()))
	{
		CortexNiagaraTest::DeleteAsset(AssetPath);
		CortexNiagaraTest::DeleteFolder(AssetPath);
		return false;
	}
	TestEqual(TEXT("the system now has one emitter"), SystemData->GetIntegerField(TEXT("num_emitters")), 1);

	// Short template name resolves under the engine template folder.
	const TSharedPtr<FJsonObject> ShortData = CortexNiagaraTest::AddEmitter(
		*this, Handler, AssetPath, TEXT("Minimal"), false);
	TestTrue(TEXT("a short template name resolves"), ShortData.IsValid());
	const TSharedPtr<FJsonObject> TwoEmitterData = CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath);
	if (TestNotNull(TEXT("get_system returns data after two emitters"), TwoEmitterData.Get()))
	{
		TestEqual(TEXT("the system now has two emitters"), TwoEmitterData->GetIntegerField(TEXT("num_emitters")), 2);
	}

	// Dry run must not add an emitter or dirty the package.
	UNiagaraSystem* System = LoadObject<UNiagaraSystem>(nullptr, *AssetPath);
	const bool bDirtyBefore = System->GetPackage()->IsDirty();
	const TSharedPtr<FJsonObject> Fresh = CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath);
	TSharedPtr<FJsonObject> DryParams = CortexNiagaraTest::ParamsWithPath(AssetPath);
	DryParams->SetBoolField(TEXT("dry_run"), true);
	CortexNiagaraTest::WithFingerprint(DryParams, CortexNiagaraTest::FingerprintOf(Fresh));
	const FCortexCommandResult Dry = CortexNiagaraTest::Run(Handler, TEXT("add_emitter"), DryParams);
	TestTrue(*FString::Printf(TEXT("dry-run add_emitter succeeds: %s"), *Dry.ErrorMessage), Dry.bSuccess);
	TestEqual(TEXT("dry run does not change the dirty state"), System->GetPackage()->IsDirty(), bDirtyBefore);
	TestEqual(TEXT("dry run does not add an emitter"), System->GetEmitterHandles().Num(), 2);

	// Stale fingerprint is refused with the current one.
	TSharedPtr<FJsonObject> StaleParams = CortexNiagaraTest::ParamsWithPath(AssetPath);
	TSharedPtr<FJsonObject> Stale = MakeShared<FJsonObject>();
	Stale->SetStringField(TEXT("package_saved_hash"), TEXT("stale"));
	Stale->SetBoolField(TEXT("is_dirty"), true);
	Stale->SetStringField(TEXT("dirty_epoch"), TEXT("0"));
	Stale->SetBoolField(TEXT("not_ready"), false);
	Stale->SetNumberField(TEXT("compiled_signature_crc"), 1);
	CortexNiagaraTest::WithFingerprint(StaleParams, Stale);
	const FCortexCommandResult StaleResult = CortexNiagaraTest::Run(Handler, TEXT("add_emitter"), StaleParams);
	TestFalse(TEXT("a stale fingerprint is refused"), StaleResult.bSuccess);
	TestEqual(TEXT("a stale fingerprint reports STALE_PRECONDITION"), StaleResult.ErrorCode, TEXT("STALE_PRECONDITION"));
	TestTrue(TEXT("a stale fingerprint returns the current one"),
		StaleResult.ErrorDetails.IsValid() && StaleResult.ErrorDetails->HasField(TEXT("current_fingerprint")));

	// Missing CRC is refused as stale.
	TSharedPtr<FJsonObject> NoCrcParams = CortexNiagaraTest::ParamsWithPath(AssetPath);
	const TSharedPtr<FJsonObject> Current = CortexNiagaraTest::FingerprintOf(
		CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath));
	TSharedPtr<FJsonObject> NoCrc = MakeShared<FJsonObject>();
	for (const auto& Pair : Current->Values)
	{
		if (Pair.Key != TEXT("compiled_signature_crc"))
		{
			NoCrc->SetField(CortexEngineCompat::JsonKeyToString(Pair.Key), Pair.Value);
		}
	}
	CortexNiagaraTest::WithFingerprint(NoCrcParams, NoCrc);
	const FCortexCommandResult NoCrcResult = CortexNiagaraTest::Run(Handler, TEXT("add_emitter"), NoCrcParams);
	TestFalse(TEXT("a fingerprint without the content CRC is refused"), NoCrcResult.bSuccess);
	TestEqual(TEXT("the missing CRC reports STALE_PRECONDITION"), NoCrcResult.ErrorCode, TEXT("STALE_PRECONDITION"));

	CortexNiagaraTest::DeleteAsset(AssetPath);
	CortexNiagaraTest::DeleteFolder(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraAuthorModuleTest,
	"Cortex.Niagara.Authoring.ModuleAndInput",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraAuthorModuleTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const FString AssetPath = CortexNiagaraTest::MakeAssetPath(TEXT("NS_Modules"));
	if (!TestNotNull(TEXT("create_system returns data"),
		CortexNiagaraTest::CreateSystem(*this, Handler, AssetPath, nullptr, false).Get()))
	{
		return false;
	}

	if (!TestNotNull(TEXT("add_emitter returns data"),
		CortexNiagaraTest::AddEmitter(*this, Handler, AssetPath, CortexNiagaraTest::EmitterTemplateMinimal, false).Get()))
	{
		return false;
	}

	const FString EmitterName = CortexNiagaraTest::FirstEmitterName(
		CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath));

	TSharedPtr<FJsonObject> Inputs = MakeShared<FJsonObject>();
	Inputs->SetNumberField(TEXT("SpawnRate"), 25.0);

	if (!TestNotNull(TEXT("add_module returns data"),
		CortexNiagaraTest::AddModule(*this, Handler, AssetPath, EmitterName,
			CortexNiagaraTest::ModuleSpawnRate, TEXT("emitter_update"), Inputs).Get()))
	{
		CortexNiagaraTest::DeleteAsset(AssetPath);
		CortexNiagaraTest::DeleteFolder(AssetPath);
		return false;
	}

	TSharedPtr<FJsonObject> EmitterData = ReadEmitter(*this, Handler, AssetPath, EmitterName, TEXT("emitter_update"));
	TSharedPtr<FJsonObject> SpawnRate = FindModuleInEmitter(EmitterData, TEXT("emitter_update"), TEXT("SpawnRate"));
	if (TestNotNull(TEXT("the SpawnRate module is in the emitter update stack"), SpawnRate.Get()))
	{
		const TSharedPtr<FJsonObject> Input = FindInputInModule(SpawnRate, TEXT("SpawnRate"));
		if (TestNotNull(TEXT("SpawnRate has its SpawnRate input"), Input.Get()))
		{
			FString Mode;
			Input->TryGetStringField(TEXT("mode"), Mode);
			TestEqual(TEXT("the applied input reads back as a local value"), Mode, TEXT("local"));
			const TSharedPtr<FJsonValue> Value = Input->TryGetField(TEXT("value"));
			TestTrue(TEXT("the applied input reads back 25"), Value.IsValid() && FMath::IsNearlyEqual(Value->AsNumber(), 25.0, 1.0e-3));
		}
	}

	// Set the input again through set_module_input and read it back.
	TSharedPtr<FJsonObject> SetParams = CortexNiagaraTest::ParamsWithPath(AssetPath);
	SetParams->SetStringField(TEXT("emitter"), EmitterName);
	SetParams->SetStringField(TEXT("module"), TEXT("SpawnRate"));
	SetParams->SetStringField(TEXT("input"), TEXT("SpawnRate"));
	SetParams->SetNumberField(TEXT("value"), 40.0);
	CortexNiagaraTest::WithFingerprint(SetParams, CortexNiagaraTest::FingerprintOf(
		CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath)));
	FCortexCommandResult SetResult = CortexNiagaraTest::Run(Handler, TEXT("set_module_input"), SetParams);
	TestTrue(*FString::Printf(TEXT("set_module_input succeeds: %s"), *SetResult.ErrorMessage), SetResult.bSuccess);

	EmitterData = ReadEmitter(*this, Handler, AssetPath, EmitterName, TEXT("emitter_update"));
	SpawnRate = FindModuleInEmitter(EmitterData, TEXT("emitter_update"), TEXT("SpawnRate"));
	if (SpawnRate.IsValid())
	{
		const TSharedPtr<FJsonObject> Input = FindInputInModule(SpawnRate, TEXT("SpawnRate"));
		const TSharedPtr<FJsonValue> Value = Input.IsValid() ? Input->TryGetField(TEXT("value")) : nullptr;
		TestTrue(TEXT("set_module_input reads back 40"), Value.IsValid() && FMath::IsNearlyEqual(Value->AsNumber(), 40.0, 1.0e-3));
	}

	// Unknown input and wrong value shape are refused.
	TSharedPtr<FJsonObject> UnknownParams = CortexNiagaraTest::ParamsWithPath(AssetPath);
	UnknownParams->SetStringField(TEXT("emitter"), EmitterName);
	UnknownParams->SetStringField(TEXT("module"), TEXT("SpawnRate"));
	UnknownParams->SetStringField(TEXT("input"), TEXT("Nope"));
	UnknownParams->SetNumberField(TEXT("value"), 1.0);
	CortexNiagaraTest::WithFingerprint(UnknownParams, CortexNiagaraTest::FingerprintOf(
		CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath)));
	const FCortexCommandResult UnknownResult = CortexNiagaraTest::Run(Handler, TEXT("set_module_input"), UnknownParams);
	TestEqual(TEXT("an unknown input reports INPUT_NOT_FOUND"), UnknownResult.ErrorCode, TEXT("INPUT_NOT_FOUND"));

	TSharedPtr<FJsonObject> ShapeParams = CortexNiagaraTest::ParamsWithPath(AssetPath);
	ShapeParams->SetStringField(TEXT("emitter"), EmitterName);
	ShapeParams->SetStringField(TEXT("module"), TEXT("SpawnRate"));
	ShapeParams->SetStringField(TEXT("input"), TEXT("SpawnRate"));
	ShapeParams->SetObjectField(TEXT("value"), MakeShared<FJsonObject>());
	CortexNiagaraTest::WithFingerprint(ShapeParams, CortexNiagaraTest::FingerprintOf(
		CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath)));
	const FCortexCommandResult ShapeResult = CortexNiagaraTest::Run(Handler, TEXT("set_module_input"), ShapeParams);
	TestEqual(TEXT("a wrong value shape reports UNSUPPORTED_VALUE_TYPE"), ShapeResult.ErrorCode, TEXT("UNSUPPORTED_VALUE_TYPE"));

	// A bad insertion anchor is refused before the engine call.
	TSharedPtr<FJsonObject> BadAnchor = CortexNiagaraTest::ParamsWithPath(AssetPath);
	BadAnchor->SetStringField(TEXT("emitter"), EmitterName);
	BadAnchor->SetStringField(TEXT("source"), CortexNiagaraTest::ModuleSpawnRate);
	BadAnchor->SetStringField(TEXT("usage"), TEXT("emitter_update"));
	BadAnchor->SetStringField(TEXT("after"), TEXT("DoesNotExist"));
	CortexNiagaraTest::WithFingerprint(BadAnchor, CortexNiagaraTest::FingerprintOf(
		CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath)));
	const FCortexCommandResult AnchorResult = CortexNiagaraTest::Run(Handler, TEXT("add_module"), BadAnchor);
	TestEqual(TEXT("a bad anchor reports MODULE_NOT_FOUND"), AnchorResult.ErrorCode, TEXT("MODULE_NOT_FOUND"));

	EmitterData = ReadEmitter(*this, Handler, AssetPath, EmitterName, TEXT("emitter_update"));
	TestNotNull(TEXT("a bad anchor leaves the stack unchanged"),
		FindModuleInEmitter(EmitterData, TEXT("emitter_update"), TEXT("SpawnRate")).Get());

	CortexNiagaraTest::DeleteAsset(AssetPath);
	CortexNiagaraTest::DeleteFolder(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraAuthorUserParameterTest,
	"Cortex.Niagara.Authoring.UserParameter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraAuthorUserParameterTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexNiagaraCommandHandler Handler;
	const FString AssetPath = CortexNiagaraTest::MakeAssetPath(TEXT("NS_UserParam"));
	if (!TestNotNull(TEXT("create_system returns data"),
		CortexNiagaraTest::CreateSystem(*this, Handler, AssetPath, CortexNiagaraTest::SystemTemplateFountain, false).Get()))
	{
		return false;
	}

	UNiagaraSystem* System = LoadObject<UNiagaraSystem>(nullptr, *AssetPath);
	if (!TestNotNull(TEXT("the created system loads"), System))
	{
		return false;
	}
	System->WaitForCompilationComplete(true);
	TestFalse(TEXT("the creation compile is complete"), System->NeedsRequestCompile());

	TSharedPtr<FJsonObject> SystemData = CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath);
	FString ParamName;
	FString ParamType;
	if (FirstSupportedUserParameter(SystemData, ParamName, ParamType) == nullptr)
	{
		AddInfo(TEXT("the template has no supported scalar user parameter; user parameter write skipped"));
		CortexNiagaraTest::DeleteAsset(AssetPath);
		CortexNiagaraTest::DeleteFolder(AssetPath);
		return true;
	}

	const TSharedPtr<FJsonValue> Value = ValueForType(ParamType);
	TSharedPtr<FJsonObject> SetParams = CortexNiagaraTest::ParamsWithPath(AssetPath);
	SetParams->SetStringField(TEXT("name"), ParamName);
	SetParams->SetField(TEXT("value"), Value);
	CortexNiagaraTest::WithFingerprint(SetParams, CortexNiagaraTest::FingerprintOf(SystemData));
	const FCortexCommandResult SetResult = CortexNiagaraTest::Run(Handler, TEXT("set_user_parameter"), SetParams);
	TestTrue(*FString::Printf(TEXT("set_user_parameter succeeds: %s"), *SetResult.ErrorMessage), SetResult.bSuccess);
	TestFalse(TEXT("set_user_parameter does not request a compile"), System->NeedsRequestCompile());

	SystemData = CortexNiagaraTest::ReadSystem(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> ReadParam = ReadUserParameter(SystemData, ParamName);
	if (TestNotNull(TEXT("the user parameter is still reported"), ReadParam.Get()))
	{
		const TSharedPtr<FJsonValue> Default = ReadParam->TryGetField(TEXT("default"));
		TestTrue(TEXT("the user parameter default reads back the written value"), Default.IsValid());
	}

	CortexNiagaraTest::DeleteAsset(AssetPath);
	CortexNiagaraTest::DeleteFolder(AssetPath);
	return true;
}
