using UnrealBuildTool;

public class CortexAutomation : ModuleRules
{
	public CortexAutomation(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CortexCore",
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"AutomationController",
			"AutomationTest",
			"CoreUObject",
			"Engine",
			"Json",
			"UnrealEd",
		});
	}
}
