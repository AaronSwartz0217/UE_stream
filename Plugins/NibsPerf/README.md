# NibsPerf · NIBS 运行时性能面板（F-02）

NIBS（UE 5.4 / Quest 3）的运行时性能面板与 CSV 留档插件。真机用手柄唤起面板，实时显示帧时间、DrawCall、显存等指标；按会话输出 summary / frames / events 三类 CSV，退出或停止记录时立即落盘 summary，避免强杀进程丢数据。

## 功能

- 世界空间 VR 面板：三页 `OVERVIEW` / `GEOMETRY` / `MEMORY`，每项指标按 PASS / WARN / FAIL / VETO 四档着色。
- 按需记录：默认唤起面板即开始一段会话，收起面板（或主动停止）即结束并写 summary。
- 采样节奏：每帧收帧时间，2 Hz 做一次慢采样并判定，1 Hz 写一行 frames，异常与操作写 events。
- 全部走只读引擎计数器，不解析 `stat` 字符串，不推算资产面数。
- 关卡名清洗后写入 CSV，可与 T-03 纹理审计结果按 `level` 对齐。

## 指标与默认阈值（90 Hz 口径）

| 指标 | PASS | WARN | FAIL |
|---|---|---|---|
| FPS | ≥ 90 | ≥ 72 | < 72 |
| Frame P50 | ≤ 9.5 ms | ≤ 10.5 ms | > 10.5 ms |
| Frame P95 | ≤ 11.1 ms | ≤ 13.9 ms | > 13.9 ms |
| Frame P99 | ≤ 13.3 ms | ≤ 13.9 ms | > 13.9 ms |
| CPU | ≤ 8 ms | ≤ 10 ms | > 10 ms |
| GPU | ≤ 9 ms | ≤ 10.5 ms | > 10.5 ms |
| DrawCall | ≤ 100 | ≤ 130 | > 130 |
| 提交三角形 | ≤ 500K | - | > 500K |
| 纹理显存 | ≤ 200 MB | - | > 200 MB |
| 粒子数 | ≤ 300 | - | > 300 |
| 半透明占比 | ≤ 10% | - | > 10% |
| 超预算帧占比 | ≤ 1% | ≤ 3% | > 3% |

`TargetFrameRate` 设为 72 时，仅调整 fps / P50 / P95 三项口径（P50 13.0 / 13.9 ms，P95 13.9 ms）。任意一项判为 FAIL 会向上汇总为会话 VETO，并写入 `veto_reason`。

## 操作

| 操作 | 默认绑定 |
|---|---|
| 显示 / 隐藏面板 | 左手柄 X（短按；可在设置改为长按 1.5 s） |
| 开始 / 停止记录 | 面板 REC 按钮；右手 A 作为兜底 |
| 切页 | 数字键 1 / 2 / 3，或左摇杆左右 |
| 控制台 | `nibs.Perf.Enable` / `nibs.Perf.Hud` / `nibs.Perf.Log` / `nibs.Perf.Dump` |

`nibs.Perf.Dump` 会把当前快照整段打进日志，便于 `adb logcat -s LogNibsPerf` 抓取。

## 配置

`Project Settings > Plugins > Nibs Perf`：

| 配置 | 默认 | 说明 |
|---|---|---|
| `bEnableOnStartup` | true | 打包后默认开启采集，面板仍默认隐藏 |
| `bHudVisibleOnStartup` | false | Shipping 无控制台时可直接默认展开 |
| `bRecordOnlyWhenHudVisible` | true | true=唤起面板才记录；false=进入游戏世界后持续记录 |
| `TargetFrameRate` | 90 | 目标刷新率，72 时切换帧指标口径 |
| `ToggleInputKeys` | `OculusTouch_Left_X_Click` | 面板显隐键 |
| `RecordInputKeys` | `OculusTouch_Right_A_Click` | 记录开关兜底键 |
| `bLongPressToggle` | false | false=短按切换，true=长按切换 |
| `FollowDistanceCm` / `FollowPitchDeg` | 160 / -10 | 面板相对视线的位置 |
| `PanelWidthCm` / `PanelHeightCm` | 60 / 42 | 世界空间面板尺寸 |
| `ConfigCheckItems` | 见下 | `CVar=期望值` 白名单，不匹配计入 `config_mismatch` |

