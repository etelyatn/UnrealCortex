#include "Operations/CortexReflectOps.h"
#include "Operations/CortexReflectConfigScan.h"
#include "Operations/CortexReflectNodeRefs.h"
#include "HAL/FileManager.h"
#include "CortexReflectModule.h"
#include "CortexEngineCompat.h"

#include "UObject/UObjectIterator.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SCS_Node.h"
#include "GameFramework/Actor.h"
#include "Components/ActorComponent.h"
#include "Misc/PackageName.h"
#include "K2Node_Variable.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "K2Node_CallFunction.h"
#include "K2Node_BaseMCDelegate.h"
#include "K2Node_RemoveDelegate.h"
#include "K2Node_ClearDelegate.h"
#include "K2Node_CallDelegate.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Blueprint/BlueprintSupport.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/CoreRedirects.h"
#include "Modules/ModuleManager.h"
#include "K2Node_Message.h"
#include "Engine/LevelScriptBlueprint.h"
#include "Operations/CortexReflectInterfaceOps.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/App.h"
#include "Serialization/JsonSerializer.h"

namespace
{
/** True for a loaded package or a package file on disk; a made-up path is neither. */
bool ReflectAssetPackageExists(const FString& PackageName)
{
	return FindPackage(nullptr, *PackageName) != nullptr || FPackageName::DoesPackageExist(PackageName);
}

/** SKEL_ and REINST_ classes are transient compiler products, never user-facing Blueprint children. */
bool IsEditorInternalReflectClass(const UClass* Class)
{
	if (Class == nullptr)
	{
		return false;
	}
	const FString Name = Class->GetName();
	return Name.StartsWith(TEXT("SKEL_")) || Name.StartsWith(TEXT("REINST_"));
}

TMap<FString, ECortexModuleOrigin> BuildPluginModuleOrigins()
{
	TMap<FString, ECortexModuleOrigin> ModuleOrigins;

	const FString ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());

	for (const TSharedRef<IPlugin>& Plugin : IPluginManager::Get().GetDiscoveredPlugins())
	{
		ECortexModuleOrigin Origin = ECortexModuleOrigin::Engine;
		if (Plugin->GetLoadedFrom() == EPluginLoadedFrom::Project)
		{
			Origin = ECortexModuleOrigin::Project;
		}
		else
		{
			FString PluginBaseDir = FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir());
			FPaths::NormalizeFilename(PluginBaseDir);
			FString NormalizedProjectDir = ProjectDir;
			FPaths::NormalizeFilename(NormalizedProjectDir);

			if (PluginBaseDir.StartsWith(NormalizedProjectDir))
			{
				Origin = ECortexModuleOrigin::Project;
			}
		}

		for (const FModuleDescriptor& Module : Plugin->GetDescriptor().Modules)
		{
			ModuleOrigins.FindOrAdd(Module.Name.ToString()) = Origin;
		}
	}

	return ModuleOrigins;
}

const TMap<FString, ECortexModuleOrigin>& GetPluginModuleOrigins()
{
	static const TMap<FString, ECortexModuleOrigin> ModuleOrigins = BuildPluginModuleOrigins();
	return ModuleOrigins;
}

// True when the package's resolved filename lives under the project directory.
// Blueprint-generated classes have no module binary, so package-to-filename resolution is the
// only ownership signal available for them. Resolving the mount is required: `/Game` is the
// standard project mount, but project-owned content plugins mount elsewhere (and project tests
// mount arbitrary roots) while still storing their files inside the project directory.
bool IsPackageUnderProjectDir(const FString& PackageName)
{
	FString Filename;
	if (!FPackageName::TryConvertLongPackageNameToFilename(PackageName, Filename))
	{
		return false;
	}

	FString AssetDir = FPaths::ConvertRelativePathToFull(FPaths::GetPath(Filename));
	FPaths::NormalizeDirectoryName(AssetDir);

	FString ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	FPaths::NormalizeDirectoryName(ProjectDir);

	return FPaths::IsUnderDirectory(AssetDir, ProjectDir);
}

/**
 * An on-disk Blueprint derived from the queried root, keyed by its generated class path's parent.
 * The hierarchy walk itself only sees resident classes; this lets it list Blueprint children that
 * were never loaded, with the same identity fields as a loaded node.
 */
struct FCortexHierarchyRegistryRecord
{
	FString GeneratedClassPath;
	FString ParentClassPath;
	FString AssetPath;
	FString Name;
	FString PackageName;
	bool bProject = false;
};

struct FCortexHierarchyRegistryMaps
{
	TMap<FString, TArray<FCortexHierarchyRegistryRecord>> ChildrenByParent;
	TMap<FString, FString> ParentByClassPath;
	TMap<FString, bool> ProjectByClassPath;
	bool bAvailable = false;
};

/** Blueprint records derived from Root from the Asset Registry; unavailable while the registry is still scanning. */
FCortexHierarchyRegistryMaps BuildHierarchyRegistryMaps(UClass* Root)
{
	FCortexHierarchyRegistryMaps Maps;
	IAssetRegistry* AssetRegistry = IAssetRegistry::Get();
	if (AssetRegistry == nullptr || AssetRegistry->IsLoadingAssets() || AssetRegistry->IsGathering() || Root == nullptr)
	{
		return Maps;
	}

	TSet<FTopLevelAssetPath> DerivedClassPaths;
	AssetRegistry->GetDerivedClassNames({ Root->GetClassPathName() }, TSet<FTopLevelAssetPath>(), DerivedClassPaths);

	FARFilter Filter;
	Filter.ClassPaths.Add(UBlueprint::StaticClass()->GetClassPathName());
	Filter.bRecursiveClasses = true;
	Filter.bIncludeOnlyOnDiskAssets = true;
	TArray<FAssetData> Assets;
	AssetRegistry->GetAssets(Filter, Assets);

	TSet<FTopLevelAssetPath> AddedClassPaths;
	for (const FAssetData& Asset : Assets)
	{
		const FAssetTagValueRef GeneratedTag = Asset.TagsAndValues.FindTag(FBlueprintTags::GeneratedClassPath);
		const FAssetTagValueRef ParentTag = Asset.TagsAndValues.FindTag(FBlueprintTags::ParentClassPath);
		const FAssetTagValueRef NativeParentTag = Asset.TagsAndValues.FindTag(FBlueprintTags::NativeParentClassPath);
		FCortexBlueprintCatalogClassPaths ClassPaths;
		TArray<FString> InvalidFields;
		if (!FCortexReflectOps::ParseBlueprintCatalogClassPaths(
			GeneratedTag.IsSet() ? GeneratedTag.AsString() : FString(),
			ParentTag.IsSet() ? ParentTag.AsString() : FString(),
			NativeParentTag.IsSet() ? NativeParentTag.AsString() : FString(),
			ClassPaths,
			InvalidFields))
		{
			continue;
		}
		if (!ClassPaths.GeneratedClassPath.IsValid() || !ClassPaths.ParentClassPath.IsValid()
			|| !DerivedClassPaths.Contains(ClassPaths.GeneratedClassPath))
		{
			continue;
		}

		const FString GeneratedName = ClassPaths.GeneratedClassPath.GetAssetName().ToString();
		if (GeneratedName.StartsWith(TEXT("SKEL_")) || GeneratedName.StartsWith(TEXT("REINST_"))
			|| AddedClassPaths.Contains(ClassPaths.GeneratedClassPath))
		{
			continue;
		}

		FCortexHierarchyRegistryRecord& Record = Maps.ChildrenByParent.FindOrAdd(ClassPaths.ParentClassPath.ToString()).AddDefaulted_GetRef();
		Record.GeneratedClassPath = ClassPaths.GeneratedClassPath.ToString();
		Record.ParentClassPath = ClassPaths.ParentClassPath.ToString();
		Record.PackageName = Asset.PackageName.ToString();
		Record.AssetPath = Record.PackageName + TEXT(".") + Asset.AssetName.ToString();
		// The generated class name is the real class name; it never carries a fabricated A/U prefix.
		Record.Name = GeneratedName;
		Record.bProject = IsPackageUnderProjectDir(Record.PackageName);
		Maps.ParentByClassPath.Add(Record.GeneratedClassPath, Record.ParentClassPath);
		Maps.ProjectByClassPath.Add(Record.GeneratedClassPath, Record.bProject);
		AddedClassPaths.Add(ClassPaths.GeneratedClassPath);
	}

	for (TPair<FString, TArray<FCortexHierarchyRegistryRecord>>& Pair : Maps.ChildrenByParent)
	{
		Pair.Value.Sort([](const FCortexHierarchyRegistryRecord& Left, const FCortexHierarchyRegistryRecord& Right)
		{
			return Left.Name < Right.Name;
		});
	}
	Maps.bAvailable = true;
	return Maps;
}

void CollectHierarchyClassPaths(const TSharedPtr<FJsonObject>& Node, TSet<FString>& OutClassPaths)
{
	if (!Node.IsValid())
	{
		return;
	}
	FString ClassPath;
	if (Node->TryGetStringField(TEXT("class_path"), ClassPath) && !ClassPath.IsEmpty())
	{
		OutClassPaths.Add(ClassPath);
	}
	const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
	if (Node->TryGetArrayField(TEXT("children"), Children) && Children != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& Child : *Children)
		{
			CollectHierarchyClassPaths(Child->AsObject(), OutClassPaths);
		}
	}
}

TSharedPtr<FJsonObject> MakeRegistryBlueprintNode(const FCortexHierarchyRegistryRecord& Record);

/**
 * Appends Asset Registry Blueprint children to an already built loaded-only tree. A loaded child is
 * represented with the same generated class path, so it is never duplicated; depth and result budget
 * stay those of the command. Unloaded nodes carry loaded=false so a caller can tell a stub from a resident class.
 */
void AppendRegistryBlueprintChildren(
	const TSharedPtr<FJsonObject>& Node,
	const int32 CurrentDepth,
	const int32 MaxDepth,
	const bool bIncludeBlueprint,
	const bool bIncludeEngine,
	const int32 MaxResults,
	const FCortexHierarchyRegistryMaps& Registry,
	TSet<FString>& EmittedClassPaths,
	int32& TotalCount,
	int32& CppCount,
	int32& BPCount,
	int32& ProjectCppCount,
	int32& ProjectBPCount,
	bool& bTruncated)
{
	if (!Node.IsValid())
	{
		return;
	}
	if (CurrentDepth >= MaxDepth)
	{
		// A known registry descendant omitted by the depth limit means the walk is not complete.
		if (bIncludeBlueprint && Registry.bAvailable && !bTruncated)
		{
			FString ParentClassPath;
			if (Node->TryGetStringField(TEXT("class_path"), ParentClassPath) && !ParentClassPath.IsEmpty())
			{
				const TArray<FCortexHierarchyRegistryRecord>* Records = Registry.ChildrenByParent.Find(ParentClassPath);
				if (Records != nullptr)
				{
					for (const FCortexHierarchyRegistryRecord& Record : *Records)
					{
						if (!EmittedClassPaths.Contains(Record.GeneratedClassPath) && (bIncludeEngine || Record.bProject))
						{
							bTruncated = true;
							break;
						}
					}
				}
			}
		}
		return;
	}

	const TArray<TSharedPtr<FJsonValue>>* ChildrenPtr = nullptr;
	TArray<TSharedPtr<FJsonValue>> Children;
	if (Node->TryGetArrayField(TEXT("children"), ChildrenPtr) && ChildrenPtr != nullptr)
	{
		Children = *ChildrenPtr;
	}
	for (const TSharedPtr<FJsonValue>& ChildValue : Children)
	{
		AppendRegistryBlueprintChildren(
			ChildValue->AsObject(), CurrentDepth + 1, MaxDepth,
			bIncludeBlueprint, bIncludeEngine, MaxResults, Registry, EmittedClassPaths,
			TotalCount, CppCount, BPCount, ProjectCppCount, ProjectBPCount, bTruncated);
	}

	if (!bIncludeBlueprint || !Registry.bAvailable)
	{
		return;
	}
	FString ParentClassPath;
	if (!Node->TryGetStringField(TEXT("class_path"), ParentClassPath) || ParentClassPath.IsEmpty())
	{
		return;
	}
	const TArray<FCortexHierarchyRegistryRecord>* Records = Registry.ChildrenByParent.Find(ParentClassPath);
	if (Records == nullptr)
	{
		return;
	}

	for (const FCortexHierarchyRegistryRecord& Record : *Records)
	{
		if (EmittedClassPaths.Contains(Record.GeneratedClassPath))
		{
			continue;
		}
		if (!bIncludeEngine && !Record.bProject)
		{
			continue;
		}
		if (TotalCount >= MaxResults)
		{
			bTruncated = true;
			break;
		}

		const TSharedPtr<FJsonObject> RegistryNode = MakeRegistryBlueprintNode(Record);
		EmittedClassPaths.Add(Record.GeneratedClassPath);
		++TotalCount;
		++BPCount;
		if (Record.bProject)
		{
			++ProjectBPCount;
		}
		AppendRegistryBlueprintChildren(
			RegistryNode, CurrentDepth + 1, MaxDepth,
			bIncludeBlueprint, bIncludeEngine, MaxResults, Registry, EmittedClassPaths,
			TotalCount, CppCount, BPCount, ProjectCppCount, ProjectBPCount, bTruncated);
		Children.Add(MakeShared<FJsonValueObject>(RegistryNode));
	}
	Node->SetArrayField(TEXT("children"), Children);
}

struct FCortexHierarchyNodeEntry
{
	TSharedPtr<FJsonObject> Node;
	int32 Depth = 0;
};

void CollectHierarchyNodeEntries(
	const TSharedPtr<FJsonObject>& Node,
	const int32 Depth,
	TMap<FString, FCortexHierarchyNodeEntry>& OutNodes)
{
	if (!Node.IsValid())
	{
		return;
	}
	FString ClassPath;
	if (Node->TryGetStringField(TEXT("class_path"), ClassPath) && !ClassPath.IsEmpty())
	{
		OutNodes.Add(ClassPath, FCortexHierarchyNodeEntry{ Node, Depth });
	}
	const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
	if (Node->TryGetArrayField(TEXT("children"), Children) && Children != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& Child : *Children)
		{
			CollectHierarchyNodeEntries(Child->AsObject(), Depth + 1, OutNodes);
		}
	}
}

TSharedPtr<FJsonObject> MakeRegistryBlueprintNode(const FCortexHierarchyRegistryRecord& Record)
{
	const TSharedPtr<FJsonObject> RegistryNode = MakeShared<FJsonObject>();
	RegistryNode->SetStringField(TEXT("name"), Record.Name);
	RegistryNode->SetStringField(TEXT("type"), TEXT("blueprint"));
	RegistryNode->SetStringField(TEXT("class_path"), Record.GeneratedClassPath);
	RegistryNode->SetStringField(TEXT("asset_path"), Record.AssetPath);
	RegistryNode->SetBoolField(TEXT("loaded"), false);
	RegistryNode->SetArrayField(TEXT("children"), {});
	return RegistryNode;
}

/**
 * A registry record whose direct parent was pruned (an engine intermediary, or an unloaded Blueprint
 * chain cut by depth) has no node to attach to. Attach it under the nearest emitted ancestor instead,
 * resolving native super classes when the parent is not a Blueprint record. Records whose parent is a
 * Blueprint record wait for that record to be emitted first, so parent/child order stays bottom-up.
 */
