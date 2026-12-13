#include "Operations/CortexMVVMCommon.h"

#include "CortexCommandRouter.h"
#include "CortexMVVMErrorCodes.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Widget.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "FieldNotificationDeclaration.h"
#include "INotifyFieldValueChanged.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/KismetEditorUtilities.h"

#include "MVVMBlueprintView.h"
#include "MVVMBlueprintViewModelContext.h"
#include "MVVMBlueprintViewModelContext.h"
#include "MVVMEditorSubsystem.h"
#include "MVVMPropertyPath.h"
#include "MVVMViewModelBase.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "WidgetBlueprint.h"

namespace CortexMVVM
{
	bool RequireString(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Name,
		FString& OutValue,
		FCortexCommandResult& OutError)
	{
		const TSharedPtr<FJsonValue> Value = Params.IsValid() ? Params->TryGetField(Name) : nullptr;
		FString Text;
		if (!Value.IsValid() || Value->Type != EJson::String || !Value->TryGetString(Text) || Text.IsEmpty())
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Missing required string param: %s"), Name));
			return false;
		}
		OutValue = Text;
		return true;
	}

	bool OptionalString(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Name,
		FString& OutValue,
		bool& bOutPresent,
		FCortexCommandResult& OutError)
	{
		bOutPresent = false;
		const TSharedPtr<FJsonValue> Value = Params.IsValid() ? Params->TryGetField(Name) : nullptr;
		if (!Value.IsValid() || Value->IsNull())
		{
			return true;
		}
		FString Text;
		if (Value->Type != EJson::String || !Value->TryGetString(Text))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Param '%s' must be a string"), Name));
			return false;
		}
		OutValue = Text;
		bOutPresent = true;
		return true;
	}

	bool OptionalBool(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Name,
		bool& bInOutValue,
		FCortexCommandResult& OutError)
	{
		const TSharedPtr<FJsonValue> Value = Params.IsValid() ? Params->TryGetField(Name) : nullptr;
		if (!Value.IsValid() || Value->IsNull())
		{
			return true;
		}
		bool bParsed = false;
		if (Value->Type != EJson::Boolean || !Value->TryGetBool(bParsed))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Param '%s' must be a boolean"), Name));
			return false;
		}
		bInOutValue = bParsed;
		return true;
	}

	bool OptionalNumber(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Name,
		double& InOutValue,
		bool& bOutPresent,
		FCortexCommandResult& OutError)
	{
		bOutPresent = false;
		const TSharedPtr<FJsonValue> Value = Params.IsValid() ? Params->TryGetField(Name) : nullptr;
		if (!Value.IsValid() || Value->IsNull())
		{
			return true;
		}
		double Parsed = 0.0;
		if (Value->Type != EJson::Number || !Value->TryGetNumber(Parsed))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Param '%s' must be a number"), Name));
			return false;
		}
		InOutValue = Parsed;
		bOutPresent = true;
		return true;
	}

	namespace
	{
		/** Guarded load: a missing package never reaches LoadObject (which logs a SkipPackage warning). */
		template <typename T>
		T* LoadGuarded(const FString& AssetPath, const FString& Kind, FCortexCommandResult& OutError)
		{
			const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
			if (!FindPackage(nullptr, *PackageName) && !FPackageName::DoesPackageExist(PackageName))
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::AssetNotFound,
					FString::Printf(TEXT("%s not found: %s"), *Kind, *AssetPath));
				return nullptr;
			}
			T* Loaded = LoadObject<T>(nullptr, *AssetPath);
			if (Loaded == nullptr)
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::AssetNotFound,
					FString::Printf(TEXT("%s is not a %s: %s"), *AssetPath, *Kind, *AssetPath));
			}
			return Loaded;
		}
	}

	UWidgetBlueprint* LoadWidgetBlueprint(const FString& AssetPath, FCortexCommandResult& OutError)
	{
		return LoadGuarded<UWidgetBlueprint>(AssetPath, TEXT("Widget Blueprint"), OutError);
	}

	UBlueprint* LoadBlueprintAsset(const FString& AssetPath, FCortexCommandResult& OutError)
	{
		return LoadGuarded<UBlueprint>(AssetPath, TEXT("Blueprint"), OutError);
	}

	UClass* ResolveViewModelClass(const FString& Reference, FCortexCommandResult& OutError)
	{
		UClass* Class = nullptr;
		if (Reference.StartsWith(TEXT("/Script/")))
		{
			Class = FindObject<UClass>(nullptr, *Reference);
			if (Class == nullptr)
			{
				OutError = FCortexCommandRouter::Error(
					CortexMVVMErrorCodes::ViewModelNotFound,
					FString::Printf(TEXT("Viewmodel class not found: %s"), *Reference));
				return nullptr;
			}
		}
		else
		{
			UBlueprint* Blueprint = LoadBlueprintAsset(Reference, OutError);
			if (Blueprint == nullptr)
			{
				return nullptr;
			}
			Class = Blueprint->GeneratedClass;
			if (Class == nullptr)
			{
				OutError = FCortexCommandRouter::Error(
					CortexMVVMErrorCodes::ViewModelNotFound,
					FString::Printf(TEXT("Blueprint has no generated class yet (compile it first): %s"), *Reference));
				return nullptr;
			}
		}

		if (Class->IsChildOf(UWidget::StaticClass()) || !Class->ImplementsInterface(UNotifyFieldValueChanged::StaticClass()))
		{
			OutError = FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::ViewModelNotFound,
				FString::Printf(
					TEXT("%s is not a viewmodel: its class must derive from MVVMViewModelBase or implement NotifyFieldValueChanged"),
					*Reference));
			return nullptr;
		}
		return Class;
	}

	UMVVMEditorSubsystem* GetEditorSubsystem(FCortexCommandResult& OutError)
	{
		UMVVMEditorSubsystem* Subsystem = GEditor != nullptr ? GEditor->GetEditorSubsystem<UMVVMEditorSubsystem>() : nullptr;
		if (Subsystem == nullptr)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::EditorNotReady,
				TEXT("The MVVM editor subsystem is not available; is the ModelViewViewModel plugin enabled?"));
		}
		return Subsystem;
	}

	const FMVVMBlueprintViewModelContext* FindViewModelContext(
		const UMVVMBlueprintView* View,
		const FString& Reference,
		FCortexCommandResult& OutError)
	{
		const FMVVMBlueprintViewModelContext* Found = View->FindViewModel(FName(*Reference));
		if (Found != nullptr)
		{
			return Found;
		}

		TArray<FString> Names;
		for (const FMVVMBlueprintViewModelContext& Context : View->GetViewModels())
		{
			Names.Add(Context.GetViewModelName().ToString());
		}
		OutError = FCortexCommandRouter::Error(
			CortexMVVMErrorCodes::ViewModelNotFound,
			FString::Printf(
				TEXT("No viewmodel named '%s' is attached to this widget blueprint. Attached: [%s]"),
				*Reference,
				*FString::Join(Names, TEXT(", "))));
		return nullptr;
	}

	bool ResolveViewModelField(
		const FMVVMBlueprintViewModelContext& Context,
		const FString& FieldName,
		bool bWantFunction,
		UE::MVVM::FMVVMConstFieldVariant& OutField,
		FCortexCommandResult& OutError)
	{
		const UClass* Class = Context.GetViewModelClass();
		if (Class != nullptr)
		{
			// Members added to the viewmodel Blueprint after its last compile exist only once it is compiled.
			if (UBlueprint* Source = Cast<UBlueprint>(Class->ClassGeneratedBy))
			{
				if (Source->Status == BS_Dirty)
				{
					FKismetEditorUtilities::CompileBlueprint(Source, EBlueprintCompileOptions::SkipSave);
				}
			}
			if (bWantFunction)
			{
				if (const UFunction* Function = Class->FindFunctionByName(FName(*FieldName)))
				{
					OutField = UE::MVVM::FMVVMConstFieldVariant(Function);
					return true;
				}
			}
			else if (const FProperty* Property = FindFProperty<FProperty>(Class, FName(*FieldName)))
			{
				OutField = UE::MVVM::FMVVMConstFieldVariant(Property);
				return true;
			}
			else if (const UFunction* Getter = Class->FindFunctionByName(FName(*FieldName)))
			{
				OutField = UE::MVVM::FMVVMConstFieldVariant(Getter);
				return true;
			}
		}
		OutError = FCortexCommandRouter::Error(
			CortexMVVMErrorCodes::PropertyNotFound,
			FString::Printf(
				TEXT("Viewmodel '%s' (%s) has no %s '%s'"),
				*Context.GetViewModelName().ToString(),
				Class != nullptr ? *Class->GetName() : TEXT("?"),
				bWantFunction ? TEXT("function") : TEXT("property"),
				*FieldName));
		return false;
	}

	bool ResolveWidgetField(
		UWidgetBlueprint* WidgetBlueprint,
		const FString& WidgetName,
		const FString& FieldName,
		EWidgetFieldKind Kind,
		UWidget*& OutWidget,
		UE::MVVM::FMVVMConstFieldVariant& OutField,
		FCortexCommandResult& OutError)
	{
		OutWidget = WidgetBlueprint->WidgetTree != nullptr ? WidgetBlueprint->WidgetTree->FindWidget(FName(*WidgetName)) : nullptr;
		if (OutWidget == nullptr)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::WidgetNotFound,
				FString::Printf(TEXT("Widget '%s' not found in %s"), *WidgetName, *WidgetBlueprint->GetName()));
			return false;
		}

		const UClass* WidgetClass = OutWidget->GetClass();
		if (Kind == EWidgetFieldKind::Function || Kind == EWidgetFieldKind::PropertyOrFunction)
		{
			if (Kind == EWidgetFieldKind::Function || FindFProperty<FProperty>(WidgetClass, FName(*FieldName)) == nullptr)
			{
				if (const UFunction* Function = WidgetClass->FindFunctionByName(FName(*FieldName)))
				{
					OutField = UE::MVVM::FMVVMConstFieldVariant(Function);
					return true;
				}
			}
		}
		// Blueprint-callable wrappers of template-only widget functions are published as BP_<Name>
		// (ListView::BP_SetListItems for SetListItems); accept the name the engine documents.
		if (Kind == EWidgetFieldKind::PropertyOrFunction)
		{
			if (const UFunction* Wrapper = WidgetClass->FindFunctionByName(FName(*(TEXT("BP_") + FieldName))))
			{
				OutField = UE::MVVM::FMVVMConstFieldVariant(Wrapper);
				return true;
			}
		}
		if (Kind != EWidgetFieldKind::Function)
		{
			if (const FProperty* Property = FindFProperty<FProperty>(WidgetClass, FName(*FieldName)))
			{
				const bool bIsDelegate = CastField<FMulticastDelegateProperty>(Property) != nullptr;
				if (bIsDelegate == (Kind == EWidgetFieldKind::Delegate))
				{
					OutField = UE::MVVM::FMVVMConstFieldVariant(Property);
					return true;
				}
			}
		}

		OutError = FCortexCommandRouter::Error(
			CortexMVVMErrorCodes::PropertyNotFound,
			FString::Printf(
				TEXT("Widget '%s' (%s) has no %s '%s'"),
				*WidgetName,
				*WidgetClass->GetName(),
				Kind == EWidgetFieldKind::Delegate ? TEXT("event delegate") : (Kind == EWidgetFieldKind::Function ? TEXT("function") : TEXT("property")),
				*FieldName));
		return false;
	}

	FMVVMBlueprintPropertyPath MakeViewModelPath(
		const UWidgetBlueprint* WidgetBlueprint,
		const FMVVMBlueprintViewModelContext& Context,
		UE::MVVM::FMVVMConstFieldVariant Field)
	{
		FMVVMBlueprintPropertyPath Path;
		Path.SetViewModelId(Context.GetViewModelId());
		Path.SetPropertyPath(WidgetBlueprint, Field);
		return Path;
	}

	FMVVMBlueprintPropertyPath MakeWidgetPath(
		const UWidgetBlueprint* WidgetBlueprint,
		const FString& WidgetName,
		UE::MVVM::FMVVMConstFieldVariant Field)
	{
		FMVVMBlueprintPropertyPath Path;
		Path.SetWidgetName(FName(*WidgetName));
		Path.SetPropertyPath(WidgetBlueprint, Field);
		return Path;
	}

	TSharedPtr<FJsonObject> DescribePath(
		const UWidgetBlueprint* WidgetBlueprint,
		const UMVVMBlueprintView* View,
		const FMVVMBlueprintPropertyPath& Path)
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		const EMVVMBlueprintFieldPathSource Source = Path.GetSource(WidgetBlueprint);
		switch (Source)
		{
		case EMVVMBlueprintFieldPathSource::Widget:
			Json->SetStringField(TEXT("kind"), TEXT("widget"));
			Json->SetStringField(TEXT("widget"), Path.GetWidgetName().ToString());
			break;
		case EMVVMBlueprintFieldPathSource::ViewModel:
		{
			Json->SetStringField(TEXT("kind"), TEXT("viewmodel"));
			const FMVVMBlueprintViewModelContext* Context = View != nullptr ? View->FindViewModel(Path.GetViewModelId()) : nullptr;
			Json->SetStringField(TEXT("viewmodel"), Context != nullptr ? Context->GetViewModelName().ToString() : FString());
			Json->SetBoolField(TEXT("viewmodel_attached"), Context != nullptr);
			break;
		}
		case EMVVMBlueprintFieldPathSource::SelfContext:
			Json->SetStringField(TEXT("kind"), TEXT("self"));
			break;
		default:
			Json->SetStringField(TEXT("kind"), TEXT("none"));
			break;
		}

		TArray<TSharedPtr<FJsonValue>> Fields;
		for (const FMVVMBlueprintFieldPath& FieldPath : Path.GetFieldPaths())
		{
			Fields.Add(MakeShared<FJsonValueString>(FieldPath.GetRawFieldName().ToString()));
		}
		Json->SetArrayField(TEXT("fields"), Fields);
		Json->SetStringField(TEXT("text"), Path.ToString(WidgetBlueprint, false, false));
		return Json;
	}

	FString CreationTypeName(EMVVMBlueprintViewModelContextCreationType CreationType)
	{
		switch (CreationType)
		{
		case EMVVMBlueprintViewModelContextCreationType::Manual:
			return TEXT("manual");
		case EMVVMBlueprintViewModelContextCreationType::CreateInstance:
			return TEXT("create_instance");
		case EMVVMBlueprintViewModelContextCreationType::GlobalViewModelCollection:
			return TEXT("global");
		case EMVVMBlueprintViewModelContextCreationType::PropertyPath:
			return TEXT("property_path");
		case EMVVMBlueprintViewModelContextCreationType::Resolver:
			return TEXT("resolver");
		case EMVVMBlueprintViewModelContextCreationType::Context:
			return TEXT("context");
		default:
			return TEXT("unknown");
		}
	}

	FString BlueprintStatusName(uint8 Status)
	{
		switch (static_cast<EBlueprintStatus>(Status))
		{
		case BS_UpToDate:
			return TEXT("up_to_date");
		case BS_UpToDateWithWarnings:
			return TEXT("up_to_date_with_warnings");
		case BS_Dirty:
			return TEXT("dirty");
		case BS_Error:
			return TEXT("error");
		case BS_BeingCreated:
			return TEXT("being_created");
		default:
			return TEXT("unknown");
		}
	}

	bool IsFieldNotifyField(const UClass* Class, FName FieldName)
	{
		if (Class == nullptr)
		{
			return false;
		}
		const INotifyFieldValueChanged* Notifier = Cast<INotifyFieldValueChanged>(Class->GetDefaultObject());
		if (Notifier == nullptr)
		{
			return false;
		}
		bool bFound = false;
		Notifier->GetFieldNotificationDescriptor().ForEachField(
			Class,
			[&bFound, FieldName](UE::FieldNotification::FFieldId FieldId)
			{
				if (FieldId.GetName() == FieldName)
				{
					bFound = true;
					return false;
				}
				return true;
			});
		return bFound;
	}

	TSharedPtr<FJsonObject> CompileAndReport(UBlueprint* WidgetBlueprint)
	{
		FCompilerResultsLog Results;
		Results.bSilentMode = true;
		// SkipSave: the project's Save on Compile setting must not write a package behind a saved:false answer.
		FKismetEditorUtilities::CompileBlueprint(
			WidgetBlueprint, EBlueprintCompileOptions::SkipGarbageCollection | EBlueprintCompileOptions::SkipSave, &Results);

		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetStringField(TEXT("status"), BlueprintStatusName(static_cast<uint8>(WidgetBlueprint->Status)));
		Json->SetBoolField(
			TEXT("compiled"),
			WidgetBlueprint->Status == BS_UpToDate || WidgetBlueprint->Status == BS_UpToDateWithWarnings);
		Json->SetNumberField(TEXT("error_count"), Results.NumErrors);
		Json->SetNumberField(TEXT("warning_count"), Results.NumWarnings);

		constexpr int32 MaxMessages = 50;
		TArray<TSharedPtr<FJsonValue>> Messages;
		for (const TSharedRef<FTokenizedMessage>& Message : Results.Messages)
		{
			if (Message->GetSeverity() > EMessageSeverity::Warning)
			{
				continue;
			}
			if (Messages.Num() >= MaxMessages)
			{
				break;
			}
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(
				TEXT("severity"), Message->GetSeverity() == EMessageSeverity::Error ? TEXT("error") : TEXT("warning"));
			Entry->SetStringField(TEXT("message"), Message->ToText().ToString());
			Messages.Add(MakeShared<FJsonValueObject>(Entry));
		}
		Json->SetArrayField(TEXT("messages"), Messages);
		return Json;
	}

	bool SaveBlueprint(UBlueprint* Blueprint, FCortexCommandResult& OutError)
	{
		UPackage* Package = Blueprint->GetOutermost();
		const FString PackageFilename = FPackageName::LongPackageNameToFilename(
			Package->GetName(), FPackageName::GetAssetPackageExtension());
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Package, Blueprint, *PackageFilename, SaveArgs))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::SerializationError,
				FString::Printf(TEXT("Failed to save package %s"), *Package->GetName()));
			return false;
		}
		return true;
	}

	bool ReadFinishOptions(
		const TSharedPtr<FJsonObject>& Params,
		FFinishOptions& OutOptions,
		FCortexCommandResult& OutError)
	{
		return OptionalBool(Params, TEXT("compile"), OutOptions.bCompile, OutError)
			&& OptionalBool(Params, TEXT("save"), OutOptions.bSave, OutError);
	}

	bool FinishMutation(
		UWidgetBlueprint* WidgetBlueprint,
		const FFinishOptions& Options,
		const TSharedPtr<FJsonObject>& Data,
		FCortexCommandResult& OutError)
	{
		WidgetBlueprint->Modify();
		FBlueprintEditorUtils::MarkBlueprintAsModified(WidgetBlueprint);

		const bool bCompile = Options.bCompile || Options.bSave;
		if (bCompile)
		{
			Data->SetObjectField(TEXT("compile"), CompileAndReport(WidgetBlueprint));
		}
		else
		{
			TSharedPtr<FJsonObject> Skipped = MakeShared<FJsonObject>();
			Skipped->SetStringField(TEXT("status"), BlueprintStatusName(static_cast<uint8>(WidgetBlueprint->Status)));
			Skipped->SetBoolField(TEXT("compiled"), false);
			Skipped->SetStringField(TEXT("note"), TEXT("Not compiled: the bindings are not active until the widget blueprint is compiled"));
			Data->SetObjectField(TEXT("compile"), Skipped);
		}
		if (Options.bSave)
		{
			if (!SaveBlueprint(WidgetBlueprint, OutError))
			{
				return false;
			}
		}
		Data->SetBoolField(TEXT("saved"), Options.bSave);
		return true;
	}
}