默认配置检查项：`vr.VRS.HMDFixedFoveationLevel=0`、`r.Mobile.AntiAliasing=3`、`r.MobileMSAA=4`、`r.MobileHDR=False`、`r.DefaultFeature.Bloom=False`、`r.DefaultFeature.AmbientOcclusion=False`、`r.DefaultFeature.AutoExposure=False`、`r.DefaultFeature.MotionBlur=False`、`r.GenerateMeshDistanceFields=False`、`r.VirtualTextures=False`、`r.Mobile.AmbientOcclusion=False`、`r.Mobile.DBuffer=False`。

## CSV 产物

输出目录：`ProjectPersistentDownloadDir()/NibsPerf/`，取不到时退回 `Saved/NibsPerf/`。Android 上通常是 `/sdcard/Android/data/<包名>/files/NibsPerf/`。

文件名：`NibsPerf_<level>_<build>_<时间戳>_summary.csv`，同前缀另有 `_frames.csv` 与 `_events.csv`。

| 文件 | 内容 |
|---|---|
| `_summary.csv` | 每次会话一行：会话时长、帧数、平均 FPS、P50/P95/P99、超预算占比、最大 DrawCall / 三角形 / 纹理显存、配置不匹配数、VETO 原因 |
| `_frames.csv` | 每秒一行：瞬时 FPS、帧时间、分位值、CPU/GPU、DrawCall、三角形、纹理、粒子、半透明占比等时序 |
| `_events.csv` | 越界与操作事件：`event_type / metric / value / threshold / severity / note` |

## 编辑器工具：T-03 纹理流送面板

菜单 **Tools > NIBS > NIBS 纹理流送面板（可勾选）**，或 Window 菜单打开「NIBS 纹理流送」标签页。源码在 `Source/NibsPerf/Private/Editor/NibsTextureStream*` 与 `SNibsTextureStreamPanel.*`。

- 检测当前关卡、内容浏览器选中、或已加载的 `/Game/` 贴图。
- 逐行勾选 STREAM / GROUP / MIP / RESIZE / COMP；默认只开 STREAM（`NeverStream` 1→0，不重编贴图）。
- RESIZE 为逼近压缩，例如 3333x4747 → 4096x4096，受 Quest 3 设备档上限约束。
- 变更写入 `Saved/NibsTextureStream/apply_*.jsonl`，可按批次回退；回退本身写 `revert_*.jsonl`。
- 应用或回退后，若当前有打开的关卡，自动执行 Build Texture Streaming 重建当前关卡的纹理流送数据；其他关卡需分别打开后重建。这与 T-06 批量 LOD 工具的行为一致，保证两个工具任意顺序执行都不会留下过期流送数据。
- 详细口径与设备档说明见 `D:\UE_stream\README.md`。

## 安装

1. 把本目录整体放到项目 `Plugins/NibsPerf`。
2. 在 `.uproject` 中启用 `NibsPerf` 插件。
3. 重新生成工程并编译；运行时模块，打包目标不依赖编辑器模块。

## 已知限制

- Shipping 下基础 / 阴影 DrawCall 没有数据源，CSV 记为 -1，面板显示 N/A。
- 纹理统计是增量扫描，进入关卡后需要若干帧才收敛到全量。
- 面板标签固定英文，避免 Quest 设备端缺中文字形。
- 贴图修复的流送重建只覆盖当前关卡；用编辑器 Ctrl+Z 撤销应用不会触发自动重建，撤销后需手动执行 Build > Build Texture Streaming。
- 面板按钮需要 WidgetInteraction 才能点中；未接入时用右手 A 或控制台控制记录。
- 关卡切换会先用上一会话最后一帧收尾，再为关卡新开会话，避免 summary 被清零。

## 相关

- 工具说明与移除指南：`Docs/Overview_and_Removal.md`
- 纹理流送批处理（T-03）：`UE_stream`
- 材质父级替换（T-04 / T-05）：`UE_MAT`
- 区域剔除（F-03）：`UE_PlotVisibilityManager`
- 批量 LOD（T-06）：`UE_LOD`
