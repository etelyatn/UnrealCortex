#include "CortexGraphCommandHandler.h"
#include "Operations/CortexGraphRetargetOps.h"
#include "Operations/CortexGraphInterfaceMigration.h"
#include "Operations/CortexGraphMigrationOps.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "Operations/CortexGraphNodeOps.h"
#include "Operations/CortexGraphConnectionOps.h"
#include "Operations/CortexGraphNodeSettingsOps.h"
#include "Operations/CortexGraphTraceOps.h"
#include "Operations/CortexGraphAuthoringContext.h"
#include "Operations/CortexGraphPatchOps.h"
#include "Operations/CortexGraphTextOps.h"
#include "Operations/CortexGraphSplitGetter.h"
#include "Operations/CortexGraphPatchState.h"
#include "CortexAssetMutationGuard.h"
#include "Engine/Blueprint.h"

namespace
{
bool RejectBlockedGraphMutation(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath)) return false;
	FString Reason;
	if (FCortexAssetMutationGuard::IsPathBlocked(AssetPath, Reason))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Asset is blocked after failed recovery: %s"), *Reason));
		return true;
	}
	return false;
}

/** Canonical 32-character GUID string, so every published identity uses one representation. */
FString CanonicalGuidString(const FString& Value)
{
	FGuid Parsed;
	return FGuid::Parse(Value, Parsed) ? Parsed.ToString() : Value;
}

/** Deterministic client id -> node GUID mapping, ordered so two equal runs serialize equally. */
TSharedPtr<FJsonObject> MakeNodeMappingJson(const TMap<FString, FGuid>& NodeGuidByClientId)
{
	TSharedPtr<FJsonObject> Mappings = MakeShared<FJsonObject>();
	TArray<FString> ClientIds;
	NodeGuidByClientId.GetKeys(ClientIds);
	ClientIds.Sort();
	for (const FString& ClientId : ClientIds)
	{
		Mappings->SetStringField(ClientId, NodeGuidByClientId[ClientId].ToString());
	}
	return Mappings;
}

/** Deterministic client id -> planned/live position mapping, ordered so two equal runs serialize equally. */
TSharedPtr<FJsonObject> MakeNodePositionJson(const TMap<FString, FIntPoint>& NodePositions)
{
	TSharedPtr<FJsonObject> Positions = MakeShared<FJsonObject>();
	TArray<FString> ClientIds;
	NodePositions.GetKeys(ClientIds);
	ClientIds.Sort();
	for (const FString& ClientId : ClientIds)
	{
		TSharedPtr<FJsonObject> Position = MakeShared<FJsonObject>();
		Position->SetNumberField(TEXT("x"), NodePositions[ClientId].X);
		Position->SetNumberField(TEXT("y"), NodePositions[ClientId].Y);
		Positions->SetObjectField(ClientId, Position);
	}
	return Positions;
}

/** Durable locators of a preview or an applied patch; an unresolved identity stays absent. */
TSharedPtr<FJsonObject> MakeLocatorsJson(
	const FGuid& GraphGuid,
	const FString& SubgraphPath,
	const FGuid& EntryNodeGuid,
	const bool bHasEntryNode)
{
	TSharedPtr<FJsonObject> Locators = MakeShared<FJsonObject>();
	if (GraphGuid.IsValid())
	{
		Locators->SetStringField(TEXT("graph_guid"), GraphGuid.ToString());
	}
	if (!SubgraphPath.IsEmpty())
	{
		Locators->SetStringField(TEXT("subgraph_path"), SubgraphPath);
	}
	if (bHasEntryNode && EntryNodeGuid.IsValid())
	{
		Locators->SetStringField(TEXT("entry_node_guid"), EntryNodeGuid.ToString());
	}
	Locators->SetBoolField(TEXT("has_entry_node"), bHasEntryNode);
	return Locators;
}

/**
 * The phase part of the compact patch result: identity, phase statuses, counts, fingerprints, dirty
 * state and the bounded diagnostics. It deliberately carries no full graph data (that stays a
 * separate bounded read) so no response-size guard can turn a real mutation into an ambiguous
 * failure. A patch id the request never named, and live state the handler could not read, are
 * omitted instead of fabricated.
 */
TSharedPtr<FJsonObject> MakePatchPhaseJson(
	const FString& PatchId,
	const bool bChanged,
	const bool bDryRun,
	const FCortexGraphPatchOutcome& Outcome,
	const bool bIncludeLiveState)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	if (!PatchId.IsEmpty())
	{
		Data->SetStringField(TEXT("patch_id"), CanonicalGuidString(PatchId));
	}
	Data->SetBoolField(TEXT("changed"), bChanged);
	Data->SetBoolField(TEXT("dry_run"), bDryRun);
	Data->SetStringField(TEXT("apply_status"), Outcome.ApplyStatus);
	Data->SetStringField(TEXT("compile_status"), Outcome.CompileStatus);
	Data->SetStringField(TEXT("readback_status"), Outcome.ReadbackStatus);
	Data->SetStringField(TEXT("rollback_status"), Outcome.RollbackStatus);
	Data->SetStringField(TEXT("save_status"), Outcome.SaveStatus);
	Data->SetStringField(TEXT("post_save_status"), Outcome.PostSaveStatus);
	Data->SetNumberField(TEXT("target_compile_count"), Outcome.TargetCompileCount);
	Data->SetNumberField(TEXT("recovery_compile_count"), Outcome.RecoveryCompileCount);
	Data->SetBoolField(TEXT("saved"), Outcome.bSaved);
	Data->SetBoolField(TEXT("blocked"), Outcome.bBlocked);
	Data->SetBoolField(TEXT("replayed_with_absent_source"), Outcome.bReplayedWithAbsentSource);
	if (bIncludeLiveState)
	{
		if (Outcome.FingerprintBefore.IsValid())
		{
			Data->SetObjectField(TEXT("fingerprint_before"), Outcome.FingerprintBefore);
		}
		if (Outcome.FingerprintAfter.IsValid())
		{
			Data->SetObjectField(TEXT("fingerprint_after"), Outcome.FingerprintAfter);
		}
		Data->SetBoolField(TEXT("dirty_before"), Outcome.bDirtyBefore);
		Data->SetBoolField(TEXT("dirty_after"), Outcome.bDirtyAfter);
	}

	TArray<TSharedPtr<FJsonValue>> Reused;
	for (const FString& ClientId : Outcome.ReusedClientIds)
	{
		Reused.Add(MakeShared<FJsonValueString>(ClientId));
	}
	Data->SetArrayField(TEXT("reused_client_ids"), Reused);

	TArray<TSharedPtr<FJsonValue>> Diagnostics;
	for (const FString& Diagnostic : Outcome.Diagnostics)
	{
		Diagnostics.Add(MakeShared<FJsonValueString>(Diagnostic));
	}
	Data->SetArrayField(TEXT("diagnostics"), Diagnostics);
	return Data;
}

/** The complete compact patch result: the phases plus every identity the patch planned or reused. */
TSharedPtr<FJsonObject> MakePatchResultJson(
	const FString& PatchId,
	const bool bChanged,
	const bool bDryRun,
	const FCortexGraphPatchOutcome& Outcome,
	const TMap<FString, FGuid>& NodeGuidByClientId,
	const FGuid& GraphGuid,
	const FString& SubgraphPath,
	const FGuid& EntryNodeGuid,
	const bool bHasEntryNode)
{
	TSharedPtr<FJsonObject> Data = MakePatchPhaseJson(PatchId, bChanged, bDryRun, Outcome, true);
	Data->SetObjectField(TEXT("node_mappings"), MakeNodeMappingJson(NodeGuidByClientId));
	Data->SetObjectField(TEXT("node_positions"), MakeNodePositionJson(Outcome.NodePositions));
	if (Outcome.LayoutInventory.IsValid())
	{
		Data->SetObjectField(TEXT("layout"), Outcome.LayoutInventory);
	}
	Data->SetObjectField(TEXT("locators"), MakeLocatorsJson(GraphGuid, SubgraphPath, EntryNodeGuid, bHasEntryNode));
	// A transfer publishes its bounded inventory (crossing edges, boundary mappings, dependencies and
	// the removal set) with the compact result, so no caller has to read the durable plan.
	if (Outcome.TransferInventory.IsValid())
	{
		for (const auto& Pair : Outcome.TransferInventory->Values)
		{
			Data->SetField(Pair.Key, Pair.Value);
		}
	}
	// A prune publishes its partition (removable, shared, blocked_nodes and external-edge sets plus the
	// scan counts and completeness) for the same reason: a caller approves the removable set from the
	// response, never from a private plan.
	if (Outcome.PruneInventory.IsValid())
	{
		for (const auto& Pair : Outcome.PruneInventory->Values)
		{
			Data->SetField(Pair.Key, Pair.Value);
		}
	}
	// Retirement publishes the selected entries, approval set and safety partitions as one bounded inventory.
	if (Outcome.RetirementInventory.IsValid())
	{
		for (const auto& Pair : Outcome.RetirementInventory->Values)
		{
			Data->SetField(Pair.Key, Pair.Value);
		}
	}
	// The orphan-output repair publishes the call identity, both pin identities and the reviewed
	// consumer edge set, so the caller approves the exact rewired edges from the response.
	if (Outcome.RewireInventory.IsValid())
	{
		for (const auto& Pair : Outcome.RewireInventory->Values)
		{
			Data->SetField(Pair.Key, Pair.Value);
		}
	}
	// The interface swap publishes the per-function plan, the dropped and new stubs and the refusal lists, so the caller
	// reviews exactly what moves from the response instead of reading the durable plan.
	if (Outcome.InterfaceInventory.IsValid())
	{
		for (const auto& Pair : Outcome.InterfaceInventory->Values)
		{
			Data->SetField(Pair.Key, Pair.Value);
		}
	}
	// The call retargeting publishes the endpoints and the per-site pin and link inventory the caller echoes to approve the apply.
	if (Outcome.RetargetInventory.IsValid())
	{
		for (const auto& Pair : Outcome.RetargetInventory->Values)
		{
			Data->SetField(Pair.Key, Pair.Value);
		}
	}
	return Data;
}

