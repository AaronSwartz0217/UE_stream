"""NIBS 纹理流送批处理工具（T-03）。

职责划分：
    audit_level    —— 只读：扫描当前打开的关卡，输出 CSV 审计报告。
    audit          —— 只读：扫描内容浏览器中选中的贴图 / 材质 / 文件夹。
    apply          —— 已停用写入：资产写入统一由 C++ 面板执行。
    revert         —— 已停用写入：回退统一由 C++ 面板执行（按批次选择）。
    revert_preview —— 只读：打印某次变更日志将要还原的字段。
    profile_audit  —— 只读：显示设备档（DefaultDeviceProfiles.ini）现状与目标口径。
    profile_apply  —— 写入 Meta Quest 3 组的 MaxLODSize 覆盖，写入前备份整份文件。
    profile_revert —— 只移除本工具写入的 NIBS-T03 标记段，不改动其他内容。

用法（编辑器 Output Log / Python 命令行）：
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" audit_level
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" audit
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" revert_preview
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" profile_audit
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" profile_apply
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" profile_revert

    需要指定某一次日志时，在命令后追加日志绝对路径：
    py "D:/nibs/Content/Python/NibsTools/texture_stream.py" revert_preview "D:/nibs/Saved/NibsTextureStream/apply_20261204_1130.jsonl"

资产写入入口：
    Tools > NIBS > NIBS 纹理流送面板（可勾选）
    面板把修复项拆成 STREAM / 组归 / MIP / 逼近 / COMP，默认只执行安全的 STREAM；
    MIP / 逼近等会重编贴图的修复必须逐项勾选。

判定依据（与引擎一致）：
    UTexture::IsPossibleToStream()
        NeverStream == true                        -> 不参与流送
        LODGroup == TEXTUREGROUP_UI                -> 不参与流送
        MipGenSettings == TMGS_NoMipmaps           -> 不参与流送
        源图非 2 的幂且未开 PowerOfTwoMode          -> 不参与流送
    参考：Engine\\Source\\Runtime\\Engine\\Private\\Texture.cpp IsPossibleToStream

    MaxLODSize 口径（TextureLODSettings.cpp CalculateLODBias）：
        逐级减半直到 CeilLogTwo(尺寸) <= CeilLogTwo(MaxLODSize)；
        NoMipmaps 直接跳过上限（返回 0）。
"""

import csv
import json
import os
import sys
from datetime import datetime

import unreal

TOOL_VERSION = "1.1"
OUTPUT_DIR_NAME = "NibsTextureStream"
MIN_STREAM_SIZE = 256

# Quest 3 设备档（DefaultDeviceProfiles.ini 的 NIBS-T03 段）的纹理组上限；
# 未列出的组不限制，继承引擎默认 16384。
QUEST3_CAPS = {
    "TEXTUREGROUPWORLD": 4096,
    "TEXTUREGROUPWORLDNORMALMAP": 2048,
    "TEXTUREGROUPWORLDSPECULAR": 2048,
    "TEXTUREGROUPCHARACTER": 2048,
    "TEXTUREGROUPEFFECTS": 1024,
    "TEXTUREGROUPSKYBOX": 4096,
}
MAX_TEXTURE_DIM = 16384

UNCOMPRESSED_FORMATS = {
    "PF_B8G8R8A8",
    "PF_R8G8B8A8",
    "PF_FloatRGBA",
    "PF_A16B16G16R16F",
    "PF_R32G32B32A32_FLOAT",
}

# 这些压缩设置即使像素未压缩也不能直接改 Default，否则会破坏数据语义
SPECIAL_COMPRESSION = {
    "TCHDR",
    "TCHDRCOMPRESSED",
    "TCVECTORDISPLACEMENTMAP",
    "TCMASKS",
    "TCGRAYSCALE",
    "TCALPHA",
    "TCDISPLACEMENTMAP",
}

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
    "pixel_format",
    "compression",
    "mip_gen",
    "streams_now",
    "fixes",
    "plan",
    "suggested_size",
    "effective_size",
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


