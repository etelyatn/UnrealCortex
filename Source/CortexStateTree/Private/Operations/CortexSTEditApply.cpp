#include "Operations/CortexSTEditApply.h"

#include "CortexAssetMutationGuard.h"
#include "CortexCommandRouter.h"
#include "CortexSTCompat.h"
#include "CortexSTNodeLocator.h"
#include "CortexSTNodeTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Operations/CortexSTAssetOps.h"
#include "Operations/CortexSTBindingOps.h"
#include "Operations/CortexSTValidationOps.h"
#include "ScopedTransaction.h"
#include "StateTree.h"
#include "StateTreeCompilerLog.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeSchema.h"
#include "StateTreeState.h"
#include "UObject/Package.h"

namespace
{
FCortexCommandResult EditInvalid(const FString& Message)
{
	return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
}

/**
 * What the validation pass of a compile would delete from the tree as it is now: schema-disallowed nodes and bindings it cannot
 * resolve. A compile (including the recovery compile) is only run when this is empty.
 */
TArray<FString> CompileDiscards(const FCortexSTAssetContext& Context)
{
	TArray<FString> Discards;
	if (const UStateTreeSchema* Schema = Context.EditorData->Schema)
	{
		if (!Schema->AllowEvaluators() && !Context.EditorData->Evaluators.IsEmpty())
		{
			Discards.Add(TEXT("evaluators the schema does not allow"));
		}
		TArray<FCortexSTStateRef> States;
		CortexST::CollectAllStates(Context, States);
		for (const FCortexSTStateRef& Ref : States)
		{
			const auto Discard = [&Discards, &Ref](const TCHAR* What)
			{
				Discards.Add(FString::Printf(TEXT("%s of state %s"), What, *Ref.Path));
			};
			if (!Schema->AllowEnterConditions() && !Ref.State->EnterConditions.IsEmpty())
			{
				Discard(TEXT("enter conditions"));
			}
			const TArray<FStateTreeEditorNode>* Considerations = CortexSTCompat::GetConsiderations(*Ref.State);
			if (!CortexSTCompat::AllowsConsiderations(*Schema) && Considerations != nullptr && !Considerations->IsEmpty())
			{
				Discard(TEXT("considerations"));
			}
			if (!Schema->AllowMultipleTasks() && !Ref.State->Tasks.IsEmpty())
			{
				Discard(TEXT("tasks"));
			}
			if (Schema->AllowMultipleTasks() && Ref.State->SingleTask.Node.IsValid())
			{
				Discard(TEXT("single task"));
			}
		}
	}
	if (const int32 Dropped = CortexSTCompat::CountBindingsValidationWouldDrop(*Context.EditorData))
	{
		Discards.Add(FString::Printf(TEXT("%d stored binding(s) with an unresolvable or duplicate target"), Dropped));
	}
	return Discards;
}

// ---------------------------------------------------------------------------------------------------------------------
// Apply, verify and recover
// ---------------------------------------------------------------------------------------------------------------------

/** Every node array of the tree and the stored bindings: compile validation can rewrite more than the edited container. */
struct FEditSnapshot
{
	TArray<TPair<TArray<FStateTreeEditorNode>*, TArray<FStateTreeEditorNode>>> Arrays;
	TArray<TPair<FStateTreeEditorNode*, FStateTreeEditorNode>> Singles;
	CortexSTCompat::FEditorBindingsJournal Bindings;
	TSharedPtr<FJsonObject> BindingReport;

	void Capture(const FCortexSTAssetContext& Context)
	{
		const auto AddArray = [this](TArray<FStateTreeEditorNode>& Array)
		{
			Arrays.Emplace(&Array, Array);
		};
		AddArray(Context.EditorData->Evaluators);
		AddArray(Context.EditorData->GlobalTasks);
		TArray<FCortexSTStateRef> States;
		CortexST::CollectAllStates(Context, States, /*bIncludeSelectorFields=*/false);
		for (const FCortexSTStateRef& Ref : States)
		{
			AddArray(Ref.State->EnterConditions);
			if (TArray<FStateTreeEditorNode>* Considerations = CortexSTCompat::GetConsiderations(*Ref.State))
			{
				AddArray(*Considerations);
			}
			AddArray(Ref.State->Tasks);
			Singles.Emplace(&Ref.State->SingleTask, Ref.State->SingleTask);
			for (FStateTreeTransition& Transition : Ref.State->Transitions)
			{
				AddArray(Transition.Conditions);
			}
		}
		CortexSTCompat::CaptureEditorBindings(*Context.EditorData, Bindings);
		BindingReport = FCortexSTBindingOps::BuildTreeReport(Context);
	}