/** The patch id a request names, or empty when the field is absent or is not a GUID. */
FString RequestedPatchId(const TSharedPtr<FJsonObject>& Params)
{
	FString Raw;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("patch_id"), Raw))
	{
		return FString();
	}
	FGuid Parsed;
	return FGuid::Parse(Raw, Parsed) ? Parsed.ToString() : FString();
}

/** The requested dry_run flag, defaulting to the contract's preview default. */
bool RequestedDryRun(const TSharedPtr<FJsonObject>& Params)
{
	bool bDryRun = true;
	if (Params.IsValid())
	{
		Params->TryGetBoolField(TEXT("dry_run"), bDryRun);
	}
	return bDryRun;
}

/** Diagnostics of one refusal: the structured error the caller must act on, under the shared bound. */
TArray<FString> MakeRefusalDiagnostics(const FCortexCommandResult& Error)
{
	TArray<FString> Diagnostics;
	Diagnostics.Add(Error.ErrorMessage.IsEmpty()
		? Error.ErrorCode
		: FString::Printf(TEXT("%s: %s"), *Error.ErrorCode, *Error.ErrorMessage));
	FCortexGraphPatchOps::TrimDiagnostics(Diagnostics);
	return Diagnostics;
}

/**
 * Reserved key under which a patch refusal carries the native structured cause.
 *
 * The compact outcome envelope owns the top level: patch identity, `apply_status`/`compile_status`/
 * `readback_status`/`rollback_status`/`save_status`/`post_save_status`, `blocked`, `saved`,
 * `diagnostics`, locators, client-id mappings and the bounded migration inventories. The cause is
 * therefore nested under its own reserved key, so a cause field can never overwrite phase truth,
 * blocked state, persistence results or any other reserved outcome field. The key is omitted when the
 * native error carried no structured detail, so an absent key never means "detail was dropped".
 */
const TCHAR* const ErrorDetailsCauseKey = TEXT("error_details");

/** The compact outcome envelope with the original structured cause preserved, not replaced. */
FCortexCommandResult WithCompactOutcome(
	const FCortexCommandResult& Error,
	const TSharedPtr<FJsonObject>& OutcomeJson)
{
	FCortexCommandResult Result = Error;
	Result.ErrorDetails = OutcomeJson;
	if (OutcomeJson.IsValid() && Error.ErrorDetails.IsValid())
	{
		OutcomeJson->SetObjectField(ErrorDetailsCauseKey, Error.ErrorDetails);
	}
	return Result;
}

/**
 * A refusal that happened while the asset was loaded but before any patch work: the requested
 * identity, change-free phase statuses and the live before/after state. Nothing was planned, so no
 * client-id mapping and no locator is published.
 */
TSharedPtr<FJsonObject> MakeLoadedRefusalJson(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& Params,
	const FCortexCommandResult& Error)
{
	FCortexGraphPatchOutcome Outcome;
	Outcome.FingerprintBefore = FCortexGraphPatchState::ComputeFingerprint(Blueprint);
	Outcome.FingerprintAfter = Outcome.FingerprintBefore;
	Outcome.bDirtyBefore = Blueprint->GetOutermost()->IsDirty();
	Outcome.bDirtyAfter = Outcome.bDirtyBefore;
	Outcome.Diagnostics = MakeRefusalDiagnostics(Error);
	return MakePatchPhaseJson(RequestedPatchId(Params), false, RequestedDryRun(Params), Outcome, true);
}

/**
 * A refusal that happened before the asset was loaded: no fingerprint, dirty state, mapping or
 * locator can be stated honestly, so only the requested identity, the statuses and the reason are.
 */
TSharedPtr<FJsonObject> MakeUnloadedRefusalJson(
	const TSharedPtr<FJsonObject>& Params,
	const FCortexCommandResult& Error)
{
	FCortexGraphPatchOutcome Outcome;
	Outcome.Diagnostics = MakeRefusalDiagnostics(Error);
	return MakePatchPhaseJson(RequestedPatchId(Params), false, RequestedDryRun(Params), Outcome, false);
}

/**
 * `graph.apply_patch` dispatches preview and apply through the frozen T06-T09 contract: preview is
 * a pure preflight, apply is the full coordinated coordinator, and every terminal path reports the
 * compact result — including a structured failure that still carries the applied state.
 */
FCortexCommandResult HandleApplyPatch(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
	{
		FCortexCommandResult MissingAssetPath =
			FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
		return WithCompactOutcome(MissingAssetPath, MakeUnloadedRefusalJson(Params, MissingAssetPath));
	}

	// Entry-point selection only. The envelope validator re-reads the flag and owns its exact
	// error, so a malformed flag type is reported once, by the coordinator.
	bool bDryRun = true;
	Params->TryGetBoolField(TEXT("dry_run"), bDryRun);

	FCortexCommandResult LoadError;
	UBlueprint* Blueprint = FCortexGraphNodeOps::LoadBlueprint(AssetPath, LoadError);
	if (Blueprint == nullptr)
	{
		return WithCompactOutcome(LoadError, MakeUnloadedRefusalJson(Params, LoadError));
	}

	if (bDryRun)
	{
		FCortexGraphPreparedPatch Prepared;
		FCortexCommandResult PreviewError;
		if (!FCortexGraphPatchOps::Preflight(Blueprint, Params, Prepared, PreviewError))
		{
			// The asset is loaded and the read is non-mutating, so a refused preview still reports
			// the requested identity, the change-free statuses and the live before/after state.
			PreviewError = WithCompactOutcome(PreviewError, MakeLoadedRefusalJson(Blueprint, Params, PreviewError));
			return PreviewError;
		}
		// A preview is an outcome whose phases never ran: patch identity, planned identities and
		// the live fingerprint are known, every phase status stays not_requested.
		FCortexGraphPatchOutcome Preview;
		Preview.PatchId = Prepared.PatchId;
		Preview.bChanged = Prepared.bChanged;
		Preview.FingerprintBefore = Prepared.FingerprintBefore;
		Preview.FingerprintAfter = Prepared.FingerprintBefore;
		Preview.bDirtyBefore = Blueprint->GetOutermost()->IsDirty();
		Preview.bDirtyAfter = Preview.bDirtyBefore;
		Preview.ReusedClientIds = Prepared.ReusedClientIds;
		Preview.NodePositions = Prepared.PlannedPositions;
		Preview.LayoutInventory = Prepared.LayoutInventory;
		Preview.Diagnostics.Append(Prepared.PlannedDiagnostics);
		FCortexGraphPatchOps::TrimDiagnostics(Preview.Diagnostics);
		// A caller must learn at preview time that the locator they named is not present, so the
		// preview carries the same provenance flag and diagnostic the apply reports.
		Preview.bReplayedWithAbsentSource = Prepared.bReplayedWithAbsentSource;
		Preview.TransferInventory = FCortexGraphMigrationOps::MakeTransferInventory(Prepared.TransferPlan);
		Preview.PruneInventory = FCortexGraphMigrationOps::MakePruneInventory(Prepared.PrunePlan);
		Preview.RetirementInventory = FCortexGraphMigrationOps::MakeRetirementInventory(Prepared.RetirementPlan);
		Preview.RewireInventory = FCortexGraphMigrationOps::MakeCallOutputInventory(Prepared.RewirePlan);
		Preview.InterfaceInventory = FCortexGraphInterfaceMigration::MakeInventory(Prepared.InterfacePlan);
		Preview.RetargetInventory = FCortexGraphRetargetOps::MakeInventory(Prepared.RetargetPlan);
		if (Prepared.bReplayedWithAbsentSource)
		{
			Preview.Diagnostics.Add(TEXT(
				"replay accepted with an absent source locator: the migration apply already consumed the stale entry this request names"));
		}
		// The planned graph locator is knowledge the caller needs before applying.
		FGuid PreparedGraphGuid;
		FGuid::Parse(Prepared.GraphGuid, PreparedGraphGuid);
		TSharedPtr<FJsonObject> Data = MakePatchResultJson(
			Prepared.PatchId, Prepared.bChanged, true, Preview, Prepared.NodeGuidByClientId,
			PreparedGraphGuid, Prepared.SubgraphPath, Prepared.EntryNodeGuid, Prepared.bHasEntryNode);
		Data->SetStringField(TEXT("validation_hash"), Prepared.ValidationHash);
		return FCortexCommandRouter::Success(Data);
	}

	FCortexGraphPatchOutcome Outcome;
	FCortexCommandResult Error;
	if (!FCortexGraphPatchOps::Execute(Blueprint, Params, Outcome, Error))
	{
		// A failed apply still reports the compact result, so a verified in-memory outcome that
		// could not be persisted is never reported as an ambiguous failure. A refusal that happened
		// before the coordinator learned the identity still reports the patch id the request named,
		// never invents mappings for work that never ran, and always names the failure.
		const FString FailurePatchId = Outcome.PatchId.IsEmpty() ? RequestedPatchId(Params) : Outcome.PatchId;
		if (Outcome.Diagnostics.Num() == 0)
		{
			// No compiler or rollback diagnostics exist yet, so the refusal itself is the diagnostic.
			Outcome.Diagnostics = MakeRefusalDiagnostics(Error);
		}
		return WithCompactOutcome(Error, MakePatchResultJson(
			FailurePatchId, Outcome.bChanged, false, Outcome, Outcome.Locators.NodeGuidByClientId,
			Outcome.Locators.GraphGuid, Outcome.Locators.SubgraphPath, Outcome.Locators.EntryNodeGuid,
			Outcome.Locators.bHasEntryNode));
	}

	return FCortexCommandRouter::Success(MakePatchResultJson(
		Outcome.PatchId, Outcome.bChanged, false, Outcome, Outcome.Locators.NodeGuidByClientId,
		Outcome.Locators.GraphGuid, Outcome.Locators.SubgraphPath, Outcome.Locators.EntryNodeGuid,
		Outcome.Locators.bHasEntryNode));
}
}

