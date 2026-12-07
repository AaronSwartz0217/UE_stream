"""编辑器启动时注册 NIBS 工具菜单。

本文件由 PythonScriptPlugin 在编辑器启动时自动执行，必须放在 Content/Python 根目录。
菜单位置：Tools 菜单下的「NIBS 纹理流送」子菜单。
"""

import unreal

MAIN_MENU = "LevelEditor.MainMenu"
SUBMENU_NAME = "NibsTextureStream"
SUBMENU_LABEL = "NIBS 纹理流送"
# 每次点击都 reload 一次模块，改完 texture_stream.py 不必重启编辑器
RELOAD = "import importlib; from NibsTools import texture_stream as _ts; importlib.reload(_ts); "
ENTRIES = [
    (
        "NibsTextureStreamAuditLevel",
        "1. 审计当前关卡",
        "扫描当前打开的关卡：遍历所有 Actor 的网格组件、贴花与材质，输出 CSV，不修改资产",
        RELOAD + "_ts.run_audit(mode='level')",
    ),
    (
        "NibsTextureStreamAuditSelection",
        "2. 审计选中资产 / 关卡物体",
        "扫描选中的关卡物体（视口或大纲选中）、贴图、材质、文件夹，输出 CSV，不碰其他内容",
        RELOAD + "_ts.run_audit(mode='selection')",
    ),
    (
        "NibsTextureStreamApply",
        "3. 按白名单应用（写入资产）",
        "读取最新审计报告中 approve=1 的行，按 plan 写入 NeverStream / LODGroup / MipGen / PowerOfTwoMode，然后保存资产",
        RELOAD + "_ts.run_apply()",
    ),
    (
        "NibsTextureStreamOpen",
        "4. 打开输出目录",
        "打开 Saved/NibsTextureStream，查看审计报告与变更日志",
        RELOAD + "_ts.open_output_dir()",
    ),
    (
        "NibsTextureStreamRevertPreview",
        "5. 回退：预览（不写资产）",
        "按最近一次变更日志打印将要还原的字段，不修改任何资产",
        RELOAD + "_ts.run_revert(dry_run=True)",
    ),
    (
        "NibsTextureStreamRevert",
        "6. 回退：执行（还原改前值）",
        "按最近一次变更日志还原 NeverStream / LODGroup / MipGenSettings / PowerOfTwoMode / CompressionSettings，并写入回退日志",
        RELOAD + "_ts.run_revert()",
    ),
    (
        "NibsTextureStreamProfileAudit",
        "7. 设备档：预览流送上限",
        "显示 DefaultDeviceProfiles.ini 现状与本工具的目标 MaxLODSize 口径，不修改文件",
        RELOAD + "_ts.run_profile_audit()",
    ),
    (
        "NibsTextureStreamProfileApply",
        "8. 设备档：写入流送上限（改配置）",
        "向 Config/DefaultDeviceProfiles.ini 写入 Android 组的 MaxLODSize 覆盖，写入前自动备份",
        RELOAD + "_ts.run_profile_apply()",
    ),
    (
        "NibsTextureStreamProfileRevert",
        "9. 设备档：回退",
        "移除本工具写入的段落；有备份时按最新备份整份还原",
        RELOAD + "_ts.run_profile_revert()",
    ),
    (
        "NibsTextureStreamSessionApply",
        "10. 应用到当前会话（PC 验证池）",
        "把设备档 CVar 立即应用到当前编辑器会话，便于在 PC 上验证流送池；不改任何文件",
        RELOAD + "_ts.run_apply_to_session()",
    ),
]


def _make_entry(name, label, tooltip, command):
    """构造菜单项；不同版本对必填字段的校验不一致，做一次回退。"""
    try:
        entry = unreal.ToolMenuEntry(name=name, type=unreal.MultiBlockType.MENU_ENTRY)
    except TypeError:
        entry = unreal.ToolMenuEntry(
            name=name,
            type=unreal.MultiBlockType.MENU_ENTRY,
            user_interface_action_type=unreal.UserInterfaceActionType.BUTTON,
            insert_position=unreal.ToolMenuInsert(name="", position=unreal.ToolMenuInsertType.DEFAULT),
        )
    entry.set_label(label)
    entry.set_tool_tip(tooltip)
    entry.set_string_command(unreal.ToolMenuStringCommandType.PYTHON, "", command)
    return entry


def _register_menu():
    menus = unreal.ToolMenus.get()
    main_menu = menus.find_menu(MAIN_MENU)
    if main_menu is None:
        unreal.log_warning("[NibsTS] 未找到主菜单 %s，跳过菜单注册" % MAIN_MENU)
        return

    submenu = main_menu.add_sub_menu(MAIN_MENU, "Tools", SUBMENU_NAME, SUBMENU_LABEL)
    if submenu is None:
        unreal.log_warning("[NibsTS] 创建子菜单失败，跳过菜单注册")
        return

    for name, label, tooltip, command in ENTRIES:
        submenu.add_menu_entry("NibsSection", _make_entry(name, label, tooltip, command))

    menus.refresh_all_widgets()
    unreal.log("[NibsTS] 已注册菜单：Tools > %s" % SUBMENU_LABEL)


try:
    _register_menu()
except Exception as exc:
    unreal.log_warning("[NibsTS] 菜单注册失败，可改用命令行方式运行：%s" % exc)