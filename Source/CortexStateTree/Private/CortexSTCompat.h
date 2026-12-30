#pragma once

#include "Misc/EngineVersionComparison.h"
#include "GameplayTagContainer.h"
#include "StateTree.h"
#include "StateTreeCompilerLog.h"
#include "StateTreeState.h"
#include "UObject/UnrealType.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
// The node-binding authoring surface (task completion bindings, binding path display names, FStateTreeEditorNode::SetNodeName and
// ReallocInstanceData, the five-argument FPropertyBindingPath::ResolveIndirectionsWithValue) first exists in UE 5.8: UE 5.7 has
// PropertyBindingUtils but none of these (verified against the 5.7 StateTreeEditorNode.h and PropertyBindingPath.h). Below 5.8 the
// binding-aware commands report NOT_AVAILABLE and every API in this block compiles to its refusal. Gate by this macro, never inline.
#if UE_VERSION_OLDER_THAN(5, 8, 0)
#define CORTEXST_HAS_NODE_BINDINGS 0
#else
#define CORTEXST_HAS_NODE_BINDINGS 1
#endif

#if CORTEXST_HAS_NODE_BINDINGS
#include "PropertyBindingPath.h"
#include "StateTreePropertyBindings.h"
#endif
#if UE_VERSION_OLDER_THAN(5, 5, 0)
#include "IMessageLogListing.h"
#include "Logging/TokenizedMessage.h"
#include "MessageLogModule.h"
#include "Modules/ModuleManager.h"
#include "Serialization/ArchiveObjectCrc32.h"
#include "StateTreeCompiler.h"
#include "UObject/UnrealType.h"
#else
// This header pulls in StateTreeViewModel.h, which on UE 5.9 warns (C4996) on its own experimental
// declarations. It is the module's only include of it, so the suppression stays here.
#ifndef PRAGMA_DISABLE_EXPERIMENTAL_WARNINGS
#define PRAGMA_DISABLE_EXPERIMENTAL_WARNINGS
#define PRAGMA_ENABLE_EXPERIMENTAL_WARNINGS
#endif
PRAGMA_DISABLE_EXPERIMENTAL_WARNINGS
#include "StateTreeEditingSubsystem.h"
PRAGMA_ENABLE_EXPERIMENTAL_WARNINGS
#endif

// UE 5.4 compatibility shims for StateTree editor APIs introduced in 5.5+:
// UStateTreeState::GetPath/Tag/RequiredEventToEnter and
// FStateTreeTransition::RequiredEvent (5.4 exposes EventTag instead).
namespace CortexSTCompat
{
inline FString GetStatePath(const UStateTreeState* State)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	// UStateTreeState::GetPath() does not exist in 5.4 — rebuild "Root/Child/Leaf"
	// from the parent chain.
	TArray<FString> Segments;
	for (const UStateTreeState* Current = State; Current != nullptr; Current = Current->Parent)
	{
		Segments.Insert(Current->Name.ToString(), 0);
	}
	return FString::Join(Segments, TEXT("/"));
#else
	return State != nullptr ? State->GetPath() : FString();
#endif
}

inline FGameplayTag GetStateTag(const UStateTreeState* State)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	return FGameplayTag();
#else
	return State != nullptr ? State->Tag : FGameplayTag();
#endif
}

// Returns false when the engine has no per-state gameplay tag (UE 5.4) so the
// caller can surface an explicit unsupported-field error instead of silently
// dropping the value.
inline bool SetStateTag(UStateTreeState& State, const FGameplayTag& Tag)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	return false;
#else
	State.Tag = Tag;
	return true;
#endif
}

inline bool SetStateRequiredEventToEnter(UStateTreeState& State, const FGameplayTag& Tag)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	return false;
#else
	State.RequiredEventToEnter.Tag = Tag;
	State.bHasRequiredEventToEnter = State.RequiredEventToEnter.IsValid();
	return true;
#endif
}

inline FGameplayTag GetTransitionEventTag(const FStateTreeTransition& Transition)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	return Transition.EventTag;
#else
	return Transition.RequiredEvent.Tag;
#endif
}

inline void SetTransitionEventTag(FStateTreeTransition& Transition, const FGameplayTag& EventTag)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	Transition.EventTag = EventTag;
#else
	Transition.RequiredEvent.Tag = EventTag;
