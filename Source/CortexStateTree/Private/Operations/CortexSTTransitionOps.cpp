#include "Operations/CortexSTTransitionOps.h"

#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "CortexSTCompat.h"
#include "CortexSTTypes.h"
#include "CortexStateTreeModule.h"
#include "Logging/TokenizedMessage.h"
#include "Misc/PackageName.h"
#include "Operations/CortexSTAssetOps.h"
#include "Operations/CortexSTBindingEditOps.h"
#include "Operations/CortexSTTransitionPatch.h"
#include "Operations/CortexSTValidationOps.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "StateTree.h"
#include "StateTreeCompilerLog.h"
#include "StateTreeEditorData.h"
#include "StateTreeState.h"
#include "StateTreeTypes.h"

namespace
{
struct FCortexSTTransitionRef
{
	FString Id;
	int32 Index = INDEX_NONE;
	FStateTreeTransition* Transition = nullptr;
	FCortexSTStateRef SourceStateRef;
};

FString MakeTransitionLocalToken(const FString& OwnerStateId, const int32 TransitionIndex)
{
	return FString::Printf(TEXT("transition:%s:%d"), *OwnerStateId, TransitionIndex);
}

FString GetTransitionIdentifier(const FCortexSTStateRef& SourceStateRef, const FStateTreeTransition& Transition, const int32 TransitionIndex)
{
	if (Transition.ID.IsValid())
	{
		return Transition.ID.ToString(EGuidFormats::DigitsWithHyphens);
	}

	return MakeTransitionLocalToken(SourceStateRef.Id, TransitionIndex);
}

bool TryParseTransitionToken(const FString& TransitionId, FString& OutOwnerStateId, int32& OutIndex)
{
	TArray<FString> Parts;
	TransitionId.ParseIntoArray(Parts, TEXT(":"), true);
	if (Parts.Num() != 3 || Parts[0] != TEXT("transition"))
	{
		return false;
	}

	if (Parts[1].IsEmpty())
	{
		return false;
	}

	int32 ParsedIndex = INDEX_NONE;
	if (!LexTryParseString(ParsedIndex, *Parts[2]) || ParsedIndex < 0)
	{
		return false;
	}

	OutOwnerStateId = Parts[1];
	OutIndex = ParsedIndex;
	return true;
}

bool ResolveTransition(
	const FCortexSTAssetContext& Context,
	const TSharedPtr<FJsonObject>& Params,
	FCortexSTTransitionRef& OutTransitionRef,
	FCortexCommandResult& OutError)
{
	FString TransitionId;
	if (!CortexST::GetRequiredString(Params, TEXT("transition_id"), TransitionId, OutError))
	{
		return false;
	}

	FString TokenOwnerStateId;
	int32 TokenIndex = INDEX_NONE;
	const bool bHasToken = TryParseTransitionToken(TransitionId, TokenOwnerStateId, TokenIndex);

	FCortexSTStateRef SourceStateRef;
	const bool bHasOwnerSelector =
		Params.IsValid()
		&& (Params->HasField(TEXT("state_id")) || Params->HasField(TEXT("state_path")));

	if (bHasOwnerSelector)
	{
		if (!CortexSTTransition::ResolveStateBySelector(Context, Params, TEXT("state_id"), TEXT("state_path"), false, SourceStateRef, OutError))
		{
			return false;
		}
	}
	else if (bHasToken)
	{
		TSharedPtr<FJsonObject> OwnerParams = MakeShared<FJsonObject>();
		OwnerParams->SetStringField(TEXT("state_id"), TokenOwnerStateId);
		if (!CortexST::ResolveState(Context, OwnerParams, SourceStateRef, OutError))
		{
			return false;
		}
	}

	if (bHasToken)
	{
		if (SourceStateRef.State == nullptr || SourceStateRef.Id != TokenOwnerStateId)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::StateTreeTransitionNotFound,
				FString::Printf(TEXT("StateTree transition not found: %s"), *TransitionId));
			return false;
		}