void AttachUnplacedRegistryRecords(
	const TSharedPtr<FJsonObject>& RootNode,
	const int32 MaxDepth,
	const bool bIncludeBlueprint,
	const bool bIncludeEngine,
	const int32 MaxResults,
	const FCortexHierarchyRegistryMaps& Registry,
	TSet<FString>& EmittedClassPaths,
	int32& TotalCount,
	int32& CppCount,
	int32& BPCount,
	int32& ProjectCppCount,
	int32& ProjectBPCount,
	bool& bTruncated,
	int32& OutUnplaced)
{
	if (!bIncludeBlueprint || !Registry.bAvailable || !RootNode.IsValid())
	{
		return;
	}

	TMap<FString, FCortexHierarchyNodeEntry> Nodes;
	CollectHierarchyNodeEntries(RootNode, 0, Nodes);

	const auto ResolveEmittedAncestor = [&](const FString& ParentPath, bool bWaitForEligibleParent, bool& bOutWaitOnParent, FString& OutAncestor) -> bool
	{
		bOutWaitOnParent = false;
		OutAncestor.Reset();
		FString Probe = ParentPath;
		for (int32 Guard = 0; Guard < 64 && !Probe.IsEmpty(); ++Guard)
		{
			if (Nodes.Contains(Probe))
			{
				OutAncestor = Probe;
				return true;
			}
			if (const FString* RegistryParent = Registry.ParentByClassPath.Find(Probe))
			{
				// A filtered parent (engine Blueprint under include_engine=false) is transparent; an
				// eligible parent that is not emitted yet must be attached before this child.
				const bool bEligibleParent = bIncludeEngine || Registry.ProjectByClassPath.FindRef(Probe);
				if (bWaitForEligibleParent && bEligibleParent && !EmittedClassPaths.Contains(Probe))
				{
					bOutWaitOnParent = true;
					return false;
				}
				Probe = *RegistryParent;
				continue;
			}
			UClass* ProbeClass = FindObject<UClass>(nullptr, *Probe);
			if (ProbeClass == nullptr)
			{
				break;
			}
			UClass* SuperClass = ProbeClass->GetSuperClass();
			if (SuperClass == nullptr)
			{
				break;
			}
			Probe = SuperClass->GetClassPathName().ToString();
		}
		return false;
	};

	bool bAttachedAny = true;
	while (bAttachedAny)
	{
		bAttachedAny = false;
		for (const TPair<FString, TArray<FCortexHierarchyRegistryRecord>>& Pair : Registry.ChildrenByParent)
		{
			for (const FCortexHierarchyRegistryRecord& Record : Pair.Value)
			{
				if (EmittedClassPaths.Contains(Record.GeneratedClassPath))
				{
					continue;
				}
				if (!bIncludeEngine && !Record.bProject)
				{
					continue;
				}

				bool bWaitOnParent = false;
				FString AncestorPath;
				if (!ResolveEmittedAncestor(Record.ParentClassPath, true, bWaitOnParent, AncestorPath))
				{
					continue;
				}
				const FCortexHierarchyNodeEntry* Ancestor = Nodes.Find(AncestorPath);
				if (Ancestor == nullptr)
				{
					continue;
				}
				if (Ancestor->Depth >= MaxDepth)
				{
					bTruncated = true;
					continue;
				}
				if (TotalCount >= MaxResults)
				{
					bTruncated = true;
					continue;
				}

				const TSharedPtr<FJsonObject> RegistryNode = MakeRegistryBlueprintNode(Record);
				const TArray<TSharedPtr<FJsonValue>>* ExistingChildren = nullptr;
				TArray<TSharedPtr<FJsonValue>> Children;
				if (Ancestor->Node->TryGetArrayField(TEXT("children"), ExistingChildren) && ExistingChildren != nullptr)
				{
					Children = *ExistingChildren;
				}
				Children.Add(MakeShared<FJsonValueObject>(RegistryNode));
				Ancestor->Node->SetArrayField(TEXT("children"), Children);

				EmittedClassPaths.Add(Record.GeneratedClassPath);
				++TotalCount;
				++BPCount;
				if (Record.bProject)
				{
					++ProjectBPCount;
				}

				const int32 NodeDepth = Ancestor->Depth + 1;
				Nodes.Add(Record.GeneratedClassPath, FCortexHierarchyNodeEntry{ RegistryNode, NodeDepth });
				AppendRegistryBlueprintChildren(
					RegistryNode, NodeDepth, MaxDepth,
					bIncludeBlueprint, bIncludeEngine, MaxResults, Registry, EmittedClassPaths,
					TotalCount, CppCount, BPCount, ProjectCppCount, ProjectBPCount, bTruncated);
				CollectHierarchyNodeEntries(RegistryNode, NodeDepth, Nodes);
				bAttachedAny = true;
			}
		}
	}

	for (const TPair<FString, TArray<FCortexHierarchyRegistryRecord>>& Pair : Registry.ChildrenByParent)
	{
		for (const FCortexHierarchyRegistryRecord& Record : Pair.Value)
		{
			if (EmittedClassPaths.Contains(Record.GeneratedClassPath)
				|| (!bIncludeEngine && !Record.bProject))
			{
				continue;
			}
			// A record cut by depth or by the result budget still has an emitted ancestor; only a
			// record whose parent chain cannot reach the tree is genuinely unplaced.
			bool bWaitOnParent = false;
			FString UnusedAncestor;
			if (!ResolveEmittedAncestor(Record.ParentClassPath, false, bWaitOnParent, UnusedAncestor))
			{
				++OutUnplaced;
			}
		}
	}
}

}

// Returns the full C++ name of a native class (e.g. "AActor" not "Actor"). A generated class has no
// C++ prefix: its real name is the generated class name ("BP_Foo_C"), never "ABP_Foo_C".
FString FCortexReflectOps::GetCppClassName(const UClass* Class)
{
	if (!Class)
	{
		return FString();
	}
	if (!Class->IsNative())
	{
		return Class->GetName();
	}
	return FString(Class->GetPrefixCPP()) + Class->GetName();
}

void FCortexReflectOps::AddClassResolution(
	const TSharedPtr<FJsonObject>& Data, const FCortexReflectClassResolution& Resolution)
{
	if (!Data.IsValid())
	{
		return;
	}
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetStringField(TEXT("requested"), Resolution.Requested);
	Object->SetStringField(TEXT("resolved"), Resolution.Resolved);
	Object->SetStringField(TEXT("class_path"), Resolution.ClassPath);
	Object->SetStringField(TEXT("matched_by"), Resolution.MatchedBy);
	Data->SetObjectField(TEXT("class_resolution"), Object);
}

UClass* FCortexReflectOps::FindClassByName(
	const FString& ClassName,
	FCortexCommandResult& OutError,
	FCortexReflectClassResolution* OutResolution)
{
	if (ClassName.IsEmpty())
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("class_name is required")
		);
		return nullptr;
	}

	FCortexReflectClassResolution Resolution;
	Resolution.Requested = ClassName;

	auto Resolve = [&Resolution, OutResolution](UClass* Class, const TCHAR* MatchedBy) -> UClass*
	{
		Resolution.Resolved = FCortexReflectOps::GetCppClassName(Class);
		Resolution.ClassPath = Class->GetPathName();
		Resolution.MatchedBy = MatchedBy;
		if (OutResolution != nullptr)
		{
			*OutResolution = Resolution;
		}
		return Class;
	};

	auto RefuseAmbiguous = [&ClassName, &OutError](TArray<UClass*> Candidates, const TCHAR* Kind) -> UClass*
	{
		Candidates.Sort([](const UClass& A, const UClass& B) { return A.GetPathName() < B.GetPathName(); });
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Paths;
		Paths.Reserve(Candidates.Num());
		for (const UClass* Candidate : Candidates)
		{
			Paths.Add(MakeShared<FJsonValueString>(Candidate->GetPathName()));
		}
		Details->SetArrayField(TEXT("candidates"), Paths);
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AmbiguousClass,
			FString::Printf(
				TEXT("class_name '%s' matches %d %s classes; pass a full class path or Blueprint asset path"),
				*ClassName, Candidates.Num(), Kind),
			Details);
		return nullptr;
	};

	// A /Script/Module.Class path names a native class directly.
	if (ClassName.StartsWith(TEXT("/Script/")))
	{
		if (UClass* NativeClass = FindObject<UClass>(nullptr, *ClassName))
		{
			return Resolve(NativeClass, TEXT("script_path"));
		}
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::ClassNotFound,
			FString::Printf(TEXT("Native class not found: %s"), *ClassName)
		);
		return nullptr;
	}

	// 1. Try asset path (starts with /)
	if (ClassName.StartsWith(TEXT("/")))
	{
		// A generated-class path names the UClass directly. Load the package first so the lookup is
		// silent when the path instead names an asset whose own name ends in _C.
		if (ClassName.EndsWith(TEXT("_C")))
		{
			const FString ExactPkgName = FPackageName::ObjectPathToPackageName(ClassName);
			UPackage* ExactPackage = FindPackage(nullptr, *ExactPkgName);
			if (ExactPackage == nullptr && FPackageName::DoesPackageExist(ExactPkgName))
			{
				ExactPackage = LoadPackage(nullptr, *ExactPkgName, LOAD_None);
			}
			if (ExactPackage)
			{
				const FString ExactObjectName = FPackageName::ObjectPathToObjectName(ClassName);
				if (UClass* GeneratedClass = FindObject<UClass>(ExactPackage, *ExactObjectName))
				{
					return Resolve(GeneratedClass, TEXT("generated_class_path"));
				}
			}
		}

		auto ResolveBlueprintAsset = [](const FString& AssetPath, FString& OutAssetError) -> UClass*
		{
			const FString PkgName = FPackageName::ObjectPathToPackageName(AssetPath);
			if (!FindPackage(nullptr, *PkgName) && !FPackageName::DoesPackageExist(PkgName))
			{
				return nullptr;
			}
			UPackage* Package = FindPackage(nullptr, *PkgName);
			if (Package == nullptr && FPackageName::DoesPackageExist(PkgName))
			{
				Package = LoadPackage(nullptr, *PkgName, LOAD_None);
			}
			if (Package == nullptr)
			{
				return nullptr;
			}

			UBlueprint* BP = nullptr;
			if (AssetPath.Contains(TEXT(".")))
			{
				// An object path names one asset: a wrong name is refused instead of falling back
				// to whichever Blueprint the package happens to contain.
				const FString ObjectName = FPackageName::ObjectPathToObjectName(AssetPath);
				BP = FindObject<UBlueprint>(Package, *ObjectName);
				if (BP == nullptr)
				{
					OutAssetError = FString::Printf(
						TEXT("class_name '%s': package '%s' contains no Blueprint named '%s'; pass the package path, the Blueprint object path or the generated class path"),
						*AssetPath, *PkgName, *ObjectName);
				}
			}
			else
			{
				CortexEngineCompat::ForEachObjectWithPackage(Package, [&BP](UObject* Object)
				{
					if (BP == nullptr)
					{
						BP = Cast<UBlueprint>(Object);
					}
					return true;
				}, /*bIncludeNestedObjects*/ false);
			}
			if (BP && BP->GeneratedClass)
			{
				return BP->GeneratedClass;
			}
			return nullptr;
		};

		FString AssetError;
		if (UClass* ByLiteral = ResolveBlueprintAsset(ClassName, AssetError))
		{
			return Resolve(ByLiteral, TEXT("asset_path"));
		}
		if (ClassName.EndsWith(TEXT("_C")))
		{
			// The trailing _C is the generated-class convention: retry the same asset without it,
			// unless the literal path named an asset of its own.
			FString StrippedError;
			if (UClass* ByStripped = ResolveBlueprintAsset(ClassName.LeftChop(2), StrippedError))
			{
				return Resolve(ByStripped, TEXT("asset_path"));
			}
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::ClassNotFound,
				FString::Printf(
					TEXT("class_name '%s': generated class not found; pass the package path (/Game/Dir/BP_Foo), the Blueprint object path (/Game/Dir/BP_Foo.BP_Foo) or the generated class path (/Game/Dir/BP_Foo.BP_Foo_C)"),
					*ClassName)
			);
			return nullptr;
		}
		if (!AssetError.IsEmpty())
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::ClassNotFound, AssetError);
			return nullptr;
		}

		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::ClassNotFound,
			FString::Printf(
				TEXT("class_name '%s': Blueprint class not found; accepted forms are the package path (/Game/Dir/BP_Foo), the Blueprint object path (/Game/Dir/BP_Foo.BP_Foo) or the generated class path (/Game/Dir/BP_Foo.BP_Foo_C)"),
				*ClassName)
		);
		return nullptr;
	}

	// 2. Resolve a bare name: the exact class name wins. UClass::GetName() is the real class name
	//    ("Actor" for AActor, "BP_Foo_C" for a generated class); a leading A/U is never stripped from
	//    a generated class. The C++ spelling (AActor/UObject) is a native-only fallback.
	TArray<UClass*> ExactMatches;
	TArray<UClass*> NativeMatches;
	for (TObjectIterator<UClass> It; It; ++It)
	{
		UClass* Candidate = *It;
		if (!IsValid(Candidate) || Candidate->HasAnyClassFlags(CLASS_NewerVersionExists))
		{
			continue;
		}

		if (Candidate->GetName() == ClassName)
		{
			ExactMatches.AddUnique(Candidate);
		}
		if (Candidate->IsNative() && GetCppClassName(Candidate) == ClassName)
		{
			NativeMatches.AddUnique(Candidate);
		}
	}

	if (ExactMatches.Num() == 1)
	{
		return Resolve(ExactMatches[0], TEXT("exact_class_name"));
	}
	if (ExactMatches.Num() > 1)
	{
		return RefuseAmbiguous(MoveTemp(ExactMatches), TEXT("exact-name"));
	}
	if (NativeMatches.Num() == 1)
	{
		return Resolve(NativeMatches[0], TEXT("native_prefix"));
	}
	if (NativeMatches.Num() > 1)
	{
		return RefuseAmbiguous(MoveTemp(NativeMatches), TEXT("native"));
	}

	// The C++ spelling of an interface (IRipX) names the native interface class URipX; only an interface class matches it.
	if (ClassName.Len() > 1 && ClassName.StartsWith(TEXT("I")))
	{
		const FString InterfaceName = ClassName.Mid(1);
		for (TObjectIterator<UClass> It; It; ++It)
		{
			UClass* Candidate = *It;
			if (IsValid(Candidate) && Candidate->HasAnyClassFlags(CLASS_Interface) && Candidate->GetName() == InterfaceName)
			{
				return Resolve(Candidate, TEXT("interface_cpp_name"));
			}
		}
	}

	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::ClassNotFound,
		FString::Printf(TEXT("Class not found: %s"), *ClassName)
	);
	return nullptr;
}

bool FCortexReflectOps::IsProjectClass(const UClass* Class)
{
	if (!Class)
	{
		return false;
	}

	// Blueprint-generated class: ownership follows where the package lives on disk. That keeps
	// project-plugin Blueprints (any mount whose files are under the project directory, not only
	// /Game) classified like their project-plugin C++ siblings.
	if (const UBlueprintGeneratedClass* BPGC = Cast<UBlueprintGeneratedClass>(Class))
	{
		UBlueprint* BP = Cast<UBlueprint>(BPGC->ClassGeneratedBy);
		return BP && IsPackageUnderProjectDir(BP->GetOutermost()->GetName());
	}

	// C++ class: resolve the owning module binary first. This distinguishes
	// engine modules from project modules and project-local plugins reliably.
	const UPackage* ClassPackage = Class->GetOuterUPackage();
	FString ModuleName;
	if (ClassPackage)
	{
		ModuleName = ClassPackage->GetName();
		static const FString ScriptPrefix(TEXT("/Script/"));
		if (ModuleName.StartsWith(ScriptPrefix))
		{
			ModuleName.RightChopInline(ScriptPrefix.Len(), EAllowShrinking::No);
		}
#if !IS_MONOLITHIC
		FString ModuleFilename;
		if (FModuleManager::Get().ModuleExists(*ModuleName, &ModuleFilename))
		{
			if (!ModuleFilename.IsEmpty())
			{
				FPaths::NormalizeFilename(ModuleFilename);

				FString ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
				FPaths::NormalizeFilename(ProjectDir);
				if (ModuleFilename.StartsWith(ProjectDir))
				{
					return true;
				}

				FString EngineDir = FPaths::ConvertRelativePathToFull(FPaths::EngineDir());
				FPaths::NormalizeFilename(EngineDir);
				if (ModuleFilename.StartsWith(EngineDir))
				{
					return false;
				}
			}
		}
#endif

		FModuleStatus ModuleStatus;
		if (FModuleManager::Get().QueryModule(*ModuleName, ModuleStatus) && ModuleStatus.bIsGameModule)
		{
			return true;
		}
	}

	// Fallback to metadata for modules that do not resolve to a binary path.
	FString ModulePath = Class->GetMetaData(TEXT("ModuleRelativePath"));
	if (!ModulePath.IsEmpty())
	{
		const ECortexModuleOrigin ModuleOrigin = ClassifyNativeModuleFromMetadata(
			ModuleName,
			ModulePath,
			GetPluginModuleOrigins()
		);

		if (ModuleOrigin == ECortexModuleOrigin::Project)
		{
			return true;
		}

		if (ModuleOrigin == ECortexModuleOrigin::Engine)
		{
			return false;
		}

		return false;
	}

	return false;
}

