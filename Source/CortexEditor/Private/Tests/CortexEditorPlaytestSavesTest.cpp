// Isolated save folder for playtests (issue 534): a session started with save_dir=isolated reads and writes saves in
// Saved/Cortex/PlaytestSaves, never in Saved/SaveGames.
//
// These tests never write to or delete from the project's save folder. The redirect and seed tests run on folders
// they create under Saved/Automation; the play-session test saves only after it has seen the redirect in place, and
// only reads the save folder to show that nothing arrived there.
//
// Everything in the anonymous namespace is module-unique: native unity builds merge anonymous namespaces across
// this module's test translation units.

#include "Misc/AutomationTest.h"
#include "CortexEditorCommandHandler.h"
#include "CortexEditorPlaytestSaveProbe.h"
#include "CortexPlaytestSaves.h"
#include "CortexTypes.h"
#include "Editor.h"
#include "Editor/EditorEngine.h"
#include "Engine/World.h"
#include "GameFramework/SaveGame.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "HAL/FileManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Settings/LevelEditorPlaySettings.h"
#include "Tests/AutomationCommon.h"

namespace
{
constexpr double CortexPlaytestSavesTimeoutSeconds = 30.0;

FString CortexSavesUniqueName()
{
	return TEXT("CortexTest_") + FGuid::NewGuid().ToString().Right(12);
}

FString CortexSavesFile(const FString& Folder, const FString& Slot)
{
	return Folder / Slot + TEXT(".sav");
}

/** Reads the disk below every wrapper, so a redirect cannot answer for the folder that was asked about. */
bool CortexSavesOnDisk(const FString& Folder, const FString& Slot)
{
	return IPlatformFile::GetPlatformPhysical().FileExists(*CortexSavesFile(Folder, Slot));
}

/** Folders of this test run's own, removed by the test that made them. */
struct FCortexSavesScratch
{
	const FString Root = FPaths::ConvertRelativePathToFull(
		FPaths::ProjectSavedDir() / TEXT("Automation/CortexPlaytestSaves") / CortexSavesUniqueName());
	FCortexPlaytestSaves::FFolders Folders{ Root / TEXT("SaveGames"), Root / TEXT("Isolated"), Root / TEXT("SeedSets") };

	~FCortexSavesScratch()
	{
		FCortexPlaytestSaves::End();
		IFileManager::Get().DeleteDirectory(*Root, false, true);
	}
};

/** Calls a command that must be refused without queuing anything. */
void CortexSavesExpectRefusal(FAutomationTestBase& Test, FCortexEditorCommandHandler& Handler,
	const TSharedRef<FJsonObject>& Params, const FString& Code, const TCHAR* What)
{
	const FCortexCommandResult Result = Handler.Execute(TEXT("start_pie"), Params, [](FCortexCommandResult) {});
	Test.TestFalse(*FString::Printf(TEXT("%s: not accepted"), What), Result.bIsDeferred);
	Test.TestEqual(*FString::Printf(TEXT("%s: code"), What), Result.ErrorCode, Code);
	Test.TestFalse(*FString::Printf(TEXT("%s: nothing is redirected"), What), FCortexPlaytestSaves::IsActive());
	if (Result.bIsDeferred)
	{
		GEditor->CancelRequestPlaySession();
		FCortexPlaytestSaves::End();
	}
}

TSharedRef<FJsonObject> CortexSavesParams(const TCHAR* SaveDir, const TCHAR* Seed = nullptr)
{
	TSharedRef<FJsonObject> Params = MakeShared<FJsonObject>();
	if (SaveDir)
	{
		Params->SetStringField(TEXT("save_dir"), SaveDir);
	}
	if (Seed)
	{
		Params->SetStringField(TEXT("save_seed"), Seed);
	}
	return Params;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPlaytestSavesRefusalTest,
	"Cortex.Editor.PlaytestSaves.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPlaytestSavesRefusalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (GEditor == nullptr || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddError(TEXT("The playtest saves test requires an editor with no PIE session"));
		return false;
	}

