"""NIBS 纹理流送批处理工具。

职责：
    audit_level    —— 扫描当前打开的关卡，输出 CSV 审计报告，不修改任何资产。
    audit          —— 只扫描内容浏览器中选中的贴图 / 材质 / 文件夹，不碰场景。
    apply          —— 读取人工确认过的 CSV，只对 approve 列标记为 1 的行写入资产属性。
    revert         —— 按变更日志把字段还原为改前值，撤销最近一次 apply。
    revert_preview —— 只打印将要还原的内容，不写资产。
    profile_audit  —— 只读：显示设备档（DefaultDeviceProfiles.ini）现状与目标口径。
    profile_apply  —— 写入 Android 组的 MaxLODSize 覆盖，写入前备份整份文件。
    profile_revert —— 移除本工具写入的段落，或按最新备份整份还原。

用法（编辑器 Output Log / Python 命令行）：
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" audit_level
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" audit
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" apply
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" revert_preview
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" revert

    需要指定某一次日志时，在命令后追加日志绝对路径：
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" revert "D:/nibs/Saved/NibsTextureStream/apply_20261204_1130.jsonl"

判定依据（与引擎一致）：
    UTexture::IsPossibleToStream()
        NeverStream == true                        -> 不参与流送
        LODGroup == TEXTUREGROUP_UI                -> 不参与流送
        MipGenSettings == TMGS_NoMipmaps           -> 不参与流送
        源图非 2 的幂且未开 PowerOfTwoMode          -> 不参与流送
    参考：Engine\\Source\\Runtime\\Engine\\Private\\Texture.cpp 第 1659-1727 行

本文件不写 DefaultDeviceProfiles.ini。设备档属于另一半闸门，单独提交。
"""

import csv
import json
import os
import sys
from datetime import datetime

import unreal

TOOL_VERSION = "1.0"
OUTPUT_DIR_NAME = "NibsTextureStream"
MIN_STREAM_SIZE = 256
REPORT_FIELDS = [
    "level",
    "asset_path",
    "asset_name",
    "source",
    "current_lod_group",
    "target_lod_group",
    "never_stream_before",
    "never_stream_after",
    "size_x",
    "size_y",
    "mip0_mb_raw",
    "compression",
    "mip_gen",
    "streams_now",
    "plan",
    "reason",
    "referencer_count",
    "referencers",
    "approve",
]

# 这些组不参与流送或不应被改动
PROTECTED_GROUPS = {
    "TEXTUREGROUPUI",
    "TEXTUREGROUPLIGHTMAP",
    "TEXTUREGROUPSHADOWMAP",
    "TEXTUREGROUPRENDERTARGET",
    "TEXTUREGROUPPIXELS2D",
    "TEXTUREGROUP8BITDATA",
    "TEXTUREGROUP16BITDATA",
    "TEXTUREGROUPCOLORLOOKUPTABLE",
    "TEXTUREGROUPHIERARCHICALLOD",
    "TEXTUREGROUPBOKEH",
}

APPROVE_VALUES = {"1", "y", "yes", "true", "是"}
MODE_LABELS = {"level": "当前关卡", "selection": "选中资产"}


def _enum_key(value):
    """把 UE 枚举值压成大写字母数字串，例如 TextureGroup.TEXTUREGROUP_WORLD -> TEXTUREGROUPWORLD。

    UE Python 的枚举字符串通常带数值后缀（如 "TextureGroup.TEXTUREGROUP_WORLD: 0"），
    必须只取冒号前的名字；否则会得到 TEXTUREGROUPWORLD0，导致保护组、NoMipmaps
    与法线图归组等比较全部失配。
    """
    text = str(value)
    if "." in text:
        text = text.split(".")[-1]
    text = text.split(":")[0]
    return "".join(ch for ch in text.upper() if ch.isalnum())


def _enum_member(enum_type, original_names):
    """按 C++ 原名或大写名解析枚举成员，避免不同 UE 版本命名差异导致脚本报错。"""
    for name in original_names:
        for candidate in (name, name.upper()):
            if hasattr(enum_type, candidate):
                return getattr(enum_type, candidate)
    wanted = {name.upper() for name in original_names}
    for attr in dir(enum_type):
        if attr.upper() in wanted:
            return getattr(enum_type, attr)
    raise AttributeError("无法在 %s 中解析枚举成员：%s" % (enum_type, original_names))


def _texture_group_members():
    """返回 {规范化组名: 枚举成员}，用于回退时按日志里的字符串还原 LODGroup。"""
    members = {}
    for attr in dir(unreal.TextureGroup):
        if not attr.upper().startswith("TEXTUREGROUP"):
            continue
        value = getattr(unreal.TextureGroup, attr)
        members[_enum_key(value)] = value
    return members


def _enum_members(enum_type):
    """返回任意 UE 枚举的 {规范化键: 成员}，供回退时按日志字符串还原字段。"""
    members = {}
    for attr in dir(enum_type):
        if attr.startswith("_"):
            continue
        try:
            value = getattr(enum_type, attr)
        except Exception:
            continue
        key = _enum_key(value)
        if key and key != "VALUE":
            members[key] = value
    return members


