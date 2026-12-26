using UnrealBuildTool;

public class VizDig : ModuleRules
{
	public VizDig(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		// Each file on its own, so names in one cannot clash with another.
		bUseUnity = false;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "InputCore", "Json", "MoviePlayer", "PCG", "ProceduralMeshComponent", "RenderCore", "RHI", "Slate", "SlateCore", "UMG", "VizDigSoil" });
	}
}
