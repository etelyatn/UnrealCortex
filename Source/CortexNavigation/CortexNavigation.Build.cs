using UnrealBuildTool;

public class CortexNavigation : ModuleRules
{
	public CortexNavigation(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CortexCore",
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"CoreUObject",
			"CortexEditor",
			"Engine",
			"Json",
			"NavigationSystem",
			"UnrealEd",
		});
	}
}