def _lookup_member(members, key):
    """按规范化键查枚举成员；兼容旧日志里带数值后缀的键（TCDEFAULT0）。"""
    key = "".join(ch for ch in str(key).upper() if ch.isalnum())
    if key in members:
        return members[key]
    stripped = key.rstrip("0123456789")
    return members.get(stripped)


def _current_level_name():
    """当前编辑关卡的短名，用于与 F-02 运行时 CSV 的 level 列对齐。"""
    try:
        world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
        if world is not None:
            return world.get_name()
    except Exception:
        pass
    try:
        world = unreal.EditorLevelLibrary.get_editor_world()
        if world is not None:
            return world.get_name()
    except Exception:
        pass
    return ""


def _output_dir():
    # project_saved_dir() 给的是相对路径，os.startfile 与外部调用都需要绝对路径
    base = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_saved_dir())
    path = os.path.normpath(os.path.join(base, OUTPUT_DIR_NAME))
    if not os.path.isdir(path):
        os.makedirs(path)
    return path


def _package_path(asset):
    """返回包路径（/Game/Dir/Name），同时可作为 load_asset 与 get_referencers 的入参。"""
    try:
        raw = unreal.EditorAssetLibrary.get_path_name_for_loaded_asset(asset)
    except Exception:
        raw = asset.get_path_name()
    return raw.split(".")[0]


def _texture_size(tex):
    sx = sy = 0
    try:
        sx = int(tex.blueprint_get_size_x())
        sy = int(tex.blueprint_get_size_y())
    except Exception:
        try:
            source = tex.get_editor_property("source")
            sx = int(source.get_editor_property("size_x"))
            sy = int(source.get_editor_property("size_y"))
        except Exception:
            pass
    return sx, sy


def _is_power_of_two(value):
    return value > 0 and (value & (value - 1)) == 0


def _referencers(asset_path):
    """返回引用该贴图的其他包列表；接口不可用时返回 None（报告中显示 unknown）。"""
    try:
        registry = unreal.AssetRegistryHelpers.get_asset_registry()
        options = unreal.AssetRegistryDependencyOptions(
            include_soft_package_references=True,
            include_hard_package_references=True,
        )
        refs = registry.get_referencers(asset_path, options)
        return [str(item) for item in refs]
    except Exception:
        return None


def _textures_from_material(material):
    """从材质或材质实例沿父级链收集用到的贴图，单条链路失败不影响整体。"""
    found = []
    seen = set()
    node = material
    guard = 0
    while node is not None and guard < 16:
        guard += 1
        try:
            for tex in unreal.MaterialEditingLibrary.get_used_textures(node):
                path = _package_path(tex)
                if path not in seen:
                    seen.add(path)
                    found.append(tex)
        except Exception:
            pass
        if isinstance(node, unreal.MaterialInstance):
            # 材质实例单独覆盖的贴图参数，引擎的 GetUsedTextures 只接受 UMaterial，需单独取
            try:
                for item in node.get_editor_property("texture_parameter_values"):
                    tex = item.get_editor_property("parameter_value")
                    if tex is None:
                        continue
                    path = _package_path(tex)
                    if path not in seen:
                        seen.add(path)
                        found.append(tex)
            except Exception:
                pass
        if isinstance(node, unreal.Material):
            break
        try:
            node = node.get_editor_property("parent")
        except Exception:
            break
    return found


def _all_level_actors():
    try:
        subsystem = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
        return list(subsystem.get_all_level_actors())
    except Exception:
        return list(unreal.EditorLevelLibrary.get_all_level_actors())


def _materials_from_mesh(mesh):
    """取网格资产各材质槽的材质；静态网格与骨骼网格的属性名不同，逐个尝试。"""
    result = []
    for prop in ("static_materials", "materials"):
        try:
            entries = mesh.get_editor_property(prop)
        except Exception:
            continue
        for entry in entries:
            try:
                material = entry.get_editor_property("material_interface")
            except Exception:
                material = None
            if material is not None:
                result.append(material)
    return result


def _selected_level_actors():
    """取关卡中选中的物体（视口或大纲），与内容浏览器选区互不影响。"""
    try:
        subsystem = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
        return list(subsystem.get_selected_level_actors())
    except Exception:
        try:
            return list(unreal.EditorLevelLibrary.get_selected_level_actors())
        except Exception:
            return []


