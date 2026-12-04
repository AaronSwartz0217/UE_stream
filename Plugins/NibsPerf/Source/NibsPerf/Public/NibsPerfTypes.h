#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "NibsPerfTypes.generated.h"

/** 四档判定，与绿/黄/红/红闪一一映射 */
enum class ENibsPerfVerdict : uint8
{
	Pass,
	Warn,
	Fail,
	Veto
};

enum class ENibsPerfPage : uint8
{
	Overview,
	Geometry,
	Memory
};

/** 判定阈值；默认按文档 90 Hz 口径，TargetFrameRate=72 时自动切换三项帧指标 */
struct FNibsPerfThresholds
{
	float TargetFps = 90.f;
	float WarnFpsFloor = 72.f;
	float P50Accept = 9.5f;
	float P50Warn = 10.5f;
	float P95Accept = 11.1f;
	float P95Warn = 13.9f;
	float P99Accept = 13.3f;
	float P99Warn = 13.9f;
	float CpuAccept = 8.f;
	float CpuWarn = 10.f;
	float GpuAccept = 9.f;
	float GpuWarn = 10.5f;
	int32 DrawCallAccept = 100;
	int32 DrawCallWarn = 130;
	float TrisAcceptK = 500.f;
	float TextureMBAccept = 200.f;
	int32 ParticleAccept = 300;
	float TranslucentAcceptPct = 10.f;
	float OverBudgetAcceptPct = 1.f;
	float OverBudgetWarnPct = 3.f;
};

/** 单次慢采样的完整快照，面板与 CSV 共用 */
struct FNibsPerfSnapshot
{
	FString LevelName;
	FString BuildVersion;
	FString DeviceName;
	FString SessionId;
	FDateTime StartUtc;
	int32 FrameCount = 0;
	float DurationSec = 0.f;

	float Fps = 0.f;
	float FrameMs = 0.f;
	float P50 = 0.f;
	float P95 = 0.f;
	float P99 = 0.f;
	float CpuMs = 0.f;
	float GpuMs = 0.f;
	float OverBudgetPct = 0.f;

	int32 DrawCallsTotal = 0;
	int32 DrawCallsBase = INDEX_NONE;   // Shipping 下无数据源，-1 表示 N/A
	int32 DrawCallsShadow = INDEX_NONE;
	float TrisSubmittedK = 0.f;
	int32 VisibleMeshes = INDEX_NONE;

	float TextureMB = 0.f;
	int32 TextureCount = 0;
	float GCMB = 0.f;

	int32 Particles = INDEX_NONE;
	float TranslucentPct = -1.f;

	bool bSkyLight = false;
	int32 ConfigChecked = 0;
	int32 ConfigMismatch = 0;
	TArray<FString> ConfigIssues;

	ENibsPerfVerdict Verdict = ENibsPerfVerdict::Pass;
	FString VetoReason;

	ENibsPerfVerdict VFps = ENibsPerfVerdict::Pass;
	ENibsPerfVerdict VP50 = ENibsPerfVerdict::Pass;
	ENibsPerfVerdict VP95 = ENibsPerfVerdict::Pass;
	ENibsPerfVerdict VP99 = ENibsPerfVerdict::Pass;
	ENibsPerfVerdict VCpu = ENibsPerfVerdict::Pass;
	ENibsPerfVerdict VGpu = ENibsPerfVerdict::Pass;
	ENibsPerfVerdict VDraw = ENibsPerfVerdict::Pass;
	ENibsPerfVerdict VTris = ENibsPerfVerdict::Pass;
	ENibsPerfVerdict VTexture = ENibsPerfVerdict::Pass;
	ENibsPerfVerdict VOver = ENibsPerfVerdict::Pass;

	int32 MaxDrawCalls = 0;
	float MaxTrisK = 0.f;
	float MaxTextureMB = 0.f;
};

/** 待落盘事件 */
struct FNibsPerfEvent
{
	FString Type;
	FString Metric;
	FString Value;
	FString Threshold;
	FString Severity;
	FString Note;
};

UCLASS(config = Game, defaultconfig, meta = (DisplayName = "Nibs Perf"))
class NIBSPERF_API UNibsPerfSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UNibsPerfSettings();

	static const UNibsPerfSettings& Get() { return *GetDefault<UNibsPerfSettings>(); }

	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }

	/** 打包后是否默认开启采集（日志与采样），面板仍默认隐藏 */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	bool bEnableOnStartup = true;

	/** 是否默认展开面板（Shipping 无控制台，需靠它或长按打开） */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	bool bHudVisibleOnStartup = false;

	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	bool bLogOnStartup = true;

	/** 面板距视线距离（cm） */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	float FollowDistanceCm = 160.f;

	/** 面板相对视线向下偏移角度 */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	float FollowPitchDeg = -10.f;

	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	float PanelWidthCm = 60.f;

	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	float PanelHeightCm = 42.f;

	/** Slate 绘制分辨率，需与 16:9 左右的宽高比一致 */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	FIntPoint PanelDrawSize = FIntPoint(1024, 716);

	/** 左手柄长按呼出/关闭的判定时长（仅在 bLongPressToggle=True 时生效） */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	float LongPressSeconds = 1.5f;

	/** True=长按触发；False=短按（按下即切换），默认短按 */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	bool bLongPressToggle = false;

	/** 默认跟随头部；false 为空间锁定 */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	bool bFollowHead = true;

	/** 长按可切换面板的按键（Legacy 键名） */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	TArray<FString> ToggleInputKeys;

	/** 目标刷新率；72 时自动把 fps / P50 / P95 阈值切到文档 72 Hz 口径 */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|Target")
	float TargetFrameRate = 90.f;

	/** config_check 白名单，格式 "CVar=期望值" */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|ConfigCheck")
	TArray<FString> ConfigCheckItems;

	/** 是否每帧长按检测（关闭后只能靠控制台/代码切换面板） */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	bool bEnableLongPressToggle = true;

	/**
	 * True=唤起面板后才开始采样与写 CSV，收起面板即结束本段会话；
	 * False=进入游戏世界后持续记录（旧行为）。
	 */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	bool bRecordOnlyWhenHudVisible = true;

	/** 记录开关键（面板可点按钮之外的手柄兜底），Legacy 键名 */
	UPROPERTY(config, EditAnywhere, Category = "NibsPerf|HUD")
	TArray<FString> RecordInputKeys;
};