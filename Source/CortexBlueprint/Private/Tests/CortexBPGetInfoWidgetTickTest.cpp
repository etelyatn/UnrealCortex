// #295: blueprint.get_info exposes the Widget Blueprint compiler's tick prediction
// (TickFrequency/TickPrediction/TickPredictionReason), so a reparent that starts per-frame ticking is inspectable.

#include "Misc/AutomationTest.h"

#include "Blueprint/UserWidget.h"
#include "CortexAdoptTestHelpers.h"
#include "CortexBPCommandHandler.h"
#include "CortexBPEmbeddedTestTypes.h"
#include "CortexBPReparentTestSupport.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Actor.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Operations/CortexBPReparentOps.h"
#include "UObject/UnrealType.h"

namespace CortexIssue295WidgetTickTest
{
	struct FScope
	{
		TArray<UBlueprint*> Blueprints;
		FScope() = default;
		FScope(const FScope&) = delete;
		FScope& operator=(const FScope&) = delete;
		~FScope()
		{
			CortexAdoptTest::ResetUndoHistory();
			for (UBlueprint* Blueprint : Blueprints)
			{
				if (Blueprint != nullptr)
				{
					// Reparent compiles and dirties the fixture package; retire it cleanly.
					Blueprint->GetOutermost()->SetDirtyFlag(false);
				}
				CortexAdoptTest::Discard(Blueprint);
			}
		}
	};

	UClass* WidgetBlueprintClass()
	{
		static UClass* Class = FindObject<UClass>(nullptr, TEXT("/Script/UMGEditor.WidgetBlueprint"));
		return Class;
	}

	UBlueprint* MakeWidgetBlueprint(FScope& Scope, const TCHAR* Name, UClass* Parent)
	{
		UClass* Class = WidgetBlueprintClass();
		UBlueprint* Blueprint = Class != nullptr ? CortexAdoptTest::MakeBlueprint(Name, Parent, nullptr, Class) : nullptr;
		if (Blueprint != nullptr)
		{
			Scope.Blueprints.Add(Blueprint);
		}
		return Blueprint;
	}

	UBlueprint* MakeBlueprint(FScope& Scope, const TCHAR* Name, UClass* Parent)
	{
		UBlueprint* Blueprint = CortexAdoptTest::MakeBlueprint(Name, Parent);
		if (Blueprint != nullptr)
		{
			Scope.Blueprints.Add(Blueprint);
		}
		return Blueprint;
	}

	FCortexCommandResult GetInfo(const UBlueprint* Blueprint)
	{
		FCortexBPCommandHandler Handler;
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		return Handler.Execute(TEXT("get_info"), Params);
	}

	/** Asserts a string field exists (an omitted field must not pass as an empty string) and returns it. */
	bool TestStringField(FAutomationTestBase& Test, const TSharedPtr<FJsonObject>& Data, const TCHAR* Field, const TCHAR* Expected)
	{
		if (!Test.TestTrue(FString::Printf(TEXT("%s is present"), Field), Data.IsValid() && Data->HasField(Field)))
		{
			return false;
		}
		FString Actual;
		if (!Test.TestTrue(FString::Printf(TEXT("%s is a string"), Field), Data->TryGetStringField(Field, Actual)))
		{
			return false;
		}
		return Test.TestEqual(Field, Actual, FString(Expected));
	}

	/** The live enum property's name; the response must echo the compiler-owned value, not a recomputed guess. */
	FString LiveEnumName(const UObject* Object, const TCHAR* PropertyName)
	{
		const FEnumProperty* EnumProperty = Object != nullptr
			? CastField<FEnumProperty>(Object->GetClass()->FindPropertyByName(PropertyName)) : nullptr;
		if (EnumProperty == nullptr || EnumProperty->GetEnum() == nullptr || EnumProperty->GetUnderlyingProperty() == nullptr)
		{
			return FString();
		}
		return EnumProperty->GetEnum()->GetNameStringByValue(
			EnumProperty->GetUnderlyingProperty()->GetSignedIntPropertyValue(
				EnumProperty->ContainerPtrToValuePtr<void>(Object)));
	}

