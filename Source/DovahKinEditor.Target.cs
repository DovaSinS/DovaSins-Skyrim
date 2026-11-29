using UnrealBuildTool;

public class DovahKinEditorTarget : TargetRules
{
	public DovahKinEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("DovahKin");
	}
}