#endif
}

#if UE_VERSION_OLDER_THAN(5, 5, 0)
namespace Private
{
// Mirrors the engine's private FStateTreeObjectCRC32 (StateTreeObjectHash.h):
// identical skip rules so LastCompiledEditorDataHash matches what the editor
// itself would compute for the same data.
class FCortexStateTreeObjectCRC32 : public FArchiveObjectCrc32
{
public:
	virtual bool ShouldSkipProperty(const FProperty* InProperty) const override
	{
		if (InProperty == nullptr)
		{
			return false;
		}
		static const FName ExcludeFromHashName(TEXT("ExcludeFromHash"));
		return FArchiveObjectCrc32::ShouldSkipProperty(InProperty)
			|| InProperty->HasAllPropertyFlags(CPF_Transient)
			|| InProperty->HasMetaData(ExcludeFromHashName);
	}
};
}
#endif

// UStateTreeEditingSubsystem arrived in 5.5. On 5.4, compile through the
// public FStateTreeCompiler and maintain LastCompiledEditorDataHash manually,
// the same sequence FStateTreeEditor::Compile uses.
inline bool CompileStateTree(UStateTree* StateTree, FStateTreeCompilerLog& Log)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	if (StateTree == nullptr)
	{
		return false;
	}
	uint32 EditorDataHash = 0;
	if (StateTree->EditorData != nullptr)
	{
		Private::FCortexStateTreeObjectCRC32 Archive;
		EditorDataHash = Archive.Crc32(StateTree->EditorData, 0);
	}
	FStateTreeCompiler Compiler(Log);
	const bool bCompiled = Compiler.Compile(*StateTree);
	StateTree->LastCompiledEditorDataHash = bCompiled ? EditorDataHash : 0;
	return bCompiled;
#else
	return UStateTreeEditingSubsystem::CompileStateTree(StateTree, Log);
#endif
}

// FStateTreeCompilerLog::ToTokenizedMessages() arrived in 5.5. On 5.4 the
// message list is protected; route it through a transient MessageLog listing.
inline TArray<TSharedRef<FTokenizedMessage>> GetCompilerLogTokenizedMessages(const FStateTreeCompilerLog& Log)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	FMessageLogModule& MessageLogModule = FModuleManager::LoadModuleChecked<FMessageLogModule>("MessageLog");
	static const FName ListingName(TEXT("CortexStateTreeCompilerLog"));
	const TSharedRef<IMessageLogListing> Listing = MessageLogModule.IsRegisteredLogListing(ListingName)
		? MessageLogModule.GetLogListing(ListingName)
		: MessageLogModule.CreateLogListing(ListingName);
	Listing->ClearMessages();
	Log.AppendToLog(&Listing.Get());
	return Listing->GetFilteredMessages();
#else
	return Log.ToTokenizedMessages();
#endif
}

inline void ValidateStateTree(UStateTree* StateTree)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	// No public 5.4 equivalent of UStateTreeEditingSubsystem::ValidateStateTree;
	// the validation payload is built independently by the op, so this is a
	// no-op on 5.4.
	(void)StateTree;
#else
	UStateTreeEditingSubsystem::ValidateStateTree(StateTree);
#endif
}

// 5.4 only has AddTransition(Trigger, EventTag, Type, State); the 3-arg
// overload without the event tag arrived in 5.5.
inline FStateTreeTransition& AddTransition(
	UStateTreeState& State,
	const EStateTreeTransitionTrigger Trigger,
	const EStateTreeTransitionType Type,
	const UStateTreeState* TargetState,
	const FGameplayTag& EventTag = FGameplayTag())
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	return State.AddTransition(Trigger, EventTag, Type, TargetState);
#else
	FStateTreeTransition& Transition = State.AddTransition(Trigger, Type, TargetState);
	Transition.RequiredEvent.Tag = EventTag;
	return Transition;
#endif
}