		if (!SourceStateRef.State->Transitions.IsValidIndex(TokenIndex))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::StateTreeTransitionNotFound,
				FString::Printf(TEXT("StateTree transition not found: %s"), *TransitionId));
			return false;
		}

		FStateTreeTransition& Transition = SourceStateRef.State->Transitions[TokenIndex];
		if (Transition.ID.IsValid())
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::StateTreeTransitionNotFound,
				FString::Printf(TEXT("StateTree transition not found: %s"), *TransitionId));
			return false;
		}

		OutTransitionRef.Id = TransitionId;
		OutTransitionRef.Index = TokenIndex;
		OutTransitionRef.Transition = &Transition;
		OutTransitionRef.SourceStateRef = SourceStateRef;
		return true;
	}

	auto TryFindInState = [&OutTransitionRef, &TransitionId](const FCortexSTStateRef& CandidateStateRef) -> bool
	{
		if (CandidateStateRef.State == nullptr)
		{
			return false;
		}

		for (int32 TransitionIndex = 0; TransitionIndex < CandidateStateRef.State->Transitions.Num(); ++TransitionIndex)
		{
			FStateTreeTransition& Transition = CandidateStateRef.State->Transitions[TransitionIndex];
			const FString CandidateId = GetTransitionIdentifier(CandidateStateRef, Transition, TransitionIndex);
			if (CandidateId == TransitionId)
			{
				OutTransitionRef.Id = CandidateId;
				OutTransitionRef.Index = TransitionIndex;
				OutTransitionRef.Transition = &Transition;
				OutTransitionRef.SourceStateRef = CandidateStateRef;
				return true;
			}
		}

		return false;
	};

	if (SourceStateRef.State != nullptr)
	{
		if (TryFindInState(SourceStateRef))
		{
			return true;
		}
	}
	else
	{
		TArray<FCortexSTStateRef> States;
		CortexST::CollectAllStates(Context, States);
		for (const FCortexSTStateRef& CandidateStateRef : States)
		{
			if (TryFindInState(CandidateStateRef))
			{
				return true;
			}
		}
	}

	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::StateTreeTransitionNotFound,
		FString::Printf(TEXT("StateTree transition not found: %s"), *TransitionId));
	return false;
}

TSharedPtr<FJsonObject> BuildTransitionMutationSuccessData(
	const FString& AssetPath,
	const FString& TransitionId,
	const FCortexSTStateRef& SourceStateRef,
	const TSharedPtr<FJsonObject>& Validation,
	const TSharedPtr<FJsonObject>& Fingerprint)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetStringField(TEXT("transition_id"), TransitionId);
	Data->SetStringField(TEXT("source_state_id"), SourceStateRef.Id);
	Data->SetStringField(TEXT("source_state_path"), SourceStateRef.Path);
	Data->SetBoolField(TEXT("updated"), true);
	if (Validation.IsValid())
	{
		Data->SetObjectField(TEXT("validation"), Validation);
	}
	if (Fingerprint.IsValid())
	{
		Data->SetObjectField(TEXT("fingerprint"), Fingerprint);
	}
	return Data;
}

FString LexToStringTransitionOpsSeverity(const EMessageSeverity::Type Severity)
{
	switch (Severity)
	{
	case EMessageSeverity::Error:
		return TEXT("error");
	case EMessageSeverity::PerformanceWarning:
	case EMessageSeverity::Warning:
		return TEXT("warning");
	case EMessageSeverity::Info:
	default:
		return TEXT("info");
	}
}

bool IsTransitionOpsErrorSeverity(const EMessageSeverity::Type Severity)
{
	return Severity == EMessageSeverity::Error || static_cast<int32>(Severity) < static_cast<int32>(EMessageSeverity::Error);
}

bool IsTransitionOpsWarningSeverity(const EMessageSeverity::Type Severity)
{
	return Severity == EMessageSeverity::PerformanceWarning || Severity == EMessageSeverity::Warning;
}

