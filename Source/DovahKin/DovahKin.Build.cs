using UnrealBuildTool;

public class DovahKin : ModuleRules
{
	public DovahKin(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "InputCore" });
		PrivateDependencyModuleNames.AddRange(new[] { "ImageCore", "RHI", "RenderCore", "MeshDescription", "StaticMeshDescription", "SkeletalMeshDescription", "AnimationCore", "PhysicsCore", "HTTP", "DesktopPlatform" });   // DesktopPlatform: the settings module-package picker; HTTP: a loopback client to the devbench test tool (DovahTests, 127.0.0.1 only)
		if (Target.Platform == UnrealTargetPlatform.Win64) PublicSystemLibraries.AddRange(new[] { "mfuuid.lib", "wmcodecdspuuid.lib" });   // GUIDs only (no DLL): xWMA via Windows' WMA decoder, mfplat.dll loaded at run time (DovahFx DecodeXwma)
		if (Target.bBuildEditor) PrivateDependencyModuleNames.AddRange(new[] { "UnrealEd", "BlueprintGraph" });   // making the 6 looks (DumpRefs -Looks), scripts -> Blueprints (DumpRefs -Make)
	}
}