def _floor_log2(value):
    result = 0
    while value > 1:
        value >>= 1
        result += 1
    return result


def _ceil_log2(value):
    result = 0
    power = 1
    while power < value:
        power <<= 1
        result += 1
    return result


def _nearest_power_of_two(value):
    """最近的 2 的幂：3333 -> 4096，4747 -> 4096，4292 -> 4096。"""
    if value <= 1:
        return 1
    lower = 1
    while lower <= value // 2:
        lower <<= 1
    upper = lower * 2
    return lower if (value - lower) <= (upper - value) else upper


def _cap_for_group(lod_key):
    return QUEST3_CAPS.get(lod_key, 0)


def _compute_resize_target(size_x, size_y, cap):
    """逼近压缩目标：各轴取最近 2 的幂，再按设备上限成对减半（保持长宽比）。"""
    if size_x <= 0 or size_y <= 0:
        return 0, 0
    target_x = _nearest_power_of_two(size_x)
    target_y = _nearest_power_of_two(size_y)
    while (cap > 0 and (target_x > cap or target_y > cap)) or target_x > MAX_TEXTURE_DIM or target_y > MAX_TEXTURE_DIM:
        target_x = max(1, target_x >> 1)
        target_y = max(1, target_y >> 1)
    return target_x, target_y


def _effective_size(size_x, size_y, cap, mip_key):
    """Quest 3 打包后的最大 mip；NoMipmaps 绕过上限。返回 (label, capped)。"""
    if mip_key == "TMGSNOMIPMAPS":
        return "绕过上限（无 mip）", False
    if cap <= 0:
        return "%dx%d" % (size_x, size_y), False
    top_lod = _floor_log2(max(size_x, size_y))
    cap_lod = _ceil_log2(cap)
    bias = max(0, top_lod - cap_lod)
    effective_x = max(1, size_x >> bias)
    effective_y = max(1, size_y >> bias)
    return "%dx%d" % (effective_x, effective_y), (effective_x, effective_y) != (size_x, size_y)


def _pixel_format(tex):
    """从资产注册表标签读取平台像素格式（等价 C++ 面板的 GetPlatformData()->PixelFormat）。"""
    try:
        data = unreal.EditorAssetLibrary.find_asset_data(_package_path(tex))
        value = data.get_tag_value("Format")
        if value:
            return str(value)
    except Exception:
        pass
    return ""


def _texture_num_mips(tex):
    """尽力读取 mip 数；Python 不可见时返回 0（跳过仅 1 级 mip 的判定）。"""
    try:
        return int(tex.get_editor_property("num_mips"))
    except Exception:
        return 0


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