TSharedPtr<FJsonObject> BuildTransitionCompileDiagnostics(
	const FString& AssetPath,
	const FCortexSTTransitionRef& TransitionRef,
	UStateTree* StateTree,
	const FStateTreeCompilerLog& CompileLog,
	const bool bCompiled)
{
	TArray<TSharedRef<FTokenizedMessage>> TokenizedMessages = CortexSTCompat::GetCompilerLogTokenizedMessages(CompileLog);
	TArray<TSharedPtr<FJsonValue>> Diagnostics;
	Diagnostics.Reserve(TokenizedMessages.Num());

	int32 ErrorCount = 0;
	int32 WarningCount = 0;
	for (const TSharedRef<FTokenizedMessage>& TokenizedMessage : TokenizedMessages)
	{
		const EMessageSeverity::Type Severity = TokenizedMessage->GetSeverity();
		if (IsTransitionOpsErrorSeverity(Severity))
		{
			++ErrorCount;
		}
		else if (IsTransitionOpsWarningSeverity(Severity))
		{
			++WarningCount;
		}

		TSharedPtr<FJsonObject> Diagnostic = MakeShared<FJsonObject>();
		Diagnostic->SetStringField(TEXT("severity"), LexToStringTransitionOpsSeverity(Severity));
		Diagnostic->SetStringField(TEXT("message"), TokenizedMessage->ToText().ToString());
		Diagnostics.Add(MakeShared<FJsonValueObject>(Diagnostic));
	}

	if (!bCompiled && ErrorCount == 0)
	{
		++ErrorCount;
		TSharedPtr<FJsonObject> Diagnostic = MakeShared<FJsonObject>();
		Diagnostic->SetStringField(TEXT("severity"), TEXT("error"));
		Diagnostic->SetStringField(TEXT("message"), TEXT("StateTree compilation failed"));
		Diagnostics.Add(MakeShared<FJsonValueObject>(Diagnostic));
	}

	const FString Status = ErrorCount > 0 ? TEXT("error") : (WarningCount > 0 ? TEXT("warning") : TEXT("success"));

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetStringField(TEXT("transition_id"), TransitionRef.Id);
	Data->SetStringField(TEXT("source_state_id"), TransitionRef.SourceStateRef.Id);
	Data->SetStringField(TEXT("source_state_path"), TransitionRef.SourceStateRef.Path);
	Data->SetBoolField(TEXT("updated"), true);
	Data->SetStringField(TEXT("status"), Status);
	Data->SetStringField(TEXT("compile_status"), Status);
	Data->SetNumberField(TEXT("error_count"), ErrorCount);
	Data->SetNumberField(TEXT("warning_count"), WarningCount);
	Data->SetArrayField(TEXT("diagnostics"), Diagnostics);
	Data->SetObjectField(TEXT("fingerprint"), CortexST::MakeFingerprint(StateTree));
	return Data;
}

FCortexCommandResult FinalizeTransitionMutation(
	const FCortexSTAssetContext& Context,
	const TSharedPtr<FJsonObject>& Params,
	const FCortexSTTransitionRef& TransitionRef)
{
	const FCortexCommandResult FixupResult = FCortexSTValidationOps::RunPostMutationFixups(Context.StateTree);
	if (!FixupResult.bSuccess)
	{
		return FixupResult;
	}

	Context.StateTree->MarkPackageDirty();
	// PIE has to know the compiled data is stale, as after an edit in the StateTree editor.
	CortexSTCompat::MarkStateTreeModified(Context.StateTree);

	TSharedPtr<FJsonObject> Validation;
	TSharedPtr<FJsonObject> Fingerprint;
	if (FixupResult.Data.IsValid())
	{
		if (FixupResult.Data->HasTypedField<EJson::Object>(TEXT("validation")))
		{
			Validation = FixupResult.Data->GetObjectField(TEXT("validation"));
		}
		if (FixupResult.Data->HasTypedField<EJson::Object>(TEXT("fingerprint")))
		{
			Fingerprint = FixupResult.Data->GetObjectField(TEXT("fingerprint"));
		}
	}

	TSharedPtr<FJsonObject> Data = BuildTransitionMutationSuccessData(
		Context.AssetPath,
		TransitionRef.Id,
		TransitionRef.SourceStateRef,
		Validation,
		Fingerprint);

	if (CortexST::GetOptionalBool(Params, TEXT("compile"), false))
	{
		const bool bWasReady = Context.StateTree->IsReadyToRun();
		const uint32 PreviousCompiledHash = Context.StateTree->LastCompiledEditorDataHash;

		FStateTreeCompilerLog CompileLog;
		const bool bCompiled = CortexSTCompat::CompileStateTree(Context.StateTree, CompileLog);

		const bool bIsReady = Context.StateTree->IsReadyToRun();
		const uint32 CurrentCompiledHash = Context.StateTree->LastCompiledEditorDataHash;
		if (bWasReady != bIsReady || PreviousCompiledHash != CurrentCompiledHash)
		{
			Context.StateTree->MarkPackageDirty();
		}

		TSharedPtr<FJsonObject> CompileData = BuildTransitionCompileDiagnostics(
			Context.AssetPath,
			TransitionRef,
			Context.StateTree,
			CompileLog,
			bCompiled);
		if (Validation.IsValid())
		{
			CompileData->SetObjectField(TEXT("validation"), Validation);
		}

		if (!bCompiled)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::CompileFailed,
				FString::Printf(TEXT("StateTree compilation failed for %s"), *Context.AssetPath),
				CompileData);
		}

		Data = CompileData;
	}

	if (CortexST::GetOptionalBool(Params, TEXT("save"), false))
	{
		const FCortexCommandResult SaveResult = FCortexSTAssetOps::SaveAsset(Context.AssetPath);
		if (!SaveResult.bSuccess)
		{
			return SaveResult;
		}

		if (SaveResult.Data.IsValid() && SaveResult.Data->HasTypedField<EJson::Object>(TEXT("fingerprint")))
		{
			Data->SetObjectField(TEXT("fingerprint"), SaveResult.Data->GetObjectField(TEXT("fingerprint")));
		}
	}

	return FCortexCommandRouter::Success(Data);
}

