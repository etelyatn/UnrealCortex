using UnrealBuildTool;

public class CortexAI : ModuleRules
{
	public CortexAI(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CortexCore",
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"AIGraph",
			"AIModule",
			"AssetRegistry",
			"BehaviorTreeEditor",
			"BlueprintGraph",
			"CoreUObject",
			"Engine",
			"Json",
			"UnrealEd",
		});
	}
}