def _textures_from_actors(actors, progress=False):
    """展开 Actor 的网格组件、贴花组件与材质，返回 [(texture, source_label)]。"""
    found = []
    seen = set()

    def take(material, label):
        if material is None:
            return
        for tex in _textures_from_material(material):
            path = _package_path(tex)
            if path in seen:
                continue
            seen.add(path)
            found.append((tex, label))

    total = len(actors)
    for index, actor in enumerate(actors, start=1):
        if progress and index % 200 == 0:
            unreal.log("[NibsTS] 扫描进度 %d / %d" % (index, total))

        try:
            label = "Actor:%s" % actor.get_actor_label()
        except Exception:
            label = "Actor"

        try:
            components = actor.get_components_by_class(unreal.MeshComponent)
        except Exception:
            components = []

        for component in components:
            try:
                for material in component.get_editor_property("override_materials"):
                    take(material, label)
            except Exception:
                pass

            mesh = None
            for prop in ("static_mesh", "skeletal_mesh_asset", "skinned_asset"):
                try:
                    mesh = component.get_editor_property(prop)
                except Exception:
                    continue
                if mesh is not None:
                    break
            if mesh is not None:
                for material in _materials_from_mesh(mesh):
                    take(material, label)

        try:
            for decal in actor.get_components_by_class(unreal.DecalComponent):
                take(decal.get_editor_property("decal_material"), label)
        except Exception:
            pass

    return found


def _textures_from_world():
    """遍历当前编辑关卡的整关 Actor。"""
    actors = _all_level_actors()
    unreal.log("[NibsTS] 当前关卡扫描：共 %d 个 Actor" % len(actors))
    return _textures_from_actors(actors, progress=True)


def _collect_targets(mode="selection"):
    """收集待审计贴图，返回 [(texture, source_label)]。

    mode = "level"     扫描当前打开的关卡，忽略内容浏览器选区
    mode = "selection" 只处理选中内容：关卡物体、贴图、材质、文件夹
    """
    if mode == "level":
        return _textures_from_world(), {}

    assets = list(unreal.EditorUtilityLibrary.get_selected_assets())
    actors = _selected_level_actors()

    if not assets and not actors:
        folders = list(unreal.EditorUtilityLibrary.get_selected_folder_paths())
        if len(folders) == 1:
            folder_assets = unreal.EditorAssetLibrary.list_assets(folders[0], recursive=True, include_folder=False)
            for item in folder_assets:
                loaded = unreal.EditorAssetLibrary.load_asset(item)
                if loaded is not None:
                    assets.append(loaded)
            unreal.log("[NibsTS] 未选中资产，按选中目录 %s 递归收集 %d 个资产" % (folders[0], len(assets)))
        else:
            return [], {}

    targets = []
    seen = set()
    skipped = {}

    def add(tex, source):
        path = _package_path(tex)
        if path in seen:
            return
        seen.add(path)
        targets.append((tex, source))

    if actors:
        unreal.log("[NibsTS] 选区包含 %d 个关卡物体，按组件展开" % len(actors))
        for tex, label in _textures_from_actors(actors, progress=True):
            add(tex, label)

    for asset in assets:
        class_name = asset.get_class().get_name()
        if class_name == "Texture2D":
            add(asset, "选中")
        elif isinstance(asset, unreal.MaterialInterface):
            for tex in _textures_from_material(asset):
                add(tex, "材质展开")
        elif class_name == "World":
            unreal.log_warning(
                "[NibsTS] 选中项包含关卡 %s：场景扫描请改用「1. 审计当前关卡」" % _package_path(asset)
            )
            skipped["World(请用审计当前关卡)"] = skipped.get("World(请用审计当前关卡)", 0) + 1
        else:
            skipped[class_name] = skipped.get(class_name, 0) + 1

    for class_name, count in sorted(skipped.items()):
        unreal.log_warning("[NibsTS] 跳过 %s × %d" % (class_name, count))

    return targets, skipped


def _evaluate(path, lod_key, mip_key, comp_key, sx, sy, never_stream, is_vt, forced_pow2):
    """返回 (plan, target_lod_group_name, reason, streams_now)。"""
    pow2 = _is_power_of_two(sx) and _is_power_of_two(sy)
    streams_now = (not never_stream) and lod_key != "TEXTUREGROUPUI" and mip_key != "TMGSNOMIPMAPS" and (pow2 or forced_pow2)

    if not path.startswith("/Game/"):
        return "SKIP_ENGINE", "", "非 /Game/ 内容，不处理", streams_now
    if is_vt:
        return "SKIP_VT", "", "已开启 VirtualTextureStreaming", streams_now
    if comp_key in ("TCUSERINTERFACE2D", "TCEDITORICON"):
        return "SKIP_UI", "", "压缩设置为 UI 用途（TC_UserInterface2D / TC_EditorIcon），不参与场景流送", streams_now
    if lod_key in PROTECTED_GROUPS:
        return "SKIP_PROTECTED", "", "LOD 组 %s 不允许流送或不应改动" % lod_key, streams_now
    if min(sx, sy) < MIN_STREAM_SIZE:
        return "SKIP_SMALL", "", "尺寸 %dx%d 小于 %d，流送无收益" % (sx, sy, MIN_STREAM_SIZE), streams_now
    target = ""
    if comp_key.startswith("TCNORMALMAP") and lod_key == "TEXTUREGROUPWORLD":
        target = "TEXTUREGROUP_WORLDNORMALMAP"

    if mip_key == "TMGSNOMIPMAPS":
        return "FIX_MIP", target, "MipGenSettings = TMGS_NoMipmaps，无 mip 无法流送；apply 改为 TMGS_FromTextureGroup（会重编贴图）", streams_now
    if not pow2 and not forced_pow2:
        return "FIX_POW2", target, "源图 %dx%d 非 2 的幂；apply 设 PowerOfTwoMode = PadToPowerOfTwo（会重编贴图并改变像素排布）" % (sx, sy), streams_now

    if not never_stream and not target:
        return "SKIP_NOOP", "", "已是可流送状态，无需改动", streams_now

    reason = []
    if never_stream:
        reason.append("取消 NeverStream")
    if target:
        reason.append("LODGroup %s -> %s" % (lod_key, target))
    return "APPLY", target, "；".join(reason), streams_now