	bool Restore(const FCortexSTAssetContext& Context)
	{
		for (TPair<TArray<FStateTreeEditorNode>*, TArray<FStateTreeEditorNode>>& Entry : Arrays)
		{
			*Entry.Key = Entry.Value;
		}
		for (TPair<FStateTreeEditorNode*, FStateTreeEditorNode>& Entry : Singles)
		{
			*Entry.Key = Entry.Value;
		}
		return CortexSTCompat::RestoreEditorBindings(*Context.EditorData, Bindings);
	}

	bool Matches(const FCortexSTAssetContext& Context) const
	{
		for (const TPair<TArray<FStateTreeEditorNode>*, TArray<FStateTreeEditorNode>>& Entry : Arrays)
		{
			if (Entry.Key->Num() != Entry.Value.Num())
			{
				return false;
			}
			for (int32 Index = 0; Index < Entry.Value.Num(); ++Index)
			{
				if (!CortexST::EditorNodeContentMatches((*Entry.Key)[Index], Entry.Value[Index]))
				{
					return false;
				}
			}
		}
		for (const TPair<FStateTreeEditorNode*, FStateTreeEditorNode>& Entry : Singles)
		{
			if (!CortexST::EditorNodeContentMatches(*Entry.Key, Entry.Value))
			{
				return false;
			}
		}
		const TSharedPtr<FJsonObject> After = FCortexSTBindingOps::BuildTreeReport(Context);
		return BindingReport.IsValid() && After.IsValid()
			&& FJsonValue::CompareEqual(*MakeShared<FJsonValueObject>(BindingReport), *MakeShared<FJsonValueObject>(After));
	}
};
}

namespace CortexSTEdit
{
bool ReadBool(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, bool& OutValue, FCortexCommandResult& OutError)
{
	OutValue = false;
	if (!Params->HasField(Field))
	{
		return true;
	}
	if (!Params->HasTypedField<EJson::Boolean>(Field) || !Params->TryGetBoolField(Field, OutValue))
	{
		OutError = EditInvalid(FString::Printf(TEXT("%s must be a boolean"), Field));
		return false;
	}
	return true;
}

/** Absent leaves OutValue empty; present must be a non-empty string. */
bool ReadString(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, FString& OutValue, FCortexCommandResult& OutError)
{
	OutValue.Reset();
	if (!Params->HasField(Field))
	{
		return true;
	}
	if (!Params->HasTypedField<EJson::String>(Field) || !Params->TryGetStringField(Field, OutValue) || OutValue.IsEmpty())
	{
		OutError = EditInvalid(FString::Printf(TEXT("%s must be a non-empty string"), Field));
		return false;
	}
	return true;
}

/** asset_path, availability, quarantine, compile/save flags, load and the stale-write guard. */
bool Open(
	const TSharedPtr<FJsonObject>& Params,
	FCortexSTAssetContext& OutContext,
	FCortexSTEdit& OutEdit,
	FCortexCommandResult& OutError)
{
	FString AssetPath;
	if (!CortexST::GetRequiredString(Params, TEXT("asset_path"), AssetPath, OutError))
	{
		return false;
	}
	if (!CortexSTCompat::bNodeBindingsAvailable)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, TEXT("StateTree node and binding authoring needs Unreal Engine 5.8 or newer"));
		return false;
	}
	return !CortexST::CheckMutationBlocked(AssetPath, OutError)
		&& ReadBool(Params, TEXT("compile"), OutEdit.bCompile, OutError)
		&& ReadBool(Params, TEXT("save"), OutEdit.bSave, OutError)
		&& CortexST::LoadWritableAssetContext(AssetPath, OutContext, OutError)
		&& CortexST::CheckExpectedFingerprint(OutContext.StateTree, Params, OutError);
}

