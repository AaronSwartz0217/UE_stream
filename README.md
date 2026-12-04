# UE_stream · NIBS 纹理流送批处理工具（T-03）

NIBS（UE 5.4.4 / Quest 3）项目中用于纹理流送的编辑器侧批处理工具。**先审计出报告，人工勾选白名单，再写入资产，且可字段级回退。**

本仓库是工具源码的版本管理与分发位置；实际运行时文件部署在项目的 `Content/Python` 下。

## 目录结构

```
init_unreal.py            编辑器启动时注册菜单入口
NibsTools/__init__.py     包初始化
NibsTools/texture_stream.py   工具主体：审计 / 应用 / 回退
```

## 部署位置

| 本仓库 | 项目内路径 |
|---|---|
| `init_unreal.py` | `D:\nibs\Content\Python\init_unreal.py` |
| `NibsTools\*.py` | `D:\nibs\Content\Python\NibsTools\` |

前置条件：`Seamless.uproject` 中启用 `PythonScriptPlugin` 与 `EditorScriptingUtilities`，首次启用后需重启一次编辑器。

## 使用

菜单 **Tools > NIBS 纹理流送**：

| 序号 | 菜单项 | 是否改资产 |
|---|---|---|
| 1 | 审计当前关卡 | 否 |
| 2 | 审计选中资产 / 关卡物体 | 否 |
| 3 | 按白名单应用 | 是 |
| 4 | 打开输出目录 | 否 |
| 5 | 回退：预览 | 否 |
| 6 | 回退：执行 | 是（还原） |
| 7 | 设备档：预览流送上限 | 否 |
| 8 | 设备档：写入流送上限 | 是（改配置） |
| 9 | 设备档：回退 | 是（还原） |

命令行等价：

```
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" audit_level
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" audit
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" apply
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" revert_preview
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" revert
py "D:/nibs/Content/Python/NibsTools/texture_stream.py" open
```

流程：审计 → 打开 CSV 在 `approve` 列填 `1` → 应用 → 需要时回退。

## 判定规则

按顺序短路，命中即跳过并写入 `reason`：

| 顺序 | 条件 | 结果 |
|---|---|---|
| 1 | 路径不在 `/Game/` | `SKIP_ENGINE` |
| 2 | 已启用 VirtualTextureStreaming | `SKIP_VT` |
| 3 | LODGroup 属 UI / Lightmap / Shadowmap / RenderTarget 等 | `SKIP_PROTECTED` |
| 4 | `MipGenSettings = TMGS_NoMipmaps` | `FIX_MIP`（apply 改为 TMGS_FromTextureGroup） |
| 5 | 源图非 2 的幂且未设 PowerOfTwoMode | `FIX_POW2`（apply 设 PadToPowerOfTwo） |
| 6 | 短边小于 256 | `SKIP_SMALL` |
| 7 | 已可流送且无需归组 | `SKIP_NOOP` |
| 8 | 其余 | `APPLY` |

`APPLY` 动作：`NeverStream` 置 false；法线族且当前组为 World 时，`LODGroup` 改为 WorldNormalMap。

`FIX_MIP` / `FIX_POW2` 属于修复类动作，勾 `approve=1` 后才会执行，执行时**会重编贴图**：前者生成 mip 链（远景变糊），后者按 2 的幂补齐像素（可能改变平铺与外框）。这两项会让原本无法流送的贴图变成可流送。

## 设备档（第三道闸门）

资产侧的 `NeverStream` 只决定「能不能流送」，每组允许多大由设备档决定。工程原本没有 `Config/DefaultDeviceProfiles.ini`，所有组继承引擎默认 `MaxLODSize=16384`，等于不限制。

菜单 8 写入的内容（标记段落，可安全移除）：

```ini
; >>> NIBS-T03 BEGIN
[Android DeviceProfile]
+TextureLODGroups=(Group=TEXTUREGROUP_World,MinLODSize=1,MaxLODSize=2048,...)
+TextureLODGroups=(Group=TEXTUREGROUP_WorldNormalMap,MinLODSize=1,MaxLODSize=1024,...)
...
+CVars=r.TextureStreaming=1
+CVars=r.Streaming.PoolSize=512
+CVars=r.Streaming.LimitPoolSizeToVRAM=1
; <<< NIBS-T03 END
```

- 写入前把整份文件备份到 `Saved/NibsTextureStream/profile_backup_<时间戳>.ini`。
- 菜单 9 优先按最新备份整份还原；没有备份时只移除标记段落，其余内容保持原样。
- 同时写入三项 CVar：`r.TextureStreaming=1`、`r.Streaming.PoolSize=512`、`r.Streaming.LimitPoolSizeToVRAM=1`，让流送池在有上限的前提下正常工作。
- 生效范围是 cook 后的 Android 包；编辑器预览需切换 Preview Device Profile。

## 产物

输出目录 `D:\nibs\Saved\NibsTextureStream\`：

| 文件 | 产生时机 |
|---|---|
| `audit_level_<时间戳>.csv` | 审计当前关卡 |
| `audit_selection_<时间戳>.csv` | 审计选中资产 |
| `apply_<时间戳>.jsonl` | 应用，逐条记录 `asset / field / before / after` |
| `revert_<时间戳>.jsonl` | 回退，结构一致，可重做 |

## 回退

- 精度为字段级，只还原工具改过的 `NeverStream` 与 `LODGroup`。
- 幂等：已是改前值时跳过。
- 默认取最近一次变更日志，可显式传入日志路径回退指定批次。
- `Saved` 被清空或换机器后回退能力消失；需要保底时把日志与确认后的 CSV 一并入库。

## 已知限制

- 拿不到 Niagara 与 Landscape 材质上的贴图。
- 材质实例中单独替换的贴图已支持，仍需复测确认覆盖情况。
- 只放行资产侧流送资格，不写设备档 `DefaultDeviceProfiles.ini`（另见项目内《设备档与纹理流送配置说明》）。

## 同步流程

项目内 `Content/Python` 为运行位置，本仓库为版本记录。改动后按以下顺序同步：

```
Copy-Item D:\nibs\Content\Python\NibsTools\*.py D:\UE_stream\NibsTools\ -Force
Copy-Item D:\nibs\Content\Python\init_unreal.py D:\UE_stream\init_unreal.py -Force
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