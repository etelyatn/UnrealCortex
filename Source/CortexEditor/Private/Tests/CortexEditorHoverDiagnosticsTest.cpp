// Tests for issue #318: PIE hoverability diagnostics (`hover_possible`, `reason`) on
// set_pie_cursor / inject_mouse, and window diagnostics (`screen_locked`, `pie_window_visible`,
// `pie_window_frontmost`) on get_pie_state / get_viewport_info.
//
// Anonymous-namespace identifiers are module-unique for UE unity builds.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CortexEditorCommandHandler.h"
#include "Operations/CortexEditorCursorOps.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "GenericPlatform/GenericApplication.h"
#include "GenericPlatform/GenericWindow.h"
#include "Layout/WidgetPath.h"
#include "Slate/SceneViewport.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SWindow.h"

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#endif

namespace
{
constexpr double CortexHoverDiagTimeoutSeconds = 20.0;

bool CortexHoverDiagHasPlatformCursor()
{
	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}
	const TSharedPtr<GenericApplication> PlatformApp = FSlateApplication::Get().GetPlatformApplication();
	return PlatformApp.IsValid() && PlatformApp->Cursor.IsValid();
}

bool CortexHoverDiagIsOSCursorQueryAvailable()
{
#if PLATFORM_WINDOWS
	POINT CursorPt;
	return ::GetCursorPos(&CursorPt) != 0;
#else
	return true;
#endif
}

FSceneViewport* CortexHoverDiagGetPIEViewport()
{
	if (GEditor == nullptr || GEditor->PlayWorld == nullptr)
	{
		return nullptr;
	}
	ULocalPlayer* LocalPlayer = GEditor->PlayWorld->GetFirstLocalPlayerFromController();
	UGameViewportClient* ViewportClient = LocalPlayer != nullptr ? LocalPlayer->ViewportClient.Get() : nullptr;
	return ViewportClient != nullptr ? ViewportClient->GetGameViewport() : nullptr;
}

TSharedPtr<SWindow> CortexHoverDiagGetPIEWindow()
{
	if (!FSlateApplication::IsInitialized() || GEditor == nullptr || GEditor->PlayWorld == nullptr)
	{
		return nullptr;
	}
	ULocalPlayer* LocalPlayer = GEditor->PlayWorld->GetFirstLocalPlayerFromController();
	UGameViewportClient* ViewportClient = LocalPlayer != nullptr ? LocalPlayer->ViewportClient.Get() : nullptr;
	const TSharedPtr<SWidget> ViewportWidget = ViewportClient != nullptr ? ViewportClient->GetGameViewportWidget() : nullptr;
	return ViewportWidget.IsValid() ? FSlateApplication::Get().FindWidgetWindow(ViewportWidget.ToSharedRef()) : nullptr;
}

bool CortexHoverDiagIsPointOnPIEWindowOS(const TSharedPtr<SWindow>& PIEWindow, const FVector2D& ScreenPos)
{
#if PLATFORM_WINDOWS
	if (!PIEWindow.IsValid())
	{
		return false;
	}
	const TSharedPtr<const FGenericWindow> NativeWin = PIEWindow->GetNativeWindow();
	const HWND PIEHwnd = NativeWin.IsValid() ? static_cast<HWND>(NativeWin->GetOSWindowHandle()) : nullptr;
	if (PIEHwnd == nullptr)
	{
		return false;
	}
	const POINT Pt = { FMath::RoundToInt32(ScreenPos.X), FMath::RoundToInt32(ScreenPos.Y) };
	const HWND HitHwnd = ::WindowFromPoint(Pt);
	const HWND RootHwnd = HitHwnd != nullptr ? ::GetAncestor(HitHwnd, GA_ROOT) : nullptr;
	return HitHwnd != nullptr && (HitHwnd == PIEHwnd || RootHwnd == PIEHwnd);
#else
	(void)PIEWindow;
	(void)ScreenPos;
	return true;
#endif
}

struct FCortexHoverDiagTestState
{
	TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	FVector2D OriginalCursor = FVector2D::ZeroVector;
	bool bHaveOriginalCursor = false;
	bool bAcquiredTestCapture = false;
	TWeakPtr<SWindow> HiddenPIEWindow;
	TSharedPtr<SWindow> OverlayWindow;

	/** The click replies after its release tick; the test asserts its diagnostics in a later step. */
	bool bClickSent = false;
	bool bClickAnswered = false;
	TSharedPtr<FJsonObject> ClickData;
	FString ClickErrorCode;

	void Cleanup()
	{
		FCortexEditorCursorOps::ClearScreenLockedOverrideForTests();
		if (FSlateApplication::IsInitialized())
		{
			if (bAcquiredTestCapture)
			{
				if (const TSharedPtr<FSlateUser> MouseUser = FSlateApplication::Get().GetUser(FSlateApplication::Get().GetUserIndexForMouse()))
				{
					MouseUser->ReleaseCursorCapture();
				}
				bAcquiredTestCapture = false;
			}
			if (OverlayWindow.IsValid())
			{
				FSlateApplication::Get().RequestDestroyWindow(OverlayWindow.ToSharedRef());
				OverlayWindow.Reset();
			}
			if (const TSharedPtr<SWindow> HiddenWin = HiddenPIEWindow.Pin())
			{
				HiddenWin->ShowWindow();
				HiddenPIEWindow.Reset();
			}
			if (bHaveOriginalCursor)
			{
				FSlateApplication::Get().SetCursorPos(OriginalCursor);
				bHaveOriginalCursor = false;
			}
		}
	}

