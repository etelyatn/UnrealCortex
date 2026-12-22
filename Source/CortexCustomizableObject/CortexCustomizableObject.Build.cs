using UnrealBuildTool;

public class CortexCustomizableObject : ModuleRules
{
	public CortexCustomizableObject(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CortexCore",
		});

		// Mutable exposes its public node headers only, and those include Internal headers. UBT
		// exposes a dependency's Internal folder only to modules in the same scope or engine
		// modules (UEBuildModule.cs:736-739); follow the CortexAnimation precedent and add the
		// Mutable Internal include roots explicitly. Concrete node headers under Private are
		// never included: concrete node data is reached by reflection.
		PrivateIncludePaths.AddRange(new string[]
		{
			System.IO.Path.Combine(EngineDirectory, "Plugins", "Mutable", "Source", "MutableRuntime", "Internal"),
			System.IO.Path.Combine(EngineDirectory, "Plugins", "Mutable", "Source", "MutableTools", "Internal"),
			System.IO.Path.Combine(EngineDirectory, "Plugins", "Mutable", "Source", "CustomizableObject", "Internal"),
			System.IO.Path.Combine(EngineDirectory, "Plugins", "Mutable", "Source", "CustomizableObjectEditor", "Internal"),
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"AssetRegistry",
			"AssetTools",
			"CoreUObject",
			"DerivedDataCache",
			"DirectoryWatcher",
			"Engine",
			"Json",
			"JsonUtilities",
			"MutableRuntime",
			"MutableTools",
			"CustomizableObject",
			"CustomizableObjectEditor",
			"UnrealEd",
		});
	}
}