def _evaluate(path, lod_key, mip_key, comp_key, sx, sy, num_mips, never_stream, is_vt, forced_pow2, pixel_format):
    """返回 (skip, fixes, target_lod_group, reason, streams_now, suggested)。

    与 C++ 面板 NibsTextureStreamScanner.cpp 的 EvaluatePlan 保持同一判定顺序：
        STREAM   取消 NeverStream（安全，不重编）
        GROUP    法线图 World -> WorldNormalMap（会重编）
        MIP      MipGenSettings -> FromTextureGroup（会重编）
        RESIZE   非 2 的幂 -> 最近 2 的幂（逼近压缩，会重编）
        COMP     未压缩像素格式 -> Default（会重编）
    """
    pow2 = _is_power_of_two(sx) and _is_power_of_two(sy)
    streams_now = (not never_stream) and lod_key != "TEXTUREGROUPUI" and mip_key != "TMGSNOMIPMAPS" and (pow2 or forced_pow2)
    cap = _cap_for_group(lod_key)

    def skip(code, reason):
        return code, [], "", reason, streams_now, (0, 0)

    if not path.startswith("/Game/"):
        return skip("SKIP_ENGINE", "非 /Game/ 内容，不处理")
    if is_vt:
        return skip("SKIP_VT", "已开启 VirtualTextureStreaming")
    if comp_key in ("TCUSERINTERFACE2D", "TCEDITORICON"):
        return skip("SKIP_UI", "压缩设置为 UI 用途（TC_UserInterface2D / TC_EditorIcon），不参与场景流送")
    if lod_key in PROTECTED_GROUPS:
        return skip("SKIP_PROTECTED", "LOD 组 %s 不允许流送或不应改动" % lod_key)
    if min(sx, sy) < MIN_STREAM_SIZE:
        return skip("SKIP_SMALL", "尺寸 %dx%d 小于 %d，流送无收益" % (sx, sy, MIN_STREAM_SIZE))

    # 仅 1 级 mip 且已是 2 的幂、MipGen 已从纹理组生成：改属性补不出 mip 链
    if num_mips == 1 and mip_key != "TMGSNOMIPMAPS" and pow2:
        return skip("SKIP_NEEDS_REIMPORT", "仅 1 级 mip 且 MipGen 已从纹理组生成，改属性无法补 mip；需缩尺寸或重导源图")

    target = ""
    if comp_key.startswith("TCNORMALMAP") and lod_key == "TEXTUREGROUPWORLD":
        target = "TEXTUREGROUP_WORLDNORMALMAP"

    fixes = []
    reasons = []

    needs_resize = (not pow2) and (not forced_pow2)

    # 非 2 的幂下单独取消 NeverStream 会被引擎校验还原，必须和逼近压缩一起写
    if never_stream and not needs_resize:
        fixes.append("STREAM")
        reasons.append("NeverStream=1：整张贴图常驻显存；安全项，不重编贴图")

    if target:
        fixes.append("GROUP")
        reasons.append("法线图归组 %s -> %s（会重编贴图，可能影响采样）" % (lod_key, target))

    suggested = (0, 0)
    if needs_resize:
        suggested = _compute_resize_target(sx, sy, cap)
        if suggested[0] > 0:
            fixes.append("RESIZE")
            resize_reason = "尺寸 %dx%d 非 2 的幂；逼近压缩到 %dx%d（重编贴图，长宽比会变）" % (
                sx, sy, suggested[0], suggested[1]
            )
            if num_mips and num_mips <= 1:
                resize_reason += "；重建后会按 MipGen 生成 mip 链"
            if never_stream:
                resize_reason += "；会一并取消 NeverStream（非 2 的幂下单独取消会被引擎校验还原）"
            reasons.append(resize_reason)

    if mip_key == "TMGSNOMIPMAPS":
        fixes.append("MIP")
        reasons.append("MipGenSettings=NoMipmaps：无 mip 链无法流送；改为 FromTextureGroup 会重编贴图并生成 mip")
    elif mip_key == "TMGSLEAVEEXISTINGMIPS" and needs_resize:
        fixes.append("MIP")
        reasons.append("MipGenSettings=LeaveExistingMips 会阻止缩放；应用逼近压缩时一并改为 FromTextureGroup")

    if (
        pixel_format in UNCOMPRESSED_FORMATS
        and comp_key not in SPECIAL_COMPRESSION
        and comp_key != "TCDEFAULT"
    ):
        fixes.append("COMP")
        reasons.append("未压缩像素格式（%s）；压缩改为 Default（PC 走 DXT，Android 走 ASTC，会重编）" % pixel_format)

    if not fixes:
        if pixel_format in UNCOMPRESSED_FORMATS:
            return skip("SKIP_UNCOMPRESSED_NO_FIX", "像素格式未压缩，但当前压缩设置不宜自动改 Default（HDR/遮罩/位移或已是 Default）；需人工确认")
        return skip("SKIP_NOOP", "已是可流送状态且无需修复")

    return "", fixes, target, "；".join(reasons), streams_now, suggested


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
    pixel_format = _pixel_format(tex)
    num_mips = _texture_num_mips(tex)

    skip, fixes, target_key, reason, streams_now, suggested = _evaluate(
        path, lod_key, mip_key, comp_key, sx, sy, num_mips, never_stream, is_vt, forced_pow2, pixel_format
    )

    refs = _referencers(path)
    if refs is None:
        ref_count = "unknown"
        ref_text = "unknown"
    else:
        ref_count = len(refs)
        ref_text = ";".join(sorted(refs)[:5])

    cap = _cap_for_group(lod_key)
    effective_label, _ = _effective_size(sx, sy, cap, mip_key)
    plan = skip if skip else "+".join(fixes)

    return {
        "level": "",
        "asset_path": path,
        "asset_name": tex.get_name(),
        "source": source,
        "current_lod_group": lod_key,
        "target_lod_group": target_key,
        "never_stream_before": int(never_stream),
        "never_stream_after": 0
        if ("STREAM" in fixes or ("RESIZE" in fixes and never_stream))
        else int(never_stream),
        "size_x": sx,
        "size_y": sy,
        "mip0_mb_raw": round(sx * sy * 4 / 1048576.0, 3),
        "pixel_format": pixel_format,
        "compression": comp_key,
        "mip_gen": mip_key,
        "streams_now": int(streams_now),
        "fixes": "+".join(fixes),
        "plan": plan,
        "suggested_size": "%dx%d" % suggested if suggested[0] > 0 else "",
        "effective_size": effective_label,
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

    fix_counts = {}
    skip_counts = {}
    for row in rows:
        for fix in [item for item in row["fixes"].split("+") if item]:
            fix_counts[fix] = fix_counts.get(fix, 0) + 1
        if row["plan"].startswith("SKIP_"):
            skip_counts[row["plan"]] = skip_counts.get(row["plan"], 0) + 1

    unreal.log("[NibsTS] 审计完成，报告：%s" % csv_path)
    for fix in sorted(fix_counts):
        unreal.log("[NibsTS]   %s = %d" % (fix, fix_counts[fix]))
    for plan in sorted(skip_counts):
        unreal.log("[NibsTS]   %s = %d" % (plan, skip_counts[plan]))

    actionable = len([row for row in rows if row["fixes"]])
    if actionable > 0:
        unreal.log("[NibsTS] 共有 %d 行可修。写入请用 C++ 面板：Tools > NIBS > NIBS 纹理流送面板（可勾选）。" % actionable)
        unreal.log("[NibsTS] 面板默认只执行 STREAM；MIP / 逼近 / 归组 / COMP 会重编贴图，需逐项勾选确认。")
    else:
        unreal.log("[NibsTS] 结论：本范围无需改动，贴图要么已可流送，要么不满足流送条件。")
    return csv_path


def run_apply(csv_path=None):
    """已停用 Python 侧资产写入：统一由 C++ 面板执行。"""
    unreal.log_error("[NibsTS] Python 侧资产写入已停用。")
    unreal.log_error("[NibsTS] 请用 Tools > NIBS > NIBS 纹理流送面板（可勾选）：检测后逐项勾选修复，再点「执行勾选」。")
    if csv_path:
        unreal.log_error("[NibsTS] 审计报告仍可用于核对：%s" % csv_path)
    unreal.log_error("[NibsTS] 本命令不会修改任何资产。")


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


def run_revert(changelog_path=None, dry_run=True):
    """只读预览某次变更日志要还原的字段；写资产统一由 C++ 面板执行。"""
    if not dry_run:
        unreal.log_error("[NibsTS] Python 侧回退写入已停用。")
        unreal.log_error("[NibsTS] 请用 Tools > NIBS > NIBS 纹理流送面板（可勾选）：在「回退批次」选择日志后点「回退所选批次」。")
        unreal.log_error("[NibsTS] 本命令不会修改任何资产。")
        return

    path = changelog_path or _latest_changelog()
    if not path or not os.path.isfile(path):
        unreal.log_error("[NibsTS] 找不到变更日志，无法预览回退。")
        return

    rows = _read_changelog(path)
    if not rows:
        unreal.log_warning("[NibsTS] 日志中没有可回退的记录：%s" % path)
        return

    unreal.log("[NibsTS][预览] 回退来源：%s，共 %d 条字段记录" % (path, len(rows)))
    for item in reversed(rows):
        unreal.log(
            "[NibsTS][预览] %s %s：%s -> %s"
            % (item.get("asset", ""), item.get("field", ""), item.get("before"), item.get("after"))
        )
    unreal.log("[NibsTS][预览] 完成；实际回退请在 C++ 面板选择该批次执行。")


PROFILE_MARKER_BEGIN = "; >>> NIBS-T03 BEGIN"
PROFILE_MARKER_END = "; <<< NIBS-T03 END"
SCALABILITY_MARKER_BEGIN = "; >>> NIBS-T03 SCALABILITY BEGIN"
SCALABILITY_MARKER_END = "; <<< NIBS-T03 SCALABILITY END"
SCALABILITY_SECTION = "TextureQuality@1"

# 只覆盖 Meta Quest 3：Quest 2 / Quest Pro 及其他 Android 设备继承引擎默认（不限 mip）。
# MinMagFilter 必须沿用引擎默认，否则会顺带改变过滤质量（Effects 默认 linear，其余默认 aniso）。
PROFILE_SECTION = "Meta_Quest_3 DeviceProfile"
PROFILE_GROUPS = [
    ("TEXTUREGROUP_World", 4096, "aniso"),
    ("TEXTUREGROUP_WorldNormalMap", 2048, "aniso"),
    ("TEXTUREGROUP_WorldSpecular", 2048, "aniso"),
    ("TEXTUREGROUP_Character", 2048, "aniso"),
    ("TEXTUREGROUP_Effects", 1024, "linear"),
    ("TEXTUREGROUP_Skybox", 4096, "aniso"),
]

# 流送池：Quest 3 为 8GB 统一内存，本轮测试目标 1024MB；
# r.Streaming.PoolSize 是 ECVF_Scalability 变量，必须同时写 DefaultScalability.ini 才能压过引擎默认的 600。
PROFILE_CVARS = [
    ("r.TextureStreaming", 1),
    ("r.Streaming.PoolSize", 1024),
    ("r.Streaming.LimitPoolSizeToVRAM", 1),
]


def _profile_path():
    config_dir = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_config_dir())
    return os.path.normpath(os.path.join(config_dir, "DefaultDeviceProfiles.ini"))