	~FCortexHoverDiagTestState()
	{
		Cleanup();
	}
};

void CortexHoverDiagRestoreCursor(FCortexHoverDiagTestState& State)
{
	if (State.bHaveOriginalCursor && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetCursorPos(State.OriginalCursor);
		State.bHaveOriginalCursor = false;
	}
}

void CortexHoverDiagCloseOverlay(FCortexHoverDiagTestState& State)
{
	if (State.OverlayWindow.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().RequestDestroyWindow(State.OverlayWindow.ToSharedRef());
		State.OverlayWindow.Reset();
	}
}

class FCortexHoverDiagCleanupCommand : public IAutomationLatentCommand
{
public:
	explicit FCortexHoverDiagCleanupCommand(TSharedRef<FCortexHoverDiagTestState> InState)
		: State(MoveTemp(InState))
	{
	}

	virtual bool Update() override
	{
		State->Cleanup();
		return true;
	}

private:
	TSharedRef<FCortexHoverDiagTestState> State;
};

class FCortexHoverDiagStartNewWindowPIE : public IAutomationLatentCommand
{
public:
	FCortexHoverDiagStartNewWindowPIE(FAutomationTestBase* InTest, TSharedRef<FCortexHoverDiagTestState> InState)
		: Test(InTest), State(MoveTemp(InState))
	{
	}

	virtual bool Update() override
	{
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("mode"), TEXT("new_window"));
		const FCortexCommandResult Result = State->Handler->Execute(
			TEXT("start_pie"), Params,
			[](FCortexCommandResult) {});
		Test->TestTrue(TEXT("start_pie new_window accepted"), Result.bIsDeferred);
		return true;
	}

private:
	FAutomationTestBase* Test;
	TSharedRef<FCortexHoverDiagTestState> State;
};

class FCortexHoverDiagWaitForPIEPlaying : public IAutomationLatentCommand
{
public:
	explicit FCortexHoverDiagWaitForPIEPlaying(FAutomationTestBase* InTest)
		: Test(InTest), StartTime(FPlatformTime::Seconds())
	{
	}

	virtual bool Update() override
	{
		if (GEditor == nullptr)
		{
			Test->AddError(TEXT("GEditor is null while waiting for PIE"));
			return true;
		}
		if (GEditor->PlayWorld != nullptr
			&& GEditor->PlayWorld->HasBegunPlay()
			&& GEditor->PlayWorld->GetFirstPlayerController() != nullptr
			&& CortexHoverDiagGetPIEViewport() != nullptr
			&& CortexHoverDiagGetPIEWindow().IsValid())
		{
			return true;
		}
		if ((FPlatformTime::Seconds() - StartTime) > CortexHoverDiagTimeoutSeconds)
		{
			Test->AddError(TEXT("Timed out waiting for PIE playing"));
			return true;
		}
		return false;
	}

private:
	FAutomationTestBase* Test;
	double StartTime;
};

class FCortexHoverDiagWaitForPIEStopped : public IAutomationLatentCommand
{
public:
	explicit FCortexHoverDiagWaitForPIEStopped(FAutomationTestBase* InTest)
		: Test(InTest), StartTime(FPlatformTime::Seconds())
	{
	}

	virtual bool Update() override
	{
		if (GEditor == nullptr)
		{
			Test->AddError(TEXT("GEditor is null while waiting for PIE stop"));
			return true;
		}
		if (GEditor->PlayWorld == nullptr)
		{
			return true;
		}
		if ((FPlatformTime::Seconds() - StartTime) > CortexHoverDiagTimeoutSeconds)
		{
			Test->AddError(TEXT("Timed out waiting for PIE stop"));
			return true;
		}
		return false;
	}

private:
	FAutomationTestBase* Test;
	double StartTime;
};

class FCortexHoverDiagRunStep : public IAutomationLatentCommand
{
public:
	FCortexHoverDiagRunStep(int32 InFramesToWait, TFunction<void()> InStep)
		: FramesRemaining(InFramesToWait), Step(MoveTemp(InStep))
	{
	}

	virtual bool Update() override
	{
		if (FramesRemaining-- > 0)
		{
			return false;
		}
		Step();
		return true;
	}

private:
	int32 FramesRemaining;
	TFunction<void()> Step;
};

void CortexHoverDiagAddStep(const int32 FramesToWait, TFunction<void()> Step)
{
	FAutomationTestFramework::Get().EnqueueLatentCommand(
		MakeShared<FCortexHoverDiagRunStep>(FramesToWait, MoveTemp(Step)));
}