/** The binding_ids whose source and target both resolve. */
TSet<FString> ResolvedBindingIds(const UStateTreeEditorData& EditorData)
{
	TSet<FString> Ids;
	const int32 Count = CortexSTCompat::GetEditorBindingCount(EditorData);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		CortexSTCompat::FBindingInfo Info;
		if (CortexSTCompat::ReadEditorBinding(EditorData, Index, Info) && Info.Source.bResolved && Info.Target.bResolved)
		{
			Ids.Add(FString::Printf(TEXT("%s:%s"), *Info.Target.StructID.ToString(EGuidFormats::DigitsWithHyphens), *Info.Target.Path));
		}
	}
	return Ids;
}

/**
 * Writes Draft over the stored transition, wires `delegate`, and refuses a change that would leave a stored binding
 * unresolved (the engine's validation pass only looks at targets). The caller restores the transition on failure;
 * the bindings are restored here.
 */
bool CommitTransition(
	const FCortexSTAssetContext& Context,
	FStateTreeTransition& Transition,
	const FStateTreeTransition& Draft,
	const TSharedPtr<FJsonObject>& Patch,
	FCortexCommandResult& OutError)
{
	const TSet<FString> ResolvedBefore = ResolvedBindingIds(*Context.EditorData);
	CortexSTCompat::FEditorBindingsJournal Journal;
	CortexSTCompat::CaptureEditorBindings(*Context.EditorData, Journal);

	Transition = Draft;

	const TSharedPtr<FJsonObject>* Delegate = nullptr;
	if (Patch->TryGetObjectField(TEXT("delegate"), Delegate)
		&& !FCortexSTBindingEditOps::BindTransitionListener(Context, Transition.ID, *Delegate, OutError))
	{
		return false;
	}

	const TSet<FString> ResolvedAfter = ResolvedBindingIds(*Context.EditorData);
	TArray<TSharedPtr<FJsonValue>> Broken;
	for (const FString& Id : ResolvedBefore)
	{
		if (!ResolvedAfter.Contains(Id))
		{
			Broken.Add(MakeShared<FJsonValueString>(Id));
		}
	}
	if (!Broken.IsEmpty())
	{
		CortexSTCompat::RestoreEditorBindings(*Context.EditorData, Journal);
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetArrayField(TEXT("broken_bindings"), Broken);
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("The change would break stored bindings; remove them first (statetree.remove_binding)"),
			Details);
		return false;
	}
	return true;
}

/** The reply's `transition`: the dump_tree row of the written transition, conditions included. */
void AddTransitionReadback(const FCortexSTTransitionRef& TransitionRef, const FCortexCommandResult& Result)
{
	const TSharedPtr<FJsonObject> State = CortexST::SerializeState(TransitionRef.SourceStateRef, true, true);
	const TArray<TSharedPtr<FJsonValue>>* Transitions = nullptr;
	if (Result.bSuccess && State->TryGetArrayField(TEXT("transitions"), Transitions)
		&& Transitions->IsValidIndex(TransitionRef.Index))
	{
		Result.Data->SetObjectField(TEXT("transition"), (*Transitions)[TransitionRef.Index]->AsObject());
	}
}
}

