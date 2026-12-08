"""编辑器启动时注册 NIBS 工具菜单。

本文件由 PythonScriptPlugin 在编辑器启动时自动执行，必须放在 Content/Python 根目录。
菜单位置：Tools 菜单下的「NIBS 纹理流送」「NIBS 材质父级」「NIBS 材质批处理」「NIBS 资产快照」子菜单。
"""

import unreal

MAIN_MENU = "LevelEditor.MainMenu"
SUBMENU_NAME = "NibsTextureStream"
SUBMENU_LABEL = "NIBS 纹理流送"
MATERIAL_SUBMENU_NAME = "NibsMaterialParent"
MATERIAL_SUBMENU_LABEL = "NIBS 材质父级"
BATCH_SUBMENU_NAME = "NibsMaterialBatch"
BATCH_SUBMENU_LABEL = "NIBS 材质批处理"
SNAPSHOT_SUBMENU_NAME = "NibsAssetSnapshot"
SNAPSHOT_SUBMENU_LABEL = "NIBS 资产快照"
# 每次点击都 reload 一次模块，改完 texture_stream.py 不必重启编辑器
RELOAD = "import importlib; from NibsTools import texture_stream as _ts; importlib.reload(_ts); "
# 材质父级工具同样按需 reload
RELOAD_MP = "import importlib; from NibsTools import material_parent as _mp; importlib.reload(_mp); "
# 材质批处理工具同样按需 reload
RELOAD_MB = "import importlib; from NibsTools import material_batch as _mb; importlib.reload(_mb); "
# 资产快照工具同样按需 reload
RELOAD_AS = "import importlib; from NibsTools import asset_snapshot as _as; importlib.reload(_as); "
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
        "3. 按白名单应用（已停用，改用 C++ 面板）",
        "Python 侧资产写入已停用；请用 Tools > NIBS > NIBS 纹理流送面板，逐项勾选 STREAM / MIP / 逼近 / 归组 / COMP 后执行",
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
        "6. 回退：执行（已停用，改用 C++ 面板）",
        "Python 侧回退写入已停用；请在 C++ 面板的「回退批次」选择 apply_*.jsonl 后点「回退所选批次」",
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
        "8. 设备档：写入 Quest 3 上限（改配置）",
        "向 Config/DefaultDeviceProfiles.ini 写入 Meta_Quest_3 组的 MaxLODSize 覆盖，写入前自动备份",
        RELOAD + "_ts.run_profile_apply()",
    ),
    (
        "NibsTextureStreamProfileRevert",
        "9. 设备档：回退",
        "只移除本工具写入的 NIBS-T03 标记段，不整份覆盖设备档",
        RELOAD + "_ts.run_profile_revert()",
    ),
    (
        "NibsTextureStreamSessionApply",
        "10. 应用到当前会话（PC 验证池）",
        "把设备档 CVar 立即应用到当前编辑器会话，便于在 PC 上验证流送池；不改任何文件",
        RELOAD + "_ts.run_apply_to_session()",
    ),
]


MATERIAL_ENTRIES = [
    (
        "NibsMaterialParentInspect",
        "1. 检视选中材质父级（只读）",
        "输出父级链、参数 / 贴图 / StaticSwitch / MaterialFunction / Custom 体检结果，不修改资产；选中 1 个材质或材质实例",
        RELOAD_MP + "_mp.run_inspect()",
    ),
    (
        "NibsMaterialParentPreview",
        "2. 生成替换差异预览（不写资产）",
        "选中 1 个资产时使用内置默认父材质；选中 2 个资产时第 2 个作为目标父材质，生成将丢弃 / 保留的参数与贴图保留率",
        RELOAD_MP + "_mp.run_preview()",
    ),
    (
        "NibsMaterialParentApply",
        "3. 应用替换（人工确认后写入）",
        "重新生成差异并弹窗确认，写入 MaterialInstanceConstant 父级；存在 Custom / StaticSwitch / 贴图丢失等阻断项时拒绝写入",
        RELOAD_MP + "_mp.run_apply()",
    ),
    (
        "NibsMaterialParentOpen",
        "4. 打开输出目录",
        "打开 Saved/NibsMaterialParent，查看体检、差异预览与变更日志",
        RELOAD_MP + "_mp.open_output_dir()",
    ),
    (
        "NibsMaterialParentRevertPreview",
        "5. 回退：预览（不写资产）",
        "按最近一次变更日志打印将要还原的父级，不修改任何资产",
        RELOAD_MP + "_mp.run_revert(dry_run=True)",
    ),
    (
        "NibsMaterialParentRevert",
        "6. 回退：执行（还原父级）",
        "按最近一次变更日志还原父级并写入回退日志，再执行一次等于重做",
        RELOAD_MP + "_mp.run_revert()",
    ),
]