void CheckStrictBoolField(FAutomationTestBase& Test, const TSharedPtr<FJsonObject>& Data, const TCHAR* Field, bool Expected)
{
	if (!Test.TestTrue(FString::Printf(TEXT("has field %s"), Field), Data.IsValid() && Data->HasField(Field)))
	{
		return;
	}
	const TSharedPtr<FJsonValue> Value = Data->TryGetField(Field);
	if (Test.TestTrue(FString::Printf(TEXT("%s is boolean"), Field), Value.IsValid() && Value->Type == EJson::Boolean))
	{
		Test.TestEqual(FString::Printf(TEXT("%s == %s"), Field, Expected ? TEXT("true") : TEXT("false")), Value->AsBool(), Expected);
	}
}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPIEWindowDiagnosticsStateTest,
	"Cortex.Editor.PIE.WindowDiagnosticsState",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPIEWindowDiagnosticsStateTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (GEditor != nullptr && GEditor->PlayWorld != nullptr)
	{
		AddInfo(TEXT("PIE already active - skipping stopped window diagnostics check"));
		return true;
	}

	const TSharedRef<FCortexHoverDiagTestState> State = MakeShared<FCortexHoverDiagTestState>();

	// Stopped state: screen_locked=false, pie_window_visible=false, pie_window_frontmost=false
	{
		const FCortexCommandResult PieState = State->Handler->Execute(TEXT("get_pie_state"), MakeShared<FJsonObject>());
		TestTrue(TEXT("get_pie_state succeeds while stopped"), PieState.bSuccess);
		CheckStrictBoolField(*this, PieState.Data, TEXT("screen_locked"), false);
		CheckStrictBoolField(*this, PieState.Data, TEXT("pie_window_visible"), false);
		CheckStrictBoolField(*this, PieState.Data, TEXT("pie_window_frontmost"), false);

		const FCortexCommandResult VpInfo = State->Handler->Execute(TEXT("get_viewport_info"), MakeShared<FJsonObject>());
		TestTrue(TEXT("get_viewport_info succeeds while stopped"), VpInfo.bSuccess);
		CheckStrictBoolField(*this, VpInfo.Data, TEXT("screen_locked"), false);
		CheckStrictBoolField(*this, VpInfo.Data, TEXT("pie_window_visible"), false);
		CheckStrictBoolField(*this, VpInfo.Data, TEXT("pie_window_frontmost"), false);

		const FCortexPIEHoverDiagnostics StoppedDiag = FCortexEditorCursorOps::EvaluatePIEHoverAtScreenPosition(FVector2D(100.0, 100.0));
		TestFalse(TEXT("hover_possible is false without PIE"), StoppedDiag.bHoverPossible);
		TestEqual(TEXT("stopped reason is no_pie_window"), StoppedDiag.Reason, FString(TEXT("no_pie_window")));
	}

	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagStartNewWindowPIE(this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagWaitForPIEPlaying(this));
	CortexHoverDiagAddStep(3, [this, State]()
	{
		const FCortexCommandResult PieState = State->Handler->Execute(TEXT("get_pie_state"), MakeShared<FJsonObject>());
		TestTrue(TEXT("get_pie_state succeeds in PIE"), PieState.bSuccess);
		CheckStrictBoolField(*this, PieState.Data, TEXT("screen_locked"), false);
		CheckStrictBoolField(*this, PieState.Data, TEXT("pie_window_visible"), true);
		TestTrue(TEXT("get_pie_state has pie_window_frontmost"), PieState.Data.IsValid() && PieState.Data->HasField(TEXT("pie_window_frontmost")));

		const FCortexCommandResult VpInfo = State->Handler->Execute(TEXT("get_viewport_info"), MakeShared<FJsonObject>());
		TestTrue(TEXT("get_viewport_info succeeds in PIE"), VpInfo.bSuccess);
		CheckStrictBoolField(*this, VpInfo.Data, TEXT("screen_locked"), false);
		CheckStrictBoolField(*this, VpInfo.Data, TEXT("pie_window_visible"), true);
		TestTrue(TEXT("get_viewport_info has pie_window_frontmost"), VpInfo.Data.IsValid() && VpInfo.Data->HasField(TEXT("pie_window_frontmost")));

		// Hide the new PIE window and verify pie_window_visible and pie_window_frontmost become false.
		if (const TSharedPtr<SWindow> PIEWindow = CortexHoverDiagGetPIEWindow())
		{
			State->HiddenPIEWindow = PIEWindow;
			PIEWindow->HideWindow();
		}
	});
	CortexHoverDiagAddStep(2, [this, State]()
	{
		const FCortexCommandResult PieState = State->Handler->Execute(TEXT("get_pie_state"), MakeShared<FJsonObject>());
		CheckStrictBoolField(*this, PieState.Data, TEXT("pie_window_visible"), false);
		CheckStrictBoolField(*this, PieState.Data, TEXT("pie_window_frontmost"), false);

		const FCortexCommandResult VpInfo = State->Handler->Execute(TEXT("get_viewport_info"), MakeShared<FJsonObject>());
		CheckStrictBoolField(*this, VpInfo.Data, TEXT("pie_window_visible"), false);
		CheckStrictBoolField(*this, VpInfo.Data, TEXT("pie_window_frontmost"), false);

		if (const TSharedPtr<SWindow> HiddenWin = State->HiddenPIEWindow.Pin())
		{
			HiddenWin->ShowWindow();
			State->HiddenPIEWindow.Reset();
		}
	});
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagCleanupCommand(State));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagWaitForPIEStopped(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPIEHoverWindowVisibilityAndOcclusionTest,
	"Cortex.Editor.PIE.HoverDiagnostics.WindowVisibilityAndOcclusion",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPIEHoverWindowVisibilityAndOcclusionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (!CortexHoverDiagHasPlatformCursor())
	{
		AddInfo(TEXT("No platform cursor - skipping hover diagnostics test"));
		return true;
	}

	const TSharedRef<FCortexHoverDiagTestState> State = MakeShared<FCortexHoverDiagTestState>();

	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagStartNewWindowPIE(this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagWaitForPIEPlaying(this));
	CortexHoverDiagAddStep(3, [this, State]()
	{
		State->OriginalCursor = FSlateApplication::Get().GetCursorPos();
		State->bHaveOriginalCursor = true;

		// 1. Hidden PIE window -> hover_possible=false, reason=pie_window_not_visible
		if (const TSharedPtr<SWindow> PIEWindow = CortexHoverDiagGetPIEWindow())
		{
			State->HiddenPIEWindow = PIEWindow;
			PIEWindow->HideWindow();
		}
	});
	CortexHoverDiagAddStep(2, [this, State]()
	{
		const TSharedPtr<FJsonObject> CursorParams = MakeShared<FJsonObject>();
		CursorParams->SetNumberField(TEXT("x"), 50.0);
		CursorParams->SetNumberField(TEXT("y"), 50.0);
		const FCortexCommandResult CursorRes = State->Handler->Execute(TEXT("set_pie_cursor"), CursorParams);
		if (CursorRes.bSuccess)
		{
			CheckStrictBoolField(*this, CursorRes.Data, TEXT("hover_possible"), false);
			FString Reason;
			TestTrue(TEXT("set_pie_cursor hidden reason"), CursorRes.Data.IsValid() && CursorRes.Data->TryGetStringField(TEXT("reason"), Reason));
			TestEqual(TEXT("set_pie_cursor hidden reason is pie_window_not_visible"), Reason, FString(TEXT("pie_window_not_visible")));
		}

		const TSharedPtr<FJsonObject> MoveParams = MakeShared<FJsonObject>();
		MoveParams->SetStringField(TEXT("action"), TEXT("move"));
		MoveParams->SetNumberField(TEXT("x"), 50.0);
		MoveParams->SetNumberField(TEXT("y"), 50.0);
		const FCortexCommandResult MoveRes = State->Handler->Execute(TEXT("inject_mouse"), MoveParams);
		TestTrue(TEXT("inject_mouse move succeeds when PIE window hidden"), MoveRes.bSuccess);
		CheckStrictBoolField(*this, MoveRes.Data, TEXT("hover_possible"), false);
		FString MoveReason;
		TestTrue(TEXT("inject_mouse hidden reason"), MoveRes.Data.IsValid() && MoveRes.Data->TryGetStringField(TEXT("reason"), MoveReason));
		TestEqual(TEXT("inject_mouse hidden reason is pie_window_not_visible"), MoveReason, FString(TEXT("pie_window_not_visible")));

		if (const TSharedPtr<SWindow> HiddenWin = State->HiddenPIEWindow.Pin())
		{
			HiddenWin->ShowWindow();
			State->HiddenPIEWindow.Reset();
		}
	});
	CortexHoverDiagAddStep(3, [this, State]()
	{
		// 2. Occluded by an interactive Slate overlay window over the viewport center.
		FSceneViewport* Viewport = CortexHoverDiagGetPIEViewport();
		const TSharedPtr<SWidget> ViewportWidget = Viewport != nullptr ? Viewport->GetViewportWidget().Pin() : nullptr;
		if (!ViewportWidget.IsValid())
		{
			AddError(TEXT("PIE viewport widget missing"));
			return;
		}
		const FGeometry Geometry = ViewportWidget->GetCachedGeometry();
		const FVector2D Center = Geometry.LocalToAbsolute(Geometry.GetLocalSize() * 0.5);

		State->OverlayWindow = SNew(SWindow)
			.ClientSize(FVector2D(200.0f, 200.0f))
			.ScreenPosition(Center - FVector2D(100.0, 100.0))
			.AutoCenter(EAutoCenter::None)
			.CreateTitleBar(false)
			.IsTopmostWindow(true)
			[
				SNew(SBox)
				.WidthOverride(200.0f)
				.HeightOverride(200.0f)
			];
		FSlateApplication::Get().AddWindow(State->OverlayWindow.ToSharedRef(), true);
	});
	CortexHoverDiagAddStep(3, [this, State]()
	{
		FSceneViewport* Viewport = CortexHoverDiagGetPIEViewport();
		const FIntPoint VpSize = Viewport != nullptr ? Viewport->GetSizeXY() : FIntPoint::ZeroValue;
		const TSharedPtr<SWidget> ViewportWidget = Viewport != nullptr ? Viewport->GetViewportWidget().Pin() : nullptr;
		if (VpSize.X <= 0 || VpSize.Y <= 0 || !ViewportWidget.IsValid())
		{
			AddError(TEXT("PIE viewport invalid during occlusion check"));
			CortexHoverDiagCloseOverlay(*State);
			return;
		}

		const TSharedPtr<FJsonObject> CursorParams = MakeShared<FJsonObject>();
		CursorParams->SetNumberField(TEXT("x"), VpSize.X * 0.5);
		CursorParams->SetNumberField(TEXT("y"), VpSize.Y * 0.5);
		const FCortexCommandResult CursorRes = State->Handler->Execute(TEXT("set_pie_cursor"), CursorParams);
		if (CursorRes.bSuccess)
		{
			CheckStrictBoolField(*this, CursorRes.Data, TEXT("hover_possible"), false);
			FString Reason;
			TestTrue(TEXT("set_pie_cursor occluded carries reason"), CursorRes.Data.IsValid() && CursorRes.Data->TryGetStringField(TEXT("reason"), Reason));
			TestEqual(TEXT("set_pie_cursor occluded reason is pie_window_not_under_cursor"), Reason, FString(TEXT("pie_window_not_under_cursor")));
		}

		const FGeometry Geometry = ViewportWidget->GetCachedGeometry();
		const FVector2D Center = Geometry.LocalToAbsolute(Geometry.GetLocalSize() * 0.5);
		const TSharedPtr<FJsonObject> MoveParams = MakeShared<FJsonObject>();
		MoveParams->SetStringField(TEXT("action"), TEXT("move"));
		MoveParams->SetNumberField(TEXT("x"), Center.X);
		MoveParams->SetNumberField(TEXT("y"), Center.Y);
		const FCortexCommandResult MoveRes = State->Handler->Execute(TEXT("inject_mouse"), MoveParams);
		TestTrue(TEXT("inject_mouse move succeeds when occluded"), MoveRes.bSuccess);
		CheckStrictBoolField(*this, MoveRes.Data, TEXT("hover_possible"), false);
		FString MoveReason;
		TestTrue(TEXT("inject_mouse occluded carries reason"), MoveRes.Data.IsValid() && MoveRes.Data->TryGetStringField(TEXT("reason"), MoveReason));
		TestEqual(TEXT("inject_mouse occluded reason is pie_window_not_under_cursor"), MoveReason, FString(TEXT("pie_window_not_under_cursor")));

		// 2b. Foreign Slate mouse capture on the overlay window -> reason=mouse_captured
		FSlateApplication& Slate = FSlateApplication::Get();
		FWidgetPath OverlayPath;
		if (State->OverlayWindow.IsValid() && Slate.GeneratePathToWidgetUnchecked(State->OverlayWindow.ToSharedRef(), OverlayPath))
		{
			if (const TSharedPtr<FSlateUser> MouseUser = Slate.GetUser(Slate.GetUserIndexForMouse()))
			{
				if (MouseUser->SetCursorCaptor(State->OverlayWindow.ToSharedRef(), OverlayPath))
				{
					State->bAcquiredTestCapture = true;
					const FCortexCommandResult CaptureRes = State->Handler->Execute(TEXT("inject_mouse"), MoveParams);
					TestTrue(TEXT("inject_mouse move succeeds under foreign capture"), CaptureRes.bSuccess);
					CheckStrictBoolField(*this, CaptureRes.Data, TEXT("hover_possible"), false);
					FString CaptureReason;
					TestTrue(TEXT("foreign capture carries reason"), CaptureRes.Data.IsValid() && CaptureRes.Data->TryGetStringField(TEXT("reason"), CaptureReason));
					TestEqual(TEXT("foreign capture reason is mouse_captured"), CaptureReason, FString(TEXT("mouse_captured")));
					MouseUser->ReleaseCursorCapture();
					State->bAcquiredTestCapture = false;
				}
			}
		}

		CortexHoverDiagCloseOverlay(*State);
	});
	CortexHoverDiagAddStep(3, [this, State]()
	{
		// 3. Off-viewport inject_mouse move -> hover_possible=false, reason=pie_window_not_under_cursor
		const TSharedPtr<SWindow> PIEWindow = CortexHoverDiagGetPIEWindow();
		const FVector2D Outside = PIEWindow.IsValid()
			? PIEWindow->GetPositionInScreen() - FVector2D(30.0, 30.0)
			: FVector2D(-50.0, -50.0);
		const TSharedPtr<FJsonObject> MoveParams = MakeShared<FJsonObject>();
		MoveParams->SetStringField(TEXT("action"), TEXT("move"));
		MoveParams->SetNumberField(TEXT("x"), Outside.X);
		MoveParams->SetNumberField(TEXT("y"), Outside.Y);
		const FCortexCommandResult MoveRes = State->Handler->Execute(TEXT("inject_mouse"), MoveParams);
		TestTrue(TEXT("inject_mouse off-viewport succeeds"), MoveRes.bSuccess);
		CheckStrictBoolField(*this, MoveRes.Data, TEXT("hover_possible"), false);
		FString Reason;
		TestTrue(TEXT("inject_mouse off-viewport carries reason"), MoveRes.Data.IsValid() && MoveRes.Data->TryGetStringField(TEXT("reason"), Reason));
		TestEqual(TEXT("inject_mouse off-viewport reason is pie_window_not_under_cursor"), Reason, FString(TEXT("pie_window_not_under_cursor")));
	});
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagCleanupCommand(State));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagWaitForPIEStopped(this));
	CortexHoverDiagAddStep(2, [State]()
	{
		CortexHoverDiagRestoreCursor(*State);
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPIEHoverPossibleWhenClearTest,
	"Cortex.Editor.PIE.HoverDiagnostics.HoverPossibleWhenClear",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPIEHoverPossibleWhenClearTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (!CortexHoverDiagHasPlatformCursor())
	{
		AddInfo(TEXT("No platform cursor - skipping clear hover diagnostics test"));
		return true;
	}

	const TSharedRef<FCortexHoverDiagTestState> State = MakeShared<FCortexHoverDiagTestState>();

	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagStartNewWindowPIE(this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagWaitForPIEPlaying(this));
	CortexHoverDiagAddStep(3, [State]()
	{
		if (const TSharedPtr<SWindow> PIEWindow = CortexHoverDiagGetPIEWindow())
		{
			PIEWindow->BringToFront(true);
		}
	});
	CortexHoverDiagAddStep(3, [this, State]()
	{
		State->OriginalCursor = FSlateApplication::Get().GetCursorPos();
		State->bHaveOriginalCursor = true;

		FSceneViewport* Viewport = CortexHoverDiagGetPIEViewport();
		const TSharedPtr<SWidget> ViewportWidget = Viewport != nullptr ? Viewport->GetViewportWidget().Pin() : nullptr;
		const TSharedPtr<SWindow> PIEWindow = CortexHoverDiagGetPIEWindow();
		if (Viewport == nullptr || !ViewportWidget.IsValid() || !PIEWindow.IsValid())
		{
			AddError(TEXT("PIE viewport or window missing"));
			return;
		}
		const FGeometry Geometry = ViewportWidget->GetCachedGeometry();
		const FVector2D Center = Geometry.LocalToAbsolute(Geometry.GetLocalSize() * 0.5);
		if (!CortexHoverDiagIsPointOnPIEWindowOS(PIEWindow, Center))
		{
			AddInfo(TEXT("An external OS window covers the PIE viewport center - skipping clear hover assertion"));
			return;
		}

		// Screen-position evaluation and click/scroll do not require moving the OS cursor.
		const FCortexPIEHoverDiagnostics ClearEval = FCortexEditorCursorOps::EvaluatePIEHoverAtScreenPosition(Center);
		TestTrue(TEXT("EvaluatePIEHoverAtScreenPosition clear is hover_possible"), ClearEval.bHoverPossible);
		TestTrue(TEXT("EvaluatePIEHoverAtScreenPosition clear has empty reason"), ClearEval.Reason.IsEmpty());

		const TSharedPtr<FJsonObject> ClickParams = MakeShared<FJsonObject>();
		ClickParams->SetStringField(TEXT("action"), TEXT("click"));
		ClickParams->SetNumberField(TEXT("x"), Center.X);
		ClickParams->SetNumberField(TEXT("y"), Center.Y);
		const FCortexCommandResult ClickIssued = State->Handler->Execute(
			TEXT("inject_mouse"), ClickParams,
			[InState = State](FCortexCommandResult CallbackResult)
			{
				InState->bClickAnswered = true;
				InState->ClickData = CallbackResult.Data;
				InState->ClickErrorCode = CallbackResult.ErrorCode;
			});
		TestTrue(TEXT("inject_mouse click clear answers after its release tick"), ClickIssued.bIsDeferred);
		State->bClickSent = true;

		const TSharedPtr<FJsonObject> ScrollParams = MakeShared<FJsonObject>();
		ScrollParams->SetStringField(TEXT("action"), TEXT("scroll"));
		ScrollParams->SetNumberField(TEXT("delta"), 1.0);
		ScrollParams->SetNumberField(TEXT("x"), Center.X);
		ScrollParams->SetNumberField(TEXT("y"), Center.Y);
		const FCortexCommandResult ScrollRes = State->Handler->Execute(TEXT("inject_mouse"), ScrollParams);
		TestTrue(TEXT("inject_mouse scroll clear succeeds"), ScrollRes.bSuccess);
		CheckStrictBoolField(*this, ScrollRes.Data, TEXT("hover_possible"), true);
		TestFalse(TEXT("inject_mouse scroll clear omits reason"), ScrollRes.Data.IsValid() && ScrollRes.Data->HasField(TEXT("reason")));

		if (!CortexHoverDiagIsOSCursorQueryAvailable())
		{
			AddInfo(TEXT("OS cursor position unavailable in this desktop session - skipping OS cursor placement hover assertion"));
			return;
		}

		const FIntPoint VpSize = Viewport->GetSizeXY();
		const TSharedPtr<FJsonObject> CursorParams = MakeShared<FJsonObject>();
		CursorParams->SetNumberField(TEXT("x"), VpSize.X * 0.5);
		CursorParams->SetNumberField(TEXT("y"), VpSize.Y * 0.5);
		const FCortexCommandResult CursorRes = State->Handler->Execute(TEXT("set_pie_cursor"), CursorParams);
		if (CursorRes.bSuccess)
		{
			CheckStrictBoolField(*this, CursorRes.Data, TEXT("hover_possible"), true);
			TestFalse(TEXT("set_pie_cursor clear omits reason"), CursorRes.Data.IsValid() && CursorRes.Data->HasField(TEXT("reason")));
		}

		const TSharedPtr<FJsonObject> MoveParams = MakeShared<FJsonObject>();
		MoveParams->SetStringField(TEXT("action"), TEXT("move"));
		MoveParams->SetNumberField(TEXT("x"), Center.X);
		MoveParams->SetNumberField(TEXT("y"), Center.Y);
		const FCortexCommandResult MoveRes = State->Handler->Execute(TEXT("inject_mouse"), MoveParams);
		TestTrue(TEXT("inject_mouse move clear succeeds"), MoveRes.bSuccess);
		CheckStrictBoolField(*this, MoveRes.Data, TEXT("hover_possible"), true);
		TestFalse(TEXT("inject_mouse clear omits reason"), MoveRes.Data.IsValid() && MoveRes.Data->HasField(TEXT("reason")));
	});
	CortexHoverDiagAddStep(20, [this, State]()
	{
		if (!State->bClickSent)
		{
			// The previous step skipped or failed before it sent the click; it already reported why.
			return;
		}
		TestTrue(TEXT("inject_mouse click clear answered"), State->bClickAnswered);
		CheckStrictBoolField(*this, State->ClickData, TEXT("hover_possible"), true);
		TestFalse(TEXT("inject_mouse click clear omits reason"),
			State->ClickData.IsValid() && State->ClickData->HasField(TEXT("reason")));
	});
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagCleanupCommand(State));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagWaitForPIEStopped(this));
	CortexHoverDiagAddStep(2, [State]()
	{
		CortexHoverDiagRestoreCursor(*State);
	});
	return true;
}

