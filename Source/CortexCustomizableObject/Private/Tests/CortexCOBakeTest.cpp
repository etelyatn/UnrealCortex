#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "CortexTypes.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "Operations/CortexCOAsset.h"
#include "Tests/CortexCOTestUtils.h"

namespace
{
	TSharedPtr<FJsonObject> CortexCOBakeParams(
		const FString& InstancePath,
		const FString& OutputPath,
		bool bSave,
		const FString& BaseName = FString(),
		bool bDryRun = false)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("instance"), InstancePath);
		Params->SetStringField(TEXT("output_path"), OutputPath);
		if (bSave)
		{
			Params->SetBoolField(TEXT("save"), true);
		}
		if (!BaseName.IsEmpty())
		{
			Params->SetStringField(TEXT("base_name"), BaseName);
		}
		if (bDryRun)
		{
			Params->SetBoolField(TEXT("dry_run"), true);
		}
		return Params;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOBakeRequiresSaveTest,
	"Cortex.CustomizableObject.Bake.RequiresSaveAndValidation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOBakeRequiresSaveTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	const FString AssetPath = Folder / TEXT("CO_BakeSave");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_BakeSave"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	CortexCOTest::CreateInstance(Scope, Object, Folder, TEXT("Inst_BakeSave"));
	FCortexCustomizableObjectCommandHandler Handler;
	const FString InstancePath = Folder / TEXT("Inst_BakeSave");
	const FString OutputPath = Folder / TEXT("Baked");

	const FCortexCommandResult NoSave = CortexCOTest::Run(Handler, TEXT("bake"), CortexCOBakeParams(InstancePath, OutputPath, false));
	TestFalse(TEXT("bake without save is refused"), NoSave.bSuccess);
	TestEqual(TEXT("bake without save is SAVE_REQUIRED"), NoSave.ErrorCode, CortexCustomizableObjectErrorCodes::SaveRequired);

	TSharedPtr<FJsonObject> SaveFalse = CortexCOBakeParams(InstancePath, OutputPath, false);
	SaveFalse->SetBoolField(TEXT("save"), false);
	const FCortexCommandResult FalseSave = CortexCOTest::Run(Handler, TEXT("bake"), SaveFalse);
	TestFalse(TEXT("bake with save:false is refused"), FalseSave.bSuccess);
	TestEqual(TEXT("bake with save:false is SAVE_REQUIRED"), FalseSave.ErrorCode, CortexCustomizableObjectErrorCodes::SaveRequired);

	const FCortexCommandResult BadPath = CortexCOTest::Run(Handler, TEXT("bake"), CortexCOBakeParams(InstancePath, TEXT("/NotAMount/Baked"), true));
	TestFalse(TEXT("bake with non-mount output_path is refused"), BadPath.bSuccess);
	TestEqual(TEXT("non-mount output_path is INVALID_FIELD"), BadPath.ErrorCode, CortexErrorCodes::InvalidField);

	const FCortexCommandResult BadName = CortexCOTest::Run(Handler, TEXT("bake"), CortexCOBakeParams(InstancePath, OutputPath, true, TEXT("Bad:Name")));
	TestFalse(TEXT("bake with invalid base_name is refused"), BadName.bSuccess);
	TestEqual(TEXT("invalid base_name is INVALID_FIELD"), BadName.ErrorCode, CortexErrorCodes::InvalidField);

	const FCortexCommandResult Overwrite = CortexCOTest::Run(Handler, TEXT("bake"), CortexCOBakeParams(InstancePath, Folder, true, TEXT("CO_BakeSave")));
	TestFalse(TEXT("bake overwriting the owning CO is refused"), Overwrite.bSuccess);
	TestEqual(TEXT("owning CO overwrite is INVALID_FIELD"), Overwrite.ErrorCode, CortexErrorCodes::InvalidField);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOBakeWritesPackagesTest,
	"Cortex.CustomizableObject.Bake.WritesPackages",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOBakeWritesPackagesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_BakeGood");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_BakeGood"));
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
		[this, Scope, Handler, Folder, Object](const TSharedPtr<FJsonObject>& Summary)
		{
			FString Status;
			Summary->TryGetStringField(TEXT("status"), Status);
			if (TestEqual(TEXT("fixture compiles"), Status, FString(TEXT("succeeded"))))
			{
				CortexCOTest::CreateInstance(*Scope, Object, Folder, TEXT("Inst_BakeGood"));
				const FString InstancePath = Folder / TEXT("Inst_BakeGood");
				const FString OutputPath = Folder / TEXT("Baked");

				const FCortexCommandResult Dry = CortexCOTest::Run(*Handler, TEXT("bake"),
					CortexCOBakeParams(InstancePath, OutputPath, false, FString(), true));
				TestTrue(TEXT("dry_run without save succeeds"), Dry.bSuccess);
				if (Dry.bSuccess)
				{
					TestTrue(TEXT("dry_run reports dry_run true"), Dry.Data->GetBoolField(TEXT("dry_run")));
					TestFalse(TEXT("dry_run returns no job_id"), Dry.Data->HasField(TEXT("job_id")));
				}

				// Bake options: validated up front and reported as the effective configuration.
				TSharedPtr<FJsonObject> Prefixes = CortexCOTest::MakeJson();
				Prefixes->SetStringField(TEXT("skeletal_mesh"), TEXT("SKX_"));
				TSharedPtr<FJsonObject> Options = CortexCOTest::MakeJson();
				Options->SetBoolField(TEXT("replace_restricted_characters"), true);
				Options->SetObjectField(TEXT("prefixes"), Prefixes);
				TSharedPtr<FJsonObject> DryOptions = CortexCOBakeParams(InstancePath, OutputPath, false, FString(), true);
				DryOptions->SetObjectField(TEXT("options"), Options);
				const FCortexCommandResult DryWithOptions = CortexCOTest::Run(*Handler, TEXT("bake"), DryOptions);
				if (TestTrue(TEXT("dry_run with options succeeds"), DryWithOptions.bSuccess))
				{
					const TSharedPtr<FJsonObject>* Reported = nullptr;
					if (TestTrue(TEXT("dry_run reports bake_options"),
						DryWithOptions.Data->TryGetObjectField(TEXT("bake_options"), Reported) && Reported != nullptr))
					{
						TestTrue(TEXT("replace_restricted_characters is reported"), (*Reported)->GetBoolField(TEXT("replace_restricted_characters")));
						TestFalse(TEXT("unset generate_constant_material_instances reports the default"),
							(*Reported)->GetBoolField(TEXT("generate_constant_material_instances")));
						const TSharedPtr<FJsonObject>* ReportedPrefixes = nullptr;
						if (TestTrue(TEXT("prefixes are reported"),
							(*Reported)->TryGetObjectField(TEXT("prefixes"), ReportedPrefixes) && ReportedPrefixes != nullptr))
						{
							TestEqual(TEXT("custom prefix is reported"), (*ReportedPrefixes)->GetStringField(TEXT("skeletal_mesh")), FString(TEXT("SKX_")));
							TestEqual(TEXT("untouched prefix keeps the engine default"), (*ReportedPrefixes)->GetStringField(TEXT("skeleton")), FString(TEXT("SKEL_")));
						}
					}
				}
				for (const TCHAR* BadPrefix : { TEXT(""), TEXT("../x"), TEXT("A B"), TEXT("SK/") })
				{
					TSharedPtr<FJsonObject> BadPrefixes = CortexCOTest::MakeJson();
					BadPrefixes->SetStringField(TEXT("texture"), BadPrefix);
					TSharedPtr<FJsonObject> BadOptions = CortexCOTest::MakeJson();
					BadOptions->SetObjectField(TEXT("prefixes"), BadPrefixes);
					TSharedPtr<FJsonObject> BadDry = CortexCOBakeParams(InstancePath, OutputPath, false, FString(), true);
					BadDry->SetObjectField(TEXT("options"), BadOptions);
					const FCortexCommandResult BadResult = CortexCOTest::Run(*Handler, TEXT("bake"), BadDry);
					TestFalse(*FString::Printf(TEXT("prefix '%s' is refused"), BadPrefix), BadResult.bSuccess);
					TestEqual(TEXT("bad prefix is INVALID_VALUE"), BadResult.ErrorCode, CortexErrorCodes::InvalidValue);
				}
				TSharedPtr<FJsonObject> UnknownOptions = CortexCOTest::MakeJson();
				UnknownOptions->SetBoolField(TEXT("export_static_mesh"), true);
				TSharedPtr<FJsonObject> UnknownDry = CortexCOBakeParams(InstancePath, OutputPath, false, FString(), true);
				UnknownDry->SetObjectField(TEXT("options"), UnknownOptions);
				const FCortexCommandResult UnknownResult = CortexCOTest::Run(*Handler, TEXT("bake"), UnknownDry);
				TestEqual(TEXT("unknown bake option is INVALID_FIELD"), UnknownResult.ErrorCode, CortexErrorCodes::InvalidField);

				TSharedPtr<FJsonObject> StartParams = CortexCOBakeParams(InstancePath, OutputPath, true, TEXT("BakedCharacter"));
				StartParams->SetObjectField(TEXT("options"), Options);
				const FCortexCommandResult Start = CortexCOTest::Run(*Handler, TEXT("bake"), StartParams);
				FString BakeJobId;
				if (!TestTrue(TEXT("bake starts"), Start.bSuccess))
				{
					AddError(FString::Printf(TEXT("bake error [%s] %s"), *Start.ErrorCode, *Start.ErrorMessage));
					return;
				}
				if (!Start.Data->TryGetStringField(TEXT("job_id"), BakeJobId))
				{
					return;
				}
				CortexCOTest::AddJobWait(*this, Handler, BakeJobId, 300.0,
					[this, Scope, Handler, OutputPath, BakeJobId](const TSharedPtr<FJsonObject>& BakeSummary)
					{
						FString BakeStatus;
						BakeSummary->TryGetStringField(TEXT("status"), BakeStatus);
						if (BakeStatus != TEXT("succeeded"))
						{
							AddError(FString::Printf(TEXT("bake failed: %s"), *CortexCOTest::Serialize(BakeSummary)));
							return;
						}
						const TSharedPtr<FJsonObject>* Result = nullptr;
						if (TestTrue(TEXT("bake result exists"),
							BakeSummary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr))
						{
							TestTrue(TEXT("bake_succeeded is true"), (*Result)->GetBoolField(TEXT("bake_succeeded")));
							TestTrue(TEXT("saved_packages_total is positive"), (*Result)->GetIntegerField(TEXT("saved_packages_total")) > 0);
							const TSharedPtr<FJsonObject>* JobOptions = nullptr;
							if (TestTrue(TEXT("job result reports bake_options"),
								(*Result)->TryGetObjectField(TEXT("bake_options"), JobOptions) && JobOptions != nullptr))
							{
								const TSharedPtr<FJsonObject>* JobPrefixes = nullptr;
								(*JobOptions)->TryGetObjectField(TEXT("prefixes"), JobPrefixes);
								TestEqual(TEXT("job reports the applied skeletal mesh prefix"),
									JobPrefixes != nullptr ? (*JobPrefixes)->GetStringField(TEXT("skeletal_mesh")) : FString(), FString(TEXT("SKX_")));
							}
						}
						const TSharedPtr<FJsonObject> Page = CortexCOTest::GetJobField(*this, *Handler, BakeJobId, TEXT("saved_packages"));
						const TArray<TSharedPtr<FJsonValue>>* Items = CortexCOTest::ArrayField(Page, TEXT("items"));
						if (TestTrue(TEXT("saved_packages items are non-empty"), Items != nullptr && Items->Num() > 0))
						{
							bool bFoundCustomPrefix = false;
							for (const TSharedPtr<FJsonValue>& Value : *Items)
							{
								bFoundCustomPrefix |= Value->AsObject()->GetStringField(TEXT("asset_path")).Contains(TEXT("/SKX_"));
							}
							TestTrue(TEXT("the baked skeletal mesh uses the requested prefix"), bFoundCustomPrefix);
							for (const TSharedPtr<FJsonValue>& Value : *Items)
							{
								const TSharedPtr<FJsonObject> Entry = Value->AsObject();
								const FString AssetPathOut = Entry->GetStringField(TEXT("asset_path"));
								TestTrue(TEXT("baked asset is under the output folder"), AssetPathOut.StartsWith(OutputPath + TEXT("/")));
								TestEqual(TEXT("new packages report new_file"), Entry->GetStringField(TEXT("save_type")), FString(TEXT("new_file")));
								TestTrue(TEXT("baked package exists on disk"), FPackageName::DoesPackageExist(AssetPathOut));
								Scope->TrackPackage(AssetPathOut);
							}
						}
					});
			}
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOBakeFailedCompileRecoveryTest,
	"Cortex.CustomizableObject.Bake.FailedCompileThenBake",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOBakeFailedCompileRecoveryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	UCustomizableObject* BadObject = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_BakeBad"));
	UCustomizableObject* GoodObject = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_BakeAfterBad"));
	if (!TestNotNull(TEXT("bad CO is created"), BadObject) || !TestNotNull(TEXT("good CO is created"), GoodObject))
	{
		return false;
	}
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	const FString BadAssetPath = Folder / TEXT("CO_BakeBad");
	const FString GoodAssetPath = Folder / TEXT("CO_BakeAfterBad");
	if (!CortexCOTest::BuildCharacterFixture(*this, *Handler, BadAssetPath)
		|| !CortexCOTest::BuildCharacterFixture(*this, *Handler, GoodAssetPath))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> BadCompile = CortexCOTest::StartCompile(*this, *Handler, BadAssetPath);
	if (!TestNotNull(TEXT("bad compile starts"), BadCompile.Get()))
	{
		return false;
	}
	FString BadCompileJobId;
	BadCompile->TryGetStringField(TEXT("job_id"), BadCompileJobId);

	CortexCOTest::AddJobWait(*this, Handler, BadCompileJobId, 240.0,
		[this, Scope, Handler, Folder, BadAssetPath, BadObject, GoodObject](const TSharedPtr<FJsonObject>& BadSummary)
		{
			FString BadStatus;
			BadSummary->TryGetStringField(TEXT("status"), BadStatus);
			if (!TestEqual(TEXT("bad fixture compiles initially"), BadStatus, FString(TEXT("succeeded"))))
			{
				return;
			}
			UEdGraph* BadGraph = CortexCO::GetSourceGraph(BadObject);
			UEdGraphNode* BadBaseNode = CortexCO::FindBaseObjectNode(BadObject);
			if (BadGraph == nullptr || BadBaseNode == nullptr)
			{
				AddError(TEXT("bad fixture base node missing"));
				return;
			}
			BadGraph->RemoveNode(BadBaseNode);
			BadGraph->NotifyGraphChanged();
			CortexCOTest::CreateInstance(*Scope, BadObject, Folder, TEXT("Inst_BakeBad"));
			const FCortexCommandResult BadBake = CortexCOTest::Run(*Handler, TEXT("bake"),
				CortexCOBakeParams(Folder / TEXT("Inst_BakeBad"), Folder / TEXT("BakedBad"), true, TEXT("BadBake")));
			if (!TestTrue(TEXT("bad bake answers with a job"), BadBake.bSuccess))
			{
				AddError(FString::Printf(TEXT("bad bake error [%s] %s"), *BadBake.ErrorCode, *BadBake.ErrorMessage));
				return;
			}
			const TSharedPtr<FJsonObject>* BadResult = nullptr;
			if (TestTrue(TEXT("bad bake result is present"),
				BadBake.Data->TryGetObjectField(TEXT("result"), BadResult) && BadResult != nullptr))
			{
				TestFalse(TEXT("bad bake reports bake_succeeded false"), (*BadResult)->GetBoolField(TEXT("bake_succeeded")));
			}
			FString BadBakeJobId;
			BadBake.Data->TryGetStringField(TEXT("job_id"), BadBakeJobId);
			const TSharedPtr<FJsonObject> DiagPage = CortexCOTest::GetJobField(*this, *Handler, BadBakeJobId, TEXT("diagnostics"));
			const TArray<TSharedPtr<FJsonValue>>* Diags = CortexCOTest::ArrayField(DiagPage, TEXT("items"));
			TestTrue(TEXT("bad bake diagnostics include missing base node"),
				Diags != nullptr && Diags->Num() > 0
				&& (*Diags)[0]->AsObject()->GetStringField(TEXT("message")).Contains(TEXT("No base object node found")));

			// Now run a good bake; the failed bake must not leave an engine latch behind.
			const TSharedPtr<FJsonObject> GoodCompileAgain = CortexCOTest::StartCompile(*this, *Handler, Folder / TEXT("CO_BakeAfterBad"));
			if (!TestNotNull(TEXT("good compile starts after failed bake"), GoodCompileAgain.Get()))
			{
				return;
			}
			FString GoodJobId;
			GoodCompileAgain->TryGetStringField(TEXT("job_id"), GoodJobId);
			CortexCOTest::AddJobWait(*this, Handler, GoodJobId, 240.0,
				[this, Scope, Handler, Folder, GoodObject](const TSharedPtr<FJsonObject>& GoodSummary)
				{
					FString GoodStatus;
					GoodSummary->TryGetStringField(TEXT("status"), GoodStatus);
					if (!TestEqual(TEXT("good fixture recompiles"), GoodStatus, FString(TEXT("succeeded"))))
					{
						return;
					}
					CortexCOTest::CreateInstance(*Scope, GoodObject, Folder, TEXT("Inst_BakeGood"));
					const FCortexCommandResult GoodBake = CortexCOTest::Run(*Handler, TEXT("bake"),
						CortexCOBakeParams(Folder / TEXT("Inst_BakeGood"), Folder / TEXT("BakedGood"), true, TEXT("GoodBake")));
					if (!TestTrue(TEXT("good bake starts after failed bake"), GoodBake.bSuccess))
					{
						AddError(FString::Printf(TEXT("good bake error [%s] %s"), *GoodBake.ErrorCode, *GoodBake.ErrorMessage));
						return;
					}
					FString BakeJobId;
					GoodBake.Data->TryGetStringField(TEXT("job_id"), BakeJobId);
					CortexCOTest::AddJobWait(*this, Handler, BakeJobId, 300.0,
						[this, Scope, Handler](const TSharedPtr<FJsonObject>& BakeSummary)
						{
							FString BakeStatus;
							BakeSummary->TryGetStringField(TEXT("status"), BakeStatus);
							TestEqual(TEXT("good bake succeeds after failed bake"), BakeStatus, FString(TEXT("succeeded")));
							if (BakeStatus != TEXT("succeeded"))
							{
								AddError(CortexCOTest::Serialize(BakeSummary));
							}
						});
				});
		});
	return true;
}
