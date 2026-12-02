// Relative output_path resolution for editor.capture_screenshot (editor and PIE) and
// editor.capture_editor_panel (issue 292): relative paths resolve against FPaths::ProjectDir(),
// arbitrary absolute paths stay allowed, and invalid output_path values are refused without writing.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AssetRegistry/AssetRegistryModule.h"
#include "CortexCommandRouter.h"
#include "CortexEditorCommandHandler.h"
#include "CortexTypes.h"
#include "Curves/CurveFloat.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/App.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "Tests/AutomationCommon.h"
#include "UObject/Package.h"

namespace
{
constexpr double CortexIssue292PIETimeoutSeconds = 20.0;

FString CortexIssue292NormalizeFullPath(const FString& InPath)
{
	FString Normalized = InPath;
	FPaths::NormalizeFilename(Normalized);
	FPaths::CollapseRelativeDirectories(Normalized);
	FPaths::RemoveDuplicateSlashes(Normalized);
	return Normalized;
}

FString CortexIssue292ProjectFullPath(const FString& RelativePath)
{
	return CortexIssue292NormalizeFullPath(
		FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), RelativePath)));
}

FString CortexIssue292BaseFullPath(const FString& RelativePath)
{
	return CortexIssue292NormalizeFullPath(
		FPaths::ConvertRelativePathToFull(FPaths::Combine(FPlatformProcess::BaseDir(), RelativePath)));
}

void CortexIssue292DeleteIfExists(const FString& Path)
{
	if (!Path.IsEmpty() && IFileManager::Get().FileExists(*Path))
	{
		IFileManager::Get().Delete(*Path, false, true, true);
	}
}

void CortexIssue292RegisterEditor(FCortexCommandRouter& Router)
{
	Router.RegisterDomain(
		TEXT("editor"),
		TEXT("Cortex Editor"),
		TEXT("1.0.1"),
		MakeShared<FCortexEditorCommandHandler>());
}

struct FCortexIssue292PIEFixture
{
	FCortexCommandRouter Router;
	FString RelativePath;
	FString ExpectedProjectPath;
	FString UnexpectedBasePath;

	FCortexIssue292PIEFixture()
	{
		CortexIssue292RegisterEditor(Router);
	}
};

FString CortexIssue292ReadPIEState(FCortexCommandRouter& Router)
{
	const FCortexCommandResult State = Router.Execute(TEXT("editor.get_pie_state"), MakeShared<FJsonObject>());
	FString Value;
	if (State.bSuccess && State.Data.IsValid())
	{
		State.Data->TryGetStringField(TEXT("state"), Value);
	}
	return Value;
}

class FCortexIssue292StartPIE : public IAutomationLatentCommand
{
public:
	FCortexIssue292StartPIE(FAutomationTestBase* InTest, TSharedRef<FCortexIssue292PIEFixture> InFixture)
		: Test(InTest)
		, Fixture(MoveTemp(InFixture))
	{
	}

	virtual bool Update() override
	{
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("mode"), TEXT("new_window"));
		const FCortexCommandResult Result = Fixture->Router.Execute(
			TEXT("editor.start_pie"),
			Params,
			[](FCortexCommandResult) {});
		Test->TestTrue(TEXT("start_pie is accepted as deferred"), Result.bIsDeferred);
		return true;
	}

private:
	FAutomationTestBase* Test;
	TSharedRef<FCortexIssue292PIEFixture> Fixture;
};

class FCortexIssue292WaitForPIEState : public IAutomationLatentCommand
{
public:
	FCortexIssue292WaitForPIEState(
		FAutomationTestBase* InTest,
		TSharedRef<FCortexIssue292PIEFixture> InFixture,
		const TCHAR* InState)
		: Test(InTest)
		, Fixture(MoveTemp(InFixture))
		, TargetState(InState)
	{
	}