def _build_row(tex, source):
    path = _package_path(tex)
    lod = tex.get_editor_property("lod_group")
    mip_gen = tex.get_editor_property("mip_gen_settings")
    compression = tex.get_editor_property("compression_settings")
    never_stream = bool(tex.get_editor_property("never_stream"))
    is_vt = False
    try:
        is_vt = bool(tex.get_editor_property("virtual_texture_streaming"))
    except Exception:
        pass
    forced_pow2 = False
    try:
        forced_pow2 = "NONE" not in _enum_key(tex.get_editor_property("power_of_two_mode"))
    except Exception:
        pass

    sx, sy = _texture_size(tex)
    lod_key = _enum_key(lod)
    mip_key = _enum_key(mip_gen)
    comp_key = _enum_key(compression)

    plan, target_key, reason, streams_now = _evaluate(
        path, lod_key, mip_key, comp_key, sx, sy, never_stream, is_vt, forced_pow2
    )

    refs = _referencers(path)
    if refs is None:
        ref_count = "unknown"
        ref_text = "unknown"
    else:
        ref_count = len(refs)
        ref_text = ";".join(sorted(refs)[:5])

    return {
        "level": "",
        "asset_path": path,
        "asset_name": tex.get_name(),
        "source": source,
        "current_lod_group": lod_key,
        "target_lod_group": target_key,
        "never_stream_before": int(never_stream),
        "never_stream_after": 0 if plan in ("APPLY", "FIX_MIP", "FIX_POW2") else int(never_stream),
        "size_x": sx,
        "size_y": sy,
        "mip0_mb_raw": round(sx * sy * 4 / 1048576.0, 3),
        "compression": comp_key,
        "mip_gen": mip_key,
        "streams_now": int(streams_now),
        "plan": plan,
        "reason": reason,
        "referencer_count": ref_count,
        "referencers": ref_text,
        "approve": "",
    }


def _write_csv(csv_path, rows):
    with open(csv_path, "w", encoding="utf-8-sig", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=REPORT_FIELDS)
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def _log_streaming_state():
    """提示全局流送开关，避免改完属性却因全局关闭而不生效。"""
    try:
        value = unreal.SystemLibrary.get_console_variable_int_value("r.TextureStreaming")
        unreal.log("[NibsTS] r.TextureStreaming = %d（0 表示全局关闭流送）" % value)
    except Exception:
        pass


def run_audit(csv_path=None, mode="selection"):
    """按指定范围输出 CSV 审计报告，不修改资产。mode 取值 level / selection。"""
    label = MODE_LABELS.get(mode, mode)
    _log_streaming_state()
    targets, skipped = _collect_targets(mode)
    if not targets:
        if mode == "level":
            unreal.log_error("[NibsTS] 当前关卡没有收集到贴图，请确认关卡已打开且其中存在网格或贴花组件。")
        else:
            unreal.log_error("[NibsTS] 没有可审计的贴图。请选中贴图、材质或文件夹；要扫场景请用「1. 审计当前关卡」。")
        return None

    unreal.log("[NibsTS] 开始审计 %d 张贴图（范围：%s，工具版本 %s）" % (len(targets), label, TOOL_VERSION))
    level_name = _current_level_name()
    rows = []
    for index, (tex, source) in enumerate(targets, start=1):
        try:
            row = _build_row(tex, source)
            row["level"] = level_name
            rows.append(row)
        except Exception as exc:
            unreal.log_error("[NibsTS] 审计失败 %s：%s" % (_package_path(tex), exc))
        if index % 50 == 0:
            unreal.log("[NibsTS] 已处理 %d / %d" % (index, len(targets)))

    if csv_path is None:
        csv_path = os.path.join(
            _output_dir(), "audit_%s_%s.csv" % (mode, datetime.now().strftime("%Y%m%d_%H%M%S"))
        )
    _write_csv(csv_path, rows)

    counts = {}
    for row in rows:
        counts[row["plan"]] = counts.get(row["plan"], 0) + 1
    unreal.log("[NibsTS] 审计完成，报告：%s" % csv_path)
    for plan in sorted(counts):
        unreal.log("[NibsTS]   %s = %d" % (plan, counts[plan]))
    actionable = (
        counts.get("APPLY", 0) + counts.get("FIX_MIP", 0) + counts.get("FIX_POW2", 0)
    )
    if actionable > 0:
        unreal.log("[NibsTS] 下一步：打开报告，在 approve 列对需要改动的行填 1，再执行 apply。")
        unreal.log("[NibsTS] 注意：FIX_MIP / FIX_POW2 会重编贴图，改变 mip 或像素排布，可能影响外观。")
    else:
        unreal.log("[NibsTS] 结论：本范围无需改动，贴图要么已可流送，要么不满足流送条件。")
    return csv_path


