using UnrealBuildTool;

/// <summary>
/// The UnrealToolkit runtime module: the web message bridge (UWebMessageBus), its Wasm transport (the browser page shim)
/// and its loopback transport for the editor and desktop builds.
/// </summary>
public class UnrealToolkit : ModuleRules
{
	public UnrealToolkit(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"Json",
			"JsonUtilities",
			"DeveloperSettings",
		});

		// RHI: draw call and primitive counters for the development-only debug:stats request
		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"RHI",
		});
	}
}
