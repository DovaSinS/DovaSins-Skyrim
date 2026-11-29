using UnrealBuildTool;

public class RendererBridge : ModuleRules
{
    public RendererBridge(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] { "Core" });
    }
}