// ---------------------------------------------------------------------------------------------------------------------
// Node-binding shims. Binding-aware StateTree code needs the node-binding surface gated by CORTEXST_HAS_NODE_BINDINGS (UE 5.8)
// (FPropertyBindingPath, FStateTreePropertyPathBinding::IsOutputBinding, FStateTreeEditorNode::GetNodeID/ReallocInstanceData).
// Older engines compile to the same API with bNodeBindingsAvailable == false; every caller refuses with NOT_AVAILABLE first.
// ---------------------------------------------------------------------------------------------------------------------
inline constexpr bool bNodeBindingsAvailable = CORTEXST_HAS_NODE_BINDINGS != 0;

struct FBindingSegmentInfo
{
	FName Name;
	FName DisplayName;
	int32 ArrayIndex = INDEX_NONE;
	/** Null for native types; refilled from the resolved owner type, never read from the transient stored GUID. */
	FGuid PropertyGuid;
	FString InstanceStructPath;
};

struct FBindingSideInfo
{
	FGuid StructID;
	TArray<FBindingSegmentInfo> Segments;
	FString Path;
	/** False when the struct the path is relative to is not part of the tree (such a target binding is removed by validation). */
	bool bStructFound = false;
	bool bResolved = false;
	FString ResolveError;
};

struct FBindingInfo
{
	int32 Index = INDEX_NONE;
	FBindingSideInfo Source;
	FBindingSideInfo Target;
	bool bOutput = false;
	bool bFunction = false;
	bool bCompletion = false;
	FString CompletionCondition;
	/** The two bindable IDs of the property function this binding owns (instance and node struct); its inputs are bindings targeting them. */
	FGuid FunctionNodeID;
	FGuid FunctionNodeDefinitionID;
};

enum class EBindingSide : uint8
{
	Source,
	Target,
};

/** What a bindable struct ID names in the editor data (GetBindableStructByID). */
struct FBindableStructInfo
{
	bool bFound = false;
	FName Name;
	FString StatePath;
	/** Engine enum name of the descriptor's data source: Task, Condition, Evaluator, GlobalTask, Consideration, Parameter, StateParameter, Context, PropertyFunction, Transition, TransitionEvent, StateEvent. */
	FString DataSource;
};

enum class EPropertyUsage : uint8
{
	Invalid,
	Input,
	Output,
	Context,
	Parameter,
};

/** Plain copy of everything the editor bindings store (restoring it replaces the collection, order included). */
struct FEditorBindingsJournal
{
#if CORTEXST_HAS_NODE_BINDINGS
	/** Copy of the stored binding array: restoring writes it back in place (the collection's own vtable lives in the editor module). */
	TArray<FStateTreePropertyPathBinding> Bindings;
#endif
	int32 Count = 0;
};

inline int32 GetEditorBindingCount(const UStateTreeEditorData& EditorData)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)EditorData;
	return 0;
#else
	return EditorData.EditorBindings.GetBindings().Num();
#endif
}