	virtual bool Update() override
	{
		if (StartTime == 0.0)
		{
			StartTime = FPlatformTime::Seconds();
		}
		if (CortexIssue292ReadPIEState(Fixture->Router) == TargetState)
		{
			return true;
		}
		if (FPlatformTime::Seconds() - StartTime > CortexIssue292PIETimeoutSeconds)
		{
			Test->AddError(FString::Printf(TEXT("Timed out waiting for PIE state '%s'"), TargetState));
			return true;
		}
		return false;
	}

private:
	FAutomationTestBase* Test;
	TSharedRef<FCortexIssue292PIEFixture> Fixture;
	const TCHAR* TargetState;
	double StartTime = 0.0;
};

class FCortexIssue292VerifyPIECapture : public IAutomationLatentCommand
{
public:
	FCortexIssue292VerifyPIECapture(FAutomationTestBase* InTest, TSharedRef<FCortexIssue292PIEFixture> InFixture)
		: Test(InTest)
		, Fixture(MoveTemp(InFixture))
	{
	}

	virtual bool Update() override
	{
		ON_SCOPE_EXIT
		{
			CortexIssue292DeleteIfExists(Fixture->ExpectedProjectPath);
			CortexIssue292DeleteIfExists(Fixture->UnexpectedBasePath);
		};

		if (!FSlateApplication::IsInitialized() || !FApp::CanEverRender())
		{
			Test->AddInfo(TEXT("Slate rendering unavailable; skipping PIE capture relative output_path check"));
			return true;
		}

		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("source"), TEXT("pie"));
		Params->SetStringField(TEXT("output_path"), Fixture->RelativePath);
		const FCortexCommandResult Result = Fixture->Router.Execute(TEXT("editor.capture_screenshot"), Params);

		Test->TestTrue(
			*FString::Printf(TEXT("PIE capture with relative output_path succeeds (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage),
			Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			Test->TestEqual(
				TEXT("PIE capture reports project-resolved path"),
				CortexIssue292NormalizeFullPath(Result.Data->GetStringField(TEXT("path"))),
				Fixture->ExpectedProjectPath);
			Test->TestEqual(TEXT("PIE capture reports source=pie"), Result.Data->GetStringField(TEXT("source")), FString(TEXT("pie")));
			Test->TestTrue(TEXT("PIE capture includes_ui"), Result.Data->GetBoolField(TEXT("includes_ui")));
			Test->TestTrue(TEXT("PIE PNG exists under project directory"), IFileManager::Get().FileExists(*Fixture->ExpectedProjectPath));
			Test->TestTrue(TEXT("PIE PNG size > 0"), IFileManager::Get().FileSize(*Fixture->ExpectedProjectPath) > 0);
			Test->TestFalse(TEXT("PIE PNG was not written under engine BaseDir"), IFileManager::Get().FileExists(*Fixture->UnexpectedBasePath));
		}
		return true;
	}

private:
	FAutomationTestBase* Test;
	TSharedRef<FCortexIssue292PIEFixture> Fixture;
};

class FCortexIssue292StopPIE : public IAutomationLatentCommand
{
public:
	virtual bool Update() override
	{
		if (GEditor != nullptr && GEditor->PlayWorld != nullptr)
		{
			GEditor->RequestEndPlayMap();
		}
		return true;
	}
};
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorCaptureScreenshotRelativeOutputPathTest,
	"Cortex.Editor.CaptureScreenshot.RelativeOutputPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorCaptureScreenshotRelativeOutputPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (!FSlateApplication::IsInitialized() || !FApp::CanEverRender())
	{
		AddInfo(TEXT("Slate rendering unavailable; skipping CaptureScreenshot.RelativeOutputPath"));
		return true;
	}

