#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/TextBlock.h"
#include "CortexCommandRouter.h"
#include "CortexMVVMCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Blueprint.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "CortexTestRetire.h"

/** In-memory fixtures and JSON helpers for the mvvm domain tests (prefix MVVMTest avoids unity-build collisions). */
namespace MVVMTest
{
	inline FCortexCommandResult Run(const TCHAR* Command, const TSharedPtr<FJsonObject>& Params)
	{
		FCortexMVVMCommandHandler Handler;
		return Handler.Execute(Command, Params);
	}

	inline TSharedPtr<FJsonObject> Params(
		std::initializer_list<TPair<const TCHAR*, FString>> Strings,
		std::initializer_list<TPair<const TCHAR*, bool>> Bools = {})
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		for (const TPair<const TCHAR*, FString>& Entry : Strings)
		{
			Json->SetStringField(Entry.Key, Entry.Value);
		}
		for (const TPair<const TCHAR*, bool>& Entry : Bools)
		{
			Json->SetBoolField(Entry.Key, Entry.Value);
		}
		return Json;
	}

	inline FString ErrorText(const FCortexCommandResult& Result)
	{
		return FString::Printf(TEXT("%s: %s"), *Result.ErrorCode, *Result.ErrorMessage);
	}

	inline bool ExpectOk(FAutomationTestBase& Test, const TCHAR* What, const FCortexCommandResult& Result)
	{
		const bool bOk = Result.bSuccess && Result.Data.IsValid();
		Test.TestTrue(FString::Printf(TEXT("%s should succeed (%s)"), What, *ErrorText(Result)), bOk);
		return bOk;
	}

	inline bool ExpectError(FAutomationTestBase& Test, const TCHAR* What, const FCortexCommandResult& Result, const FString& Code)
	{
		Test.TestFalse(FString::Printf(TEXT("%s should fail"), What), Result.bSuccess);
		Test.TestEqual(FString::Printf(TEXT("%s error code"), What), Result.ErrorCode, Code);
		return !Result.bSuccess && Result.ErrorCode == Code;
	}

	inline TSharedPtr<FJsonObject> Sub(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Out = nullptr;
		return (Object.IsValid() && Object->TryGetObjectField(Field, Out) && Out != nullptr) ? *Out : nullptr;
	}

	inline FString Str(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		FString Out;
		if (Object.IsValid())
		{
			Object->TryGetStringField(Field, Out);
		}
		return Out;
	}

	inline TArray<TSharedPtr<FJsonObject>> Objects(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		TArray<TSharedPtr<FJsonObject>> Out;
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (Object.IsValid() && Object->TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				Out.Add(Value->AsObject());
			}
		}
		return Out;
	}

	/** A compiled-able Widget Blueprint with a canvas root, two text blocks and a button, kept in memory. */
	struct FFixture
	{
		FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(8);
		FString ViewModelPath;
		TStrongObjectPtr<UWidgetBlueprint> Widget;
		TArray<TStrongObjectPtr<UObject>> Extra;

		FString WidgetPath() const { return Widget->GetPathName(); }

		static UWidgetBlueprint* MakeWidgetBlueprint(const FString& Name, bool bWithWidgets)
		{
			UPackage* Package = CreatePackage(*FString::Printf(TEXT("/Game/Temp/CortexMVVMTest/%s"), *Name));
			UWidgetBlueprint* Blueprint = CastChecked<UWidgetBlueprint>(FKismetEditorUtilities::CreateBlueprint(
				UUserWidget::StaticClass(), Package, FName(*Name), BPTYPE_Normal,
				UWidgetBlueprint::StaticClass(), UWidgetBlueprintGeneratedClass::StaticClass(), NAME_None));
			Blueprint->SetFlags(RF_Transactional);
			UCanvasPanel* Root = Blueprint->WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("Root"));
			Blueprint->WidgetTree->RootWidget = Root;
			if (bWithWidgets)
			{
				Root->AddChild(Blueprint->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("TitleText")));
				Root->AddChild(Blueprint->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("CountText")));
				Root->AddChild(Blueprint->WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("Btn")));
			}
			return Blueprint;
		}

		bool Init(FAutomationTestBase& Test)
		{
			Widget = TStrongObjectPtr<UWidgetBlueprint>(MakeWidgetBlueprint(FString::Printf(TEXT("WBP_MVVM_%s"), *Suffix), true));
			ViewModelPath = FString::Printf(TEXT("/Game/Temp/CortexMVVMTest/VM_%s"), *Suffix);
			const FCortexCommandResult Created = Run(
				TEXT("create_viewmodel"), Params({{TEXT("asset_path"), ViewModelPath}}, {{TEXT("save"), false}}));
			if (!ExpectOk(Test, TEXT("fixture create_viewmodel"), Created))
			{
				return false;
			}
			return ExpectOk(Test, TEXT("fixture add Title"), Run(TEXT("add_property"), Params({{TEXT("viewmodel"), ViewModelPath}, {TEXT("name"), TEXT("Title")}, {TEXT("type"), TEXT("text")}})))
				&& ExpectOk(Test, TEXT("fixture add Count"), Run(TEXT("add_property"), Params({{TEXT("viewmodel"), ViewModelPath}, {TEXT("name"), TEXT("Count")}, {TEXT("type"), TEXT("int")}})));
		}

		FCortexCommandResult Attach(const TCHAR* Name = TEXT("PlayerVM"))
		{
			return Run(TEXT("attach"), Params({{TEXT("widget_blueprint"), WidgetPath()}, {TEXT("viewmodel"), ViewModelPath}, {TEXT("name"), Name}, {TEXT("creation_type"), TEXT("create_instance")}}));
		}

		FCortexCommandResult AttachManual(const TCHAR* Name)
		{
			return Run(TEXT("attach"), Params({{TEXT("widget_blueprint"), WidgetPath()}, {TEXT("viewmodel"), ViewModelPath}, {TEXT("name"), Name}}));
		}

		~FFixture()
		{
			if (UWidgetBlueprint* Blueprint = Widget.Get())
			{
				CortexTest::Retire(Blueprint);
				CortexTest::Retire(Blueprint->GetPackage());
			}
			if (UBlueprint* ViewModel = FindObject<UBlueprint>(nullptr, *(ViewModelPath + TEXT(".") + FPackageName::GetShortName(ViewModelPath))))
			{
				CortexTest::Retire(ViewModel);
				CortexTest::Retire(ViewModel->GetPackage());
			}
		}
	};
}