ECortexModuleOrigin FCortexReflectOps::ClassifyNativeModuleFromMetadata(
	const FString& ModuleName,
	const FString& ModuleRelativePath,
	const TMap<FString, ECortexModuleOrigin>& PluginModuleOrigins
)
{
	if (const ECortexModuleOrigin* PluginOrigin = PluginModuleOrigins.Find(ModuleName))
	{
		return *PluginOrigin;
	}

	if (ModuleName.Equals(FApp::GetProjectName(), ESearchCase::IgnoreCase))
	{
		return ECortexModuleOrigin::Project;
	}

	if (ModuleRelativePath.StartsWith(TEXT("Runtime/"))
		|| ModuleRelativePath.StartsWith(TEXT("Editor/"))
		|| ModuleRelativePath.StartsWith(TEXT("Developer/"))
		|| ModuleRelativePath.StartsWith(TEXT("Programs/"))
		|| ModuleRelativePath.StartsWith(TEXT("Plugins/")))
	{
		return ECortexModuleOrigin::Engine;
	}

	return ECortexModuleOrigin::Unknown;
}

TArray<FString> FCortexReflectOps::GetPropertyFlags(const FProperty* Property)
{
	TArray<FString> Flags;
	if (Property->HasAnyPropertyFlags(CPF_BlueprintVisible))
	{
		if (Property->HasAnyPropertyFlags(CPF_BlueprintReadOnly))
		{
			Flags.Add(TEXT("BlueprintReadOnly"));
		}
		else
		{
			Flags.Add(TEXT("BlueprintReadWrite"));
		}
	}
	if (Property->HasAnyPropertyFlags(CPF_Edit))
	{
		if (Property->HasAnyPropertyFlags(CPF_DisableEditOnInstance))
		{
			Flags.Add(TEXT("EditDefaultsOnly"));
		}
		else if (Property->HasAnyPropertyFlags(CPF_DisableEditOnTemplate))
		{
			Flags.Add(TEXT("EditInstanceOnly"));
		}
		else
		{
			Flags.Add(TEXT("EditAnywhere"));
		}
	}
	if (Property->HasAnyPropertyFlags(CPF_Net))
	{
		Flags.Add(TEXT("Replicated"));
	}
	if (Property->HasAnyPropertyFlags(CPF_Config))
	{
		Flags.Add(TEXT("Config"));
	}
	if (Property->HasAnyPropertyFlags(CPF_Transient))
	{
		Flags.Add(TEXT("Transient"));
	}
	return Flags;
}

FString FCortexReflectOps::GetPropertyTypeName(const FProperty* Property)
{
	return Property->GetCPPType();
}

TSharedPtr<FJsonObject> FCortexReflectOps::SerializeProperty(const FProperty* Property, const UObject* CDO)
{
	TSharedPtr<FJsonObject> PropObj = MakeShared<FJsonObject>();
	PropObj->SetStringField(TEXT("name"), Property->GetName());
	PropObj->SetStringField(TEXT("type"), GetPropertyTypeName(Property));

	TArray<FString> Flags = GetPropertyFlags(Property);
	TArray<TSharedPtr<FJsonValue>> FlagsArray;
	for (const FString& Flag : Flags)
	{
		FlagsArray.Add(MakeShared<FJsonValueString>(Flag));
	}
	PropObj->SetArrayField(TEXT("flags"), FlagsArray);

	if (Property->HasMetaData(TEXT("Category")))
	{
		PropObj->SetStringField(TEXT("category"), Property->GetMetaData(TEXT("Category")));
	}

	if (CDO)
	{
		FString DefaultValue;
		const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(CDO);
		if (ValuePtr)
		{
			Property->ExportText_Direct(DefaultValue, ValuePtr, nullptr, nullptr, PPF_None);
			if (!DefaultValue.IsEmpty())
			{
				PropObj->SetStringField(TEXT("default_value"), DefaultValue);
			}
		}
	}

	return PropObj;
}

TArray<FString> FCortexReflectOps::GetFunctionFlags(const UFunction* Function)
{
	TArray<FString> Flags;
	if (Function->HasAnyFunctionFlags(FUNC_BlueprintCallable))
	{
		Flags.Add(TEXT("BlueprintCallable"));
	}
	if (Function->HasAnyFunctionFlags(FUNC_BlueprintEvent))
	{
		Flags.Add(TEXT("BlueprintImplementableEvent"));
	}
	if (Function->HasAnyFunctionFlags(FUNC_Native) && Function->HasAnyFunctionFlags(FUNC_Event))
	{
		Flags.Add(TEXT("BlueprintNativeEvent"));
	}
	if (Function->HasAnyFunctionFlags(FUNC_Const))
	{
		Flags.Add(TEXT("Const"));
	}
	if (Function->HasAnyFunctionFlags(FUNC_Static))
	{
		Flags.Add(TEXT("Static"));
	}
	if (Function->HasAnyFunctionFlags(FUNC_Net))
	{
		Flags.Add(TEXT("Replicated"));
	}
	return Flags;
}

TSharedPtr<FJsonObject> FCortexReflectOps::SerializeFunction(const UFunction* Function, const UClass* QueryClass)
{
	TSharedPtr<FJsonObject> FuncObj = MakeShared<FJsonObject>();
	FuncObj->SetStringField(TEXT("name"), Function->GetName());

	const FProperty* ReturnProp = Function->GetReturnProperty();
	FuncObj->SetStringField(TEXT("return_type"),
		ReturnProp ? GetPropertyTypeName(ReturnProp) : TEXT("void"));

	TArray<TSharedPtr<FJsonValue>> ParamsArray;
	for (TFieldIterator<FProperty> It(Function); It; ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_Parm) && !It->HasAnyPropertyFlags(CPF_ReturnParm))
		{
			TSharedPtr<FJsonObject> ParamObj = MakeShared<FJsonObject>();
			ParamObj->SetStringField(TEXT("name"), It->GetName());
			ParamObj->SetStringField(TEXT("type"), GetPropertyTypeName(*It));
			if (It->HasAnyPropertyFlags(CPF_OutParm))
			{
				ParamObj->SetBoolField(TEXT("is_out"), true);
			}
			ParamsArray.Add(MakeShared<FJsonValueObject>(ParamObj));
		}
	}
	FuncObj->SetArrayField(TEXT("params"), ParamsArray);

	TArray<FString> Flags = GetFunctionFlags(Function);
	TArray<TSharedPtr<FJsonValue>> FlagsArray;
	for (const FString& Flag : Flags)
	{
		FlagsArray.Add(MakeShared<FJsonValueString>(Flag));
	}
	FuncObj->SetArrayField(TEXT("flags"), FlagsArray);

	bool bIsOverride = false;
	if (QueryClass && QueryClass->GetSuperClass())
	{
		bIsOverride = QueryClass->GetSuperClass()->FindFunctionByName(Function->GetFName()) != nullptr;
	}
	FuncObj->SetBoolField(TEXT("is_override"), bIsOverride);

	return FuncObj;
}

void FCortexReflectOps::BuildHierarchyTree(
	UClass* Root,
	TSharedPtr<FJsonObject>& OutNode,
	int32 CurrentDepth,
	int32 MaxDepth,
	bool bIncludeBlueprint,
	bool bIncludeEngine,
	int32 MaxResults,
	int32& OutTotalCount,
	int32& OutCppCount,
	int32& OutBPCount,
	int32& OutProjectCppCount,
	int32& OutProjectBPCount,
	bool& bOutTruncated,
	const TSet<UClass*>& EngineAncestorsOfProject)
{
	OutNode = MakeShared<FJsonObject>();
	OutNode->SetStringField(TEXT("name"), GetCppClassName(Root));
	OutNode->SetStringField(TEXT("class_path"), Root->GetClassPathName().ToString());

	UBlueprintGeneratedClass* BPGC = Cast<UBlueprintGeneratedClass>(Root);
	if (BPGC)
	{
		OutNode->SetStringField(TEXT("type"), TEXT("blueprint"));
		OutNode->SetBoolField(TEXT("loaded"), true);
		OutBPCount++;
		if (IsProjectClass(Root))
		{
			OutProjectBPCount++;
		}
		UBlueprint* BP = Cast<UBlueprint>(BPGC->ClassGeneratedBy);
		if (BP)
		{
			OutNode->SetStringField(TEXT("asset_path"), BP->GetPathName());
		}
	}
	else
	{
		OutNode->SetStringField(TEXT("type"), TEXT("cpp"));
		OutCppCount++;
		if (IsProjectClass(Root))
		{
			OutProjectCppCount++;
		}
		const FString* ModName = Root->FindMetaData(TEXT("ModuleName"));
		if (ModName)
		{
			OutNode->SetStringField(TEXT("module"), *ModName);
		}
		FString SourcePath = Root->GetMetaData(TEXT("ModuleRelativePath"));
		if (!SourcePath.IsEmpty())
		{
			OutNode->SetStringField(TEXT("source_path"), SourcePath);
		}
	}
	OutTotalCount++;

	// Build children. The walk is bounded by MaxResults, so the traversal itself records whether it
	// stopped early: the emitted child count cannot prove completeness, because filtered/skipped
	// intermediaries and deeper nodes consume the same node budget.
	TArray<TSharedPtr<FJsonValue>> ChildrenArray;
	if (CurrentDepth < MaxDepth)
	{
		TArray<UClass*> DirectChildren;
		GetDerivedClasses(Root, DirectChildren, false);

		for (UClass* Child : DirectChildren)
		{
			// Skeleton and reinstanced classes are transient compiler products, never user-facing nodes.
			const FString ChildClassName = Child != nullptr ? Child->GetName() : FString();
			if (ChildClassName.StartsWith(TEXT("SKEL_")) || ChildClassName.StartsWith(TEXT("REINST_")))
			{
				continue;
			}

			if (OutTotalCount >= MaxResults)
			{
				// Candidate children remain but the node budget is spent: the walk is bounded.
				bOutTruncated = true;
				break;
			}

			if (!bIncludeBlueprint && Cast<UBlueprintGeneratedClass>(Child))
			{
				continue;
			}

			if (!bIncludeEngine && !IsProjectClass(Child))
			{
				// Skip engine classes with no project descendants (O(1) lookup)
				if (!EngineAncestorsOfProject.Contains(Child))
				{
					continue;
				}
				// Engine class has project descendants — recurse to find them.
				// Use CurrentDepth (not +1) since skipped node doesn't consume a depth level.
				TSharedPtr<FJsonObject> SkippedNode;
				BuildHierarchyTree(
					Child, SkippedNode,
					CurrentDepth, MaxDepth,
					bIncludeBlueprint, bIncludeEngine,
					MaxResults,
					OutTotalCount, OutCppCount, OutBPCount,
					OutProjectCppCount, OutProjectBPCount,
					bOutTruncated,
					EngineAncestorsOfProject
				);
				// Undo the count for the skipped engine class itself.
				// Note: ProjectCppCount/ProjectBPCount don't need adjustment — the skipped
				// class failed IsProjectClass() above, so it was never counted as project.
				OutTotalCount--;
				if (Cast<UBlueprintGeneratedClass>(Child))
				{
					OutBPCount--;
				}
				else
				{
					OutCppCount--;
				}
				// Promote project children directly to parent level
				const TArray<TSharedPtr<FJsonValue>>* PromotedChildren = nullptr;
				if (SkippedNode.IsValid() && SkippedNode->TryGetArrayField(TEXT("children"), PromotedChildren))
				{
					ChildrenArray.Append(*PromotedChildren);
				}
				continue;
			}

			TSharedPtr<FJsonObject> ChildNode;
			BuildHierarchyTree(
				Child, ChildNode,
				CurrentDepth + 1, MaxDepth,
				bIncludeBlueprint, bIncludeEngine,
				MaxResults,
				OutTotalCount, OutCppCount, OutBPCount,
				OutProjectCppCount, OutProjectBPCount,
				bOutTruncated,
				EngineAncestorsOfProject
			);
			ChildrenArray.Add(MakeShared<FJsonValueObject>(ChildNode));
		}
	}
	OutNode->SetArrayField(TEXT("children"), ChildrenArray);
}