void FCortexGraphCommandHandler::DecorateParamRefusal(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FCortexCommandResult& InOutRefusal) const
{
	// The router refused before the asset was loaded, so only the unloaded outcome can be stated.
	if (Command == TEXT("apply_patch"))
	{
		InOutRefusal = WithCompactOutcome(InOutRefusal, MakeUnloadedRefusalJson(Params, InOutRefusal));
	}
	if (Command == TEXT("apply_text"))
	{
		TSharedPtr<FJsonObject> Outcome = MakeShared<FJsonObject>();
		bool bDryRun = true;
		if (Params.IsValid())
		{
			Params->TryGetBoolField(TEXT("dry_run"), bDryRun);
		}
		Outcome->SetBoolField(TEXT("dry_run"), bDryRun);
		Outcome->SetBoolField(TEXT("changed"), false);
		Outcome->SetStringField(TEXT("apply_status"), TEXT("not_requested"));
		Outcome->SetStringField(TEXT("compile_status"), TEXT("not_requested"));
		Outcome->SetStringField(TEXT("readback_status"), TEXT("not_requested"));
		Outcome->SetStringField(TEXT("rollback_status"), TEXT("not_requested"));
		Outcome->SetStringField(TEXT("save_status"), TEXT("not_requested"));
		Outcome->SetStringField(TEXT("post_save_status"), TEXT("not_requested"));
		Outcome->SetNumberField(TEXT("target_compile_count"), 0);
		Outcome->SetNumberField(TEXT("recovery_compile_count"), 0);
		Outcome->SetBoolField(TEXT("saved"), false);
		Outcome->SetBoolField(TEXT("blocked"), false);
		Outcome->SetArrayField(TEXT("diagnostics"), { MakeShared<FJsonValueString>(InOutRefusal.ErrorMessage) });
		InOutRefusal = WithCompactOutcome(InOutRefusal, Outcome);
	}
}

FCortexCommandResult FCortexGraphCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	(void)DeferredCallback;

	FCortexCommandResult Result = ExecuteCommand(Command, Params);
	const bool bAssetRead = Command == TEXT("get_authoring_context") || Command == TEXT("list_graphs")
		|| Command == TEXT("search_nodes") || Command == TEXT("trace_exec") || Command == TEXT("trace_dataflow")
		|| Command == TEXT("get_subgraph") || Command == TEXT("list_event_handlers")
		|| Command == TEXT("find_event_handler") || Command == TEXT("find_function_calls")
		|| Command == TEXT("get_node_settings") || Command == TEXT("export_text") || Command == TEXT("diff_text");
	if (bAssetRead)
	{
		FCortexEditorUtils::AddRedirectorProvenance(Params, Result);
	}
	return Result;
}

FCortexCommandResult FCortexGraphCommandHandler::ExecuteCommand(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params)
{
	if (Command == TEXT("get_authoring_context"))
	{
		return FCortexGraphAuthoringContext::Read(Params);
	}
	if (Command == TEXT("add_node") || Command == TEXT("remove_node") || Command == TEXT("remove_nodes") || Command == TEXT("connect")
		|| Command == TEXT("disconnect") || Command == TEXT("set_pin_value") || Command == TEXT("auto_layout")
		|| Command == TEXT("move_nodes")
		|| Command == TEXT("apply_patch") || Command == TEXT("set_node_settings") || Command == TEXT("split_getter"))
	{
		FCortexCommandResult GuardError;
		if (RejectBlockedGraphMutation(Params, GuardError))
		{
			// A patch caller always gets the compact result. The guard runs before any load, so the
			// refusal states no fingerprint, dirty state, mapping or locator: those are unknown.
			if (Command == TEXT("apply_patch")) GuardError = WithCompactOutcome(GuardError, MakeUnloadedRefusalJson(Params, GuardError));
			return GuardError;
		}
	}
	if (Command == TEXT("apply_text"))
	{
		bool bGuardDryRun = true;
		if (Params.IsValid() && Params->HasField(TEXT("dry_run")))
		{
			Params->TryGetBoolField(TEXT("dry_run"), bGuardDryRun);
		}
		if (!bGuardDryRun)
		{
			FCortexCommandResult GuardError;
			if (RejectBlockedGraphMutation(Params, GuardError))
			{
				if (!GuardError.ErrorDetails.IsValid())
				{
					GuardError.ErrorDetails = MakeShared<FJsonObject>();
				}
				GuardError.ErrorDetails->SetStringField(TEXT("reason"), TEXT("blocked_asset"));
				return GuardError;
			}
		}
	}

	if (Command == TEXT("list_graphs"))
	{
		return FCortexGraphNodeOps::ListGraphs(Params);
	}
	if (Command == TEXT("search_nodes"))
	{
		return FCortexGraphNodeOps::SearchNodes(Params);
	}
	if (Command == TEXT("trace_exec"))
	{
		return FCortexGraphTraceOps::TraceExec(Params);
	}
	if (Command == TEXT("trace_dataflow"))
	{
		return FCortexGraphTraceOps::TraceDataflow(Params);
	}
	if (Command == TEXT("get_subgraph"))
	{
		return FCortexGraphTraceOps::GetSubgraph(Params);
	}
	if (Command == TEXT("list_event_handlers"))
	{
		return FCortexGraphTraceOps::ListEventHandlers(Params);
	}
	if (Command == TEXT("find_event_handler"))
	{
		return FCortexGraphTraceOps::FindEventHandler(Params);
	}
	if (Command == TEXT("find_function_calls"))
	{
		return FCortexGraphTraceOps::FindFunctionCalls(Params);
	}
	if (Command == TEXT("add_node"))
	{
		return FCortexGraphNodeOps::AddNode(Params);
	}
	if (Command == TEXT("describe_node"))
	{
		return FCortexGraphNodeOps::DescribeNode(Params);
	}
	if (Command == TEXT("remove_node"))
	{
		return FCortexGraphNodeOps::RemoveNode(Params);
	}
	if (Command == TEXT("remove_nodes"))
	{
		return FCortexGraphNodeOps::RemoveNodes(Params);
	}
	if (Command == TEXT("move_nodes"))
	{
		return FCortexGraphNodeOps::MoveNodes(Params);
	}
	if (Command == TEXT("split_getter"))
	{
		return FCortexGraphSplitGetter::Execute(Params);
	}
	if (Command == TEXT("connect"))
	{
		return FCortexGraphConnectionOps::Connect(Params);
	}
	if (Command == TEXT("disconnect"))
	{
		return FCortexGraphConnectionOps::Disconnect(Params);
	}
	if (Command == TEXT("set_pin_value"))
	{
		return FCortexGraphNodeOps::SetPinValue(Params);
	}
	if (Command == TEXT("get_node_settings"))
	{
		return FCortexGraphNodeSettingsOps::GetNodeSettings(Params);
	}
	if (Command == TEXT("set_node_settings"))
	{
		return FCortexGraphNodeSettingsOps::SetNodeSettings(Params);
	}
	if (Command == TEXT("auto_layout"))
	{
		return FCortexGraphNodeOps::AutoLayout(Params);
	}
	if (Command == TEXT("apply_patch"))
	{
		return HandleApplyPatch(Params);
	}
	if (Command == TEXT("export_text"))
	{
		return FCortexGraphTextOps::ExportText(Params);
	}
	if (Command == TEXT("diff_text"))
	{
		return FCortexGraphTextOps::DiffText(Params);
	}
	if (Command == TEXT("apply_text"))
	{
		return FCortexGraphTextOps::ApplyText(Params);
	}
	if (Command == TEXT("describe_node"))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::UnsupportedOperation,
			TEXT("graph.describe_node behavior is implemented by feat/safe-graph-authoring-recovery")
		);
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown graph command: %s"), *Command)
	);
}