	void SetLiveEnumValue(UObject* Object, const TCHAR* PropertyName, int64 Value)
	{
		const FEnumProperty* EnumProperty = Object != nullptr
			? CastField<FEnumProperty>(Object->GetClass()->FindPropertyByName(PropertyName)) : nullptr;
		if (EnumProperty != nullptr && EnumProperty->GetUnderlyingProperty() != nullptr)
		{
			EnumProperty->GetUnderlyingProperty()->SetIntPropertyValue(
				EnumProperty->ContainerPtrToValuePtr<void>(Object), Value);
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPGetInfoWidgetTickTest,
	"Cortex.Blueprint.GetInfo.WidgetTickPrediction",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPGetInfoWidgetTickTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue295WidgetTickTest;

	UClass* UserWidgetClass = FindObject<UClass>(nullptr, TEXT("/Script/UMG.UserWidget"));
	if (WidgetBlueprintClass() == nullptr || UserWidgetClass == nullptr)
	{
		AddInfo(TEXT("UMG editor classes unavailable; skipping the Widget Blueprint tick readback test"));
		return true;
	}
	FScope Scope;

	UBlueprint* Widget = MakeWidgetBlueprint(Scope, TEXT("WBP_Tick295"), UserWidgetClass);
	UBlueprint* NeverWidget = MakeWidgetBlueprint(Scope, TEXT("WBP_TickNever295"), UserWidgetClass);
	UBlueprint* Actor = MakeBlueprint(Scope, TEXT("BP_Tick295"), AActor::StaticClass());
	if (!TestNotNull(TEXT("Widget Blueprint"), Widget) || !TestNotNull(TEXT("Never Widget Blueprint"), NeverWidget)
		|| !TestNotNull(TEXT("Plain Blueprint"), Actor)
		|| !TestNotNull(TEXT("Widget generated class"), Widget->GeneratedClass.Get())
		|| !TestNotNull(TEXT("Never Widget generated class"), NeverWidget->GeneratedClass.Get()))
	{
		return false;
	}

	// A Widget Blueprint directly under UUserWidget inherits its DisableNativeTick metadata, has no script Tick,
	// no animations and no latent actions: the compiler predicts WontTick and records no reason.
	FCortexCommandResult Info = GetInfo(Widget);
	if (TestTrue(FString::Printf(TEXT("get_info succeeds: %s"), *Info.ErrorMessage), Info.bSuccess) && Info.Data.IsValid())
	{
		TestStringField(*this, Info.Data, TEXT("tick_frequency"), TEXT("Auto"));
		TestStringField(*this, Info.Data, TEXT("tick_prediction"), TEXT("WontTick"));
		TestStringField(*this, Info.Data, TEXT("tick_prediction_reason"), TEXT(""));
		TestStringField(*this, Info.Data, TEXT("tick_frequency"), *LiveEnumName(Widget, TEXT("TickFrequency")));
		TestStringField(*this, Info.Data, TEXT("tick_prediction"), *LiveEnumName(Widget, TEXT("TickPrediction")));
	}

	// The tick contract belongs to Widget Blueprints only.
	Info = GetInfo(Actor);
	if (TestTrue(TEXT("plain Blueprint get_info succeeds"), Info.bSuccess) && Info.Data.IsValid())
	{
		TestFalse(TEXT("tick_frequency absent on a non-widget Blueprint"), Info.Data->HasField(TEXT("tick_frequency")));
		TestFalse(TEXT("tick_prediction absent on a non-widget Blueprint"), Info.Data->HasField(TEXT("tick_prediction")));
		TestFalse(TEXT("tick_prediction_reason absent on a non-widget Blueprint"), Info.Data->HasField(TEXT("tick_prediction_reason")));
	}

	// Reparenting to a native UUserWidget subclass without DisableNativeTick makes the widget tick every frame.
	// The reparent command compiles, and get_info must surface WillTick/Native instead of the old has_tick=false.
	const FCortexCommandResult Reparent = FCortexBPReparentOps::Execute(
		CortexReparentTest::ReparentParams(Widget, UCortexBPEmbeddedWidgetBase::StaticClass()->GetPathName()));
	if (!TestTrue(FString::Printf(TEXT("reparent to the native parent succeeds: %s %s"), *Reparent.ErrorCode, *Reparent.ErrorMessage),
			Reparent.bSuccess))
	{
		return false;
	}
	Info = GetInfo(Widget);
	if (TestTrue(TEXT("get_info succeeds after reparent"), Info.bSuccess) && Info.Data.IsValid())
	{
		TestStringField(*this, Info.Data, TEXT("tick_frequency"), TEXT("Auto"));
		TestStringField(*this, Info.Data, TEXT("tick_prediction"), TEXT("WillTick"));
		TestStringField(*this, Info.Data, TEXT("tick_prediction_reason"), TEXT("Native"));
	}

	// Never is the other EWidgetTickFrequency value; class defaults are the public way to set it, and the next
	// compile copies the desired frequency into the Blueprint property that get_info echoes. The isolated widget
	// keeps its DisableNativeTick parent, so "never tick" is a valid setting and the compiler emits no warning.
	if (UUserWidget* DefaultWidget = Cast<UUserWidget>(NeverWidget->GeneratedClass->GetDefaultObject()))
	{
		SetLiveEnumValue(DefaultWidget, TEXT("TickFrequency"), 0 /* Never */);
	}
	FKismetEditorUtilities::CompileBlueprint(NeverWidget);
	Info = GetInfo(NeverWidget);
	if (TestTrue(TEXT("get_info succeeds for a never-ticking widget"), Info.bSuccess) && Info.Data.IsValid())
	{
		TestStringField(*this, Info.Data, TEXT("tick_frequency"), TEXT("Never"));
		TestStringField(*this, Info.Data, TEXT("tick_prediction"), TEXT("WontTick"));
		TestStringField(*this, Info.Data, TEXT("tick_prediction_reason"), TEXT(""));
	}
	return true;
}