FCortexCommandResult FCortexReflectOps::ClassHierarchy(const TSharedPtr<FJsonObject>& Params)
{
	FString RootName;
	if (!Params.IsValid()
		|| (!Params->TryGetStringField(TEXT("root"), RootName)
			&& !Params->TryGetStringField(TEXT("class_name"), RootName)))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("root parameter is required (alias: class_name)")
		);
	}

	FCortexCommandResult FindError;
	FCortexReflectClassResolution Resolution;
	UClass* RootClass = FindClassByName(RootName, FindError, &Resolution);
	if (!RootClass)
	{
		return FindError;
	}

	// Parse parameters with safe defaults from design doc
	int32 Depth = 2;
	Params->TryGetNumberField(TEXT("depth"), Depth);

	int32 MaxResults = 100;
	Params->TryGetNumberField(TEXT("max_results"), MaxResults);

	bool bIncludeBlueprint = true;
	Params->TryGetBoolField(TEXT("include_blueprint"), bIncludeBlueprint);

	bool bIncludeEngine = false;
	Params->TryGetBoolField(TEXT("include_engine"), bIncludeEngine);

	// The flat duplicate of every node name is opt-in. The nested tree is the navigable
	// representation; repeating all of its names as a second flat array is only built on request.
	bool bIncludeFlatClasses = false;
	Params->TryGetBoolField(TEXT("include_flat_classes"), bIncludeFlatClasses);

	// Precompute which engine classes are ancestors of project classes.
	// This allows BuildHierarchyTree to skip dead-end engine subtrees in O(1)
	// instead of recursively visiting thousands of engine classes.
	TSet<UClass*> EngineAncestorsOfProject;
	if (!bIncludeEngine)
	{
		TArray<UClass*> AllDescendants;
		GetDerivedClasses(RootClass, AllDescendants, true);
		for (UClass* Desc : AllDescendants)
		{
			const FString DescName = Desc != nullptr ? Desc->GetName() : FString();
			if (DescName.StartsWith(TEXT("SKEL_")) || DescName.StartsWith(TEXT("REINST_")))
			{
				continue;
			}
			if (!IsProjectClass(Desc))
			{
				continue;
			}
			if (!bIncludeBlueprint && Cast<UBlueprintGeneratedClass>(Desc))
			{
				continue;
			}
			// Walk parent chain, marking engine intermediaries
			for (UClass* Anc = Desc->GetSuperClass(); Anc && Anc != RootClass; Anc = Anc->GetSuperClass())
			{
				if (!IsProjectClass(Anc))
				{
					bool bAlreadyInSet = false;
					EngineAncestorsOfProject.Add(Anc, &bAlreadyInSet);
					if (bAlreadyInSet)
					{
						break; // Rest of chain already marked
					}
				}
			}
		}
	}

	int32 TotalCount = 0;
	int32 CppCount = 0;
	int32 BPCount = 0;
	int32 ProjectCppCount = 0;
	int32 ProjectBPCount = 0;
	bool bHierarchyTruncated = false;
	TSharedPtr<FJsonObject> TreeNode;
	BuildHierarchyTree(
		RootClass, TreeNode,
		0, Depth,
		bIncludeBlueprint, bIncludeEngine,
		MaxResults,
		TotalCount, CppCount, BPCount,
		ProjectCppCount, ProjectBPCount,
		bHierarchyTruncated,
		EngineAncestorsOfProject
	);

	// The loaded walk cannot see a Blueprint that is not resident. Append the Asset Registry's on-disk
	// Blueprint descendants with the same class identity so they are not silently missing from the tree.
	FCortexHierarchyRegistryMaps RegistryMaps;
	int32 UnplacedUnloadedBlueprints = 0;
	if (bIncludeBlueprint)
	{
		RegistryMaps = BuildHierarchyRegistryMaps(RootClass);
		if (RegistryMaps.bAvailable)
		{
			TSet<FString> EmittedClassPaths;
			CollectHierarchyClassPaths(TreeNode, EmittedClassPaths);
			AppendRegistryBlueprintChildren(
				TreeNode, 0, Depth,
				bIncludeBlueprint, bIncludeEngine,
				MaxResults, RegistryMaps, EmittedClassPaths,
				TotalCount, CppCount, BPCount,
				ProjectCppCount, ProjectBPCount,
				bHierarchyTruncated);
			AttachUnplacedRegistryRecords(
				TreeNode, Depth,
				bIncludeBlueprint, bIncludeEngine,
				MaxResults, RegistryMaps, EmittedClassPaths,
				TotalCount, CppCount, BPCount,
				ProjectCppCount, ProjectBPCount,
				bHierarchyTruncated, UnplacedUnloadedBlueprints);
		}
	}

	// Keep the root node in the hierarchy for context, but in project-only mode
	// exclude an engine root class from aggregate counts.
	if (!bIncludeEngine && !IsProjectClass(RootClass))
	{
		TotalCount = FMath::Max(0, TotalCount - 1);
		if (Cast<UBlueprintGeneratedClass>(RootClass))
		{
			BPCount = FMath::Max(0, BPCount - 1);
		}
		else
		{
			CppCount = FMath::Max(0, CppCount - 1);
		}
	}

	TreeNode->SetNumberField(TEXT("total_classes"), TotalCount);
	TreeNode->SetNumberField(TEXT("cpp_count"), CppCount);
	TreeNode->SetNumberField(TEXT("blueprint_count"), BPCount);
	TreeNode->SetNumberField(TEXT("project_cpp_count"), ProjectCppCount);
	TreeNode->SetNumberField(TEXT("engine_cpp_count"), FMath::Max(0, CppCount - ProjectCppCount));
	TreeNode->SetNumberField(TEXT("project_blueprint_count"), ProjectBPCount);
	// Authoritative traversal-exhaustion signal: true when the depth/MaxResults walk stopped early.
	// It is produced by the walk itself, never recomputed from the emitted child array.
	TreeNode->SetBoolField(TEXT("truncated"), bHierarchyTruncated);
	// Says whether the tree was enriched from the Asset Registry or lists only resident classes.
	TreeNode->SetBoolField(TEXT("includes_unloaded_blueprints"), bIncludeBlueprint && RegistryMaps.bAvailable);
	TreeNode->SetNumberField(TEXT("unplaced_unloaded_blueprints"), UnplacedUnloadedBlueprints);
	if (bIncludeBlueprint && !RegistryMaps.bAvailable)
	{
		TreeNode->SetStringField(TEXT("unloaded_blueprints_note"),
			TEXT("Asset Registry was still scanning; only loaded classes are listed"));
	}
	else if (UnplacedUnloadedBlueprints > 0)
	{
		TreeNode->SetStringField(TEXT("unloaded_blueprints_note"),
			FString::Printf(TEXT("%d registry Blueprint(s) had no emitted ancestor and are not listed"),
				UnplacedUnloadedBlueprints));
	}

	// Build flat classes list only when explicitly requested (opt-in duplicate access).
	if (bIncludeFlatClasses)
	{
		TArray<TSharedPtr<FJsonValue>> FlatClassesArray;
		TFunction<void(const TSharedPtr<FJsonObject>&)> FlattenTree = [&](const TSharedPtr<FJsonObject>& Node)
		{
			if (!Node.IsValid()) return;
			FString Name;
			if (Node->TryGetStringField(TEXT("name"), Name))
			{
				FlatClassesArray.Add(MakeShared<FJsonValueString>(Name));
			}
			const TArray<TSharedPtr<FJsonValue>>* Children = nullptr;
			if (Node->TryGetArrayField(TEXT("children"), Children))
			{
				for (const TSharedPtr<FJsonValue>& Child : *Children)
				{
					FlattenTree(Child->AsObject());
				}
			}
		};
		FlattenTree(TreeNode);
		TreeNode->SetArrayField(TEXT("classes"), FlatClassesArray);
	}

	TSharedPtr<FJsonObject> CacheParams = MakeShared<FJsonObject>();
	CacheParams->SetStringField(TEXT("root"), RootName);
	CacheParams->SetNumberField(TEXT("depth"), Depth);
	CacheParams->SetNumberField(TEXT("max_results"), MaxResults);
	CacheParams->SetBoolField(TEXT("include_engine"), bIncludeEngine);
	CacheParams->SetBoolField(TEXT("include_flat_classes"), bIncludeFlatClasses);
	AddClassResolution(TreeNode, Resolution);
	WriteReflectCache(TreeNode, CacheParams);

	return FCortexCommandRouter::Success(TreeNode);
}

bool FCortexReflectOps::ParseBlueprintCatalogClassPaths(
	const FString& GeneratedTag,
	const FString& ParentTag,
	const FString& NativeParentTag,
	FCortexBlueprintCatalogClassPaths& OutPaths,
	TArray<FString>& OutInvalidFields)
{
	OutPaths = FCortexBlueprintCatalogClassPaths();
	OutInvalidFields.Reset();

	auto ParsePath = [&OutInvalidFields](
		const FString& Tag,
		const TCHAR* FieldName,
		FTopLevelAssetPath& OutPath)
	{
		if (Tag.IsEmpty())
		{
			OutInvalidFields.Add(FieldName);
			return;
		}

		const FString ObjectPath = FPackageName::ExportTextPathToObjectPath(Tag);
		const FSoftObjectPath SoftPath(ObjectPath);
		if (!SoftPath.IsValid())
		{
			OutInvalidFields.Add(FieldName);
			return;
		}

		OutPath = SoftPath.GetAssetPath();
		if (!OutPath.IsValid())
		{
			OutInvalidFields.Add(FieldName);
		}
		OutPath = FCortexReflectOps::ResolveBlueprintCatalogClassRedirect(OutPath);
	};

	ParsePath(GeneratedTag, TEXT("GeneratedClassPath"), OutPaths.GeneratedClassPath);
	ParsePath(ParentTag, TEXT("ParentClassPath"), OutPaths.ParentClassPath);
	ParsePath(NativeParentTag, TEXT("NativeParentClassPath"), OutPaths.NativeParentClassPath);
	return OutInvalidFields.IsEmpty();
}

FTopLevelAssetPath FCortexReflectOps::ResolveBlueprintCatalogClassRedirect(
	const FTopLevelAssetPath& ClassPath)
{
	if (!ClassPath.IsValid())
	{
		return ClassPath;
	}

	const FCoreRedirectObjectName RedirectedName = FCoreRedirects::GetRedirectedName(
		ECoreRedirectFlags::Type_Class,
		FCoreRedirectObjectName(ClassPath)
	);
	if (!RedirectedName.IsValid() || !RedirectedName.OuterName.IsNone())
	{
		return ClassPath;
	}

	return FTopLevelAssetPath(RedirectedName.PackageName, RedirectedName.ObjectName);
}

bool FCortexReflectOps::HasUnresolvedBlueprintCatalogMembership(
	const bool bGeneratedPathInTree,
	const bool bParentPathValid,
	const bool bParentPathInTree)
{
	if (bGeneratedPathInTree || bParentPathInTree)
	{
		return false;
	}

	return !bParentPathValid;
}

FCortexCommandResult FCortexReflectOps::BlueprintCatalog(const TSharedPtr<FJsonObject>& Params)
{
	FString RootName;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("root"), RootName) || RootName.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("root parameter is required")
		);
	}

	// This read-only query accepts native classes only. Resolving a Blueprint
	// asset path here would load that asset and defeat the purpose of the catalog.
	UClass* RootClass = nullptr;
	FCortexReflectClassResolution Resolution;
	bool bHasResolution = false;
	if (RootName.StartsWith(TEXT("/Script/")))
	{
		RootClass = FindObject<UClass>(nullptr, *RootName);
		if (RootClass)
		{
			Resolution.Requested = RootName;
			Resolution.Resolved = GetCppClassName(RootClass);
			Resolution.ClassPath = RootClass->GetPathName();
			Resolution.MatchedBy = TEXT("script_path");
			bHasResolution = true;
		}
	}
	else if (!RootName.StartsWith(TEXT("/")))
	{
		FCortexCommandResult FindError;
		RootClass = FindClassByName(RootName, FindError, &Resolution);
		if (!RootClass)
		{
			return FindError;
		}
		bHasResolution = true;
	}

	if (!RootClass || Cast<UBlueprintGeneratedClass>(RootClass))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::ClassNotFound,
			FString::Printf(TEXT("Native root class not found: %s"), *RootName)
		);
	}

	FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();
	if (AssetRegistry.IsGathering())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotReady,
			TEXT("Asset Registry is gathering assets; retry the Blueprint catalog after gathering completes")
		);
	}

	TArray<FTopLevelAssetPath> RootClasses;
	RootClasses.Add(RootClass->GetClassPathName());
	TSet<FTopLevelAssetPath> ExcludedClasses;
	TSet<FTopLevelAssetPath> DerivedClassPaths;
	AssetRegistry.GetDerivedClassNames(RootClasses, ExcludedClasses, DerivedClassPaths);

	FARFilter Filter;
	Filter.ClassPaths.Add(UBlueprint::StaticClass()->GetClassPathName());
	Filter.bRecursiveClasses = true;
	Filter.PackagePaths.Add(FName(TEXT("/Game")));
	Filter.bRecursivePaths = true;
	Filter.bIncludeOnlyOnDiskAssets = true;

	TArray<FAssetData> BlueprintAssets;
	AssetRegistry.GetAssets(Filter, BlueprintAssets);

	struct FBlueprintCatalogRecord
	{
		FString Name;
		FString GeneratedClassPath;
		FString ParentName;
		FString ParentClassPath;
		FString NativeParentClassPath;
		FString AssetPath;
	};

	TArray<FBlueprintCatalogRecord> Records;
	TSet<FTopLevelAssetPath> AddedClassPaths;
	TArray<TSharedPtr<FJsonValue>> Diagnostics;
	int32 InvalidAssetCount = 0;
	const FTopLevelAssetPath RootClassPath = RootClass->GetClassPathName();
	auto AddDiagnostic = [&Diagnostics, &InvalidAssetCount](
		const FAssetData& Asset,
		const TArray<FString>& InvalidFields)
	{
		++InvalidAssetCount;
		if (Diagnostics.Num() >= 20)
		{
			return;
		}

		TSharedPtr<FJsonObject> Diagnostic = MakeShared<FJsonObject>();
		Diagnostic->SetStringField(TEXT("asset_path"),
			Asset.PackageName.ToString() + TEXT(".") + Asset.AssetName.ToString());
		TArray<TSharedPtr<FJsonValue>> Fields;
		for (const FString& Field : InvalidFields)
		{
			Fields.Add(MakeShared<FJsonValueString>(Field));
		}
		Diagnostic->SetArrayField(TEXT("invalid_fields"), Fields);
		Diagnostics.Add(MakeShared<FJsonValueObject>(Diagnostic));
	};

	for (const FAssetData& Asset : BlueprintAssets)
	{
		if (!Asset.PackageName.ToString().StartsWith(TEXT("/Game/")))
		{
			continue;
		}

		const FAssetTagValueRef GeneratedTag = Asset.TagsAndValues.FindTag(FBlueprintTags::GeneratedClassPath);
		const FAssetTagValueRef ParentTag = Asset.TagsAndValues.FindTag(FBlueprintTags::ParentClassPath);
		const FAssetTagValueRef NativeParentTag = Asset.TagsAndValues.FindTag(FBlueprintTags::NativeParentClassPath);
		FCortexBlueprintCatalogClassPaths ClassPaths;
		TArray<FString> ParseInvalidFields;
		ParseBlueprintCatalogClassPaths(
			GeneratedTag.IsSet() ? GeneratedTag.AsString() : FString(),
			ParentTag.IsSet() ? ParentTag.AsString() : FString(),
			NativeParentTag.IsSet() ? NativeParentTag.AsString() : FString(),
			ClassPaths,
			ParseInvalidFields
		);
		const FTopLevelAssetPath& GeneratedClassPath = ClassPaths.GeneratedClassPath;
		const FTopLevelAssetPath& ParentPath = ClassPaths.ParentClassPath;
		const FTopLevelAssetPath& NativeParentPath = ClassPaths.NativeParentClassPath;
		const bool bGeneratedPathValid = GeneratedClassPath.IsValid();
		const bool bParentPathValid = ParentPath.IsValid();
		const bool bNativeParentPathValid = NativeParentPath.IsValid();

		const bool bGeneratedPathInTree = bGeneratedPathValid && DerivedClassPaths.Contains(GeneratedClassPath);
		const bool bParentPathInTree = bParentPathValid
			&& (ParentPath == RootClassPath || DerivedClassPaths.Contains(ParentPath));
		if (!bGeneratedPathInTree && !bParentPathInTree)
		{
			// A valid direct parent outside the requested tree proves the asset is
			// unrelated. Without it, missing metadata leaves membership unknown.
			if (HasUnresolvedBlueprintCatalogMembership(
				bGeneratedPathInTree,
				bParentPathValid,
				bParentPathInTree))
			{
				AddDiagnostic(Asset, ParseInvalidFields);
			}
			continue;
		}

		TArray<FString> InvalidFields;
		if (!bGeneratedPathValid || !bGeneratedPathInTree)
		{
			InvalidFields.Add(TEXT("GeneratedClassPath"));
		}
		if (!bParentPathValid || !bParentPathInTree)
		{
			InvalidFields.Add(TEXT("ParentClassPath"));
		}
		if (!bNativeParentPathValid)
		{
			InvalidFields.Add(TEXT("NativeParentClassPath"));
		}
		if (InvalidFields.Num() > 0)
		{
			AddDiagnostic(Asset, InvalidFields);
			continue;
		}

		const FString ClassName = GeneratedClassPath.GetAssetName().ToString();
		if (ClassName.StartsWith(TEXT("SKEL_")) || ClassName.StartsWith(TEXT("REINST_")))
		{
			continue;
		}
		if (AddedClassPaths.Contains(GeneratedClassPath))
		{
			continue;
		}

		FBlueprintCatalogRecord& Record = Records.AddDefaulted_GetRef();
		Record.Name = ClassName;
		Record.GeneratedClassPath = GeneratedClassPath.ToString();
		Record.ParentClassPath = ParentPath.ToString();
		Record.ParentName = ParentPath.GetAssetName().ToString();
		Record.NativeParentClassPath = NativeParentPath.ToString();
		Record.AssetPath = Asset.PackageName.ToString() + TEXT(".") + Asset.AssetName.ToString();
		AddedClassPaths.Add(GeneratedClassPath);
	}

	Records.Sort([](const FBlueprintCatalogRecord& Left, const FBlueprintCatalogRecord& Right)
	{
		const int32 AssetCompare = Left.AssetPath.Compare(Right.AssetPath, ESearchCase::IgnoreCase);
		if (AssetCompare != 0)
		{
			return AssetCompare < 0;
		}
		return Left.GeneratedClassPath.Compare(Right.GeneratedClassPath, ESearchCase::CaseSensitive) < 0;
	});

	TArray<TSharedPtr<FJsonValue>> Classes;
	Classes.Reserve(Records.Num());
	for (const FBlueprintCatalogRecord& Record : Records)
	{
		TSharedPtr<FJsonObject> ClassData = MakeShared<FJsonObject>();
		ClassData->SetStringField(TEXT("name"), Record.Name);
		ClassData->SetStringField(TEXT("type"), TEXT("blueprint"));
		ClassData->SetStringField(TEXT("generated_class_path"), Record.GeneratedClassPath);
		ClassData->SetStringField(TEXT("parent_name"), Record.ParentName);
		ClassData->SetStringField(TEXT("parent_class_path"), Record.ParentClassPath);
		ClassData->SetStringField(TEXT("native_parent_class_path"), Record.NativeParentClassPath);
		ClassData->SetStringField(TEXT("asset_path"), Record.AssetPath);
		Classes.Add(MakeShared<FJsonValueObject>(ClassData));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("complete"), InvalidAssetCount == 0);
	Data->SetNumberField(TEXT("invalid_asset_count"), InvalidAssetCount);
	Data->SetArrayField(TEXT("classes"), Classes);
	Data->SetArrayField(TEXT("diagnostics"), Diagnostics);
	Data->SetNumberField(TEXT("blueprint_count"), Records.Num());
	if (bHasResolution)
	{
		AddClassResolution(Data, Resolution);
	}
	return FCortexCommandRouter::Success(Data);
}