#if CORTEXST_HAS_NODE_BINDINGS
namespace Private
{
inline void FillBindingSide(const UStateTreeEditorData& EditorData, const FPropertyBindingPath& Path, FBindingSideInfo& Out)
{
	Out = FBindingSideInfo();
	Out.StructID = Path.GetStructID();
	// Property names, not Path.ToString(): ToString prefers the display names ("Result Out"), which are not what a caller passes back as a property name.
	for (const FPropertyBindingPathSegment& Segment : Path.GetSegments())
	{
		if (!Out.Path.IsEmpty())
		{
			Out.Path += TEXT('.');
		}
		Out.Path += Segment.GetName().ToString();
		if (Segment.GetArrayIndex() != INDEX_NONE)
		{
			Out.Path += FString::Printf(TEXT("[%d]"), Segment.GetArrayIndex());
		}
	}
	for (const FPropertyBindingPathSegment& Segment : Path.GetSegments())
	{
		FBindingSegmentInfo& Info = Out.Segments.AddDefaulted_GetRef();
		Info.Name = Segment.GetName();
		Info.DisplayName = Segment.GetDisplayName();
		Info.ArrayIndex = Segment.GetArrayIndex();
		Info.InstanceStructPath = Segment.GetInstanceStruct() != nullptr ? Segment.GetInstanceStruct()->GetPathName() : FString();
	}

	FPropertyBindingDataView View;
	if (!EditorData.GetBindingDataViewByID(Path.GetStructID(), View))
	{
		Out.ResolveError = TEXT("The struct the path is relative to is not part of this StateTree");
		return;
	}
	Out.bStructFound = true;
	if (Path.IsPathEmpty())
	{
		Out.bResolved = true;
		return;
	}

	// Non-mutating: ResolveIndirectionsWithValue is const and fills the GUID only into the indirections, which is the only place a
	// Blueprint-class segment learns its property GUID (PropertyBindingPath.cpp: "Update PropertyGuid").
	TArray<FPropertyBindingPathIndirection> Indirections;
	constexpr bool bHandleRedirects = true;
	constexpr bool bResetIndirectionsIfFailed = true;
	Out.bResolved = Path.ResolveIndirectionsWithValue(View, Indirections, &Out.ResolveError, bHandleRedirects, bResetIndirectionsIfFailed);
	if (Out.bResolved)
	{
		for (const FPropertyBindingPathIndirection& Indirection : Indirections)
		{
			const int32 SegmentIndex = Indirection.GetPathSegmentIndex();
			if (Out.Segments.IsValidIndex(SegmentIndex) && !Out.Segments[SegmentIndex].PropertyGuid.IsValid())
			{
				Out.Segments[SegmentIndex].PropertyGuid = Indirection.GetPropertyGuid();
			}
		}
	}
}

inline FString LexCompletionCondition(const UE::StateTree::ETaskCompletionCondition Condition)
{
	switch (Condition)
	{
	case UE::StateTree::ETaskCompletionCondition::Succeeds: return TEXT("Succeeds");
	case UE::StateTree::ETaskCompletionCondition::Fails: return TEXT("Fails");
	case UE::StateTree::ETaskCompletionCondition::Completes: return TEXT("Completes");
	default: return TEXT("Unknown");
	}
}

inline FString LexBindableStructSource(const EStateTreeBindableStructSource Source)
{
	switch (Source)
	{
	case EStateTreeBindableStructSource::Context: return TEXT("Context");
	case EStateTreeBindableStructSource::Parameter: return TEXT("Parameter");
	case EStateTreeBindableStructSource::Evaluator: return TEXT("Evaluator");
	case EStateTreeBindableStructSource::GlobalTask: return TEXT("GlobalTask");
	case EStateTreeBindableStructSource::StateParameter: return TEXT("StateParameter");
	case EStateTreeBindableStructSource::Task: return TEXT("Task");
	case EStateTreeBindableStructSource::Condition: return TEXT("Condition");
	case EStateTreeBindableStructSource::Consideration: return TEXT("Consideration");
	case EStateTreeBindableStructSource::TransitionEvent: return TEXT("TransitionEvent");
	case EStateTreeBindableStructSource::StateEvent: return TEXT("StateEvent");
	case EStateTreeBindableStructSource::PropertyFunction: return TEXT("PropertyFunction");
	case EStateTreeBindableStructSource::Transition: return TEXT("Transition");
	default: return TEXT("Unknown");
	}
}
}
#endif

#if CORTEXST_HAS_NODE_BINDINGS
/** A binding object (stored or planned) with both sides resolved against the editor data; Out.Index is left unset. */
inline void DescribeBinding(const UStateTreeEditorData& EditorData, const FStateTreePropertyPathBinding& Binding, FBindingInfo& Out)
{
	Out = FBindingInfo();
	Out.bOutput = Binding.IsOutputBinding();
	Out.bFunction = Binding.GetPropertyFunctionNode().IsValid();
	if (const FStateTreeEditorNode* FunctionNode = Binding.GetPropertyFunctionNode().GetPtr<const FStateTreeEditorNode>())
	{
		Out.FunctionNodeID = FunctionNode->ID;
		Out.FunctionNodeDefinitionID = FunctionNode->GetNodeID();
	}
	if (const TOptional<UE::StateTree::ETaskCompletionCondition> Completion = Binding.GetCompletionBinding(); Completion.IsSet())
	{
		Out.bCompletion = true;
		Out.CompletionCondition = Private::LexCompletionCondition(Completion.GetValue());
	}
	Private::FillBindingSide(EditorData, Binding.GetSourcePath(), Out.Source);
	Private::FillBindingSide(EditorData, Binding.GetTargetPath(), Out.Target);
}
#endif