def _latest_audit_csv():
    directory = _output_dir()
    candidates = []
    for name in os.listdir(directory):
        if name.startswith("audit_") and name.endswith(".csv"):
            full = os.path.join(directory, name)
            candidates.append((os.path.getmtime(full), full))
    if not candidates:
        return None
    candidates.sort()
    return candidates[-1][1]


def _read_approved(csv_path):
    rows = []
    with open(csv_path, "r", encoding="utf-8-sig", newline="") as stream:
        for row in csv.DictReader(stream):
            if str(row.get("approve", "")).strip().lower() in APPROVE_VALUES:
                rows.append(row)
    return rows


def run_apply(csv_path=None):
    """按 CSV 白名单写入资产属性，只处理 approve 标记为 1 的行。"""
    if csv_path is None:
        csv_path = _latest_audit_csv()
    if not csv_path or not os.path.isfile(csv_path):
        unreal.log_error("[NibsTS] 找不到审计报告，请先执行 audit。")
        return

    unreal.log("[NibsTS] 读取白名单：%s" % csv_path)
    rows = _read_approved(csv_path)
    if not rows:
        unreal.log_warning("[NibsTS] 白名单为空：请先在报告 approve 列填 1。未修改任何资产。")
        return

    target_world_normal = _enum_member(
        unreal.TextureGroup, ["TEXTUREGROUP_WorldNormalMap", "TEXTUREGROUP_WORLDNORMALMAP"]
    )

    changelog_path = os.path.join(_output_dir(), "apply_%s.jsonl" % datetime.now().strftime("%Y%m%d_%H%M%S"))
    changed = 0
    noop = 0
    failed = 0

    with open(changelog_path, "w", encoding="utf-8") as log_stream:
        for row in rows:
            path = row["asset_path"]
            try:
                asset = unreal.EditorAssetLibrary.load_asset(path)
                if asset is None:
                    raise RuntimeError("加载失败")
                if asset.get_class().get_name() != "Texture2D":
                    raise RuntimeError("不是 Texture2D")

                records = []
                if bool(asset.get_editor_property("never_stream")):
                    asset.set_editor_property("never_stream", False)
                    records.append(("NeverStream", 1, 0))

                plan = str(row.get("plan", "")).strip().upper()
                if plan == "FIX_MIP":
                    current_mip = _enum_key(asset.get_editor_property("mip_gen_settings"))
                    target_mip = _enum_member(
                        unreal.TextureMipGenSettings, ["TMGS_FromTextureGroup", "TMGS_FROMTEXTUREGROUP"]
                    )
                    if target_mip is None:
                        raise RuntimeError("无法解析 TextureMipGenSettings 枚举")
                    if current_mip != "TMGSFROMTEXTUREGROUP":
                        asset.set_editor_property("mip_gen_settings", target_mip)
                        records.append(("MipGenSettings", current_mip, "TMGSFROMTEXTUREGROUP"))
                elif plan == "FIX_POW2":
                    current_p2 = _enum_key(asset.get_editor_property("power_of_two_mode"))
                    target_p2 = _enum_member(
                        unreal.TexturePowerOfTwoSetting,
                        ["PAD_TO_POWER_OF_TWO", "PADTOPOWEROFTWO", "TEXTUREPOWEROFTWOSETTING_PADTOPOWEROFTWOMODE"],
                    )
                    if target_p2 is None:
                        raise RuntimeError("无法解析 TexturePowerOfTwoSetting 枚举")
                    if "NONE" in current_p2:
                        asset.set_editor_property("power_of_two_mode", target_p2)
                        records.append(("PowerOfTwoMode", current_p2, "PAD_TO_POWER_OF_TWO"))

                target_key = "".join(
                    ch for ch in str(row.get("target_lod_group", "")).strip().upper() if ch.isalnum()
                )
                if target_key:
                    current_key = _enum_key(asset.get_editor_property("lod_group"))
                    if current_key != target_key:
                        if target_key != "TEXTUREGROUPWORLDNORMALMAP":
                            raise RuntimeError("不支持的 target_lod_group：%s" % target_key)
                        asset.set_editor_property("lod_group", target_world_normal)
                        records.append(("LODGroup", current_key, target_key))

                if not records:
                    noop += 1
                    continue

                unreal.EditorAssetLibrary.save_loaded_asset(asset, True)
                changed += 1
                for field, before, after in records:
                    log_stream.write(
                        json.dumps(
                            {
                                "time": datetime.now().isoformat(timespec="seconds"),
                                "asset": path,
                                "field": field,
                                "before": before,
                                "after": after,
                                "result": "ok",
                            },
                            ensure_ascii=False,
                        )
                        + "\n"
                    )
                unreal.log("[NibsTS] 已修改 %s" % path)
            except Exception as exc:
                failed += 1
                log_stream.write(
                    json.dumps(
                        {
                            "time": datetime.now().isoformat(timespec="seconds"),
                            "asset": path,
                            "result": "failed",
                            "error": str(exc),
                        },
                        ensure_ascii=False,
                    )
                    + "\n"
                )
                unreal.log_error("[NibsTS] 修改失败 %s：%s" % (path, exc))

    unreal.log("[NibsTS] 应用完成：修改 %d，无变化 %d，失败 %d" % (changed, noop, failed))
    unreal.log("[NibsTS] 变更日志：%s" % changelog_path)