bool FCortexReflectOps::WriteReflectCache(
	const TSharedPtr<FJsonObject>& HierarchyData,
	const TSharedPtr<FJsonObject>& Params)
{
	if (!HierarchyData.IsValid())
	{
		return false;
	}

	const FString CacheDir = FPaths::ProjectSavedDir() / TEXT("Cortex");
	IFileManager::Get().MakeDirectory(*CacheDir, true);

	TSharedPtr<FJsonObject> Envelope = MakeShared<FJsonObject>();
	Envelope->SetStringField(TEXT("timestamp"), FDateTime::UtcNow().ToIso8601());
	Envelope->SetObjectField(TEXT("data"), HierarchyData);

	if (Params.IsValid())
	{
		Envelope->SetObjectField(TEXT("params"), Params);
	}
	else
	{
		TSharedPtr<FJsonObject> DefaultParams = MakeShared<FJsonObject>();
		DefaultParams->SetStringField(TEXT("root"), TEXT("AActor"));
		DefaultParams->SetNumberField(TEXT("depth"), 5);
		DefaultParams->SetNumberField(TEXT("max_results"), 1000);
		DefaultParams->SetBoolField(TEXT("include_engine"), false);
		Envelope->SetObjectField(TEXT("params"), DefaultParams);
	}

	FString JsonString;
	TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&JsonString);
	FJsonSerializer::Serialize(Envelope.ToSharedRef(), Writer);

	const FString CachePath = CacheDir / TEXT("reflect-cache.json");
	const FString TempPath = CachePath + TEXT(".tmp");
	if (!FFileHelper::SaveStringToFile(JsonString, *TempPath))
	{
		UE_LOG(LogCortexReflect, Warning, TEXT("Failed to write reflect cache temp file: %s"), *TempPath);
		return false;
	}

	if (!IFileManager::Get().Move(*CachePath, *TempPath, true, true))
	{
		UE_LOG(LogCortexReflect, Warning, TEXT("Failed to move reflect cache temp file: %s"), *TempPath);
		return false;
	}

	UE_LOG(LogCortexReflect, Log, TEXT("Wrote reflect cache: %s"), *CachePath);
	return true;
}

FCortexCommandResult FCortexReflectOps::ClassDetail(const TSharedPtr<FJsonObject>& Params)
{
	FString ClassName;
	if (!Params.IsValid()
		|| (!Params->TryGetStringField(TEXT("class_name"), ClassName)
			&& !Params->TryGetStringField(TEXT("root"), ClassName)))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("class_name parameter is required (alias: root)")
		);
	}

	bool bIncludeInherited = false;
	FString DetailLevel = TEXT("full");
	if (Params.IsValid())
	{
		Params->TryGetBoolField(TEXT("include_inherited"), bIncludeInherited);
		Params->TryGetStringField(TEXT("detail"), DetailLevel);
	}
	// Native implements exactly two extraction modes. A supplied level must name one of them: an
	// unknown value is refused instead of silently degrading to the full (most expensive) read.
	if (!DetailLevel.Equals(TEXT("summary"), ESearchCase::IgnoreCase)
		&& !DetailLevel.Equals(TEXT("full"), ESearchCase::IgnoreCase))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(
				TEXT("Invalid detail '%s'; expected 'summary' or 'full'"),
				*DetailLevel));
	}
	const bool bSummaryOnly = DetailLevel.Equals(TEXT("summary"), ESearchCase::IgnoreCase);

	FCortexCommandResult FindError;
	FCortexReflectClassResolution Resolution;
	UClass* Class = FindClassByName(ClassName, FindError, &Resolution);
	if (!Class)
	{
		return FindError;
	}

	TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetStringField(TEXT("name"), GetCppClassName(Class));

	// Type and asset info
	UBlueprintGeneratedClass* BPGC = Cast<UBlueprintGeneratedClass>(Class);
	if (BPGC)
	{
		Result->SetStringField(TEXT("type"), TEXT("blueprint"));
		UBlueprint* BP = Cast<UBlueprint>(BPGC->ClassGeneratedBy);
		if (BP)
		{
			Result->SetStringField(TEXT("asset_path"), BP->GetPathName());
		}
	}
	else
	{
		Result->SetStringField(TEXT("type"), TEXT("cpp"));
		FString SourcePath = Class->GetMetaData(TEXT("ModuleRelativePath"));
		if (!SourcePath.IsEmpty())
		{
			Result->SetStringField(TEXT("source_path"), SourcePath);
		}
	}

	// Parent
	if (Class->GetSuperClass())
	{
		Result->SetStringField(TEXT("parent"), GetCppClassName(Class->GetSuperClass()));
	}

	// Module
	const FString* ModuleName = Class->FindMetaData(TEXT("ModuleName"));
	if (ModuleName)
	{
		Result->SetStringField(TEXT("module"), *ModuleName);
	}

	// Interfaces
	TArray<TSharedPtr<FJsonValue>> InterfacesArray;
	for (const FImplementedInterface& Interface : Class->Interfaces)
	{
		if (Interface.Class)
		{
			InterfacesArray.Add(MakeShared<FJsonValueString>(GetCppClassName(Interface.Class)));
		}
	}
	Result->SetArrayField(TEXT("interfaces"), InterfacesArray);

	if (!bSummaryOnly)
	{
		// CDO for default values and component discovery
		UObject* CDO = Class->GetDefaultObject(false);

		// Properties
		TArray<TSharedPtr<FJsonValue>> PropertiesArray;
		for (TFieldIterator<FProperty> It(Class); It; ++It)
		{
			if (It->HasAnyPropertyFlags(CPF_Parm))
			{
				continue;
			}
			if (!bIncludeInherited && It->GetOwnerClass() != Class)
			{
				continue;
			}
			PropertiesArray.Add(MakeShared<FJsonValueObject>(SerializeProperty(*It, CDO)));
		}
		Result->SetArrayField(TEXT("properties"), PropertiesArray);

		// Functions
		TArray<TSharedPtr<FJsonValue>> FunctionsArray;
		for (TFieldIterator<UFunction> It(Class); It; ++It)
		{
			if (It->HasAnyFunctionFlags(FUNC_Delegate))
			{
				continue;
			}
			if (!bIncludeInherited && It->GetOwnerClass() != Class)
			{
				continue;
			}
			FunctionsArray.Add(MakeShared<FJsonValueObject>(SerializeFunction(*It, Class)));
		}
		Result->SetArrayField(TEXT("functions"), FunctionsArray);

		// Components (from CDO default subobjects)
		TArray<TSharedPtr<FJsonValue>> ComponentsArray;
		if (CDO)
		{
			TArray<UObject*> DefaultSubobjects;
			CDO->GetDefaultSubobjects(DefaultSubobjects);
			for (UObject* Subobj : DefaultSubobjects)
			{
				if (UActorComponent* Comp = Cast<UActorComponent>(Subobj))
				{
					TSharedPtr<FJsonObject> CompObj = MakeShared<FJsonObject>();
					CompObj->SetStringField(TEXT("name"), Comp->GetName());
					CompObj->SetStringField(TEXT("type"), GetCppClassName(Comp->GetClass()));
					ComponentsArray.Add(MakeShared<FJsonValueObject>(CompObj));
				}
			}
		}
		else
		{
			Result->SetBoolField(TEXT("cdo_unavailable"), true);
		}

		// For BPs, also walk SCS nodes for BP-added components
		if (BPGC)
		{
			UBlueprint* BP = Cast<UBlueprint>(BPGC->ClassGeneratedBy);
			if (BP && BP->SimpleConstructionScript)
			{
				const TArray<USCS_Node*>& AllNodes = BP->SimpleConstructionScript->GetAllNodes();
				for (const USCS_Node* Node : AllNodes)
				{
					if (Node && Node->ComponentClass)
					{
						TSharedPtr<FJsonObject> CompObj = MakeShared<FJsonObject>();
						CompObj->SetStringField(TEXT("name"), Node->GetVariableName().ToString());
						CompObj->SetStringField(TEXT("type"), GetCppClassName(Node->ComponentClass));
						ComponentsArray.Add(MakeShared<FJsonValueObject>(CompObj));
					}
				}
			}
		}
		Result->SetArrayField(TEXT("components"), ComponentsArray);
	}

	// Blueprint children count
	TArray<UClass*> DerivedClasses;
	GetDerivedClasses(Class, DerivedClasses, false);
	int32 BPChildCount = 0;
	for (UClass* Derived : DerivedClasses)
	{
		if (Cast<UBlueprintGeneratedClass>(Derived) && !IsEditorInternalReflectClass(Derived))
		{
			BPChildCount++;
		}
	}
	Result->SetNumberField(TEXT("blueprint_children_count"), BPChildCount);
	AddClassResolution(Result, Resolution);

	return FCortexCommandRouter::Success(Result);
}

FCortexCommandResult FCortexReflectOps::FindOverrides(const TSharedPtr<FJsonObject>& Params)
{
	FString ClassName;
	if (!Params.IsValid()
		|| (!Params->TryGetStringField(TEXT("class_name"), ClassName)
			&& !Params->TryGetStringField(TEXT("root"), ClassName)))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("class_name parameter is required (alias: root)")
		);
	}

	FCortexCommandResult FindError;
	FCortexReflectClassResolution Resolution;
	UClass* ParentClass = FindClassByName(ClassName, FindError, &Resolution);
	if (!ParentClass)
	{
		return FindError;
	}

	// An interface has no derived classes; its implementing Blueprints are what a caller means by overrides.
	if (ParentClass->HasAnyClassFlags(CLASS_Interface))
	{
		return FCortexReflectInterfaceOps::FindOverridesOfInterface(Params, ParentClass);
	}

	int32 Depth = 2;
	Params->TryGetNumberField(TEXT("depth"), Depth);

	int32 Limit = 20;
	Params->TryGetNumberField(TEXT("limit"), Limit);

	// Collect parent's function names for override detection
	TSet<FName> ParentFunctions;
	for (TFieldIterator<UFunction> It(ParentClass); It; ++It)
	{
		ParentFunctions.Add(It->GetFName());
	}

	TArray<UClass*> AllDerived;
	GetDerivedClasses(ParentClass, AllDerived, true);

	TArray<TSharedPtr<FJsonValue>> ChildrenArray;
	int32 TotalOverrides = 0;
	TMap<FString, int32> OverrideCount;

	for (UClass* DerivedClass : AllDerived)
	{
		if (ChildrenArray.Num() >= Limit)
		{
			break;
		}

		UBlueprintGeneratedClass* BPGC = Cast<UBlueprintGeneratedClass>(DerivedClass);
		if (!BPGC)
		{
			continue;
		}

		// Filter out skeleton classes (SKEL_ prefix) — only compiled Blueprint classes
		if (DerivedClass->GetName().StartsWith(TEXT("SKEL_")))
		{
			continue;
		}

		// Check depth
		int32 ClassDepth = 0;
		UClass* Walker = DerivedClass;
		while (Walker && Walker != ParentClass)
		{
			ClassDepth++;
			Walker = Walker->GetSuperClass();
		}
		if (ClassDepth > Depth)
		{
			continue;
		}

		UBlueprint* BP = Cast<UBlueprint>(BPGC->ClassGeneratedBy);
		if (!BP)
		{
			continue;
		}

		TSharedPtr<FJsonObject> ChildObj = MakeShared<FJsonObject>();
		ChildObj->SetStringField(TEXT("name"), BP->GetName());
		ChildObj->SetStringField(TEXT("type"), TEXT("blueprint"));

		TArray<TSharedPtr<FJsonValue>> OverriddenFuncs;
		TArray<TSharedPtr<FJsonValue>> OverriddenEvents;
		TArray<TSharedPtr<FJsonValue>> CustomFuncs;
		TArray<TSharedPtr<FJsonValue>> CustomVars;

		// Use GetOwnerClass() filter for own-class functions
		for (TFieldIterator<UFunction> It(DerivedClass); It; ++It)
		{
			const UFunction* Func = *It;
			if (Func->GetOwnerClass() != DerivedClass)
			{
				continue;
			}

			if (ParentFunctions.Contains(Func->GetFName()))
			{
				// Find which ancestor declares this function via GetOwnerClass()
				UFunction* DeclaredFunc = ParentClass->FindFunctionByName(Func->GetFName());
				FString DefinedIn = DeclaredFunc
					? DeclaredFunc->GetOwnerClass()->GetName()
					: ParentClass->GetName();

				TSharedPtr<FJsonObject> OverrideEntry = MakeShared<FJsonObject>();
				OverrideEntry->SetStringField(TEXT("name"), Func->GetName());
				OverrideEntry->SetStringField(TEXT("defined_in"), DefinedIn);

				if (Func->HasAnyFunctionFlags(FUNC_BlueprintEvent))
				{
					OverriddenEvents.Add(MakeShared<FJsonValueObject>(OverrideEntry));
				}
				else
				{
					OverriddenFuncs.Add(MakeShared<FJsonValueObject>(OverrideEntry));
				}
				TotalOverrides++;

				int32& Count = OverrideCount.FindOrAdd(Func->GetName());
				Count++;
			}
			else
			{
				CustomFuncs.Add(MakeShared<FJsonValueString>(Func->GetName()));
			}
		}

		// Custom variables (own class only)
		for (TFieldIterator<FProperty> It(DerivedClass); It; ++It)
		{
			if (It->GetOwnerClass() == DerivedClass && !It->HasAnyPropertyFlags(CPF_Parm))
			{
				CustomVars.Add(MakeShared<FJsonValueString>(It->GetName()));
			}
		}

		ChildObj->SetArrayField(TEXT("overridden_functions"), OverriddenFuncs);
		ChildObj->SetArrayField(TEXT("overridden_events"), OverriddenEvents);
		ChildObj->SetArrayField(TEXT("custom_functions"), CustomFuncs);
		ChildObj->SetArrayField(TEXT("custom_variables"), CustomVars);

		ChildrenArray.Add(MakeShared<FJsonValueObject>(ChildObj));
	}

	// Find most overridden function
	FString MostOverridden;
	int32 MaxOverrides = 0;
	for (const auto& Pair : OverrideCount)
	{
		if (Pair.Value > MaxOverrides)
		{
			MaxOverrides = Pair.Value;
			MostOverridden = Pair.Key;
		}
	}

	TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetStringField(TEXT("class_name"), GetCppClassName(ParentClass));
	Result->SetArrayField(TEXT("children"), ChildrenArray);
	Result->SetNumberField(TEXT("total_overrides"), TotalOverrides);
	if (!MostOverridden.IsEmpty())
	{
		Result->SetStringField(TEXT("most_overridden"), MostOverridden);
	}
	AddClassResolution(Result, Resolution);

	return FCortexCommandRouter::Success(Result);
}

