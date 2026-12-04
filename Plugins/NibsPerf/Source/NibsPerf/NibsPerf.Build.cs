using UnrealBuildTool;

public class NibsPerf : ModuleRules
{
	public NibsPerf(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"UMG",
			"Slate",
			"SlateCore",
			"RHI",
			"RenderCore",
			"ApplicationCore",
			"DeveloperSettings"
		});

		// 编辑器侧：纹理流送可勾选面板（Source/NibsPerf/Private/Editor），打包目标不链接这些模块。
		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new string[]
			{
				"UnrealEd",
				"ToolMenus",
				"AssetRegistry",
				"ContentBrowser",
				"Json"
			});
		}

		// 不硬依赖 MetaXR / Niagara，运行时按类名或模块可用性做弱引用。
	}
}