FCortexCommandResult FCortexSTTransitionOps::AddTransition(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FCortexCommandResult Error;
	if (!CortexST::GetRequiredString(Params, TEXT("asset_path"), AssetPath, Error))
	{
		return Error;
	}
	if (CortexST::CheckMutationBlocked(AssetPath, Error))
	{
		return Error;
	}

	FCortexSTAssetContext Context;
	if (!CortexST::LoadWritableAssetContext(AssetPath, Context, Error))
	{
		return Error;
	}

	if (!CortexST::CheckExpectedFingerprint(Context.StateTree, Params, Error))
	{
		return Error;
	}

	FCortexSTStateRef SourceStateRef;
	if (!CortexSTTransition::ResolveStateBySelector(Context, Params, TEXT("source_state_id"), TEXT("source_state_path"), true, SourceStateRef, Error))
	{
		return Error;
	}

	if (!Params->HasField(TEXT("target")) && !Params->HasField(TEXT("target_state_id")) && !Params->HasField(TEXT("target_state_path")))
	{
		return CortexSTTransition::InvalidField(
			TEXT("Specify target, target_state_id or target_state_path"),
			{ TEXT("target"), TEXT("target_state_id"), TEXT("target_state_path") });
	}

	FStateTreeTransition Draft;
	Draft.ID = FGuid::NewGuid();
	if (!CortexSTTransition::Apply(Context, Params, false, Draft, Error))
	{
		return Error;
	}

	UPackage* Package = Context.StateTree->GetOutermost();
	const bool bWasDirty = Package->IsDirty();
	FCortexSTTransitionRef TransitionRef;
	{
		FScopedTransaction Transaction(FText::FromString(
			FString::Printf(TEXT("Cortex: Add StateTree transition from %s"), *SourceStateRef.Path)));

		Context.StateTree->Modify();
		Context.EditorData->Modify();
		SourceStateRef.State->Modify();

		TransitionRef.Index = SourceStateRef.State->Transitions.AddDefaulted();
		TransitionRef.Transition = &SourceStateRef.State->Transitions[TransitionRef.Index];
		TransitionRef.SourceStateRef = SourceStateRef;
		if (!CommitTransition(Context, *TransitionRef.Transition, Draft, Params, Error))
		{
			// Cancel only drops the undo record; removing the transition is what reverts the content.
			SourceStateRef.State->Transitions.RemoveAt(TransitionRef.Index);
			Transaction.Cancel();
			Package->SetDirtyFlag(bWasDirty);
			return Error;
		}
		TransitionRef.Id = GetTransitionIdentifier(SourceStateRef, *TransitionRef.Transition, TransitionRef.Index);

		UE_LOG(
			LogCortexStateTree,
			Log,
			TEXT("Added StateTree transition %s to %s"),
			*TransitionRef.Id,
			*Context.AssetPath);
	}

	const FCortexCommandResult Result = FinalizeTransitionMutation(Context, Params, TransitionRef);
	AddTransitionReadback(TransitionRef, Result);
	return Result;
}

bool FCortexSTTransitionOps::FindTransition(
	const FCortexSTAssetContext& Context,
	const TSharedPtr<FJsonObject>& Params,
	FStateTreeTransition*& OutTransition,
	FCortexSTStateRef& OutSourceState,
	FString& OutTransitionId,
	FCortexCommandResult& OutError)
{
	FCortexSTTransitionRef Ref;
	if (!ResolveTransition(Context, Params, Ref, OutError))
	{
		return false;
	}
	OutTransition = Ref.Transition;
	OutSourceState = Ref.SourceStateRef;
	OutTransitionId = Ref.Id;
	return true;
}

