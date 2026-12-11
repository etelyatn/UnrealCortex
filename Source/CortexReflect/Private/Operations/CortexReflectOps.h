#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

enum class ECortexModuleOrigin : uint8
{
	Unknown,
	Project,
	Engine
};

struct FCortexBlueprintCatalogClassPaths
{
	FTopLevelAssetPath GeneratedClassPath;
	FTopLevelAssetPath ParentClassPath;
	FTopLevelAssetPath NativeParentClassPath;
};

/** How one class-name input resolved. `MatchedBy` is script_path, generated_class_path, asset_path,
 *  exact_class_name, native_prefix or interface_cpp_name. */
struct FCortexReflectClassResolution
{
	FString Requested;
	FString Resolved;
	FString ClassPath;
	FString MatchedBy;
};

class FCortexReflectOps
{
public:
	static FCortexCommandResult ClassHierarchy(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult BlueprintCatalog(const TSharedPtr<FJsonObject>& Params);
	static bool ParseBlueprintCatalogClassPaths(
		const FString& GeneratedTag,
		const FString& ParentTag,
		const FString& NativeParentTag,
		FCortexBlueprintCatalogClassPaths& OutPaths,
		TArray<FString>& OutInvalidFields);
	static FTopLevelAssetPath ResolveBlueprintCatalogClassRedirect(const FTopLevelAssetPath& ClassPath);
	static bool HasUnresolvedBlueprintCatalogMembership(
		bool bGeneratedPathInTree,
		bool bParentPathValid,
		bool bParentPathInTree);
	static FCortexCommandResult ClassDetail(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult FindOverrides(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult FindUsages(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Search(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetDependencies(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetReferencers(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult FindBrokenConfigPaths(const TSharedPtr<FJsonObject>& Params);
	/** Additive `class_resolution` object for responses whose class input was resolved by FindClassByName. */
	static void AddClassResolution(
		const TSharedPtr<FJsonObject>& Data, const FCortexReflectClassResolution& Resolution);
	static bool WriteReflectCache(
		const TSharedPtr<FJsonObject>& HierarchyData,
		const TSharedPtr<FJsonObject>& Params = nullptr
	);
	static ECortexModuleOrigin ClassifyNativeModuleFromMetadata(
		const FString& ModuleName,
		const FString& ModuleRelativePath,
		const TMap<FString, ECortexModuleOrigin>& PluginModuleOrigins
	);

private:
	friend class FCortexReflectProjectPluginBlueprintClassificationTest;
	friend class FCortexReflectInterfaceOps;
	static UClass* FindClassByName(
		const FString& ClassName,
		FCortexCommandResult& OutError,
		FCortexReflectClassResolution* OutResolution = nullptr);
	static bool IsProjectClass(const UClass* Class);
	static FString GetCppClassName(const UClass* Class);
	static void BuildHierarchyTree(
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
		const TSet<UClass*>& EngineAncestorsOfProject
	);
	static TSharedPtr<FJsonObject> SerializeProperty(const FProperty* Property, const UObject* CDO);
	static TSharedPtr<FJsonObject> SerializeFunction(const UFunction* Function, const UClass* QueryClass);
	static TArray<FString> GetPropertyFlags(const FProperty* Property);
	static TArray<FString> GetFunctionFlags(const UFunction* Function);
	static FString GetPropertyTypeName(const FProperty* Property);
};