namespace
{
	/** One class member a Property Access path segment resolved to. */
	struct FPropertyAccessMember
	{
		FName Name;
		const UClass* FunctionOwner = nullptr;
		const UClass* PropertyOwner = nullptr;
	};

	/** `Name` or `Name[N]`: the lookup name without the optional array index. */
	FString GetPropertyAccessSegmentName(const FString& Segment)
	{
		int32 Bracket = INDEX_NONE;
		return Segment.FindChar(TEXT('['), Bracket) ? Segment.Left(Bracket) : Segment;
	}

	/** The struct/class the next path segment resolves against, or null when the value has no traversable members. */
	const UStruct* GetPropertyAccessContinuation(const FProperty* Property, const bool bIndexed)
	{
		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			if (!bIndexed)
			{
				return nullptr;
			}
			Property = ArrayProperty->Inner;
		}
		if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			return ObjectProperty->PropertyClass;
		}
		if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			return StructProperty->Struct;
		}
		return nullptr;
	}

	/**
	 * Walks a Property Access path from Scope the way the engine resolver does: a property or a zero-parameter,
	 * single-return getter function per segment, continuing from the property type or the getter's return value.
	 * Every member the path reaches is recorded so the caller can compare its owning class with the queried symbol.
	 */
	void ResolvePropertyAccessMembers(const UStruct* Scope, const TArray<FString>& Path, TArray<FPropertyAccessMember>& OutMembers)
	{
		for (const FString& Segment : Path)
		{
			const FString Name = GetPropertyAccessSegmentName(Segment);
			if (!Scope || Name.IsEmpty())
			{
				return;
			}

			const FName MemberName(*Name);
			if (const FProperty* Property = Scope->FindPropertyByName(MemberName))
			{
				FPropertyAccessMember& Member = OutMembers.AddDefaulted_GetRef();
				Member.Name = MemberName;
				Member.PropertyOwner = Property->GetOwnerClass();
				Scope = GetPropertyAccessContinuation(Property, Segment.Contains(TEXT("[")));
				continue;
			}
			if (const UFunction* Function = FindUFieldOrFProperty<UFunction>(Scope, MemberName))
			{
				if (Function->NumParms != 1 || Function->GetReturnProperty() == nullptr)
				{
					return;
				}
				FPropertyAccessMember& Member = OutMembers.AddDefaulted_GetRef();
				Member.Name = MemberName;
				Member.FunctionOwner = Function->GetOwnerClass();
				// A getter may return an array; the segment's own index unwraps it for the next segment,
				// exactly as the engine resolver does.
				Scope = GetPropertyAccessContinuation(Function->GetReturnProperty(), Segment.Contains(TEXT("[")));
				continue;
			}
			return;
		}
	}

	/** The path of a Property Access node; false for any other node class or an empty path. */
	bool GetPropertyAccessPath(const UEdGraphNode* Node, TArray<FString>& OutPath)
	{
		static TWeakObjectPtr<UClass> CachedNodeClass;
		if (!CachedNodeClass.IsValid())
		{
			CachedNodeClass = FindObject<UClass>(nullptr, TEXT("/Script/PropertyAccessNode.K2Node_PropertyAccess"));
		}
		const UClass* NodeClass = CachedNodeClass.Get();
		if (!Node || !NodeClass || !Node->IsA(NodeClass))
		{
			return false;
		}
		const FArrayProperty* PathProperty = FindFProperty<FArrayProperty>(NodeClass, TEXT("Path"));
		if (!PathProperty || !CastField<FStrProperty>(PathProperty->Inner))
		{
			return false;
		}
		OutPath = *PathProperty->ContainerPtrToValuePtr<TArray<FString>>(Node);
		return OutPath.Num() > 0;
	}

	/** A member belongs to the queried symbol when either class is an ancestor of the other. */
	bool IsSymbolOwnerMatch(const UClass* MemberOwner, const UClass* AuthoritativeOwner)
	{
		const UClass* Normalized = MemberOwner ? MemberOwner->GetAuthoritativeClass() : nullptr;
		return Normalized != nullptr
			&& (Normalized->IsChildOf(AuthoritativeOwner) || AuthoritativeOwner->IsChildOf(Normalized));
	}
}

