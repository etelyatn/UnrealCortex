#include "Operations/CortexGraphOverrideEvents.h"

#include "AssetRegistry/IAssetRegistry.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CallParentFunction.h"
#include "K2Node_Event.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/TopLevelAssetPath.h"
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
	 * True when the pin linked into a call's self pin carries the target class or a subclass. The Blueprint editor
	 * names the declaring class in an external function reference, and a Blueprint below the declaring class gets a
	 * self-context reference, so the linked pin type is what distinguishes the dispatch shapes. A Self node carries
	 * PSC_Self rather than a class object; its dispatch class is the owning Blueprint's own class.
	 */
	bool IsLinkedSelfPinDispatchedTo(const UK2Node_CallFunction* Call, const UBlueprint* Owner, const UClass* TargetClass)
	{
		if (TargetClass == nullptr)
		{
			return false;
		}
		const UEdGraphSchema_K2* const Schema = GetDefault<UEdGraphSchema_K2>();
		const UEdGraphPin* const SelfPin = Schema != nullptr ? Schema->FindSelfPin(*Call, EGPD_Input) : nullptr;
		if (SelfPin == nullptr)
		{
			return false;
		}
		for (const UEdGraphPin* Linked : SelfPin->LinkedTo)
		{
			if (Linked == nullptr)
			{
				continue;
			}
			const UClass* LinkedClass = nullptr;
			if (Linked->PinType.PinSubCategory == UEdGraphSchema_K2::PSC_Self)
			{
				LinkedClass = Owner != nullptr
					? (Owner->GeneratedClass != nullptr ? Owner->GeneratedClass.Get() : Owner->SkeletonGeneratedClass.Get())
					: nullptr;
			}
			else
			{
				LinkedClass = Cast<UClass>(Linked->PinType.PinSubCategoryObject.Get());
			}
			LinkedClass = NormalizeOverrideEventClass(LinkedClass);
			if (LinkedClass != nullptr && (LinkedClass == TargetClass || LinkedClass->IsChildOf(TargetClass)))
			{
				return true;
			}
		}
		return false;
	}

	/**
	 * True when the call can dispatch to the removed Blueprint's class. A parent-function call invokes the owning
	 * Blueprint's direct parent class whatever class its reference names. Every other call dispatches through its own
	 * self or external scope; for an editor-made external call the reference names the declaring class, so the type
	 * linked into the self pin is the remaining evidence of the actual object class. The resolved copy of the reference
	 * supplies the matched name only, because following a redirect rewrites the copy's owner while the node's target
	 * pin still dispatches through its original scope.
	 */
	bool IsOverrideCallDispatchedToTarget(const UK2Node_CallFunction* Call, const UBlueprint* Owner, const UClass* TargetClass)
	{
		if (TargetClass == nullptr)
		{
			return false;
		}
		if (Call->IsA<UK2Node_CallParentFunction>())
		{
			const UClass* Scope = Owner != nullptr && Owner->ParentClass != nullptr
				? NormalizeOverrideEventClass(Owner->ParentClass.Get())
				: nullptr;
			return Scope != nullptr && (Scope == TargetClass || Scope->IsChildOf(TargetClass));
		}

		const UEdGraphSchema_K2* const Schema = GetDefault<UEdGraphSchema_K2>();
		const UEdGraphPin* const SelfPin = Schema != nullptr ? Schema->FindSelfPin(*Call, EGPD_Input) : nullptr;
		if (SelfPin != nullptr && SelfPin->LinkedTo.Num() > 0)
		{
			// A linked target pin runs the call on the linked object, whether the reference is self-context (the
			// owning Blueprint is a child of the declaring class) or external.
			return IsLinkedSelfPinDispatchedTo(Call, Owner, TargetClass);
		}

		const UClass* const Scope = ResolveOverrideCallScopeClass(Call->FunctionReference, Owner);
		return Scope != nullptr && (Scope == TargetClass || Scope->IsChildOf(TargetClass));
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
				if (!IsOverrideCallDispatchedToTarget(Call, Scanned, TargetClass))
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
	 * True when a candidate caller package can be inspected from memory alone: its package is resident and every
	 * asset the registry attributes to it is loaded. A resident package with an unloaded Blueprint is invisible to the
	 * loaded Blueprint scan, so it must not count as inspected.
	 */
	/** A package holding only redirectors cannot call the override; a redirector is never a Blueprint caller. */
	bool IsRedirectorOnlyPackage(const IAssetRegistry& AssetRegistry, const FName PackageName)
	{
		TArray<FAssetData> PackageAssets;
		AssetRegistry.GetAssetsByPackageName(PackageName, PackageAssets, /*bIncludeOnlyOnDiskAssets=*/true, /*bSkipARFilteredAssets=*/false);
		bool bHasRedirector = false;
		for (const FAssetData& Asset : PackageAssets)
		{
			if (!Asset.IsValid())
			{
				continue;
			}
			if (Asset.AssetClassPath != UObjectRedirector::StaticClass()->GetClassPathName())
			{
				return false;
			}
			bHasRedirector = true;
		}
		return bHasRedirector;
	}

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

	// A call dispatched to this Blueprint or a derived Blueprint can live in the class's own package or in a package
	// that references it. Asset-registry package dependencies are direct (a grandchild Blueprint imports its parent's
	// package, not this one), so the derived class set supplies the intermediate packages. Referencers of the
	// declaring engine or ancestor packages cannot be attributed to this Blueprint and are not counted. A candidate
	// that is not resident cannot be inspected without loading it, which a preview must not do; it is reported so the
	// caller list is never read as exhaustive when it is not.
	IAssetRegistry* const AssetRegistry = IAssetRegistry::Get();
	const bool bRegistryReady = AssetRegistry != nullptr && !AssetRegistry->IsLoadingAssets();
	const FName BlueprintPackage = Blueprint->GetOutermost()->GetFName();
	const UClass* const TargetClass = NormalizeOverrideEventClass(
		Blueprint->GeneratedClass != nullptr ? Blueprint->GeneratedClass.Get() : Blueprint->SkeletonGeneratedClass.Get());
	TSet<FName> CandidatePackages;
	if (bRegistryReady && TargetClass != nullptr)
	{
		TArray<FName> PackageSeeds;
		PackageSeeds.Add(BlueprintPackage);
		CandidatePackages.Add(BlueprintPackage);

		TSet<FTopLevelAssetPath> DerivedClassPaths;
		AssetRegistry->GetDerivedClassNames(TArray<FTopLevelAssetPath>{ TargetClass->GetClassPathName() },
			TSet<FTopLevelAssetPath>(), DerivedClassPaths);
		for (const FTopLevelAssetPath& DerivedClassPath : DerivedClassPaths)
		{
			const FName DerivedPackage = DerivedClassPath.GetPackageName();
			CandidatePackages.Add(DerivedPackage);
			PackageSeeds.AddUnique(DerivedPackage);
		}

		for (const FName& PackageSeed : PackageSeeds)
		{
			TArray<FName> Referencers;
			AssetRegistry->GetReferencers(PackageSeed, Referencers, UE::AssetRegistry::EDependencyCategory::Package);
			for (const FName& Referencer : Referencers)
			{
				if (!Referencer.IsNone() && !IsRedirectorOnlyPackage(*AssetRegistry, Referencer))
				{
					CandidatePackages.Add(Referencer);
				}
			}
		}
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
		// Only a real Blueprint event can be overridden: a plain BlueprintCallable function has no `_Implementation`, so
		// an event node that still references it overrides nothing and removing it falls back to nothing (issue 341).
		const bool bOverridable = bDeclarationResolved && Function->HasAnyFunctionFlags(FUNC_BlueprintEvent);
		bool bNativeDefault = bOverridable && bNativeDeclaration && Function->HasAnyFunctionFlags(FUNC_Native);
		if (bNativeDefault && Declaring->HasAnyClassFlags(CLASS_Interface))
		{
			// An interface's generated Execute_ calls `_Implementation` only on a native implementation: a Blueprint-only
			// implementation has none to fall back to, so the native ancestor has to implement the interface itself.
			const UClass* NativeAncestor = FindOverrideNativeAncestor(Blueprint);
			bNativeDefault = NativeAncestor != nullptr && NativeAncestor->ImplementsInterface(Declaring);
		}

		bool bCallersComplete = bRegistryReady && bDeclarationResolved && TargetClass != nullptr;
		TSet<FName> UnloadedReferencerSet;
		if (bCallersComplete)
		{
			for (const FName& CandidatePackage : CandidatePackages)
			{
				if (CandidatePackage != BlueprintPackage && !IsOverrideReferencerLoaded(*AssetRegistry, CandidatePackage, ReferencerLoadedCache))
				{
					UnloadedReferencerSet.Add(CandidatePackage);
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
		Entry->SetBoolField(TEXT("overridable"), bOverridable);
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