	FCortexEditorCommandHandler Handler;
	CortexSavesExpectRefusal(*this, Handler, CortexSavesParams(TEXT("elsewhere")), CortexErrorCodes::InvalidField, TEXT("unknown save_dir"));
	TSharedRef<FJsonObject> NotAString = MakeShared<FJsonObject>();
	NotAString->SetBoolField(TEXT("save_dir"), true);
	CortexSavesExpectRefusal(*this, Handler, NotAString, CortexErrorCodes::InvalidField, TEXT("non-string save_dir"));
	CortexSavesExpectRefusal(*this, Handler, CortexSavesParams(nullptr, TEXT("any")), CortexErrorCodes::InvalidField, TEXT("seed without isolated"));
	CortexSavesExpectRefusal(*this, Handler, CortexSavesParams(TEXT("project"), TEXT("any")), CortexErrorCodes::InvalidField, TEXT("seed with project"));
	CortexSavesExpectRefusal(*this, Handler, CortexSavesParams(TEXT("isolated"), TEXT("../Config")), CortexErrorCodes::InvalidField, TEXT("seed name with a path"));
	CortexSavesExpectRefusal(*this, Handler, CortexSavesParams(TEXT("isolated"), *CortexSavesUniqueName()), CortexErrorCodes::InvalidField, TEXT("missing seed set"));

	// Further processes would not be redirected.
	ULevelEditorPlaySettings* Settings = GetMutableDefault<ULevelEditorPlaySettings>();
	bool bOneProcess = true;
	int32 Clients = 1;
	Settings->GetRunUnderOneProcess(bOneProcess);
	Settings->GetPlayNumberOfClients(Clients);
	Settings->SetRunUnderOneProcess(false);
	Settings->SetPlayNumberOfClients(2);
	TestFalse(TEXT("two processes are not this process"), FCortexPlaytestSaves::RunsInThisProcess(*Settings));
	CortexSavesExpectRefusal(*this, Handler, CortexSavesParams(TEXT("isolated")), CortexErrorCodes::PIEModeUnsupported, TEXT("clients in further processes"));
	// A client added during such a session would be a further process too, whatever it started with.
	Settings->SetPlayNumberOfClients(1);
	TestFalse(TEXT("one client without one process may gain another"), FCortexPlaytestSaves::RunsInThisProcess(*Settings));
	Settings->SetRunUnderOneProcess(bOneProcess);
	Settings->SetPlayNumberOfClients(Clients);

	// A session someone else queued would end the redirect when it replaces the world.
	FRequestPlaySessionParams Foreign;
	GEditor->RequestPlaySession(Foreign);
	CortexSavesExpectRefusal(*this, Handler, CortexSavesParams(TEXT("isolated")), CortexErrorCodes::PIEAlreadyActive, TEXT("a queued foreign session"));
	GEditor->CancelRequestPlaySession();

	TestTrue(TEXT("this project uses the file save system"), FCortexPlaytestSaves::UsesFileSaveSystem());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPlaytestSavesRedirectTest,
	"Cortex.Editor.PlaytestSaves.Redirect",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPlaytestSavesRedirectTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSavesScratch Scratch;
	const FString& Saves = Scratch.Folders.Saves;
	const FString& Isolated = Scratch.Folders.Isolated;
	const FString Kept = TEXT("Kept");
	const FString Made = TEXT("Made");
	TestTrue(TEXT("a save exists before the redirect"), FFileHelper::SaveStringToFile(TEXT("kept"), *CortexSavesFile(Saves, Kept)));

	FString Error;
	if (!TestTrue(TEXT("begin"), FCortexPlaytestSaves::Begin(FString(), false, Error, Scratch.Folders)))
	{
		AddError(Error);
		return true;
	}
	IFileManager& Files = IFileManager::Get();
	TestTrue(TEXT("active"), FCortexPlaytestSaves::IsActive());
	TestFalse(TEXT("the earlier save is not visible"), Files.FileExists(*CortexSavesFile(Saves, Kept)));
	Files.Delete(*CortexSavesFile(Saves, Kept), false, false, true);
	TestTrue(TEXT("save"), FFileHelper::SaveStringToFile(TEXT("made"), *CortexSavesFile(Saves, Made)));
	TestTrue(TEXT("the save is in the isolated folder"), CortexSavesOnDisk(Isolated, Made));
	TestFalse(TEXT("the save is not in the redirected folder"), CortexSavesOnDisk(Saves, Made));
	FString Text;
	TestTrue(TEXT("load"), FFileHelper::LoadFileToString(Text, *CortexSavesFile(Saves, Made)) && Text == TEXT("made"));

	TArray<FString> Names;
	Files.FindFiles(Names, *(Saves / TEXT("*.sav")), true, false);
	TestEqual(TEXT("find lists only the isolated save"), FString::Join(Names, TEXT(",")), Made + TEXT(".sav"));
	TArray<FString> Paths;
	Files.FindFilesRecursive(Paths, *Saves, TEXT("*.sav"), true, false);
	if (TestEqual(TEXT("recursive find"), Paths.Num(), 1))
	{
		TestTrue(TEXT("found paths are under the folder that was asked for"), Paths[0].StartsWith(Saves));
	}

