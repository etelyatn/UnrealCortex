#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Types/MVVMFieldVariant.h"

class UBlueprint;
class UMVVMBlueprintView;
class UMVVMEditorSubsystem;
class UWidget;
class UWidgetBlueprint;
struct FMVVMBlueprintPropertyPath;
struct FMVVMBlueprintViewModelContext;
enum class EMVVMBlueprintViewModelContextCreationType : uint8;

/** Shared parameter, asset and field resolution for the mvvm domain. */
namespace CortexMVVM
{
	bool RequireString(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Name,
		FString& OutValue,
		FCortexCommandResult& OutError);

	/** Absent is fine and leaves OutValue unchanged; present but not a string is refused. */
	bool OptionalString(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Name,
		FString& OutValue,
		bool& bOutPresent,
		FCortexCommandResult& OutError);

	bool OptionalBool(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Name,
		bool& bInOutValue,
		FCortexCommandResult& OutError);

	bool OptionalNumber(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Name,
		double& InOutValue,
		bool& bOutPresent,
		FCortexCommandResult& OutError);

	UWidgetBlueprint* LoadWidgetBlueprint(const FString& AssetPath, FCortexCommandResult& OutError);
	UBlueprint* LoadBlueprintAsset(const FString& AssetPath, FCortexCommandResult& OutError);

	/** A viewmodel reference is a /Script class path or a Blueprint asset path; the class must be a notifying viewmodel. */
	UClass* ResolveViewModelClass(const FString& Reference, FCortexCommandResult& OutError);

	UMVVMEditorSubsystem* GetEditorSubsystem(FCortexCommandResult& OutError);

	/** Find an attached viewmodel by its name in the view, else by class when exactly one matches. */
	const FMVVMBlueprintViewModelContext* FindViewModelContext(
		const UMVVMBlueprintView* View,
		const FString& Reference,
		FCortexCommandResult& OutError);

	bool ResolveViewModelField(
		const FMVVMBlueprintViewModelContext& Context,
		const FString& FieldName,
		bool bWantFunction,
		UE::MVVM::FMVVMConstFieldVariant& OutField,
		FCortexCommandResult& OutError);

	enum class EWidgetFieldKind : uint8
	{
		Property,
		Delegate,
		Function,
		PropertyOrFunction,
	};

	bool ResolveWidgetField(
		UWidgetBlueprint* WidgetBlueprint,
		const FString& WidgetName,
		const FString& FieldName,
		EWidgetFieldKind Kind,
		UWidget*& OutWidget,
		UE::MVVM::FMVVMConstFieldVariant& OutField,
		FCortexCommandResult& OutError);

	FMVVMBlueprintPropertyPath MakeViewModelPath(
		const UWidgetBlueprint* WidgetBlueprint,
		const FMVVMBlueprintViewModelContext& Context,
		UE::MVVM::FMVVMConstFieldVariant Field);

	FMVVMBlueprintPropertyPath MakeWidgetPath(
		const UWidgetBlueprint* WidgetBlueprint,
		const FString& WidgetName,
		UE::MVVM::FMVVMConstFieldVariant Field);

	/** Describe one property path: source kind, owning widget/viewmodel, field names and display text. */
	TSharedPtr<FJsonObject> DescribePath(
		const UWidgetBlueprint* WidgetBlueprint,
		const UMVVMBlueprintView* View,
		const FMVVMBlueprintPropertyPath& Path);

	/** Recompile the widget blueprint and report status, counts and compiler messages (binding errors included). */
	TSharedPtr<FJsonObject> CompileAndReport(UBlueprint* Blueprint);

	/** True when the class registers FieldName (property or function) as a notifiable field. */
	bool IsFieldNotifyField(const UClass* Class, FName FieldName);

	bool SaveBlueprint(UBlueprint* Blueprint, FCortexCommandResult& OutError);

	/** Optional compile (default true) and save (default false) shared by every mutator. */
	struct FFinishOptions
	{
		bool bCompile = true;
		bool bSave = false;
	};
	bool ReadFinishOptions(
		const TSharedPtr<FJsonObject>& Params,
		FFinishOptions& OutOptions,
		FCortexCommandResult& OutError);

	/** Compile and/or save per options, attaching "compile" and "saved" to Data. */
	bool FinishMutation(
		UWidgetBlueprint* WidgetBlueprint,
		const FFinishOptions& Options,
		const TSharedPtr<FJsonObject>& Data,
		FCortexCommandResult& OutError);

	FString BlueprintStatusName(uint8 Status);

	FString CreationTypeName(EMVVMBlueprintViewModelContextCreationType CreationType);
}