FCortexCommandResult FCortexReflectOps::FindUsages(const TSharedPtr<FJsonObject>& Params)
{
	FString SymbolName;
	FString ClassName;
	TArray<FString> MissingParams;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("symbol"), SymbolName) || SymbolName.IsEmpty())
	{
		MissingParams.Add(TEXT("symbol (string)"));
	}
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("class_name"), ClassName) || ClassName.IsEmpty())
	{
		MissingParams.Add(TEXT("class_name (string)"));
	}
	if (MissingParams.Num() == 1)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Missing required param: %s"), *MissingParams[0]));
	}
	if (MissingParams.Num() > 1)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Missing required params: %s"), *FString::Join(MissingParams, TEXT(", "))));
	}

	FCortexCommandResult FindError;
	FCortexReflectClassResolution Resolution;
	UClass* OwnerClass = FindClassByName(ClassName, FindError, &Resolution);
	if (!OwnerClass)
	{
		return FindError;
	}

	// Verify symbol exists on the class
	FName SymbolFName(*SymbolName);
	const UClass* AuthoritativeOwner = OwnerClass->GetAuthoritativeClass();
	bool bIsProperty = OwnerClass->FindPropertyByName(SymbolFName) != nullptr;
	bool bIsFunction = OwnerClass->FindFunctionByName(SymbolFName) != nullptr;

	if (!bIsProperty && !bIsFunction)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SymbolNotFound,
			FString::Printf(TEXT("Symbol '%s' not found on class '%s'"),
				*SymbolName, *OwnerClass->GetName())
		);
	}

	FString Scope = TEXT("all");
	Params->TryGetStringField(TEXT("scope"), Scope);
	if (Scope != TEXT("all") && Scope != TEXT("derived"))
	{
		Scope = TEXT("all");
	}

	bool bDeepScan = false;
	Params->TryGetBoolField(TEXT("deep_scan"), bDeepScan);

	bool bIncludeTypeReferences = true;
	if (Params->HasField(TEXT("include_type_references"))
		&& !Params->TryGetBoolField(TEXT("include_type_references"), bIncludeTypeReferences))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("include_type_references must be a boolean"));
	}

	FString PathFilter;
	Params->TryGetStringField(TEXT("path_filter"), PathFilter);

	int32 Limit = 20;
	Params->TryGetNumberField(TEXT("limit"), Limit);

	int32 MaxBlueprints = 50;
	Params->TryGetNumberField(TEXT("max_blueprints"), MaxBlueprints);
	if (MaxBlueprints <= 0)
	{
		MaxBlueprints = 50;
	}

	IAssetRegistry& AssetRegistry =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();

	TMap<FString, UBlueprint*> LoadedBlueprintsByPath;
	TMap<FString, FString> UnloadedBlueprintObjectPaths;

	auto AddLoadedBlueprint = [&LoadedBlueprintsByPath, &PathFilter](UBlueprint* Blueprint)
	{
		if (!Blueprint)
		{
			return;
		}

		const FString AssetPath = Blueprint->GetPathName();
		if (!PathFilter.IsEmpty() && !AssetPath.StartsWith(PathFilter))
		{
			return;
		}

		LoadedBlueprintsByPath.FindOrAdd(AssetPath, Blueprint);
	};

	// Widget, Anim and every other Blueprint subclass carry the same graphs; an exact UBlueprint class match silently
	// dropped them (they were not even counted as not scanned). Level script Blueprints stay out of scope.
	TSet<FTopLevelAssetPath> BlueprintClassPaths;
	AssetRegistry.GetDerivedClassNames({UBlueprint::StaticClass()->GetClassPathName()}, {}, BlueprintClassPaths);
	BlueprintClassPaths.Add(UBlueprint::StaticClass()->GetClassPathName());
	BlueprintClassPaths.Remove(ULevelScriptBlueprint::StaticClass()->GetClassPathName());

	auto AddBlueprintAsset = [
		&LoadedBlueprintsByPath,
		&UnloadedBlueprintObjectPaths,
		&PathFilter,
		&BlueprintClassPaths
	](const FAssetData& Asset)
	{
		if (!Asset.IsValid())
		{
			return;
		}

		if (!BlueprintClassPaths.Contains(Asset.AssetClassPath))
		{
			return;
		}

		const FString PackagePath = Asset.PackageName.ToString();
		if (!PathFilter.IsEmpty() && !PackagePath.StartsWith(PathFilter))
		{
			return;
		}

		const FString ObjectPath = Asset.GetSoftObjectPath().ToString();
		UBlueprint* LoadedBlueprint = FindObject<UBlueprint>(nullptr, *ObjectPath);
		if (LoadedBlueprint)
		{
			LoadedBlueprintsByPath.FindOrAdd(LoadedBlueprint->GetPathName(), LoadedBlueprint);
			return;
		}

		UnloadedBlueprintObjectPaths.FindOrAdd(PackagePath, ObjectPath);
	};

	const bool bOwnerIsInterface = OwnerClass->HasAnyClassFlags(CLASS_Interface);

	// The declaring package is the finest dependency granularity the Asset Registry exposes (UE 5.8 has no class
	// category). Candidates the registry knows reference it are the plausible callers, so they are inspected before
	// candidates reached only through the derived-class fallback.
	const FString OwnerPackagePath = OwnerClass->GetOutermost()->GetName();
	TArray<FAssetDependency> OwnerPackageReferencers;
	AssetRegistry.GetReferencers(
		FAssetIdentifier(FName(*OwnerPackagePath)),
		OwnerPackageReferencers,
		UE::AssetRegistry::EDependencyCategory::Package
	);
	TSet<FString> OwnerReferencerPackages;
	OwnerReferencerPackages.Reserve(OwnerPackageReferencers.Num());
	for (const FAssetDependency& Referencer : OwnerPackageReferencers)
	{
		const FString ReferencerPackage = Referencer.AssetId.PackageName.ToString();
		if (!ReferencerPackage.IsEmpty())
		{
			OwnerReferencerPackages.Add(ReferencerPackage);
		}
	}

	if (Scope == TEXT("derived"))
	{
		// Existing behavior: derive from owner class then enrich with Asset Registry candidates.
		TArray<UClass*> DerivedClasses;
		GetDerivedClasses(OwnerClass, DerivedClasses, true);
		for (UClass* DerivedClass : DerivedClasses)
		{
			if (UBlueprintGeneratedClass* BlueprintClass = Cast<UBlueprintGeneratedClass>(DerivedClass))
			{
				AddLoadedBlueprint(Cast<UBlueprint>(BlueprintClass->ClassGeneratedBy));
			}
		}

		FARFilter Filter;
		Filter.ClassPaths.Add(UBlueprint::StaticClass()->GetClassPathName());
		Filter.bRecursiveClasses = true;
		if (!PathFilter.IsEmpty())
		{
			Filter.PackagePaths.Add(FName(*PathFilter));
			Filter.bRecursivePaths = true;
		}

		TArray<FAssetData> Assets;
		AssetRegistry.GetAssets(Filter, Assets);
		for (const FAssetData& Asset : Assets)
		{
			// An interface has no Blueprint subclasses: its "derived" Blueprints are the ones that implement it.
			if (bOwnerIsInterface && FCortexReflectInterfaceOps::TagImplementsInterface(Asset, OwnerClass))
			{
				AddBlueprintAsset(Asset);
				continue;
			}

			const FAssetTagValueRef ParentTag = Asset.TagsAndValues.FindTag("NativeParentClass");
			if (!ParentTag.IsSet())
			{
				continue;
			}

			const FString NativeParentPath = ParentTag.AsString();
			UClass* NativeParent = FindObject<UClass>(nullptr, *NativeParentPath);
			if (NativeParent && NativeParent->IsChildOf(OwnerClass))
			{
				AddBlueprintAsset(Asset);
			}
		}
	}
	else
	{
		// Expanded behavior: scan all Blueprint packages that reference the owner class package.
		for (const FAssetDependency& Referencer : OwnerPackageReferencers)
		{
			const FString ReferencerPackagePath = Referencer.AssetId.PackageName.ToString();
			if (ReferencerPackagePath.IsEmpty())
			{
				continue;
			}

			TArray<FAssetData> AssetsInPackage;
			AssetRegistry.GetAssetsByPackageName(FName(*ReferencerPackagePath), AssetsInPackage, true);
			for (const FAssetData& PackageAsset : AssetsInPackage)
			{
				AddBlueprintAsset(PackageAsset);
			}
		}

		// Keep loaded child blueprints in candidate set even if referencer tags are incomplete.
		TArray<UClass*> DerivedClasses;
		GetDerivedClasses(OwnerClass, DerivedClasses, true);
		for (UClass* DerivedClass : DerivedClasses)
		{
			if (UBlueprintGeneratedClass* BlueprintClass = Cast<UBlueprintGeneratedClass>(DerivedClass))
			{
				AddLoadedBlueprint(Cast<UBlueprint>(BlueprintClass->ClassGeneratedBy));
			}
		}
	}

	TArray<TSharedPtr<FJsonValue>> UsagesArray;
	int32 TotalUsages = 0;
	int32 TotalMemberUsages = 0;
	int32 TotalTypeReferences = 0;
	int32 BlueprintsScanned = 0;
	TSet<FString> NotScannedPathSet;

	auto AddNotScannedPath = [&NotScannedPathSet](const FString& AssetPath)
	{
		if (!AssetPath.IsEmpty())
		{
			NotScannedPathSet.Add(AssetPath);
		}
	};

	auto ScanBlueprintForUsages = [
		OwnerClass,
		AuthoritativeOwner,
		bIsProperty,
		bIsFunction,
		bIncludeTypeReferences,
		SymbolFName
	](UBlueprint* Blueprint)
	{
		TArray<TSharedPtr<FJsonValue>> ReferenceResults;
		if (!Blueprint)
		{
			return ReferenceResults;
		}

		// Variable references resolve against the compiled class; Property Access paths resolve against the
		// skeleton class, which is what the node and its editor resolver use.
		const UClass* const SelfScope = Blueprint->GeneratedClass ? Blueprint->GeneratedClass : Blueprint->SkeletonGeneratedClass;
		const UClass* const PropertyAccessScope = Blueprint->SkeletonGeneratedClass ? Blueprint->SkeletonGeneratedClass : Blueprint->GeneratedClass;

		TArray<UEdGraph*> AllGraphs;
		Blueprint->GetAllGraphs(AllGraphs);

		for (UEdGraph* Graph : AllGraphs)
		{
			if (!Graph)
			{
				continue;
			}

			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (!Node)
				{
					continue;
				}

				if (bIsProperty)
				{
					UK2Node_Variable* VarNode = Cast<UK2Node_Variable>(Node);
					// Matched by the member's resolved owner, never by name alone: an unrelated Blueprint's own
					// same-named variable is not a usage of the queried class's variable.
					if (VarNode
						&& VarNode->VariableReference.GetMemberName() == SymbolFName
						&& IsSymbolOwnerMatch(CortexReflectNodeRefs::GetVariableMemberOwner(VarNode, SelfScope), AuthoritativeOwner))
					{
						TSharedPtr<FJsonObject> RefObj = MakeShared<FJsonObject>();
						RefObj->SetStringField(TEXT("context"), Graph->GetName());

						if (VarNode->IsA<UK2Node_VariableGet>())
						{
							RefObj->SetStringField(TEXT("type"), TEXT("read"));
							RefObj->SetStringField(TEXT("kind"), TEXT("member"));
							RefObj->SetStringField(TEXT("node_class"), TEXT("UK2Node_VariableGet"));
							ReferenceResults.Add(MakeShared<FJsonValueObject>(RefObj));
						}
						else if (VarNode->IsA<UK2Node_VariableSet>())
						{
							RefObj->SetStringField(TEXT("type"), TEXT("write"));
							RefObj->SetStringField(TEXT("kind"), TEXT("member"));
							RefObj->SetStringField(TEXT("node_class"), TEXT("UK2Node_VariableSet"));
							ReferenceResults.Add(MakeShared<FJsonValueObject>(RefObj));
						}
					}

					// A multicast-delegate node names the delegate property itself. Bind/Unbind/Clear/Call
					// nodes are member usages of a dispatcher; missing them under-reports a removal scan.
					const UK2Node_BaseMCDelegate* DelegateNode = Cast<UK2Node_BaseMCDelegate>(Node);
					if (DelegateNode
						&& DelegateNode->GetPropertyName() == SymbolFName
						&& IsSymbolOwnerMatch(
							CortexReflectNodeRefs::GetDelegateMemberOwner(DelegateNode, SelfScope),
							AuthoritativeOwner))
					{
						FString DelegateUsageType;
						if (DelegateNode->IsA<UK2Node_RemoveDelegate>())
						{
							DelegateUsageType = TEXT("unbind");
						}
						else if (DelegateNode->IsA<UK2Node_ClearDelegate>())
						{
							DelegateUsageType = TEXT("clear");
						}
						else if (DelegateNode->IsA<UK2Node_CallDelegate>())
						{
							DelegateUsageType = TEXT("call");
						}
						else
						{
							// UK2Node_AddDelegate and its UK2Node_AssignDelegate subclass.
							DelegateUsageType = TEXT("bind");
						}

						TSharedPtr<FJsonObject> RefObj = MakeShared<FJsonObject>();
						RefObj->SetStringField(TEXT("context"), Graph->GetName());
						RefObj->SetStringField(TEXT("type"), DelegateUsageType);
						RefObj->SetStringField(TEXT("kind"), TEXT("member"));
						RefObj->SetStringField(TEXT("node_class"), CortexReflectNodeRefs::GetNodeClassLabel(DelegateNode));
						ReferenceResults.Add(MakeShared<FJsonValueObject>(RefObj));
					}
				}

				if (bIsFunction)
				{
					const UK2Node_CallFunction* CallNode = Cast<UK2Node_CallFunction>(Node);
					// Matched by the member's resolved owner, never by name alone: a same-named function on an unrelated class is not a usage.
					const UClass* MemberOwner = (CallNode && CallNode->FunctionReference.GetMemberName() == SymbolFName)
						? CortexReflectNodeRefs::GetCallMemberOwner(CallNode, SelfScope)
						: nullptr;
					if (IsSymbolOwnerMatch(MemberOwner, AuthoritativeOwner))
					{
						TSharedPtr<FJsonObject> RefObj = MakeShared<FJsonObject>();
						RefObj->SetStringField(TEXT("context"), Graph->GetName());
						RefObj->SetStringField(TEXT("type"), CallNode->IsA<UK2Node_Message>() ? TEXT("message") : TEXT("call"));
						RefObj->SetStringField(TEXT("kind"), TEXT("member"));
						RefObj->SetStringField(TEXT("node_class"), CortexReflectNodeRefs::GetNodeClassLabel(CallNode));
						ReferenceResults.Add(MakeShared<FJsonValueObject>(RefObj));
					}
				}

				if (bIsProperty || bIsFunction)
				{
					// Property Access paths (Animation Blueprints) carry getter calls and member reads that are not
					// their own node class. Resolve the path and report the segment that names the queried symbol.
					TArray<FString> PropertyAccessPath;
					TArray<FPropertyAccessMember> PropertyAccessMembers;
					if (GetPropertyAccessPath(Node, PropertyAccessPath))
					{
						ResolvePropertyAccessMembers(PropertyAccessScope, PropertyAccessPath, PropertyAccessMembers);
					}
					for (const FPropertyAccessMember& Member : PropertyAccessMembers)
					{
						if (Member.Name != SymbolFName)
						{
							continue;
						}
						const bool bFunctionMatch = bIsFunction && IsSymbolOwnerMatch(Member.FunctionOwner, AuthoritativeOwner);
						const bool bPropertyMatch = bIsProperty && IsSymbolOwnerMatch(Member.PropertyOwner, AuthoritativeOwner);
						if (!bFunctionMatch && !bPropertyMatch)
						{
							continue;
						}
						TSharedPtr<FJsonObject> RefObj = MakeShared<FJsonObject>();
						RefObj->SetStringField(TEXT("context"), Graph->GetName());
						RefObj->SetStringField(TEXT("type"), bFunctionMatch ? TEXT("call") : TEXT("read"));
						RefObj->SetStringField(TEXT("kind"), TEXT("member"));
						RefObj->SetStringField(TEXT("node_class"), TEXT("UK2Node_PropertyAccess"));
						RefObj->SetStringField(TEXT("path"), FString::Join(PropertyAccessPath, TEXT(".")));
						ReferenceResults.Add(MakeShared<FJsonValueObject>(RefObj));
						break;
					}
				}

				if (bIncludeTypeReferences)
				{
					const UClass* CastTarget = CortexReflectNodeRefs::GetCastTargetClass(Node);
					if (CastTarget && CastTarget->IsChildOf(OwnerClass))
					{
						TSharedPtr<FJsonObject> RefObj = MakeShared<FJsonObject>();
						RefObj->SetStringField(TEXT("context"), Graph->GetName());
						RefObj->SetStringField(TEXT("type"), TEXT("cast"));
						RefObj->SetStringField(TEXT("kind"), TEXT("type"));
						RefObj->SetStringField(TEXT("node_class"), TEXT("UK2Node_DynamicCast"));
						ReferenceResults.Add(MakeShared<FJsonValueObject>(RefObj));
					}

					const UClass* SpawnClass = CortexReflectNodeRefs::GetSpawnedClass(Node);
					if (SpawnClass && SpawnClass->IsChildOf(OwnerClass))
					{
						TSharedPtr<FJsonObject> RefObj = MakeShared<FJsonObject>();
						RefObj->SetStringField(TEXT("context"), Graph->GetName());
						RefObj->SetStringField(TEXT("type"), TEXT("spawn"));
						RefObj->SetStringField(TEXT("kind"), TEXT("type"));
						RefObj->SetStringField(TEXT("node_class"), TEXT("UK2Node_SpawnActorFromClass"));
						ReferenceResults.Add(MakeShared<FJsonValueObject>(RefObj));
					}
				}
			}
		}

		if (bIncludeTypeReferences)
		{
			if (USimpleConstructionScript* SCS = Blueprint->SimpleConstructionScript)
			{
				for (USCS_Node* SCSNode : SCS->GetAllNodes())
			{
				if (!SCSNode || !SCSNode->ComponentClass)
				{
					continue;
				}

				if (SCSNode->ComponentClass->IsChildOf(OwnerClass))
				{
					TSharedPtr<FJsonObject> RefObj = MakeShared<FJsonObject>();
					RefObj->SetStringField(TEXT("context"), TEXT("SimpleConstructionScript"));
					RefObj->SetStringField(TEXT("type"), TEXT("component"));
					RefObj->SetStringField(TEXT("kind"), TEXT("type"));
					RefObj->SetStringField(TEXT("node_class"), TEXT("USCS_Node"));
					ReferenceResults.Add(MakeShared<FJsonValueObject>(RefObj));
				}
			}
			}
		}

		return ReferenceResults;
	};

	struct FUsageCandidate
	{
		FString ObjectPath;
		FString PackagePath;
		UBlueprint* LoadedBlueprint = nullptr;
		bool bOwnerPackageReferencer = false;
	};

	TArray<FUsageCandidate> Candidates;
	Candidates.Reserve(LoadedBlueprintsByPath.Num() + UnloadedBlueprintObjectPaths.Num());
	for (const TPair<FString, UBlueprint*>& Pair : LoadedBlueprintsByPath)
	{
		FUsageCandidate Candidate;
		Candidate.ObjectPath = Pair.Key;
		Candidate.PackagePath = Pair.Value ? Pair.Value->GetOutermost()->GetName() : FString();
		Candidate.LoadedBlueprint = Pair.Value;
		Candidate.bOwnerPackageReferencer = OwnerReferencerPackages.Contains(Candidate.PackagePath);
		Candidates.Add(MoveTemp(Candidate));
	}
	for (const TPair<FString, FString>& Pair : UnloadedBlueprintObjectPaths)
	{
		FUsageCandidate Candidate;
		Candidate.PackagePath = Pair.Key;
		Candidate.ObjectPath = Pair.Value;
		Candidate.bOwnerPackageReferencer = OwnerReferencerPackages.Contains(Candidate.PackagePath);
		Candidates.Add(MoveTemp(Candidate));
	}

	// Referencers of the declaring package first (they can contain the call), then loaded candidates (no load cost),
	// then lexical object path so repeated calls are deterministic.
	Candidates.Sort([](const FUsageCandidate& A, const FUsageCandidate& B)
	{
		if (A.bOwnerPackageReferencer != B.bOwnerPackageReferencer)
		{
			return A.bOwnerPackageReferencer;
		}
		const bool bALoaded = A.LoadedBlueprint != nullptr;
		const bool bBLoaded = B.LoadedBlueprint != nullptr;
		if (bALoaded != bBLoaded)
		{
			return bALoaded;
		}
		return A.ObjectPath < B.ObjectPath;
	});

	int32 BudgetSkipped = 0;
	int32 UnloadedSkipped = 0;
	int32 UnavailableSkipped = 0;

	for (const FUsageCandidate& Candidate : Candidates)
	{
		UBlueprint* Blueprint = Candidate.LoadedBlueprint;
		if (!Blueprint && !bDeepScan)
		{
			// Only deep_scan can inspect an unloaded candidate: once the budget is spent it is still the budget that
			// would inspect a loaded one, but this candidate stays unscanned either way, so do not blame the budget.
			AddNotScannedPath(Candidate.ObjectPath);
			++UnloadedSkipped;
			continue;
		}

		if (BlueprintsScanned >= MaxBlueprints)
		{
			AddNotScannedPath(Candidate.ObjectPath);
			++BudgetSkipped;
			continue;
		}

		if (!Blueprint)
		{
			if (Candidate.ObjectPath.IsEmpty())
			{
				AddNotScannedPath(Candidate.ObjectPath);
				++UnavailableSkipped;
				continue;
			}

			const FString LoadPackagePath = FPackageName::ObjectPathToPackageName(Candidate.ObjectPath);
			if (!FindPackage(nullptr, *LoadPackagePath) && !FPackageName::DoesPackageExist(LoadPackagePath))
			{
				AddNotScannedPath(Candidate.ObjectPath);
				++UnavailableSkipped;
				continue;
			}

			Blueprint = LoadObject<UBlueprint>(nullptr, *Candidate.ObjectPath);
			if (!Blueprint)
			{
				AddNotScannedPath(Candidate.ObjectPath);
				++UnavailableSkipped;
				continue;
			}
		}

		TArray<TSharedPtr<FJsonValue>> ReferencesArray = ScanBlueprintForUsages(Blueprint);
		BlueprintsScanned++;

		if (ReferencesArray.Num() > 0 && UsagesArray.Num() < Limit)
		{
			TSharedPtr<FJsonObject> UsageObj = MakeShared<FJsonObject>();
			UsageObj->SetStringField(TEXT("class_name"), Blueprint->GetName());
			UsageObj->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
			UsageObj->SetArrayField(TEXT("references"), ReferencesArray);
			UsageObj->SetNumberField(TEXT("total_count"), ReferencesArray.Num());
			UsagesArray.Add(MakeShared<FJsonValueObject>(UsageObj));
			TotalUsages += ReferencesArray.Num();
			for (const TSharedPtr<FJsonValue>& ReferenceValue : ReferencesArray)
			{
				FString Kind;
				const TSharedPtr<FJsonObject> Reference = ReferenceValue.IsValid() ? ReferenceValue->AsObject() : nullptr;
				if (Reference.IsValid() && Reference->TryGetStringField(TEXT("kind"), Kind) && Kind == TEXT("type"))
				{
					++TotalTypeReferences;
				}
				else
				{
					++TotalMemberUsages;
				}
			}
		}
	}

	TArray<FString> NotScannedPaths;
	NotScannedPaths.Reserve(NotScannedPathSet.Num());
	for (const FString& NotScannedPath : NotScannedPathSet)
	{
		NotScannedPaths.Add(NotScannedPath);
	}
	NotScannedPaths.Sort();

	int32 NotScannedLimit = 20;
	Params->TryGetNumberField(TEXT("not_scanned_limit"), NotScannedLimit);
	if (NotScannedLimit <= 0)
	{
		NotScannedLimit = 20;
	}

	const int32 ListedNotScanned = FMath::Min(NotScannedPaths.Num(), NotScannedLimit);
	TArray<TSharedPtr<FJsonValue>> NotScannedPathValues;
	NotScannedPathValues.Reserve(ListedNotScanned);
	for (int32 Index = 0; Index < ListedNotScanned; ++Index)
	{
		NotScannedPathValues.Add(MakeShared<FJsonValueString>(NotScannedPaths[Index]));
	}

	TSharedPtr<FJsonObject> NotScannedObj = MakeShared<FJsonObject>();
	NotScannedObj->SetNumberField(TEXT("count"), NotScannedPaths.Num());
	NotScannedObj->SetArrayField(TEXT("paths"), NotScannedPathValues);
	NotScannedObj->SetBoolField(TEXT("paths_truncated"), NotScannedPaths.Num() > ListedNotScanned);

	const int32 NotScannedCount = NotScannedPaths.Num();
	FString CoverageMessage;
	if (NotScannedCount > 0)
	{
		TArray<FString> MessageParts;
		MessageParts.Add(FString::Printf(
			TEXT("Scanned %d of %d candidate Blueprints; the result is not exhaustive."),
			BlueprintsScanned, BlueprintsScanned + NotScannedCount));
		if (BudgetSkipped > 0)
		{
			MessageParts.Add(FString::Printf(
				TEXT("%d were skipped by max_blueprints=%d; raise max_blueprints or narrow the candidates with path_filter."),
				BudgetSkipped, MaxBlueprints));
		}
		if (UnloadedSkipped > 0)
		{
			MessageParts.Add(FString::Printf(
				TEXT("%d unloaded Blueprints were skipped; pass deep_scan=true to inspect them."),
				UnloadedSkipped));
		}
		if (UnavailableSkipped > 0)
		{
			MessageParts.Add(FString::Printf(
				TEXT("%d could not be inspected (missing package or load failure)."),
				UnavailableSkipped));
		}
		CoverageMessage = FString::Join(MessageParts, TEXT(" "));
	}

	TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetStringField(TEXT("symbol"), SymbolName);
	Result->SetStringField(TEXT("defined_in"), OwnerClass->GetName());
	FString SymbolType = (bIsProperty && bIsFunction) ? TEXT("both")
		: bIsProperty ? TEXT("property") : TEXT("function");
	Result->SetStringField(TEXT("symbol_type"), SymbolType);
	Result->SetStringField(TEXT("scope"), Scope);
	Result->SetStringField(TEXT("coverage"), NotScannedCount > 0 ? TEXT("partial") : TEXT("complete"));
	if (!CoverageMessage.IsEmpty())
	{
		Result->SetStringField(TEXT("coverage_message"), CoverageMessage);
	}
	Result->SetNumberField(TEXT("blueprints_scanned"), BlueprintsScanned);
	Result->SetNumberField(TEXT("total_candidates"), BlueprintsScanned + NotScannedCount);
	Result->SetObjectField(TEXT("not_scanned"), NotScannedObj);
	Result->SetArrayField(TEXT("usages"), UsagesArray);
	Result->SetNumberField(TEXT("total_usages"), TotalUsages);
	Result->SetNumberField(TEXT("total_classes"), UsagesArray.Num());
	Result->SetBoolField(TEXT("include_type_references"), bIncludeTypeReferences);
	TSharedPtr<FJsonObject> UsageCounts = MakeShared<FJsonObject>();
	UsageCounts->SetNumberField(TEXT("member"), TotalMemberUsages);
	UsageCounts->SetNumberField(TEXT("type"), TotalTypeReferences);
	Result->SetObjectField(TEXT("usage_counts"), UsageCounts);
	AddClassResolution(Result, Resolution);
	if (bOwnerIsInterface)
	{
		Result->SetStringField(TEXT("interface_hint"),
			TEXT("An interface has no Blueprint subclasses; reflect.find_interface_implementers lists its implementing Blueprints and the callers of its functions by resolved owner."));
	}

	return FCortexCommandRouter::Success(Result);
}