	// Other spellings of the same folder lead to the same place.
	const FString UpperCase = Scratch.Root / TEXT("SAVEGAMES/Made.sav");
	const FString ThroughParent = Saves / TEXT("../SaveGames/Kept.sav");
	const FString Backslashes = Saves.Replace(TEXT("/"), TEXT("\\")) + TEXT("\\Made.sav");
	FString Relative = Saves / TEXT("Made.sav");
	FPaths::MakePathRelativeTo(Relative, FPlatformProcess::BaseDir());
	TestTrue(TEXT("upper case"), Files.FileExists(*UpperCase));
	TestTrue(TEXT("backslashes"), Files.FileExists(*Backslashes));
	TestTrue(TEXT("relative"), Files.FileExists(*Relative));
	TestFalse(TEXT("a path through .. does not reach the earlier save"), Files.FileExists(*ThroughParent));
	TestFalse(TEXT("nor one that leaves the folder and comes back"),
		Files.FileExists(*(Scratch.Folders.Isolated / TEXT("../SaveGames/Kept.sav"))));
	Paths.Reset();
	Files.FindFilesRecursive(Paths, *Scratch.Root, TEXT("Kept.sav"), true, false);
	TestEqual(TEXT("a walk of the parent does not meet the earlier save"), Paths.Num(), 0);

	TestTrue(TEXT("move within the folder"),Files.Move(*CortexSavesFile(Saves, TEXT("Moved")), *CortexSavesFile(Saves, Made)));
	TestTrue(TEXT("the move stays isolated"), CortexSavesOnDisk(Isolated, TEXT("Moved")));
	TestTrue(TEXT("delete"), Files.Delete(*CortexSavesFile(Saves, TEXT("Moved"))));
	TestFalse(TEXT("deleted"), CortexSavesOnDisk(Isolated, TEXT("Moved")));

	// A sibling whose name only starts like the save folder is another folder.
	const FString Sibling = Scratch.Root / TEXT("SaveGamesBackup/x.sav");
	TestTrue(TEXT("write beside the save folder"), FFileHelper::SaveStringToFile(TEXT("x"), *Sibling));
	TestTrue(TEXT("other paths are not redirected"), IPlatformFile::GetPlatformPhysical().FileExists(*Sibling));

