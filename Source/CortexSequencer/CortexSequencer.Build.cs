using UnrealBuildTool;

public class CortexSequencer : ModuleRules
{
	public CortexSequencer(ReadOnlyTargetRules Target) : base(Target)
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
			"BlueprintGraph",
			"CoreUObject",
			"Engine",
			"Json",
			"JsonUtilities",
			"Kismet",
			"LevelSequence",
			"LevelSequenceEditor",
			"MovieScene",
			"MovieSceneTools",
			"MovieSceneTracks",
			"Sequencer",
			"UniversalObjectLocator",
			"UnrealEd",
		});
	}
}
