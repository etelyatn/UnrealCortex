#include "Operations/CortexGraphOverrideEvents.h"

#include "AssetRegistry/IAssetRegistry.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "Engine/Blueprint.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CallParentFunction.h"
#include "K2Node_Event.h"
#include "UObject/UObjectIterator.h"

namespace
{
	struct FOverrideCallerSite
	{
		FString AssetPath;
		FString GraphName;
		FString NodeGuid;
		FString NodeId;
	};

	/** A skeleton or generated class of a Blueprint is compared through its generated class, so both spellings of one class agree. */
	const UClass* NormalizeOverrideEventClass(const UClass* Class)
	{
		if (Class == nullptr)
		{
			return nullptr;
		}
		const UBlueprint* GeneratedBy = Cast<UBlueprint>(Class->ClassGeneratedBy);
		return (GeneratedBy != nullptr && GeneratedBy->GeneratedClass != nullptr) ? GeneratedBy->GeneratedClass.Get() : Class;
	}

	/** The class a normal call reference dispatches through: its explicit target class, or the owning Blueprint's class for a self-context call. */
	const UClass* ResolveOverrideCallScopeClass(const FMemberReference& Reference, const UBlueprint* Owner)
	{
		if (Reference.IsSelfContext())
		{
			if (Owner == nullptr)
			{
				return nullptr;
			}
			return NormalizeOverrideEventClass(Owner->GeneratedClass != nullptr ? Owner->GeneratedClass.Get() : Owner->SkeletonGeneratedClass.Get());
		}
		return NormalizeOverrideEventClass(Reference.GetMemberParentClass());
	}

	/**
	 * The class whose instance receives the call. A parent-function call invokes the owning Blueprint's direct parent
	 * class whatever class its reference names, so a Call Parent in an unrelated Blueprint can never reach this
	 * Blueprint's override. Every other call dispatches through the node's own self or external scope: the resolved
	 * copy supplies the matched name only, because following a redirect rewrites the copy's owner while the node's
	 * target pin still dispatches through its original scope.
	 */
	const UClass* ResolveOverrideDispatchClass(const UK2Node_CallFunction* Call, const UBlueprint* Owner)
	{
		if (Call->IsA<UK2Node_CallParentFunction>())
		{
			return Owner != nullptr && Owner->ParentClass != nullptr ? NormalizeOverrideEventClass(Owner->ParentClass.Get()) : nullptr;
		}
		return ResolveOverrideCallScopeClass(Call->FunctionReference, Owner);
	}

	void CollectOverrideCallerSites(
		UBlueprint* Scanned,
		const FName FunctionName,
		const UClass* TargetClass,
		const TSet<const UEdGraphNode*>& Excluded,
		TArray<FOverrideCallerSite>& OutSites)
	{
		TArray<UEdGraph*> Graphs;
		Scanned->GetAllGraphs(Graphs);
		for (UEdGraph* Graph : Graphs)
		{
			if (Graph == nullptr)
			{
				continue;
			}
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				const UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(Node);
				if (Call == nullptr || Excluded.Contains(Node))
				{
					continue;
				}
				// The call's own reference is read-only: a copy is resolved, which follows redirects (an old name or owner)
				// exactly as the compiler would, so a call that still carries a redirected name is matched.
				FMemberReference ResolvedCall = Call->FunctionReference;
				UClass* const SelfScope = Scanned->GeneratedClass != nullptr ? Scanned->GeneratedClass.Get() : Scanned->SkeletonGeneratedClass.Get();
				ResolvedCall.ResolveMember<UFunction>(SelfScope);
				if (ResolvedCall.GetMemberName() != FunctionName)
				{
					continue;
				}
				const UClass* Scope = ResolveOverrideDispatchClass(Call, Scanned);
				if (Scope == nullptr || TargetClass == nullptr || (Scope != TargetClass && !Scope->IsChildOf(TargetClass)))
				{
					continue;
				}
				FOverrideCallerSite Site;
				Site.AssetPath = Scanned->GetPathName();
				Site.GraphName = Graph->GetName();
				Site.NodeGuid = Call->NodeGuid.ToString();
				Site.NodeId = Call->GetName();
				OutSites.Add(MoveTemp(Site));
			}
		}
	}

	/**
	 * True when a referencer package can be inspected from memory alone: its package is resident and every asset the
	 * registry attributes to it is loaded. A resident package with an unloaded Blueprint is invisible to the loaded
	 * Blueprint scan, so it must not count as inspected.
	 */
	bool IsOverrideReferencerLoaded(const IAssetRegistry& AssetRegistry, const FName PackageName, TMap<FName, bool>& Cache)
	{
		if (const bool* Known = Cache.Find(PackageName))
		{
			return *Known;
		}
		bool bLoaded = FindPackage(nullptr, *PackageName.ToString()) != nullptr;
		if (bLoaded)
		{
			TArray<FAssetData> PackageAssets;
			// On-disk records only: an in-memory secondary asset in the same package must not hide an unloaded Blueprint.
			AssetRegistry.GetAssetsByPackageName(PackageName, PackageAssets, /*bIncludeOnlyOnDiskAssets=*/true, /*bSkipARFilteredAssets=*/false);
			for (const FAssetData& Asset : PackageAssets)
			{
				if (Asset.IsValid() && FindObject<UObject>(nullptr, *Asset.GetSoftObjectPath().ToString()) == nullptr)
				{
					bLoaded = false;
					break;
				}
			}
		}
		Cache.Add(PackageName, bLoaded);
		return bLoaded;
	}

	/** The Blueprint's nearest native ancestor class (its parent chain up to the first native class). */
	const UClass* FindOverrideNativeAncestor(const UBlueprint* Blueprint)
	{
		const UClass* Ancestor = Blueprint->ParentClass;
		while (Ancestor != nullptr && !Ancestor->HasAnyClassFlags(CLASS_Native))
		{
			Ancestor = Ancestor->GetSuperClass();
		}
		return Ancestor;
	}
}