def _build_profile_block():
    lines = [
        PROFILE_MARKER_BEGIN,
        "; NIBS 纹理流送设备档覆盖（工具 T-03 生成，勿手改本段内的格式）",
        "; 作用：只对 Meta Quest 3 限制各组 MaxLODSize，并让流送池可用",
        "; 说明：Quest 2 / Quest Pro 及其他 Android 设备继承引擎默认（MaxLODSize=16384）",
        "; 回退：删除本段即回到引擎默认",
        "[%s]" % PROFILE_SECTION,
    ]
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


def _scalability_path():
    config_dir = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_config_dir())
    return os.path.normpath(os.path.join(config_dir, "DefaultScalability.ini"))


def _build_scalability_block():
    pool_size = dict(PROFILE_CVARS)["r.Streaming.PoolSize"]
    lines = [
        SCALABILITY_MARKER_BEGIN,
        "; NIBS T-03：项目级可扩展性覆盖，优先于引擎 BaseScalability.ini",
        "; 说明：仅覆盖 TextureQuality@1 的流送池，避免被引擎默认的 600MB 盖掉",
        "[%s]" % SCALABILITY_SECTION,
        "r.Streaming.PoolSize=%s" % pool_size,
        "r.Streaming.LimitPoolSizeToVRAM=1",
        SCALABILITY_MARKER_END,
    ]
    return "\n".join(lines) + "\n"