FCortexCommandResult FCortexSTTransitionOps::RemoveTransition(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FCortexCommandResult Error;
	if (!CortexST::GetRequiredString(Params, TEXT("asset_path"), AssetPath, Error))
	{
		return Error;
	}
	if (CortexST::CheckMutationBlocked(AssetPath, Error))
	{
		return Error;
	}

	FCortexSTAssetContext Context;
	if (!CortexST::LoadWritableAssetContext(AssetPath, Context, Error))
	{
		return Error;
	}

	if (!CortexST::CheckExpectedFingerprint(Context.StateTree, Params, Error))
	{
		return Error;
	}

	FCortexSTTransitionRef TransitionRef;
	if (!ResolveTransition(Context, Params, TransitionRef, Error))
	{
		return Error;
	}

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Remove StateTree transition %s"), *TransitionRef.Id)));

	Context.StateTree->Modify();
	Context.EditorData->Modify();
	TransitionRef.SourceStateRef.State->Modify();

	if (!TransitionRef.SourceStateRef.State->Transitions.IsValidIndex(TransitionRef.Index))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::StateTreeTransitionNotFound,
			FString::Printf(TEXT("StateTree transition not found: %s"), *TransitionRef.Id));
	}

	TransitionRef.SourceStateRef.State->Transitions.RemoveAt(TransitionRef.Index);

	UE_LOG(
		LogCortexStateTree,
		Log,
		TEXT("Removed StateTree transition %s from %s"),
		*TransitionRef.Id,
		*Context.AssetPath);

	return FinalizeTransitionMutation(Context, Params, TransitionRef);
}

FCortexCommandResult FCortexSTTransitionOps::SetTransitionProperties(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FCortexCommandResult Error;
	if (!CortexST::GetRequiredString(Params, TEXT("asset_path"), AssetPath, Error))
	{
		return Error;
	}
	if (CortexST::CheckMutationBlocked(AssetPath, Error))
	{
		return Error;
	}

	if (!Params.IsValid() || !Params->HasTypedField<EJson::Object>(TEXT("properties")))
	{
		return CortexSTTransition::InvalidField(TEXT("properties must be an object"), CortexSTTransition::PatchFields());
	}
	const TSharedPtr<FJsonObject> Properties = Params->GetObjectField(TEXT("properties"));
	for (const auto& Entry : Properties->Values)
	{
		const FString FieldName = CortexEngineCompat::JsonKeyToString(Entry.Key);
		if (!CortexSTTransition::PatchFields().Contains(FieldName))
		{
			return CortexSTTransition::InvalidField(
				FString::Printf(TEXT("Unsupported transition property: %s"), *FieldName),
				CortexSTTransition::PatchFields());
		}
	}

	FCortexSTAssetContext Context;
	if (!CortexST::LoadWritableAssetContext(AssetPath, Context, Error))
	{
		return Error;
	}

	if (!CortexST::CheckExpectedFingerprint(Context.StateTree, Params, Error))
	{
		return Error;
	}

	FCortexSTTransitionRef TransitionRef;
	if (!ResolveTransition(Context, Params, TransitionRef, Error))
	{
		return Error;
	}

	const FStateTreeTransition Original = *TransitionRef.Transition;
	FStateTreeTransition Draft = Original;
	if (!CortexSTTransition::Apply(
			Context,
			Properties,
			CortexSTTransition::HasStoredListener(*Context.EditorData, Original.ID),
			Draft,
			Error))
	{
		return Error;
	}

	UPackage* Package = Context.StateTree->GetOutermost();
	const bool bWasDirty = Package->IsDirty();
	{
		FScopedTransaction Transaction(FText::FromString(
			FString::Printf(TEXT("Cortex: Set StateTree transition properties %s"), *TransitionRef.Id)));

		Context.StateTree->Modify();
		Context.EditorData->Modify();
		TransitionRef.SourceStateRef.State->Modify();

		if (!CommitTransition(Context, *TransitionRef.Transition, Draft, Properties, Error))
		{
			*TransitionRef.Transition = Original;
			Transaction.Cancel();
			Package->SetDirtyFlag(bWasDirty);
			return Error;
		}

		UE_LOG(
			LogCortexStateTree,
			Log,
			TEXT("Updated StateTree transition %s in %s"),
			*TransitionRef.Id,
			*Context.AssetPath);
	}

	const FCortexCommandResult Result = FinalizeTransitionMutation(Context, Params, TransitionRef);
	AddTransitionReadback(TransitionRef, Result);
	return Result;
}
