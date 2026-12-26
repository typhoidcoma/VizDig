using UnrealBuildTool;

public class VizDig : ModuleRules
{
	public VizDig(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "InputCore", "Json", "MoviePlayer", "PCG", "ProceduralMeshComponent", "RHI", "Slate", "SlateCore", "UMG", "VizDigSoil" });
	}
}