def _strip_scalability_block(text):
    begin = text.find(SCALABILITY_MARKER_BEGIN)
    if begin < 0:
        return text
    end = text.find(SCALABILITY_MARKER_END, begin)
    if end < 0:
        return text[:begin]
    return text[:begin] + text[end + len(SCALABILITY_MARKER_END):].lstrip("\r\n")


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
        "[NibsTS] 目标设备：%s（只覆盖该设备；其他 Android 设备继承引擎默认）" % PROFILE_SECTION
    )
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

    scale_path = _scalability_path()
    scale_text = _read_text(scale_path)
    if SCALABILITY_MARKER_BEGIN in scale_text:
        unreal.log("[NibsTS] 项目可扩展性覆盖：%s（已写入，打包后优先于引擎默认值）" % scale_path)
    else:
        unreal.log_warning(
            "[NibsTS] 项目可扩展性覆盖：%s（未写入；真机会被引擎 TextureQuality@1 覆盖）" % scale_path
        )


def run_profile_apply():
    """写入 Meta Quest 3 的流送上限；写入前备份整份文件。"""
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

    unreal.log("[NibsTS] 已写入设备档：%s（段落：[%s]）" % (path, PROFILE_SECTION))
    unreal.log("[NibsTS] 备份：%s（仅供人工查看；profile_revert 只按标记段移除，不会整份覆盖）" % backup)

    scale_path = _scalability_path()
    scale_original = _read_text(scale_path)
    scale_backup = os.path.join(
        _output_dir(), "scalability_backup_%s.ini" % datetime.now().strftime("%Y%m%d_%H%M%S")
    )
    with open(scale_backup, "w", encoding="utf-8") as stream:
        stream.write(scale_original)

    scale_base = _strip_scalability_block(scale_original)
    if scale_base.strip():
        scale_base = scale_base.rstrip("\r\n") + "\n\n"
    with open(scale_path, "w", encoding="utf-8") as stream:
        stream.write(scale_base + _build_scalability_block())

    unreal.log("[NibsTS] 已写入项目可扩展性覆盖：%s（段落：[%s]）" % (scale_path, SCALABILITY_SECTION))
    unreal.log("[NibsTS] 备份：%s" % scale_backup)
    unreal.log("[NibsTS] 生效范围：cook 后的 Quest 3 包；其他 Android 设备继承引擎默认。")


