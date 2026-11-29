using UnrealBuildTool;

public class DovahKinTarget : TargetRules
{
	public DovahKinTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("DovahKin");
	}
}
