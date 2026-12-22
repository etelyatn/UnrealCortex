#include "Misc/AutomationTest.h"
#include "Misc/EngineVersionComparison.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "CortexTypes.h"
#include "Editor.h"
#include "MuCO/CustomizableObjectInstanceDescriptor.h"
#include "MuCO/CustomizableObjectInstancePrivate.h"
#include "MuCO/CustomizableObjectParameterTypeDefinitions.h"
#include "MuCO/CustomizableObjectSystem.h"
#include "MuCO/CustomizableObjectSystemPrivate.h"
#include "MuCO/ICustomizableObjectEditorModule.h"
#include "Tests/CortexCOTestUtils.h"

namespace
{
	FString CortexCOGetString(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		FString Value;
		if (Object.IsValid())
		{
			Object->TryGetStringField(Field, Value);
		}
		return Value;
	}

	bool CortexCOHasOption(const TSharedPtr<FJsonObject>& Parameter, const TCHAR* Option)
	{
		const TArray<TSharedPtr<FJsonValue>>* Options = CortexCOTest::ArrayField(Parameter, TEXT("options"));
		if (Options == nullptr)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Options)
		{
			FString Candidate;
			if (Value.IsValid() && Value->TryGetString(Candidate) && Candidate == Option)
			{
				return true;
			}
		}
		return false;
	}

	void CortexCOUpdateParams(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& InstancePath,
		const TSharedPtr<FJsonObject>& Parameters,
		TSharedPtr<FJsonObject>& OutData)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("instance"), InstancePath);
		if (Parameters.IsValid())
		{
			Params->SetObjectField(TEXT("parameters"), Parameters);
		}
		const FCortexCommandResult Result = CortexCOTest::Run(Handler, TEXT("update_instance"), Params);
		if (!Result.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("update_instance failed: [%s] %s"), *Result.ErrorCode, *Result.ErrorMessage));
			OutData.Reset();
			return;
		}
		OutData = Result.Data;
	}

	TSharedPtr<FJsonObject> CortexCOSetParameterParams(
		const FString& InstancePath,
		const FString& Name,
		const TSharedPtr<FJsonValue>& Value,
		bool bSave = false)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("instance"), InstancePath);
		Params->SetStringField(TEXT("name"), Name);
		Params->SetField(TEXT("value"), Value);
		if (bSave)
		{
			Params->SetBoolField(TEXT("save"), true);
		}
		return Params;
	}

	inline void CortexCOAssertCompileSucceeded(FAutomationTestBase& Test, const TSharedPtr<FJsonObject>& Summary)
	{
		FString Status;
		Summary->TryGetStringField(TEXT("status"), Status);
		if (Status != TEXT("succeeded"))
		{
			Test.AddError(FString::Printf(TEXT("expected compile success: %s"), *CortexCOTest::Serialize(Summary)));
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOInstanceListAndUncompiledTest,
	"Cortex.CustomizableObject.Instance.ListAndUncompiled",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOInstanceListAndUncompiledTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_Uncompiled"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	CortexCOTest::CreateInstance(Scope, Object, Folder, TEXT("Inst_B"));
	CortexCOTest::CreateInstance(Scope, Object, Folder, TEXT("Inst_A"));
	FCortexCustomizableObjectCommandHandler Handler;

	// Uncompiled instance read must not log or fail.
	const TSharedPtr<FJsonObject> Uncompiled = CortexCOTest::GetInstanceData(*this, Handler, Folder / TEXT("Inst_A"));
	if (TestNotNull(TEXT("uncompiled get_instance succeeds"), Uncompiled.Get()))
	{
		TestFalse(TEXT("uncompiled object reports compiled false"), Uncompiled->GetBoolField(TEXT("compiled")));
		TestEqual(TEXT("uncompiled object has no parameters"), Uncompiled->GetIntegerField(TEXT("parameter_count")), 0);
		const TArray<TSharedPtr<FJsonValue>>* Params = CortexCOTest::ArrayField(Uncompiled, TEXT("parameters"));
		TestTrue(TEXT("uncompiled parameters array is empty"), Params != nullptr && Params->Num() == 0);
	}

	// list_instances paging and validation.
	TSharedPtr<FJsonObject> ListParams = CortexCOTest::MakeJson();
	ListParams->SetStringField(TEXT("path_filter"), Folder);
	ListParams->SetNumberField(TEXT("limit"), 1);
	const FCortexCommandResult ListOne = CortexCOTest::Run(Handler, TEXT("list_instances"), ListParams);
	TestTrue(TEXT("list_instances succeeds"), ListOne.bSuccess);
	if (ListOne.bSuccess)
	{
		TestEqual(TEXT("list total is two"), ListOne.Data->GetIntegerField(TEXT("total")), 2);
		TestEqual(TEXT("list page has one entry"), ListOne.Data->GetIntegerField(TEXT("count")), 1);
		TestTrue(TEXT("list has more"), ListOne.Data->GetBoolField(TEXT("has_more")));
		TestEqual(TEXT("list next_offset is one"), ListOne.Data->GetIntegerField(TEXT("next_offset")), 1);
		const TArray<TSharedPtr<FJsonValue>>* Entries = CortexCOTest::ArrayField(ListOne.Data, TEXT("instances"));
		if (Entries != nullptr && Entries->Num() == 1)
		{
			const TSharedPtr<FJsonObject> Entry = (*Entries)[0]->AsObject();
			TestEqual(TEXT("sorted list starts with Inst_A"),
				CortexCOGetString(Entry, TEXT("name")), FString(TEXT("Inst_A")));
		}
	}

	TSharedPtr<FJsonObject> BadList = CortexCOTest::MakeJson();
	BadList->SetStringField(TEXT("path_filter"), TEXT("/NotAMount"));
	const FCortexCommandResult BadListResult = CortexCOTest::Run(Handler, TEXT("list_instances"), BadList);
	TestFalse(TEXT("non-mount path_filter is refused"), BadListResult.bSuccess);
	TestEqual(TEXT("non-mount path_filter is INVALID_FIELD"), BadListResult.ErrorCode, CortexErrorCodes::InvalidField);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOInstanceParametersTest,
	"Cortex.CustomizableObject.Instance.ListsParametersAndPagination",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOInstanceParametersTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_Instance");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_Instance"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	if (!CortexCOTest::BuildCharacterFixture(*this, *Handler, AssetPath))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> CompileData = CortexCOTest::StartCompile(*this, *Handler, AssetPath);
	if (!TestNotNull(TEXT("compile starts"), CompileData.Get()))
	{
		return false;
	}
	FString CompileJobId;
	CompileData->TryGetStringField(TEXT("job_id"), CompileJobId);
	CortexCOTest::AddJobWait(*this, Handler, CompileJobId, 240.0,
		[this, Scope, Handler, Folder, AssetPath, Object](const TSharedPtr<FJsonObject>& Summary)
		{
			CortexCOAssertCompileSucceeded(*this, Summary);
			FString Status;
			Summary->TryGetStringField(TEXT("status"), Status);
			if (Status != TEXT("succeeded"))
			{
				return;
			}
			CortexCOTest::CreateInstance(*Scope, Object, Folder, TEXT("Inst_Character"));
			const FString InstancePath = Folder / TEXT("Inst_Character");
			const TSharedPtr<FJsonObject> Data = CortexCOTest::GetInstanceData(*this, *Handler, InstancePath);
			if (!TestNotNull(TEXT("get_instance succeeds"), Data.Get()))
			{
				return;
			}
			TestTrue(TEXT("compiled flag is true"), Data->GetBoolField(TEXT("compiled")));
			TestTrue(TEXT("parameter_count is at least three"), Data->GetIntegerField(TEXT("parameter_count")) >= 3);

			const TSharedPtr<FJsonObject> Outfit = CortexCOTest::FindParameter(Data, TEXT("Outfit"));
			if (TestNotNull(TEXT("Outfit parameter is listed"), Outfit.Get()))
			{
				TestEqual(TEXT("Outfit is enum"), Outfit->GetStringField(TEXT("type")), FString(TEXT("enum")));
				TestTrue(TEXT("Outfit offers Casual"), CortexCOHasOption(Outfit, TEXT("Casual")));
				TestTrue(TEXT("Outfit offers Formal"), CortexCOHasOption(Outfit, TEXT("Formal")));
				TestEqual(TEXT("Outfit default is Casual"), Outfit->GetStringField(TEXT("default")), FString(TEXT("Casual")));
				TestEqual(TEXT("Outfit value is Casual"), Outfit->GetStringField(TEXT("value")), FString(TEXT("Casual")));
			}
			const TSharedPtr<FJsonObject> Hat = CortexCOTest::FindParameter(Data, TEXT("Hat"));
			if (TestNotNull(TEXT("Hat parameter is listed"), Hat.Get()))
			{
				TestEqual(TEXT("Hat is bool"), Hat->GetStringField(TEXT("type")), FString(TEXT("bool")));
				TestEqual(TEXT("Hat value is boolean"), Hat->TryGetField(TEXT("value"))->Type, EJson::Boolean);
			}
			const TSharedPtr<FJsonObject> BodyMesh = CortexCOTest::FindParameter(Data, TEXT("BodyMesh"));
			if (TestNotNull(TEXT("BodyMesh parameter is listed"), BodyMesh.Get()))
			{
				TestEqual(TEXT("BodyMesh is skeletal_mesh"), BodyMesh->GetStringField(TEXT("type")), FString(TEXT("skeletal_mesh")));
				TestEqual(TEXT("BodyMesh allowed_class is SkeletalMesh"),
					BodyMesh->GetStringField(TEXT("allowed_class")), FString(TEXT("/Script/Engine.SkeletalMesh")));
				TestTrue(TEXT("BodyMesh value is the Manny mesh"),
					BodyMesh->GetStringField(TEXT("value")).Contains(TEXT("SKM_Manny_Simple")));
				TestTrue(TEXT("BodyMesh default is the Manny mesh"),
					BodyMesh->GetStringField(TEXT("default")).Contains(TEXT("SKM_Manny_Simple")));
			}
			const TArray<TSharedPtr<FJsonValue>>* Components = CortexCOTest::ArrayField(Data, TEXT("components"));
			TestTrue(TEXT("components list Body"), Components != nullptr && Components->Num() == 1
				&& (*Components)[0]->AsObject()->GetStringField(TEXT("name")) == TEXT("Body"));

			// Paging.
			TSharedPtr<FJsonObject> PageParams = CortexCOTest::MakeJson();
			PageParams->SetNumberField(TEXT("limit"), 1);
			const TSharedPtr<FJsonObject> Page = CortexCOTest::GetInstanceData(*this, *Handler, InstancePath, PageParams);
			if (TestNotNull(TEXT("paged get_instance succeeds"), Page.Get()))
			{
				TestEqual(TEXT("parameter_count still reports total"), Page->GetIntegerField(TEXT("parameter_count")), Data->GetIntegerField(TEXT("parameter_count")));
				TestEqual(TEXT("limit 1 returns one parameter"), Page->GetIntegerField(TEXT("returned_count")), 1);
				TestTrue(TEXT("has_more is true"), Page->GetBoolField(TEXT("has_more")));
				TestEqual(TEXT("next_offset is one"), Page->GetIntegerField(TEXT("next_offset")), 1);
			}
			TSharedPtr<FJsonObject> OptionParams = CortexCOTest::MakeJson();
			OptionParams->SetStringField(TEXT("parameter"), TEXT("Outfit"));
			OptionParams->SetNumberField(TEXT("option_offset"), 1);
			OptionParams->SetNumberField(TEXT("option_limit"), 1);
			const TSharedPtr<FJsonObject> OptionPage = CortexCOTest::GetInstanceData(*this, *Handler, InstancePath, OptionParams);
			if (TestNotNull(TEXT("option paging succeeds"), OptionPage.Get()))
			{
				const TArray<TSharedPtr<FJsonValue>>* Params = CortexCOTest::ArrayField(OptionPage, TEXT("parameters"));
				if (TestTrue(TEXT("selected parameter is returned"), Params != nullptr && Params->Num() == 1))
				{
					const TSharedPtr<FJsonObject> Selected = (*Params)[0]->AsObject();
					TestEqual(TEXT("options_total is two"), Selected->GetIntegerField(TEXT("options_total")), 2);
					const TArray<TSharedPtr<FJsonValue>>* Options = CortexCOTest::ArrayField(Selected, TEXT("options"));
					TestTrue(TEXT("one option page item"), Options != nullptr && Options->Num() == 1);
					if (Options != nullptr && Options->Num() == 1)
					{
						TestEqual(TEXT("second option is Formal"), (*Options)[0]->AsString(), FString(TEXT("Formal")));
					}
					TestFalse(TEXT("last option page is not truncated"), Selected->GetBoolField(TEXT("options_truncated")));
					TestTrue(TEXT("last option page has no next offset"), !Selected->HasField(TEXT("options_next_offset")));
				}
			}

			// Unforced update: stored equals effective afterwards.
			TSharedPtr<FJsonObject> UpdateData;
			CortexCOUpdateParams(*this, *Handler, InstancePath, nullptr, UpdateData);
			FString UpdateJobId;
			if (!TestNotNull(TEXT("update starts"), UpdateData.Get()) || !UpdateData->TryGetStringField(TEXT("job_id"), UpdateJobId))
			{
				return;
			}
			CortexCOTest::AddJobWait(*this, Handler, UpdateJobId, 240.0,
				[this, Scope, Handler, Folder, InstancePath](const TSharedPtr<FJsonObject>& UpdateSummary)
				{
					FString UpdateStatus;
					UpdateSummary->TryGetStringField(TEXT("status"), UpdateStatus);
					TestEqual(TEXT("unforced update succeeds"), UpdateStatus, FString(TEXT("succeeded")));
					if (UpdateStatus != TEXT("succeeded"))
					{
						AddError(CortexCOTest::Serialize(UpdateSummary));
						return;
					}
					const TSharedPtr<FJsonObject> After = CortexCOTest::GetInstanceData(*this, *Handler, InstancePath);
					const TSharedPtr<FJsonObject> OutfitAfter = CortexCOTest::FindParameter(After, TEXT("Outfit"));
					if (TestNotNull(TEXT("Outfit still listed after update"), OutfitAfter.Get()))
					{
						TestEqual(TEXT("stored value equals effective value when unforced"),
							OutfitAfter->GetStringField(TEXT("value")), OutfitAfter->GetStringField(TEXT("effective_value")));
					}
				});
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOInstanceSetParameterTest,
	"Cortex.CustomizableObject.Instance.SetParameter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOInstanceSetParameterTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_Set");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_Set"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	if (!CortexCOTest::BuildCharacterFixture(*this, *Handler, AssetPath))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> CompileData = CortexCOTest::StartCompile(*this, *Handler, AssetPath);
	if (!TestNotNull(TEXT("compile starts"), CompileData.Get()))
	{
		return false;
	}
	FString CompileJobId;
	CompileData->TryGetStringField(TEXT("job_id"), CompileJobId);
	CortexCOTest::AddJobWait(*this, Handler, CompileJobId, 240.0,
		[this, Scope, Handler, Folder, AssetPath, Object](const TSharedPtr<FJsonObject>& Summary)
		{
			CortexCOAssertCompileSucceeded(*this, Summary);
			FString Status;
			Summary->TryGetStringField(TEXT("status"), Status);
			if (Status != TEXT("succeeded"))
			{
				return;
			}
			UCustomizableObjectInstance* RawInstance = CortexCOTest::CreateInstance(*Scope, Object, Folder, TEXT("Inst_Set"));
			if (!TestNotNull(TEXT("instance is created"), RawInstance))
			{
				return;
			}
			const FString InstancePath = Folder / TEXT("Inst_Set");
			RawInstance->GetOutermost()->SetDirtyFlag(false);

			const FCortexCommandResult SetFormal = CortexCOTest::Run(*Handler, TEXT("set_parameter"),
				CortexCOSetParameterParams(InstancePath, TEXT("Outfit"), MakeShared<FJsonValueString>(TEXT("Formal"))));
			if (TestTrue(*FString::Printf(TEXT("set Outfit Formal succeeds: %s"), *SetFormal.ErrorMessage), SetFormal.bSuccess))
			{
				TestEqual(TEXT("previous value is Casual"), SetFormal.Data->GetStringField(TEXT("previous")), FString(TEXT("Casual")));
				TestEqual(TEXT("readback value is Formal"), SetFormal.Data->GetStringField(TEXT("value")), FString(TEXT("Formal")));
				TestTrue(TEXT("set_parameter reports applied"), SetFormal.Data->GetBoolField(TEXT("applied")));
				TestTrue(TEXT("set_parameter reports needs_update"), SetFormal.Data->GetBoolField(TEXT("needs_update")));
			}
			TestTrue(TEXT("set_parameter dirties the package"), RawInstance->GetOutermost()->IsDirty());
			TestFalse(TEXT("undo is available"), GEditor != nullptr ? !GEditor->UndoTransaction() : true);
			const TSharedPtr<FJsonObject> AfterUndo = CortexCOTest::GetInstanceData(*this, *Handler, InstancePath);
			const TSharedPtr<FJsonObject> OutfitAfterUndo = CortexCOTest::FindParameter(AfterUndo, TEXT("Outfit"));
			if (TestNotNull(TEXT("Outfit listed after undo"), OutfitAfterUndo.Get()))
			{
				TestEqual(TEXT("undo restores Casual"), OutfitAfterUndo->GetStringField(TEXT("value")), FString(TEXT("Casual")));
			}

			const FCortexCommandResult SetInvalid = CortexCOTest::Run(*Handler, TEXT("set_parameter"),
				CortexCOSetParameterParams(InstancePath, TEXT("Outfit"), MakeShared<FJsonValueString>(TEXT("Nope"))));
			TestFalse(TEXT("invalid option is refused"), SetInvalid.bSuccess);
			TestEqual(TEXT("invalid option code is INVALID_OPTION"), SetInvalid.ErrorCode, CortexCustomizableObjectErrorCodes::InvalidOption);
			if (SetInvalid.Data.IsValid())
			{
				const TArray<TSharedPtr<FJsonValue>>* Allowed = CortexCOTest::ArrayField(SetInvalid.Data, TEXT("allowed"));
				TestTrue(TEXT("invalid option error carries allowed values"), Allowed != nullptr && Allowed->Num() == 2);
			}
			const TSharedPtr<FJsonObject> AfterInvalid = CortexCOTest::GetInstanceData(*this, *Handler, InstancePath);
			TestEqual(TEXT("invalid option leaves value unchanged"),
				CortexCOTest::FindParameter(AfterInvalid, TEXT("Outfit"))->GetStringField(TEXT("value")),
				FString(TEXT("Casual")));

			const FCortexCommandResult SetMissing = CortexCOTest::Run(*Handler, TEXT("set_parameter"),
				CortexCOSetParameterParams(InstancePath, TEXT("Missing"), MakeShared<FJsonValueString>(TEXT("x"))));
			TestFalse(TEXT("missing parameter is refused"), SetMissing.bSuccess);
			TestEqual(TEXT("missing parameter is PARAMETER_NOT_FOUND"), SetMissing.ErrorCode, CortexErrorCodes::ParameterNotFound);

			const FCortexCommandResult SetWrongType = CortexCOTest::Run(*Handler, TEXT("set_parameter"),
				CortexCOSetParameterParams(InstancePath, TEXT("Hat"), MakeShared<FJsonValueString>(TEXT("yes"))));
			TestFalse(TEXT("wrong type is refused"), SetWrongType.bSuccess);
			TestEqual(TEXT("wrong type is INVALID_VALUE"), SetWrongType.ErrorCode, CortexErrorCodes::InvalidValue);
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOUpdateInvalidOptionTest,
	"Cortex.CustomizableObject.Update.InvalidOptionAndStoredInvalid",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOUpdateInvalidOptionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_Update");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_Update"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	if (!CortexCOTest::BuildCharacterFixture(*this, *Handler, AssetPath))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> CompileData = CortexCOTest::StartCompile(*this, *Handler, AssetPath);
	if (!TestNotNull(TEXT("compile starts"), CompileData.Get()))
	{
		return false;
	}
	FString CompileJobId;
	CompileData->TryGetStringField(TEXT("job_id"), CompileJobId);
	CortexCOTest::AddJobWait(*this, Handler, CompileJobId, 240.0,
		[this, Scope, Handler, Folder, AssetPath, Object](const TSharedPtr<FJsonObject>& Summary)
		{
			CortexCOAssertCompileSucceeded(*this, Summary);
			FString Status;
			Summary->TryGetStringField(TEXT("status"), Status);
			if (Status != TEXT("succeeded"))
			{
				return;
			}
			UCustomizableObjectInstance* Instance = CortexCOTest::CreateInstance(*Scope, Object, Folder, TEXT("Inst_Update"));
			if (!TestNotNull(TEXT("instance is created"), Instance))
			{
				return;
			}
			const FString InstancePath = Folder / TEXT("Inst_Update");

			// Invalid supplied option is reported and not applied.
			TSharedPtr<FJsonObject> Parameters = CortexCOTest::MakeJson();
			Parameters->SetStringField(TEXT("Outfit"), TEXT("Nope"));
			Parameters->SetBoolField(TEXT("Hat"), true);
			TSharedPtr<FJsonObject> UpdateImmediate;
			CortexCOUpdateParams(*this, *Handler, InstancePath, Parameters, UpdateImmediate);
			FString UpdateJobId;
			if (!TestNotNull(TEXT("update returns data"), UpdateImmediate.Get())
				|| !UpdateImmediate->TryGetStringField(TEXT("job_id"), UpdateJobId))
			{
				return;
			}
			const TSharedPtr<FJsonObject> AppliedHat = CortexCOTest::FindApplied(UpdateImmediate, TEXT("Hat"));
			const TSharedPtr<FJsonObject> IgnoredOutfit = CortexCOTest::FindIgnored(UpdateImmediate, TEXT("Outfit"));
			if (TestNotNull(TEXT("Hat is reported applied"), AppliedHat.Get()))
			{
				TestEqual(TEXT("Hat applied value is true"), AppliedHat->TryGetField(TEXT("value"))->AsBool(), true);
			}
			if (TestNotNull(TEXT("Outfit is reported ignored"), IgnoredOutfit.Get()))
			{
				TestEqual(TEXT("Outfit ignored value is Nope"), IgnoredOutfit->GetStringField(TEXT("value")), FString(TEXT("Nope")));
				TestEqual(TEXT("Outfit ignored reason is invalid_option"), IgnoredOutfit->GetStringField(TEXT("reason")), FString(TEXT("invalid_option")));
				const TArray<TSharedPtr<FJsonValue>>* Allowed = CortexCOTest::ArrayField(IgnoredOutfit, TEXT("allowed"));
				TestTrue(TEXT("ignored row lists allowed options"), Allowed != nullptr && Allowed->Num() == 2);
			}
			const TSharedPtr<FJsonObject> StoredAfterInvalid = CortexCOTest::GetInstanceData(*this, *Handler, InstancePath);
			TestEqual(TEXT("invalid option was not applied"),
				CortexCOTest::FindParameter(StoredAfterInvalid, TEXT("Outfit"))->GetStringField(TEXT("value")),
				FString(TEXT("Casual")));
			TestEqual(TEXT("valid Hat was applied"),
				CortexCOTest::FindParameter(StoredAfterInvalid, TEXT("Hat"))->TryGetField(TEXT("value"))->AsBool(), true);

			CortexCOTest::AddJobWait(*this, Handler, UpdateJobId, 240.0,
				[this, Scope, Handler, Folder, InstancePath, Instance, UpdateJobId](const TSharedPtr<FJsonObject>& UpdateSummary)
				{
					FString TerminalStatus;
					UpdateSummary->TryGetStringField(TEXT("status"), TerminalStatus);
					if (TestEqual(TEXT("update with invalid option still succeeds"), TerminalStatus, FString(TEXT("succeeded"))))
					{
						const TSharedPtr<FJsonObject>* Result = nullptr;
						if (TestTrue(TEXT("terminal update has result"),
							UpdateSummary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr))
						{
							const FString UpdateResult = (*Result)->GetStringField(TEXT("update_result"));
							TestTrue(TEXT("update_result is success or warning"),
								UpdateResult == TEXT("success") || UpdateResult == TEXT("warning"));
						}
						const TSharedPtr<FJsonObject> IgnoredPage = CortexCOTest::GetJobField(*this, *Handler, UpdateJobId, TEXT("ignored"));
						const TArray<TSharedPtr<FJsonValue>>* IgnoredItems = CortexCOTest::ArrayField(IgnoredPage, TEXT("items"));
						TestTrue(TEXT("terminal result repeats ignored row"),
							IgnoredItems != nullptr && IgnoredItems->Num() == 1
							&& (*IgnoredItems)[0]->AsObject()->GetStringField(TEXT("name")) == TEXT("Outfit"));
						const TSharedPtr<FJsonObject> AppliedPage = CortexCOTest::GetJobField(*this, *Handler, UpdateJobId, TEXT("applied"));
						const TArray<TSharedPtr<FJsonValue>>* AppliedItems = CortexCOTest::ArrayField(AppliedPage, TEXT("items"));
						if (TestTrue(TEXT("terminal result has applied Hat"),
							AppliedItems != nullptr && AppliedItems->Num() == 1))
						{
							const TSharedPtr<FJsonObject> Applied = (*AppliedItems)[0]->AsObject();
							TestEqual(TEXT("applied name is Hat"), Applied->GetStringField(TEXT("name")), FString(TEXT("Hat")));
							TestTrue(TEXT("applied has effective_value"), Applied->HasField(TEXT("effective_value")));
							if (Applied->HasField(TEXT("effective_value")))
							{
								TestTrue(TEXT("effective Hat is true"), Applied->TryGetField(TEXT("effective_value"))->AsBool());
							}
						}
						const TSharedPtr<FJsonObject> ComponentPage = CortexCOTest::GetJobField(*this, *Handler, UpdateJobId, TEXT("components"));
						const TArray<TSharedPtr<FJsonValue>>* ComponentItems = CortexCOTest::ArrayField(ComponentPage, TEXT("items"));
						TestTrue(TEXT("components list Body with a mesh"),
							ComponentItems != nullptr && ComponentItems->Num() >= 1
							&& (*ComponentItems)[0]->AsObject()->GetStringField(TEXT("name")) == TEXT("Body")
							&& !(*ComponentItems)[0]->AsObject()->TryGetField(TEXT("skeletal_mesh"))->IsNull());

						// Seed a stale stored enum option directly into the instance descriptor.
						FCustomizableObjectInstanceDescriptor& Descriptor = Instance->GetPrivate()->GetDescriptor();
#if UE_VERSION_OLDER_THAN(5, 9, 0)
						for (FCustomizableObjectIntParameterValue& Entry : Descriptor.IntParameters)
						{
							if (Entry.ParameterName == TEXT("Outfit"))
							{
								Entry.ParameterValueName = TEXT("Nope");
							}
						}
#else
						// 5.9 stores only the parameters that were set, so the entry may not exist yet.
						Descriptor.IntParameterValues.FindOrAdd(TEXT("Outfit")).Value = TEXT("Nope");
#endif
						Instance->Modify();
						TSharedPtr<FJsonObject> SeedParams = CortexCOTest::MakeJson();
						SeedParams->SetStringField(TEXT("instance"), InstancePath);
						SeedParams->SetObjectField(TEXT("parameters"), [&]()
						{
							TSharedPtr<FJsonObject> P = CortexCOTest::MakeJson();
							P->SetBoolField(TEXT("Hat"), false);
							return P;
						}());
						const FCortexCommandResult Refused = CortexCOTest::Run(*Handler, TEXT("update_instance"), SeedParams);
						TestFalse(TEXT("stale stored option refuses update"), Refused.bSuccess);
						TestEqual(TEXT("stale stored option is INVALID_OPTION"), Refused.ErrorCode, CortexCustomizableObjectErrorCodes::InvalidOption);
						if (Refused.Data.IsValid())
						{
							const TArray<TSharedPtr<FJsonValue>>* DetailsIgnored = CortexCOTest::ArrayField(Refused.Data, TEXT("ignored"));
							TestTrue(TEXT("refusal details name the stale option"),
								DetailsIgnored != nullptr && DetailsIgnored->Num() >= 1
								&& (*DetailsIgnored)[0]->AsObject()->GetStringField(TEXT("name")) == TEXT("Outfit"));
						}
						const TSharedPtr<FJsonObject> AfterRefusal = CortexCOTest::GetInstanceData(*this, *Handler, InstancePath);
						TestTrue(TEXT("staged valid change is not applied on refusal"),
							CortexCOTest::FindParameter(AfterRefusal, TEXT("Hat"))->TryGetField(TEXT("value"))->AsBool() == true);

						// Supplying a valid Outfit value corrects the staged descriptor.
						TSharedPtr<FJsonObject> CorrectParams = CortexCOTest::MakeJson();
						CorrectParams->SetStringField(TEXT("instance"), InstancePath);
						TSharedPtr<FJsonObject> CorrectMap = CortexCOTest::MakeJson();
						CorrectMap->SetStringField(TEXT("Outfit"), TEXT("Casual"));
						CorrectParams->SetObjectField(TEXT("parameters"), CorrectMap);
						const FCortexCommandResult Corrected = CortexCOTest::Run(*Handler, TEXT("update_instance"), CorrectParams);
						if (!TestTrue(TEXT("supplying a valid option allows update"), Corrected.bSuccess))
						{
							return;
						}
						FString CorrectJobId;
						Corrected.Data->TryGetStringField(TEXT("job_id"), CorrectJobId);
						CortexCOTest::AddJobWait(*this, Handler, CorrectJobId, 240.0,
							[this, Scope, Handler, InstancePath, Instance, CorrectJobId](const TSharedPtr<FJsonObject>& CorrectSummary)
							{
								FString CorrectStatus;
								CorrectSummary->TryGetStringField(TEXT("status"), CorrectStatus);
								TestEqual(TEXT("corrected update succeeds"), CorrectStatus, FString(TEXT("succeeded")));
								if (CorrectStatus != TEXT("succeeded"))
								{
									return;
								}

								// State-forced effective value differs from stored value.
								Instance->SetCurrentState(TEXT("FormalState"));
								Instance->Modify();
								TSharedPtr<FJsonObject> StateParams = CortexCOTest::MakeJson();
								StateParams->SetStringField(TEXT("instance"), InstancePath);
								TSharedPtr<FJsonObject> StateMap = CortexCOTest::MakeJson();
								StateMap->SetStringField(TEXT("Outfit"), TEXT("Casual"));
								StateParams->SetObjectField(TEXT("parameters"), StateMap);
								const FCortexCommandResult Forced = CortexCOTest::Run(*Handler, TEXT("update_instance"), StateParams);
								if (!TestTrue(TEXT("state-forced update starts"), Forced.bSuccess))
								{
									return;
								}
								FString ForcedJobId;
								Forced.Data->TryGetStringField(TEXT("job_id"), ForcedJobId);
								CortexCOTest::AddJobWait(*this, Handler, ForcedJobId, 240.0,
									[this, Scope, Handler, InstancePath, ForcedJobId](const TSharedPtr<FJsonObject>& ForcedSummary)
									{
										FString ForcedStatus;
										ForcedSummary->TryGetStringField(TEXT("status"), ForcedStatus);
										TestEqual(TEXT("state-forced update succeeds"), ForcedStatus, FString(TEXT("succeeded")));
										if (ForcedStatus != TEXT("succeeded"))
										{
											return;
										}
										const TSharedPtr<FJsonObject>* Result = nullptr;
										if (TestTrue(TEXT("state-forced result exists"),
											ForcedSummary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr))
										{
											TestTrue(TEXT("committed_changed is true"), (*Result)->GetBoolField(TEXT("committed_changed")));
										}
										const TSharedPtr<FJsonObject> AppliedPage = CortexCOTest::GetJobField(*this, *Handler, ForcedJobId, TEXT("applied"));
										const TArray<TSharedPtr<FJsonValue>>* AppliedItems = CortexCOTest::ArrayField(AppliedPage, TEXT("items"));
										if (TestTrue(TEXT("state-forced applied Outfit exists"), AppliedItems != nullptr && AppliedItems->Num() == 1))
										{
											const TSharedPtr<FJsonObject> Applied = (*AppliedItems)[0]->AsObject();
											TestEqual(TEXT("stored applied value is Casual"), Applied->GetStringField(TEXT("value")), FString(TEXT("Casual")));
											TestTrue(TEXT("applied has effective_value"), Applied->HasField(TEXT("effective_value")));
											if (Applied->HasField(TEXT("effective_value")))
											{
												TestEqual(TEXT("effective value is Formal"), Applied->TryGetField(TEXT("effective_value"))->AsString(), FString(TEXT("Formal")));
											}
										}
										const TSharedPtr<FJsonObject> StateRead = CortexCOTest::GetInstanceData(*this, *Handler, InstancePath);
										const TSharedPtr<FJsonObject> Outfit = CortexCOTest::FindParameter(StateRead, TEXT("Outfit"));
										if (TestNotNull(TEXT("Outfit listed in state-forced read"), Outfit.Get()))
										{
											TestEqual(TEXT("stored value is Casual"), Outfit->GetStringField(TEXT("value")), FString(TEXT("Casual")));
											TestEqual(TEXT("effective value is Formal"), Outfit->GetStringField(TEXT("effective_value")), FString(TEXT("Formal")));
										}
									});
							});
					}
				});
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOUpdateRecordedRejectionTest,
	"Cortex.CustomizableObject.Update.RecordedRejectionAndUncompiledRefusal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOUpdateRecordedRejectionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_Reject");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_Reject"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	UCustomizableObject* UncompiledObject = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_NeverCompiled"));
	if (!TestNotNull(TEXT("uncompiled CO is created"), UncompiledObject))
	{
		return false;
	}
	CortexCOTest::CreateInstance(*Scope, UncompiledObject, Folder, TEXT("Inst_Uncompiled"));
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();

	// Uncompiled update refusal.
	TSharedPtr<FJsonObject> BadUpdate = CortexCOTest::MakeJson();
	BadUpdate->SetStringField(TEXT("instance"), Folder / TEXT("Inst_Uncompiled"));
	const FCortexCommandResult UncompiledResult = CortexCOTest::Run(*Handler, TEXT("update_instance"), BadUpdate);
	TestFalse(TEXT("uncompiled update is refused"), UncompiledResult.bSuccess);
	TestEqual(TEXT("uncompiled update is OBJECT_NOT_COMPILED"), UncompiledResult.ErrorCode,
		CortexCustomizableObjectErrorCodes::ObjectNotCompiled);

	if (!CortexCOTest::BuildCharacterFixture(*this, *Handler, AssetPath))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> CompileData = CortexCOTest::StartCompile(*this, *Handler, AssetPath);
	if (!TestNotNull(TEXT("compile starts"), CompileData.Get()))
	{
		return false;
	}
	FString CompileJobId;
	CompileData->TryGetStringField(TEXT("job_id"), CompileJobId);
	CortexCOTest::AddJobWait(*this, Handler, CompileJobId, 240.0,
		[this, Scope, Handler, Folder, AssetPath, Object](const TSharedPtr<FJsonObject>& Summary)
		{
			CortexCOAssertCompileSucceeded(*this, Summary);
			FString Status;
			Summary->TryGetStringField(TEXT("status"), Status);
			if (Status != TEXT("succeeded"))
			{
				return;
			}
			CortexCOTest::CreateInstance(*Scope, Object, Folder, TEXT("Inst_Reject"));
			const FString InstancePath = Folder / TEXT("Inst_Reject");
			const FCortexCommandResult Invalid = CortexCOTest::Run(*Handler, TEXT("set_parameter"),
				CortexCOSetParameterParams(InstancePath, TEXT("Outfit"), MakeShared<FJsonValueString>(TEXT("Nope"))));
			TestEqual(TEXT("recorded rejection set is INVALID_OPTION"), Invalid.ErrorCode, CortexCustomizableObjectErrorCodes::InvalidOption);

			TSharedPtr<FJsonObject> BadParameters = CortexCOTest::MakeJson();
			BadParameters->SetStringField(TEXT("instance"), InstancePath);
			BadParameters->SetStringField(TEXT("parameters"), TEXT("not-an-object"));
			const FCortexCommandResult BadParametersResult = CortexCOTest::Run(*Handler, TEXT("update_instance"), BadParameters);
			TestFalse(TEXT("non-object parameters are refused"), BadParametersResult.bSuccess);
			TestEqual(TEXT("non-object parameters are INVALID_FIELD"),
				BadParametersResult.ErrorCode, CortexErrorCodes::InvalidField);

			TSharedPtr<FJsonObject> UpdateImmediate;
			CortexCOUpdateParams(*this, *Handler, InstancePath, nullptr, UpdateImmediate);
			FString FirstJobId;
			if (!TestNotNull(TEXT("update after rejection starts"), UpdateImmediate.Get())
				|| !UpdateImmediate->TryGetStringField(TEXT("job_id"), FirstJobId))
			{
				return;
			}
			const TSharedPtr<FJsonObject> Ignored = CortexCOTest::FindIgnored(UpdateImmediate, TEXT("Outfit"));
			if (TestNotNull(TEXT("recorded rejection appears in ignored"), Ignored.Get()))
			{
				TestEqual(TEXT("recorded reason is invalid_option"), Ignored->GetStringField(TEXT("reason")), FString(TEXT("invalid_option")));
				TestTrue(TEXT("recorded ignored has allowed"), Ignored->HasField(TEXT("allowed")));
			}
			CortexCOTest::AddJobWait(*this, Handler, FirstJobId, 240.0,
				[this, Scope, Handler, InstancePath, FirstJobId](const TSharedPtr<FJsonObject>& FirstSummary)
				{
					FString FirstStatus;
					FirstSummary->TryGetStringField(TEXT("status"), FirstStatus);
					TestEqual(TEXT("first update after rejection succeeds"), FirstStatus, FString(TEXT("succeeded")));
					if (FirstStatus != TEXT("succeeded"))
					{
						return;
					}
					TSharedPtr<FJsonObject> SecondImmediate;
					CortexCOUpdateParams(*this, *Handler, InstancePath, nullptr, SecondImmediate);
					FString SecondJobId;
					if (!TestNotNull(TEXT("second update starts"), SecondImmediate.Get())
						|| !SecondImmediate->TryGetStringField(TEXT("job_id"), SecondJobId))
					{
						return;
					}
					const TArray<TSharedPtr<FJsonValue>>* IgnoredSecond = CortexCOTest::ArrayField(SecondImmediate, TEXT("ignored"));
					TestTrue(TEXT("recorded rejection is consumed"), IgnoredSecond == nullptr || IgnoredSecond->Num() == 0);
					CortexCOTest::AddJobWait(*this, Handler, SecondJobId, 240.0,
						[this, Scope, Handler](const TSharedPtr<FJsonObject>& SecondSummary)
						{
							FString SecondStatus;
							SecondSummary->TryGetStringField(TEXT("status"), SecondStatus);
							TestEqual(TEXT("second update succeeds"), SecondStatus, FString(TEXT("succeeded")));
						});
				});
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOUpdateClassificationTest,
	"Cortex.CustomizableObject.Update.ClassificationAndEngineConflict",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOUpdateClassificationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_Classify");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_Classify"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	if (!CortexCOTest::BuildCharacterFixture(*this, *Handler, AssetPath))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> CompileData = CortexCOTest::StartCompile(*this, *Handler, AssetPath);
	if (!TestNotNull(TEXT("compile starts"), CompileData.Get()))
	{
		return false;
	}
	const FString CompileJobId = CompileData->GetStringField(TEXT("job_id"));
	CortexCOTest::AddJobWait(*this, Handler, CompileJobId, 240.0,
		[this, Scope, Handler, Folder, AssetPath, Object](const TSharedPtr<FJsonObject>& CompileSummary)
		{
			CortexCOAssertCompileSucceeded(*this, CompileSummary);
			FString CompileStatus;
			CompileSummary->TryGetStringField(TEXT("status"), CompileStatus);
			if (CompileStatus != TEXT("succeeded"))
			{
				return;
			}
			UCustomizableObjectInstance* Instance = CortexCOTest::CreateInstance(*Scope, Object, Folder, TEXT("Inst_Classify"));
			if (!TestNotNull(TEXT("instance is created"), Instance))
			{
				return;
			}
			const FString InstancePath = Folder / TEXT("Inst_Classify");
			ICustomizableObjectEditorModule* EditorModule = ICustomizableObjectEditorModule::Get();
			if (!TestNotNull(TEXT("editor module is available"), EditorModule))
			{
				return;
			}

			// An engine-owned compile is reported as COMPILE_IN_PROGRESS while no Cortex job owns it.
			FCompileParams RawCompile;
			RawCompile.bAsync = true;
			RawCompile.bSkipIfCompiled = false;
			RawCompile.bSkipIfNotOutOfDate = false;
			EditorModule->CompileCustomizableObject(*Object, &RawCompile, true, true);
			TSharedPtr<FJsonObject> CompileParams = CortexCOTest::MakeJson();
			CompileParams->SetStringField(TEXT("asset_path"), AssetPath);
			const FCortexCommandResult CompileConflict = CortexCOTest::Run(*Handler, TEXT("compile"), CompileParams);
			TestFalse(TEXT("compile during engine-owned compile is refused"), CompileConflict.bSuccess);
			TestEqual(TEXT("compile during engine-owned compile is COMPILE_IN_PROGRESS"), CompileConflict.ErrorCode,
				CortexCustomizableObjectErrorCodes::CompileInProgress);
			TSharedPtr<FJsonObject> UpdateDuringRawCompile = CortexCOTest::MakeJson();
			UpdateDuringRawCompile->SetStringField(TEXT("instance"), InstancePath);
			const FCortexCommandResult UpdateConflict = CortexCOTest::Run(*Handler, TEXT("update_instance"), UpdateDuringRawCompile);
			TestFalse(TEXT("update during engine-owned compile is refused"), UpdateConflict.bSuccess);
			TestEqual(TEXT("update during engine-owned compile is COMPILE_IN_PROGRESS"), UpdateConflict.ErrorCode,
				CortexCustomizableObjectErrorCodes::CompileInProgress);
			TSharedPtr<FJsonObject> BakeDuringRawCompile = CortexCOTest::MakeJson();
			BakeDuringRawCompile->SetStringField(TEXT("instance"), InstancePath);
			BakeDuringRawCompile->SetStringField(TEXT("output_path"), Folder / TEXT("BakedClassify"));
			BakeDuringRawCompile->SetStringField(TEXT("base_name"), TEXT("ClassifyBake"));
			BakeDuringRawCompile->SetBoolField(TEXT("dry_run"), true);
			const FCortexCommandResult BakeConflict = CortexCOTest::Run(*Handler, TEXT("bake"), BakeDuringRawCompile);
			TestFalse(TEXT("bake during engine-owned compile is refused"), BakeConflict.bSuccess);
			TestEqual(TEXT("bake during engine-owned compile is COMPILE_IN_PROGRESS"), BakeConflict.ErrorCode,
				CortexCustomizableObjectErrorCodes::CompileInProgress);

			TSharedPtr<int32> CompileIdleTicks = MakeShared<int32>(0);
			CortexCOTest::AddConditionWait(*this, TEXT("engine-owned compile"), 240.0,
				[EditorModule, Object, CompileIdleTicks]()
				{
					if (!EditorModule->IsCompiling(*Object))
					{
						++(*CompileIdleTicks);
						return *CompileIdleTicks >= 2;
					}
					*CompileIdleTicks = 0;
					return false;
				},
				[this, Scope, Handler, Instance, InstancePath]()
				{
					auto StartUpdate = [this, Handler, InstancePath](
						const TSharedPtr<FJsonObject>& Parameters,
						FString& OutJobId) -> bool
					{
						TSharedPtr<FJsonObject> UpdateParams = CortexCOTest::MakeJson();
						UpdateParams->SetStringField(TEXT("instance"), InstancePath);
						if (Parameters.IsValid())
						{
							UpdateParams->SetObjectField(TEXT("parameters"), Parameters);
						}
						const FCortexCommandResult Result = CortexCOTest::Run(*Handler, TEXT("update_instance"), UpdateParams);
						if (!Result.bSuccess)
						{
							AddError(FString::Printf(TEXT("update_instance failed: [%s] %s"), *Result.ErrorCode, *Result.ErrorMessage));
							return false;
						}
						OutJobId = Result.Data->GetStringField(TEXT("job_id"));
						return true;
					};

					// Raw engine compiles reset instance committed state, so establish the baseline after the compile conflict check.
					TSharedPtr<FJsonObject> BaselineParameters = CortexCOTest::MakeJson();
					BaselineParameters->SetStringField(TEXT("Outfit"), TEXT("Formal"));
					FString BaselineJob;
					if (!StartUpdate(BaselineParameters, BaselineJob))
					{
						return;
					}
					CortexCOTest::AddJobWait(*this, Handler, BaselineJob, 240.0,
						[this, Scope, Handler, Instance, InstancePath, StartUpdate](const TSharedPtr<FJsonObject>& BaselineSummary)
						{
							FString BaselineStatus;
							BaselineSummary->TryGetStringField(TEXT("status"), BaselineStatus);
							if (!TestEqual(TEXT("baseline update succeeds"), BaselineStatus, FString(TEXT("succeeded"))))
							{
								return;
							}
							auto AreUpdatesIdle = [](TWeakObjectPtr<UCustomizableObjectInstance> WeakInstance) -> bool
							{
								UCustomizableObjectSystem* System = UCustomizableObjectSystem::GetInstance();
								if (System == nullptr || System->GetPrivate() == nullptr)
								{
									return true;
								}
								if (System->GetPrivate()->CurrentMutableOperation.IsValid())
								{
									return false;
								}
								UCustomizableObjectInstance* InstancePtr = WeakInstance.Get();
								if (InstancePtr == nullptr || InstancePtr->GetPrivate() == nullptr)
								{
									return true;
								}
								return !InstancePtr->GetPrivate()->HasCOInstanceFlags(
									ECOInstanceFlags::HasPendingHighPriorityUpdate | ECOInstanceFlags::HasPendingLowPriorityUpdate);
							};
							auto EnqueueRawDuplicateUpdate = [this](UCustomizableObjectInstance* InInstance) -> bool
							{
								UCustomizableObjectSystem* System = UCustomizableObjectSystem::GetInstance();
								if (!TestNotNull(TEXT("system is available"), System) || System->GetPrivate() == nullptr)
								{
									return false;
								}
								TSharedRef<FUpdateContextPrivate> Raw = MakeShared<FUpdateContextPrivate>();
								Raw->Instance = InInstance;
								Raw->bIsHighPriority = true;
								Raw->bForce = true;
								System->GetPrivate()->EnqueueUpdateSkeletalMesh(Raw);
								return true;
							};
							auto AddIdleWait = [this, AreUpdatesIdle, Instance](
								const FString& Label,
								TFunction<void()> OnIdle)
							{
								TSharedPtr<int32> IdleTicks = MakeShared<int32>(0);
								CortexCOTest::AddConditionWait(*this, Label, 240.0,
									[AreUpdatesIdle, Instance, IdleTicks]()
									{
										if (AreUpdatesIdle(Instance))
										{
											++(*IdleTicks);
											return *IdleTicks >= 2;
										}
										*IdleTicks = 0;
										return false;
									},
									MoveTemp(OnIdle));
							};

							// No-op update: ErrorOptimized with matching committed hash succeeds as already_current.
							FString CurrentJob;
							if (!StartUpdate(nullptr, CurrentJob)
								|| !EnqueueRawDuplicateUpdate(Instance))
							{
								return;
							}
							const TSharedPtr<FJsonObject> CurrentSummary = CortexCOTest::GetJob(*this, *Handler, CurrentJob);
							if (TestNotNull(TEXT("current summary exists"), CurrentSummary.Get()))
							{
								FString CurrentStatus;
								CurrentSummary->TryGetStringField(TEXT("status"), CurrentStatus);
								TestEqual(TEXT("already_current update succeeds"), CurrentStatus, FString(TEXT("succeeded")));
								const TSharedPtr<FJsonObject>* CurrentResult = nullptr;
								if (TestTrue(TEXT("already_current result exists"),
									CurrentSummary->TryGetObjectField(TEXT("result"), CurrentResult) && CurrentResult != nullptr))
								{
									TestEqual(TEXT("update_result is error_optimized"),
										(*CurrentResult)->GetStringField(TEXT("update_result")), FString(TEXT("error_optimized")));
									bool bAlreadyCurrent = false;
									bool bSuperseded = false;
									(*CurrentResult)->TryGetBoolField(TEXT("already_current"), bAlreadyCurrent);
									(*CurrentResult)->TryGetBoolField(TEXT("superseded"), bSuperseded);
									TestTrue(TEXT("already_current is true"), bAlreadyCurrent);
									TestFalse(TEXT("already_current update is not superseded"), bSuperseded);
								}
							}
							AddIdleWait(TEXT("raw current update"),
								[this, Scope, Handler, Instance, StartUpdate, EnqueueRawDuplicateUpdate, AddIdleWait]()
								{
									// Changed descriptor: ErrorOptimized before commit no longer matches the committed hash.
									TSharedPtr<FJsonObject> ChangedParameters = CortexCOTest::MakeJson();
									ChangedParameters->SetStringField(TEXT("Outfit"), TEXT("Casual"));
									FString SupersededJob;
									if (!StartUpdate(ChangedParameters, SupersededJob)
										|| !EnqueueRawDuplicateUpdate(Instance))
									{
										return;
									}
									const TSharedPtr<FJsonObject> SupersededSummary = CortexCOTest::GetJob(*this, *Handler, SupersededJob);
									if (TestNotNull(TEXT("superseded summary exists"), SupersededSummary.Get()))
									{
										FString SupersededStatus;
										SupersededSummary->TryGetStringField(TEXT("status"), SupersededStatus);
										TestEqual(TEXT("superseded update fails"), SupersededStatus, FString(TEXT("failed")));
										const TSharedPtr<FJsonObject>* SupersededResult = nullptr;
										if (TestTrue(TEXT("superseded result exists"),
											SupersededSummary->TryGetObjectField(TEXT("result"), SupersededResult) && SupersededResult != nullptr))
										{
											TestEqual(TEXT("superseded update_result is error_optimized"),
												(*SupersededResult)->GetStringField(TEXT("update_result")), FString(TEXT("error_optimized")));
											bool bSuperseded = false;
											bool bAlreadyCurrent = false;
											(*SupersededResult)->TryGetBoolField(TEXT("superseded"), bSuperseded);
											(*SupersededResult)->TryGetBoolField(TEXT("already_current"), bAlreadyCurrent);
											TestTrue(TEXT("superseded is true"), bSuperseded);
											TestFalse(TEXT("superseded update is not already_current"), bAlreadyCurrent);
										}
									}
									AddIdleWait(TEXT("raw superseded update"), []() {});
								});
						});
				});
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOAdmissionConflictsTest,
	"Cortex.CustomizableObject.Admission.Conflicts",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOAdmissionConflictsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_Admission");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_Admission"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	if (!CortexCOTest::BuildCharacterFixture(*this, *Handler, AssetPath))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> CompileData = CortexCOTest::StartCompile(*this, *Handler, AssetPath);
	if (!TestNotNull(TEXT("compile starts"), CompileData.Get()))
	{
		return false;
	}
	const FString CompileJobId = CompileData->GetStringField(TEXT("job_id"));
	CortexCOTest::AddJobWait(*this, Handler, CompileJobId, 240.0,
		[this, Scope, Handler, Folder, Object](const TSharedPtr<FJsonObject>& Summary)
		{
			CortexCOAssertCompileSucceeded(*this, Summary);
			FString Status;
			Summary->TryGetStringField(TEXT("status"), Status);
			if (Status != TEXT("succeeded"))
			{
				return;
			}
			UCustomizableObjectInstance* InstanceA = CortexCOTest::CreateInstance(*Scope, Object, Folder, TEXT("Inst_A"));
			UCustomizableObjectInstance* InstanceB = CortexCOTest::CreateInstance(*Scope, Object, Folder, TEXT("Inst_B"));
			if (!TestNotNull(TEXT("instance A is created"), InstanceA)
				|| !TestNotNull(TEXT("instance B is created"), InstanceB))
			{
				return;
			}
			const FString InstanceAPath = Folder / TEXT("Inst_A");
			const FString InstanceBPath = Folder / TEXT("Inst_B");

			TSharedPtr<FJsonObject> ParamsA = CortexCOTest::MakeJson();
			ParamsA->SetStringField(TEXT("instance"), InstanceAPath);
			TSharedPtr<FJsonObject> OutfitA = CortexCOTest::MakeJson();
			OutfitA->SetStringField(TEXT("Outfit"), TEXT("Formal"));
			ParamsA->SetObjectField(TEXT("parameters"), OutfitA);
			const FCortexCommandResult UpdateA = CortexCOTest::Run(*Handler, TEXT("update_instance"), ParamsA);
			if (!TestTrue(TEXT("update A starts"), UpdateA.bSuccess))
			{
				return;
			}
			const FString JobA = UpdateA.Data->GetStringField(TEXT("job_id"));

			// A second update on the same instance is refused while the first is active.
			TSharedPtr<FJsonObject> ParamsA2 = CortexCOTest::MakeJson();
			ParamsA2->SetStringField(TEXT("instance"), InstanceAPath);
			const FCortexCommandResult UpdateA2 = CortexCOTest::Run(*Handler, TEXT("update_instance"), ParamsA2);
			TestFalse(TEXT("second update on the same instance is refused"), UpdateA2.bSuccess);
			TestEqual(TEXT("second update on same instance is JOB_IN_PROGRESS"), UpdateA2.ErrorCode,
				CortexCustomizableObjectErrorCodes::JobInProgress);
			if (TestTrue(TEXT("same-instance refusal has details"), UpdateA2.ErrorDetails.IsValid()))
			{
				TestEqual(TEXT("same-instance refusal names the active job"),
					UpdateA2.ErrorDetails->GetStringField(TEXT("job_id")), JobA);
			}

			// A different instance of the same root may update concurrently.
			TSharedPtr<FJsonObject> ParamsB = CortexCOTest::MakeJson();
			ParamsB->SetStringField(TEXT("instance"), InstanceBPath);
			TSharedPtr<FJsonObject> HatB = CortexCOTest::MakeJson();
			HatB->SetBoolField(TEXT("Hat"), true);
			ParamsB->SetObjectField(TEXT("parameters"), HatB);
			const FCortexCommandResult UpdateB = CortexCOTest::Run(*Handler, TEXT("update_instance"), ParamsB);
			FString JobB;
			if (TestTrue(TEXT("update on a different instance starts"), UpdateB.bSuccess))
			{
				JobB = UpdateB.Data->GetStringField(TEXT("job_id"));
				TestNotEqual(TEXT("different-instance update has its own job"), JobB, JobA);
			}
			else
			{
				return;
			}

			// Compiling the owning root is refused while an update is active.
			TSharedPtr<FJsonObject> CompileParams = CortexCOTest::MakeJson();
			CompileParams->SetStringField(TEXT("asset_path"), Folder / TEXT("CO_Admission"));
			const FCortexCommandResult CompileWhileUpdate = CortexCOTest::Run(*Handler, TEXT("compile"), CompileParams);
			TestFalse(TEXT("compile during update is refused"), CompileWhileUpdate.bSuccess);
			TestEqual(TEXT("compile during update is JOB_IN_PROGRESS"), CompileWhileUpdate.ErrorCode,
				CortexCustomizableObjectErrorCodes::JobInProgress);
			if (TestTrue(TEXT("compile refusal has details"), CompileWhileUpdate.ErrorDetails.IsValid()))
			{
				TestTrue(TEXT("compile refusal names a job"), CompileWhileUpdate.ErrorDetails->HasField(TEXT("job_id")));
			}

			CortexCOTest::AddJobWait(*this, Handler, JobA, 240.0,
				[this, Scope, Handler, Folder, InstanceAPath, InstanceBPath, JobA, JobB](const TSharedPtr<FJsonObject>& SummaryA)
				{
					FString StatusA;
					SummaryA->TryGetStringField(TEXT("status"), StatusA);
					TestEqual(TEXT("update A succeeds"), StatusA, FString(TEXT("succeeded")));
					if (StatusA != TEXT("succeeded"))
					{
						return;
					}
					CortexCOTest::AddJobWait(*this, Handler, JobB, 240.0,
						[this, Scope, Handler, Folder, InstanceAPath, InstanceBPath](const TSharedPtr<FJsonObject>& SummaryB)
						{
							FString StatusB;
							SummaryB->TryGetStringField(TEXT("status"), StatusB);
							TestEqual(TEXT("update B succeeds"), StatusB, FString(TEXT("succeeded")));
							if (StatusB != TEXT("succeeded"))
							{
								return;
							}

							TSharedPtr<FJsonObject> BakeParamsA = CortexCOTest::MakeJson();
							BakeParamsA->SetStringField(TEXT("instance"), InstanceAPath);
							BakeParamsA->SetStringField(TEXT("output_path"), Folder / TEXT("BakedAdmissionA"));
							BakeParamsA->SetStringField(TEXT("base_name"), TEXT("BakedA"));
							BakeParamsA->SetBoolField(TEXT("save"), true);
							const FCortexCommandResult BakeA = CortexCOTest::Run(*Handler, TEXT("bake"), BakeParamsA);
							if (!TestTrue(TEXT("bake A starts"), BakeA.bSuccess))
							{
								AddError(FString::Printf(TEXT("bake A error [%s] %s"), *BakeA.ErrorCode, *BakeA.ErrorMessage));
								return;
							}
							const FString BakeJob = BakeA.Data->GetStringField(TEXT("job_id"));

							// A second bake is globally refused while one is active.
							TSharedPtr<FJsonObject> BakeParamsB = CortexCOTest::MakeJson();
							BakeParamsB->SetStringField(TEXT("instance"), InstanceBPath);
							BakeParamsB->SetStringField(TEXT("output_path"), Folder / TEXT("BakedAdmissionB"));
							BakeParamsB->SetStringField(TEXT("base_name"), TEXT("BakedB"));
							BakeParamsB->SetBoolField(TEXT("save"), true);
							const FCortexCommandResult BakeB = CortexCOTest::Run(*Handler, TEXT("bake"), BakeParamsB);
							TestFalse(TEXT("concurrent bake is refused"), BakeB.bSuccess);
							TestEqual(TEXT("concurrent bake is JOB_IN_PROGRESS"), BakeB.ErrorCode,
								CortexCustomizableObjectErrorCodes::JobInProgress);
							if (TestTrue(TEXT("concurrent bake refusal has details"), BakeB.ErrorDetails.IsValid()))
							{
								TestEqual(TEXT("concurrent bake names the active bake"),
									BakeB.ErrorDetails->GetStringField(TEXT("job_id")), BakeJob);
							}

							TSharedPtr<FJsonObject> UpdateDuringBake = CortexCOTest::MakeJson();
							UpdateDuringBake->SetStringField(TEXT("instance"), InstanceBPath);
							const FCortexCommandResult UpdateRefused = CortexCOTest::Run(*Handler, TEXT("update_instance"), UpdateDuringBake);
							TestFalse(TEXT("update during bake is refused"), UpdateRefused.bSuccess);
							TestEqual(TEXT("update during bake is JOB_IN_PROGRESS"), UpdateRefused.ErrorCode,
								CortexCustomizableObjectErrorCodes::JobInProgress);

							TSharedPtr<FJsonObject> CompileDuringBake = CortexCOTest::MakeJson();
							CompileDuringBake->SetStringField(TEXT("asset_path"), Folder / TEXT("CO_Admission"));
							const FCortexCommandResult CompileRefused = CortexCOTest::Run(*Handler, TEXT("compile"), CompileDuringBake);
							TestFalse(TEXT("compile during bake is refused"), CompileRefused.bSuccess);
							TestEqual(TEXT("compile during bake is JOB_IN_PROGRESS"), CompileRefused.ErrorCode,
								CortexCustomizableObjectErrorCodes::JobInProgress);

							CortexCOTest::AddJobWait(*this, Handler, BakeJob, 300.0,
								[this, Scope, Handler, BakeJob](const TSharedPtr<FJsonObject>& BakeSummary)
								{
									FString BakeStatus;
									BakeSummary->TryGetStringField(TEXT("status"), BakeStatus);
									TestEqual(TEXT("first bake succeeds"), BakeStatus, FString(TEXT("succeeded")));
									if (BakeStatus != TEXT("succeeded"))
									{
										AddError(CortexCOTest::Serialize(BakeSummary));
										return;
									}
									const TSharedPtr<FJsonObject> Packages = CortexCOTest::GetJobField(*this, *Handler, BakeJob, TEXT("saved_packages"));
									const TArray<TSharedPtr<FJsonValue>>* Items = CortexCOTest::ArrayField(Packages, TEXT("items"));
									if (Items != nullptr)
									{
										for (const TSharedPtr<FJsonValue>& Value : *Items)
										{
											const TSharedPtr<FJsonObject> Entry = Value.IsValid() ? Value->AsObject() : nullptr;
											FString AssetPathOut;
											if (Entry.IsValid() && Entry->TryGetStringField(TEXT("asset_path"), AssetPathOut))
											{
												Scope->TrackPackage(AssetPathOut);
											}
										}
									}
								});
						});
				});
		});
	return true;
}
