// umg.get_live_tree {compact: true}: the flat list of what a person can read or act on in PIE.

#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "CortexUMGCommandHandler.h"
#include "CortexUMGCompactTreeTestTypes.h"
#include "CortexUMGLiveInteractionTestTypes.h"
#include "CortexTestRetire.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/CheckBox.h"
#include "Components/DynamicEntryBox.h"
#include "Components/ListView.h"
#include "Components/TextBlock.h"
#include "Components/WidgetSwitcher.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/App.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"
#include "Widgets/SWidget.h"

namespace CortexUMGCompactTreeTest
{
	constexpr double PIEWaitSeconds = 15.0;
	constexpr float LayoutWaitSeconds = 0.3f;

	struct FState
	{
		TStrongObjectPtr<UUserWidget> Host;
		TSharedPtr<SWidget> SlateHold;
		bool bSkipped = false;
		TStrongObjectPtr<UWidgetBlueprint> EntryBlueprint;
	};

	FCortexCommandResult Run(const TSharedRef<FJsonObject>& Params)
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"), MakeShared<FCortexUMGCommandHandler>());
		return Router.Execute(TEXT("umg.get_live_tree"), Params);
	}

	TSharedRef<FJsonObject> CompactParams()
	{
		const TSharedRef<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetBoolField(TEXT("compact"), true);
		return Params;
	}

	TFunction<bool()> WaitForPIE(FAutomationTestBase* Test, const bool bPlaying)
	{
		TSharedRef<double> Start = MakeShared<double>(0.0);
		return [Test, Start, bPlaying]()
		{
			if (*Start == 0.0)
			{
				*Start = FPlatformTime::Seconds();
			}
			const UWorld* World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
			const bool bDone = bPlaying
				? World != nullptr && World->HasBegunPlay() && World->GetFirstPlayerController() != nullptr
				: World == nullptr;
			if (bDone)
			{
				return true;
			}
			if (FPlatformTime::Seconds() - *Start > PIEWaitSeconds)
			{
				Test->AddError(bPlaying ? TEXT("Timed out waiting for PIE to start") : TEXT("Timed out waiting for PIE to stop"));
				return true;
			}
			return false;
		};
	}

	template <typename TWidget>
	TWidget* Make(UUserWidget* Host, const TCHAR* Name)
	{
		return Host->WidgetTree->ConstructWidget<TWidget>(TWidget::StaticClass(), FName(Name));
	}

	UTextBlock* MakeText(UUserWidget* Host, const TCHAR* Name, const TCHAR* Text)
	{
		UTextBlock* Block = Make<UTextBlock>(Host, Name);
		Block->SetText(FText::FromString(Text));
		return Block;
	}

	template <typename TWidget>
	TWidget* Place(UCanvasPanel* Canvas, TWidget* Widget, const float Y)
	{
		if (UCanvasPanelSlot* Slot = Cast<UCanvasPanelSlot>(Canvas->AddChild(Widget)))
		{
			Slot->SetPosition(FVector2D(20.0f, Y));
			Slot->SetSize(FVector2D(300.0f, 40.0f));
		}
		return Widget;
	}

	/** A list view refuses a native entry class in the editor, so the entry is a Widget Blueprint of one. */
	UClass* MakeEntryClass(FState& State)
	{
		UPackage* Package = CreatePackage(*FString::Printf(
			TEXT("/Game/Temp/CortexUMGCompact_%s/WBP_CompactEntry"),
			*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8)));
		UWidgetBlueprint* Blueprint = Cast<UWidgetBlueprint>(FKismetEditorUtilities::CreateBlueprint(
			UCortexUMGCompactTreeEntryWidget::StaticClass(), Package, FName("WBP_CompactEntry"), BPTYPE_Normal,
			UWidgetBlueprint::StaticClass(), UWidgetBlueprintGeneratedClass::StaticClass()));
		if (Blueprint == nullptr)
		{
			return nullptr;
		}
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		State.EntryBlueprint.Reset(Blueprint);
		return Blueprint->GeneratedClass;
	}

	void BuildScreen(FAutomationTestBase& Test, FState& State)
	{
		UWorld* World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
		UCortexUMGLiveInteractionHostWidget* Host = World != nullptr
			? CreateWidget<UCortexUMGLiveInteractionHostWidget>(World, UCortexUMGLiveInteractionHostWidget::StaticClass())
			: nullptr;
		UCanvasPanel* Canvas = Host != nullptr && Host->WidgetTree != nullptr
			? Cast<UCanvasPanel>(Host->WidgetTree->RootWidget) : nullptr;
		if (Canvas == nullptr)
		{
			Test.AddError(TEXT("No PIE host widget with a canvas root"));
			State.bSkipped = true;
			return;
		}
		State.Host.Reset(Host);
		UClass* EntryClass = MakeEntryClass(State);
		if (EntryClass == nullptr)
		{
			Test.AddError(TEXT("No entry widget blueprint"));
			State.bSkipped = true;
			return;
		}

		Place(Canvas, MakeText(Host, TEXT("Title"), TEXT("Main Menu")), 0.0f);
		UButton* Start = Place(Canvas, Make<UButton>(Host, TEXT("Start")), 50.0f);
		Start->AddChild(MakeText(Host, TEXT("StartLabel"), TEXT("Start game")));
		UButton* Load = Place(Canvas, Make<UButton>(Host, TEXT("Load")), 100.0f);
		Load->AddChild(MakeText(Host, TEXT("LoadLabel"), TEXT("Load")));
		Load->SetIsEnabled(false);
		Place(Canvas, Make<UButton>(Host, TEXT("Bare")), 150.0f);
		Place(Canvas, Make<UCheckBox>(Host, TEXT("Check")), 200.0f);
		Place(Canvas, Make<UBorder>(Host, TEXT("Decoration")), 250.0f);
		Place(Canvas, MakeText(Host, TEXT("EmptyText"), TEXT("")), 300.0f);
		Place(Canvas, MakeText(Host, TEXT("Gone"), TEXT("Gone")), 350.0f)->SetVisibility(ESlateVisibility::Collapsed);
		Place(Canvas, MakeText(Host, TEXT("Ghost"), TEXT("Ghost")), 400.0f)->SetRenderOpacity(0.0f);

		UWidgetSwitcher* Pages = Place(Canvas, Make<UWidgetSwitcher>(Host, TEXT("Pages")), 450.0f);
		Pages->AddChild(MakeText(Host, TEXT("PageA"), TEXT("First page")));
		Pages->AddChild(MakeText(Host, TEXT("PageB"), TEXT("Second page")));
		Pages->SetActiveWidgetIndex(0);

		UDynamicEntryBox* Box = Place(Canvas, Make<UDynamicEntryBox>(Host, TEXT("Box")), 500.0f);
		Box->CreateEntry<UUserWidget>(EntryClass);

		UListView* List = Make<UListView>(Host, TEXT("List"));
		if (FClassProperty* Property = FindFProperty<FClassProperty>(UListViewBase::StaticClass(), TEXT("EntryWidgetClass")))
		{
			Property->SetPropertyValue_InContainer(List, EntryClass);
		}
		if (UCanvasPanelSlot* Slot = Cast<UCanvasPanelSlot>(Canvas->AddChild(List)))
		{
			Slot->SetPosition(FVector2D(360.0f, 0.0f));
			Slot->SetSize(FVector2D(300.0f, 200.0f));
		}

		Host->AddToViewport();
		State.SlateHold = Host->TakeWidget();
		List->AddItem(NewObject<UCortexUMGCompactTreeEntryWidget>(Host));
	}

	/** Every listed widget of every screen. */
	TArray<TSharedPtr<FJsonObject>> Listed(const FCortexCommandResult& Result)
	{
		TArray<TSharedPtr<FJsonObject>> Out;
		const TArray<TSharedPtr<FJsonValue>>* Screens = nullptr;
		if (!Result.Data.IsValid() || !Result.Data->TryGetArrayField(TEXT("screens"), Screens))
		{
			return Out;
		}
		for (const TSharedPtr<FJsonValue>& Screen : *Screens)
		{
			const TArray<TSharedPtr<FJsonValue>>* Widgets = nullptr;
			if (Screen->AsObject()->TryGetArrayField(TEXT("widgets"), Widgets))
			{
				for (const TSharedPtr<FJsonValue>& Widget : *Widgets)
				{
					Out.Add(Widget->AsObject());
				}
			}
		}
		return Out;
	}

	TSharedPtr<FJsonObject> ByName(const TArray<TSharedPtr<FJsonObject>>& Widgets, const TCHAR* Name)
	{
		for (const TSharedPtr<FJsonObject>& Widget : Widgets)
		{
			if (Widget->GetStringField(TEXT("name")) == Name)
			{
				return Widget;
			}
		}
		return nullptr;
	}

	FString TextOf(const TSharedPtr<FJsonObject>& Widget)
	{
		FString Text;
		if (Widget.IsValid())
		{
			Widget->TryGetStringField(TEXT("text"), Text);
		}
		return Text;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGCompactTreeTest,
	"Cortex.UMG.LiveTree.Compact",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGCompactTreeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexUMGCompactTreeTest;
	if (!FApp::CanEverRender())
	{
		AddInfo(TEXT("Skipped: needs a rendering PIE viewport"));
		return true;
	}
	TSharedRef<FState> State = MakeShared<FState>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIE(this, true)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		BuildScreen(*this, *State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(LayoutWaitSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		const FCortexCommandResult Result = Run(CompactParams());
		if (!TestTrue(FString::Printf(TEXT("compact read succeeds (%s)"), *Result.ErrorMessage), Result.bSuccess))
		{
			return true;
		}
		const TArray<TSharedPtr<FJsonObject>> Widgets = Listed(Result);

		TestEqual(TEXT("plain text"), TextOf(ByName(Widgets, TEXT("Title"))), FString(TEXT("Main Menu")));
		const TSharedPtr<FJsonObject> Start = ByName(Widgets, TEXT("Start"));
		if (TestNotNull(TEXT("button listed"), Start.Get()))
		{
			TestEqual(TEXT("button takes its label"), TextOf(Start), FString(TEXT("Start game")));
			TestEqual(TEXT("button class"), Start->GetStringField(TEXT("class")), FString(TEXT("Button")));
			TestTrue(TEXT("button has a ref"), Start->HasField(TEXT("ref")));
			TestFalse(TEXT("enabled is left out when true"), Start->HasField(TEXT("enabled")));
		}
		TestNull(TEXT("label is not listed twice"), ByName(Widgets, TEXT("StartLabel")).Get());
		const TSharedPtr<FJsonObject> Load = ByName(Widgets, TEXT("Load"));
		if (TestNotNull(TEXT("disabled button listed"), Load.Get()))
		{
			TestFalse(TEXT("disabled button says so"), Load->GetBoolField(TEXT("enabled")));
		}
		TestNotNull(TEXT("control without text"), ByName(Widgets, TEXT("Bare")).Get());
		TestNotNull(TEXT("check box without text"), ByName(Widgets, TEXT("Check")).Get());
		TestNull(TEXT("decoration left out"), ByName(Widgets, TEXT("Decoration")).Get());
		TestNull(TEXT("empty text left out"), ByName(Widgets, TEXT("EmptyText")).Get());
		TestNull(TEXT("collapsed left out"), ByName(Widgets, TEXT("Gone")).Get());
		TestNull(TEXT("zero opacity left out"), ByName(Widgets, TEXT("Ghost")).Get());
		TestNotNull(TEXT("active switcher page"), ByName(Widgets, TEXT("PageA")).Get());
		TestNull(TEXT("inactive switcher page left out"), ByName(Widgets, TEXT("PageB")).Get());

		int32 EntryCount = 0;
		for (const TSharedPtr<FJsonObject>& Widget : Widgets)
		{
			if (Widget->GetStringField(TEXT("name")) == TEXT("EntryLabel"))
			{
				++EntryCount;
				TestEqual(TEXT("entry text"), TextOf(Widget), FString(TEXT("Entry text")));
				TestFalse(TEXT("entry widgets carry no ref"), Widget->HasField(TEXT("ref")));
			}
		}
		TestEqual(TEXT("one dynamic entry and one list entry"), EntryCount, 2);
		TestFalse(TEXT("nothing cut"), Result.Data->GetBoolField(TEXT("truncated")));
		TestEqual(TEXT("widget_count"), static_cast<int32>(Result.Data->GetNumberField(TEXT("widget_count"))), Widgets.Num());

		const TSharedRef<FJsonObject> Bounded = CompactParams();
		Bounded->SetNumberField(TEXT("max_nodes"), 2);
		const FCortexCommandResult Cut = Run(Bounded);
		if (TestTrue(TEXT("bounded read succeeds"), Cut.bSuccess))
		{
			TestEqual(TEXT("max_nodes bounds the list"), Listed(Cut).Num(), 2);
			TestTrue(TEXT("cut is reported"), Cut.Data->GetBoolField(TEXT("truncated")));
		}

		for (const TCHAR* Refused : { TEXT("depth"), TEXT("include_hidden"), TEXT("out_path") })
		{
			const TSharedRef<FJsonObject> Mixed = CompactParams();
			if (FString(Refused) == TEXT("depth"))
			{
				Mixed->SetNumberField(Refused, 1);
			}
			else if (FString(Refused) == TEXT("include_hidden"))
			{
				Mixed->SetBoolField(Refused, true);
			}
			else
			{
				Mixed->SetStringField(Refused, TEXT("Saved/Cortex/compact.json"));
			}
			const FCortexCommandResult Result2 = Run(Mixed);
			TestEqual(FString::Printf(TEXT("compact refuses %s"), Refused),
				Result2.ErrorCode, FString(CortexErrorCodes::InvalidField));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		if (State->Host.IsValid())
		{
			State->Host->RemoveFromParent();
		}
		State->SlateHold.Reset();
		State->Host.Reset();
		if (State->EntryBlueprint.IsValid())
		{
			CortexTest::Retire(State->EntryBlueprint);
			State->EntryBlueprint.Reset();
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIE(this, false)));
	return true;
}
