using UnrealBuildTool;

/// <summary>The test project's game module: the echo actor that exercises the UnrealToolkit bridge.</summary>
public class TestProject : ModuleRules
{
	public TestProject(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"UnrealToolkit",
		});
	}
}