	FCortexPlaytestSaves::End();
	TestFalse(TEXT("ended"), FCortexPlaytestSaves::IsActive());
	TestTrue(TEXT("the earlier save is untouched"), Files.FileExists(*CortexSavesFile(Saves, Kept)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPlaytestSavesSeedTest,
	"Cortex.Editor.PlaytestSaves.Seed",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPlaytestSavesSeedTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSavesScratch Scratch;
	const FString& Isolated = Scratch.Folders.Isolated;
	const FString Set = TEXT("mid_game-1");
	const FString SetDir = Scratch.Folders.SeedSets / Set;
	TestTrue(TEXT("seed file"), FFileHelper::SaveStringToFile(TEXT("seed"), *CortexSavesFile(SetDir, TEXT("Slot"))));
	TestTrue(TEXT("nested seed file"), FFileHelper::SaveStringToFile(TEXT("seed"), *CortexSavesFile(SetDir / TEXT("profile"), TEXT("Slot"))));

	FString Error;
	TestTrue(TEXT("seeded begin"), FCortexPlaytestSaves::Begin(Set, false, Error, Scratch.Folders));
	TestTrue(TEXT("the seeded save is visible"), IFileManager::Get().FileExists(*CortexSavesFile(Scratch.Folders.Saves, TEXT("Slot"))));
	TestTrue(TEXT("nested seed files are copied"), CortexSavesOnDisk(Isolated / TEXT("profile"), TEXT("Slot")));
	TSharedRef<FJsonObject> Reply = MakeShared<FJsonObject>();
	FCortexPlaytestSaves::WriteReply(*Reply);
	FString SaveDir, SavePath, SaveSeed;
	int32 Seeded = 0;
	Reply->TryGetStringField(TEXT("save_dir"), SaveDir);
	Reply->TryGetStringField(TEXT("save_path"), SavePath);
	Reply->TryGetStringField(TEXT("save_seed"), SaveSeed);
	Reply->TryGetNumberField(TEXT("seeded_files"), Seeded);
	TestEqual(TEXT("save_dir"), SaveDir, FString(TEXT("isolated")));
	TestEqual(TEXT("save_path"), SavePath, Isolated);
	TestEqual(TEXT("save_seed"), SaveSeed, Set);
	TestEqual(TEXT("seeded_files"), Seeded, 2);

	TestTrue(TEXT("kept begin"), FCortexPlaytestSaves::Begin(FString(), true, Error, Scratch.Folders));
	TestTrue(TEXT("a kept begin keeps the contents"), CortexSavesOnDisk(Isolated, TEXT("Slot")));
	TestTrue(TEXT("empty begin"), FCortexPlaytestSaves::Begin(FString(), false, Error, Scratch.Folders));
	TestFalse(TEXT("a new begin empties the folder"), CortexSavesOnDisk(Isolated, TEXT("Slot")));
	TestFalse(TEXT("a missing set refuses"), FCortexPlaytestSaves::Begin(TEXT("absent"), false, Error, Scratch.Folders));
	TestFalse(TEXT("and leaves nothing redirected"), FCortexPlaytestSaves::IsActive());
	return true;
}

namespace
{
struct FCortexSavesSession
{
	TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	FCortexCommandResult Reply;
	bool bReplied = false;
	/** Set when the redirect was not there: nothing is saved then. */
	bool bAbandoned = false;
	FDelegateHandle TearDownHandle;
	const FString During = CortexSavesUniqueName();
	const FString TearDown = CortexSavesUniqueName();
	const FString Async = CortexSavesUniqueName();
};

void CortexSavesCall(FAutomationTestBase& Test, const TSharedRef<FCortexSavesSession>& Session, const TCHAR* Command,
	const TSharedRef<FJsonObject>& Params)
{
	Session->bReplied = false;
	const FCortexCommandResult Result = Session->Handler->Execute(Command, Params, [Session](FCortexCommandResult Completed)
	{
		Session->Reply = MoveTemp(Completed);
		Session->bReplied = true;
	});
	Test.TestTrue(*FString::Printf(TEXT("%s is accepted (%s)"), Command, *Result.ErrorMessage), Result.bIsDeferred);
	if (!Result.bIsDeferred)
	{
		Session->Reply = Result;
		Session->bReplied = true;
	}
}

USaveGame* CortexSavesGame()
{
	return NewObject<UCortexEditorPlaytestSaveProbe>();
}

bool CortexSavesWriteGame(const FString& Slot)
{
	// Never into the project's own folder: only while the redirect is in place.
	return FCortexPlaytestSaves::IsActive()
		&& UGameplayStatics::SaveGameToSlot(CortexSavesGame(), Slot, 0);
}

/** Runs Step once per frame until it returns true, or fails the test after the timeout. */
class FCortexSavesUntil : public IAutomationLatentCommand
{
public:
	FCortexSavesUntil(FAutomationTestBase* InTest, const TCHAR* InWhat, TFunction<bool()> InStep)
		: Test(InTest), What(InWhat), Step(MoveTemp(InStep))
	{
	}

	virtual bool Update() override
	{
		if (StartTime == 0.0)
		{
			StartTime = FPlatformTime::Seconds();
		}
		if (Step())
		{
			return true;
		}
		if (FPlatformTime::Seconds() - StartTime > CortexPlaytestSavesTimeoutSeconds)
		{
			Test->AddError(FString::Printf(TEXT("Timed out waiting for %s"), What));
			return true;
		}
		return false;
	}

private:
	FAutomationTestBase* Test;
	const TCHAR* What;
	TFunction<bool()> Step;
	double StartTime = 0.0;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPlaytestSavesPIETest,
	"Cortex.Editor.PlaytestSaves.PIESession",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPlaytestSavesPIETest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (GEditor == nullptr || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddError(TEXT("The playtest saves test requires an editor with no PIE session"));
		return false;
	}

	TSharedRef<FCortexSavesSession> Session = MakeShared<FCortexSavesSession>();
	FAutomationTestBase* Test = this;
	CortexSavesCall(*this, Session, TEXT("start_pie"), CortexSavesParams(TEXT("isolated")));

	ADD_LATENT_AUTOMATION_COMMAND(FCortexSavesUntil(this, TEXT("start_pie"), [Test, Session]()
	{
		if (!Session->bReplied)
		{
			return false;
		}
		Test->TestTrue(TEXT("start_pie succeeds"), Session->Reply.bSuccess);
		FString SaveDir, SavePath;
		if (Session->Reply.Data.IsValid())
		{
			Session->Reply.Data->TryGetStringField(TEXT("save_dir"), SaveDir);
			Session->Reply.Data->TryGetStringField(TEXT("save_path"), SavePath);
		}
		Test->TestEqual(TEXT("start_pie reports save_dir"), SaveDir, FString(TEXT("isolated")));
		Test->TestEqual(TEXT("start_pie reports save_path"), SavePath, FCortexPlaytestSaves::FFolders::Project().Isolated);
		if (!Test->TestTrue(TEXT("the session is redirected"), FCortexPlaytestSaves::IsActive()))
		{
			Session->bAbandoned = true;
			CortexSavesCall(*Test, Session, TEXT("stop_pie"), MakeShared<FJsonObject>());
			return true;
		}
		Test->TestTrue(TEXT("save during play"), CortexSavesWriteGame(Session->During));
		CortexSavesCall(*Test, Session, TEXT("restart_pie"), MakeShared<FJsonObject>());
		return true;
	}));

	ADD_LATENT_AUTOMATION_COMMAND(FCortexSavesUntil(this, TEXT("restart_pie"), [Test, Session]()
	{
		if (Session->bAbandoned)
		{
			return true;
		}
		if (!Session->bReplied)
		{
			return false;
		}
		Test->TestTrue(TEXT("restart_pie succeeds"), Session->Reply.bSuccess);
		Test->TestTrue(TEXT("restart_pie stays isolated"), FCortexPlaytestSaves::IsActive());
		Test->TestTrue(TEXT("restart_pie keeps the saves"), UGameplayStatics::DoesSaveGameExist(Session->During, 0));
		const FCortexCommandResult State = Session->Handler->Execute(TEXT("get_pie_state"), MakeShared<FJsonObject>());
		FString SaveDir;
		if (State.Data.IsValid())
		{
			State.Data->TryGetStringField(TEXT("save_dir"), SaveDir);
		}
		Test->TestEqual(TEXT("get_pie_state reports save_dir"), SaveDir, FString(TEXT("isolated")));

		// Games save from EndPlay and GameInstance shutdown, which run after the engine reports PIE ended.
		Session->TearDownHandle = FWorldDelegates::OnWorldBeginTearDown.AddLambda([Session](UWorld* World)
		{
			if (World && World->IsPlayInEditor())
			{
				CortexSavesWriteGame(Session->TearDown);
			}
		});
		if (FCortexPlaytestSaves::IsActive())
		{
			UGameplayStatics::AsyncSaveGameToSlot(CortexSavesGame(), Session->Async, 0);
		}
		CortexSavesCall(*Test, Session, TEXT("stop_pie"), MakeShared<FJsonObject>());
		return true;
	}));

	ADD_LATENT_AUTOMATION_COMMAND(FCortexSavesUntil(this, TEXT("stop_pie"), [Test, Session]()
	{
		if (!Session->bReplied || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress()
			|| FCortexPlaytestSaves::IsActive())
		{
			return false;
		}
		if (Session->bAbandoned)
		{
			return true;
		}
		FWorldDelegates::OnWorldBeginTearDown.Remove(Session->TearDownHandle);
		const FCortexPlaytestSaves::FFolders Folders = FCortexPlaytestSaves::FFolders::Project();
		for (const FString& Slot : { Session->During, Session->TearDown, Session->Async })
		{
			Test->TestTrue(*FString::Printf(TEXT("%s is in the isolated folder"), *Slot), CortexSavesOnDisk(Folders.Isolated, Slot));
			Test->TestFalse(*FString::Printf(TEXT("%s is not in the save folder"), *Slot), CortexSavesOnDisk(Folders.Saves, Slot));
		}

		// A play request cancelled before it starts must not leave the editor redirected.
		CortexSavesCall(*Test, Session, TEXT("start_pie"), CortexSavesParams(TEXT("isolated")));
		Test->TestTrue(TEXT("redirected for the queued session"), FCortexPlaytestSaves::IsActive());
		GEditor->CancelRequestPlaySession();
		return true;
	}));

	ADD_LATENT_AUTOMATION_COMMAND(FCortexSavesUntil(this, TEXT("a cancelled start to release the redirect"), [Session]()
	{
		return Session->bAbandoned || (Session->bReplied && !FCortexPlaytestSaves::IsActive());
	}));
	return true;
}