def _latest_changelog():
    directory = _output_dir()
    candidates = []
    for name in os.listdir(directory):
        if (name.startswith("apply_") or name.startswith("revert_")) and name.endswith(".jsonl"):
            full = os.path.join(directory, name)
            candidates.append((os.path.getmtime(full), full))
    if not candidates:
        return None
    candidates.sort()
    return candidates[-1][1]


def _read_changelog(path):
    rows = []
    with open(path, "r", encoding="utf-8") as stream:
        for line in stream:
            line = line.strip()
            if not line:
                continue
            try:
                item = json.loads(line)
            except Exception:
                continue
            if item.get("result") == "ok" and "field" in item:
                rows.append(item)
    return rows


def run_revert(changelog_path=None, dry_run=False):
    """回退一次应用：按变更日志把字段还原为改前值。

    日志默认取 Saved/NibsTextureStream 下最新的 apply_*.jsonl 或 revert_*.jsonl。
    回退本身也写 revert_*.jsonl，因此再执行一次等于重做。
    """
    path = changelog_path or _latest_changelog()
    if not path or not os.path.isfile(path):
        unreal.log_error("[NibsTS] 找不到变更日志，无法回退。")
        return

    rows = _read_changelog(path)
    if not rows:
        unreal.log_warning("[NibsTS] 日志中没有可回退的记录：%s" % path)
        return

    groups = _texture_group_members()
    enum_fields = {
        "MipGenSettings": ("mip_gen_settings", _enum_members(unreal.TextureMipGenSettings), "MipGen"),
        "PowerOfTwoMode": ("power_of_two_mode", _enum_members(unreal.TexturePowerOfTwoSetting), "PowerOfTwoMode"),
        "CompressionSettings": (
            "compression_settings",
            _enum_members(unreal.TextureCompressionSettings),
            "CompressionSettings",
        ),
    }
    unreal.log("[NibsTS]%s回退来源：%s，共 %d 条字段记录" % ("[预览] " if dry_run else "", path, len(rows)))

    output = None
    if not dry_run:
        output = os.path.join(_output_dir(), "revert_%s.jsonl" % datetime.now().strftime("%Y%m%d_%H%M%S"))

    restored = 0
    skipped = 0
    failed = 0
    stream = open(output, "w", encoding="utf-8") if output else None

    try:
        for item in reversed(rows):
            asset_path = item.get("asset", "")
            field = item.get("field", "")
            before = item.get("before")
            try:
                asset = unreal.EditorAssetLibrary.load_asset(asset_path)
                if asset is None:
                    raise RuntimeError("加载失败")

                if field == "NeverStream":
                    target_value = bool(before)
                    current_value = bool(asset.get_editor_property("never_stream"))
                    if current_value == target_value:
                        skipped += 1
                        continue
                    if dry_run:
                        unreal.log("[NibsTS][预览] %s NeverStream %d -> %d" % (asset_path, current_value, target_value))
                        restored += 1
                        continue
                    asset.set_editor_property("never_stream", target_value)
                elif field == "LODGroup":
                    member = _lookup_member(groups, before)
                    if member is None:
                        raise RuntimeError("无法解析 LOD 组：%s" % before)
                    target_value = _enum_key(member)
                    current_value = _enum_key(asset.get_editor_property("lod_group"))
                    if current_value == target_value:
                        skipped += 1
                        continue
                    if dry_run:
                        unreal.log("[NibsTS][预览] %s LODGroup %s -> %s" % (asset_path, current_value, target_value))
                        restored += 1
                        continue
                    asset.set_editor_property("lod_group", member)
                elif field in enum_fields:
                    prop_name, members, label = enum_fields[field]
                    member = _lookup_member(members, before)
                    if member is None:
                        raise RuntimeError("无法解析 %s：%s" % (label, before))
                    target_value = _enum_key(member)
                    current_value = _enum_key(asset.get_editor_property(prop_name))
                    if current_value == target_value:
                        skipped += 1
                        continue
                    if dry_run:
                        unreal.log("[NibsTS][预览] %s %s %s -> %s" % (asset_path, field, current_value, target_value))
                        restored += 1
                        continue
                    asset.set_editor_property(prop_name, member)
                else:
                    raise RuntimeError("未知字段：%s" % field)

                unreal.EditorAssetLibrary.save_loaded_asset(asset, True)
                restored += 1
                stream.write(
                    json.dumps(
                        {
                            "time": datetime.now().isoformat(timespec="seconds"),
                            "asset": asset_path,
                            "field": field,
                            "before": current_value,
                            "after": target_value,
                            "result": "ok",
                        },
                        ensure_ascii=False,
                    )
                    + "\n"
                )
                unreal.log("[NibsTS] 已还原 %s %s -> %s" % (asset_path, field, target_value))
            except Exception as exc:
                failed += 1
                if stream is not None:
                    stream.write(
                        json.dumps(
                            {
                                "time": datetime.now().isoformat(timespec="seconds"),
                                "asset": asset_path,
                                "field": field,
                                "result": "failed",
                                "error": str(exc),
                            },
                            ensure_ascii=False,
                        )
                        + "\n"
                    )
                unreal.log_error("[NibsTS] 还原失败 %s %s：%s" % (asset_path, field, exc))
    finally:
        if stream is not None:
            stream.close()

    unreal.log("[NibsTS] 回退%s：还原 %d，已是原值 %d，失败 %d" % ("预览完成" if dry_run else "完成", restored, skipped, failed))
    if output:
        unreal.log("[NibsTS] 回退日志：%s" % output)