	FCortexCommandRouter Router;
	CortexIssue292RegisterEditor(Router);

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString RelPath = FString::Printf(TEXT("Saved/CortexTests/Issue292Nested_%s/issue292_editor_%s.png"), *Suffix, *Suffix);
	const FString ExpectedProjectPath = CortexIssue292ProjectFullPath(RelPath);
	const FString UnexpectedBasePath = CortexIssue292BaseFullPath(RelPath);
	const FString NestedProjectDir = CortexIssue292ProjectFullPath(FString::Printf(TEXT("Saved/CortexTests/Issue292Nested_%s"), *Suffix));
	const FString ExternalTempPath = CortexIssue292NormalizeFullPath(
		FPaths::ConvertRelativePathToFull(
			FPaths::Combine(FPlatformProcess::UserTempDir(), FString::Printf(TEXT("cortex_issue292_abs_%s.png"), *Suffix))));
	const FString ProjectSavedPath = FPaths::ProjectSavedDir() / FString::Printf(TEXT("CortexTests/issue292_saved_%s.png"), *Suffix);
	const FString ExpectedSavedFullPath = CortexIssue292NormalizeFullPath(FPaths::ConvertRelativePathToFull(ProjectSavedPath));
	const FString ExistingDir = CortexIssue292ProjectFullPath(FString::Printf(TEXT("Saved/CortexTests/issue292_dir_%s"), *Suffix));
	IFileManager::Get().MakeDirectory(*ExistingDir, true);

	ON_SCOPE_EXIT
	{
		CortexIssue292DeleteIfExists(ExpectedProjectPath);
		CortexIssue292DeleteIfExists(UnexpectedBasePath);
		CortexIssue292DeleteIfExists(ExternalTempPath);
		CortexIssue292DeleteIfExists(ExpectedSavedFullPath);
		IFileManager::Get().DeleteDirectory(*NestedProjectDir, false, true);
		IFileManager::Get().DeleteDirectory(*ExistingDir, false, true);
	};

	TestNotEqual(TEXT("ProjectDir and engine BaseDir differ"), ExpectedProjectPath, UnexpectedBasePath);

	// 1. Relative output_path resolves against FPaths::ProjectDir()
	{
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("source"), TEXT("editor"));
		Params->SetStringField(TEXT("output_path"), RelPath);
		const FCortexCommandResult Result = Router.Execute(TEXT("editor.capture_screenshot"), Params);