namespace
{
struct FCortexHoverDiagScreenLockGuard
{
	explicit FCortexHoverDiagScreenLockGuard(bool bLocked)
	{
		FCortexEditorCursorOps::SetScreenLockedOverrideForTests(bLocked);
	}
	~FCortexHoverDiagScreenLockGuard()
	{
		FCortexEditorCursorOps::ClearScreenLockedOverrideForTests();
	}
};
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPIEHoverScreenLockedTest,
	"Cortex.Editor.PIE.HoverDiagnostics.ScreenLocked",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPIEHoverScreenLockedTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (!CortexHoverDiagHasPlatformCursor())
	{
		AddInfo(TEXT("No platform cursor - skipping screen locked hover diagnostics test"));
		return true;
	}

	const TSharedRef<FCortexHoverDiagTestState> State = MakeShared<FCortexHoverDiagTestState>();

	// Even when PIE is stopped, get_pie_state and get_viewport_info report screen_locked=true.
	{
		const FCortexHoverDiagScreenLockGuard LockGuard(true);
		const FCortexCommandResult PieState = State->Handler->Execute(TEXT("get_pie_state"), MakeShared<FJsonObject>());
		TestTrue(TEXT("get_pie_state succeeds while screen locked"), PieState.bSuccess);
		CheckStrictBoolField(*this, PieState.Data, TEXT("screen_locked"), true);

		const FCortexCommandResult VpInfo = State->Handler->Execute(TEXT("get_viewport_info"), MakeShared<FJsonObject>());
		TestTrue(TEXT("get_viewport_info succeeds while screen locked"), VpInfo.bSuccess);
		CheckStrictBoolField(*this, VpInfo.Data, TEXT("screen_locked"), true);
	}

	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagStartNewWindowPIE(this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagWaitForPIEPlaying(this));
	CortexHoverDiagAddStep(3, [this, State]()
	{
		State->OriginalCursor = FSlateApplication::Get().GetCursorPos();
		State->bHaveOriginalCursor = true;

		FSceneViewport* Viewport = CortexHoverDiagGetPIEViewport();
		const TSharedPtr<SWidget> ViewportWidget = Viewport != nullptr ? Viewport->GetViewportWidget().Pin() : nullptr;
		if (Viewport == nullptr || !ViewportWidget.IsValid())
		{
			AddError(TEXT("PIE viewport missing in ScreenLocked test"));
			return;
		}
		const FGeometry Geometry = ViewportWidget->GetCachedGeometry();
		const FVector2D Center = Geometry.LocalToAbsolute(Geometry.GetLocalSize() * 0.5);
		const FIntPoint VpSize = Viewport->GetSizeXY();

		const FCortexHoverDiagScreenLockGuard LockGuard(true);

		const FCortexCommandResult PieState = State->Handler->Execute(TEXT("get_pie_state"), MakeShared<FJsonObject>());
		CheckStrictBoolField(*this, PieState.Data, TEXT("screen_locked"), true);

		const FCortexCommandResult VpInfo = State->Handler->Execute(TEXT("get_viewport_info"), MakeShared<FJsonObject>());
		CheckStrictBoolField(*this, VpInfo.Data, TEXT("screen_locked"), true);

		const TSharedPtr<FJsonObject> CursorParams = MakeShared<FJsonObject>();
		CursorParams->SetNumberField(TEXT("x"), VpSize.X * 0.5);
		CursorParams->SetNumberField(TEXT("y"), VpSize.Y * 0.5);
		const FCortexCommandResult CursorRes = State->Handler->Execute(TEXT("set_pie_cursor"), CursorParams);
		if (CursorRes.bSuccess)
		{
			CheckStrictBoolField(*this, CursorRes.Data, TEXT("hover_possible"), false);
			FString Reason;
			TestTrue(TEXT("set_pie_cursor locked carries reason"), CursorRes.Data.IsValid() && CursorRes.Data->TryGetStringField(TEXT("reason"), Reason));
			TestEqual(TEXT("set_pie_cursor locked reason is screen_locked"), Reason, FString(TEXT("screen_locked")));
		}

		const TSharedPtr<FJsonObject> MoveParams = MakeShared<FJsonObject>();
		MoveParams->SetStringField(TEXT("action"), TEXT("move"));
		MoveParams->SetNumberField(TEXT("x"), Center.X);
		MoveParams->SetNumberField(TEXT("y"), Center.Y);
		const FCortexCommandResult MoveRes = State->Handler->Execute(TEXT("inject_mouse"), MoveParams);
		TestTrue(TEXT("inject_mouse move succeeds while locked"), MoveRes.bSuccess);
		CheckStrictBoolField(*this, MoveRes.Data, TEXT("hover_possible"), false);
		FString MoveReason;
		TestTrue(TEXT("inject_mouse move locked carries reason"), MoveRes.Data.IsValid() && MoveRes.Data->TryGetStringField(TEXT("reason"), MoveReason));
		TestEqual(TEXT("inject_mouse move locked reason is screen_locked"), MoveReason, FString(TEXT("screen_locked")));

		const TSharedPtr<FJsonObject> ClickParams = MakeShared<FJsonObject>();
		ClickParams->SetStringField(TEXT("action"), TEXT("click"));
		ClickParams->SetNumberField(TEXT("x"), Center.X);
		ClickParams->SetNumberField(TEXT("y"), Center.Y);
		const FCortexCommandResult ClickIssued = State->Handler->Execute(
			TEXT("inject_mouse"), ClickParams,
			[InState = State](FCortexCommandResult CallbackResult)
			{
				InState->bClickAnswered = true;
				InState->ClickData = CallbackResult.Data;
				InState->ClickErrorCode = CallbackResult.ErrorCode;
			});
		TestTrue(TEXT("inject_mouse click locked answers after its release tick"), ClickIssued.bIsDeferred);

		const TSharedPtr<FJsonObject> ScrollParams = MakeShared<FJsonObject>();
		ScrollParams->SetStringField(TEXT("action"), TEXT("scroll"));
		ScrollParams->SetNumberField(TEXT("delta"), 1.0);
		ScrollParams->SetNumberField(TEXT("x"), Center.X);
		ScrollParams->SetNumberField(TEXT("y"), Center.Y);
		const FCortexCommandResult ScrollRes = State->Handler->Execute(TEXT("inject_mouse"), ScrollParams);
		TestTrue(TEXT("inject_mouse scroll succeeds while locked"), ScrollRes.bSuccess);
		CheckStrictBoolField(*this, ScrollRes.Data, TEXT("hover_possible"), false);
		FString ScrollReason;
		TestTrue(TEXT("inject_mouse scroll locked carries reason"), ScrollRes.Data.IsValid() && ScrollRes.Data->TryGetStringField(TEXT("reason"), ScrollReason));
		TestEqual(TEXT("inject_mouse scroll locked reason is screen_locked"), ScrollReason, FString(TEXT("screen_locked")));
	});
	CortexHoverDiagAddStep(20, [this, State]()
	{
		TestTrue(TEXT("inject_mouse click locked answered"), State->bClickAnswered);
		CheckStrictBoolField(*this, State->ClickData, TEXT("hover_possible"), false);
		FString ClickReason;
		TestTrue(TEXT("inject_mouse click locked carries reason"),
			State->ClickData.IsValid() && State->ClickData->TryGetStringField(TEXT("reason"), ClickReason));
		TestEqual(TEXT("inject_mouse click locked reason is screen_locked"), ClickReason,
			FString(TEXT("screen_locked")));
	});
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagCleanupCommand(State));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexHoverDiagWaitForPIEStopped(this));
	CortexHoverDiagAddStep(2, [State]()
	{
		CortexHoverDiagRestoreCursor(*State);
	});
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
