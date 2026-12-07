#include "Editor/NibsTextureStreamRegistration.h"

#if WITH_EDITOR

#include "Delegates/Delegate.h"
#include "Editor/SNibsTextureStreamPanel.h"
#include "Framework/Docking/TabManager.h"
#include "NibsPerfLog.h"
#include "ToolMenus.h"
#include "Widgets/Docking/SDockTab.h"

namespace
{
	const FName TextureStreamTabName(TEXT("NibsTextureStream"));
	const FName TextureStreamMenuOwner(TEXT("NibsTextureStream"));
	FDelegateHandle MenuStartupHandle;

	TSharedRef<SDockTab> SpawnTextureStreamTab(const FSpawnTabArgs& Args)
	{
		return SNew(SDockTab)
			.TabRole(ETabRole::NomadTab)
			[
				SNew(SNibsTextureStreamPanel)
			];
	}

	void OpenTextureStreamTab()
	{
		FGlobalTabmanager::Get()->TryInvokeTab(FTabId(TextureStreamTabName));
	}

	/** 菜单注册必须等编辑器菜单系统就绪；在模块 StartupModule 里直接 ExtendMenu 可能拿不到 Tools 菜单。 */
	void RegisterMenus()
	{
		UToolMenus* Menus = UToolMenus::Get();
		if (!Menus)
		{
			UE_LOG(LogNibsPerf, Warning, TEXT("[NibsTS] ToolMenus 不可用，菜单入口未注册，可从 Window 菜单打开标签页"));
			return;
		}

		FToolMenuOwnerScoped OwnerScoped(TextureStreamMenuOwner);

		UToolMenu* ToolsMenu = Menus->ExtendMenu(TEXT("LevelEditor.MainMenu.Tools"));
		if (!ToolsMenu)
		{
			UE_LOG(LogNibsPerf, Warning, TEXT("[NibsTS] 未找到 Tools 菜单，跳过菜单注册"));
			return;
		}

		FToolMenuSection& Section = ToolsMenu->FindOrAddSection(TEXT("NibsTools"), FText::FromString(TEXT("NIBS")));
		Section.AddMenuEntry(
			TEXT("NibsTextureStreamPanel"),
			FText::FromString(TEXT("NIBS 纹理流送面板（可勾选）")),
			FText::FromString(TEXT("检测场景/选中资产，弹出可勾选列表，只对勾选项开启纹理流送")),
			FSlateIcon(),
			FUIAction(FExecuteAction::CreateStatic(&OpenTextureStreamTab)));

		UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS] 已注册面板：Tools > NIBS > NIBS 纹理流送面板（可勾选）"));
	}
}

void NibsTextureStream::RegisterPanel()
{
	FGlobalTabmanager::Get()
		->RegisterNomadTabSpawner(TextureStreamTabName, FOnSpawnTab::CreateStatic(&SpawnTextureStreamTab))
		.SetDisplayName(FText::FromString(TEXT("NIBS 纹理流送")))
		.SetTooltipText(FText::FromString(TEXT("检测场景/选中资产，弹出可勾选列表，只对勾选项开启纹理流送")));

	if (UToolMenus* Menus = UToolMenus::Get())
	{
		MenuStartupHandle = UToolMenus::RegisterStartupCallback(
			FSimpleMulticastDelegate::FDelegate::CreateStatic(&RegisterMenus));
	}
	else
	{
		UE_LOG(LogNibsPerf, Warning, TEXT("[NibsTS] ToolMenus 不可用，菜单入口未注册，可从 Window 菜单打开标签页"));
	}
}

void NibsTextureStream::UnregisterPanel()
{
	FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(TextureStreamTabName);
	if (MenuStartupHandle.IsValid())
	{
		UToolMenus::UnRegisterStartupCallback(MenuStartupHandle);
		MenuStartupHandle.Reset();
	}
	if (UToolMenus* Menus = UToolMenus::Get())
	{
		Menus->UnregisterOwnerByName(TextureStreamMenuOwner);
	}
}

#endif // WITH_EDITOR