		TestTrue(
			*FString::Printf(TEXT("editor capture with relative output_path succeeds (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage),
			Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			TestEqual(
				TEXT("editor capture reports project-resolved path"),
				CortexIssue292NormalizeFullPath(Result.Data->GetStringField(TEXT("path"))),
				ExpectedProjectPath);
			TestTrue(TEXT("editor PNG exists under project directory"), IFileManager::Get().FileExists(*ExpectedProjectPath));
			TestTrue(TEXT("editor PNG size > 0"), IFileManager::Get().FileSize(*ExpectedProjectPath) > 0);
			TestFalse(TEXT("editor PNG was not written under engine BaseDir"), IFileManager::Get().FileExists(*UnexpectedBasePath));
		}
	}

	// 2. Arbitrary absolute output_path outside ProjectSavedDir stays allowed
	{
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("source"), TEXT("editor"));
		Params->SetStringField(TEXT("output_path"), ExternalTempPath);
		const FCortexCommandResult Result = Router.Execute(TEXT("editor.capture_screenshot"), Params);

		TestTrue(
			*FString::Printf(TEXT("editor capture with external absolute output_path succeeds (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage),
			Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			TestEqual(
				TEXT("editor capture reports normalized external path"),
				CortexIssue292NormalizeFullPath(Result.Data->GetStringField(TEXT("path"))),
				ExternalTempPath);
			TestTrue(TEXT("external PNG exists on disk"), IFileManager::Get().FileExists(*ExternalTempPath));
		}
	}

	// 2b. Engine ProjectSavedDir()-prefixed path resolves without double-prepending ProjectDir
	{
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("source"), TEXT("editor"));
		Params->SetStringField(TEXT("output_path"), ProjectSavedPath);
		const FCortexCommandResult Result = Router.Execute(TEXT("editor.capture_screenshot"), Params);

		TestTrue(
			*FString::Printf(TEXT("editor capture with ProjectSavedDir path succeeds (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage),
			Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			TestEqual(
				TEXT("editor capture reports normalized ProjectSavedDir path"),
				CortexIssue292NormalizeFullPath(Result.Data->GetStringField(TEXT("path"))),
				ExpectedSavedFullPath);
			TestTrue(TEXT("ProjectSavedDir PNG exists on disk"), IFileManager::Get().FileExists(*ExpectedSavedFullPath));
		}
	}

	// 3. Invalid output_path inputs are refused cleanly with INVALID_FIELD
	{
		const TSharedPtr<FJsonObject> NonString = MakeShared<FJsonObject>();
		NonString->SetStringField(TEXT("source"), TEXT("editor"));
		NonString->SetNumberField(TEXT("output_path"), 42);
		const FCortexCommandResult NonStringResult = Router.Execute(TEXT("editor.capture_screenshot"), NonString);
		TestFalse(TEXT("non-string output_path is refused"), NonStringResult.bSuccess);
		TestEqual(TEXT("non-string refusal code"), NonStringResult.ErrorCode, CortexErrorCodes::InvalidField);

		const TSharedPtr<FJsonObject> Whitespace = MakeShared<FJsonObject>();
		Whitespace->SetStringField(TEXT("source"), TEXT("editor"));
		Whitespace->SetStringField(TEXT("output_path"), TEXT("   "));
		const FCortexCommandResult WhitespaceResult = Router.Execute(TEXT("editor.capture_screenshot"), Whitespace);
		TestFalse(TEXT("whitespace output_path is refused"), WhitespaceResult.bSuccess);
		TestEqual(TEXT("whitespace refusal code"), WhitespaceResult.ErrorCode, CortexErrorCodes::InvalidField);

		const TSharedPtr<FJsonObject> TrailingSlash = MakeShared<FJsonObject>();
		TrailingSlash->SetStringField(TEXT("source"), TEXT("editor"));
		TrailingSlash->SetStringField(TEXT("output_path"), TEXT("Saved/CortexTests/"));
		const FCortexCommandResult TrailingSlashResult = Router.Execute(TEXT("editor.capture_screenshot"), TrailingSlash);
		TestFalse(TEXT("trailing-slash output_path is refused"), TrailingSlashResult.bSuccess);
		TestEqual(TEXT("trailing-slash refusal code"), TrailingSlashResult.ErrorCode, CortexErrorCodes::InvalidField);

		const TSharedPtr<FJsonObject> DirTarget = MakeShared<FJsonObject>();
		DirTarget->SetStringField(TEXT("source"), TEXT("editor"));
		DirTarget->SetStringField(TEXT("output_path"), ExistingDir);
		const FCortexCommandResult DirResult = Router.Execute(TEXT("editor.capture_screenshot"), DirTarget);
		TestFalse(TEXT("existing directory output_path is refused"), DirResult.bSuccess);
		TestEqual(TEXT("directory refusal code"), DirResult.ErrorCode, CortexErrorCodes::InvalidField);

		const TSharedPtr<FJsonObject> DotSegment = MakeShared<FJsonObject>();
		DotSegment->SetStringField(TEXT("source"), TEXT("editor"));
		DotSegment->SetStringField(TEXT("output_path"), TEXT("Saved/CortexTests/Issue292Missing/."));
		const FCortexCommandResult DotResult = Router.Execute(TEXT("editor.capture_screenshot"), DotSegment);
		TestFalse(TEXT("dot-segment directory output_path is refused"), DotResult.bSuccess);
		TestEqual(TEXT("dot-segment refusal code"), DotResult.ErrorCode, CortexErrorCodes::InvalidField);

		const TSharedPtr<FJsonObject> DotDotLeaf = MakeShared<FJsonObject>();
		DotDotLeaf->SetStringField(TEXT("source"), TEXT("editor"));
		DotDotLeaf->SetStringField(TEXT("output_path"), TEXT("Saved/CortexTests/.."));
		const FCortexCommandResult DotDotResult = Router.Execute(TEXT("editor.capture_screenshot"), DotDotLeaf);
		TestFalse(TEXT("'..' leaf output_path is refused"), DotDotResult.bSuccess);
		TestEqual(TEXT("'..' leaf refusal code"), DotDotResult.ErrorCode, CortexErrorCodes::InvalidField);

		const TSharedPtr<FJsonObject> DriveRelative = MakeShared<FJsonObject>();
		DriveRelative->SetStringField(TEXT("source"), TEXT("editor"));
		DriveRelative->SetStringField(TEXT("output_path"), FString::Printf(TEXT("C:issue292_drive_%s.png"), *Suffix));
		const FCortexCommandResult DriveRelativeResult = Router.Execute(TEXT("editor.capture_screenshot"), DriveRelative);
		TestFalse(TEXT("drive-relative output_path is refused"), DriveRelativeResult.bSuccess);
		TestEqual(TEXT("drive-relative refusal code"), DriveRelativeResult.ErrorCode, CortexErrorCodes::InvalidField);

		const TSharedPtr<FJsonObject> NullValue = MakeShared<FJsonObject>();
		NullValue->SetStringField(TEXT("source"), TEXT("editor"));
		NullValue->SetField(TEXT("output_path"), MakeShared<FJsonValueNull>());
		const FCortexCommandResult NullResult = Router.Execute(TEXT("editor.capture_screenshot"), NullValue);
		TestFalse(TEXT("null output_path is refused"), NullResult.bSuccess);
		TestEqual(TEXT("null refusal code"), NullResult.ErrorCode, CortexErrorCodes::InvalidField);

		const TSharedPtr<FJsonObject> BoolValue = MakeShared<FJsonObject>();
		BoolValue->SetStringField(TEXT("source"), TEXT("editor"));
		BoolValue->SetBoolField(TEXT("output_path"), true);
		const FCortexCommandResult BoolResult = Router.Execute(TEXT("editor.capture_screenshot"), BoolValue);
		TestFalse(TEXT("bool output_path is refused"), BoolResult.bSuccess);
		TestEqual(TEXT("bool refusal code"), BoolResult.ErrorCode, CortexErrorCodes::InvalidField);

#if PLATFORM_WINDOWS
		{
			// "/x.png" is rooted at the process's current drive on Windows: ambiguous like "C:x.png".
			const FString RootRelative = FString::Printf(TEXT("/cortex_issue292_rootrel_%s.png"), *Suffix);
			const FString BaseDirFull = FPaths::ConvertRelativePathToFull(FPlatformProcess::BaseDir());
			const FString RootRelativeTarget = FString::Printf(TEXT("%c:%s"), BaseDirFull[0], *RootRelative);
			ON_SCOPE_EXIT
			{
				CortexIssue292DeleteIfExists(RootRelativeTarget);
			};

			const TSharedPtr<FJsonObject> RootRelativeParams = MakeShared<FJsonObject>();
			RootRelativeParams->SetStringField(TEXT("source"), TEXT("editor"));
			RootRelativeParams->SetStringField(TEXT("output_path"), RootRelative);
			const FCortexCommandResult RootRelativeResult = Router.Execute(TEXT("editor.capture_screenshot"), RootRelativeParams);
			TestFalse(TEXT("root-relative output_path is refused on Windows"), RootRelativeResult.bSuccess);
			TestEqual(TEXT("root-relative refusal code"), RootRelativeResult.ErrorCode, CortexErrorCodes::InvalidField);
			TestFalse(TEXT("root-relative PNG was not written"), IFileManager::Get().FileExists(*RootRelativeTarget));
		}
#endif
	}

	// 4. source=pie without PIE keeps PIE_NOT_ACTIVE precedence over output_path validation
	if (GEditor != nullptr && GEditor->PlayWorld == nullptr)
	{
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("source"), TEXT("pie"));
		Params->SetNumberField(TEXT("output_path"), 42);
		const FCortexCommandResult Result = Router.Execute(TEXT("editor.capture_screenshot"), Params);
		TestFalse(TEXT("source=pie without PIE is refused"), Result.bSuccess);
		TestEqual(TEXT("source=pie without PIE refusal code"), Result.ErrorCode, CortexErrorCodes::PIENotActive);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorCaptureScreenshotPIERelativeOutputPathTest,
	"Cortex.Editor.CaptureScreenshot.PIERelativeOutputPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorCaptureScreenshotPIERelativeOutputPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (GEditor == nullptr || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddError(TEXT("The PIE relative output_path test requires an editor with no active PIE session"));
		return false;
	}

	const TSharedRef<FCortexIssue292PIEFixture> Fixture = MakeShared<FCortexIssue292PIEFixture>();
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	Fixture->RelativePath = FString::Printf(TEXT("Saved/CortexTests/issue292_pie_%s.png"), *Suffix);
	Fixture->ExpectedProjectPath = CortexIssue292ProjectFullPath(Fixture->RelativePath);
	Fixture->UnexpectedBasePath = CortexIssue292BaseFullPath(Fixture->RelativePath);

	ADD_LATENT_AUTOMATION_COMMAND(FCortexIssue292StartPIE(this, Fixture));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexIssue292WaitForPIEState(this, Fixture, TEXT("playing")));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexIssue292VerifyPIECapture(this, Fixture));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexIssue292StopPIE());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexIssue292WaitForPIEState(this, Fixture, TEXT("stopped")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorCaptureEditorPanelRelativeOutputPathTest,
	"Cortex.Editor.CaptureEditorPanel.RelativeOutputPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorCaptureEditorPanelRelativeOutputPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (!FSlateApplication::IsInitialized() || !FApp::CanEverRender())
	{
		AddInfo(TEXT("Slate rendering unavailable; skipping CaptureEditorPanel.RelativeOutputPath"));
		return true;
	}

	FCortexCommandRouter Router;
	CortexIssue292RegisterEditor(Router);

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString RelPath = FString::Printf(TEXT("Saved/CortexTests/issue292_panel_%s.png"), *Suffix);
	const FString ExpectedProjectPath = CortexIssue292ProjectFullPath(RelPath);
	const FString UnexpectedBasePath = CortexIssue292BaseFullPath(RelPath);

	ON_SCOPE_EXIT
	{
		CortexIssue292DeleteIfExists(ExpectedProjectPath);
		CortexIssue292DeleteIfExists(UnexpectedBasePath);
	};

	const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("panel"), TEXT("window"));
	Params->SetStringField(TEXT("output_path"), RelPath);
	const FCortexCommandResult Result = Router.Execute(TEXT("editor.capture_editor_panel"), Params);

	TestTrue(
		*FString::Printf(TEXT("capture_editor_panel with relative output_path succeeds (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage),
		Result.bSuccess);
	if (Result.bSuccess && Result.Data.IsValid())
	{
		TestEqual(
			TEXT("capture_editor_panel reports project-resolved path"),
			CortexIssue292NormalizeFullPath(Result.Data->GetStringField(TEXT("path"))),
			ExpectedProjectPath);
		TestTrue(TEXT("panel PNG exists under project directory"), IFileManager::Get().FileExists(*ExpectedProjectPath));
		TestTrue(TEXT("panel PNG size > 0"), IFileManager::Get().FileSize(*ExpectedProjectPath) > 0);
		TestFalse(TEXT("panel PNG was not written under engine BaseDir"), IFileManager::Get().FileExists(*UnexpectedBasePath));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorCaptureEditorPanelInvalidOutputPathTest,
	"Cortex.Editor.CaptureEditorPanel.InvalidOutputPathBeforeOpen",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorCaptureEditorPanelInvalidOutputPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (!TestNotNull(TEXT("Editor is available"), GEditor))
	{
		return false;
	}
	UAssetEditorSubsystem* AssetEditors = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
	if (!TestNotNull(TEXT("Asset editor subsystem is available"), AssetEditors))
	{
		return false;
	}

	// A resident curve asset (registered, never saved) that no editor has open yet.
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString AssetName = FString::Printf(TEXT("Curve_Issue292_%s"), *Suffix);
	UPackage* Package = CreatePackage(*FString::Printf(TEXT("/Game/Temp/CortexIssue292/%s"), *AssetName));
	UCurveFloat* Curve = NewObject<UCurveFloat>(Package, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
	FAssetRegistryModule::AssetCreated(Curve);
	Package->SetDirtyFlag(false);

	ON_SCOPE_EXIT
	{
		AssetEditors->CloseAllEditorsForAsset(Curve);
		Curve->ClearFlags(RF_Public | RF_Standalone);
		Curve->MarkAsGarbage();
		Package->MarkAsGarbage();
	};

	FCortexCommandRouter Router;
	CortexIssue292RegisterEditor(Router);

	const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Curve->GetPathName());
	Params->SetNumberField(TEXT("output_path"), 42);
	const FCortexCommandResult Result = Router.Execute(TEXT("editor.capture_editor_panel"), Params);

	TestFalse(TEXT("invalid output_path is refused"), Result.bSuccess);
	TestEqual(TEXT("invalid output_path refusal code"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	TestNull(TEXT("no asset editor was opened before the refusal"), AssetEditors->FindEditorForAsset(Curve, false));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorCaptureScreenshotUNCOutputPathTest,
	"Cortex.Editor.CaptureScreenshot.UNCOutputPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorCaptureScreenshotUNCOutputPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
#if !PLATFORM_WINDOWS
	AddInfo(TEXT("UNC paths are Windows-only; skipping CaptureScreenshot.UNCOutputPath"));
	return true;
#else
	if (!FSlateApplication::IsInitialized() || !FApp::CanEverRender())
	{
		AddInfo(TEXT("Slate rendering unavailable; skipping CaptureScreenshot.UNCOutputPath"));
		return true;
	}

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString LocalPath = CortexIssue292NormalizeFullPath(
		FPaths::ConvertRelativePathToFull(
			FPaths::Combine(FPlatformProcess::UserTempDir(), FString::Printf(TEXT("cortex_issue292_unc_%s.png"), *Suffix))));
	if (LocalPath.Len() < 4 || !FChar::IsAlpha(LocalPath[0]) || LocalPath[1] != TEXT(':') || LocalPath[2] != TEXT('/'))
	{
		AddInfo(FString::Printf(TEXT("User temp dir is not on a drive letter (%s); skipping CaptureScreenshot.UNCOutputPath"), *LocalPath));
		return true;
	}
	const FString ShareRoot = FString::Printf(TEXT("//localhost/%c$"), LocalPath[0]);
	if (!IFileManager::Get().DirectoryExists(*ShareRoot))
	{
		AddInfo(FString::Printf(TEXT("Admin share %s unavailable; skipping CaptureScreenshot.UNCOutputPath"), *ShareRoot));
		return true;
	}

	// //localhost/C$/Users/.../x.png, requested in native \\localhost\C$\... form.
	const FString UNCPath = ShareRoot + LocalPath.Mid(2);
	const FString RequestPath = UNCPath.Replace(TEXT("/"), TEXT("\\"));

	// Where a collapsed leading "//" would land: the root of the process's current drive (BaseDir).
	const FString BaseDirFull = FPaths::ConvertRelativePathToFull(FPlatformProcess::BaseDir());
	const FString CollapsedRoot = FString::Printf(TEXT("%c:/localhost"), BaseDirFull[0]);
	const FString CollapsedPath = FString::Printf(TEXT("%c:"), BaseDirFull[0]) + UNCPath.Mid(1);
	const bool bCollapsedRootExisted = IFileManager::Get().DirectoryExists(*CollapsedRoot);

	ON_SCOPE_EXIT
	{
		CortexIssue292DeleteIfExists(LocalPath);
		CortexIssue292DeleteIfExists(CollapsedPath);
		if (!bCollapsedRootExisted)
		{
			IFileManager::Get().DeleteDirectory(*CollapsedRoot, false, true);
		}
	};

	FCortexCommandRouter Router;
	CortexIssue292RegisterEditor(Router);

	const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("source"), TEXT("editor"));
	Params->SetStringField(TEXT("output_path"), RequestPath);
	const FCortexCommandResult Result = Router.Execute(TEXT("editor.capture_screenshot"), Params);

	TestTrue(
		*FString::Printf(TEXT("editor capture with UNC output_path succeeds (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage),
		Result.bSuccess);
	if (Result.bSuccess && Result.Data.IsValid())
	{
		TestEqual(TEXT("UNC capture reports the UNC path"), Result.Data->GetStringField(TEXT("path")), UNCPath);
		TestTrue(TEXT("UNC PNG exists at the share target"), IFileManager::Get().FileExists(*LocalPath));
		TestFalse(TEXT("UNC PNG was not written under the current drive root"), IFileManager::Get().FileExists(*CollapsedPath));
	}

	return true;
#endif
}

#endif