/** One stored editor binding with both sides resolved (redirects handled) and its segment GUIDs. False when BindingIndex is out of range or the engine has no node-binding surface (before 5.8). */
inline bool ReadEditorBinding(const UStateTreeEditorData& EditorData, const int32 BindingIndex, FBindingInfo& Out)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)EditorData;
	(void)BindingIndex;
	(void)Out;
	return false;
#else
	const TConstArrayView<FStateTreePropertyPathBinding> Bindings = EditorData.EditorBindings.GetBindings();
	if (!Bindings.IsValidIndex(BindingIndex))
	{
		return false;
	}
	DescribeBinding(EditorData, Bindings[BindingIndex], Out);
	Out.Index = BindingIndex;
	return true;
#endif
}

inline FBindableStructInfo DescribeBindableStruct(const UStateTreeEditorData& EditorData, const FGuid& StructID)
{
	FBindableStructInfo Info;
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)EditorData;
	(void)StructID;
#else
	TInstancedStruct<FPropertyBindingBindableStructDescriptor> Descriptor;
	if (StructID.IsValid() && EditorData.GetBindableStructByID(StructID, Descriptor) && Descriptor.IsValid())
	{
		if (const FStateTreeBindableStructDesc* Desc = Descriptor.GetPtr<FStateTreeBindableStructDesc>())
		{
			Info.bFound = true;
			Info.Name = Desc->Name;
			Info.StatePath = Desc->StatePath;
			Info.DataSource = Private::LexBindableStructSource(Desc->DataSource);
		}
	}
#endif
	return Info;
}

/** IDs of the structs a binding targeting TargetStructID may read from (the set the compiler checks, StateTreeCompiler.cpp:2887-2895). */
inline TSet<FGuid> GetAccessibleStructIds(const UStateTreeEditorData& EditorData, const FGuid& TargetStructID)
{
	TSet<FGuid> Ids;
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)EditorData;
	(void)TargetStructID;
#else
	TArray<TInstancedStruct<FPropertyBindingBindableStructDescriptor>> Descriptors;
	EditorData.GetBindableStructs(TargetStructID, Descriptors);
	for (const TInstancedStruct<FPropertyBindingBindableStructDescriptor>& Descriptor : Descriptors)
	{
		Ids.Add(Descriptor.Get().ID);
	}
#endif
	return Ids;
}

/** The schema context struct an unbound Context property would be bound to by the compiler (StateTreeCompiler.cpp:3162-3173). */
inline FBindableStructInfo FindContextStructFor(const UStateTreeEditorData& EditorData, const FProperty* Property, FGuid& OutStructID)
{
	FBindableStructInfo Info;
	OutStructID.Invalidate();
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)EditorData;
	(void)Property;
#else
	const UStruct* ContextObjectType = nullptr;
	if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
	{
		ContextObjectType = StructProperty->Struct;
	}
	else if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
	{
		ContextObjectType = ObjectProperty->PropertyClass;
	}
	if (ContextObjectType != nullptr)
	{
		const FStateTreeBindableStructDesc Desc = EditorData.FindContextData(ContextObjectType, Property->GetName());
		if (Desc.IsValid())
		{
			Info.bFound = true;
			Info.Name = Desc.Name;
			Info.StatePath = Desc.StatePath;
			Info.DataSource = Private::LexBindableStructSource(Desc.DataSource);
			OutStructID = Desc.ID;
		}
	}
#endif
	return Info;
}

inline EPropertyUsage GetPropertyUsage(const FProperty* Property)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)Property;
	return EPropertyUsage::Invalid;
#else
	switch (UE::StateTree::GetUsageFromMetaData(Property))
	{
	case EStateTreePropertyUsage::Input: return EPropertyUsage::Input;
	case EStateTreePropertyUsage::Output: return EPropertyUsage::Output;
	case EStateTreePropertyUsage::Context: return EPropertyUsage::Context;
	case EStateTreePropertyUsage::Parameter: return EPropertyUsage::Parameter;
	default: return EPropertyUsage::Invalid;
	}
#endif
}

/** Does the stored path (one side of one binding) still resolve when its first segment is renamed and the owner is a different type? Nested segments are never rewritten. */
inline bool ResolveRenamedBindingPath(const UStateTreeEditorData& EditorData, const int32 BindingIndex, const EBindingSide Side, const FName NewFirstSegment, const UStruct* NewBase, FString& OutError)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)EditorData;
	(void)BindingIndex;
	(void)Side;
	(void)NewFirstSegment;
	(void)NewBase;
	OutError = TEXT("Binding paths cannot be inspected before UE 5.8");
	return false;
