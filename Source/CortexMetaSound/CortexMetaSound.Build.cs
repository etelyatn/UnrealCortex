using UnrealBuildTool;

public class CortexMetaSound : ModuleRules
{
	public CortexMetaSound(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CortexCore",
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"AssetRegistry",
			"CoreUObject",
			"Engine",
			"Json",
			"JsonUtilities",
			"MetasoundEditor",
			"MetasoundEngine",
			"MetasoundFrontend",
			"UnrealEd",
		});
	}
}
