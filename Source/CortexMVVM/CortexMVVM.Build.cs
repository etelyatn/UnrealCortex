using UnrealBuildTool;

public class CortexMVVM : ModuleRules
{
	public CortexMVVM(ReadOnlyTargetRules Target) : base(Target)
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
			"FieldNotification",
			"Json",
			"JsonUtilities",
			"Kismet",
			"KismetCompiler",
			"Slate",
			"SlateCore",
			"ModelViewViewModel",
			"ModelViewViewModelBlueprint",
			"ModelViewViewModelEditor",
			"UMG",
			"UMGEditor",
			"UnrealEd",
		});
	}
}
