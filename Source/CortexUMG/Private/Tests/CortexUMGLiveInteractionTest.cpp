// umg.get_live_tree / umg.find_live / umg.act: live PIE screen inspection and hit-tested input.
// The fixtures are a test-only native UserWidget host (CortexUMGLiveInteractionTestTypes.h) whose
// CanvasPanel root fills the viewport; each test places buttons, text widgets and overlays with
// explicit canvas slots so absolute geometry and occlusion are deterministic.

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "CortexTypes.h"
#include "CortexUMGCommandHandler.h"
#include "CortexUMGTestRetire.h"
#include "Modules/ModuleManager.h"
#include "CortexUMGLiveInteractionTestTypes.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/ComboBoxString.h"
#include "Components/DynamicEntryBox.h"
#include "Components/EditableText.h"
#include "Components/EditableTextBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/WidgetComponent.h"
#include "Components/WidgetSwitcher.h"
#include "GameFramework/Actor.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Slate/SceneViewport.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "Widgets/SWidget.h"

namespace CortexLiveActTest
{
	constexpr double PIEWaitSeconds = 15.0;
	constexpr double LayoutWaitSeconds = 0.1f;

	struct FActTestState
	{
		// Strong refs keep the runtime widget rooted: the viewport subsystem stores only an object key,
		// and Slate's SObjectWidget reference is not GC-visible.
		TArray<TStrongObjectPtr<UUserWidget>> Widgets;
		TArray<TSharedPtr<SWidget>> SlateHolds;
		bool bSkipped = false;
	};

	struct FDeferredAct
	{
		FCortexCommandResult Immediate;
		FCortexCommandResult Final;
		bool bDone = false;
	};