PROFILE_MARKER_BEGIN = "; >>> NIBS-T03 BEGIN"
PROFILE_MARKER_END = "; <<< NIBS-T03 END"

# 90Hz 目标下的初始口径：只降 mip 上限；MinMagFilter 必须沿用引擎默认，
# 否则会顺带改变过滤质量（Effects 默认 linear，其余默认 aniso）。
PROFILE_GROUPS = [
    ("TEXTUREGROUP_World", 2048, "aniso"),
    ("TEXTUREGROUP_WorldNormalMap", 1024, "aniso"),
    ("TEXTUREGROUP_WorldSpecular", 1024, "aniso"),
    ("TEXTUREGROUP_Character", 1024, "aniso"),
    ("TEXTUREGROUP_Effects", 512, "linear"),
    ("TEXTUREGROUP_Skybox", 2048, "aniso"),
]

# 流送池：Quest 3 为 8GB 统一内存，512MB 为保守值；LimitPoolSizeToVRAM 防止超出实际可用显存
PROFILE_CVARS = [
    ("r.TextureStreaming", 1),
    ("r.Streaming.PoolSize", 512),
    ("r.Streaming.LimitPoolSizeToVRAM", 1),
]


def _profile_path():
    config_dir = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_config_dir())
    return os.path.normpath(os.path.join(config_dir, "DefaultDeviceProfiles.ini"))


def _build_profile_block():
    lines = [PROFILE_MARKER_BEGIN, "[Android DeviceProfile]"]
    for group, max_lod, minmag in PROFILE_GROUPS:
        lines.append(
            "+TextureLODGroups=(Group=%s,MinLODSize=1,MaxLODSize=%d,LODBias=0,"
            "MinMagFilter=%s,MipFilter=point,MipGenSettings=TMGS_SimpleAverage)" % (group, max_lod, minmag)
        )
    for name, value in PROFILE_CVARS:
        lines.append("+CVars=%s=%s" % (name, value))
    lines.append(PROFILE_MARKER_END)
    return "\n".join(lines) + "\n"


def _strip_profile_block(text):
    begin = text.find(PROFILE_MARKER_BEGIN)
    if begin < 0:
        return text
    end = text.find(PROFILE_MARKER_END, begin)
    if end < 0:
        return text[:begin]
    return text[:begin] + text[end + len(PROFILE_MARKER_END):].lstrip("\r\n")


def _read_text(path):
    if not os.path.isfile(path):
        return ""
    with open(path, "r", encoding="utf-8") as stream:
        return stream.read()


def run_profile_audit():
    """只读：显示设备档现状与本工具的目标口径。"""
    path = _profile_path()
    text = _read_text(path)
    unreal.log("[NibsTS] 设备档：%s（%s）" % (path, "存在" if os.path.isfile(path) else "不存在"))
    if PROFILE_MARKER_BEGIN not in text:
        unreal.log("[NibsTS] 未写入流送上限：所有组继承引擎默认 MaxLODSize=16384，等于不限制")
    else:
        start = text.find(PROFILE_MARKER_BEGIN)
        end = text.find(PROFILE_MARKER_END, start)
        for line in text[start:end].splitlines():
            if line.startswith("+TextureLODGroups") or line.startswith("+CVars"):
                unreal.log("[NibsTS]   %s" % line)
    unreal.log(
        "[NibsTS] 目标口径：%s"
        % "，".join(
            "%s=%d" % (group.replace("TEXTUREGROUP_", ""), lod) for group, lod, _ in PROFILE_GROUPS
        )
    )
    unreal.log("[NibsTS] 流送池口径：%s" % "，".join("%s=%s" % item for item in PROFILE_CVARS))

    # 对比当前环境实际生效值，用于判断设备档有没有被套用
    for name, expected in PROFILE_CVARS:
        try:
            actual = unreal.SystemLibrary.get_console_variable_int_value(name)
        except Exception:
            continue
        state = "已生效" if str(actual) == str(expected) else "未生效"
        unreal.log("[NibsTS]   实际 %s = %s（目标 %s，%s）" % (name, actual, expected, state))