FCortexCommandResult FCortexReflectOps::GetDependencies(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("asset_path parameter is required")
		);
	}

	AssetPath = FPackageName::ObjectPathToPackageName(AssetPath);

	if (!ReflectAssetPackageExists(AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("Asset not found: %s"), *AssetPath));
	}

	FString CategoryStr;
	Params->TryGetStringField(TEXT("category"), CategoryStr);

	int32 Limit = 100;
	Params->TryGetNumberField(TEXT("limit"), Limit);
	if (Limit <= 0)
	{
		Limit = 100;
	}

	UE::AssetRegistry::EDependencyCategory Category = UE::AssetRegistry::EDependencyCategory::All;
	if (CategoryStr == TEXT("package"))
	{
		Category = UE::AssetRegistry::EDependencyCategory::Package;
	}

	IAssetRegistry& AssetRegistry =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();

	TArray<FAssetDependency> Dependencies;
	AssetRegistry.GetDependencies(FAssetIdentifier(FName(*AssetPath)), Dependencies, Category);

	TArray<TSharedPtr<FJsonValue>> DepsArray;
	for (const FAssetDependency& Dependency : Dependencies)
	{
		if (DepsArray.Num() >= Limit)
		{
			break;
		}

		const FString PackageName = Dependency.AssetId.PackageName.ToString();
		if (PackageName.IsEmpty())
		{
			continue;
		}

		TSharedPtr<FJsonObject> DependencyObj = MakeShared<FJsonObject>();
		DependencyObj->SetStringField(TEXT("package"), PackageName);

		const bool bIsCode = PackageName.StartsWith(TEXT("/Script/"));
		DependencyObj->SetBoolField(TEXT("is_code"), bIsCode);

		if (bIsCode)
		{
			const FString ModuleName = FPackageName::GetShortName(FName(*PackageName));
			DependencyObj->SetStringField(TEXT("module"), ModuleName);
		}
		else
		{
			TArray<FAssetData> Assets;
			AssetRegistry.GetAssetsByPackageName(FName(*PackageName), Assets, true);
			if (Assets.Num() > 0)
			{
				DependencyObj->SetStringField(
					TEXT("asset_class"),
					Assets[0].AssetClassPath.GetAssetName().ToString()
				);
			}
		}

		const bool bHard = EnumHasAnyFlags(
			Dependency.Properties,
			UE::AssetRegistry::EDependencyProperty::Hard
		);
		DependencyObj->SetStringField(TEXT("type"), bHard ? TEXT("hard") : TEXT("soft"));

		DepsArray.Add(MakeShared<FJsonValueObject>(DependencyObj));
	}

	TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetStringField(TEXT("asset_path"), AssetPath);
	Result->SetArrayField(TEXT("dependencies"), DepsArray);
	Result->SetNumberField(TEXT("total"), DepsArray.Num());
	Result->SetNumberField(TEXT("total_unfiltered"), Dependencies.Num());

	return FCortexCommandRouter::Success(Result);
}

FCortexCommandResult FCortexReflectOps::GetReferencers(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("asset_path parameter is required")
		);
	}

	AssetPath = FPackageName::ObjectPathToPackageName(AssetPath);

	if (!ReflectAssetPackageExists(AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("Asset not found: %s"), *AssetPath));
	}

	FString CategoryStr;
	Params->TryGetStringField(TEXT("category"), CategoryStr);

	int32 Limit = 100;
	Params->TryGetNumberField(TEXT("limit"), Limit);
	if (Limit <= 0)
	{
		Limit = 100;
	}

	bool bIncludeConfig = true;
	Params->TryGetBoolField(TEXT("include_config"), bIncludeConfig);

	UE::AssetRegistry::EDependencyCategory Category = UE::AssetRegistry::EDependencyCategory::All;
	if (CategoryStr == TEXT("package"))
	{
		Category = UE::AssetRegistry::EDependencyCategory::Package;
	}

	IAssetRegistry& AssetRegistry =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();

	TArray<FAssetDependency> Referencers;
	AssetRegistry.GetReferencers(FAssetIdentifier(FName(*AssetPath)), Referencers, Category);

	// Config rows come first so `limit` keeps them; asset rows fill what remains.
	TArray<TSharedPtr<FJsonValue>> ReferencerArray;
	int32 ConfigRowCount = 0;
	if (bIncludeConfig)
	{
		for (const CortexReflectConfigScan::FConfigReference& Ref : CortexReflectConfigScan::Scan())
		{
			if (Ref.bDirectory || Ref.PackageName != AssetPath)
			{
				continue;
			}

			++ConfigRowCount;
			if (ReferencerArray.Num() >= Limit)
			{
				continue;
			}

			TSharedPtr<FJsonObject> ConfigObj = MakeShared<FJsonObject>();
			ConfigObj->SetStringField(TEXT("package"), Ref.File);
			ConfigObj->SetBoolField(TEXT("is_code"), false);
			ConfigObj->SetStringField(TEXT("type"), TEXT("config"));
			ConfigObj->SetStringField(TEXT("file"), Ref.File);
			ConfigObj->SetNumberField(TEXT("line"), Ref.Line);
			ConfigObj->SetStringField(TEXT("section"), Ref.Section);
			ConfigObj->SetStringField(TEXT("key"), Ref.Key);
			ReferencerArray.Add(MakeShared<FJsonValueObject>(ConfigObj));
		}
	}

	for (const FAssetDependency& Referencer : Referencers)
	{
		if (ReferencerArray.Num() >= Limit)
		{
			break;
		}

		const FString PackageName = Referencer.AssetId.PackageName.ToString();
		if (PackageName.IsEmpty())
		{
			continue;
		}

		TSharedPtr<FJsonObject> ReferencerObj = MakeShared<FJsonObject>();
		ReferencerObj->SetStringField(TEXT("package"), PackageName);

		const bool bIsCode = PackageName.StartsWith(TEXT("/Script/"));
		ReferencerObj->SetBoolField(TEXT("is_code"), bIsCode);

		if (bIsCode)
		{
			const FString ModuleName = FPackageName::GetShortName(FName(*PackageName));
			ReferencerObj->SetStringField(TEXT("module"), ModuleName);
		}
		else
		{
			TArray<FAssetData> Assets;
			AssetRegistry.GetAssetsByPackageName(FName(*PackageName), Assets, true);
			if (Assets.Num() > 0)
			{
				ReferencerObj->SetStringField(
					TEXT("asset_class"),
					Assets[0].AssetClassPath.GetAssetName().ToString()
				);
			}
		}

		const bool bHard = EnumHasAnyFlags(
			Referencer.Properties,
			UE::AssetRegistry::EDependencyProperty::Hard
		);
		ReferencerObj->SetStringField(TEXT("type"), bHard ? TEXT("hard") : TEXT("soft"));

		ReferencerArray.Add(MakeShared<FJsonValueObject>(ReferencerObj));
	}


	TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetStringField(TEXT("asset_path"), AssetPath);
	Result->SetArrayField(TEXT("referencers"), ReferencerArray);
	Result->SetNumberField(TEXT("total"), ReferencerArray.Num());
	Result->SetNumberField(TEXT("total_unfiltered"), Referencers.Num() + ConfigRowCount);

	return FCortexCommandRouter::Success(Result);
}

FCortexCommandResult FCortexReflectOps::FindBrokenConfigPaths(const TSharedPtr<FJsonObject>& Params)
{
	(void)Params;

	CortexReflectConfigScan::FScanSummary ScanSummary;
	const TArray<CortexReflectConfigScan::FConfigReference> Refs = CortexReflectConfigScan::Scan(&ScanSummary);

	IAssetRegistry& AssetRegistry =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();

	// Existence is a property of the package/directory, not of the config line; cache per name.
	TMap<FString, bool> BrokenByName;
	TArray<TSharedPtr<FJsonValue>> BrokenArray;
	for (const CortexReflectConfigScan::FConfigReference& Ref : Refs)
	{
		const FString CacheKey = FString::Printf(TEXT("%d|%s"), Ref.bDirectory ? 1 : 0, *Ref.PackageName);
		bool bBroken = false;
		if (const bool* Cached = BrokenByName.Find(CacheKey))
		{
			bBroken = *Cached;
		}
		else
		{
			if (Ref.bDirectory)
			{
				FString DiskPath;
				const bool bOnDisk = FPackageName::TryConvertLongPackageNameToFilename(Ref.PackageName, DiskPath)
					&& IFileManager::Get().DirectoryExists(*DiskPath);
				bBroken = !AssetRegistry.PathExists(FName(*Ref.PackageName)) && !bOnDisk;
			}
			else
			{
				bBroken = !FindPackage(nullptr, *Ref.PackageName) && !FPackageName::DoesPackageExist(Ref.PackageName);
			}
			BrokenByName.Add(CacheKey, bBroken);
		}

		if (!bBroken)
		{
			continue;
		}

		TSharedPtr<FJsonObject> Row = MakeShared<FJsonObject>();
		Row->SetStringField(TEXT("file"), Ref.File);
		Row->SetNumberField(TEXT("line"), Ref.Line);
		Row->SetStringField(TEXT("section"), Ref.Section);
		Row->SetStringField(TEXT("key"), Ref.Key);
		Row->SetStringField(TEXT("value"), Ref.Value);
		Row->SetStringField(TEXT("path"), Ref.Path);
		Row->SetStringField(TEXT("kind"), Ref.bDirectory ? TEXT("directory") : TEXT("package"));
		BrokenArray.Add(MakeShared<FJsonValueObject>(Row));
	}

	TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetNumberField(TEXT("scanned_files"), ScanSummary.ScannedFiles);
	TArray<TSharedPtr<FJsonValue>> UnreadableValues;
	for (const FString& Unreadable : ScanSummary.UnreadableFiles)
	{
		UnreadableValues.Add(MakeShared<FJsonValueString>(Unreadable));
	}
	Result->SetArrayField(TEXT("unreadable_files"), UnreadableValues);
	Result->SetNumberField(TEXT("checked"), Refs.Num());
	Result->SetArrayField(TEXT("broken"), BrokenArray);

	return FCortexCommandRouter::Success(Result);
}

FCortexCommandResult FCortexReflectOps::Search(const TSharedPtr<FJsonObject>& Params)
{
	FString Pattern;
	if (!Params.IsValid()
		|| (!Params->TryGetStringField(TEXT("pattern"), Pattern)
			&& !Params->TryGetStringField(TEXT("query"), Pattern)))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("pattern parameter is required (alias: query)")
		);
	}

	FString TypeFilter;
	Params->TryGetStringField(TEXT("type_filter"), TypeFilter);

	FString ModuleFilter;
	Params->TryGetStringField(TEXT("module_filter"), ModuleFilter);

	bool bIncludeEngine = false;
	Params->TryGetBoolField(TEXT("include_engine"), bIncludeEngine);

	int32 Limit = 50;
	Params->TryGetNumberField(TEXT("limit"), Limit);

	UClass* TypeFilterClass = nullptr;
	FCortexReflectClassResolution TypeResolution;
	bool bHasTypeResolution = false;
	if (!TypeFilter.IsEmpty())
	{
		FCortexCommandResult FindError;
		TypeFilterClass = FindClassByName(TypeFilter, FindError, &TypeResolution);
		if (!TypeFilterClass)
		{
			return FindError;
		}
		bHasTypeResolution = true;
	}

	TArray<TSharedPtr<FJsonValue>> ResultsArray;
	int32 TotalMatches = 0;

	for (TObjectIterator<UClass> It; It; ++It)
	{
		UClass* Class = *It;
		if (!Class)
		{
			continue;
		}

		// Case-insensitive pattern match against stripped name (without A/U prefix)
		if (!Class->GetName().Contains(Pattern, ESearchCase::IgnoreCase))
		{
			continue;
		}

		if (!bIncludeEngine && !IsProjectClass(Class))
		{
			continue;
		}

		if (TypeFilterClass && !Class->IsChildOf(TypeFilterClass))
		{
			continue;
		}

		if (!ModuleFilter.IsEmpty())
		{
			const FString* ModName = Class->FindMetaData(TEXT("ModuleName"));
			if (!ModName || !ModName->Contains(ModuleFilter, ESearchCase::IgnoreCase))
			{
				continue;
			}
		}

		// Every match is counted, even past the page size, so the reported match total is not the
		// returned page length. Only the first Limit matches are materialized into rows.
		TotalMatches++;
		if (ResultsArray.Num() >= Limit)
		{
			continue;
		}

		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), GetCppClassName(Class));

		if (Cast<UBlueprintGeneratedClass>(Class))
		{
			Entry->SetStringField(TEXT("type"), TEXT("blueprint"));
			UBlueprint* BP = Cast<UBlueprint>(
				Cast<UBlueprintGeneratedClass>(Class)->ClassGeneratedBy);
			if (BP)
			{
				Entry->SetStringField(TEXT("asset_path"), BP->GetPathName());
			}
		}
		else
		{
			Entry->SetStringField(TEXT("type"), TEXT("cpp"));
			const FString* ModName = Class->FindMetaData(TEXT("ModuleName"));
			if (ModName)
			{
				Entry->SetStringField(TEXT("module"), *ModName);
			}
		}

		if (Class->GetSuperClass())
		{
			Entry->SetStringField(TEXT("parent"), GetCppClassName(Class->GetSuperClass()));
		}

		// BP children count (GetDerivedClasses per result — acceptable at limit=50)
		TArray<UClass*> Derived;
		GetDerivedClasses(Class, Derived, false);
		int32 BPChildCount = 0;
		for (UClass* D : Derived)
		{
			if (Cast<UBlueprintGeneratedClass>(D) && !IsEditorInternalReflectClass(D))
			{
				BPChildCount++;
			}
		}
		Entry->SetNumberField(TEXT("blueprint_children_count"), BPChildCount);

		ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedRef<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetArrayField(TEXT("results"), ResultsArray);
	Result->SetNumberField(TEXT("returned"), ResultsArray.Num());
	Result->SetNumberField(TEXT("total_matches"), TotalMatches);
	Result->SetBoolField(TEXT("truncated"), TotalMatches > ResultsArray.Num());
	if (bHasTypeResolution)
	{
		AddClassResolution(Result, TypeResolution);
	}

	return FCortexCommandRouter::Success(Result);
}
