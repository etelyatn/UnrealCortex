// umg.get_live_widgets / umg.snapshot_live_widgets / umg.diff_live_widgets: runtime readback of live UserWidget
// instances in the PIE world and label-keyed snapshot/diff of that readback. The fixtures are test-only native
// UserWidget classes (CortexUMGLiveWidgetTestTypes.h) whose widget tree is built at runtime.

#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "CortexTypes.h"
#include "CortexUMGCommandHandler.h"
#include "Operations/CortexUMGLiveWidgetOps.h"
#include "CortexUMGLiveWidgetTestTypes.h"
#include "Blueprint/UserWidget.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Slate/SceneViewport.h"
#include "Widgets/SWidget.h"
#include "Components/PanelWidget.h"
#include "Components/Border.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Blueprint/WidgetTree.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	constexpr double LiveWidgetPIEWaitSeconds = 15.0;
	const TCHAR* const LiveBaseClassName = TEXT("CortexUMGLiveWidgetTestWidget");
	const TCHAR* const LiveBoundClassName = TEXT("CortexUMGLiveBoundTextTestWidget");

	/** Widgets and snapshot labels created by one test; released before PIE ends. */
	struct FLiveWidgetTestState
	{
		TArray<TWeakObjectPtr<UUserWidget>> Widgets;
		TArray<TSharedPtr<SWidget>> SlateHolds;
		TArray<FString> Labels;
	};

	using FLiveWidgetBody = TFunction<void(FAutomationTestBase&, FLiveWidgetTestState&)>;

	FCortexCommandResult RunUMG(const TCHAR* Command, const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"), MakeShared<FCortexUMGCommandHandler>());
		return Router.Execute(Command, Params);
	}

	TSharedPtr<FJsonObject> MakeClassParams(const TCHAR* ClassName)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("widget_class"), ClassName);
		return Params;
	}

	TSharedPtr<FJsonObject> MakeLabelParams(const FString& Label)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("label"), Label);
		return Params;
	}

	FString NewLabel(const TCHAR* Stem)
	{
		return FString::Printf(TEXT("%s_%s"), Stem, *FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8));
	}

	FString SnapshotFilePath(const FString& Label)
	{
		return FPaths::Combine(
			FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()),
			TEXT("Cortex"), TEXT("WidgetSnapshots"), Label + TEXT(".json"));
	}

	UWorld* GetPlayWorld()
	{
		return GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
	}

	TSharedPtr<FJsonObject> SubObject(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Sub = nullptr;
		return (Object.IsValid() && Object->TryGetObjectField(Field, Sub) && Sub != nullptr) ? *Sub : nullptr;
	}

	int32 ArrayCount(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
		return (Object.IsValid() && Object->TryGetArrayField(Field, Array) && Array != nullptr) ? Array->Num() : -1;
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

	TSharedPtr<FJsonObject> InstanceAt(const FCortexCommandResult& Result, const int32 Index)
	{
		const TArray<TSharedPtr<FJsonValue>>* Instances = nullptr;
		if (!Result.Data.IsValid() || !Result.Data->TryGetArrayField(TEXT("instances"), Instances) || Instances == nullptr
			|| !Instances->IsValidIndex(Index))
		{
			return nullptr;
		}
		return (*Instances)[Index]->AsObject();
	}

	TSharedPtr<FJsonObject> ChildWidget(const TSharedPtr<FJsonObject>& Instance, const TCHAR* Name)
	{
		return SubObject(SubObject(Instance, TEXT("widgets")), Name);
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
			if (FPlatformTime::Seconds() - *StartTime > LiveWidgetPIEWaitSeconds)
			{
				Test->AddError(TEXT("Timed out waiting for PIE to begin play"));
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
			if (GetPlayWorld() == nullptr)
			{
				return true;
			}
			if (FPlatformTime::Seconds() - *StartTime > LiveWidgetPIEWaitSeconds)
			{
				Test->AddError(TEXT("Timed out waiting for PIE to stop"));
				return true;
			}
			return false;
		};
	}

	/**
	 * Creates a fixture widget in the PIE world. With bBuildSlate it is added to the viewport and its Slate tree is
	 * held (the UWidget side only keeps weak references to Slate widgets); without it the widget stays unbuilt.
	 */
	UUserWidget* SpawnLiveWidget(FAutomationTestBase& Test, FLiveWidgetTestState& State, UClass* WidgetClass, const bool bBuildSlate)
	{
		UWorld* World = GetPlayWorld();
		if (World == nullptr)
		{
			Test.AddError(TEXT("No PIE world to create the fixture widget in"));
			return nullptr;
		}
		UUserWidget* Widget = CreateWidget<UUserWidget>(World, TSubclassOf<UUserWidget>(WidgetClass));
		if (Widget == nullptr)
		{
			Test.AddError(TEXT("CreateWidget returned null for the fixture widget"));
			return nullptr;
		}
		State.Widgets.Add(Widget);
		if (bBuildSlate)
		{
			Widget->AddToViewport();
			State.SlateHolds.Add(Widget->TakeWidget());
		}
		return Widget;
	}

	/** Runs before PIE ends: the Slate holders reference their UserWidget, and a leaked widget keeps the PIE world alive. */
	void CleanupLiveWidgetTest(FLiveWidgetTestState& State)
	{
		for (const TWeakObjectPtr<UUserWidget>& Weak : State.Widgets)
		{
			if (UUserWidget* Widget = Weak.Get())
			{
				Widget->RemoveFromParent();
			}
		}
		State.SlateHolds.Empty();
		State.Widgets.Empty();
		for (const FString& Label : State.Labels)
		{
			IFileManager::Get().Delete(*SnapshotFilePath(Label), false, true, true);
		}
		State.Labels.Empty();
	}

	/** PIE start, the body in one frame, widget/snapshot cleanup, PIE stop. */
	void RunInPIE(FAutomationTestBase* Test, FLiveWidgetBody Body)
	{
		TSharedRef<FLiveWidgetTestState> State = MakeShared<FLiveWidgetTestState>();
		ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(Test)));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Test, State, Body]()
		{
			Body(*Test, *State);
			return true;
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
		{
			CleanupLiveWidgetTest(*State);
			return true;
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(Test)));
	}

	/** Appends a copy of the first captured instance to the snapshot file, as if one more instance had existed. */
	bool AppendCopyOfFirstSnapshotInstance(FAutomationTestBase& Test, const FString& Label)
	{
		const FString Path = SnapshotFilePath(Label);
		FString Text;
		TSharedPtr<FJsonObject> Root;
		if (!FFileHelper::LoadFileToString(Text, *Path)
			|| !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
		{
			Test.AddError(FString::Printf(TEXT("Could not read the snapshot file %s"), *Path));
			return false;
		}
		TArray<TSharedPtr<FJsonValue>> Instances = Root->GetArrayField(TEXT("instances"));
		if (Instances.IsEmpty())
		{
			Test.AddError(TEXT("The snapshot file holds no instance to copy"));
			return false;
		}
		TSharedPtr<FJsonObject> Copy = MakeShared<FJsonObject>();
		for (const auto& Pair : Instances[0]->AsObject()->Values)
		{
			Copy->SetField(CortexEngineCompat::JsonKeyToString(Pair.Key), Pair.Value);
		}
		Copy->SetNumberField(TEXT("index"), Instances.Num());
		Copy->SetStringField(TEXT("name"), TEXT("RemovedInstance"));
		Instances.Add(MakeShared<FJsonValueObject>(Copy));
		Root->SetArrayField(TEXT("instances"), Instances);

		FString Output;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Output);
		FJsonSerializer::Serialize(Root.ToSharedRef(), Writer);
		if (!FFileHelper::SaveStringToFile(Output, *Path))
		{
			Test.AddError(FString::Printf(TEXT("Could not rewrite the snapshot file %s"), *Path));
			return false;
		}
		return true;
	}

	TSharedPtr<FJsonObject> MakeSnapshotParams(const FString& Label, const TCHAR* ClassName)
	{
		TSharedPtr<FJsonObject> Params = MakeClassParams(ClassName);
		Params->SetStringField(TEXT("label"), Label);
		return Params;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsGeometryTest,
	"Cortex.UMG.LiveWidgets.Geometry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** #305 item 3: live widgets report their Slate geometry in screen and PIE viewport coordinates. */
bool FCortexUMGLiveWidgetsGeometryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	TSharedRef<FLiveWidgetTestState> State = MakeShared<FLiveWidgetTestState>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (SpawnLiveWidget(*this, *State, UCortexUMGLiveWidgetTestWidget::StaticClass(), true) == nullptr)
		{
			return true;
		}
		SpawnLiveWidget(*this, *State, UCortexUMGLiveWidgetTestWidget::StaticClass(), false);
		return true;
	}));
	// Slate lays the added widget out on the next ticks; read after layout, not on the creation frame.
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.1f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		const FCortexCommandResult Result = RunUMG(TEXT("umg.get_live_widgets"), MakeClassParams(LiveBaseClassName));
		if (!ExpectSuccess(*this, TEXT("get_live_widgets"), Result))
		{
			return true;
		}
		if (!TestEqual(TEXT("two instances"), static_cast<int32>(Result.Data->GetNumberField(TEXT("count"))), 2))
		{
			return true;
		}

		const TArray<TSharedPtr<FJsonValue>>* Instances = nullptr;
		TestTrue(TEXT("instances array"), Result.Data->TryGetArrayField(TEXT("instances"), Instances) && Instances != nullptr);
		TSharedPtr<FJsonObject> InViewport;
		TSharedPtr<FJsonObject> Unbuilt;
		if (Instances != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Instances)
			{
				const TSharedPtr<FJsonObject> Instance = Value->AsObject();
				if (Instance.IsValid() && Instance->GetBoolField(TEXT("in_viewport")))
				{
					InViewport = Instance;
				}
				else if (Instance.IsValid())
				{
					Unbuilt = Instance;
				}
			}
		}
		TestTrue(TEXT("the viewport instance is present"), InViewport.IsValid());
		TestTrue(TEXT("the unbuilt instance is present"), Unbuilt.IsValid());

		UWorld* World = GetPlayWorld();
		FSceneViewport* SceneViewport = World && World->GetGameViewport() ? World->GetGameViewport()->GetGameViewport() : nullptr;
		const FIntPoint ViewportSize = SceneViewport ? SceneViewport->GetSizeXY() : FIntPoint::ZeroValue;
		const bool bRenderedViewport = ViewportSize.X > 0 && ViewportSize.Y > 0;

		const TSharedPtr<FJsonObject> InstanceGeometry = SubObject(InViewport, TEXT("geometry"));
		if (TestNotNull(TEXT("the viewport instance has geometry"), InstanceGeometry.Get()))
		{
			TestTrue(TEXT("the viewport instance has a Slate widget"), InstanceGeometry->GetBoolField(TEXT("slate_built")));
			TestTrue(TEXT("viewport_position is present"), InstanceGeometry->HasField(TEXT("viewport_position")));
			FVector2D LocalSize = FVector2D::ZeroVector;
			FVector2D AbsoluteSize = FVector2D::ZeroVector;
			FVector2D AbsolutePosition = FVector2D::ZeroVector;
			TestTrue(TEXT("local_size is a point"), ReadPoint(InstanceGeometry, TEXT("local_size"), LocalSize));
			TestTrue(TEXT("absolute_size is a point"), ReadPoint(InstanceGeometry, TEXT("absolute_size"), AbsoluteSize));
			TestTrue(TEXT("absolute_position is a point"), ReadPoint(InstanceGeometry, TEXT("absolute_position"), AbsolutePosition));

			if (bRenderedViewport)
			{
				TestTrue(TEXT("the instance has a nonzero local width"), LocalSize.X > 0.0);
				TestTrue(TEXT("the instance has a nonzero local height"), LocalSize.Y > 0.0);
				TestTrue(TEXT("the instance has a nonzero absolute width"), AbsoluteSize.X > 0.0);
				TestTrue(TEXT("the instance has a nonzero absolute height"), AbsoluteSize.Y > 0.0);
				FVector2D ViewportPosition = FVector2D::ZeroVector;
				if (TestTrue(TEXT("viewport_position is a point"), ReadPoint(InstanceGeometry, TEXT("viewport_position"), ViewportPosition)))
				{
					TestTrue(TEXT("the viewport position is inside the viewport"),
						ViewportPosition.X >= 0.0 && ViewportPosition.Y >= 0.0
						&& ViewportPosition.X <= ViewportSize.X && ViewportPosition.Y <= ViewportSize.Y);
				}
			}
			else
			{
				AddInfo(TEXT("NullRHI/headless PIE: the scene viewport has no size, skipping nonzero geometry assertions"));
			}
		}

		const TSharedPtr<FJsonObject> Title = ChildWidget(InViewport, TEXT("Title"));
		const TSharedPtr<FJsonObject> TitleGeometry = SubObject(Title, TEXT("geometry"));
		if (TestNotNull(TEXT("the Title child has geometry"), TitleGeometry.Get()))
		{
			TestTrue(TEXT("the Title child has a Slate widget"), TitleGeometry->GetBoolField(TEXT("slate_built")));
			FVector2D TitleSize = FVector2D::ZeroVector;
			TestTrue(TEXT("the Title child has a local size"), ReadPoint(TitleGeometry, TEXT("local_size"), TitleSize));
			if (bRenderedViewport)
			{
				TestTrue(TEXT("the Title child is wider than zero"), TitleSize.X > 0.0);
				TestTrue(TEXT("the Title child is taller than zero"), TitleSize.Y > 0.0);
			}
		}

		const TSharedPtr<FJsonObject> UnbuiltGeometry = SubObject(Unbuilt, TEXT("geometry"));
		if (TestNotNull(TEXT("the unbuilt instance still reports geometry"), UnbuiltGeometry.Get()))
		{
			TestFalse(TEXT("the unbuilt instance has no Slate widget"), UnbuiltGeometry->GetBoolField(TEXT("slate_built")));
			const TSharedPtr<FJsonValue> UnbuiltViewportPosition = UnbuiltGeometry->TryGetField(TEXT("viewport_position"));
			TestTrue(TEXT("the unbuilt instance has a null viewport position"),
				UnbuiltViewportPosition.IsValid() && UnbuiltViewportPosition->IsNull());
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		CleanupLiveWidgetTest(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsRequiresPIETest,
	"Cortex.UMG.LiveWidgets.RequiresPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsRequiresPIETest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (GetPlayWorld() != nullptr)
	{
		AddInfo(TEXT("PIE is already active in this editor session; the not-in-PIE contract cannot be observed"));
		return true;
	}

	const FCortexCommandResult Get = RunUMG(TEXT("umg.get_live_widgets"), MakeClassParams(LiveBaseClassName));
	TestFalse(TEXT("get_live_widgets outside PIE must fail"), Get.bSuccess);
	TestEqual(TEXT("get_live_widgets outside PIE error code"), Get.ErrorCode, CortexErrorCodes::PIENotActive);

	const FString Label = NewLabel(TEXT("cortex_requires_pie"));
	const FCortexCommandResult Snapshot = RunUMG(TEXT("umg.snapshot_live_widgets"), MakeSnapshotParams(Label, LiveBaseClassName));
	TestFalse(TEXT("snapshot_live_widgets outside PIE must fail"), Snapshot.bSuccess);
	TestEqual(TEXT("snapshot_live_widgets outside PIE error code"), Snapshot.ErrorCode, CortexErrorCodes::PIENotActive);
	TestFalse(TEXT("a refused snapshot must not leave a file"), IFileManager::Get().FileExists(*SnapshotFilePath(Label)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsReadsNamedChildrenTest,
	"Cortex.UMG.LiveWidgets.ReadsNamedChildren",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsReadsNamedChildrenTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RunInPIE(this, [](FAutomationTestBase& Test, FLiveWidgetTestState& State)
	{
		if (SpawnLiveWidget(Test, State, UCortexUMGLiveWidgetTestWidget::StaticClass(), true) == nullptr)
		{
			return;
		}

		TSharedPtr<FJsonObject> Params = MakeClassParams(LiveBaseClassName);
		Params->SetArrayField(TEXT("widgets"), {
			MakeShared<FJsonValueString>(TEXT("Title")),
			MakeShared<FJsonValueString>(TEXT("Icon")),
			MakeShared<FJsonValueString>(TEXT("NoSuchWidget"))});
		const FCortexCommandResult Result = RunUMG(TEXT("umg.get_live_widgets"), Params);
		if (!ExpectSuccess(Test, TEXT("get_live_widgets"), Result))
		{
			return;
		}
		Test.TestEqual(TEXT("one live instance"), static_cast<int32>(Result.Data->GetNumberField(TEXT("count"))), 1);
		Test.TestFalse(TEXT("not truncated"), Result.Data->GetBoolField(TEXT("truncated")));

		const TSharedPtr<FJsonObject> Instance = InstanceAt(Result, 0);
		if (!Test.TestTrue(TEXT("instance 0 present"), Instance.IsValid()))
		{
			return;
		}
		Test.TestEqual(TEXT("instance index"), static_cast<int32>(Instance->GetNumberField(TEXT("index"))), 0);
		Test.TestEqual(TEXT("instance class"), Instance->GetStringField(TEXT("class")), FString(LiveBaseClassName));

		const TSharedPtr<FJsonObject> Title = ChildWidget(Instance, TEXT("Title"));
		if (Test.TestTrue(TEXT("Title is read although bIsVariable is false"), Title.IsValid()))
		{
			Test.TestEqual(TEXT("Title text"), Title->GetStringField(TEXT("text")), FString(TEXT("Hello")));
			Test.TestEqual(TEXT("Title text source once the Slate widget exists"), Title->GetStringField(TEXT("text_source")), FString(TEXT("slate")));
			Test.TestTrue(TEXT("Title reports a visibility"), !Title->GetStringField(TEXT("visibility")).IsEmpty());
			Test.TestTrue(TEXT("Title reports is_enabled"), Title->HasField(TEXT("is_enabled")));
			Test.TestTrue(TEXT("Title reports render_opacity"), Title->HasField(TEXT("render_opacity")));
			Test.TestTrue(TEXT("Title style has a font size"), SubObject(Title, TEXT("style")).IsValid()
				&& SubObject(Title, TEXT("style"))->HasField(TEXT("size")));
		}

		const TSharedPtr<FJsonObject> Icon = ChildWidget(Instance, TEXT("Icon"));
		if (Test.TestTrue(TEXT("Icon is read"), Icon.IsValid()))
		{
			const TSharedPtr<FJsonObject> IconStyle = SubObject(Icon, TEXT("style"));
			Test.TestTrue(TEXT("Icon style carries brush_resource"), IconStyle.IsValid() && IconStyle->HasField(TEXT("brush_resource")));
			Test.TestFalse(TEXT("an image has no text"), Icon->HasField(TEXT("text")));
		}

		const TSharedPtr<FJsonObject> Properties = SubObject(Instance, TEXT("properties"));
		if (Test.TestTrue(TEXT("properties present"), Properties.IsValid()))
		{
			Test.TestEqual(TEXT("properties.Score"), static_cast<int32>(Properties->GetNumberField(TEXT("Score"))), 42);
			Test.TestFalse(TEXT("widget references are omitted from properties"), Properties->HasField(TEXT("TitleRef")));
		}

		Test.TestEqual(TEXT("the unknown name is listed once in missing"), ArrayCount(Instance, TEXT("missing")), 1);
		const TArray<TSharedPtr<FJsonValue>>* Missing = nullptr;
		if (Instance->TryGetArrayField(TEXT("missing"), Missing) && Missing != nullptr && Missing->Num() == 1)
		{
			Test.TestEqual(TEXT("missing entry"), (*Missing)[0]->AsString(), FString(TEXT("NoSuchWidget")));
		}
		Test.TestFalse(TEXT("a missing child is not in widgets"), ChildWidget(Instance, TEXT("NoSuchWidget")).IsValid());

		// Default selection: every named widget in the instance tree.
		const FCortexCommandResult All = RunUMG(TEXT("umg.get_live_widgets"), MakeClassParams(LiveBaseClassName));
		if (ExpectSuccess(Test, TEXT("get_live_widgets without widgets"), All))
		{
			const TSharedPtr<FJsonObject> AllInstance = InstanceAt(All, 0);
			Test.TestTrue(TEXT("default reads Root"), ChildWidget(AllInstance, TEXT("Root")).IsValid());
			Test.TestTrue(TEXT("default reads Title"), ChildWidget(AllInstance, TEXT("Title")).IsValid());
			Test.TestTrue(TEXT("default reads Icon"), ChildWidget(AllInstance, TEXT("Icon")).IsValid());
			Test.TestEqual(TEXT("default has nothing missing"), ArrayCount(AllInstance, TEXT("missing")), 0);
		}

		TSharedPtr<FJsonObject> NoProperties = MakeClassParams(LiveBaseClassName);
		NoProperties->SetBoolField(TEXT("include_properties"), false);
		const FCortexCommandResult Bare = RunUMG(TEXT("umg.get_live_widgets"), NoProperties);
		if (ExpectSuccess(Test, TEXT("get_live_widgets without properties"), Bare))
		{
			Test.TestFalse(TEXT("include_properties=false drops properties"), InstanceAt(Bare, 0)->HasField(TEXT("properties")));
		}
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsNoInstancesIsEmptyTest,
	"Cortex.UMG.LiveWidgets.NoInstancesIsEmpty",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsNoInstancesIsEmptyTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RunInPIE(this, [](FAutomationTestBase& Test, FLiveWidgetTestState& State)
	{
		(void)State;
		const FCortexCommandResult Result = RunUMG(TEXT("umg.get_live_widgets"), MakeClassParams(LiveBaseClassName));
		if (!ExpectSuccess(Test, TEXT("get_live_widgets with no instances"), Result))
		{
			return;
		}
		Test.TestEqual(TEXT("count is 0"), static_cast<int32>(Result.Data->GetNumberField(TEXT("count"))), 0);
		Test.TestEqual(TEXT("instances is empty"), ArrayCount(Result.Data, TEXT("instances")), 0);
		Test.TestFalse(TEXT("not truncated"), Result.Data->GetBoolField(TEXT("truncated")));
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsSnapshotThenDiffIdenticalTest,
	"Cortex.UMG.LiveWidgets.SnapshotThenDiffIdentical",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsSnapshotThenDiffIdenticalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RunInPIE(this, [](FAutomationTestBase& Test, FLiveWidgetTestState& State)
	{
		if (SpawnLiveWidget(Test, State, UCortexUMGLiveWidgetTestWidget::StaticClass(), true) == nullptr)
		{
			return;
		}
		const FString Label = NewLabel(TEXT("cortex_identical"));
		State.Labels.Add(Label);

		const FCortexCommandResult Snapshot = RunUMG(TEXT("umg.snapshot_live_widgets"), MakeSnapshotParams(Label, LiveBaseClassName));
		if (!ExpectSuccess(Test, TEXT("snapshot_live_widgets"), Snapshot))
		{
			return;
		}
		Test.TestEqual(TEXT("snapshot label"), Snapshot.Data->GetStringField(TEXT("label")), Label);
		Test.TestEqual(TEXT("snapshot instance_count"), static_cast<int32>(Snapshot.Data->GetNumberField(TEXT("instance_count"))), 1);
		Test.TestFalse(TEXT("snapshot not truncated"), Snapshot.Data->GetBoolField(TEXT("truncated")));
		const int32 EntryCount = static_cast<int32>(Snapshot.Data->GetNumberField(TEXT("entry_count")));
		Test.TestTrue(TEXT("snapshot captured entries"), EntryCount > 0);
		Test.TestTrue(TEXT("snapshot file exists under Saved/Cortex/WidgetSnapshots"), IFileManager::Get().FileExists(*SnapshotFilePath(Label)));

		FString SnapshotText;
		TSharedPtr<FJsonObject> SnapshotRoot;
		const bool bSnapshotRead = FFileHelper::LoadFileToString(SnapshotText, *SnapshotFilePath(Label))
			&& FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(SnapshotText), SnapshotRoot) && SnapshotRoot.IsValid();
		if (Test.TestTrue(TEXT("snapshot file is readable JSON"), bSnapshotRead))
		{
			Test.TestEqual(TEXT("snapshot format_version is 2"), static_cast<int32>(SnapshotRoot->GetNumberField(TEXT("format_version"))), 2);
		}

		// diff takes only the label: the selectors come from the snapshot file.
		const FCortexCommandResult Diff = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
		if (!ExpectSuccess(Test, TEXT("diff_live_widgets"), Diff))
		{
			return;
		}
		const int32 Total = static_cast<int32>(Diff.Data->GetNumberField(TEXT("total_entries")));
		Test.TestTrue(TEXT("diff compared entries"), Total > 0);
		Test.TestEqual(TEXT("diff compared exactly the captured entries"), Total, EntryCount);
		Test.TestEqual(TEXT("diff summary"), Diff.Data->GetStringField(TEXT("summary")), FString::Printf(TEXT("0 of %d entries differ"), Total));
		Test.TestEqual(TEXT("no differing entries"), static_cast<int32>(Diff.Data->GetNumberField(TEXT("differing_entries"))), 0);
		Test.TestTrue(TEXT("identical"), Diff.Data->GetBoolField(TEXT("identical")));
		Test.TestTrue(TEXT("complete"), Diff.Data->GetBoolField(TEXT("complete")));
		Test.TestEqual(TEXT("no differences listed"), ArrayCount(Diff.Data, TEXT("differences")), 0);
		Test.TestEqual(TEXT("nothing added"), ArrayCount(Diff.Data, TEXT("added_instances")), 0);
		Test.TestEqual(TEXT("nothing removed"), ArrayCount(Diff.Data, TEXT("removed_instances")), 0);
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsDiffReportsChangedTextTest,
	"Cortex.UMG.LiveWidgets.DiffReportsChangedText",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsDiffReportsChangedTextTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RunInPIE(this, [](FAutomationTestBase& Test, FLiveWidgetTestState& State)
	{
		UCortexUMGLiveWidgetTestWidget* Widget = Cast<UCortexUMGLiveWidgetTestWidget>(
			SpawnLiveWidget(Test, State, UCortexUMGLiveWidgetTestWidget::StaticClass(), true));
		if (Widget == nullptr || Widget->TitleRef == nullptr)
		{
			Test.AddError(TEXT("Fixture widget or its Title is missing"));
			return;
		}
		const FString Label = NewLabel(TEXT("cortex_changed_text"));
		State.Labels.Add(Label);

		if (!ExpectSuccess(Test, TEXT("snapshot_live_widgets"),
				RunUMG(TEXT("umg.snapshot_live_widgets"), MakeSnapshotParams(Label, LiveBaseClassName))))
		{
			return;
		}

		Widget->TitleRef->SetText(FText::FromString(TEXT("Bye")));

		const FCortexCommandResult Diff = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
		if (!ExpectSuccess(Test, TEXT("diff_live_widgets"), Diff))
		{
			return;
		}
		Test.TestEqual(TEXT("exactly one differing entry"), static_cast<int32>(Diff.Data->GetNumberField(TEXT("differing_entries"))), 1);
		Test.TestFalse(TEXT("a changed readback is not identical"), Diff.Data->GetBoolField(TEXT("identical")));
		Test.TestTrue(TEXT("both readbacks are complete"), Diff.Data->GetBoolField(TEXT("complete")));

		const TArray<TSharedPtr<FJsonValue>>* Differences = nullptr;
		if (Test.TestTrue(TEXT("differences array"), Diff.Data->TryGetArrayField(TEXT("differences"), Differences) && Differences != nullptr)
			&& Test.TestEqual(TEXT("one difference listed"), Differences->Num(), 1))
		{
			const TSharedPtr<FJsonObject> Difference = (*Differences)[0]->AsObject();
			Test.TestEqual(TEXT("difference key"), Difference->GetStringField(TEXT("key")), FString(TEXT("[0].widgets.Title.text")));
			Test.TestEqual(TEXT("difference before"), Difference->GetStringField(TEXT("before")), FString(TEXT("Hello")));
			Test.TestEqual(TEXT("difference after"), Difference->GetStringField(TEXT("after")), FString(TEXT("Bye")));
		}
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsMaterialBrushParametersTest,
	"Cortex.UMG.LiveWidgets.MaterialBrushParameters",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** #294: a brush resource that is a material instance reports its overridden scalar and vector parameters. */
bool FCortexUMGLiveWidgetsMaterialBrushParametersTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RunInPIE(this, [](FAutomationTestBase& Test, FLiveWidgetTestState& State)
	{
		UUserWidget* Widget = SpawnLiveWidget(Test, State, UCortexUMGLiveMaterialTestWidget::StaticClass(), true);
		if (Widget == nullptr || Widget->WidgetTree == nullptr)
		{
			Test.AddError(TEXT("Fixture widget or its widget tree is missing"));
			return;
		}
		UImage* Icon = Cast<UImage>(Widget->WidgetTree->FindWidget(TEXT("Icon")));
		UBorder* Bar = Cast<UBorder>(Widget->WidgetTree->FindWidget(TEXT("Bar")));
		if (!Test.TestTrue(TEXT("fixture Icon is present"), Icon != nullptr)
			|| !Test.TestTrue(TEXT("fixture Bar is present"), Bar != nullptr))
		{
			return;
		}

		const TCHAR* MaterialPackage = TEXT("/Game/Materials/MI_PulsatingBlue");
		if (!Test.TestTrue(TEXT("material fixture package exists"), FPackageName::DoesPackageExist(MaterialPackage)))
		{
			return;
		}
		UMaterialInterface* BaseMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/MI_PulsatingBlue.MI_PulsatingBlue"));
		if (!Test.TestTrue(TEXT("material fixture loads"), BaseMaterial != nullptr))
		{
			return;
		}

		UMaterialInstanceDynamic* IconMaterial = UMaterialInstanceDynamic::Create(BaseMaterial, Widget);
		UMaterialInstanceDynamic* BarMaterial = UMaterialInstanceDynamic::Create(BaseMaterial, Widget);
		if (!Test.TestTrue(TEXT("Icon material instance"), IconMaterial != nullptr)
			|| !Test.TestTrue(TEXT("Bar material instance"), BarMaterial != nullptr))
		{
			return;
		}
		IconMaterial->SetScalarParameterValue(TEXT("Progress"), 0.42f);
		IconMaterial->SetVectorParameterValue(TEXT("Tint"), FLinearColor(1.0f, 0.5f, 0.25f, 1.0f));
		BarMaterial->SetScalarParameterValue(TEXT("Progress"), 0.25f);
		Icon->SetBrushResourceObject(IconMaterial);
		FSlateBrush BarBrush;
		BarBrush.SetResourceObject(BarMaterial);
		Bar->SetBrush(BarBrush);

		TSharedPtr<FJsonObject> GetParams = MakeClassParams(TEXT("CortexUMGLiveMaterialTestWidget"));
		GetParams->SetArrayField(TEXT("widgets"), {
			MakeShared<FJsonValueString>(TEXT("Icon")),
			MakeShared<FJsonValueString>(TEXT("Bar"))});
		const FCortexCommandResult Get = RunUMG(TEXT("umg.get_live_widgets"), GetParams);
		if (!ExpectSuccess(Test, TEXT("get_live_widgets with material brushes"), Get))
		{
			return;
		}
		const TSharedPtr<FJsonObject> Instance = InstanceAt(Get, 0);
		if (!Test.TestTrue(TEXT("instance 0 present"), Instance.IsValid()))
		{
			return;
		}

		const TSharedPtr<FJsonObject> IconStyle = SubObject(ChildWidget(Instance, TEXT("Icon")), TEXT("style"));
		const TSharedPtr<FJsonObject> BarStyle = SubObject(ChildWidget(Instance, TEXT("Bar")), TEXT("style"));
		if (!Test.TestTrue(TEXT("Icon style present"), IconStyle.IsValid())
			|| !Test.TestTrue(TEXT("Bar style present"), BarStyle.IsValid()))
		{
			return;
		}
		Test.TestEqual(TEXT("Icon brush_resource is the material instance"), IconStyle->GetStringField(TEXT("brush_resource")), IconMaterial->GetPathName());
		Test.TestEqual(TEXT("Bar brush_resource is the material instance"), BarStyle->GetStringField(TEXT("brush_resource")), BarMaterial->GetPathName());

		const TSharedPtr<FJsonObject> IconParameters = SubObject(IconStyle, TEXT("brush_parameters"));
		const TSharedPtr<FJsonObject> BarParameters = SubObject(BarStyle, TEXT("brush_parameters"));
		if (!Test.TestTrue(TEXT("Icon brush_parameters present"), IconParameters.IsValid())
			|| !Test.TestTrue(TEXT("Bar brush_parameters present"), BarParameters.IsValid()))
		{
			return;
		}

		const TSharedPtr<FJsonObject> IconScalar = SubObject(IconParameters, TEXT("scalar"));
		double IconProgress = 0.0;
		if (Test.TestTrue(TEXT("Icon scalar parameters present"), IconScalar.IsValid())
			&& Test.TestTrue(TEXT("Icon Progress reported"), IconScalar->TryGetNumberField(TEXT("Progress"), IconProgress)))
		{
			Test.TestEqual(TEXT("Icon Progress value"), static_cast<float>(IconProgress), 0.42f);
		}
		const TSharedPtr<FJsonObject> BarScalar = SubObject(BarParameters, TEXT("scalar"));
		double BarProgress = 0.0;
		if (Test.TestTrue(TEXT("Bar scalar parameters present"), BarScalar.IsValid())
			&& Test.TestTrue(TEXT("Bar Progress reported"), BarScalar->TryGetNumberField(TEXT("Progress"), BarProgress)))
		{
			Test.TestEqual(TEXT("Bar Progress value"), static_cast<float>(BarProgress), 0.25f);
		}

		const TSharedPtr<FJsonObject> IconTint = SubObject(SubObject(IconParameters, TEXT("vector")), TEXT("Tint"));
		if (Test.TestTrue(TEXT("Icon vector parameter Tint reported"), IconTint.IsValid()))
		{
			Test.TestEqual(TEXT("Icon Tint r"), static_cast<float>(IconTint->GetNumberField(TEXT("r"))), 1.0f);
			Test.TestEqual(TEXT("Icon Tint g"), static_cast<float>(IconTint->GetNumberField(TEXT("g"))), 0.5f);
			Test.TestEqual(TEXT("Icon Tint b"), static_cast<float>(IconTint->GetNumberField(TEXT("b"))), 0.25f);
			Test.TestEqual(TEXT("Icon Tint a"), static_cast<float>(IconTint->GetNumberField(TEXT("a"))), 1.0f);
		}

		// The snapshot/diff pair must see the parameter change without any Python-side comparison.
		const FString Label = NewLabel(TEXT("cortex_material_parameters"));
		State.Labels.Add(Label);
		TSharedPtr<FJsonObject> SnapshotParams = MakeSnapshotParams(Label, TEXT("CortexUMGLiveMaterialTestWidget"));
		SnapshotParams->SetArrayField(TEXT("widgets"), {
			MakeShared<FJsonValueString>(TEXT("Icon")),
			MakeShared<FJsonValueString>(TEXT("Bar"))});
		if (!ExpectSuccess(Test, TEXT("snapshot_live_widgets with material brushes"),
			RunUMG(TEXT("umg.snapshot_live_widgets"), SnapshotParams)))
		{
			return;
		}

		IconMaterial->SetScalarParameterValue(TEXT("Progress"), 0.75f);

		const FCortexCommandResult Diff = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
		if (!ExpectSuccess(Test, TEXT("diff_live_widgets with material brushes"), Diff))
		{
			return;
		}
		Test.TestEqual(TEXT("exactly one differing entry"), static_cast<int32>(Diff.Data->GetNumberField(TEXT("differing_entries"))), 1);
		Test.TestFalse(TEXT("a changed material parameter is not identical"), Diff.Data->GetBoolField(TEXT("identical")));
		Test.TestTrue(TEXT("both readbacks are complete"), Diff.Data->GetBoolField(TEXT("complete")));

		const TArray<TSharedPtr<FJsonValue>>* Differences = nullptr;
		if (Test.TestTrue(TEXT("differences array"), Diff.Data->TryGetArrayField(TEXT("differences"), Differences) && Differences != nullptr)
			&& Test.TestEqual(TEXT("one difference listed"), Differences->Num(), 1))
		{
			const TSharedPtr<FJsonObject> Difference = (*Differences)[0]->AsObject();
			Test.TestEqual(TEXT("difference key"), Difference->GetStringField(TEXT("key")),
				FString(TEXT("[0].widgets.Icon.style.brush_parameters.scalar.Progress")));
			double Before = 0.0;
			double After = 0.0;
			if (Test.TestTrue(TEXT("difference carries the old scalar"), Difference->TryGetNumberField(TEXT("before"), Before))
				&& Test.TestTrue(TEXT("difference carries the new scalar"), Difference->TryGetNumberField(TEXT("after"), After)))
			{
				Test.TestEqual(TEXT("difference before"), static_cast<float>(Before), 0.42f);
				Test.TestEqual(TEXT("difference after"), static_cast<float>(After), 0.75f);
			}
		}
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsRejectsBadLabelTest,
	"Cortex.UMG.LiveWidgets.RejectsBadLabel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsRejectsBadLabelTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TArray<FString> BadLabels = {
		TEXT("../x"), TEXT(""), TEXT("a/b"), TEXT("a\\b"), TEXT("."), TEXT(".."), TEXT("has space"),
		FString::ChrN(65, TEXT('a'))};
	for (const FString& Label : BadLabels)
	{
		const FCortexCommandResult Snapshot = RunUMG(TEXT("umg.snapshot_live_widgets"), MakeSnapshotParams(Label, LiveBaseClassName));
		TestFalse(FString::Printf(TEXT("snapshot label '%s' must be refused"), *Label), Snapshot.bSuccess);
		TestEqual(FString::Printf(TEXT("snapshot label '%s' error code"), *Label), Snapshot.ErrorCode, CortexErrorCodes::InvalidField);

		const FCortexCommandResult Diff = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
		TestFalse(FString::Printf(TEXT("diff label '%s' must be refused"), *Label), Diff.bSuccess);
		TestEqual(FString::Printf(TEXT("diff label '%s' error code"), *Label), Diff.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Every allowed character, at the maximum length, passes label validation (the snapshot is then simply absent).
	const FString GoodLabel = FString::ChrN(60, TEXT('a')) + TEXT("_.-9");
	const FCortexCommandResult Good = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(GoodLabel));
	TestFalse(TEXT("an absent snapshot cannot be diffed"), Good.bSuccess);
	TestEqual(TEXT("a well-formed label reaches the file lookup"), Good.ErrorCode, CortexErrorCodes::FileNotFound);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsDiffMissingSnapshotTest,
	"Cortex.UMG.LiveWidgets.DiffMissingSnapshot",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsDiffMissingSnapshotTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Label = NewLabel(TEXT("cortex_never_written"));
	const FCortexCommandResult Diff = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
	TestFalse(TEXT("diff of an absent snapshot must fail"), Diff.bSuccess);
	TestEqual(TEXT("absent snapshot error code"), Diff.ErrorCode, CortexErrorCodes::FileNotFound);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsBoundTextReportsSlateSourceTest,
	"Cortex.UMG.LiveWidgets.BoundTextReportsSlateSource",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsBoundTextReportsSlateSourceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RunInPIE(this, [](FAutomationTestBase& Test, FLiveWidgetTestState& State)
	{
		// Created first (lower FName number): its Slate tree exists, so the delegate-bound value is effective.
		const UUserWidget* Built = SpawnLiveWidget(Test, State, UCortexUMGLiveBoundTextTestWidget::StaticClass(), true);
		// Created second and never built: no Slate widget, so only the stored property value is available.
		const UUserWidget* Unbuilt = SpawnLiveWidget(Test, State, UCortexUMGLiveBoundTextTestWidget::StaticClass(), false);
		if (Built == nullptr || Unbuilt == nullptr)
		{
			return;
		}

		TSharedPtr<FJsonObject> Params = MakeClassParams(LiveBoundClassName);
		Params->SetArrayField(TEXT("widgets"), {MakeShared<FJsonValueString>(TEXT("Title"))});
		const FCortexCommandResult Result = RunUMG(TEXT("umg.get_live_widgets"), Params);
		if (!ExpectSuccess(Test, TEXT("get_live_widgets"), Result))
		{
			return;
		}
		Test.TestEqual(TEXT("two live instances"), static_cast<int32>(Result.Data->GetNumberField(TEXT("count"))), 2);

		const TSharedPtr<FJsonObject> BuiltTitle = ChildWidget(InstanceAt(Result, 0), TEXT("Title"));
		if (Test.TestTrue(TEXT("built instance Title present"), BuiltTitle.IsValid()))
		{
			Test.TestEqual(TEXT("built Title reports the bound value"), BuiltTitle->GetStringField(TEXT("text")), FString(TEXT("Bound")));
			Test.TestEqual(TEXT("built Title text source"), BuiltTitle->GetStringField(TEXT("text_source")), FString(TEXT("slate")));
			const TArray<TSharedPtr<FJsonValue>>* Bindings = nullptr;
			bool bHasTextBinding = false;
			if (BuiltTitle->TryGetArrayField(TEXT("bindings"), Bindings) && Bindings != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Binding : *Bindings)
				{
					bHasTextBinding |= Binding->AsString() == TEXT("Text");
				}
			}
			Test.TestTrue(TEXT("built Title lists the Text binding"), bHasTextBinding);
		}

		const TSharedPtr<FJsonObject> UnbuiltTitle = ChildWidget(InstanceAt(Result, 1), TEXT("Title"));
		if (Test.TestTrue(TEXT("unbuilt instance Title present"), UnbuiltTitle.IsValid()))
		{
			Test.TestEqual(TEXT("unbuilt Title reports the stored value"), UnbuiltTitle->GetStringField(TEXT("text")), FString(TEXT("Hello")));
			Test.TestEqual(TEXT("unbuilt Title text source"), UnbuiltTitle->GetStringField(TEXT("text_source")), FString(TEXT("property")));
		}
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsDiffCountMismatchTest,
	"Cortex.UMG.LiveWidgets.DiffCountMismatch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsDiffCountMismatchTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RunInPIE(this, [](FAutomationTestBase& Test, FLiveWidgetTestState& State)
	{
		if (SpawnLiveWidget(Test, State, UCortexUMGLiveWidgetTestWidget::StaticClass(), true) == nullptr)
		{
			return;
		}
		const FString Label = NewLabel(TEXT("cortex_count_mismatch"));
		State.Labels.Add(Label);
		if (!ExpectSuccess(Test, TEXT("snapshot of one instance"),
				RunUMG(TEXT("umg.snapshot_live_widgets"), MakeSnapshotParams(Label, LiveBaseClassName))))
		{
			return;
		}

		// A second live instance after the snapshot: reported as added, its entries count as differing.
		if (SpawnLiveWidget(Test, State, UCortexUMGLiveWidgetTestWidget::StaticClass(), true) == nullptr)
		{
			return;
		}
		const FCortexCommandResult Added = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
		if (ExpectSuccess(Test, TEXT("diff with an added instance"), Added))
		{
			Test.TestEqual(TEXT("one added instance"), ArrayCount(Added.Data, TEXT("added_instances")), 1);
			Test.TestEqual(TEXT("no removed instance"), ArrayCount(Added.Data, TEXT("removed_instances")), 0);
			Test.TestFalse(TEXT("a count mismatch is not identical"), Added.Data->GetBoolField(TEXT("identical")));
			Test.TestTrue(TEXT("both readbacks are complete"), Added.Data->GetBoolField(TEXT("complete")));
			const int32 Differing = static_cast<int32>(Added.Data->GetNumberField(TEXT("differing_entries")));
			Test.TestTrue(TEXT("the added instance's entries count as differing"), Differing > 0);

			const TArray<TSharedPtr<FJsonValue>>* AddedList = nullptr;
			if (Added.Data->TryGetArrayField(TEXT("added_instances"), AddedList) && AddedList != nullptr && AddedList->Num() == 1)
			{
				const TSharedPtr<FJsonObject> Entry = (*AddedList)[0]->AsObject();
				Test.TestEqual(TEXT("added instance index"), static_cast<int32>(Entry->GetNumberField(TEXT("index"))), 1);
				Test.TestEqual(TEXT("every differing entry belongs to the added instance"),
					static_cast<int32>(Entry->GetNumberField(TEXT("entry_count"))), Differing);
			}
		}

		// Two live instances, a snapshot that holds three: the extra stored instance is reported as removed.
		if (!ExpectSuccess(Test, TEXT("snapshot of two instances"),
				RunUMG(TEXT("umg.snapshot_live_widgets"), MakeSnapshotParams(Label, LiveBaseClassName)))
			|| !AppendCopyOfFirstSnapshotInstance(Test, Label))
		{
			return;
		}
		const FCortexCommandResult Removed = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
		if (ExpectSuccess(Test, TEXT("diff with a removed instance"), Removed))
		{
			Test.TestEqual(TEXT("one removed instance"), ArrayCount(Removed.Data, TEXT("removed_instances")), 1);
			Test.TestEqual(TEXT("no added instance"), ArrayCount(Removed.Data, TEXT("added_instances")), 0);
			Test.TestFalse(TEXT("a count mismatch is not identical"), Removed.Data->GetBoolField(TEXT("identical")));
			Test.TestTrue(TEXT("removed entries count as differing"), Removed.Data->GetNumberField(TEXT("differing_entries")) > 0);
		}
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsTruncatedSnapshotIncompleteTest,
	"Cortex.UMG.LiveWidgets.TruncatedSnapshotIncomplete",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsTruncatedSnapshotIncompleteTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RunInPIE(this, [](FAutomationTestBase& Test, FLiveWidgetTestState& State)
	{
		for (int32 Index = 0; Index < 2; ++Index)
		{
			if (SpawnLiveWidget(Test, State, UCortexUMGLiveWidgetTestWidget::StaticClass(), true) == nullptr)
			{
				return;
			}
		}

		TSharedPtr<FJsonObject> GetParams = MakeClassParams(LiveBaseClassName);
		GetParams->SetNumberField(TEXT("max_instances"), 1);
		const FCortexCommandResult Get = RunUMG(TEXT("umg.get_live_widgets"), GetParams);
		if (ExpectSuccess(Test, TEXT("get_live_widgets with max_instances 1"), Get))
		{
			Test.TestEqual(TEXT("one instance returned"), static_cast<int32>(Get.Data->GetNumberField(TEXT("count"))), 1);
			Test.TestTrue(TEXT("the cut is reported"), Get.Data->GetBoolField(TEXT("truncated")));
		}

		const FString Label = NewLabel(TEXT("cortex_truncated"));
		State.Labels.Add(Label);
		TSharedPtr<FJsonObject> SnapshotParams = MakeSnapshotParams(Label, LiveBaseClassName);
		SnapshotParams->SetNumberField(TEXT("max_instances"), 1);
		const FCortexCommandResult Snapshot = RunUMG(TEXT("umg.snapshot_live_widgets"), SnapshotParams);
		if (!ExpectSuccess(Test, TEXT("truncated snapshot"), Snapshot))
		{
			return;
		}
		Test.TestTrue(TEXT("snapshot reports truncated"), Snapshot.Data->GetBoolField(TEXT("truncated")));
		Test.TestEqual(TEXT("snapshot kept one instance"), static_cast<int32>(Snapshot.Data->GetNumberField(TEXT("instance_count"))), 1);

		// The diff re-reads with the snapshot's own max_instances, so the values match but the comparison is partial.
		const FCortexCommandResult Diff = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
		if (!ExpectSuccess(Test, TEXT("diff of a truncated snapshot"), Diff))
		{
			return;
		}
		Test.TestEqual(TEXT("the compared instance matches"), static_cast<int32>(Diff.Data->GetNumberField(TEXT("differing_entries"))), 0);
		Test.TestFalse(TEXT("a truncated comparison is not complete"), Diff.Data->GetBoolField(TEXT("complete")));
		Test.TestFalse(TEXT("identical requires complete"), Diff.Data->GetBoolField(TEXT("identical")));
		const int32 Total = static_cast<int32>(Diff.Data->GetNumberField(TEXT("total_entries")));
		Test.TestTrue(TEXT("entries were compared"), Total > 0);
		Test.TestEqual(TEXT("summary"), Diff.Data->GetStringField(TEXT("summary")), FString::Printf(TEXT("0 of %d entries differ"), Total));
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsDiffIsCaseSensitiveTest,
	"Cortex.UMG.LiveWidgets.DiffIsCaseSensitive",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsDiffIsCaseSensitiveTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RunInPIE(this, [](FAutomationTestBase& Test, FLiveWidgetTestState& State)
	{
		UCortexUMGLiveWidgetTestWidget* Widget = Cast<UCortexUMGLiveWidgetTestWidget>(
			SpawnLiveWidget(Test, State, UCortexUMGLiveWidgetTestWidget::StaticClass(), true));
		if (Widget == nullptr || Widget->TitleRef == nullptr)
		{
			Test.AddError(TEXT("Fixture widget or its Title is missing"));
			return;
		}
		const FString Label = NewLabel(TEXT("cortex_case_sensitive"));
		State.Labels.Add(Label);
		if (!ExpectSuccess(Test, TEXT("snapshot_live_widgets"),
				RunUMG(TEXT("umg.snapshot_live_widgets"), MakeSnapshotParams(Label, LiveBaseClassName))))
		{
			return;
		}

		// Only the case changes: "Hello" -> "HELLO".
		Widget->TitleRef->SetText(FText::FromString(TEXT("HELLO")));

		const FCortexCommandResult Diff = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
		if (!ExpectSuccess(Test, TEXT("diff_live_widgets"), Diff))
		{
			return;
		}
		Test.TestEqual(TEXT("a case-only change is one differing entry"), static_cast<int32>(Diff.Data->GetNumberField(TEXT("differing_entries"))), 1);
		Test.TestFalse(TEXT("a case-only change is not identical"), Diff.Data->GetBoolField(TEXT("identical")));
		const TArray<TSharedPtr<FJsonValue>>* Differences = nullptr;
		if (Diff.Data->TryGetArrayField(TEXT("differences"), Differences) && Differences != nullptr && Differences->Num() == 1)
		{
			const TSharedPtr<FJsonObject> Difference = (*Differences)[0]->AsObject();
			Test.TestEqual(TEXT("difference key"), Difference->GetStringField(TEXT("key")), FString(TEXT("[0].widgets.Title.text")));
			Test.TestEqual(TEXT("difference before"), Difference->GetStringField(TEXT("before")), FString(TEXT("Hello")));
			Test.TestEqual(TEXT("difference after"), Difference->GetStringField(TEXT("after")), FString(TEXT("HELLO")));
		}
		else
		{
			Test.AddError(TEXT("Expected exactly one listed difference"));
		}
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsFlattenKeepsEmptyAndEscapesTest,
	"Cortex.UMG.LiveWidgets.FlattenKeepsEmptyAndEscapes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsFlattenKeepsEmptyAndEscapesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("a.b"), 1);
	const TSharedRef<FJsonObject> Nested = MakeShared<FJsonObject>();
	Nested->SetNumberField(TEXT("b"), 2);
	Root->SetObjectField(TEXT("a"), Nested);
	Root->SetObjectField(TEXT("e"), MakeShared<FJsonObject>());
	Root->SetArrayField(TEXT("l"), TArray<TSharedPtr<FJsonValue>>());
	Root->SetNumberField(TEXT("k[0]"), 3);
	Root->SetNumberField(TEXT("bs\\"), 4);

	FCortexLiveWidgetPathMap Entries;
	FCortexUMGLiveWidgetOps::FlattenValue(FString(), MakeShared<FJsonValueObject>(Root), Entries);

	TestEqual(TEXT("every member is its own entry, empty containers included"), Entries.Num(), 6);
	TestTrue(TEXT("literal key a.b is escaped"), Entries.Contains(TEXT("a\\.b")));
	TestTrue(TEXT("nested a -> b keeps the plain path"), Entries.Contains(TEXT("a.b")));
	TestTrue(TEXT("literal brackets are escaped"), Entries.Contains(TEXT("k\\[0\\]")));
	TestTrue(TEXT("a backslash is escaped"), Entries.Contains(TEXT("bs\\\\")));
	if (!Entries.Contains(TEXT("e")) || !Entries.Contains(TEXT("l")) || !Entries.Contains(TEXT("a\\.b")) || !Entries.Contains(TEXT("a.b")))
	{
		AddError(TEXT("Missing flattened entries"));
		return true;
	}
	TestEqual(TEXT("literal a.b value"), Entries[TEXT("a\\.b")]->AsNumber(), 1.0);
	TestEqual(TEXT("nested a -> b value"), Entries[TEXT("a.b")]->AsNumber(), 2.0);

	const TSharedPtr<FJsonValue> EmptyObject = Entries[TEXT("e")];
	const TSharedPtr<FJsonValue> EmptyArray = Entries[TEXT("l")];
	TestEqual(TEXT("empty object leaf type"), static_cast<int32>(EmptyObject->Type), static_cast<int32>(EJson::Object));
	TestEqual(TEXT("empty array leaf type"), static_cast<int32>(EmptyArray->Type), static_cast<int32>(EJson::Array));
	TestTrue(TEXT("an empty object equals an empty object"), FCortexUMGLiveWidgetOps::LeavesEqual(EmptyObject, MakeShared<FJsonValueObject>(MakeShared<FJsonObject>())));
	TestFalse(TEXT("an empty object differs from an empty array"), FCortexUMGLiveWidgetOps::LeavesEqual(EmptyObject, EmptyArray));
	TestFalse(TEXT("an empty object differs from the string {}"), FCortexUMGLiveWidgetOps::LeavesEqual(EmptyObject, MakeShared<FJsonValueString>(TEXT("{}"))));
	TestFalse(TEXT("an empty array differs from the string []"), FCortexUMGLiveWidgetOps::LeavesEqual(EmptyArray, MakeShared<FJsonValueString>(TEXT("[]"))));

	// A property that goes from empty to non-empty is indexed entries instead of the empty leaf, so the keys differ.
	FCortexLiveWidgetPathMap Filled;
	const TSharedRef<FJsonObject> FilledRoot = MakeShared<FJsonObject>();
	FilledRoot->SetArrayField(TEXT("l"), {MakeShared<FJsonValueNumber>(1)});
	FCortexUMGLiveWidgetOps::FlattenValue(FString(), MakeShared<FJsonValueObject>(FilledRoot), Filled);
	TestTrue(TEXT("a filled array flattens to indexed entries only"), Filled.Contains(TEXT("l[0]")) && !Filled.Contains(TEXT("l")));

	TestTrue(TEXT("identical strings are equal"),
		FCortexUMGLiveWidgetOps::LeavesEqual(MakeShared<FJsonValueString>(TEXT("Hello")), MakeShared<FJsonValueString>(TEXT("Hello"))));
	TestFalse(TEXT("strings compare case-sensitively"),
		FCortexUMGLiveWidgetOps::LeavesEqual(MakeShared<FJsonValueString>(TEXT("Hello")), MakeShared<FJsonValueString>(TEXT("HELLO"))));

	// Paths that differ only by case are distinct entries (a reflected map key renamed Title -> TITLE).
	const TSharedRef<FJsonObject> TitleRoot = MakeShared<FJsonObject>();
	TitleRoot->SetNumberField(TEXT("Title"), 1);
	const TSharedRef<FJsonObject> UpperRoot = MakeShared<FJsonObject>();
	UpperRoot->SetNumberField(TEXT("TITLE"), 1);
	FCortexLiveWidgetPathMap TitleEntries;
	FCortexLiveWidgetPathMap UpperEntries;
	FCortexUMGLiveWidgetOps::FlattenValue(FString(), MakeShared<FJsonValueObject>(TitleRoot), TitleEntries);
	FCortexUMGLiveWidgetOps::FlattenValue(FString(), MakeShared<FJsonValueObject>(UpperRoot), UpperEntries);
	TestTrue(TEXT("Title is present in the Title readback"), TitleEntries.Contains(TEXT("Title")));
	TestFalse(TEXT("TITLE is not found in the Title readback"), TitleEntries.Contains(TEXT("TITLE")));
	TestTrue(TEXT("TITLE is present in the TITLE readback"), UpperEntries.Contains(TEXT("TITLE")));
	TestFalse(TEXT("Title is not found in the TITLE readback"), UpperEntries.Contains(TEXT("Title")));
	FCortexLiveWidgetPathMap Distinct;
	Distinct.Add(TEXT("Title"), MakeShared<FJsonValueNumber>(1));
	Distinct.Add(TEXT("TITLE"), MakeShared<FJsonValueNumber>(2));
	TestEqual(TEXT("keys differing only by case are separate map entries"), Distinct.Num(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsDiffRejectsMalformedSnapshotTest,
	"Cortex.UMG.LiveWidgets.DiffRejectsMalformedSnapshot",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsDiffRejectsMalformedSnapshotTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	struct FMalformedCase
	{
		const TCHAR* Name;
		const TCHAR* FormatVersion;
		const TCHAR* Truncated;
		const TCHAR* Instances;
	};
	const FMalformedCase Cases[] = {
		{TEXT("fractional format_version"), TEXT("1.5"), TEXT("false"), TEXT("[]")},
		{TEXT("string format_version"), TEXT("\"1\""), TEXT("false"), TEXT("[]")},
		{TEXT("null instance"), TEXT("2"), TEXT("false"), TEXT("[null]")},
		{TEXT("non-object instance"), TEXT("2"), TEXT("false"), TEXT("[1]")},
		{TEXT("empty instance object"), TEXT("2"), TEXT("false"), TEXT("[{}]")},
		{TEXT("identity-only instance"), TEXT("2"), TEXT("false"), TEXT("[{\"index\":0,\"name\":\"x\"}]")},
		{TEXT("instance without properties although captured"), TEXT("2"), TEXT("false"),
			TEXT("[{\"index\":0,\"name\":\"x\",\"class\":\"c\",\"in_viewport\":false,\"visibility\":\"Visible\",\"widgets\":{},\"missing\":[],\"geometry\":{}}]")},
		{TEXT("string truncated"), TEXT("2"), TEXT("\"no\""), TEXT("[]")},
		{TEXT("missing truncated"), TEXT("2"), nullptr, TEXT("[]")},
		{TEXT("integer format_version 1"), TEXT("1"), TEXT("false"), TEXT("[]")},
		{TEXT("instance without geometry"), TEXT("2"), TEXT("false"),
			TEXT("[{\"index\":0,\"name\":\"x\",\"class\":\"c\",\"in_viewport\":false,\"visibility\":\"Visible\",\"widgets\":{},\"missing\":[],\"properties\":{}}]")},
	};

	const auto WriteSnapshot = [this](const FString& Label, const FMalformedCase& Case)
	{
		const FString TruncatedField = Case.Truncated != nullptr ? FString::Printf(TEXT("\"truncated\":%s,"), Case.Truncated) : FString();
		const FString Json = FString::Printf(
			TEXT("{\"format_version\":%s,\"widget_class\":\"%s\",\"include_properties\":true,\"max_instances\":10,%s\"instances\":%s}"),
			Case.FormatVersion, LiveBaseClassName, *TruncatedField, Case.Instances);
		if (!FFileHelper::SaveStringToFile(Json, *SnapshotFilePath(Label)))
		{
			AddError(FString::Printf(TEXT("Could not write the malformed snapshot %s"), *Label));
		}
	};

	for (const FMalformedCase& Case : Cases)
	{
		const FString Label = NewLabel(TEXT("cortex_malformed"));
		WriteSnapshot(Label, Case);
		const FCortexCommandResult Diff = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
		TestFalse(FString::Printf(TEXT("%s must be refused"), Case.Name), Diff.bSuccess);
		TestEqual(FString::Printf(TEXT("%s error code"), Case.Name), Diff.ErrorCode, CortexErrorCodes::InvalidField);
		IFileManager::Get().Delete(*SnapshotFilePath(Label), false, true, true);
	}

	// A well-formed file passes validation and then meets the PIE requirement.
	if (GetPlayWorld() == nullptr)
	{
		const FMalformedCase Valid = {TEXT("valid"), TEXT("2"), TEXT("false"), TEXT("[]")};
		const FString Label = NewLabel(TEXT("cortex_wellformed"));
		WriteSnapshot(Label, Valid);
		const FCortexCommandResult Diff = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
		TestFalse(TEXT("a valid snapshot outside PIE fails"), Diff.bSuccess);
		TestEqual(TEXT("a valid snapshot reaches the PIE check"), Diff.ErrorCode, CortexErrorCodes::PIENotActive);
		IFileManager::Get().Delete(*SnapshotFilePath(Label), false, true, true);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsDiffNoLiveInstancesNotIdenticalTest,
	"Cortex.UMG.LiveWidgets.DiffNoLiveInstancesNotIdentical",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsDiffNoLiveInstancesNotIdenticalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RunInPIE(this, [](FAutomationTestBase& Test, FLiveWidgetTestState& State)
	{
		// A well-formed snapshot of one instance that no longer exists: a removal, never identical.
		const FString Label = NewLabel(TEXT("cortex_ghost"));
		State.Labels.Add(Label);
		const FString Json = FString::Printf(
			TEXT("{\"format_version\":2,\"widget_class\":\"%s\",\"include_properties\":false,\"max_instances\":10,\"truncated\":false,")
			TEXT("\"instances\":[{\"index\":0,\"name\":\"Ghost\",\"class\":\"%s\",\"in_viewport\":false,\"visibility\":\"Visible\",\"widgets\":{},\"missing\":[],\"geometry\":{}}]}"),
			LiveBaseClassName, LiveBaseClassName);
		if (!FFileHelper::SaveStringToFile(Json, *SnapshotFilePath(Label)))
		{
			Test.AddError(TEXT("Could not write the ghost snapshot"));
			return;
		}

		const FCortexCommandResult Diff = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
		if (!ExpectSuccess(Test, TEXT("diff against a vanished instance"), Diff))
		{
			return;
		}
		Test.TestEqual(TEXT("the vanished instance is reported removed"), ArrayCount(Diff.Data, TEXT("removed_instances")), 1);
		Test.TestEqual(TEXT("nothing added"), ArrayCount(Diff.Data, TEXT("added_instances")), 0);
		Test.TestFalse(TEXT("a count mismatch is never identical"), Diff.Data->GetBoolField(TEXT("identical")));
		Test.TestTrue(TEXT("removed entries count as differing"), Diff.Data->GetNumberField(TEXT("differing_entries")) > 0);
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsRenderScaleAndOldDiffTest,
	"Cortex.UMG.LiveWidgets.RenderScaleAndOldDiff",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsRenderScaleAndOldDiffTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	TSharedRef<FLiveWidgetTestState> State = MakeShared<FLiveWidgetTestState>();
	TSharedRef<TWeakObjectPtr<UCortexUMGLiveWidgetTestWidget>> WidgetPtr = MakeShared<TWeakObjectPtr<UCortexUMGLiveWidgetTestWidget>>();
	TSharedRef<int32> WaitTicks = MakeShared<int32>(0);

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, WidgetPtr]()
	{
		UCortexUMGLiveWidgetTestWidget* Widget = Cast<UCortexUMGLiveWidgetTestWidget>(
			SpawnLiveWidget(*this, *State, UCortexUMGLiveWidgetTestWidget::StaticClass(), true));
		if (Widget == nullptr || Widget->TitleRef == nullptr)
		{
			AddError(TEXT("Fixture widget or its Title is missing"));
			return true;
		}
		Widget->SetRenderScale(FVector2D(1.25f, 1.5f));
		Widget->SetRenderTransformAngle(30.0f);
		Widget->TitleRef->SetRenderScale(FVector2D(2.0f, 0.5f));
		*WidgetPtr = Widget;
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([WaitTicks]()
	{
		return ++(*WaitTicks) >= 3;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, WidgetPtr, WaitTicks]()
	{
		if (!WidgetPtr->IsValid())
		{
			return true;
		}
		const FCortexCommandResult Read = RunUMG(TEXT("umg.get_live_widgets"), MakeClassParams(LiveBaseClassName));
		if (ExpectSuccess(*this, TEXT("get_live_widgets with render scale"), Read))
		{
			TestFalse(TEXT("no CommonUI transition active"), Read.Data->GetBoolField(TEXT("transition_active")));
			const TSharedPtr<FJsonObject> Instance = InstanceAt(Read, 0);
			if (TestNotNull(TEXT("instance present"), Instance.Get()))
			{
				TestFalse(TEXT("instance transition_active is false"), Instance->GetBoolField(TEXT("transition_active")));
				TestEqual(TEXT("active_transitions is empty"), ArrayCount(Instance, TEXT("active_transitions")), 0);

				const TSharedPtr<FJsonObject> InstGeom = SubObject(Instance, TEXT("geometry"));
				FVector2D InstScale = FVector2D::ZeroVector;
				if (TestTrue(TEXT("instance geometry has render_scale"), ReadPoint(InstGeom, TEXT("render_scale"), InstScale)))
				{
					TestTrue(FString::Printf(TEXT("instance render_scale.x ~ 1.25 (got %.3f)"), InstScale.X),
						FMath::IsNearlyEqual(InstScale.X, 1.25, 0.02));
					TestTrue(FString::Printf(TEXT("instance render_scale.y ~ 1.5 (got %.3f)"), InstScale.Y),
						FMath::IsNearlyEqual(InstScale.Y, 1.5, 0.02));
				}

				const TSharedPtr<FJsonObject> TitleGeom = SubObject(ChildWidget(Instance, TEXT("Title")), TEXT("geometry"));
				FVector2D TitleScale = FVector2D::ZeroVector;
				if (TestTrue(TEXT("Title geometry has render_scale"), ReadPoint(TitleGeom, TEXT("render_scale"), TitleScale)))
				{
					TestTrue(FString::Printf(TEXT("accumulated Title render_scale.x ~ 2.5 (got %.3f)"), TitleScale.X),
						FMath::IsNearlyEqual(TitleScale.X, 2.5, 0.02));
					TestTrue(FString::Printf(TEXT("accumulated Title render_scale.y ~ 0.75 (got %.3f)"), TitleScale.Y),
						FMath::IsNearlyEqual(TitleScale.Y, 0.75, 0.02));
				}
			}
		}

		// Zero scale check
		(*WidgetPtr)->TitleRef->SetRenderScale(FVector2D::ZeroVector);
		*WaitTicks = 0;
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([WaitTicks]()
	{
		return ++(*WaitTicks) >= 3;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, WidgetPtr, WaitTicks]()
	{
		if (!WidgetPtr->IsValid())
		{
			return true;
		}
		const FCortexCommandResult ZeroRead = RunUMG(TEXT("umg.get_live_widgets"), MakeClassParams(LiveBaseClassName));
		if (ExpectSuccess(*this, TEXT("get_live_widgets with zero scale"), ZeroRead))
		{
			FVector2D ZeroScale(-1.0, -1.0);
			const TSharedPtr<FJsonObject> TitleGeom = SubObject(ChildWidget(InstanceAt(ZeroRead, 0), TEXT("Title")), TEXT("geometry"));
			if (TestTrue(TEXT("zero scale reported"), ReadPoint(TitleGeom, TEXT("render_scale"), ZeroScale)))
			{
				TestTrue(TEXT("zero render_scale.x == 0"), FMath::IsNearlyZero(ZeroScale.X, 0.001));
				TestTrue(TEXT("zero render_scale.y == 0"), FMath::IsNearlyZero(ZeroScale.Y, 0.001));
			}
		}

		// Reset transforms for old-v2 snapshot diff test
		(*WidgetPtr)->SetRenderScale(FVector2D(1.0f, 1.0f));
		(*WidgetPtr)->SetRenderTransformAngle(0.0f);
		(*WidgetPtr)->TitleRef->SetRenderScale(FVector2D(1.0f, 1.0f));
		*WaitTicks = 0;
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([WaitTicks]()
	{
		return ++(*WaitTicks) >= 3;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, WidgetPtr]()
	{
		if (!WidgetPtr->IsValid())
		{
			return true;
		}
		const FString Label = NewLabel(TEXT("cortex_old_v2"));
		State->Labels.Add(Label);
		const FCortexCommandResult Snap = RunUMG(TEXT("umg.snapshot_live_widgets"), MakeSnapshotParams(Label, LiveBaseClassName));
		if (ExpectSuccess(*this, TEXT("baseline snapshot"), Snap))
		{
			FString SnapText;
			TSharedPtr<FJsonObject> SnapJson;
			if (FFileHelper::LoadFileToString(SnapText, *SnapshotFilePath(Label))
				&& FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(SnapText), SnapJson) && SnapJson.IsValid())
			{
				const TArray<TSharedPtr<FJsonValue>>* Insts = nullptr;
				if (SnapJson->TryGetArrayField(TEXT("instances"), Insts) && Insts && Insts->Num() == 1)
				{
					TSharedPtr<FJsonObject> InstObj = (*Insts)[0]->AsObject();
					InstObj->RemoveField(TEXT("transition_active"));
					InstObj->RemoveField(TEXT("active_transitions"));
					const TSharedPtr<FJsonObject>* InstGeom = nullptr;
					if (InstObj->TryGetObjectField(TEXT("geometry"), InstGeom) && InstGeom && InstGeom->IsValid())
					{
						(*InstGeom)->RemoveField(TEXT("render_scale"));
					}
					const TSharedPtr<FJsonObject>* WidgetsObj = nullptr;
					if (InstObj->TryGetObjectField(TEXT("widgets"), WidgetsObj) && WidgetsObj && WidgetsObj->IsValid())
					{
						for (const auto& ChildPair : (*WidgetsObj)->Values)
						{
							const TSharedPtr<FJsonObject>* ChildObj = nullptr;
							const TSharedPtr<FJsonObject>* ChildGeom = nullptr;
							if (ChildPair.Value.IsValid() && ChildPair.Value->TryGetObject(ChildObj) && ChildObj && ChildObj->IsValid()
								&& (*ChildObj)->TryGetObjectField(TEXT("geometry"), ChildGeom) && ChildGeom && ChildGeom->IsValid())
							{
								(*ChildGeom)->RemoveField(TEXT("render_scale"));
							}
						}
					}
					FString UpdatedText;
					FJsonSerializer::Serialize(SnapJson.ToSharedRef(), TJsonWriterFactory<>::Create(&UpdatedText));
					FFileHelper::SaveStringToFile(UpdatedText, *SnapshotFilePath(Label));
				}
			}

			const FCortexCommandResult DiffOld = RunUMG(TEXT("umg.diff_live_widgets"), MakeLabelParams(Label));
			if (ExpectSuccess(*this, TEXT("diff against old v2 snapshot without transition fields"), DiffOld))
			{
				TestTrue(TEXT("old v2 snapshot diffs identical without false transition diffs"),
					DiffOld.Data->GetBoolField(TEXT("identical")));
			}
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		CleanupLiveWidgetTest(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsCommonUITransitionAndWaitTest,
	"Cortex.UMG.LiveWidgets.CommonUITransitionAndWait",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsCommonUITransitionAndWaitTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UClass* SwitcherClass = FindObject<UClass>(nullptr, TEXT("/Script/CommonUI.CommonActivatableWidgetSwitcher"));
	if (SwitcherClass == nullptr)
	{
		AddInfo(TEXT("CommonUI plugin is not loaded; skipping CommonUI transition test"));
		return true;
	}

	TSharedRef<FLiveWidgetTestState> State = MakeShared<FLiveWidgetTestState>();
	struct FTransitionState
	{
		TWeakObjectPtr<UCortexUMGLiveWidgetTestWidget> Host;
		TWeakObjectPtr<UWidget> Switcher;
		FCortexCommandResult WaitResult;
		bool bWaitCompleted = false;
		FCortexCommandResult TimeoutResult;
		bool bTimeoutCompleted = false;
	};
	TSharedRef<FTransitionState> TState = MakeShared<FTransitionState>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, TState, SwitcherClass]()
	{
		UCortexUMGLiveWidgetTestWidget* Host = Cast<UCortexUMGLiveWidgetTestWidget>(
			SpawnLiveWidget(*this, *State, UCortexUMGLiveWidgetTestWidget::StaticClass(), false));
		if (Host == nullptr || Host->WidgetTree == nullptr)
		{
			AddError(TEXT("Failed to spawn host widget"));
			return true;
		}
		UPanelWidget* RootPanel = Cast<UPanelWidget>(Host->WidgetTree->RootWidget);
		UWidget* Switcher = Host->WidgetTree->ConstructWidget<UWidget>(SwitcherClass, TEXT("TestSwitcher"));
		if (RootPanel == nullptr || Switcher == nullptr)
		{
			AddError(TEXT("Failed to create CommonActivatableWidgetSwitcher"));
			return true;
		}

		// Configure Zoom transition (0.3s) so transition applies 1.25x scale while playing.
		if (FNumericProperty* DurationProp = CastField<FNumericProperty>(SwitcherClass->FindPropertyByName(TEXT("TransitionDuration"))))
		{
			DurationProp->SetFloatingPointPropertyValue(DurationProp->ContainerPtrToValuePtr<void>(Switcher), 0.3f);
		}
		if (FByteProperty* TypeByteProp = CastField<FByteProperty>(SwitcherClass->FindPropertyByName(TEXT("TransitionType"))))
		{
			TypeByteProp->SetPropertyValue_InContainer(Switcher, 3); // Zoom
		}
		else if (FEnumProperty* TypeEnumProp = CastField<FEnumProperty>(SwitcherClass->FindPropertyByName(TEXT("TransitionType"))))
		{
			if (FNumericProperty* Underlying = TypeEnumProp->GetUnderlyingProperty())
			{
				Underlying->SetIntPropertyValue(TypeEnumProp->ContainerPtrToValuePtr<void>(Switcher), static_cast<int64>(3));
			}
		}

		UTextBlock* PageA = Host->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("PageA"));
		PageA->SetText(FText::FromString(TEXT("PageA")));
		UTextBlock* PageB = Host->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("PageB"));
		PageB->SetText(FText::FromString(TEXT("PageB")));
		if (UPanelWidget* SwitcherPanel = Cast<UPanelWidget>(Switcher))
		{
			SwitcherPanel->AddChild(PageA);
			SwitcherPanel->AddChild(PageB);
		}
		RootPanel->AddChild(Switcher);

		Host->AddToViewport();
		State->SlateHolds.Add(Host->TakeWidget());
		TState->Host = Host;
		TState->Switcher = Switcher;

		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().Tick();
		}

		// Start transition to page index 1
		if (UFunction* SetIdxFunc = SwitcherClass->FindFunctionByName(TEXT("SetActiveWidgetIndex")))
		{
			int32 TargetIndex = 1;
			Switcher->ProcessEvent(SetIdxFunc, &TargetIndex);
		}

		// Immediate readback must flag transition_active = true
		const FCortexCommandResult Mid = RunUMG(TEXT("umg.get_live_widgets"), MakeClassParams(LiveBaseClassName));
		if (ExpectSuccess(*this, TEXT("mid-transition get_live_widgets"), Mid))
		{
			TestTrue(TEXT("top-level transition_active is true"), Mid.Data->GetBoolField(TEXT("transition_active")));
			const TSharedPtr<FJsonObject> Inst = InstanceAt(Mid, 0);
			if (TestNotNull(TEXT("instance present"), Inst.Get()))
			{
				TestTrue(TEXT("instance transition_active is true"), Inst->GetBoolField(TEXT("transition_active")));
				TestEqual(TEXT("one active transition reported"), ArrayCount(Inst, TEXT("active_transitions")), 1);
			}
		}

		// Deferred wait_for_transitions with tiny timeout must return CONDITION_TIMEOUT
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"), MakeShared<FCortexUMGCommandHandler>());

		TSharedPtr<FJsonObject> TimeoutParams = MakeClassParams(LiveBaseClassName);
		TimeoutParams->SetBoolField(TEXT("wait_for_transitions"), true);
		TimeoutParams->SetNumberField(TEXT("transition_timeout"), 0.02);
		const FCortexCommandResult ImmediateTimeoutCheck = Router.Execute(
			TEXT("umg.get_live_widgets"),
			TimeoutParams,
			[TState](FCortexCommandResult Deferred)
			{
				TState->TimeoutResult = MoveTemp(Deferred);
				TState->bTimeoutCompleted = true;
			});
		if (!ImmediateTimeoutCheck.bIsDeferred)
		{
			TState->TimeoutResult = ImmediateTimeoutCheck;
			TState->bTimeoutCompleted = true;
		}

		// Deferred wait_for_transitions with ample timeout must resolve once transition finishes
		TSharedPtr<FJsonObject> WaitParams = MakeClassParams(LiveBaseClassName);
		WaitParams->SetBoolField(TEXT("wait_for_transitions"), true);
		WaitParams->SetNumberField(TEXT("transition_timeout"), 5.0);
		const FCortexCommandResult ImmediateWaitCheck = Router.Execute(
			TEXT("umg.get_live_widgets"),
			WaitParams,
			[TState](FCortexCommandResult Deferred)
			{
				TState->WaitResult = MoveTemp(Deferred);
				TState->bWaitCompleted = true;
			});
		if (!ImmediateWaitCheck.bIsDeferred)
		{
			TState->WaitResult = ImmediateWaitCheck;
			TState->bWaitCompleted = true;
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, TState]()
	{
		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().Tick();
		}
		if (!TState->bWaitCompleted || !TState->bTimeoutCompleted)
		{
			return false;
		}

		TestFalse(TEXT("tiny transition_timeout failed"), TState->TimeoutResult.bSuccess);
		TestEqual(TEXT("timeout error code is CONDITION_TIMEOUT"),
			TState->TimeoutResult.ErrorCode, CortexErrorCodes::ConditionTimeout);

		if (ExpectSuccess(*this, TEXT("wait_for_transitions completed"), TState->WaitResult))
		{
			TestFalse(TEXT("after waiting, transition_active is false"),
				TState->WaitResult.Data->GetBoolField(TEXT("transition_active")));
			const TSharedPtr<FJsonObject> Inst = InstanceAt(TState->WaitResult, 0);
			if (TestNotNull(TEXT("waited instance present"), Inst.Get()))
			{
				TestFalse(TEXT("waited instance transition_active is false"),
					Inst->GetBoolField(TEXT("transition_active")));
				const TSharedPtr<FJsonObject>* WidgetsObj = nullptr;
				const TSharedPtr<FJsonObject>* PageBObj = nullptr;
				const TSharedPtr<FJsonObject>* PageBGeom = nullptr;
				if (TestTrue(TEXT("waited instance carries widgets"), Inst->TryGetObjectField(TEXT("widgets"), WidgetsObj) && WidgetsObj)
					&& TestTrue(TEXT("incoming PageB present after transition"), (*WidgetsObj)->TryGetObjectField(TEXT("PageB"), PageBObj) && PageBObj)
					&& TestTrue(TEXT("incoming PageB carries geometry"), (*PageBObj)->TryGetObjectField(TEXT("geometry"), PageBGeom) && PageBGeom))
				{
					TestTrue(TEXT("incoming PageB slate_built is true"), (*PageBGeom)->GetBoolField(TEXT("slate_built")));
					const TSharedPtr<FJsonObject>* ScaleObj = nullptr;
					if (TestTrue(TEXT("incoming PageB settled render_scale present"),
						(*PageBGeom)->TryGetObjectField(TEXT("render_scale"), ScaleObj) && ScaleObj))
					{
						TestTrue(TEXT("incoming PageB render_scale.x settled at 1.0"),
							FMath::IsNearlyEqual((*ScaleObj)->GetNumberField(TEXT("x")), 1.0, 0.02));
					}
				}
			}
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		CleanupLiveWidgetTest(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGLiveWidgetsPausedTransitionTimeoutTest,
	"Cortex.UMG.LiveWidgets.PausedTransitionTimeoutPreservesSnapshot",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGLiveWidgetsPausedTransitionTimeoutTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UClass* SwitcherClass = FindObject<UClass>(nullptr, TEXT("/Script/CommonUI.CommonActivatableWidgetSwitcher"));
	if (SwitcherClass == nullptr)
	{
		AddInfo(TEXT("CommonUI plugin is not loaded; skipping paused CommonUI transition timeout test"));
		return true;
	}

	TSharedRef<FLiveWidgetTestState> State = MakeShared<FLiveWidgetTestState>();
	struct FPausedState
	{
		FString SentinelLabel;
		FString SentinelContents;
		FCortexCommandResult SnapTimeoutResult;
		bool bCompleted = false;
		double ResumeStartTime = 0.0;
	};
	TSharedRef<FPausedState> PState = MakeShared<FPausedState>();
	PState->SentinelLabel = NewLabel(TEXT("paused_snap"));
	State->Labels.Add(PState->SentinelLabel);

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, PState, SwitcherClass]()
	{
		UCortexUMGLiveWidgetTestWidget* Host = Cast<UCortexUMGLiveWidgetTestWidget>(
			SpawnLiveWidget(*this, *State, UCortexUMGLiveWidgetTestWidget::StaticClass(), false));
		if (Host == nullptr || Host->WidgetTree == nullptr)
		{
			AddError(TEXT("Failed to spawn host widget"));
			return true;
		}
		UPanelWidget* RootPanel = Cast<UPanelWidget>(Host->WidgetTree->RootWidget);
		UWidget* Switcher = Host->WidgetTree->ConstructWidget<UWidget>(SwitcherClass, TEXT("PausedSwitcher"));
		if (RootPanel == nullptr || Switcher == nullptr)
		{
			AddError(TEXT("Failed to create CommonActivatableWidgetSwitcher"));
			return true;
		}
		if (FNumericProperty* DurationProp = CastField<FNumericProperty>(SwitcherClass->FindPropertyByName(TEXT("TransitionDuration"))))
		{
			DurationProp->SetFloatingPointPropertyValue(DurationProp->ContainerPtrToValuePtr<void>(Switcher), 0.25f);
		}
		UTextBlock* PageA = Host->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("PageA"));
		UTextBlock* PageB = Host->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("PageB"));
		if (UPanelWidget* SwitcherPanel = Cast<UPanelWidget>(Switcher))
		{
			SwitcherPanel->AddChild(PageA);
			SwitcherPanel->AddChild(PageB);
		}
		RootPanel->AddChild(Switcher);
		Host->AddToViewport();
		State->SlateHolds.Add(Host->TakeWidget());

		// Take baseline snapshot before triggering transition, then record exact file bytes.
		const FCortexCommandResult BaselineSnap = RunUMG(TEXT("umg.snapshot_live_widgets"),
			MakeSnapshotParams(PState->SentinelLabel, LiveBaseClassName));
		ExpectSuccess(*this, TEXT("sentinel snapshot captured"), BaselineSnap);
		FFileHelper::LoadFileToString(PState->SentinelContents, *SnapshotFilePath(PState->SentinelLabel));

		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().Tick();
		}
		if (UFunction* SetIdxFunc = SwitcherClass->FindFunctionByName(TEXT("SetActiveWidgetIndex")))
		{
			int32 TargetIndex = 1;
			Switcher->ProcessEvent(SetIdxFunc, &TargetIndex);
		}

		if (GEditor != nullptr)
		{
			GEditor->SetPIEWorldsPaused(true);
		}

		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"), MakeShared<FCortexUMGCommandHandler>());
		TSharedPtr<FJsonObject> Params = MakeSnapshotParams(PState->SentinelLabel, LiveBaseClassName);
		Params->SetBoolField(TEXT("wait_for_transitions"), true);
		Params->SetNumberField(TEXT("transition_timeout"), 0.05);
		const FCortexCommandResult Immediate = Router.Execute(
			TEXT("umg.snapshot_live_widgets"),
			Params,
			[PState](FCortexCommandResult Deferred)
			{
				PState->SnapTimeoutResult = MoveTemp(Deferred);
				PState->bCompleted = true;
			});
		if (!Immediate.bIsDeferred)
		{
			PState->SnapTimeoutResult = Immediate;
			PState->bCompleted = true;
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, PState]()
	{
		if (!PState->bCompleted)
		{
			return false;
		}
		TestFalse(TEXT("paused transition snapshot times out"), PState->SnapTimeoutResult.bSuccess);
		TestEqual(TEXT("paused timeout error code is CONDITION_TIMEOUT"),
			PState->SnapTimeoutResult.ErrorCode, CortexErrorCodes::ConditionTimeout);

		// Unpause and wait briefly; sentinel snapshot must stay untouched.
		if (GEditor != nullptr)
		{
			GEditor->SetPIEWorldsPaused(false);
		}
		PState->ResumeStartTime = FPlatformTime::Seconds();
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, PState]()
	{
		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().Tick();
		}
		if ((FPlatformTime::Seconds() - PState->ResumeStartTime) < 0.35)
		{
			return false;
		}
		FString AfterResumeContents;
		FFileHelper::LoadFileToString(AfterResumeContents, *SnapshotFilePath(PState->SentinelLabel));
		TestEqual(TEXT("sentinel snapshot preserved after timeout + resume"),
			AfterResumeContents, PState->SentinelContents);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		if (GEditor != nullptr)
		{
			GEditor->SetPIEWorldsPaused(false);
		}
		CleanupLiveWidgetTest(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(this)));
	return true;
}