#else
	const TConstArrayView<FStateTreePropertyPathBinding> Bindings = EditorData.EditorBindings.GetBindings();
	if (!Bindings.IsValidIndex(BindingIndex) || NewBase == nullptr)
	{
		OutError = TEXT("Binding or owner type is not available");
		return false;
	}
	FPropertyBindingPath Copy = Side == EBindingSide::Target ? Bindings[BindingIndex].GetTargetPath() : Bindings[BindingIndex].GetSourcePath();
	TArrayView<FPropertyBindingPathSegment> Segments = Copy.GetMutableSegments();
	if (Segments.IsEmpty())
	{
		return true;
	}
	Segments[0].SetName(NewFirstSegment);
	Segments[0].SetDisplayName(NewFirstSegment);
	Segments[0].SetPropertyGuid(FGuid());
	TArray<FPropertyBindingPathIndirection> Indirections;
	return Copy.ResolveIndirections(NewBase, Indirections, &OutError, /*bHandleRedirects=*/false, /*bResetIndirectionsIfFailed=*/true);
#endif
}

/** Rewrites the first segment of one side of one stored binding: name, display name (path resolution falls back to it, PropertyBindingPath.cpp:386-392) and the stale property GUID. */
inline bool RemapBindingSegments(UStateTreeEditorData& EditorData, const int32 BindingIndex, const EBindingSide Side, const FName NewFirstSegment)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)EditorData;
	(void)BindingIndex;
	(void)Side;
	(void)NewFirstSegment;
	return false;
#else
	const TArrayView<FStateTreePropertyPathBinding> Bindings = EditorData.EditorBindings.GetMutableBindings();
	if (!Bindings.IsValidIndex(BindingIndex))
	{
		return false;
	}
	FPropertyBindingPath& Path = Side == EBindingSide::Target ? Bindings[BindingIndex].GetMutableTargetPath() : Bindings[BindingIndex].GetMutableSourcePath();
	const TArrayView<FPropertyBindingPathSegment> Segments = Path.GetMutableSegments();
	if (Segments.IsEmpty())
	{
		return false;
	}
	Segments[0].SetName(NewFirstSegment);
	Segments[0].SetDisplayName(NewFirstSegment);
	Segments[0].SetPropertyGuid(FGuid());
	return true;
#endif
}

inline void CaptureEditorBindings(const UStateTreeEditorData& EditorData, FEditorBindingsJournal& OutJournal)
{
	OutJournal.Count = GetEditorBindingCount(EditorData);
#if CORTEXST_HAS_NODE_BINDINGS
	OutJournal.Bindings = TArray<FStateTreePropertyPathBinding>(EditorData.EditorBindings.GetBindings());
#endif
}

/** Writes the journaled binding array back in place; false when the count changed (a binding was added or dropped) so nothing is restored blindly. */
inline bool RestoreEditorBindings(UStateTreeEditorData& EditorData, const FEditorBindingsJournal& Journal)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)EditorData;
	(void)Journal;
	return false;
#else
	TArrayView<FStateTreePropertyPathBinding> Mutable = EditorData.EditorBindings.GetMutableBindings();
	if (Mutable.Num() == Journal.Bindings.Num())
	{
		for (int32 Index = 0; Index < Mutable.Num(); ++Index)
		{
			Mutable[Index] = Journal.Bindings[Index];
		}
		return true;
	}

	// The compiler's RemoveInvalidBindings() can delete entries while the tree is mutated, so a same-size write is not a restore.
	// Rebuild the collection's stored array in place through its reflected member: the collection's add/remove paths are virtual
	// overrides that this module cannot link against (they are not exported).
	FArrayProperty* ArrayProperty = FindFProperty<FArrayProperty>(
		FStateTreeEditorPropertyBindings::StaticStruct(), TEXT("PropertyBindings"));
	if (ArrayProperty == nullptr || ArrayProperty->Inner == nullptr)
	{
		return false;
	}
	FScriptArrayHelper Helper(ArrayProperty, ArrayProperty->ContainerPtrToValuePtr<void>(&EditorData.EditorBindings));
	Helper.EmptyValues();
	for (const FStateTreePropertyPathBinding& Binding : Journal.Bindings)
	{
		const int32 Index = Helper.AddValue();
		ArrayProperty->Inner->CopyCompleteValue(Helper.GetRawPtr(Index), &Binding);
	}
	return true;