def run_profile_apply():
    """写入设备档的 [Android DeviceProfile] 流送上限，写入前备份整份文件。"""
    path = _profile_path()
    original = _read_text(path)
    backup = os.path.join(_output_dir(), "profile_backup_%s.ini" % datetime.now().strftime("%Y%m%d_%H%M%S"))
    with open(backup, "w", encoding="utf-8") as stream:
        stream.write(original)

    base = _strip_profile_block(original)
    if base.strip():
        base = base.rstrip("\r\n") + "\n\n"
    directory = os.path.dirname(path)
    if not os.path.isdir(directory):
        os.makedirs(directory)
    with open(path, "w", encoding="utf-8") as stream:
        stream.write(base + _build_profile_block())

    unreal.log("[NibsTS] 已写入设备档：%s" % path)
    unreal.log("[NibsTS] 备份：%s" % backup)
    unreal.log("[NibsTS] 生效范围：cook 后的 Android 包；编辑器预览需切换 Preview Device Profile。")


def run_profile_revert():
    """移除本工具写入的段落；有备份时按最新备份整份还原。"""
    path = _profile_path()
    directory = _output_dir()
    candidates = sorted(
        os.path.join(directory, name)
        for name in os.listdir(directory)
        if name.startswith("profile_backup_") and name.endswith(".ini")
    )

    if not candidates:
        text = _read_text(path)
        if PROFILE_MARKER_BEGIN not in text:
            unreal.log_warning("[NibsTS] 无备份，且设备档里没有 NIBS-T03 段落，无需回退。")
            return
        with open(path, "w", encoding="utf-8") as stream:
            stream.write(_strip_profile_block(text))
        unreal.log("[NibsTS] 已移除设备档中的 NIBS-T03 段落（无备份，其余内容保持原样）。")
        return

    latest = candidates[-1]
    with open(latest, "r", encoding="utf-8") as stream:
        content = stream.read()
    with open(path, "w", encoding="utf-8") as stream:
        stream.write(content)
    unreal.log("[NibsTS] 已按备份还原设备档：%s" % latest)


def _editor_world():
    try:
        return unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    except Exception:
        try:
            return unreal.EditorLevelLibrary.get_editor_world()
        except Exception:
            return None


def run_apply_to_session():
    """把设备档 CVar 应用到当前编辑器会话，便于在 PC 上验证池行为（不改任何文件）。"""
    world = _editor_world()
    unreal.log("[NibsTS] 应用设备档 CVar 到当前会话：")
    for name, value in PROFILE_CVARS:
        command = "%s %s" % (name, value)
        try:
            unreal.SystemLibrary.execute_console_command(world, command)
            unreal.log("[NibsTS]   已执行 %s" % command)
        except Exception as exc:
            unreal.log_warning("[NibsTS]   执行失败 %s：%s" % (command, exc))

    for name, expected in PROFILE_CVARS:
        try:
            actual = unreal.SystemLibrary.get_console_variable_int_value(name)
        except Exception:
            continue
        state = "已生效" if str(actual) == str(expected) else "未生效"
        unreal.log("[NibsTS]   校验 %s = %s（目标 %s，%s）" % (name, actual, expected, state))

    unreal.log(
        "[NibsTS] 说明：以上只影响当前会话的 CVar。纹理组的 MaxLODSize 与移动端渲染路径"
        "不通过脚本生效，需在 Device Profiles 面板 Set as Preview Device Profile，"
        "或用 Play 下拉的 Mobile Preview 查看。"
    )


def open_output_dir():
    directory = _output_dir()
    unreal.log("[NibsTS] 输出目录：%s" % directory)
    try:
        os.startfile(directory)
    except Exception as exc:
        unreal.log_warning("[NibsTS] 打开目录失败：%s（可手动访问上述路径）" % exc)


def main(argv):
    args = list(argv[1:])
    mode = args[0].strip().lower() if args else "audit"
    target = args[1] if len(args) > 1 else None
    if mode in ("level", "audit_level"):
        run_audit(target, mode="level")
    elif mode == "audit":
        run_audit(target, mode="selection")
    elif mode == "apply":
        run_apply(target)
    elif mode == "revert":
        run_revert(target)
    elif mode == "revert_preview":
        run_revert(target, dry_run=True)
    elif mode == "open":
        open_output_dir()
    elif mode == "profile_audit":
        run_profile_audit()
    elif mode == "profile_apply":
        run_profile_apply()
    elif mode == "profile_revert":
        run_profile_revert()
    elif mode == "session_apply":
        run_apply_to_session()
    else:
        unreal.log_error(
            "[NibsTS] 未知模式：%s（可用：audit_level / audit / apply / revert / revert_preview / open / profile_audit / profile_apply / profile_revert）" % mode
        )


if __name__ == "__main__":
    main(sys.argv)