FCortexCommandResult Apply(const FCortexSTAssetContext& Context, const FCortexSTEdit& Edit, const TSharedPtr<FJsonObject>& Data)
{
	UPackage* Package = Context.StateTree->GetOutermost();
	const bool bWasDirty = Package->IsDirty();
	FEditSnapshot Snapshot;
	Snapshot.Capture(Context);
	TArray<FCortexSTNodeLocation> NodesBefore;
	CortexST::CollectEditorNodes(Context, NodesBefore);
	const int32 NodeCountBefore = NodesBefore.Num();

	TUniquePtr<FScopedTransaction> Transaction = MakeUnique<FScopedTransaction>(FText::FromString(Edit.Label));
	Context.StateTree->Modify();
	Context.EditorData->Modify();
	for (UStateTreeState* State : Edit.States)
	{
		if (State != nullptr)
		{
			State->Modify();
		}
	}
	Edit.Mutate();
	if (Edit.bChanges)
	{
		Context.StateTree->MarkPackageDirty();
	}

	bool bCompiled = false;
	const auto Recover = [&](const TCHAR* Phase, const FString& Code, const FString& Message, const TSharedPtr<FJsonObject>& Details)
	{
		const bool bRestored = Snapshot.Restore(Context);
		// Cancel only drops the undo record; the restore above is what reverts the content.
		Transaction->Cancel();
		Transaction.Reset();
		bool bVerified = bRestored && Snapshot.Matches(Context);
		FString RecoveryCompile = TEXT("not_needed");
		if (bCompiled)
		{
			if (bVerified && CompileDiscards(Context).IsEmpty())
			{
				FStateTreeCompilerLog RecoveryLog;
				// A tree that did not compile before the call still does not; that is reported, not a quarantine reason.
				RecoveryCompile = CortexSTCompat::CompileStateTree(Context.StateTree, RecoveryLog) ? TEXT("succeeded") : TEXT("failed");
				// The compiler may rewrite binding path segments, so after it only the counts are compared.
				TArray<FCortexSTNodeLocation> Restored;
				CortexST::CollectEditorNodes(Context, Restored);
				bVerified = Restored.Num() == NodeCountBefore
					&& CortexSTCompat::GetEditorBindingCount(*Context.EditorData) == Snapshot.Bindings.Count;
			}
			else
			{
				// Compiling the pre-call content would delete part of it.
				RecoveryCompile = TEXT("skipped");
			}
		}
		Package->SetDirtyFlag(bWasDirty);
		if (!bVerified)
		{
			FCortexAssetMutationGuard::Block(Context.StateTree, FString::Printf(
				TEXT("StateTree edit: the pre-call state could not be restored and verified after a %s failure"), Phase));
		}
		Details->SetStringField(TEXT("asset_path"), Context.AssetPath);
		Details->SetStringField(TEXT("failed_phase"), Phase);
		Details->SetStringField(TEXT("rollback_status"), bVerified ? TEXT("restored") : TEXT("verification_failed"));
		Details->SetStringField(TEXT("recovery_compile"), RecoveryCompile);
		Details->SetBoolField(TEXT("asset_blocked"), !bVerified);
		Details->SetBoolField(TEXT("applied"), false);
		const TSharedPtr<FJsonObject> RestoredFingerprint = CortexST::MakeFingerprint(Context.StateTree);
		Details->SetObjectField(TEXT("fingerprint"), RestoredFingerprint);
		const TSharedPtr<FJsonObject>* CompileDetails = nullptr;
		if (Details->TryGetObjectField(TEXT("compile"), CompileDetails))
		{
			(*CompileDetails)->SetObjectField(TEXT("fingerprint"), RestoredFingerprint);
		}
		return FCortexCommandRouter::Error(
			bVerified ? Code : CortexErrorCodes::VerificationFailed,
			bVerified ? Message : Message + TEXT("; the pre-call content could not be verified and the asset is blocked"),
			Details);
	};

	if (Edit.FindBrokenBindings)
	{
		const TArray<TSharedPtr<FJsonValue>> Broken = Edit.FindBrokenBindings();
		if (!Broken.IsEmpty())
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetArrayField(TEXT("inaccessible_bindings"), Broken);
			return Recover(TEXT("bindings"), CortexErrorCodes::VerificationFailed,
				TEXT("The move would leave a binding source inaccessible to its target; nothing was changed"), Details);
		}
	}

	Data->SetStringField(TEXT("compile_status"), TEXT("not_run"));
	if (Edit.bCompile)
	{
		const TArray<FString> Discards = CompileDiscards(Context);
		if (!Discards.IsEmpty())
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			for (const FString& Discard : Discards)
			{
				Values.Add(MakeShared<FJsonValueString>(Discard));
			}
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetArrayField(TEXT("compile_would_discard"), Values);
			return Recover(TEXT("preflight"), CortexErrorCodes::VerificationFailed,
				TEXT("Compiling would delete stored content beyond this edit; fix it first (statetree.validate_asset applies the engine cleanup)"),
				Details);
		}
		bCompiled = true;
		FStateTreeCompilerLog CompileLog;
		const bool bSucceeded = CortexSTCompat::CompileStateTree(Context.StateTree, CompileLog);
		const TSharedPtr<FJsonObject> Compile = FCortexSTValidationOps::MakeCompilePayload(
			Context.AssetPath, Context.StateTree, CompileLog, bSucceeded);
		if (!bSucceeded || Compile->GetNumberField(TEXT("error_count")) > 0 || !Context.StateTree->IsReadyToRun())
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetObjectField(TEXT("compile"), Compile);
			return Recover(TEXT("compile"), CortexErrorCodes::CompileFailed,
				FString::Printf(TEXT("StateTree compilation failed for %s"), *Context.AssetPath), Details);
		}
		Data->SetObjectField(TEXT("compile"), Compile);
		Data->SetStringField(TEXT("compile_status"), TEXT("success"));
	}

	// Readback: the node is where it was planned and nothing else disappeared.
	TArray<FCortexSTNodeLocation> Nodes;
	CortexST::CollectEditorNodes(Context, Nodes);
	const bool bNodeExists = Nodes.ContainsByPredicate([&Edit](const FCortexSTNodeLocation& Location) { return Location.Node->ID == Edit.NodeId; });
	const int32 BindingCount = CortexSTCompat::GetEditorBindingCount(*Context.EditorData);
	if ((Edit.NodeId.IsValid() && bNodeExists != Edit.bNodeExistsAfter) || Nodes.Num() != Edit.NodeCountAfter || BindingCount != Edit.BindingCountAfter)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetNumberField(TEXT("expected_node_count"), Edit.NodeCountAfter);
		Details->SetNumberField(TEXT("node_count"), Nodes.Num());
		Details->SetNumberField(TEXT("expected_binding_count"), Edit.BindingCountAfter);
		Details->SetNumberField(TEXT("binding_count"), BindingCount);
		return Recover(TEXT("readback"), CortexErrorCodes::VerificationFailed,
			TEXT("The tree does not hold the planned nodes and bindings after the edit"), Details);
	}

	// Without a compile here, PIE has to know the compiled data is stale, as after an edit in the StateTree editor.
	if (Edit.bChanges && !Edit.bCompile)
	{
		CortexSTCompat::MarkStateTreeModified(Context.StateTree);
	}

	bool bSaved = false;
	if (Edit.bSave)
	{
		const FCortexCommandResult SaveResult = FCortexSTAssetOps::SaveAsset(Context.AssetPath);
		if (!SaveResult.bSuccess)
		{
			return Recover(TEXT("save"), CortexErrorCodes::SaveFailed, SaveResult.ErrorMessage, MakeShared<FJsonObject>());
		}
		bSaved = true;
	}
	Transaction.Reset();

	Data->SetBoolField(TEXT("applied"), Edit.bChanges);
	Data->SetBoolField(TEXT("saved"), bSaved);
	Data->SetObjectField(TEXT("validation"), CortexST::BuildValidationPayload(Context.StateTree));
	Data->SetObjectField(TEXT("fingerprint"), CortexST::MakeFingerprint(Context.StateTree));
	return FCortexCommandRouter::Success(Data);
}

/** Response of a call that writes nothing (dry run or no-op). */
FCortexCommandResult Unapplied(const FCortexSTAssetContext& Context, const TSharedPtr<FJsonObject>& Data)
{
	Data->SetStringField(TEXT("compile_status"), TEXT("not_run"));
	Data->SetBoolField(TEXT("applied"), false);
	Data->SetBoolField(TEXT("saved"), false);
	Data->SetObjectField(TEXT("validation"), CortexST::BuildValidationPayload(Context.StateTree));
	Data->SetObjectField(TEXT("fingerprint"), CortexST::MakeFingerprint(Context.StateTree));
	return FCortexCommandRouter::Success(Data);
}
}