	FCortexCommandResult RunUMG(const TCHAR* Command, const TSharedPtr<FJsonObject>& Params, FDeferredResponseCallback Callback = nullptr)
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"), MakeShared<FCortexUMGCommandHandler>());
		return Router.Execute(Command, Params, MoveTemp(Callback));
	}

	UWorld* GetPlayWorld()
	{
		return GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
	}

	bool HasRenderedViewport()
	{
		UWorld* World = GetPlayWorld();
		UGameViewportClient* ViewportClient = World != nullptr ? World->GetGameViewport() : nullptr;
		const FSceneViewport* SceneViewport = ViewportClient != nullptr ? ViewportClient->GetGameViewport() : nullptr;
		if (SceneViewport == nullptr)
		{
			return false;
		}
		const FIntPoint Size = SceneViewport->GetSizeXY();
		return Size.X > 0 && Size.Y > 0;
	}

	TFunction<bool()> WaitForPIEPlaying(FAutomationTestBase* Test)
	{
		TSharedRef<double> StartTime = MakeShared<double>(0.0);
		return [Test, StartTime]()
		{
			if (*StartTime == 0.0)
			{
				*StartTime = FPlatformTime::Seconds();
			}
			const UWorld* PlayWorld = GetPlayWorld();
			if (PlayWorld != nullptr && PlayWorld->HasBegunPlay() && PlayWorld->GetFirstPlayerController() != nullptr)
			{
				return true;
			}
			if (FPlatformTime::Seconds() - *StartTime > PIEWaitSeconds)
			{
				Test->AddError(TEXT("Timed out waiting for PIE to start"));
				return true;
			}
			return false;
		};
	}

	TFunction<bool()> WaitForPIEStopped(FAutomationTestBase* Test)
	{
		TSharedRef<double> StartTime = MakeShared<double>(0.0);
		return [Test, StartTime]()
		{
			if (*StartTime == 0.0)
			{
				*StartTime = FPlatformTime::Seconds();
			}
			if (GEditor == nullptr || GEditor->PlayWorld == nullptr)
			{
				return true;
			}
			if (FPlatformTime::Seconds() - *StartTime > PIEWaitSeconds)
			{
				Test->AddError(TEXT("Timed out waiting for PIE to stop"));
				return true;
			}
			return false;
		};
	}

	UCortexUMGLiveInteractionHostWidget* SpawnHost(FAutomationTestBase& Test, FActTestState& State)
	{
		UWorld* World = GetPlayWorld();
		if (World == nullptr)
		{
			Test.AddError(TEXT("No PIE world to create the host widget in"));
			return nullptr;
		}
		UCortexUMGLiveInteractionHostWidget* Host = CreateWidget<UCortexUMGLiveInteractionHostWidget>(
			World, UCortexUMGLiveInteractionHostWidget::StaticClass());
		if (Host == nullptr)
		{
			Test.AddError(TEXT("CreateWidget returned null for the interaction host"));
			return nullptr;
		}
		State.Widgets.Emplace(Host);
		Host->AddToViewport();
		State.SlateHolds.Add(Host->TakeWidget());
		return Host;
	}

	UCanvasPanel* GetCanvas(FAutomationTestBase& Test, UCortexUMGLiveInteractionHostWidget* Host)
	{
		UCanvasPanel* Canvas = Host != nullptr && Host->WidgetTree
			? Cast<UCanvasPanel>(Host->WidgetTree->RootWidget) : nullptr;
		if (Canvas == nullptr)
		{
			Test.AddError(TEXT("Interaction host has no CanvasPanel root"));
		}
		else
		{
			// The empty canvas must be hit-testable so a host-level act reaches the UserWidget root.
			Canvas->SetVisibility(ESlateVisibility::Visible);
		}
		return Canvas;
	}

	template <typename TWidget>
	TWidget* AddWidget(FAutomationTestBase& Test, UCanvasPanel* Canvas, const TCHAR* Name,
		const FVector2D& Position, const FVector2D& Size, const int32 ZOrder = 0)
	{
		if (Canvas == nullptr)
		{
			return nullptr;
		}
		UWidgetTree* WidgetTree = Canvas != nullptr ? Canvas->GetTypedOuter<UWidgetTree>() : nullptr;
		TWidget* Widget = WidgetTree != nullptr
			? WidgetTree->ConstructWidget<TWidget>(TWidget::StaticClass(), FName(Name))
			: nullptr;
		if (Widget == nullptr)
		{
			Test.AddError(FString::Printf(TEXT("Could not create widget %s"), Name));
			return nullptr;
		}
		UCanvasPanelSlot* Slot = Cast<UCanvasPanelSlot>(Canvas->AddChild(Widget));
		if (Slot == nullptr)
		{
			Test.AddError(FString::Printf(TEXT("Could not add widget %s to the canvas"), Name));
			return nullptr;
		}
		Slot->SetPosition(Position);
		Slot->SetSize(Size);
		Slot->SetZOrder(ZOrder);
		return Widget;
	}

	void Cleanup(FActTestState& State)
	{
		for (const TStrongObjectPtr<UUserWidget>& Strong : State.Widgets)
		{
			if (UUserWidget* Widget = Strong.Get())
			{
				Widget->RemoveFromParent();
			}
		}
		State.SlateHolds.Empty();
		State.Widgets.Empty();
	}

	TSharedPtr<FJsonObject> TreeParams()
	{
		return MakeShared<FJsonObject>();
	}

	TSharedPtr<FJsonObject> ActParams(const TCHAR* Action, const FString& Ref, const bool bDryRun = false)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("action"), Action);
		if (!Ref.IsEmpty())
		{
			Params->SetStringField(TEXT("ref"), Ref);
		}
		if (bDryRun)
		{
			Params->SetBoolField(TEXT("dry_run"), true);
		}
		return Params;
	}

	FString ErrorText(const FCortexCommandResult& Result)
	{
		return FString::Printf(TEXT("%s: %s"), *Result.ErrorCode, *Result.ErrorMessage);
	}

	bool ExpectSuccess(FAutomationTestBase& Test, const TCHAR* What, const FCortexCommandResult& Result)
	{
		const bool bOk = Result.bSuccess && Result.Data.IsValid();
		Test.TestTrue(FString::Printf(TEXT("%s should succeed (%s)"), What, *ErrorText(Result)), bOk);
		return bOk;
	}

	TSharedPtr<FJsonObject> SubObject(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Sub = nullptr;
		return (Object.IsValid() && Object->TryGetObjectField(Field, Sub) && Sub != nullptr) ? *Sub : nullptr;
	}

	const TArray<TSharedPtr<FJsonValue>>* Array(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		return (Object.IsValid() && Object->TryGetArrayField(Field, Values)) ? Values : nullptr;
	}

	const TArray<TSharedPtr<FJsonValue>>* Array(const FCortexCommandResult& Result, const TCHAR* Field)
	{
		return Array(Result.Data, Field);
	}

	FString SerializeCondensed(const TSharedPtr<FJsonObject>& Object)
	{
		FString Text;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text);
		if (Object.IsValid())
		{
			FJsonSerializer::Serialize(Object.ToSharedRef(), Writer);
		}
		return Text;
	}

	bool HitPathContainsName(const TArray<TSharedPtr<FJsonValue>>& Entries, const TCHAR* Name)
	{
		for (const TSharedPtr<FJsonValue>& Entry : Entries)
		{
			const TSharedPtr<FJsonObject> Object = Entry.IsValid() ? Entry->AsObject() : nullptr;
			FString EntryName;
			if (Object.IsValid() && Object->TryGetStringField(TEXT("name"), EntryName) && EntryName == Name)
			{
				return true;
			}
		}
		return false;
	}

	bool ReadPoint(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, FVector2D& OutPoint)
	{
		const TSharedPtr<FJsonObject>* Point = nullptr;
		double X = 0.0;
		double Y = 0.0;
		if (!Object.IsValid() || !Object->TryGetObjectField(Field, Point) || Point == nullptr
			|| !(*Point)->TryGetNumberField(TEXT("x"), X) || !(*Point)->TryGetNumberField(TEXT("y"), Y))
		{
			return false;
		}
		OutPoint = FVector2D(X, Y);
		return true;
	}

	TSharedPtr<FJsonObject> FindNodeByName(const TSharedPtr<FJsonObject>& Node, const FString& Name)
	{
		if (!Node.IsValid())
		{
			return nullptr;
		}
		FString NodeName;
		if (Node->TryGetStringField(TEXT("name"), NodeName) && NodeName == Name)
		{
			return Node;
		}
		if (const TArray<TSharedPtr<FJsonValue>>* Children = Array(Node, TEXT("children")))
		{
			for (const TSharedPtr<FJsonValue>& Child : *Children)
			{
				if (TSharedPtr<FJsonObject> Found = FindNodeByName(Child->AsObject(), Name))
				{
					return Found;
				}
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> FindNode(const FCortexCommandResult& Result, const FString& Name)
	{
		if (const TArray<TSharedPtr<FJsonValue>>* Roots = Array(Result.Data, TEXT("roots")))
		{
			for (const TSharedPtr<FJsonValue>& Root : *Roots)
			{
				if (TSharedPtr<FJsonObject> Found = FindNodeByName(Root->AsObject(), Name))
				{
					return Found;
				}
			}
		}
		return nullptr;
	}

	FString NodeRef(const FCortexCommandResult& Result, const FString& Name)
	{
		const TSharedPtr<FJsonObject> Node = FindNode(Result, Name);
		FString Ref;
		if (Node.IsValid())
		{
			Node->TryGetStringField(TEXT("ref"), Ref);
		}
		return Ref;
	}

	int32 CountTreeNodes(const TSharedPtr<FJsonObject>& Node)
	{
		if (!Node.IsValid())
		{
			return 0;
		}
		int32 Count = 1;
		if (const TArray<TSharedPtr<FJsonValue>>* Children = Array(Node, TEXT("children")))
		{
			for (const TSharedPtr<FJsonValue>& Child : *Children)
			{
				Count += CountTreeNodes(Child->AsObject());
			}
		}
		return Count;
	}

	int32 CountNodesNamed(const TSharedPtr<FJsonObject>& Node, const FString& Name)
	{
		if (!Node.IsValid())
		{
			return 0;
		}
		int32 Count = Node->GetStringField(TEXT("name")) == Name ? 1 : 0;
		if (const TArray<TSharedPtr<FJsonValue>>* Children = Array(Node, TEXT("children")))
		{
			for (const TSharedPtr<FJsonValue>& Child : *Children)
			{
				Count += CountNodesNamed(Child->AsObject(), Name);
			}
		}
		return Count;
	}

	bool CollectTreeRefs(const TSharedPtr<FJsonObject>& Node, TSet<FString>& OutRefs)
	{
		if (!Node.IsValid())
		{
			return true;
		}
		const FString Ref = Node->GetStringField(TEXT("ref"));
		if (Ref.IsEmpty() || OutRefs.Contains(Ref))
		{
			return false;
		}
		OutRefs.Add(Ref);
		if (const TArray<TSharedPtr<FJsonValue>>* Children = Array(Node, TEXT("children")))
		{
			for (const TSharedPtr<FJsonValue>& Child : *Children)
			{
				if (!CollectTreeRefs(Child->AsObject(), OutRefs))
				{
					return false;
				}
			}
		}
		return true;
	}

	TSharedPtr<FJsonObject> FindMatch(const FCortexCommandResult& Result, const FString& Name)
	{
		if (const TArray<TSharedPtr<FJsonValue>>* Matches = Array(Result.Data, TEXT("matches")))
		{
			for (const TSharedPtr<FJsonValue>& Match : *Matches)
			{
				const TSharedPtr<FJsonObject> Object = Match->AsObject();
				FString MatchName;
				if (Object.IsValid() && Object->TryGetStringField(TEXT("name"), MatchName) && MatchName == Name)
				{
					return Object;
				}
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> MakeFindParams()
	{
		return MakeShared<FJsonObject>();
	}

	void BeginDeferredAct(const TSharedPtr<FJsonObject>& Params, const TSharedRef<FDeferredAct>& State)
	{
		State->Immediate = RunUMG(
			TEXT("umg.act"),
			Params,
			[State](FCortexCommandResult Result)
			{
				State->Final = MoveTemp(Result);
				State->bDone = true;
			});
		if (!State->Immediate.bIsDeferred)
		{
			State->Final = State->Immediate;
			State->bDone = true;
		}
	}

	bool IsDeferredDone(const TSharedRef<FDeferredAct>& State)
	{
		return State->bDone;
	}

	/** Transient CommonButtonBase Widget Blueprint whose content is a 200x80 hit-testable border. */
	UWidgetBlueprint* CreateLiveCommonButtonBlueprint(UClass* ButtonBaseClass)
	{
		UPackage* Package = CreatePackage(*(FString(TEXT("/Temp/CortexLiveCommonButton_"))
			+ FGuid::NewGuid().ToString(EGuidFormats::Digits)));
		UWidgetBlueprint* Blueprint = Cast<UWidgetBlueprint>(FKismetEditorUtilities::CreateBlueprint(
			ButtonBaseClass, Package, FName(*FPackageName::GetLongPackageAssetName(Package->GetName())), BPTYPE_Normal,
			UWidgetBlueprint::StaticClass(), UWidgetBlueprintGeneratedClass::StaticClass(), NAME_None));
		if (Blueprint != nullptr && Blueprint->WidgetTree != nullptr)
		{
			USizeBox* Size = Blueprint->WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("ContentSize"));
			Size->SetWidthOverride(200.0f);
			Size->SetHeightOverride(80.0f);
			Size->AddChild(Blueprint->WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("ContentFill")));
			Blueprint->WidgetTree->RootWidget = Size;
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
		}
		return Blueprint;
	}

	void RetireLiveBlueprint(UBlueprint* Blueprint)
	{
		if (Blueprint != nullptr)
		{
			UPackage* Package = Blueprint->GetPackage();
			ResetLoaders(Package);
			Package->ClearDirtyFlag();
			Blueprint->ClearFlags(RF_Standalone);
			CortexUMGTest::Retire(Blueprint);
			CortexUMGTest::Retire(Package);
		}
	}

	bool BindCommonButtonDelegate(UUserWidget* Button, const TCHAR* DelegateName, UObject* Target, const FName Function)
	{
		const FMulticastDelegateProperty* Property = Button != nullptr
			? FindFProperty<FMulticastDelegateProperty>(Button->GetClass(), DelegateName) : nullptr;
		if (Property == nullptr)
		{
			return false;
		}
		FScriptDelegate Delegate;
		Delegate.BindUFunction(Target, Function);
		Property->AddDelegate(MoveTemp(Delegate), Button);
		return true;
	}

	void ReportSkipIfHeadless(FAutomationTestBase& Test, FActTestState& State)
	{
		if (!HasRenderedViewport())
		{
			Test.AddInfo(TEXT("NullRHI/headless PIE has no laid-out scene viewport; skipping live interaction assertions"));
			State.bSkipped = true;
		}
	}
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionRequiresPIETest,
	"Cortex.UMG.LiveInteraction.RequiresPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionRequiresPIETest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	if (GEditor != nullptr && GEditor->PlayWorld != nullptr)
	{
		AddInfo(TEXT("PIE is already running; skipping the no-PIE gate test"));
		return true;
	}

	const FCortexCommandResult Tree = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
	TestEqual(TEXT("get_live_tree without PIE"), Tree.ErrorCode, CortexErrorCodes::PIENotActive);

	const FCortexCommandResult Find = RunUMG(TEXT("umg.find_live"), MakeFindParams());
	TestEqual(TEXT("find_live without PIE"), Find.ErrorCode, CortexErrorCodes::PIENotActive);

	const FCortexCommandResult Act = RunUMG(
		TEXT("umg.act"), ActParams(TEXT("click"), TEXT("uw-unknown"), /*bDryRun=*/true));
	TestEqual(TEXT("act without PIE"), Act.ErrorCode, CortexErrorCodes::PIENotActive);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionScreenshotCropTest,
	"Cortex.UMG.LiveInteraction.ScreenshotCropsToWidgetRef",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionScreenshotCropTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<FActTestState> State = MakeShared<FActTestState>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (!State->bSkipped)
		{
			UCanvasPanel* Canvas = GetCanvas(*this, SpawnHost(*this, *State));
			AddWidget<UButton>(*this, Canvas, TEXT("CropButton"), FVector2D(40, 40), FVector2D(200, 60));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		TSharedPtr<FJsonObject> FindParams = MakeShared<FJsonObject>();
		FindParams->SetStringField(TEXT("name"), TEXT("CropButton"));
		const FCortexCommandResult Found = RunUMG(TEXT("umg.find_live"), FindParams);
		const TSharedPtr<FJsonObject> Match = FindMatch(Found, TEXT("CropButton"));
		if (!TestNotNull(TEXT("button found"), Match.Get()))
		{
			return true;
		}

		FCortexCommandRouter& Router =
			FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore")).GetCommandRouter();
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("widget"), Match->GetStringField(TEXT("ref")));
		const FCortexCommandResult Shot = Router.Execute(TEXT("editor.capture_screenshot"), Params);
		if (!TestTrue(FString::Printf(TEXT("widget capture succeeds: %s"), *Shot.ErrorMessage), Shot.bSuccess))
		{
			return true;
		}
		const TSharedPtr<FJsonObject> Geometry = Match->GetObjectField(TEXT("geometry"));
		const TSharedPtr<FJsonObject> Position = Geometry->GetObjectField(TEXT("viewport_position"));
		const TSharedPtr<FJsonObject> Region = Shot.Data->GetObjectField(TEXT("region"));
		TestTrue(TEXT("crop starts at the widget"),
			FMath::Abs(Region->GetNumberField(TEXT("x")) - Position->GetNumberField(TEXT("x"))) <= 1.0
			&& FMath::Abs(Region->GetNumberField(TEXT("y")) - Position->GetNumberField(TEXT("y"))) <= 1.0);
		const double AspectError = Region->GetNumberField(TEXT("width")) / Region->GetNumberField(TEXT("height")) - 200.0 / 60.0;
		TestTrue(TEXT("crop has the widget's proportions"), FMath::Abs(AspectError) < 0.2);
		TestEqual(TEXT("image width is the region width"), Shot.Data->GetNumberField(TEXT("width")), Region->GetNumberField(TEXT("width")));
		TestEqual(TEXT("the UI is in the image"), Shot.Data->GetBoolField(TEXT("includes_ui")), true);
		IFileManager::Get().Delete(*Shot.Data->GetStringField(TEXT("path")), false, true, true);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionTreeTest,
	"Cortex.UMG.LiveInteraction.TreeReportsFocusAndGeometry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionTreeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<FActTestState> State = MakeShared<FActTestState>();
	TSharedPtr<FCortexCommandResult> Layout = MakeShared<FCortexCommandResult>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = SpawnHost(*this, *State);
		UCanvasPanel* Canvas = GetCanvas(*this, Host);
		UButton* Button = AddWidget<UButton>(*this, Canvas, TEXT("Button"), FVector2D(40, 40), FVector2D(200, 60));
		if (Button != nullptr && Host != nullptr)
		{
			Button->OnClicked.AddDynamic(Host, &UCortexUMGLiveInteractionHostWidget::HandleTestButtonClicked);
		}
		UEditableText* Edit = AddWidget<UEditableText>(*this, Canvas, TEXT("Edit"), FVector2D(300, 40), FVector2D(300, 60));
		if (Edit != nullptr)
		{
			Edit->SetText(FText::FromString(TEXT("Initial")));
		}
		AddWidget<UEditableTextBox>(*this, Canvas, TEXT("Box"), FVector2D(40, 140), FVector2D(300, 60));
		AddWidget<UBorder>(*this, Canvas, TEXT("Overlay"), FVector2D(0, 220), FVector2D(600, 100));
		UTextBlock* Hidden = AddWidget<UTextBlock>(*this, Canvas, TEXT("HiddenLabel"), FVector2D(0, 360), FVector2D(100, 40));
		if (Hidden != nullptr)
		{
			Hidden->SetVisibility(ESlateVisibility::Collapsed);
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Layout]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		*Layout = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (!ExpectSuccess(*this, TEXT("get_live_tree"), *Layout))
		{
			State->bSkipped = true;
			return true;
		}
		const TSharedPtr<FJsonObject> Button = FindNode(*Layout, TEXT("Button"));
		if (TestNotNull(TEXT("tree reports Button"), Button.Get()))
		{
			const TSharedPtr<FJsonObject> Geometry = SubObject(Button, TEXT("geometry"));
			FVector2D Position;
			FVector2D Size;
			if (TestNotNull(TEXT("Button geometry"), Geometry.Get()))
			{
				TestTrue(TEXT("Button absolute_position"), ReadPoint(Geometry, TEXT("absolute_position"), Position));
				TestTrue(TEXT("Button absolute_size"), ReadPoint(Geometry, TEXT("absolute_size"), Size));
				TestTrue(TEXT("Button has positive geometry"), Size.X > 0.0 && Size.Y > 0.0);
			}
			TestTrue(TEXT("Button is enabled"), Button->GetBoolField(TEXT("enabled")));
			TestTrue(TEXT("Button is focusable (SButton)"), Button->GetBoolField(TEXT("focusable")));
			TestFalse(TEXT("Button is not focused"), Button->GetBoolField(TEXT("focused")));
		}

		const TArray<TSharedPtr<FJsonValue>>* Roots = Array(*Layout, TEXT("roots"));
		if (TestNotNull(TEXT("roots array"), Roots) && TestTrue(TEXT("one viewport root"), Roots->Num() == 1))
		{
			const TSharedPtr<FJsonObject> Root = (*Roots)[0]->AsObject();
			TestTrue(TEXT("root reports declared z_order"), Root->HasField(TEXT("z_order")));
			TestTrue(TEXT("root reports effective layer"), Root->HasField(TEXT("layer")));
		}

		const TSharedPtr<FJsonObject> Edit = FindNode(*Layout, TEXT("Edit"));
		const TSharedPtr<FJsonObject> Box = FindNode(*Layout, TEXT("Box"));
		if (!TestNotNull(TEXT("tree reports Edit"), Edit.Get()) || !TestNotNull(TEXT("tree reports Box"), Box.Get()))
		{
			State->bSkipped = true;
			return true;
		}
		TestTrue(TEXT("Edit is focusable"), Edit->GetBoolField(TEXT("focusable")));
		TestFalse(TEXT("Edit starts unfocused"), Edit->GetBoolField(TEXT("focused")));

		const FString EditRef = NodeRef(*Layout, TEXT("Edit"));
		const FString BoxRef = NodeRef(*Layout, TEXT("Box"));
		TestFalse(TEXT("Edit has a ref"), EditRef.IsEmpty());
		TestFalse(TEXT("Box has a ref"), BoxRef.IsEmpty());

		const FCortexCommandResult FocusEdit = RunUMG(TEXT("umg.act"), ActParams(TEXT("focus"), EditRef));
		ExpectSuccess(*this, TEXT("focus Edit"), FocusEdit);
		TestTrue(TEXT("focus Edit handled"), FocusEdit.Data.IsValid() && FocusEdit.Data->GetBoolField(TEXT("handled")));

		const FCortexCommandResult FocusBox = RunUMG(TEXT("umg.act"), ActParams(TEXT("focus"), BoxRef));
		ExpectSuccess(*this, TEXT("focus Box"), FocusBox);

		const FCortexCommandResult AfterFocus = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (ExpectSuccess(*this, TEXT("tree after focus"), AfterFocus))
		{
			const TSharedPtr<FJsonObject> FocusedBox = FindNode(AfterFocus, TEXT("Box"));
			if (TestNotNull(TEXT("tree reports Box after focus"), FocusedBox.Get()))
			{
				TestTrue(TEXT("UEditableTextBox reports focused despite forwarding focus inward"),
					FocusedBox->GetBoolField(TEXT("focused")));
			}
			const TSharedPtr<FJsonObject> UnfocusedEdit = FindNode(AfterFocus, TEXT("Edit"));
			if (TestNotNull(TEXT("tree reports Edit after Box focus"), UnfocusedEdit.Get()))
			{
				TestFalse(TEXT("Edit is no longer focused"), UnfocusedEdit->GetBoolField(TEXT("focused")));
			}
		}

		// find_live: name, class, text, visible_only and ref identity with the tree.
		TSharedPtr<FJsonObject> FindByName = MakeFindParams();
		FindByName->SetStringField(TEXT("name"), TEXT("Button"));
		const FCortexCommandResult ByName = RunUMG(TEXT("umg.find_live"), FindByName);
		if (ExpectSuccess(*this, TEXT("find_live by name"), ByName))
		{
			const TSharedPtr<FJsonObject> Match = FindMatch(ByName, TEXT("Button"));
			if (TestNotNull(TEXT("find_live name match"), Match.Get()))
			{
				TestEqual(TEXT("find_live reuses the tree ref"), Match->GetStringField(TEXT("ref")), NodeRef(*Layout, TEXT("Button")));
			}
		}

		TSharedPtr<FJsonObject> FindByClass = MakeFindParams();
		FindByClass->SetStringField(TEXT("class"), TEXT("Button"));
		const FCortexCommandResult ByClass = RunUMG(TEXT("umg.find_live"), FindByClass);
		ExpectSuccess(*this, TEXT("find_live by class"), ByClass);
		TestNotNull(TEXT("find_live class match"), FindMatch(ByClass, TEXT("Button")).Get());

		TSharedPtr<FJsonObject> FindByText = MakeFindParams();
		FindByText->SetStringField(TEXT("text"), TEXT("initial"));
		const FCortexCommandResult ByText = RunUMG(TEXT("umg.find_live"), FindByText);
		ExpectSuccess(*this, TEXT("find_live by text"), ByText);
		const TSharedPtr<FJsonObject> TextMatch = FindMatch(ByText, TEXT("Edit"));
		if (TestNotNull(TEXT("find_live text match"), TextMatch.Get()))
		{
			TestEqual(TEXT("a match carries its text"), TextMatch->GetStringField(TEXT("text")), FString(TEXT("Initial")));
		}
		TestTrue(TEXT("a widget without text has no text field"),
			FindMatch(ByClass, TEXT("Button")).IsValid() && !FindMatch(ByClass, TEXT("Button"))->HasField(TEXT("text")));

		TSharedPtr<FJsonObject> VisibleOnly = MakeFindParams();
		VisibleOnly->SetBoolField(TEXT("visible_only"), true);
		const FCortexCommandResult Visible = RunUMG(TEXT("umg.find_live"), VisibleOnly);
		if (ExpectSuccess(*this, TEXT("find_live visible_only"), Visible))
		{
			TestNull(TEXT("visible_only excludes the collapsed label"), FindMatch(Visible, TEXT("HiddenLabel")).Get());
		}

		TSharedPtr<FJsonObject> IncludeHidden = TreeParams();
		IncludeHidden->SetBoolField(TEXT("include_hidden"), true);
		const FCortexCommandResult HiddenTree = RunUMG(TEXT("umg.get_live_tree"), IncludeHidden);
		if (ExpectSuccess(*this, TEXT("tree include_hidden"), HiddenTree))
		{
			TestNotNull(TEXT("include_hidden reports the collapsed label"), FindNode(HiddenTree, TEXT("HiddenLabel")).Get());
		}

		TSharedPtr<FJsonObject> DepthZero = TreeParams();
		DepthZero->SetNumberField(TEXT("depth"), 0);
		const FCortexCommandResult DepthTree = RunUMG(TEXT("umg.get_live_tree"), DepthZero);
		if (ExpectSuccess(*this, TEXT("tree depth 0"), DepthTree))
		{
			const TArray<TSharedPtr<FJsonValue>>* DepthRoots = Array(DepthTree, TEXT("roots"));
			if (TestNotNull(TEXT("depth roots"), DepthRoots) && TestTrue(TEXT("depth keeps the root"), DepthRoots->Num() == 1))
			{
				const TSharedPtr<FJsonObject> Root = (*DepthRoots)[0]->AsObject();
				TestTrue(TEXT("depth cut marks the root incomplete"), Root->GetBoolField(TEXT("incomplete")));
				TestNull(TEXT("depth cut has no children"), Array(Root, TEXT("children")));
			}
			TestFalse(TEXT("depth cut reports tree_complete=false"), DepthTree.Data->GetBoolField(TEXT("tree_complete")));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionOverlayTest,
	"Cortex.UMG.LiveInteraction.ClickRefusedByOverlay",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionOverlayTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<FActTestState> State = MakeShared<FActTestState>();
	TSharedPtr<FCortexCommandResult> Tree = MakeShared<FCortexCommandResult>();
	TSharedRef<FDeferredAct> FirstClick = MakeShared<FDeferredAct>();
	TSharedRef<FDeferredAct> SecondClick = MakeShared<FDeferredAct>();
	TSharedPtr<FString> ButtonRef = MakeShared<FString>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = SpawnHost(*this, *State);
		UCanvasPanel* Canvas = GetCanvas(*this, Host);
		UButton* Button = AddWidget<UButton>(*this, Canvas, TEXT("Button"), FVector2D(100, 100), FVector2D(200, 60));
		if (Button != nullptr && Host != nullptr)
		{
			Button->OnClicked.AddDynamic(Host, &UCortexUMGLiveInteractionHostWidget::HandleTestButtonClicked);
		}
		AddWidget<UBorder>(*this, Canvas, TEXT("Overlay"), FVector2D(0, 0), FVector2D(800, 600), 10);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Tree, FirstClick, ButtonRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		*Tree = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (!ExpectSuccess(*this, TEXT("tree before overlay click"), *Tree))
		{
			State->bSkipped = true;
			return true;
		}
		*ButtonRef = NodeRef(*Tree, TEXT("Button"));
		if (ButtonRef->IsEmpty())
		{
			AddError(TEXT("Button ref missing"));
			State->bSkipped = true;
			return true;
		}
		BeginDeferredAct(ActParams(TEXT("click"), *ButtonRef), FirstClick);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, FirstClick, ButtonRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		if (!FirstClick->bDone)
		{
			return false;
		}
		if (ExpectSuccess(*this, TEXT("occluded click"), FirstClick->Final))
		{
			TestTrue(TEXT("occluded click refused"), FirstClick->Final.Data->GetBoolField(TEXT("refused")));
			TestEqual(TEXT("occluded click reason"), FirstClick->Final.Data->GetStringField(TEXT("refused_reason")), FString(TEXT("occluded")));
			TestFalse(TEXT("default occluded reply omits hit_path"),
				FirstClick->Final.Data->HasField(TEXT("hit_path")));
			TestFalse(TEXT("default occluded reply omits hit_path_truncated"),
				FirstClick->Final.Data->HasField(TEXT("hit_path_truncated")));
			const TSharedPtr<FJsonObject> BlockedBy = SubObject(FirstClick->Final.Data, TEXT("refused_by"));
			if (TestNotNull(TEXT("occluded click names the blocker"), BlockedBy.Get()))
			{
				TestEqual(TEXT("occluded click blocker name"), BlockedBy->GetStringField(TEXT("name")), FString(TEXT("Overlay")));
			}
		}

		TSharedPtr<FJsonObject> OccludedFull = ActParams(TEXT("click"), *ButtonRef, /*bDryRun=*/true);
		OccludedFull->SetBoolField(TEXT("include_hit_path"), true);
		const FCortexCommandResult OccludedFullResult = RunUMG(TEXT("umg.act"), OccludedFull);
		if (ExpectSuccess(*this, TEXT("occluded click with hit path"), OccludedFullResult))
		{
			TestTrue(TEXT("occluded opt-in is refused"), OccludedFullResult.Data->GetBoolField(TEXT("refused")));
			TestEqual(TEXT("occluded opt-in reason"),
				OccludedFullResult.Data->GetStringField(TEXT("refused_reason")), FString(TEXT("occluded")));
			const TSharedPtr<FJsonObject> OptBlockedBy = SubObject(OccludedFullResult.Data, TEXT("refused_by"));
			if (TestNotNull(TEXT("occluded opt-in names the blocker"), OptBlockedBy.Get()))
			{
				TestEqual(TEXT("occluded opt-in blocker name"),
					OptBlockedBy->GetStringField(TEXT("name")), FString(TEXT("Overlay")));
			}
			TestFalse(TEXT("full path has no truncation flag"),
				OccludedFullResult.Data->HasField(TEXT("hit_path_truncated")));
			const TArray<TSharedPtr<FJsonValue>>* Path = Array(OccludedFullResult, TEXT("hit_path"));
			if (TestNotNull(TEXT("include_hit_path returns hit_path"), Path))
			{
				TestTrue(TEXT("full path has frames"), Path->Num() > 0);
				TestTrue(TEXT("full path reaches the blocking overlay"), HitPathContainsName(*Path, TEXT("Overlay")));
				bool bEntriesComplete = true;
				for (const TSharedPtr<FJsonValue>& Entry : *Path)
				{
					const TSharedPtr<FJsonObject> Object = Entry.IsValid() ? Entry->AsObject() : nullptr;
					if (!Object.IsValid() || !Object->HasField(TEXT("name"))
						|| !Object->HasField(TEXT("class")) || !Object->HasField(TEXT("slate_type")))
					{
						bEntriesComplete = false;
					}
				}
				TestTrue(TEXT("hit path entries carry name/class/slate_type"), bEntriesComplete);
			}
		}

		TSharedPtr<FJsonObject> BadInclude = ActParams(TEXT("type"), *ButtonRef, /*bDryRun=*/true);
		BadInclude->SetStringField(TEXT("text"), TEXT("No"));
		BadInclude->SetStringField(TEXT("include_hit_path"), TEXT("yes"));
		const FCortexCommandResult BadIncludeResult = RunUMG(TEXT("umg.act"), BadInclude);
		TestFalse(TEXT("non-boolean include_hit_path fails"), BadIncludeResult.bSuccess);
		TestEqual(TEXT("non-boolean include_hit_path is INVALID_FIELD"),
			BadIncludeResult.ErrorCode, CortexErrorCodes::InvalidField);
		TestTrue(TEXT("non-boolean include_hit_path explains the type"),
			BadIncludeResult.ErrorMessage.Contains(TEXT("include_hit_path must be a boolean")));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		UCanvasPanel* Canvas = Host != nullptr ? GetCanvas(*this, Host) : nullptr;
		UWidget* Overlay = Canvas != nullptr ? Canvas->GetChildAt(1) : nullptr;
		if (TestNotNull(TEXT("overlay widget"), Overlay))
		{
			Overlay->SetVisibility(ESlateVisibility::Collapsed);
		}
		TestTrue(TEXT("the button handler did not fire while occluded"), Host != nullptr && Host->ButtonClickCount == 0);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, SecondClick, ButtonRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		BeginDeferredAct(ActParams(TEXT("click"), *ButtonRef), SecondClick);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, SecondClick, ButtonRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		if (!SecondClick->bDone)
		{
			return false;
		}
		if (ExpectSuccess(*this, TEXT("unoccluded click"), SecondClick->Final))
		{
			TestFalse(TEXT("unoccluded click is not refused"), SecondClick->Final.Data->GetBoolField(TEXT("refused")));
			TestTrue(TEXT("unoccluded click handled"), SecondClick->Final.Data->GetBoolField(TEXT("handled")));
			TestFalse(TEXT("default click omits hit_path"),
				SecondClick->Final.Data->HasField(TEXT("hit_path")));
			TestFalse(TEXT("default click omits hit_path_truncated"),
				SecondClick->Final.Data->HasField(TEXT("hit_path_truncated")));
			const TSharedPtr<FJsonObject> Target = SubObject(SecondClick->Final.Data, TEXT("target"));
			if (TestNotNull(TEXT("unoccluded click names the target"), Target.Get()))
			{
				TestEqual(TEXT("target is the button"), Target->GetStringField(TEXT("name")), FString(TEXT("Button")));
			}
			const TSharedPtr<FJsonObject> Handler = SubObject(SecondClick->Final.Data, TEXT("handler"));
			if (TestNotNull(TEXT("unoccluded click names a handler"), Handler.Get()))
			{
				TestEqual(TEXT("handler is the button"), Handler->GetStringField(TEXT("name")), FString(TEXT("Button")));
			}
			const FString Compact = SerializeCondensed(SecondClick->Final.Data);
			TestTrue(FString::Printf(TEXT("default click reply stays under 600 chars (got %d)"), Compact.Len()),
				Compact.Len() < 600);
		}

		TSharedPtr<FJsonObject> FullPreview = ActParams(TEXT("click"), *ButtonRef, /*bDryRun=*/true);
		FullPreview->SetBoolField(TEXT("include_hit_path"), true);
		const FCortexCommandResult FullResult = RunUMG(TEXT("umg.act"), FullPreview);
		if (ExpectSuccess(*this, TEXT("click preview with hit path"), FullResult))
		{
			TestFalse(TEXT("preview with hit path is accepted"), FullResult.Data->GetBoolField(TEXT("refused")));
			TestFalse(TEXT("full path has no truncation flag"),
				FullResult.Data->HasField(TEXT("hit_path_truncated")));
			const TArray<TSharedPtr<FJsonValue>>* Path = Array(FullResult, TEXT("hit_path"));
			if (TestNotNull(TEXT("include_hit_path returns hit_path"), Path))
			{
				TestTrue(TEXT("full path has frames"), Path->Num() > 0);
				TestTrue(TEXT("full path reaches the target button"), HitPathContainsName(*Path, TEXT("Button")));
			}
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		TestEqual(TEXT("the button handler fired once"), Host != nullptr ? Host->ButtonClickCount : -1, 1);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionInputTest,
	"Cortex.UMG.LiveInteraction.TypeAndFocus",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionInputTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<FActTestState> State = MakeShared<FActTestState>();
	TSharedPtr<FCortexCommandResult> Tree = MakeShared<FCortexCommandResult>();
	TSharedPtr<FString> EditRef = MakeShared<FString>();
	TSharedPtr<FString> LabelRef = MakeShared<FString>();
	TSharedPtr<FString> HostRef = MakeShared<FString>();
	TSharedRef<FDeferredAct> DoubleClick = MakeShared<FDeferredAct>();
	TSharedRef<FDeferredAct> RightClick = MakeShared<FDeferredAct>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = SpawnHost(*this, *State);
		UCanvasPanel* Canvas = GetCanvas(*this, Host);
		AddWidget<UEditableText>(*this, Canvas, TEXT("Edit"), FVector2D(100, 100), FVector2D(300, 60));
		AddWidget<UTextBlock>(*this, Canvas, TEXT("Label"), FVector2D(100, 200), FVector2D(300, 40));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Tree, EditRef, LabelRef, HostRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		*Tree = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (!ExpectSuccess(*this, TEXT("tree before typing"), *Tree))
		{
			State->bSkipped = true;
			return true;
		}
		*EditRef = NodeRef(*Tree, TEXT("Edit"));
		*LabelRef = NodeRef(*Tree, TEXT("Label"));
		const TArray<TSharedPtr<FJsonValue>>* Roots = Array(*Tree, TEXT("roots"));
		if (Roots != nullptr && Roots->Num() >= 1)
		{
			(*Roots)[0]->AsObject()->TryGetStringField(TEXT("ref"), *HostRef);
		}
		if (EditRef->IsEmpty() || LabelRef->IsEmpty() || HostRef->IsEmpty())
		{
			AddError(TEXT("Missing refs for the input test"));
			State->bSkipped = true;
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, EditRef, LabelRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		const FCortexCommandResult Focus = RunUMG(TEXT("umg.act"), ActParams(TEXT("focus"), *EditRef));
		if (ExpectSuccess(*this, TEXT("focus Edit"), Focus))
		{
			TestTrue(TEXT("focus handled"), Focus.Data->GetBoolField(TEXT("handled")));
		}

		TSharedPtr<FJsonObject> TypeParams = ActParams(TEXT("type"), *EditRef);
		TypeParams->SetStringField(TEXT("text"), TEXT("Hello"));
		const FCortexCommandResult Type = RunUMG(TEXT("umg.act"), TypeParams);
		if (ExpectSuccess(*this, TEXT("type into Edit"), Type))
		{
			if (Type.Data->GetBoolField(TEXT("refused")))
			{
				AddError(FString::Printf(TEXT("type refused: %s (%s)"),
					*Type.Data->GetStringField(TEXT("refused_reason")),
					*Type.Data->GetStringField(TEXT("refused_detail"))));
			}
			TestTrue(TEXT("type handled"), Type.Data->GetBoolField(TEXT("handled")));
			TestEqual(TEXT("all characters applied"), static_cast<int32>(Type.Data->GetNumberField(TEXT("text_applied"))), 5);
			TestEqual(TEXT("all characters total"), static_cast<int32>(Type.Data->GetNumberField(TEXT("text_total"))), 5);
		}

		const FCortexCommandResult AfterType = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (ExpectSuccess(*this, TEXT("tree after typing"), AfterType))
		{
			const TSharedPtr<FJsonObject> Edit = FindNode(AfterType, TEXT("Edit"));
			if (TestNotNull(TEXT("Edit after typing"), Edit.Get()))
			{
				TestEqual(TEXT("typed text is readable"), Edit->GetStringField(TEXT("text")), FString(TEXT("Hello")));
				TestTrue(TEXT("typed widget is focused"), Edit->GetBoolField(TEXT("focused")));
			}
		}

		TSharedPtr<FJsonObject> LabelType = ActParams(TEXT("type"), *LabelRef);
		LabelType->SetStringField(TEXT("text"), TEXT("nope"));
		const FCortexCommandResult LabelTyping = RunUMG(TEXT("umg.act"), LabelType);
		if (ExpectSuccess(*this, TEXT("type into Label is a refusal"), LabelTyping))
		{
			TestTrue(TEXT("Label typing refused"), LabelTyping.Data->GetBoolField(TEXT("refused")));
			TestEqual(TEXT("Label typing reason"), LabelTyping.Data->GetStringField(TEXT("refused_reason")), FString(TEXT("not_text_entry")));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, HostRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		TSharedPtr<FJsonObject> Scroll = ActParams(TEXT("scroll"), *HostRef);
		Scroll->SetNumberField(TEXT("amount"), 2.0);
		const FCortexCommandResult Wheel = RunUMG(TEXT("umg.act"), Scroll);
		if (ExpectSuccess(*this, TEXT("scroll host"), Wheel))
		{
			TestTrue(TEXT("scroll handled"), Wheel.Data->GetBoolField(TEXT("handled")));
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		TestEqual(TEXT("wheel reached the host"), Host != nullptr ? Host->MouseWheelCount : -1, 1);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, HostRef, DoubleClick]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		BeginDeferredAct(ActParams(TEXT("double_click"), *HostRef), DoubleClick);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, DoubleClick]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		if (!DoubleClick->bDone)
		{
			return false;
		}
		if (ExpectSuccess(*this, TEXT("double click"), DoubleClick->Final))
		{
			TestTrue(TEXT("double click handled"), DoubleClick->Final.Data->GetBoolField(TEXT("handled")));
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		TestEqual(TEXT("double click reached the host"), Host != nullptr ? Host->MouseDoubleClickCount : -1, 1);
		TestEqual(TEXT("double click sends one plain down"), Host != nullptr ? Host->MouseDownCount : -1, 1);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, HostRef, RightClick]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		BeginDeferredAct(ActParams(TEXT("right_click"), *HostRef), RightClick);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, RightClick]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		if (!RightClick->bDone)
		{
			return false;
		}
		ExpectSuccess(*this, TEXT("right click"), RightClick->Final);
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		TestEqual(TEXT("right click button"), Host != nullptr ? Host->LastMouseDownButton : FString(), FString(TEXT("RightMouseButton")));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, HostRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		const int32 DownsBeforeDryRun = Host != nullptr ? Host->MouseDownCount : -1;
		const FCortexCommandResult DryRun = RunUMG(
			TEXT("umg.act"), ActParams(TEXT("click"), *HostRef, /*bDryRun=*/true));
		if (ExpectSuccess(*this, TEXT("dry-run click"), DryRun))
		{
			TestTrue(TEXT("dry-run flag"), DryRun.Data->GetBoolField(TEXT("dry_run")));
			TestFalse(TEXT("dry-run is not refused"), DryRun.Data->GetBoolField(TEXT("refused")));
			TestFalse(TEXT("dry-run does not report handled"), DryRun.Data->HasField(TEXT("handled")));
		}
		TestEqual(TEXT("dry-run sends no input"), Host != nullptr ? Host->MouseDownCount : -1, DownsBeforeDryRun);

		const FCortexCommandResult Release = RunUMG(TEXT("umg.act"), ActParams(TEXT("release_held"), FString()));
		if (ExpectSuccess(*this, TEXT("release_held"), Release))
		{
			TestEqual(TEXT("nothing is held"), static_cast<int32>(Release.Data->GetNumberField(TEXT("released"))), 0);
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionRefusalReasonsTest,
	"Cortex.UMG.LiveInteraction.RefusalReasons",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionRefusalReasonsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<FActTestState> State = MakeShared<FActTestState>();
	TSharedPtr<FString> DisabledRef = MakeShared<FString>();
	TSharedPtr<FString> HitTestInvisibleRef = MakeShared<FString>();
	TSharedPtr<FString> ZeroRef = MakeShared<FString>();
	TSharedPtr<FString> OffscreenRef = MakeShared<FString>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = SpawnHost(*this, *State);
		UCanvasPanel* Canvas = GetCanvas(*this, Host);
		UButton* Disabled = AddWidget<UButton>(*this, Canvas, TEXT("DisabledButton"), FVector2D(40, 40), FVector2D(200, 60));
		if (Disabled != nullptr)
		{
			Disabled->SetIsEnabled(false);
		}
		UButton* Invisible = AddWidget<UButton>(*this, Canvas, TEXT("InvisibleButton"), FVector2D(40, 140), FVector2D(200, 60));
		if (Invisible != nullptr)
		{
			Invisible->SetVisibility(ESlateVisibility::HitTestInvisible);
		}
		AddWidget<UButton>(*this, Canvas, TEXT("ZeroButton"), FVector2D(40, 240), FVector2D(0, 0));
		AddWidget<UButton>(*this, Canvas, TEXT("OffscreenButton"), FVector2D(5000, 5000), FVector2D(200, 60));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, DisabledRef, HitTestInvisibleRef, ZeroRef, OffscreenRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		const FCortexCommandResult Tree = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (!ExpectSuccess(*this, TEXT("tree for refusals"), Tree))
		{
			return true;
		}
		*DisabledRef = NodeRef(Tree, TEXT("DisabledButton"));
		*HitTestInvisibleRef = NodeRef(Tree, TEXT("InvisibleButton"));
		*ZeroRef = NodeRef(Tree, TEXT("ZeroButton"));
		*OffscreenRef = NodeRef(Tree, TEXT("OffscreenButton"));
		if (DisabledRef->IsEmpty() || HitTestInvisibleRef->IsEmpty() || ZeroRef->IsEmpty() || OffscreenRef->IsEmpty())
		{
			AddError(TEXT("Missing refs for the refusal test"));
			return true;
		}

		// Keep most of the offscreen button inside the canvas so Slate still arranges it, but put its
		// center outside the PIE viewport pixels.
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		UCanvasPanel* Canvas = Host != nullptr ? GetCanvas(*this, Host) : nullptr;
		UWidget* Offscreen = Canvas != nullptr && Canvas->GetChildrenCount() > 3 ? Canvas->GetChildAt(3) : nullptr;
		if (TestNotNull(TEXT("offscreen button widget"), Offscreen))
		{
			UCanvasPanelSlot* Slot = Cast<UCanvasPanelSlot>(Offscreen->Slot);
			if (TestNotNull(TEXT("offscreen button slot"), Slot))
			{
				const double Width = Tree.Data->GetNumberField(TEXT("viewport_width"));
				const double Height = Tree.Data->GetNumberField(TEXT("viewport_height"));
				Slot->SetPosition(FVector2D(Width - 10.0, Height - 10.0));
				Slot->SetSize(FVector2D(400.0, 400.0));
			}
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, DisabledRef, HitTestInvisibleRef, ZeroRef, OffscreenRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		auto ExpectRefusal = [this](const TCHAR* What, const FString& Ref, const TCHAR* Reason)
		{
			const FCortexCommandResult Act = RunUMG(
				TEXT("umg.act"), ActParams(TEXT("click"), Ref, /*bDryRun=*/true));
			if (ExpectSuccess(*this, What, Act))
			{
				TestTrue(FString::Printf(TEXT("%s refused"), What), Act.Data->GetBoolField(TEXT("refused")));
				TestEqual(FString::Printf(TEXT("%s reason"), What),
					Act.Data->GetStringField(TEXT("refused_reason")), FString(Reason));
			}
		};
		ExpectRefusal(TEXT("disabled button click"), *DisabledRef, TEXT("disabled"));
		ExpectRefusal(TEXT("hit-test-invisible button click"), *HitTestInvisibleRef, TEXT("not_hit_test_visible"));
		ExpectRefusal(TEXT("zero-size button click"), *ZeroRef, TEXT("zero_size"));
		ExpectRefusal(TEXT("offscreen button click"), *OffscreenRef, TEXT("offscreen"));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionDeferredClickTest,
	"Cortex.UMG.LiveInteraction.DeferredClickSequencing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionDeferredClickTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<FActTestState> State = MakeShared<FActTestState>();
	TSharedPtr<FString> HostRef = MakeShared<FString>();
	TSharedRef<FDeferredAct> Click = MakeShared<FDeferredAct>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, HostRef]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = SpawnHost(*this, *State);
		GetCanvas(*this, Host);
		const FCortexCommandResult Tree = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (!ExpectSuccess(*this, TEXT("tree for deferred click"), Tree))
		{
			State->bSkipped = true;
			return true;
		}
		const TArray<TSharedPtr<FJsonValue>>* Roots = Array(Tree, TEXT("roots"));
		if (Roots != nullptr && Roots->Num() > 0)
		{
			(*Roots)[0]->AsObject()->TryGetStringField(TEXT("ref"), *HostRef);
		}
		if (HostRef->IsEmpty())
		{
			AddError(TEXT("host ref missing"));
			State->bSkipped = true;
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, HostRef, Click]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		BeginDeferredAct(ActParams(TEXT("click"), *HostRef), Click);
		if (Click->Immediate.Data.IsValid() && Click->Immediate.Data->GetBoolField(TEXT("refused")))
		{
			AddError(FString::Printf(TEXT("deferred click refused: %s (%s)"),
				*Click->Immediate.Data->GetStringField(TEXT("refused_reason")),
				*Click->Immediate.Data->GetStringField(TEXT("refused_detail"))));
		}
		TestTrue(TEXT("click answers deferred"), Click->Immediate.bIsDeferred);
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		TestEqual(TEXT("release has not happened in the press frame"), Host != nullptr ? Host->MouseUpCount : -1, 0);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Click]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		if (!Click->bDone)
		{
			return false;
		}
		if (ExpectSuccess(*this, TEXT("deferred click"), Click->Final))
		{
			TestTrue(TEXT("deferred click handled"), Click->Final.Data->GetBoolField(TEXT("handled")));
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		TestEqual(TEXT("release arrived"), Host != nullptr ? Host->MouseUpCount : -1, 1);
		TestEqual(TEXT("press arrived once"), Host != nullptr ? Host->MouseDownCount : -1, 1);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionNestedTreeTest,
	"Cortex.UMG.LiveInteraction.NestedTreeAndEffectiveState",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionNestedTreeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<FActTestState> State = MakeShared<FActTestState>();
	TSharedPtr<FCortexCommandResult> Tree = MakeShared<FCortexCommandResult>();
	TSharedPtr<FCortexCommandResult> HiddenTree = MakeShared<FCortexCommandResult>();
	TSharedPtr<FString> DisabledRef = MakeShared<FString>();
	TSharedPtr<FString> HiddenRef = MakeShared<FString>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = SpawnHost(*this, *State);
		UCanvasPanel* Canvas = GetCanvas(*this, Host);
		UCanvasPanel* NestedPanel = AddWidget<UCanvasPanel>(
			*this, Canvas, TEXT("NestedPanel"), FVector2D(40, 40), FVector2D(400, 200));
		UButton* NestedButton = AddWidget<UButton>(
			*this, NestedPanel, TEXT("NestedButton"), FVector2D(10, 10), FVector2D(200, 60));
		UCanvasPanel* DisabledPanel = AddWidget<UCanvasPanel>(
			*this, Canvas, TEXT("DisabledPanel"), FVector2D(40, 260), FVector2D(400, 80));
		if (DisabledPanel != nullptr)
		{
			DisabledPanel->SetIsEnabled(false);
		}
		UButton* DisabledButton = AddWidget<UButton>(
			*this, DisabledPanel, TEXT("DisabledButton"), FVector2D(10, 10), FVector2D(200, 60));
		UCanvasPanel* HiddenPanel = AddWidget<UCanvasPanel>(
			*this, Canvas, TEXT("HiddenPanel"), FVector2D(40, 360), FVector2D(400, 80));
		if (HiddenPanel != nullptr)
		{
			HiddenPanel->SetVisibility(ESlateVisibility::Collapsed);
		}
		UButton* HiddenButton = AddWidget<UButton>(
			*this, HiddenPanel, TEXT("HiddenButton"), FVector2D(10, 10), FVector2D(200, 60));
		if (Host != nullptr)
		{
			for (UButton* Button : { NestedButton, DisabledButton, HiddenButton })
			{
				if (Button != nullptr)
				{
					Button->OnClicked.AddDynamic(Host, &UCortexUMGLiveInteractionHostWidget::HandleTestButtonClicked);
				}
			}
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Tree, HiddenTree, DisabledRef, HiddenRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		*Tree = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (!ExpectSuccess(*this, TEXT("nested tree"), *Tree))
		{
			State->bSkipped = true;
			return true;
		}
		const TArray<TSharedPtr<FJsonValue>>* Roots = Array(*Tree, TEXT("roots"));
		if (!TestNotNull(TEXT("nested roots"), Roots) || !TestEqual(TEXT("nested one root"), Roots->Num(), 1))
		{
			State->bSkipped = true;
			return true;
		}
		const TSharedPtr<FJsonObject> HostNode = (*Roots)[0]->AsObject();
		// Direct children only: the host's one child is its WidgetTree root, not every descendant.
		TestEqual(TEXT("host child_count is direct"), static_cast<int32>(HostNode->GetNumberField(TEXT("child_count"))), 1);
		const TArray<TSharedPtr<FJsonValue>>* HostChildren = Array(HostNode, TEXT("children"));
		if (TestNotNull(TEXT("host children"), HostChildren) && TestEqual(TEXT("host one child"), HostChildren->Num(), 1))
		{
			TestEqual(TEXT("host child is the tree root"),
				(*HostChildren)[0]->AsObject()->GetStringField(TEXT("name")), FString(TEXT("Root")));
		}

		const TSharedPtr<FJsonObject> NestedPanel = FindNode(*Tree, TEXT("NestedPanel"));
		if (TestNotNull(TEXT("nested panel node"), NestedPanel.Get()))
		{
			TestEqual(TEXT("nested panel direct child_count"),
				static_cast<int32>(NestedPanel->GetNumberField(TEXT("child_count"))), 1);
			const TArray<TSharedPtr<FJsonValue>>* NestedChildren = Array(NestedPanel, TEXT("children"));
			if (TestNotNull(TEXT("nested panel children"), NestedChildren) && TestEqual(TEXT("nested panel one child"), NestedChildren->Num(), 1))
			{
				TestEqual(TEXT("nested panel child"),
					(*NestedChildren)[0]->AsObject()->GetStringField(TEXT("name")), FString(TEXT("NestedButton")));
			}
		}

		TestEqual(TEXT("nested button appears once"), CountNodesNamed(HostNode, TEXT("NestedButton")), 1);
		TSet<FString> Refs;
		TestTrue(TEXT("tree refs are unique"), CollectTreeRefs(HostNode, Refs));
		TestEqual(TEXT("returned_widgets counts emitted nodes"),
			static_cast<int32>(Tree->Data->GetNumberField(TEXT("returned_widgets"))), CountTreeNodes(HostNode));
		TestNull(TEXT("collapsed subtree is not rendered"), FindNode(*Tree, TEXT("HiddenButton")).Get());

		const TSharedPtr<FJsonObject> DisabledButton = FindNode(*Tree, TEXT("DisabledButton"));
		if (TestNotNull(TEXT("disabled button node"), DisabledButton.Get()))
		{
			TestFalse(TEXT("disabled child reports effective enabled=false"),
				DisabledButton->GetBoolField(TEXT("enabled")));
		}

		*HiddenTree = RunUMG(TEXT("umg.get_live_tree"), []()
		{
			TSharedPtr<FJsonObject> Params = TreeParams();
			Params->SetBoolField(TEXT("include_hidden"), true);
			return Params;
		}());
		if (ExpectSuccess(*this, TEXT("include_hidden nested tree"), *HiddenTree))
		{
			const TSharedPtr<FJsonObject> HiddenButton = FindNode(*HiddenTree, TEXT("HiddenButton"));
			if (TestNotNull(TEXT("include_hidden reports hidden button"), HiddenButton.Get()))
			{
				*HiddenRef = HiddenButton->GetStringField(TEXT("ref"));
			}
			const TSharedPtr<FJsonObject> Disabled = FindNode(*HiddenTree, TEXT("DisabledButton"));
			if (TestNotNull(TEXT("include_hidden reports disabled button"), Disabled.Get()))
			{
				*DisabledRef = Disabled->GetStringField(TEXT("ref"));
			}
		}
		if (DisabledRef->IsEmpty() || HiddenRef->IsEmpty())
		{
			AddError(TEXT("Missing disabled/hidden refs"));
			State->bSkipped = true;
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, DisabledRef, HiddenRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		const int32 ClicksBefore = Host != nullptr ? Host->ButtonClickCount : -1;

		const FCortexCommandResult Disabled = RunUMG(TEXT("umg.act"), ActParams(TEXT("click"), *DisabledRef));
		if (ExpectSuccess(*this, TEXT("disabled ancestor refusal"), Disabled))
		{
			TestTrue(TEXT("disabled ancestor is refused"), Disabled.Data->GetBoolField(TEXT("refused")));
			TestEqual(TEXT("disabled ancestor reason"), Disabled.Data->GetStringField(TEXT("refused_reason")), FString(TEXT("disabled")));
			const TSharedPtr<FJsonObject> DisabledBy = SubObject(Disabled.Data, TEXT("refused_by"));
			TestEqual(TEXT("disabled ancestor names the blocker"),
				DisabledBy.IsValid() ? DisabledBy->GetStringField(TEXT("name")) : FString(), FString(TEXT("DisabledPanel")));
		}

		const FCortexCommandResult Hidden = RunUMG(TEXT("umg.act"), ActParams(TEXT("click"), *HiddenRef));
		if (ExpectSuccess(*this, TEXT("hidden ancestor refusal"), Hidden))
		{
			TestTrue(TEXT("hidden ancestor is refused"), Hidden.Data->GetBoolField(TEXT("refused")));
			TestEqual(TEXT("hidden ancestor reason"), Hidden.Data->GetStringField(TEXT("refused_reason")), FString(TEXT("hidden")));
			const TSharedPtr<FJsonObject> HiddenBy = SubObject(Hidden.Data, TEXT("refused_by"));
			TestEqual(TEXT("hidden ancestor names the blocker"),
				HiddenBy.IsValid() ? HiddenBy->GetStringField(TEXT("name")) : FString(), FString(TEXT("HiddenPanel")));
		}
		TestEqual(TEXT("refused clicks never reach a handler"), Host != nullptr ? Host->ButtonClickCount : -1, ClicksBefore);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		if (TestNotNull(TEXT("host for the hidden-root check"), Host))
		{
			Host->SetVisibility(ESlateVisibility::Collapsed);
			const FCortexCommandResult HiddenRoot = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
			Host->SetVisibility(ESlateVisibility::Visible);
			if (ExpectSuccess(*this, TEXT("tree with a hidden root"), HiddenRoot))
			{
				const TArray<TSharedPtr<FJsonValue>>* HiddenRoots = Array(HiddenRoot, TEXT("roots"));
				TestTrue(TEXT("hidden root is pruned without aborting the tree"),
					HiddenRoots != nullptr && HiddenRoots->Num() == 0);
				TestTrue(TEXT("hidden root is not reported as a bound cut"),
					HiddenRoot.Data->GetBoolField(TEXT("tree_complete")));
				const TArray<TSharedPtr<FJsonValue>>* HiddenReasons = Array(HiddenRoot, TEXT("reasons"));
				TestTrue(TEXT("hidden root has no max_nodes reason"),
					HiddenReasons == nullptr || HiddenReasons->Num() == 0);
			}
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		const FString OutPath = FPaths::Combine(
			FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()), TEXT("Cortex"), TEXT("LiveTreeTest.json"));
		TSharedPtr<FJsonObject> Params = TreeParams();
		Params->SetStringField(TEXT("out_path"), OutPath);
		const FCortexCommandResult Written = RunUMG(TEXT("umg.get_live_tree"), Params);
		if (ExpectSuccess(*this, TEXT("out_path tree"), Written))
		{
			TestEqual(TEXT("out_path is reported"), Written.Data->GetStringField(TEXT("out_path")), OutPath);
			TestTrue(TEXT("out_path reports bytes written"), Written.Data->GetNumberField(TEXT("bytes")) > 0.0);
			TestNull(TEXT("out_path response omits inline roots"), Array(Written, TEXT("roots")));
			FString Contents;
			TestTrue(TEXT("out_path file exists"), FFileHelper::LoadFileToString(Contents, *OutPath));
			TestTrue(TEXT("out_path file carries the nested button"), Contents.Contains(TEXT("NestedButton")));
			IFileManager::Get().Delete(*OutPath);
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionBusyAndDryRunTest,
	"Cortex.UMG.LiveInteraction.BusyPointerAndDryRun",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionBusyAndDryRunTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<FActTestState> State = MakeShared<FActTestState>();
	TSharedRef<FDeferredAct> Click = MakeShared<FDeferredAct>();
	TSharedPtr<FString> ButtonRef = MakeShared<FString>();
	TSharedPtr<FString> EditRef = MakeShared<FString>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = SpawnHost(*this, *State);
		UCanvasPanel* Canvas = GetCanvas(*this, Host);
		AddWidget<UButton>(*this, Canvas, TEXT("BusyButton"), FVector2D(40, 40), FVector2D(200, 60));
		AddWidget<UEditableText>(*this, Canvas, TEXT("BusyEdit"), FVector2D(40, 140), FVector2D(300, 60));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, ButtonRef, EditRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		const FCortexCommandResult Tree = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (!ExpectSuccess(*this, TEXT("busy tree"), Tree))
		{
			State->bSkipped = true;
			return true;
		}
		*ButtonRef = NodeRef(Tree, TEXT("BusyButton"));
		*EditRef = NodeRef(Tree, TEXT("BusyEdit"));
		if (ButtonRef->IsEmpty() || EditRef->IsEmpty())
		{
			AddError(TEXT("Missing refs for the busy test"));
			State->bSkipped = true;
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, ButtonRef, Click]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		BeginDeferredAct(ActParams(TEXT("click"), *ButtonRef), Click);
		TestTrue(TEXT("first pointer act is deferred"), Click->Immediate.bIsDeferred);
		const FCortexCommandResult Overlap = RunUMG(TEXT("umg.act"), ActParams(TEXT("click"), *ButtonRef));
		TestFalse(TEXT("overlapping pointer act fails"), Overlap.bSuccess);
		TestEqual(TEXT("overlapping pointer act is INVALID_OPERATION"),
			Overlap.ErrorCode, CortexErrorCodes::InvalidOperation);
		TestTrue(TEXT("overlapping pointer act explains the wait"),
			Overlap.ErrorMessage.Contains(TEXT("waiting for its release")));

		const FCortexCommandResult Escape = RunUMG(TEXT("umg.act"), ActParams(TEXT("release_held"), FString()));
		if (ExpectSuccess(*this, TEXT("release_held escape"), Escape))
		{
			TestEqual(TEXT("escape releases the held button"),
				static_cast<int32>(Escape.Data->GetNumberField(TEXT("released"))), 1);
		}
		if (TestTrue(TEXT("escape completes the interrupted act"), Click->bDone))
		{
			ExpectSuccess(*this, TEXT("interrupted click result"), Click->Final);
			TestTrue(TEXT("interrupted act is marked"),
				Click->Final.Data.IsValid() && Click->Final.Data->GetBoolField(TEXT("interrupted")));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, ButtonRef, EditRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		TSharedPtr<FJsonObject> TypeButton = ActParams(TEXT("type"), *ButtonRef, /*bDryRun=*/true);
		TypeButton->SetStringField(TEXT("text"), TEXT("No"));
		const FCortexCommandResult ButtonPreview = RunUMG(TEXT("umg.act"), TypeButton);
		if (ExpectSuccess(*this, TEXT("dry-run type on button"), ButtonPreview))
		{
			TestTrue(TEXT("dry-run type on button is refused"), ButtonPreview.Data->GetBoolField(TEXT("refused")));
			TestEqual(TEXT("dry-run type on button reason"),
				ButtonPreview.Data->GetStringField(TEXT("refused_reason")), FString(TEXT("not_text_entry")));
		}

		TSharedPtr<FJsonObject> TypeEdit = ActParams(TEXT("type"), *EditRef, /*bDryRun=*/true);
		TypeEdit->SetStringField(TEXT("text"), TEXT("Hello"));
		const FCortexCommandResult EditPreview = RunUMG(TEXT("umg.act"), TypeEdit);
		if (ExpectSuccess(*this, TEXT("dry-run type on edit"), EditPreview))
		{
			TestFalse(TEXT("dry-run type on edit is accepted"), EditPreview.Data->GetBoolField(TEXT("refused")));
			TestTrue(TEXT("dry-run flag survives"), EditPreview.Data->GetBoolField(TEXT("dry_run")));
		}
		const FCortexCommandResult AfterPreview = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (ExpectSuccess(*this, TEXT("tree after dry-run type"), AfterPreview))
		{
			const TSharedPtr<FJsonObject> Edit = FindNode(AfterPreview, TEXT("BusyEdit"));
			if (TestNotNull(TEXT("edit after dry-run"), Edit.Get()))
			{
				TestFalse(TEXT("dry-run type focuses nothing"), Edit->GetBoolField(TEXT("focused")));
				TestNotEqual(TEXT("dry-run type inserts nothing"),
					Edit->GetStringField(TEXT("text")), FString(TEXT("Hello")));
			}
		}

		const FCortexCommandResult DryRelease = RunUMG(
			TEXT("umg.act"), ActParams(TEXT("release_held"), FString(), /*bDryRun=*/true));
		if (ExpectSuccess(*this, TEXT("dry-run release_held"), DryRelease))
		{
			TestEqual(TEXT("dry-run release_held releases nothing"),
				static_cast<int32>(DryRelease.Data->GetNumberField(TEXT("released"))), 0);
			TestEqual(TEXT("dry-run release_held reports held_count"),
				static_cast<int32>(DryRelease.Data->GetNumberField(TEXT("held_count"))), 0);
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionStaleRefTest,
	"Cortex.UMG.LiveInteraction.StaleRefReturnsError",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionStaleRefTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<FActTestState> State = MakeShared<FActTestState>();
	TSharedPtr<FString> ButtonRef = MakeShared<FString>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = SpawnHost(*this, *State);
		UCanvasPanel* Canvas = GetCanvas(*this, Host);
		AddWidget<UButton>(*this, Canvas, TEXT("GoneButton"), FVector2D(100, 100), FVector2D(200, 60));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, ButtonRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		const FCortexCommandResult Tree = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (!ExpectSuccess(*this, TEXT("tree before stale ref"), Tree))
		{
			State->bSkipped = true;
			return true;
		}
		*ButtonRef = NodeRef(Tree, TEXT("GoneButton"));
		if (ButtonRef->IsEmpty())
		{
			AddError(TEXT("GoneButton ref missing"));
			State->bSkipped = true;
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		UCanvasPanel* Canvas = Host != nullptr ? GetCanvas(*this, Host) : nullptr;
		UWidget* Gone = Canvas != nullptr ? Canvas->GetChildAt(0) : nullptr;
		if (TestNotNull(TEXT("widget to remove"), Gone))
		{
			Canvas->RemoveChild(Gone);
			Gone->MarkAsGarbage();
		}
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, ButtonRef]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		const FCortexCommandResult Stale = RunUMG(
			TEXT("umg.act"), ActParams(TEXT("click"), *ButtonRef, /*bDryRun=*/true));
		TestFalse(TEXT("collected ref fails"), Stale.bSuccess);
		TestEqual(TEXT("collected ref error code"), Stale.ErrorCode, CortexErrorCodes::WidgetRefStale);
		TestTrue(TEXT("collected ref names the re-query route"),
			Stale.ErrorMessage.Contains(TEXT("get_live_tree")) || Stale.ErrorMessage.Contains(TEXT("re-query")));

		const FCortexCommandResult Unknown = RunUMG(
			TEXT("umg.act"), ActParams(TEXT("click"), TEXT("uw-does-not-exist"), /*bDryRun=*/true));
		TestEqual(TEXT("unknown ref error code"), Unknown.ErrorCode, CortexErrorCodes::WidgetRefStale);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionKeyboardNavigationTest,
	"Cortex.UMG.LiveInteraction.KeyboardNavigationAndParentKeyDown",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionKeyboardNavigationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<FActTestState> State = MakeShared<FActTestState>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = SpawnHost(*this, *State);
		UCanvasPanel* Canvas = GetCanvas(*this, Host);
		UButton* FirstButton = AddWidget<UButton>(*this, Canvas, TEXT("FirstButton"), FVector2D(100, 100), FVector2D(200, 60));
		UButton* SecondButton = AddWidget<UButton>(*this, Canvas, TEXT("SecondButton"), FVector2D(100, 200), FVector2D(200, 60));
		if (!TestNotNull(TEXT("FirstButton created"), FirstButton) || !TestNotNull(TEXT("SecondButton created"), SecondButton))
		{
			State->bSkipped = true;
			return true;
		}
		FirstButton->OnClicked.AddDynamic(Host, &UCortexUMGLiveInteractionHostWidget::HandleTestButtonClicked);
		SecondButton->OnClicked.AddDynamic(Host, &UCortexUMGLiveInteractionHostWidget::HandleSecondButtonClicked);
		Host->bHandleKeyDown = true;
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		UCanvasPanel* Canvas = Host != nullptr ? GetCanvas(*this, Host) : nullptr;
		UButton* FirstButton = Canvas != nullptr ? Cast<UButton>(Canvas->GetChildAt(0)) : nullptr;
		if (!TestNotNull(TEXT("FirstButton present"), FirstButton))
		{
			State->bSkipped = true;
			return true;
		}
		FirstButton->SetKeyboardFocus();

		FCortexCommandRouter& Router =
			FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore")).GetCommandRouter();

		TSharedPtr<FJsonObject> DownParams = MakeShared<FJsonObject>();
		DownParams->SetStringField(TEXT("key"), TEXT("Down"));
		DownParams->SetStringField(TEXT("focus"), TEXT("keep"));
		DownParams->SetNumberField(TEXT("duration_ms"), 30.0);
		const FCortexCommandResult DownResult = Router.Execute(TEXT("editor.inject_key"), DownParams);
		if (ExpectSuccess(*this, TEXT("editor.inject_key Down focus=keep"), DownResult))
		{
			const TSharedPtr<FJsonObject>* BeforeObj = nullptr;
			const TSharedPtr<FJsonObject>* AfterObj = nullptr;
			if (TestTrue(TEXT("focused_before is object"), DownResult.Data->TryGetObjectField(TEXT("focused_before"), BeforeObj)))
			{
				TestEqual(TEXT("focused_before names FirstButton"), (*BeforeObj)->GetStringField(TEXT("name")), FString(TEXT("FirstButton")));
				TestEqual(TEXT("focused_before class is Button"), (*BeforeObj)->GetStringField(TEXT("class")), FString(TEXT("Button")));
			}
			if (TestTrue(TEXT("focused_after is object"), DownResult.Data->TryGetObjectField(TEXT("focused_after"), AfterObj)))
			{
				TestEqual(TEXT("focused_after names SecondButton"), (*AfterObj)->GetStringField(TEXT("name")), FString(TEXT("SecondButton")));
				TestEqual(TEXT("focused_after class is Button"), (*AfterObj)->GetStringField(TEXT("class")), FString(TEXT("Button")));
			}
		}

		const FCortexCommandResult TreeAfterDown = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (ExpectSuccess(*this, TEXT("live tree after Down"), TreeAfterDown))
		{
			const TSharedPtr<FJsonObject> FirstNode = FindNode(TreeAfterDown, TEXT("FirstButton"));
			const TSharedPtr<FJsonObject> SecondNode = FindNode(TreeAfterDown, TEXT("SecondButton"));
			if (TestNotNull(TEXT("FirstButton in tree"), FirstNode.Get()))
			{
				TestFalse(TEXT("FirstButton is unfocused"), FirstNode->GetBoolField(TEXT("focused")));
			}
			if (TestNotNull(TEXT("SecondButton in tree"), SecondNode.Get()))
			{
				TestTrue(TEXT("SecondButton is focused"), SecondNode->GetBoolField(TEXT("focused")));
			}
		}
		return true;
	}));
	// Wait past the Down tap release (30ms), then press Enter on the focused SecondButton.
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.1f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		FCortexCommandRouter& Router =
			FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore")).GetCommandRouter();

		TSharedPtr<FJsonObject> EnterParams = MakeShared<FJsonObject>();
		EnterParams->SetStringField(TEXT("key"), TEXT("Enter"));
		EnterParams->SetStringField(TEXT("focus"), TEXT("keep"));
		EnterParams->SetNumberField(TEXT("duration_ms"), 10.0);
		const FCortexCommandResult EnterResult = Router.Execute(TEXT("editor.inject_key"), EnterParams);
		ExpectSuccess(*this, TEXT("editor.inject_key Enter focus=keep"), EnterResult);
		return true;
	}));
	// Wait past the Enter tap release so SButton::OnKeyUp fires OnClicked.
	const TSharedRef<double> EnterWaitStart = MakeShared<double>(0.0);
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State, EnterWaitStart]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		if (*EnterWaitStart == 0.0)
		{
			*EnterWaitStart = FPlatformTime::Seconds();
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		return Host == nullptr || Host->SecondButtonClickCount >= 1
			|| (FPlatformTime::Seconds() - *EnterWaitStart) > 2.0;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* Host = State->Widgets.Num() > 0
			? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
		if (!TestNotNull(TEXT("Host widget valid"), Host))
		{
			return true;
		}
		TestEqual(TEXT("FirstButton click count"), Host->ButtonClickCount, 0);
		TestEqual(TEXT("SecondButton clicked by Enter"), Host->SecondButtonClickCount, 1);

		// Unhandled key by SecondButton bubbles up to Host::NativeOnKeyDown.
		FCortexCommandRouter& Router =
			FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore")).GetCommandRouter();
		TSharedPtr<FJsonObject> KeyParams = MakeShared<FJsonObject>();
		KeyParams->SetStringField(TEXT("key"), TEXT("K"));
		KeyParams->SetStringField(TEXT("action"), TEXT("press"));
		KeyParams->SetStringField(TEXT("focus"), TEXT("keep"));
		const FCortexCommandResult KeyResult = Router.Execute(TEXT("editor.inject_key"), KeyParams);
		if (ExpectSuccess(*this, TEXT("editor.inject_key K focus=keep"), KeyResult))
		{
			TestTrue(TEXT("NativeOnKeyDown handled the bubbled key"), KeyResult.Data->GetBoolField(TEXT("press_handled")));
		}
		TestEqual(TEXT("Parent Host::NativeOnKeyDown received key"), Host->KeyDownCount, 1);
		TestEqual(TEXT("Parent Host::NativeOnKeyDown received K"), Host->LastKeyDown, FString(TEXT("K")));

		TSharedPtr<FJsonObject> ReleaseParams = MakeShared<FJsonObject>();
		ReleaseParams->SetStringField(TEXT("key"), TEXT("K"));
		ReleaseParams->SetStringField(TEXT("action"), TEXT("release"));
		ReleaseParams->SetStringField(TEXT("focus"), TEXT("keep"));
		ExpectSuccess(*this, TEXT("editor.inject_key K release focus=keep"),
			Router.Execute(TEXT("editor.inject_key"), ReleaseParams));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionCommonButtonTest,
	"Cortex.UMG.LiveInteraction.CommonButtonClick",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionCommonButtonTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;

	UClass* ButtonBaseClass = FindObject<UClass>(nullptr, TEXT("/Script/CommonUI.CommonButtonBase"));
	if (ButtonBaseClass == nullptr)
	{
		AddInfo(TEXT("Skipping CommonUI click test: CommonUI classes are not loaded (plugin disabled)"));
		return true;
	}
	UWidgetBlueprint* Blueprint = CreateLiveCommonButtonBlueprint(ButtonBaseClass);
	if (!TestNotNull(TEXT("button Blueprint"), Blueprint) || !TestNotNull(TEXT("button class"), Blueprint->GeneratedClass.Get()))
	{
		RetireLiveBlueprint(Blueprint);
		return false;
	}
	TStrongObjectPtr<UWidgetBlueprint> BlueprintHold(Blueprint);

	TSharedRef<FActTestState> State = MakeShared<FActTestState>();
	TSharedRef<TMap<FString, FString>> Refs = MakeShared<TMap<FString, FString>>();
	auto Host = [State]() -> UCortexUMGLiveInteractionHostWidget*
	{
		return State->Widgets.Num() > 0 ? Cast<UCortexUMGLiveInteractionHostWidget>(State->Widgets[0].Get()) : nullptr;
	};

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, BlueprintHold]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (State->bSkipped)
		{
			return true;
		}
		UCortexUMGLiveInteractionHostWidget* HostWidget = SpawnHost(*this, *State);
		UCanvasPanel* Canvas = GetCanvas(*this, HostWidget);
		if (Canvas == nullptr)
		{
			State->bSkipped = true;
			return true;
		}
		UClass* ButtonClass = BlueprintHold->GeneratedClass;

		UUserWidget* Button = HostWidget->WidgetTree->ConstructWidget<UUserWidget>(ButtonClass, TEXT("CommonButton"));
		UCanvasPanelSlot* ButtonSlot = Cast<UCanvasPanelSlot>(Canvas->AddChild(Button));
		ButtonSlot->SetPosition(FVector2D(100.0, 100.0));
		ButtonSlot->SetSize(FVector2D(200.0, 80.0));
		TestTrue(TEXT("bind click"), BindCommonButtonDelegate(Button, TEXT("OnButtonBaseClicked"), HostWidget,
			GET_FUNCTION_NAME_CHECKED(UCortexUMGLiveInteractionHostWidget, HandleTestCommonButtonClicked)));
		TestTrue(TEXT("bind double click"), BindCommonButtonDelegate(Button, TEXT("OnButtonBaseDoubleClicked"), HostWidget,
			GET_FUNCTION_NAME_CHECKED(UCortexUMGLiveInteractionHostWidget, HandleTestCommonButtonDoubleClicked)));

		// An entry box's entries are not part of the addressable tree; a click on the box must not reach them.
		UDynamicEntryBox* Box = AddWidget<UDynamicEntryBox>(*this, Canvas, TEXT("EntryBox"),
			FVector2D(100.0, 250.0), FVector2D(200.0, 80.0));
		UUserWidget* Entry = Box != nullptr ? Box->CreateEntry<UUserWidget>(ButtonClass) : nullptr;
		TestTrue(TEXT("bind entry click"), BindCommonButtonDelegate(Entry, TEXT("OnButtonBaseClicked"), HostWidget,
			GET_FUNCTION_NAME_CHECKED(UCortexUMGLiveInteractionHostWidget, HandleTestCommonButtonClicked)));

		UComboBoxString* Combo = AddWidget<UComboBoxString>(*this, Canvas, TEXT("Combo"),
			FVector2D(400.0, 100.0), FVector2D(200.0, 60.0));
		if (Combo != nullptr)
		{
			Combo->AddOption(TEXT("First"));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Refs]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		const FCortexCommandResult Tree = RunUMG(TEXT("umg.get_live_tree"), TreeParams());
		if (!ExpectSuccess(*this, TEXT("tree for CommonUI click"), Tree))
		{
			State->bSkipped = true;
			return true;
		}
		for (const TCHAR* Name : { TEXT("CommonButton"), TEXT("InternalRootButtonBase"), TEXT("EntryBox"), TEXT("Combo") })
		{
			const FString Ref = NodeRef(Tree, Name);
			if (Ref.IsEmpty())
			{
				AddError(FString::Printf(TEXT("ref missing for %s"), Name));
				State->bSkipped = true;
			}
			Refs->Add(Name, Ref);
		}
		return true;
	}));

	// Acts on one target and checks the public click delegates, not only the reply flags.
	auto QueueAct = [this, State, Refs, Host](const TCHAR* What, const TCHAR* Action, const TCHAR* Target,
		const int32 ExpectedClicks, const int32 ExpectedDoubleClicks)
	{
		TSharedRef<FDeferredAct> Act = MakeShared<FDeferredAct>();
		const FString ActionName(Action);
		const FString TargetName(Target);
		const FString Label(What);
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State, Refs, Act, ActionName, TargetName]()
		{
			if (!State->bSkipped)
			{
				BeginDeferredAct(ActParams(*ActionName, Refs->FindRef(TargetName)), Act);
			}
			return true;
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Host, Act, Label, ExpectedClicks, ExpectedDoubleClicks]()
		{
			if (State->bSkipped)
			{
				return true;
			}
			if (!Act->bDone)
			{
				return false;
			}
			if (ExpectSuccess(*this, *Label, Act->Final))
			{
				TestFalse(Label + TEXT(": not refused"), Act->Final.Data->GetBoolField(TEXT("refused")));
			}
			const UCortexUMGLiveInteractionHostWidget* HostWidget = Host();
			TestEqual(Label + TEXT(": clicks"), HostWidget != nullptr ? HostWidget->CommonClickCount : -1, ExpectedClicks);
			TestEqual(Label + TEXT(": double clicks"),
				HostWidget != nullptr ? HostWidget->CommonDoubleClickCount : -1, ExpectedDoubleClicks);
			return true;
		}));
	};

	QueueAct(TEXT("click on the CommonUI button"), TEXT("click"), TEXT("CommonButton"), 1, 0);
	QueueAct(TEXT("click on its internal root button"), TEXT("click"), TEXT("InternalRootButtonBase"), 2, 0);
	// As with a real mouse: down, up (click), double click, up (click).
	QueueAct(TEXT("double click on the CommonUI button"), TEXT("double_click"), TEXT("CommonButton"), 4, 1);
	QueueAct(TEXT("click on an entry box does not reach its entry"), TEXT("click"), TEXT("EntryBox"), 4, 1);
	QueueAct(TEXT("click on a combo box"), TEXT("click"), TEXT("Combo"), 4, 1);

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Refs, Host]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		// The entry box guard is only meaningful while the entry really is under the box centre.
		TSharedPtr<FJsonObject> Params = ActParams(TEXT("click"), Refs->FindRef(TEXT("EntryBox")), /*bDryRun=*/true);
		Params->SetBoolField(TEXT("include_hit_path"), true);
		const FCortexCommandResult DryRun = RunUMG(TEXT("umg.act"), Params);
		bool bEntryUnderCentre = false;
		if (const TArray<TSharedPtr<FJsonValue>>* Path = Array(DryRun.Data, TEXT("hit_path")))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Path)
			{
				FString SlateType;
				bEntryUnderCentre |= Value->AsObject()->TryGetStringField(TEXT("slate_type"), SlateType)
					&& SlateType == TEXT("SCommonButton");
			}
		}
		TestTrue(TEXT("entry is under the entry box centre"), bEntryUnderCentre);

		const UCortexUMGLiveInteractionHostWidget* HostWidget = Host();
		const UComboBoxString* Combo = HostWidget != nullptr
			? Cast<UComboBoxString>(HostWidget->WidgetTree->FindWidget(TEXT("Combo"))) : nullptr;
		TestTrue(TEXT("the combo box opened"), Combo != nullptr && Combo->IsOpen());
		FSlateApplication::Get().DismissAllMenus();
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([BlueprintHold]() mutable
	{
		UWidgetBlueprint* Retired = BlueprintHold.Get();
		BlueprintHold.Reset();
		RetireLiveBlueprint(Retired);
		return true;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionSwitcherPagesTest,
	"Cortex.UMG.LiveInteraction.VisibleOnlySkipsInactiveSwitcherPages",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionSwitcherPagesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<FActTestState> State = MakeShared<FActTestState>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		ReportSkipIfHeadless(*this, *State);
		if (State->bSkipped)
		{
			return true;
		}
		UCanvasPanel* Canvas = GetCanvas(*this, SpawnHost(*this, *State));
		UWidgetSwitcher* Switcher = AddWidget<UWidgetSwitcher>(*this, Canvas, TEXT("Pages"), FVector2D(40, 40), FVector2D(300, 100));
		if (Switcher == nullptr)
		{
			return true;
		}
		UWidgetTree* Tree = Canvas->GetTypedOuter<UWidgetTree>();
		UVerticalBox* Hidden = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("HiddenPage"));
		Hidden->AddChild(Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("HiddenPageLabel")));
		Switcher->AddChild(Hidden);
		Switcher->AddChild(Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("ShownPage")));
		Switcher->SetActiveWidgetIndex(1);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		TSharedPtr<FJsonObject> VisibleOnly = MakeFindParams();
		VisibleOnly->SetBoolField(TEXT("visible_only"), true);
		const FCortexCommandResult Visible = RunUMG(TEXT("umg.find_live"), VisibleOnly);
		if (ExpectSuccess(*this, TEXT("find_live visible_only"), Visible))
		{
			TestNotNull(TEXT("the active page is visible"), FindMatch(Visible, TEXT("ShownPage")).Get());
			TestNull(TEXT("an inactive page is not"), FindMatch(Visible, TEXT("HiddenPage")).Get());
			TestNull(TEXT("nor is anything under it"), FindMatch(Visible, TEXT("HiddenPageLabel")).Get());
		}
		const FCortexCommandResult All = RunUMG(TEXT("umg.find_live"), MakeFindParams());
		TestNotNull(TEXT("without visible_only the inactive page is listed"), FindMatch(All, TEXT("HiddenPageLabel")).Get());
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		Cleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveInteractionWidgetComponentTest,
	"Cortex.UMG.LiveInteraction.ReadsWidgetComponentScreens",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveInteractionWidgetComponentTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexLiveActTest;
	TSharedRef<TWeakObjectPtr<AActor>> ActorHold = MakeShared<TWeakObjectPtr<AActor>>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, ActorHold]()
	{
		UWorld* World = GetPlayWorld();
		AActor* Actor = World != nullptr ? World->SpawnActor<AActor>() : nullptr;
		if (!TestNotNull(TEXT("actor spawned"), Actor))
		{
			return true;
		}
		*ActorHold = Actor;
		UWidgetComponent* Component = NewObject<UWidgetComponent>(Actor, TEXT("WorldUI"));
		Component->SetWidgetSpace(EWidgetSpace::World);
		Component->SetWidgetClass(UCortexUMGLiveInteractionHostWidget::StaticClass());
		Component->RegisterComponent();
		Component->InitWidget();
		UUserWidget* Screen = Component->GetUserWidgetObject();
		UCanvasPanel* Canvas = Screen != nullptr && Screen->WidgetTree != nullptr
			? Cast<UCanvasPanel>(Screen->WidgetTree->RootWidget) : nullptr;
		UTextBlock* Label = AddWidget<UTextBlock>(*this, Canvas, TEXT("WorldLabel"), FVector2D(10, 10), FVector2D(200, 40));
		if (TestNotNull(TEXT("label added to the component screen"), Label))
		{
			Label->SetText(FText::FromString(TEXT("World prompt")));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, ActorHold]()
	{
		AActor* Actor = ActorHold->Get();
		if (Actor == nullptr)
		{
			return true;
		}
		const auto FindParams = [Actor]()
		{
			TSharedPtr<FJsonObject> Params = MakeFindParams();
			Params->SetStringField(TEXT("actor"), Actor->GetName());
			Params->SetStringField(TEXT("text"), TEXT("world prompt"));
			return Params;
		};

		TSharedPtr<FJsonObject> ViewportParams = MakeFindParams();
		ViewportParams->SetStringField(TEXT("name"), TEXT("WorldLabel"));
		const FCortexCommandResult Viewport = RunUMG(TEXT("umg.find_live"), ViewportParams);
		if (Viewport.ErrorCode != CortexErrorCodes::ViewportNotFound
			&& ExpectSuccess(*this, TEXT("viewport find_live"), Viewport))
		{
			TestEqual(TEXT("the viewport search does not see a component screen"), Viewport.Data->GetIntegerField(TEXT("total")), 0);
			FString Hint;
			TestTrue(TEXT("the empty reply names the other routes"), Viewport.Data->TryGetStringField(TEXT("hint"), Hint)
				&& Hint.Contains(TEXT("actor")) && Hint.Contains(TEXT("qa.interact_widget")));
		}

		const FCortexCommandResult Found = RunUMG(TEXT("umg.find_live"), FindParams());
		if (ExpectSuccess(*this, TEXT("find_live actor"), Found))
		{
			TestEqual(TEXT("reply names the component"), Found.Data->GetStringField(TEXT("component")), FString(TEXT("WorldUI")));
			TestEqual(TEXT("reply names the actor"), Found.Data->GetStringField(TEXT("actor")), Actor->GetName());
			const TSharedPtr<FJsonObject> Match = FindMatch(Found, TEXT("WorldLabel"));
			if (TestNotNull(TEXT("component match"), Match.Get()))
			{
				TestEqual(TEXT("component match text"), Match->GetStringField(TEXT("text")), FString(TEXT("World prompt")));
				TestFalse(TEXT("no ref: act cannot use it"), Match->HasField(TEXT("ref")));
			}
		}

		TSharedPtr<FJsonObject> TreeByActor = TreeParams();
		TreeByActor->SetStringField(TEXT("actor"), Actor->GetName());
		TreeByActor->SetStringField(TEXT("component"), TEXT("WorldUI"));
		const FCortexCommandResult Tree = RunUMG(TEXT("umg.get_live_tree"), TreeByActor);
		if (ExpectSuccess(*this, TEXT("get_live_tree actor"), Tree))
		{
			TestEqual(TEXT("one component root"), Tree.Data->GetIntegerField(TEXT("root_count")), 1);
			const TSharedPtr<FJsonObject> Node = FindNode(Tree, TEXT("WorldLabel"));
			if (TestNotNull(TEXT("component tree label"), Node.Get()))
			{
				TestFalse(TEXT("component tree nodes have no ref"), Node->HasField(TEXT("ref")));
			}
		}

		TSharedPtr<FJsonObject> Unknown = FindParams();
		Unknown->SetStringField(TEXT("component"), TEXT("Nope"));
		TestEqual(TEXT("unknown component"), RunUMG(TEXT("umg.find_live"), Unknown).ErrorCode, CortexErrorCodes::ComponentNotFound);

		TSharedPtr<FJsonObject> Orphan = MakeFindParams();
		Orphan->SetStringField(TEXT("component"), TEXT("WorldUI"));
		TestEqual(TEXT("component needs actor"), RunUMG(TEXT("umg.find_live"), Orphan).ErrorCode, CortexErrorCodes::InvalidField);

		if (UWidgetComponent* Component = Actor->FindComponentByClass<UWidgetComponent>())
		{
			Component->SetVisibility(false);
		}
		TSharedPtr<FJsonObject> Hidden = FindParams();
		Hidden->SetBoolField(TEXT("visible_only"), true);
		const FCortexCommandResult HiddenFound = RunUMG(TEXT("umg.find_live"), Hidden);
		if (ExpectSuccess(*this, TEXT("hidden component find_live"), HiddenFound))
		{
			TestEqual(TEXT("visible_only skips a hidden component"), HiddenFound.Data->GetIntegerField(TEXT("total")), 0);
		}
		Actor->Destroy();
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}