TArray<FCortexCommandInfo> FCortexGraphCommandHandler::GetSupportedCommands() const
{
	return {
		FCortexCommandInfo{ TEXT("get_authoring_context"), TEXT("Inspect Blueprint authoring context, candidate graphs, and current authoring fingerprint") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Optional(TEXT("target"), TEXT("object"), TEXT("Optional target graph locator: graph_ref, or graph_name without graph_ref (resolved like graph_name). A nested graph (Animation Blueprint state, transition or conduit graph, or any graph a node publishes) resolves read-only: graph_kind is its nested kind, is_mutable is false, and apply_patch still refuses it"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Optional graph to resolve as the target, like graph_name on the other graph reads (also accepted as target.graph_name when target has no graph_ref; graph_ref keeps precedence). A name carried by several graphs fails with INVALID_FIELD and details.candidates [{graph_guid, graph_name, graph_kind, subgraph_path}]; a name carried only by nested graphs fails with GRAPH_NOT_FOUND and nested_candidates")).RollbackSafe(),
		FCortexCommandInfo{ TEXT("list_graphs"), TEXT("List user-visible Blueprint graphs with kind metadata, a stable graph_guid and root-relative path per graph, and owning_interface for interface_impl graphs. Nested graphs (composite bodies, Animation Blueprint state machine, state, transition and conduit graphs) are listed with include_subgraphs, are read-only and are addressed by graph_guid (or graph_path when graph_guid_unique is false)") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Optional(TEXT("include_subgraphs"), TEXT("boolean"), TEXT("Also list nested graphs below the root graphs with kind, parent_graph_guid, owner_node_guid and path; composite children keep parent_graph and subgraph_path. A tree deeper than 8 levels reports truncated and truncated_parent_graph_guids"))
			.Optional(TEXT("kind"), TEXT("string"), TEXT("Only graphs of this kind (root: ubergraph, function, macro, delegate, interface_impl; nested: composite, anim_state_machine, anim_state, anim_transition_rule, anim_custom_transition, anim_conduit, anim_blend_space, anim_blend_space_sample, nested); implies include_subgraphs"))
			.Optional(TEXT("parent_graph_guid"), TEXT("string"), TEXT("Only the nested graphs directly below the graph with this GraphGuid; implies include_subgraphs")).RollbackSafe(),
		FCortexCommandInfo{ TEXT("search_nodes"), TEXT("Search nodes across graphs, nested graphs included, by class, function name, or display name; all filters are optional, and with none the full node inventory in scope is returned. Results carry graph_guid") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Optional(TEXT("node_class"), TEXT("string"), TEXT("Optional node class filter, case-insensitive; matches the node's class or any superclass (leading U optional, e.g. K2Node_Event also returns custom events); a trailing * is a prefix match on the class name (e.g. K2Node_Call*)"))
			.Optional(TEXT("function_name"), TEXT("string"), TEXT("Optional function-name filter for call nodes"))
			.Optional(TEXT("display_name"), TEXT("string"), TEXT("Optional case-insensitive substring filter on the node display name (title)"))
			.Optional(TEXT("query"), TEXT("string"), TEXT("Free-text alias of display_name (case-insensitive substring of the node title); INVALID_FIELD when both are given"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Optional: restrict search to this root graph and the graphs nested below it (unknown names fail with GRAPH_NOT_FOUND, a name matching only nested graphs lists nested_candidates); default searches all graphs"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("Optional: restrict search to the graph with this GraphGuid and the graphs nested below it; GRAPH_NOT_FOUND when unknown, INVALID_FIELD when shared by several graphs (use graph_path)"))
			.Optional(TEXT("graph_path"), TEXT("string"), TEXT("Optional: restrict search to the graph at this root-relative path published by list_graphs, and the graphs nested below it"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path to restrict search (relative to graph_name); with graph_guid/graph_path it must equal that graph's own subgraph_path"))
			.Optional(TEXT("compact"), TEXT("boolean"), TEXT("Omit node_class from results (default: true)")).RollbackSafe(),
		FCortexCommandInfo{ TEXT("trace_exec"), TEXT("Trace execution flow from a starting node; without a graph the first node of that name in any graph, nested graphs included, starts the trace") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Required(TEXT("start_node_id"), TEXT("string"), TEXT("Identifier of the starting node"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Root graph containing the node; with graph_guid/graph_path it must name the resolved graph"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("GraphGuid of the graph containing the node (any graph in the tree, nested graphs read-only); GRAPH_NOT_FOUND when unknown, INVALID_FIELD when shared by several graphs (use graph_path)"))
			.Optional(TEXT("graph_path"), TEXT("string"), TEXT("Root-relative path of the graph containing the node, as published by list_graphs"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path"))
			.Optional(TEXT("max_depth"), TEXT("number"), TEXT("Maximum traversal depth"))
			.Optional(TEXT("include_edges"), TEXT("boolean"), TEXT("Include traced edge list")).RollbackSafe(),
		FCortexCommandInfo{ TEXT("trace_dataflow"), TEXT("Trace data-flow from a starting node; without a graph the first node of that name in any graph, nested graphs included, starts the trace") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Required(TEXT("start_node_id"), TEXT("string"), TEXT("Identifier of the starting node"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Root graph containing the node; with graph_guid/graph_path it must name the resolved graph"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("GraphGuid of the graph containing the node (any graph in the tree, nested graphs read-only); GRAPH_NOT_FOUND when unknown, INVALID_FIELD when shared by several graphs (use graph_path)"))
			.Optional(TEXT("graph_path"), TEXT("string"), TEXT("Root-relative path of the graph containing the node, as published by list_graphs"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path"))
			.Optional(TEXT("max_depth"), TEXT("number"), TEXT("Maximum traversal depth"))
			.Optional(TEXT("include_edges"), TEXT("boolean"), TEXT("Include traced edge list")).RollbackSafe(),
		FCortexCommandInfo{ TEXT("get_subgraph"), TEXT("Read a graph or selected node subset with optional edges; nested graphs (including Animation Blueprint state, transition and conduit graphs, read-only) are addressed by graph_guid or graph_path. Pass compact:false to also get each node's position {x, y} (compact, the default, omits positions). Pass detail='summary' to read node identities/metadata and the edge list without pin arrays, so a mid-size graph stays under the inline response budget. An oversized response is refused inline: select fewer node_ids, drop include_edges, or pass out_path to write the complete response to a file") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Root graph to inspect, defaults to EventGraph; a name that matches only nested graphs fails with GRAPH_NOT_FOUND and nested_candidates. With graph_guid/graph_path it must name the resolved graph"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("GraphGuid of any graph in the tree (list_graphs include_subgraphs); GRAPH_NOT_FOUND when unknown, INVALID_FIELD when shared by several graphs (use graph_path)"))
			.Optional(TEXT("graph_path"), TEXT("string"), TEXT("Root-relative path published by list_graphs; resolves graphs whose graph_guid is not unique"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path; with graph_guid/graph_path it must equal that graph's own subgraph_path"))
			.Optional(TEXT("detail"), TEXT("string"), TEXT("Node representation: 'full' (default) serializes every pin, 'summary' omits pin arrays and keeps node identity, metadata and the edge list; any other value is refused. Container responses echo detail"))
			.Optional(TEXT("node_id"), TEXT("string"), TEXT("Optional single node identifier; combined with node_ids when both are given"))
			.Optional(TEXT("node_ids"), TEXT("array"), TEXT("Optional subset of node identifiers"))
			.Optional(TEXT("expand"), TEXT("string"), TEXT("Expand the node_id/node_ids selection along links: exec adds the downstream exec chain, data adds the pure nodes feeding the included nodes' inputs (transitively, never an impure source), all does both, so one call on an event or function entry returns the whole routine. Each node then carries included_by (selected, exec or data), via_node (the node that linked it) and depth (hops from the selection), and the response carries expand_truncated. Requires a selection; a single node_id with expand returns the container (nodes, node_count), not the bare node"))
			.Optional(TEXT("expand_depth"), TEXT("number"), TEXT("With expand: maximum hops from the selection (default unlimited); expand_truncated is true when a node at this depth still has an exec or pure-feeder link the walk would follow to a node left out"))
			.Optional(TEXT("include_edges"), TEXT("boolean"), TEXT("Include edges between returned nodes (default false; detail='summary' defaults it to true because the edges are the lean topology)"))
			.Optional(TEXT("compact"), TEXT("boolean"), TEXT("Compact node serialization (default: true); compact:false adds each node's position {x, y}, node_class and pin_count"))
			.Optional(TEXT("out_path"), TEXT("string"), TEXT("Write the complete response to this file with the safe-file contract (a path inside the project or an allowed output root) and reply with a summary: out_path, node_count, bytes, edge_count when include_edges=true, and expand_truncated with expand. Use it when the graph is too large for an inline response"))
			.RollbackSafe(),
		FCortexCommandInfo{ TEXT("list_event_handlers"), TEXT("List event entry nodes across Blueprint graphs, nested graphs included; results carry graph_guid") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("Restrict to the graph with this GraphGuid and the graphs nested below it; GRAPH_NOT_FOUND when unknown, INVALID_FIELD when shared (use graph_path)"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Only with graph_guid/graph_path: must name the resolved graph; never a scope on its own"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Only with graph_guid/graph_path: must equal the resolved graph's own subgraph_path; never a scope on its own"))
			.Optional(TEXT("graph_path"), TEXT("string"), TEXT("Restrict to the graph at this root-relative path (list_graphs) and the graphs nested below it")).RollbackSafe(),
		FCortexCommandInfo{ TEXT("find_event_handler"), TEXT("Find matching event entry nodes across graphs, nested graphs included; results carry graph_guid") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Required(TEXT("event_name"), TEXT("string"), TEXT("Event display name or identifier to match"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("Restrict to the graph with this GraphGuid and the graphs nested below it; GRAPH_NOT_FOUND when unknown, INVALID_FIELD when shared (use graph_path)"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Only with graph_guid/graph_path: must name the resolved graph; never a scope on its own"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Only with graph_guid/graph_path: must equal the resolved graph's own subgraph_path; never a scope on its own"))
			.Optional(TEXT("graph_path"), TEXT("string"), TEXT("Restrict to the graph at this root-relative path (list_graphs) and the graphs nested below it")).RollbackSafe(),
		FCortexCommandInfo{ TEXT("find_function_calls"), TEXT("Find call-function nodes by function name across graphs, nested graphs included; results carry graph_guid") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Required(TEXT("function_name"), TEXT("string"), TEXT("Function-name filter"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("Restrict to the graph with this GraphGuid and the graphs nested below it; GRAPH_NOT_FOUND when unknown, INVALID_FIELD when shared (use graph_path)"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Only with graph_guid/graph_path: must name the resolved graph; never a scope on its own"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Only with graph_guid/graph_path: must equal the resolved graph's own subgraph_path; never a scope on its own"))
			.Optional(TEXT("graph_path"), TEXT("string"), TEXT("Restrict to the graph at this root-relative path (list_graphs) and the graphs nested below it")).RollbackSafe(),
		FCortexCommandInfo{ TEXT("add_node"), TEXT("Add a node to a mutable graph. Delegate graphs are readable but not mutable. The response reports the final position; use position for absolute coordinates or placement to put the node beside an existing node.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Required(TEXT("node_class"), TEXT("string"), TEXT("Node class to create"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Target graph, defaults to EventGraph"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path (e.g. 'BeginPlay.Inner')"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("Never accepted: addressing is graph_name/subgraph_path. A graph_guid is refused (INVALID_OPERATION for a nested read-only graph, INVALID_FIELD otherwise, GRAPH_NOT_FOUND when unknown) instead of silently targeting the default graph"))
			.Optional(TEXT("position"), TEXT("object"), TEXT("Optional node placement coordinates {x, y}; exclusive with placement"))
			.Optional(TEXT("placement"), TEXT("object"), TEXT("Optional placement relative to an anchor node: {relative_to: node_id or node_guid of the anchor, side: left|right|above|below, gap?: pixels (default 80), offset?: {x,y} pixels applied after the side placement}. The node is placed beside the anchor's body (estimated size, as auto_layout measures it), aligned with its top edge (left/right) or left edge (above/below). Exclusive with position; an unknown anchor fails with NODE_NOT_FOUND and adds nothing"))
			.Optional(TEXT("params"), TEXT("object"), TEXT("Node-specific creation parameters")).RollbackSafe(),
		FCortexCommandInfo{ TEXT("describe_node"), TEXT("Return the typed construction contract for a supported node class") }
			.Required(TEXT("node_class"), TEXT("string"), TEXT("Node class to describe"))
			.Optional(TEXT("asset_path"), TEXT("string"), TEXT("Optional Blueprint asset path; validates the contract against that Blueprint's class context"))
			.Optional(TEXT("target"), TEXT("object"), TEXT("Optional target graph locator (graph_ref or graph_guid/graph_path); requires asset_path"))
			.Optional(TEXT("params"), TEXT("object"), TEXT("Optional construction params used to allocate expected pins")).RollbackSafe(),
		FCortexCommandInfo{ TEXT("remove_node"), TEXT("Remove a node from a mutable graph and clean up connections. Delegate graphs are readable but not mutable.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Identifier of the node to remove"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Graph containing the node"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path (e.g. 'BeginPlay.Inner')")),
		FCortexCommandInfo{ TEXT("remove_nodes"), TEXT("Remove several nodes from a mutable graph in one transaction and clean up their connections. Pass exactly one of node_ids (remove exactly these nodes) or keep_node_ids (remove every other node). A function body is cleared in one call with keep_node_ids naming its entry and result nodes: every other node goes, including macro instances and pure nodes that also fed nodes outside the removed set. Function entry nodes, the last remaining function result node, and nodes the editor refuses to delete are never removed; they are reported in kept (extra function result nodes can be removed as long as at least one remains). Every identifier must resolve or nothing is removed. dry_run previews the removal without changing the graph. With cascade_exec_chain=true (node_ids only), each selected node's exclusively owned execution chain is added: an exec-driven node is removed only when every exec input that reaches it comes from the removal set, so a node driven from outside (a shared event) stays; cascade_node_ids lists the nodes the cascade added. Preview and apply report override_events for each override event (K2Node_Event with bOverrideFunction) in the removal set: function, declared_in, native_declaration, has_native_default (removing the override falls back to the native _Implementation), blueprint_callers (loaded call nodes whose dispatch class is this Blueprint's class or a subclass: a self/external call scope, the owning Blueprint's direct parent class for a Call Parent node, or the class of the pin linked into the call's self pin when that pin is linked; asset_path, graph_name, node_guid), blueprint_callers_complete with unloaded_referencers (this Blueprint's package, its derived Blueprint packages and their referencers), and native_callers \"not_enumerable\" (C++ call sites cannot be found from the editor; a BlueprintImplementableEvent or BlueprintNativeEvent declared in C++ exists to be called by native code). Informational: never blocks the removal. Delegate graphs are readable but not mutable.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Optional(TEXT("node_ids"), TEXT("array"), TEXT("Non-empty array of node identifiers (node_id or node_guid) to remove; mutually exclusive with keep_node_ids"))
			.Optional(TEXT("keep_node_ids"), TEXT("array"), TEXT("Non-empty array of node identifiers (node_id or node_guid) to keep: every other removable node of the graph is removed; mutually exclusive with node_ids"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Graph containing the nodes, defaults to EventGraph"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path (e.g. 'BeginPlay.Inner')"))
			.Optional(TEXT("cascade_exec_chain"), TEXT("boolean"), TEXT("Add the exclusively owned downstream execution chain of every selected node (requires node_ids; strict boolean; default false)"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview only: report removed_node_ids, cascade_node_ids, kept and the counts without changing the graph (default: false)")),
		FCortexCommandInfo{ TEXT("move_nodes"), TEXT("Move existing nodes of a mutable graph to given positions in one transaction. Only positions change; a comment node moves without the nodes inside it. Every identifier must resolve or nothing is moved. Saving is explicit. Returns nodes [{node_id, node_guid, position, previous_position}], changed_node_count and unchanged; nodes that are already in place do not dirty the asset. Delegate graphs are readable but not mutable.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Required(TEXT("nodes"), TEXT("array"), TEXT("Non-empty array of {node_id, position: {x, y}}: node_id or node_guid of the node and its new position, whole numbers in graph pixels"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Graph containing the nodes, defaults to EventGraph"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path (e.g. 'BeginPlay.Inner')")),
		FCortexCommandInfo{ TEXT("split_getter"), TEXT("Split a pure Variable Get node whose output feeds several distinct consumer nodes: the first consumer (by link order) keeps the original node and every other consumer gets its own get node (same variable reference and self/target wiring) placed left of that consumer. One transaction; dry_run previews. Impure variations (branch, validated_object) are refused with INVALID_OPERATION; a getter with fewer than two consumers is reported unchanged. Returns original_node_id, created [{node_id, node_guid, consumer_node_guid}] and consumer_count. Delegate graphs are readable but not mutable.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Identifier (node_id or node_guid) of the Variable Get node to split"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Graph containing the node, defaults to EventGraph"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path (e.g. 'BeginPlay.Inner')"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview only: report consumer_count and the getters that would be created without changing the graph (default: false)")),
		FCortexCommandInfo{ TEXT("connect"), TEXT("Connect two pins in a mutable graph. Delegate graphs are readable but not mutable.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Required(TEXT("source_node"), TEXT("string"), TEXT("Node identifier of the output node (node_id or node_guid)"))
			.Required(TEXT("source_pin"), TEXT("string"), TEXT("Output pin name"))
			.Required(TEXT("target_node"), TEXT("string"), TEXT("Node identifier of the input node (node_id or node_guid)"))
			.Required(TEXT("target_pin"), TEXT("string"), TEXT("Input pin name"))
			.Optional(TEXT("from_node"), TEXT("string"), TEXT("Alias of source_node"))
			.Optional(TEXT("source_node_id"), TEXT("string"), TEXT("Alias of source_node"))
			.Optional(TEXT("from_pin"), TEXT("string"), TEXT("Alias of source_pin"))
			.Optional(TEXT("to_node"), TEXT("string"), TEXT("Alias of target_node"))
			.Optional(TEXT("target_node_id"), TEXT("string"), TEXT("Alias of target_node"))
			.Optional(TEXT("to_pin"), TEXT("string"), TEXT("Alias of target_pin"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Graph containing both nodes"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path (e.g. 'BeginPlay.Inner')")).RollbackSafe(),
		FCortexCommandInfo{ TEXT("disconnect"), TEXT("Disconnect pins in a mutable graph: node_id + pin_name breaks every link on that pin; graph.connect's source_node + source_pin + target_node + target_pin breaks only that one link. Delegate graphs are readable but not mutable.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Optional(TEXT("node_id"), TEXT("string"), TEXT("Pin shape: node containing the pin whose links are all broken (node_id or node_guid)"))
			.Optional(TEXT("pin_name"), TEXT("string"), TEXT("Pin shape: pin to disconnect from everything"))
			.Optional(TEXT("source_node"), TEXT("string"), TEXT("Link shape: node identifier of one end of the link (node_id or node_guid)"))
			.Optional(TEXT("source_pin"), TEXT("string"), TEXT("Link shape: pin on source_node"))
			.Optional(TEXT("target_node"), TEXT("string"), TEXT("Link shape: node identifier of the other end of the link (node_id or node_guid)"))
			.Optional(TEXT("target_pin"), TEXT("string"), TEXT("Link shape: pin on target_node"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Graph containing the node"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path (e.g. 'BeginPlay.Inner')")),
		FCortexCommandInfo{ TEXT("set_pin_value"), TEXT("Set an input pin default in a mutable graph. Delegate graphs are readable but not mutable. Non-text pins use value; FText pins may use canonical text descriptor and are verified after save/reload.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Node containing the pin"))
			.Required(TEXT("pin_name"), TEXT("string"), TEXT("Input pin to modify"))
			.Optional(TEXT("value"), TEXT("string"), TEXT("Raw literal pin default for non-text pins or literal FText"))
			.Optional(TEXT("text"), TEXT("object"), TEXT("Canonical FText descriptor for FText pins"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Graph containing the node"))
			.Optional(TEXT("graph_kind"), TEXT("string"), TEXT("Graph kind disambiguator for persisted writes"))
			.Optional(TEXT("owning_interface"), TEXT("string"), TEXT("Interface owner disambiguator for interface implementation graphs"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path (e.g. 'BeginPlay.Inner')"))
			.Optional(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Optional stale-write guard")),
		FCortexCommandInfo{ TEXT("get_node_settings"), TEXT("Read an animation graph node's settings: the editable members of its runtime node struct (e.g. BoneToModify, RotationMode, AlphaInputType, AlphaBoolBlend), or one value by property_path. Also returns pin_properties (members whose value comes from a pin or binding: write those with set_pin_value), target_skeleton and the fingerprint set_node_settings accepts as expected_fingerprint") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Anim Blueprint"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Anim graph node to read"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Graph containing the node, e.g. AnimGraph (default EventGraph)"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path"))
			.Optional(TEXT("property_path"), TEXT("string"), TEXT("Path relative to the node struct: dot-separated members, each optionally indexed, e.g. AlphaBoolBlend.BlendInTime or LayerSetup[0].BranchFilters"))
			.RollbackSafe().StrictParams(),
		FCortexCommandInfo{ TEXT("set_node_settings"), TEXT("Write an animation graph node's settings by property path in one undoable step, as an edit in the details panel would: node-class reactions run and the node is reconstructed, so pins whose visibility the edit changes (e.g. AlphaInputType Float -> Bool shows bAlphaBoolEnabled) are current at once; links on surviving pins are kept. All paths are validated before anything changes; FBoneReference names are checked against the target skeleton. Members whose value comes from a pin or binding are refused (use set_pin_value). Compile and save stay explicit") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Anim Blueprint"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Anim graph node to modify"))
			.Required(TEXT("values"), TEXT("object"), TEXT("Non-empty object of property path -> JSON value, e.g. {\"BoneToModify.BoneName\": \"spine_01\", \"AlphaInputType\": \"Bool\", \"AlphaBoolBlend.BlendInTime\": 0.2}. Paths are relative to the node struct; indices address existing array elements; a struct value updates only the fields it names"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Graph containing the node, e.g. AnimGraph (default EventGraph); nested Anim Blueprint graphs are read-only"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview before/after values and validation without changing or dirtying the asset (default: false); pin changes are only reported by an apply"))
			.Optional(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Optional stale-write guard: the fingerprint returned by get_node_settings or a previous set_node_settings"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("auto_layout"), TEXT("Auto-arrange node bodies in mutable Blueprint graphs using execution-first left-to-right flow. Layout only: saving is explicit. Returns node_count, graphs_processed, changed_node_count and unchanged; an unchanged layout does not dirty the asset. Delegate graphs are readable but not mutable.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Specific graph to layout"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite child path; requires graph_name"))
			.Optional(TEXT("mode"), TEXT("string"), TEXT("full (default) repositions all nodes; incremental positions only nodes at (0,0), or exactly node_ids when that target set is given, reserving established bodies without moving them"))
			.Optional(TEXT("node_ids"), TEXT("array"), TEXT("Incremental only: non-empty explicit target set of node ids or node_guids. Exactly these nodes are movable; every other node is a reserved body, including a legitimate node at (0,0). Targets with established neighbours are anchored to them instead of a fresh full-graph layout. Unknown or ambiguous ids are refused"))
			.Optional(TEXT("horizontal_spacing"), TEXT("number"), TEXT("Horizontal body clearance in graph pixels (default: 80)"))
			.Optional(TEXT("vertical_spacing"), TEXT("number"), TEXT("Vertical body clearance in graph pixels (default: 40)")),
		FCortexCommandInfo{ TEXT("export_text"), TEXT("Export one Blueprint graph as deterministic canonical text (format v1) with a revision bound to the text and the stale-relevant fingerprint. Round-trippable: graph.apply_text on an unchanged export is a no-op with a byte-identical fresh export. Header: cortex-graph-text 1, asset, graph; node/opaque/default/edge lines sorted; JSON object values canonical. Authorable node families: CallFunction, VariableGet, VariableSet, Event, ComponentBoundEvent, DynamicCast, MacroInstance, SwitchEnum, ConstructObject, IfThenElse, ExecutionSequence, Self, Knot, MakeArray, SwitchInteger, SwitchString; every other node is emitted as opaque and preserved. Layout, comments, enabled state, breakpoints and subgraph contents are excluded. Read-only graphs (delegate signatures, nested Animation Blueprint graphs) export with mutable=false. Limits: 4 MiB UTF-8, 65536 lines, 64 KiB per line, 2048 nodes per graph. With out_path the canonical text is written UTF-8 without BOM and the reply omits inline text, adding out_path and bytes") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Root graph name, defaults to EventGraph; with graph_guid/graph_path it must name the resolved graph"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("GraphGuid of any graph in the tree; GRAPH_NOT_FOUND when unknown, INVALID_FIELD when shared by several graphs (use graph_path)"))
			.Optional(TEXT("graph_path"), TEXT("string"), TEXT("Root-relative graph path published by graph.list_graphs"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Dot-separated composite subgraph path; with graph_guid/graph_path it must equal that graph's own subgraph_path"))
			.Optional(TEXT("out_path"), TEXT("string"), TEXT("Write raw canonical text through the safe-file contract instead of returning text inline; reply adds out_path and bytes"))
			.RollbackSafe().StrictParams(),
		FCortexCommandInfo{ TEXT("diff_text"), TEXT("Compare edited graph text with the live Blueprint graph without mutating it. Returns structured added/removed nodes, defaults set/inherited (omitted default lines inherit the live or constructor default), added/removed edges, counts, applicable, canonical (input bytes equal canonical serialization), and refusals (bounded 64 plus an omission marker) for retypes, opaque creation, blocked removals, unlinked_create_delegate, non-round-trippable nodes and invalid/read-only/native/connected default edits. Header is authoritative and must agree with the asset and any explicit selectors (header_mismatch). base_matches is present when expected_revision is supplied and never refuses. out_path writes the complete JSON report through the safe-file contract and returns only a bounded summary (identity, revision, fingerprint, base_matches?, canonical, applicable, counts, refusal_count, out_path, bytes) without diff/refusals arrays") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Optional(TEXT("text"), TEXT("string"), TEXT("Graph text document (mutually exclusive with text_path)"))
			.Optional(TEXT("text_path"), TEXT("string"), TEXT("File containing graph text, read through the safe-file contract (mutually exclusive with text)"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Optional selector; when supplied it must resolve to the same graph as the text header"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("Optional selector; when supplied it must match the text header graph"))
			.Optional(TEXT("graph_path"), TEXT("string"), TEXT("Optional selector; when supplied it must match the text header graph path"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Optional selector; when supplied it must agree with the text header graph"))
			.Optional(TEXT("expected_revision"), TEXT("string"), TEXT("Optional revision to compare against the live graph; result reports base_matches without refusing"))
			.Optional(TEXT("out_path"), TEXT("string"), TEXT("Write the JSON diff report through the safe-file contract; reply adds out_path and bytes"))
			.RollbackSafe().StrictParams(),
		FCortexCommandInfo{ TEXT("apply_text"), TEXT("Apply edited graph text to one mutable Blueprint graph as a single verified transaction through the graph patch coordinator: one undo transaction, one optional compile, authoritative readback, fatal round-trip verification (re-export must match desired nodes, edges and every explicit default and must itself re-apply unchanged), and explicit save. Dry run is the default and, because compile defaults to true, the default call performs apply -> compile -> readback -> round-trip verification -> verified rollback (compile_status reports the real compilation result; pass compile=false for a pure preflight diff). A preview compile readback mismatch or round-trip failure is a VERIFICATION_FAILED command error carrying the compact outcome after rollback; the asset is blocked only when rollback verification fails. expected_revision is required and binds the text to the stale-relevant fingerprint; a stale revision is STALE_PRECONDITION with details.current_revision before mutation. Omission of a live node is a removal request subject to removal_blocked; omitted default lines inherit; native defaults are read-only; opaque nodes are preserved and cannot be created; changing a node's family/params in place is node_retyped. Limits: 4 MiB text, 64 added/removed nodes and pin updates, 256 connections/disconnects, 64 KiB normalized patch request, 2048 asset nodes. Preview compile is unavailable (verified:null) when the Blueprint status is not up-to-date or a play session is active; transient preview side effects include dirty notifications, dependent recompilation and cleared breakpoints on removed nodes, while the target's authoring hash, generated state, dirty flag, status, revision, undo history and saved package stay unchanged. save=true requires dry_run=false and compile=true") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset"))
			.Optional(TEXT("text"), TEXT("string"), TEXT("Graph text document (mutually exclusive with text_path)"))
			.Optional(TEXT("text_path"), TEXT("string"), TEXT("File containing graph text, read through the safe-file contract (mutually exclusive with text)"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Optional selector; when supplied it must resolve to the same graph as the text header"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("Optional selector; when supplied it must match the text header graph"))
			.Optional(TEXT("graph_path"), TEXT("string"), TEXT("Optional selector; when supplied it must match the text header graph path"))
			.Optional(TEXT("subgraph_path"), TEXT("string"), TEXT("Optional selector; when supplied it must agree with the text header graph"))
			.Required(TEXT("expected_revision"), TEXT("string"), TEXT("revision returned by graph.export_text for the same graph state; stale revisions are refused before mutation"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview only (default: true). With compile=true it performs the real preview compile and restores the asset; with compile=false it returns the preflight diff only"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile the target once after applying the text (default: true); dry_run=true with compile=true reports the real compilation result and then restores the asset"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist the target package after verified readback (default: false); requires dry_run=false and compile=true and a clean starting package")),
		FCortexCommandInfo{ TEXT("apply_patch"), TEXT("Preview or apply one typed graph patch as a single verified transaction: reversible mutation, one target compile, authoritative readback and optional explicit persistence. Two mutually exclusive shells share the envelope: the authoring shell (nodes/connections/pin_updates) and the migration shell, which publishes replace_entry (replaces a stale inherited implementation entry while preserving the downstream body), copy_subgraph / move_subgraph (bounded same-asset transfer of a selected node set between two graphs with explicit boundary mappings and both-graph recovery), prune_island (removes only the uniquely owned execution island of one entry, preserving every shared node and every retained-consumer link, with a published partition) and retire_entries (retires a reviewed set of obsolete event entries: an inherited unbound override event; a Widget lifecycle override (Construct/PreConstruct/Destruct/OnInitialized) whose Blueprint parent is a native widget class that owns the lifecycle hook; a component-bound delegate event whose component property, delegate property and generated binding function all resolve with no ambiguous duplicate binding and no in-asset reference; or an unreferenced custom event with no in-asset caller and call_in_editor=false. A component-bound or custom-event plan publishes requires_compile=true because its generated component delegate binding and generated function are cleared only by a successful compile, and an admitted additional node the compiler consumes (a macro instance, a latent call or a delegate node) does the same) and replace_call_output (reconnects the reviewed consumer edges of an in-use orphaned call output to the call's current output of the same canonical type: the preview publishes the exact consumer inventory, the apply requires the caller's exact echo of it, breaks only the reviewed old links, demands a direct schema make for each replacement edge, removes the now-unlinked orphan pin and never reconstructs the call node; it is repair-eligible on a compile-invalid Blueprint) and replace_interface (moves a Blueprint from an old interface to a new one: the graphs of the mapped function-style functions are adopted by a new description of the new interface so every body node keeps its GUID, each stale entry/terminator is replaced through the replace_entry path, and the old description and its unimplemented stubs are removed; one transaction, one compile, journaled recovery; it refuses a missing function_map entry, an incomplete pin_map, an in-asset caller of the old interface and a derived Blueprint override of a mapped function) and retarget_calls (re-points every message, typed call and cast to an old owner's function in one asset at a new owner's function: the preview publishes the per-site pin and link inventory with a validation_hash, the apply requires the caller's exact echo of it and refuses a missing, extra or re-linked site before anything mutates, never uses BREAK_OTHERS, verifies the exact node set and links natively and restores every touched node on failure). Standalone command: it cannot run inside a rollback-enabled batch because an outer batch cannot undo its compile or save boundary. Limits: max_nodes=64, max_edges=256, max_client_id_length=32, max_request_size_bytes=65536, max_scanned_nodes=2048.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to the Blueprint asset; the patch request must name the same asset"))
			.Optional(TEXT("target"), TEXT("object"), TEXT("Target locator: graph_ref with a canonical graph_guid (plus optional subgraph_path) or implementation with owner_class and function_name. Required by an authoring request and by replace_entry; copy_subgraph / move_subgraph, prune_island, retire_entries, replace_call_output, replace_interface and retarget_calls address their graphs through migration and must not carry target."))
			.Required(TEXT("patch_id"), TEXT("string"), TEXT("Caller-generated UUID that deterministically derives the identity of every new node"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Stale-write guard copied from graph.get_authoring_context: graph_authoring_version 1 plus graph_authoring_hash, package_saved_hash, is_dirty, dirty_epoch and not_ready"))
			.Optional(TEXT("nodes"), TEXT("array"), TEXT("Authoring shell only: nodes to create or select, each with client_id, node_class, optional params, tagged defaults, position, or placement {relative_to, side, gap?, offset?}. placement.relative_to accepts a client_id of this patch (including a later one), an existing node_id/node_guid, or the reserved entry/result/parent_call locator; placements resolve in dependency order and a cycle is refused. A node with neither position nor placement is placed from its planned links: an exec insertion between its neighbours, a pure source left of its consumer, otherwise beside its single neighbour. position and placement are mutually exclusive. node_class accepts a canonical class path or a family identifier. Supported families: CallFunction, VariableGet, VariableSet, Self, DynamicCast, ConstructObject, Event, PropertyAccess. A CallFunction with call_kind interface_message, like the K2Node_Message (Message) family with function_name and optional owner_class, creates a message node for an interface function. Required for an authoring request (migration absent) and absent or empty for a migration request. The result publishes node_positions for every planned identity and UNPLACED_NODE diagnostics for created nodes that could not be anchored."))
			.Optional(TEXT("layout"), TEXT("object"), TEXT("Authoring shell only: {make_room?: boolean}. With make_room=true, an auto-placed exec insertion that does not fit shifts the established downstream exec closure of its successor (and any established body that would overlap a shifted body) right by the needed width; the preview and apply results list the shifted nodes under layout.shifted_nodes. Default false: established nodes never move"))
			.Optional(TEXT("connections"), TEXT("array"), TEXT("Authoring shell only: edges between planned client ids or existing node GUIDs: from and to each carry client_id, node_guid, entry, result or parent_call, plus pin. entry is the implementation entry node; result is the single function result node and parent_call the single parent-call node (the engine inserts one between entry and result for a BlueprintCallable override) of a function implementation target; both are planned exactly as the apply builds the graph, are refused when the graph has none or several (address those by node_guid) and are reserved as client_id for such targets. An exec input keeps every existing link and accepts several sources, except the implementation parent-call terminal, which stays single-link (splice it by disconnecting its entry link first); a data input is exclusive and is refused as a competing connection when it already has a link or default. Required for an authoring request and absent or empty for a migration request."))
			.Optional(TEXT("disconnect"), TEXT("array"), TEXT("Authoring shell only: links to remove before any connection runs, each {from, to} with the same endpoint forms as connections (client_id, node_guid, entry, result or parent_call, plus pin); from is the output pin, to the input pin. Removing the default entry -> result link (or entry -> parent_call link of a BlueprintCallable override) of a new function implementation and connecting the entry to the first node can happen in one apply. A link that does not exist is refused at preview, except in an idempotent replay. Absent or empty for a migration request."))
			.Optional(TEXT("pin_updates"), TEXT("array"), TEXT("Authoring shell only: existing input pin defaults to rewrite, each with node_guid, pin and a tagged default. Pin updates run after disconnects, so an input disconnected in the same patch can receive a default. Absent or empty for a migration request."))
			.Optional(TEXT("migration"), TEXT("object"), TEXT("Migration shell selector, one operation per request. replace_entry: {\"op\":\"replace_entry\",\"source\":{\"graph_ref\":{graph_guid,graph_kind?,subgraph_path?},\"entry_node_guid\":\"<guid>\"},\"pin_map\":[{\"entry\":\"input\"|\"output\",\"from_pin\":\"<stale pin>\",\"to_pin\":\"<replacement pin>\"}],\"remove_shadowing_member\":false}; it requires target.implementation. copy_subgraph / move_subgraph bound a same-asset transfer: {\"op\":\"copy_subgraph\"|\"move_subgraph\",\"source\":{\"graph_ref\":{graph_guid,graph_kind?,subgraph_path?},\"node_guids\":[\"<guid>\",...]},\"destination\":{\"graph_ref\":{...}},\"boundary\":[{\"from\":{\"node_guid\":\"<selected source node>\"},\"to\":{\"node_guid\":\"<existing destination node>\"}}]} with a pin per endpoint; every crossing edge of the selection needs exactly one boundary entry. prune_island removes the uniquely owned execution island of one entry: {\"op\":\"prune_island\",\"source\":{\"graph_ref\":{graph_guid,graph_kind?,subgraph_path?},\"entry_node_guid\":\"<event or function entry guid>\"},\"approved_node_guids\":[\"<guid>\",...]} where approved_node_guids is the caller's echo of the removable set the preview publishes (omit it to preview the partition, never send it empty); include_result_producers (strict boolean, default false) opts in to also removing pure data nodes, reroute knots included, whose only consumers are removed nodes or a retained function result node: the severed result pins keep their stored default and each severed link is a journaled boundary edge (a reroute knot whose links all stay inside the removed set is removed with the island without any opt-in); the preview also publishes shared, blocked and external_edges plus complete and scan counts, and the apply removes only links whose far endpoint is an approved deleted node. retire_entries: {\"op\":\"retire_entries\",\"source\":{\"graph_ref\":{\"graph_guid\":\"<ubergraph guid>\"},\"entry_node_guids\":[\"<event or disconnected setter root guid>\",...],\"additional_node_guids\":[\"<obsolete non-entry guid>\",...]?},\"approved_node_guids\":[\"<guid>\",...]}; source.additional_node_guids is optional and names only obsolete non-entry nodes of the same ubergraph whose class-specific removal is proven: each GUID must be unique, resolve in the named graph, differ from the entry GUIDs, lie inside the selected entries' ownership island and pass class admission (a compiler-irrelevant reroute knot, a macro instance referencing a graph it does not own, a latent call, or a delegate create/add/call node - every other class is refused with its class reason, and a bound subgraph, an unproved class or a retained consumer keeps its refusal). The preview publishes additional_guids canonically plus additional_nodes with each node's exact class and admitting proof, and the apply must echo the exact removable set; selected roots must satisfy one of five guarded class/shape contracts: an inherited unbound override event, a native-owned Widget lifecycle override, a component-bound delegate event and an unreferenced custom event, or an exact UK2Node_VariableSet with unlinked execution inputs, a linked execution output and no subgraph. The preview publishes selected_entries with each entry's class and class-specific identity (component/delegate/binding function, custom function, member) plus requires_compile, and the apply must echo the exact removable set. The retirement inventory publishes selected_entries, additional_nodes, removable, shared, blocked_nodes and external_edges whole, so complete means both that the ownership scan finished and that nothing was dropped from that review; an inventory the bridge response budget could not carry is refused with LIMIT_EXCEEDED and complete=false before approval instead of publishing a trimmed list under complete=true, and only the explicitly non-critical preexisting_diagnostics stays bounded, carrying its own truncation flag. replace_call_output repairs one call node's in-use orphaned output: migration.source carries graph_ref, call_node_guid, stale_pin and replacement_pin, and migration.edges is the caller's exact echo of the consumer set the preview publishes (omit it to preview the discovered set, never send it empty; each entry is a far_node_guid and far_pin pair). A consumer input may be linked only to the stale orphan output, and a conversion or promotion response is refused. retire_entries source.orphan_component_node_guids optionally names a complete closed disconnected component inventory: every identity must be unique in the same graph, have exact proven class/function semantics, and pass a complete reciprocal all-pin scan with no execution/data/delegate boundary. No traversal adds members. The preview publishes orphan_component_guids and orphan_component_nodes with exact proofs; the final removable set, not requested GUIDs, determines whether a same-asset generated-function caller is removed. Other-graph, retained, blocked and external callers still refuse. Retirement, replace_call_output and prune_island are the only migrations permitted when the target Blueprint is compile-invalid; prune_island still retains its entry terminator there. Every shell refuses a non-empty nodes/connections/disconnect/pin_updates array; the transfer, prune, retirement, call-output, interface and retarget shells refuse 'target'. replace_interface: {\"op\":\"replace_interface\",\"old_interface\":\"<BPI asset path or class path>\",\"new_interface\":\"<interface class path>\",\"function_map\":[{\"from\":\"<old function>\",\"to\":\"<new function, default = from>\",\"pin_map\":[{\"entry\":\"input\"|\"output\",\"from_pin\":\"<stale pin>\",\"to_pin\":\"<replacement pin>\"}]}]}; every implemented old function is mapped (an unimplemented stub may be left out and is dropped), every to is a function of the new interface of the same style, and pin_map covers every pin like replace_entry. pin_map must cover every mappable pin of both replacement terminators, exec pins included: the entry's then (entry output, from_pin then, to_pin then) and the result's execute (entry input, from_pin execute, to_pin execute); a result value maps with entry \"input\", from_pin the old result parameter and to_pin \"ReturnValue\", so a one-value function needs three entries. The preview publishes functions, dropped_stubs, new_stubs, in_asset_callers and derived_overrides plus the validation_hash; the apply adopts the old graphs so body node GUIDs are unchanged. retarget_calls: {\"op\":\"retarget_calls\",\"from\":{\"owner\":\"<old owner: BPI asset path or class path>\",\"function\":\"<old function>\"},\"to\":{\"owner\":\"<new owner class path>\",\"function\":\"<new function>\",\"mode\":\"message\"|\"call\"},\"pin_map\":[{\"from_pin\":\"<old pin>\",\"to_pin\":\"<new pin>\"}],\"sites\":[<the exact echo of the preview sites>]}; one asset per call, matched by resolved owner and never by name: message nodes, typed calls and casts to the old owner in every graph. mode defaults to message when to.owner is an interface and call otherwise; it only changes message sites (a message becomes a direct typed call when mode is call, and its target pin must connect directly or the site is blocked: target_incompatible). Omit sites to preview: the preview publishes sites[] (graph_guid, subgraph_path, node_guid, node_class_path, kind message|typed_call|interface_cast, per-pin name/direction/signature/maps_to/links, blocked, replacement_guid), awaiting_approval, blocked_count and the validation_hash; the apply needs sites exactly as published (a missing, extra or re-linked site, a stale validation_hash or a blocked site refuses before anything mutates). Links are re-made through the schema and never with BREAK_OTHERS; a split struct pin is retargeted when the replacement pin has the same type (the replacement is split, the members are published as pins with a parent and mapped by member name, and every member link is verified), otherwise the site is blocked: split_pin; target must be absent."))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Strict JSON boolean (numeric or string values are refused, never coerced). Preview only, and never mutates, compiles or saves (default: true); an apply needs the expected_validation_hash returned by a preview"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Strict JSON boolean (never coerced). Compile the target once after a reversible apply (default: true)"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Strict JSON boolean (never coerced). Persist the target package after verified readback (default: false); requires compile=true and a clean starting package"))
			.Optional(TEXT("allow_noop"), TEXT("boolean"), TEXT("Strict JSON boolean (never coerced). Permit an explicit change-free patch instead of refusing it (default: false)"))
			.Optional(TEXT("expected_validation_hash"), TEXT("string"), TEXT("validation_hash returned by a preview; required when dry_run is false")),
	};
}
