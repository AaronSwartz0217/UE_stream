# UE_stream · NIBS 纹理流送批处理工具（T-03）

NIBS（UE 5.4.4 / Quest 3）项目中用于纹理流送的编辑器侧批处理工具。**Python 负责审计与设备档；资产的写入与回退统一在 C++ 面板逐项勾选执行，且可字段级回退。**

本仓库是工具源码的版本管理与分发位置；实际运行时文件部署在项目的 `Content/Python` 下。

## 目录结构

```
init_unreal.py                编辑器启动时注册 Python 菜单入口
NibsTools/__init__.py         包初始化
NibsTools/texture_stream.py   审计 / 设备档 / 回退预览（不再写资产）
Plugins/NibsPerf/...          C++ 面板：检测、逐项勾选修复、写入与回退
```

## 部署位置

| 本仓库 | 项目内路径 |
|---|---|
| `init_unreal.py` | `D:\nibs\Content\Python\init_unreal.py` |
| `NibsTools\*.py` | `D:\nibs\Content\Python\NibsTools\` |
| `Plugins\NibsPerf\*` | `D:\nibs\Plugins\NibsPerf\` |

资产写入入口：**Tools > NIBS > NIBS 纹理流送面板（可勾选）**。Python 菜单中的应用/回退写入已停用，只保留审计、设备档与回退预览。

前置条件：`Seamless.uproject` 中启用 `PythonScriptPlugin` 与 `EditorScriptingUtilities`，首次启用后需重启一次编辑器。

## 使用

菜单 **Tools > NIBS 纹理流送**：

| 序号 | 菜单项 | 是否改资产 |
|---|---|---|
| 1 | 审计当前关卡 | 否 |
| 2 | 审计选中资产 / 关卡物体 | 否 |
| 3 | 按白名单应用 | 已停用（改用 C++ 面板） |
| 4 | 打开输出目录 | 否 |
| 5 | 回退：预览 | 否 |
| 6 | 回退：执行 | 已停用（改用 C++ 面板） |
| 7 | 设备档：预览流送上限 | 否 |
| 8 | 设备档：写入流送上限 | 是（改配置） |
| 9 | 设备档：回退 | 是（移除标记段） |

命令行等价：

```
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" audit_level
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" audit
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" revert_preview
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" profile_audit
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" profile_apply
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" profile_revert
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" open
```

流程：审计报告用于核对 → C++ 面板检测并逐项勾选修复 → 执行 → 在面板「回退批次」选择日志回退。应用或回退后，若当前有打开的关卡，面板会自动执行 Build Texture Streaming 重建当前关卡的纹理流送数据，避免与 T-06 批量 LOD 的自动重建行为不对称。

## 判定规则

按顺序短路，命中即跳过并写入 `reason`：

| 顺序 | 条件 | 结果 |
|---|---|---|
| 1 | 路径不在 `/Game/` | `SKIP_ENGINE` |
| 2 | 已启用 VirtualTextureStreaming | `SKIP_VT` |
| 3 | 压缩设置为 UI 用途 | `SKIP_UI` |
| 4 | LODGroup 属 UI / Lightmap / Shadowmap / RenderTarget 等 | `SKIP_PROTECTED` |
| 5 | 短边小于 256 | `SKIP_SMALL` |
| 6 | 仅 1 级 mip、已是 2 的幂且 MipGen 已从纹理组生成 | `SKIP_NEEDS_REIMPORT`（需缩尺寸或重导源图） |
| 7 | 已可流送且无需其他修复 | `SKIP_NOOP` |

修复项拆成 5 个独立开关，行与修复项都勾选后才会写入：

| 修复项 | 动作 | 是否重编 |
|---|---|---|
| `STREAM` | `NeverStream` 1 -> 0（仅已是 2 的幂的贴图） | 否（默认打开） |
| `GROUP` | 法线图 `LODGroup` World -> WorldNormalMap | 是 |
| `MIP` | `MipGenSettings` -> FromTextureGroup | 是 |
| `RESIZE` | 非 2 的幂 -> 最近 2 的幂（逼近压缩） | 是 |
| `COMP` | 未压缩像素格式 -> Compression Default | 是 |

`RESIZE` 的逼近压缩示例：`3333x4747 -> 4096x4096`，`4292x864 -> 4096x1024`；目标会按 Quest 3 设备档上限成对减半，长宽比可能变化。非 2 的幂贴图不能单独取消 `NeverStream`（引擎 `ValidateSettingsAfterImportOrEdit` 会强制改回 1），因此 `RESIZE` 会一并把 `NeverStream` 置 0。`MipGenSettings=LeaveExistingMips` 会阻止缩放，勾选 `RESIZE` 时面板会一并改为 `FromTextureGroup`。

面板另有「Quest3 打包」列：按 Quest 3 组上限与当前 mip 状态估算打包后的最大 mip（与引擎 `CalculateLODBias` 同口径）；`NoMipmaps` 会绕过上限。

## 设备档（第三道闸门）

资产侧的 `NeverStream` 只决定「能不能流送」，每组允许多大由设备档决定。工程原本没有 `Config/DefaultDeviceProfiles.ini`，所有组继承引擎默认 `MaxLODSize=16384`，等于不限制。

菜单 8 只写入 **Meta Quest 3** 的覆盖段落（标记段落，可安全移除）；Quest 2 / Quest Pro 及其他 Android 设备继承引擎默认：

```ini
; >>> NIBS-T03 BEGIN
[Meta_Quest_3 DeviceProfile]
+TextureLODGroups=(Group=TEXTUREGROUP_World,MinLODSize=1,MaxLODSize=4096,...)
+TextureLODGroups=(Group=TEXTUREGROUP_WorldNormalMap,MinLODSize=1,MaxLODSize=2048,...)
+TextureLODGroups=(Group=TEXTUREGROUP_WorldSpecular,MinLODSize=1,MaxLODSize=2048,...)
+TextureLODGroups=(Group=TEXTUREGROUP_Character,MinLODSize=1,MaxLODSize=2048,...)
+TextureLODGroups=(Group=TEXTUREGROUP_Effects,MinLODSize=1,MaxLODSize=1024,...)
+TextureLODGroups=(Group=TEXTUREGROUP_Skybox,MinLODSize=1,MaxLODSize=4096,...)
+CVars=r.TextureStreaming=1
+CVars=r.Streaming.PoolSize=1024
+CVars=r.Streaming.LimitPoolSizeToVRAM=1
; <<< NIBS-T03 END
```

- 同时写入 `Config/DefaultScalability.ini` 的 `[TextureQuality@1]` 标记段（`r.Streaming.PoolSize=1024`、`r.Streaming.LimitPoolSizeToVRAM=1`）。`r.Streaming.PoolSize` 属于 `ECVF_Scalability`，只写设备档会被引擎 `BaseScalability.ini` 的 600MB 默认值覆盖。
- 写入前把两份配置分别备份到 `Saved/NibsTextureStream/profile_backup_<时间戳>.ini` 和 `scalability_backup_<时间戳>.ini`（仅供人工查看）。
- 菜单 9 只移除两处标记段落，**不会**用备份整份覆盖配置。
- 生效范围是 cook 后的 Quest 3 包；编辑器预览需切换 Preview Device Profile。

## 产物

输出目录 `D:\nibs\Saved\NibsTextureStream\`：

| 文件 | 产生时机 |
|---|---|
| `audit_level_<时间戳>.csv` | 审计当前关卡 |
| `audit_selection_<时间戳>.csv` | 审计选中资产 |
| `apply_<时间戳>.jsonl` | 应用，逐条记录 `asset / field / before / after` |
| `revert_<时间戳>.jsonl` | 回退，结构一致，可重做 |

## 回退

- 精度为字段级，还原 `NeverStream / LODGroup / MipGenSettings / PowerOfTwoMode / CompressionSettings`。
- 幂等：已是改前值时跳过。
- C++ 面板「回退批次」下拉可选择任意一次 `apply_*.jsonl`，不再只能回退最近一次。
- 回退本身写 `revert_*.jsonl`，对同一批次再回退一次等于重做。
- `Saved` 被清空或换机器后回退能力消失；需要保底时把日志与确认后的 CSV 一并入库。
- 回退后会自动重建当前关卡的纹理流送数据；未打开的关卡需要分别打开后执行 Build Texture Streaming。
- 用编辑器 Ctrl+Z 撤销应用不会触发自动重建，撤销后需手动执行 Build > Build Texture Streaming。

## 已知限制

- 拿不到 Niagara 与 Landscape 材质上的贴图。
- 材质实例中单独替换的贴图已支持，仍需复测确认覆盖情况。
- 设备档写入只覆盖 Meta Quest 3；其他设备按引擎默认口径评估。
- Python 审计中的 mip 数不可见时，会跳过「仅 1 级 mip」判定，以 C++ 面板结果为准。

## 同步流程

项目内 `Content/Python` 为运行位置，本仓库为版本记录。改动后按以下顺序同步：

```
Copy-Item D:\nibs\Content\Python\NibsTools\*.py D:\UE_stream\NibsTools\ -Force
Copy-Item D:\nibs\Content\Python\init_unreal.py D:\UE_stream\init_unreal.py -Force
Copy-Item D:\nibs\Plugins\NibsPerf\Source\NibsPerf\Private\Editor\* -Destination D:\UE_stream\Plugins\NibsPerf\Source\NibsPerf\Private\Editor\ -Force -Recurse
git -C D:\UE_stream add -A
git -C D:\UE_stream commit -m "<说明>"
git -C D:\UE_stream push
```

## 版本记录

| 提交 | 内容 |
|---|---|
| 首个提交 | 两个审计入口、8 条判定规则、白名单应用、字段级回退 |
| 修复 | 输出目录改为绝对路径，修复「打开输出目录」报 `WinError 2` |
| 新增 | 入口 2 支持选中关卡物体（视口或大纲），按组件展开材质取贴图；审计结束后打印全局 `r.TextureStreaming` 状态与无需改动结论 |
| T-03 修订 | 修复项拆分为 STREAM / GROUP / MIP / RESIZE / COMP；新增「逼近压缩」建议尺寸与 Quest3 打包尺寸列；写入改为 C++ 面板唯一入口（事务、保存校验、取消、按批次回退）；设备档改为只写 Meta_Quest_3 |