#endif
}

/** Deletes the stored bindings at these indices, keeping the order of the rest. */
inline bool RemoveEditorBindings(UStateTreeEditorData& EditorData, const TSet<int32>& Indices)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)EditorData;
	(void)Indices;
	return false;
#else
	FEditorBindingsJournal Kept;
	const TConstArrayView<FStateTreePropertyPathBinding> Bindings = EditorData.EditorBindings.GetBindings();
	for (int32 Index = 0; Index < Bindings.Num(); ++Index)
	{
		if (!Indices.Contains(Index))
		{
			Kept.Bindings.Add(Bindings[Index]);
		}
	}
	return RestoreEditorBindings(EditorData, Kept);
#endif
}

/** How many stored bindings the next compile's validation pass would delete (measured with that pass, then restored). */
inline int32 CountBindingsValidationWouldDrop(UStateTreeEditorData& EditorData)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)EditorData;
	return 0;
#else
	FEditorBindingsJournal Journal;
	CaptureEditorBindings(EditorData, Journal);
	EditorData.RemoveInvalidBindings();
	const int32 Dropped = Journal.Count - GetEditorBindingCount(EditorData);
	if (Dropped != 0)
	{
		RestoreEditorBindings(EditorData, Journal);
	}
	return Dropped;
#endif
}

/** Flags the compiled data as stale so PIE and cook recompile it (the engine's node adders do this through OnNodeAdded). */
inline void MarkStateTreeModified(UStateTree* StateTree)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)StateTree;
#else
	UStateTreeEditingSubsystem::MarkAsModified(StateTree);
#endif
}

/** The name an editor node reports; SetNodeName exists from 5.8 (the older-engine branch never reaches apply). */
inline bool SetEditorNodeName(FStateTreeEditorNode& Node, const FName NewName)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)Node;
	(void)NewName;
	return false;
#else
	Node.SetNodeName(NewName);
	return true;
#endif
}

/** The execution-runtime data members (type and stored object) of a live editor node and its copy; the members exist from 5.7, older engines have nothing to compare. */
inline bool EditorNodeRuntimeDataMatches(const FStateTreeEditorNode& Live, const FStateTreeEditorNode& Copy)
{
#if UE_VERSION_OLDER_THAN(5, 7, 0)
	(void)Live;
	(void)Copy;
	return true;
#else
	return Live.ExecutionRuntimeData.GetScriptStruct() == Copy.ExecutionRuntimeData.GetScriptStruct()
		&& Live.ExecutionRuntimeDataObject == Copy.ExecutionRuntimeDataObject;
#endif
}

/**
 * Recursive editor-content hash of the authoring data (states, nodes, instance values, bindings). The object fingerprint
 * (package name, dirty flag, depth-1 properties) does not change for a state rename, a task value or a binding edit, so every
 * StateTree reader and mutator needs this to detect content that changed while the asset was already dirty. Calculated by the
 * engine's own canonical helper (StateTreeEditingSubsystem.h:63; implementation StateTreeEditingSubsystem.cpp:386-396).
 */
inline uint32 GetEditorContentHash(const UStateTree* StateTree)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	(void)StateTree;
	return 0;
#else
	return StateTree != nullptr ? UStateTreeEditingSubsystem::CalculateStateTreeHash(StateTree) : 0;
#endif
}

/** The stable property GUID of a named member, or an invalid GUID when unavailable: UStruct::FindPropertyGuidFromName is protected through UE 5.7 (Class.h:970-979 in 5.7, :997 in 5.8 public). Informational in the plan only. */
inline FGuid FindStructPropertyGuid(const UStruct* Struct, const FName PropertyName)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)Struct;
	(void)PropertyName;
	return FGuid();
#else
	return Struct != nullptr && Struct->ArePropertyGuidsAvailable() ? Struct->FindPropertyGuidFromName(PropertyName) : FGuid();