def run_profile_revert():
    """只移除本工具写入的 NIBS-T03 标记段，不整份覆盖设备档与可扩展性配置。"""
    path = _profile_path()
    text = _read_text(path)
    if PROFILE_MARKER_BEGIN in text:
        with open(path, "w", encoding="utf-8") as stream:
            stream.write(_strip_profile_block(text))
        unreal.log("[NibsTS] 已移除设备档中的 NIBS-T03 段落；其余内容保持原样。")
    else:
        unreal.log_warning("[NibsTS] 设备档里没有 NIBS-T03 段落，无需回退。")

    scale_path = _scalability_path()
    scale_text = _read_text(scale_path)
    if SCALABILITY_MARKER_BEGIN in scale_text:
        with open(scale_path, "w", encoding="utf-8") as stream:
            stream.write(_strip_scalability_block(scale_text))
        unreal.log("[NibsTS] 已移除项目可扩展性覆盖中的 NIBS-T03 段落。")
    else:
        unreal.log_warning("[NibsTS] 项目可扩展性覆盖里没有 NIBS-T03 段落，无需回退。")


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
        run_revert(target, dry_run=False)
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
            "[NibsTS] 未知模式：%s（可用：audit_level / audit / revert_preview / open / profile_audit / profile_apply / profile_revert；资产写入统一用 C++ 面板）" % mode
        )


if __name__ == "__main__":
    main(sys.argv)