BATCH_ENTRIES = [
    (
        "NibsMaterialBatchSingle",
        "0. 单个处理（选中材质）",
        "对内容浏览器中选中的 1 个材质实例按同一套规则体检、确认后替换，并写入独立批次日志",
        RELOAD_MB + "_mb.run_single()",
    ),
    (
        "NibsMaterialBatchPreview",
        "1. 预演（只读）",
        "按 WHITELIST_DIRS 扫描 MaterialInstanceConstant，输出 CSV / JSON；不写 Content",
        RELOAD_MB + "_mb.run_preview()",
    ),
    (
        "NibsMaterialBatchApply",
        "2. 应用一批（人工确认）",
        "校验预演指纹，按 BATCH_SIZE 执行一批并弹窗确认；失败条目下次运行会重试",
        RELOAD_MB + "_mb.run_apply()",
    ),
    (
        "NibsMaterialBatchRevertPreview",
        "3. 回退最近一批：预览（不写资产）",
        "打印最近一批批次日志将要还原的父级，不修改任何资产",
        RELOAD_MB + "_mb.run_revert(dry_run=True)",
    ),
    (
        "NibsMaterialBatchRevert",
        "4. 回退最近一批：执行",
        "按最近一批批次日志还原父级，并核对快照参数是否 100% 复原",
        RELOAD_MB + "_mb.run_revert()",
    ),
    (
        "NibsMaterialBatchOpen",
        "5. 打开输出目录",
        "打开 Saved/NibsMaterialBatch，查看预演 CSV / JSON 与批次日志",
        RELOAD_MB + "_mb.open_output_dir()",
    ),
]


SNAPSHOT_ENTRIES = [
    (
        "NibsAssetSnapshotDefault",
        "1. 生成快照（默认重点目录）",
        "扫描 NIBS_TheMechanicalAge_02 / A_MyWorld / YJ / A_Rules / AIAsset / UI / Sci-Fi_Props，输出只读 CSV 快照",
        RELOAD_AS + "_as.run_snapshot()",
    ),
    (
        "NibsAssetSnapshotAll",
        "2. 生成快照（全项目 /Game）",
        "扫描整个 /Game，资产多、耗时较长；适合 SVN 更新前后做完整对比",
        RELOAD_AS + "_as.run_snapshot(roots=['/Game'], label='full')",
    ),
    (
        "NibsAssetSnapshotSelection",
        "3. 生成快照（选中资产 / 文件夹）",
        "只扫描内容浏览器中当前选中的资产或文件夹，适合针对单个区域做前后对比",
        RELOAD_AS + "_as.run_snapshot(selection=True)",
    ),
    (
        "NibsAssetSnapshotDiff",
        "4. 对比最近两次快照",
        "自动取最近两份快照，输出新增 / 删除 / 字段变化 CSV，不修改任何资产",
        RELOAD_AS + "_as.run_diff()",
    ),
    (
        "NibsAssetSnapshotOpen",
        "5. 打开输出目录",
        "打开 Saved/AssetSnapshots，查看快照与差异报告",
        RELOAD_AS + "_as.open_output_dir()",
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


def _register_submenu(menus, main_menu, name, label, entries, tag):
    submenu = main_menu.add_sub_menu(MAIN_MENU, "Tools", name, label)
    if submenu is None:
        unreal.log_warning("[%s] 创建子菜单失败，跳过菜单注册" % tag)
        return False
    for entry_name, entry_label, tooltip, command in entries:
        submenu.add_menu_entry("NibsSection", _make_entry(entry_name, entry_label, tooltip, command))
    unreal.log("[%s] 已注册菜单：Tools > %s" % (tag, label))
    return True


def _register_menu():
    menus = unreal.ToolMenus.get()
    main_menu = menus.find_menu(MAIN_MENU)
    if main_menu is None:
        unreal.log_warning("[NibsTS] 未找到主菜单 %s，跳过菜单注册" % MAIN_MENU)
        return

    _register_submenu(menus, main_menu, SUBMENU_NAME, SUBMENU_LABEL, ENTRIES, "NibsTS")
    _register_submenu(
        menus, main_menu, MATERIAL_SUBMENU_NAME, MATERIAL_SUBMENU_LABEL, MATERIAL_ENTRIES, "NibsMP"
    )
    _register_submenu(
        menus, main_menu, BATCH_SUBMENU_NAME, BATCH_SUBMENU_LABEL, BATCH_ENTRIES, "NibsMB"
    )
    _register_submenu(
        menus, main_menu, SNAPSHOT_SUBMENU_NAME, SNAPSHOT_SUBMENU_LABEL, SNAPSHOT_ENTRIES, "NibsAS"
    )
    menus.refresh_all_widgets()


try:
    _register_menu()
except Exception as exc:
    unreal.log_warning("[NibsTS] 菜单注册失败，可改用命令行方式运行：%s" % exc)