#endif
}

inline FGuid GetNodeDefinitionId(const FStateTreeEditorNode& Node)
{
#if UE_VERSION_OLDER_THAN(5, 7, 0)
	(void)Node;
	return FGuid();
#else
	return Node.GetNodeID();
#endif
}

/** Node.Node.InitializeAs on the FInstancedStruct member: unlike FStateTreeEditorNode::InitializeAs it keeps the editor node ID, which the bindings are keyed by. */
inline void InitializeNodeAs(FStateTreeEditorNode& Node, const UScriptStruct* NewNodeStruct)
{
	Node.Node.InitializeAs(NewNodeStruct);
}

/** Resets and reallocates the instance and execution runtime data for the current node type, preserving ID, indent and operand (StateTreeEditorNode.cpp:33-41). */
inline void ReallocInstanceDataKeepingId(FStateTreeEditorNode& Node, UObject* Outer)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	(void)Node;
	(void)Outer;
#else
	if (Outer != nullptr)
	{
		Node.ReallocInstanceData(Outer);
	}
#endif
}

/** Utility considerations arrived with 5.5. */
inline bool AllowsConsiderations(const UStateTreeSchema& Schema)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	(void)Schema;
	return false;
#else
	return Schema.AllowUtilityConsiderations();
#endif
}

/** Re-instances the instanced subobjects a node struct holds, nested instanced structs included, under NewOuter. */
inline void InstantiateNodeSubobjects(UObject* NewOuter, const UScriptStruct* Struct, void* Memory)
{
	if (Struct == nullptr || Memory == nullptr)
	{
		return;
	}
	for (TPropertyValueIterator<FProperty> It(Struct, Memory); It; ++It)
	{
		if (const FObjectProperty* ObjectProperty = CastField<FObjectProperty>(It->Key))
		{
			if (ObjectProperty->HasAnyPropertyFlags(CPF_InstancedReference | CPF_PersistentInstance))
			{
				if (UObject* Object = ObjectProperty->GetObjectPropertyValue(It->Value))
				{
					ObjectProperty->SetObjectPropertyValue(const_cast<void*>(It->Value), DuplicateObject<UObject>(Object, NewOuter));
				}
			}
		}
		else if (const FStructProperty* StructProperty = CastField<FStructProperty>(It->Key))
		{
			if (StructProperty->Struct == TBaseStructure<FInstancedStruct>::Get())
			{
				FInstancedStruct& Inner = *static_cast<FInstancedStruct*>(const_cast<void*>(It->Value));
				InstantiateNodeSubobjects(NewOuter, Inner.GetScriptStruct(), Inner.GetMutableMemory());
			}
		}
	}
}

/**
 * Gives a node copy that changes owner its own objects under the new owner (the engine's deep copy,
 * StateTreeEditorNodeUtils.cpp ConditionalUpdateNodeInstanceData). The originals are left untouched for undo and rollback.
 */
inline void DuplicateNodeObjects(FStateTreeEditorNode& Node, UObject* NewOuter)
{
	InstantiateNodeSubobjects(NewOuter, Node.Node.GetScriptStruct(), Node.Node.GetMutableMemory());
	if (Node.InstanceObject != nullptr)
	{
		Node.InstanceObject = DuplicateObject<UObject>(Node.InstanceObject, NewOuter);
	}
	else
	{
		InstantiateNodeSubobjects(NewOuter, Node.Instance.GetScriptStruct(), Node.Instance.GetMutableMemory());
	}
#if !UE_VERSION_OLDER_THAN(5, 7, 0)
	if (Node.ExecutionRuntimeDataObject != nullptr)
	{
		Node.ExecutionRuntimeDataObject = DuplicateObject<UObject>(Node.ExecutionRuntimeDataObject, NewOuter);
	}
	else
	{
		InstantiateNodeSubobjects(NewOuter, Node.ExecutionRuntimeData.GetScriptStruct(), Node.ExecutionRuntimeData.GetMutableMemory());
	}
#endif
}

/** UStateTreeState::Considerations does not exist in 5.4. */
inline TArray<FStateTreeEditorNode>* GetConsiderations(UStateTreeState& State)
{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	(void)State;
	return nullptr;
#else
	return &State.Considerations;
#endif
}
}