TArray<TSharedPtr<FJsonValue>> FCortexGraphOverrideEvents::Describe(UBlueprint* Blueprint, const TArray<UEdGraphNode*>& Removed)
{
	TArray<TSharedPtr<FJsonValue>> Result;
	TSet<const UEdGraphNode*> Excluded;
	TArray<UK2Node_Event*> Overrides;
	for (UEdGraphNode* Node : Removed)
	{
		Excluded.Add(Node);
		UK2Node_Event* Event = Cast<UK2Node_Event>(Node);
		if (Event != nullptr && Event->bOverrideFunction)
		{
			Overrides.Add(Event);
		}
	}
	if (Overrides.IsEmpty() || Blueprint == nullptr)
	{
		return Result;
	}

	// A call dispatched to this Blueprint must live in a package that references the Blueprint's package (the
	// Blueprint's own graphs are loaded by definition; subclass and owner packages reference its class). Referencers
	// of the declaring engine or ancestor packages cannot be attributed to this Blueprint and are not counted. A
	// referencer that is not resident cannot be inspected without loading it, which a preview must not do; it is
	// reported so the caller list is never read as exhaustive when it is not.
	IAssetRegistry* const AssetRegistry = IAssetRegistry::Get();
	const bool bRegistryReady = AssetRegistry != nullptr && !AssetRegistry->IsLoadingAssets();
	const FName BlueprintPackage = Blueprint->GetOutermost()->GetFName();
	TArray<FName> BlueprintReferencers;
	if (bRegistryReady)
	{
		AssetRegistry->GetReferencers(BlueprintPackage, BlueprintReferencers, UE::AssetRegistry::EDependencyCategory::Package);
	}
	TMap<FName, bool> ReferencerLoadedCache;

	for (UK2Node_Event* Event : Overrides)
	{
		// The signature is resolved on a copy: resolving the live reference follows redirects and rewrites the node, and a
		// preview must not change it. The resolved identity is the copy's.
		FMemberReference ResolvedReference = Event->EventReference;
		const UFunction* Function = ResolvedReference.ResolveMember<UFunction>(Event->GetBlueprintClassFromNode());
		FName FunctionName = ResolvedReference.GetMemberName();
		if (FunctionName.IsNone())
		{
			FunctionName = Event->CustomFunctionName;
		}
		const bool bDeclarationResolved = Function != nullptr && Function->GetOwnerClass() != nullptr;
		const UClass* Declaring = bDeclarationResolved ? Function->GetOwnerClass() : nullptr;
		const UClass* DeclaringNormalized = NormalizeOverrideEventClass(Declaring);
		const bool bNativeDeclaration = Declaring != nullptr && Declaring->HasAnyClassFlags(CLASS_Native);
		bool bNativeDefault = bNativeDeclaration && Function->HasAnyFunctionFlags(FUNC_Native);
		if (bNativeDefault && Declaring->HasAnyClassFlags(CLASS_Interface))
		{
			// An interface's generated Execute_ calls `_Implementation` only on a native implementation: a Blueprint-only
			// implementation has none to fall back to, so the native ancestor has to implement the interface itself.
			const UClass* NativeAncestor = FindOverrideNativeAncestor(Blueprint);
			bNativeDefault = NativeAncestor != nullptr && NativeAncestor->ImplementsInterface(Declaring);
		}

		const UClass* TargetClass = NormalizeOverrideEventClass(
			Blueprint->GeneratedClass != nullptr ? Blueprint->GeneratedClass.Get() : Blueprint->SkeletonGeneratedClass.Get());

		bool bCallersComplete = bRegistryReady && bDeclarationResolved && TargetClass != nullptr;
		TSet<FName> UnloadedReferencerSet;
		if (bCallersComplete)
		{
			for (const FName& Referencer : BlueprintReferencers)
			{
				if (!Referencer.IsNone() && Referencer != BlueprintPackage && !IsOverrideReferencerLoaded(*AssetRegistry, Referencer, ReferencerLoadedCache))
				{
					UnloadedReferencerSet.Add(Referencer);
				}
			}
			bCallersComplete = UnloadedReferencerSet.IsEmpty();
		}
		TArray<FName> UnloadedReferencerNames = UnloadedReferencerSet.Array();
		UnloadedReferencerNames.Sort([](const FName& Left, const FName& Right) { return Left.LexicalLess(Right); });
		constexpr int32 MaxReportedUnloadedReferencers = 50;
		TArray<TSharedPtr<FJsonValue>> UnloadedReferencers;
		for (int32 Index = 0; Index < UnloadedReferencerNames.Num() && Index < MaxReportedUnloadedReferencers; ++Index)
		{
			UnloadedReferencers.Add(MakeShared<FJsonValueString>(UnloadedReferencerNames[Index].ToString()));
		}

		TArray<FOverrideCallerSite> Sites;
		for (TObjectIterator<UBlueprint> It; bDeclarationResolved && TargetClass != nullptr && It; ++It)
		{
			UBlueprint* Scanned = *It;
			if (Scanned != nullptr && IsValid(Scanned) && !Scanned->HasAnyFlags(RF_ClassDefaultObject))
			{
				CollectOverrideCallerSites(Scanned, FunctionName, TargetClass, Excluded, Sites);
			}
		}
		Sites.Sort([](const FOverrideCallerSite& Left, const FOverrideCallerSite& Right)
		{
			if (Left.AssetPath != Right.AssetPath)
			{
				return Left.AssetPath < Right.AssetPath;
			}
			if (Left.GraphName != Right.GraphName)
			{
				return Left.GraphName < Right.GraphName;
			}
			return Left.NodeGuid < Right.NodeGuid;
		});

		TArray<TSharedPtr<FJsonValue>> CallerJson;
		for (const FOverrideCallerSite& Site : Sites)
		{
			TSharedRef<FJsonObject> Caller = MakeShared<FJsonObject>();
			Caller->SetStringField(TEXT("asset_path"), Site.AssetPath);
			Caller->SetStringField(TEXT("graph_name"), Site.GraphName);
			Caller->SetStringField(TEXT("node_guid"), Site.NodeGuid);
			Caller->SetStringField(TEXT("node_id"), Site.NodeId);
			CallerJson.Add(MakeShared<FJsonValueObject>(Caller));
		}

		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("node_id"), Event->GetName());
		Entry->SetStringField(TEXT("node_guid"), Event->NodeGuid.ToString());
		Entry->SetStringField(TEXT("function"), FunctionName.ToString());
		Entry->SetBoolField(TEXT("declaration_resolved"), bDeclarationResolved);
		Entry->SetStringField(TEXT("declared_in"), DeclaringNormalized != nullptr ? DeclaringNormalized->GetPathName() : FString());
		Entry->SetBoolField(TEXT("native_declaration"), bNativeDeclaration);
		Entry->SetBoolField(TEXT("has_native_default"), bNativeDefault);
		Entry->SetArrayField(TEXT("blueprint_callers"), CallerJson);
		Entry->SetBoolField(TEXT("blueprint_callers_complete"), bCallersComplete);
		Entry->SetNumberField(TEXT("unloaded_referencer_count"), UnloadedReferencerNames.Num());
		Entry->SetArrayField(TEXT("unloaded_referencers"), UnloadedReferencers);
		Entry->SetStringField(TEXT("native_callers"), TEXT("not_enumerable"));
		Result.Add(MakeShared<FJsonValueObject>(Entry));
	}
	return Result;
}
