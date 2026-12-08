#pragma once

#include "CoreMinimal.h"
#include "Editor/NibsTextureStreamTypes.h"

#if WITH_EDITOR

namespace NibsTextureStream
{
	/** 一次检测的统计，供面板状态行与日志使用。 */
	struct FScanSummary
	{
		int32 Scanned = 0;    // 扫到的 Texture2D 总数
		int32 Actionable = 0; // 进表（可执行）数量
		int32 NonTexture2D = 0; // 立方体贴图 / 渲染目标 / 体积贴图等非 Texture2D 资源
		TMap<FString, int32> ByPlan;
		TMap<FString, int32> SkippedByPlan;
		TArray<FString> Notes;
	};

	/** 输出目录：Saved/NibsTextureStream，与 Python 审计工具共用。 */
	FString OutputDir();

	/**
	 * 应用或回退贴图属性后，对当前编辑器关卡执行 Build Texture Streaming。
	 * 贴图的 NeverStream / mip / 尺寸都会进入组件的流送数据，不重建会与新贴图状态错位。
	 * 返回可直接拼到状态栏的中文提示。
	 */
	FString RebuildCurrentLevelTextureStreaming();

	/** 扫描当前打开的关卡（Actor -> 组件 -> 材质 -> 贴图）。 */
	bool ScanCurrentLevel(TArray<TSharedPtr<FNibsTextureRow>>& OutRows, FScanSummary& OutSummary, FString& OutError);

	/** 扫描内容浏览器选中资产 / 关卡选中物体；两者皆空时按选中目录递归。 */
	bool ScanSelection(TArray<TSharedPtr<FNibsTextureRow>>& OutRows, FScanSummary& OutSummary, FString& OutError);

	/** 扫描当前已加载的 Texture2D（等价 ListTextures 的常驻口径，不加载资产、不触发贴图构建）。 */
	bool ScanProject(TArray<TSharedPtr<FNibsTextureRow>>& OutRows, FScanSummary& OutSummary, FString& OutError);

	/**
	 * 写入勾选行。只有行被勾选、且对应修复项开关打开时才会改字段。
	 * 默认只有 STREAM（NeverStream 1 -> 0）打开；MIP / GROUP / RESIZE / COMP 需要人工勾选。
	 * 变更按 Python 工具同格式写入 Saved/NibsTextureStream/apply_<时间戳>.jsonl。
	 */
	void ApplyChecked(
		const TArray<TSharedPtr<FNibsTextureRow>>& Rows,
		int32& OutChanged,
		int32& OutNoop,
		int32& OutFailed,
		FString& OutLogPath,
		TArray<FString>& OutAppliedPaths,
		bool& bOutCancelled);

	/** 列出可回退的变更日志（apply_*.jsonl），新的在前。 */
	void ListChangelogs(TArray<FString>& OutPaths);

	/**
	 * 回退指定变更日志里的字段。回退本身也写 revert_*.jsonl，因此对同一日志再回退一次等于重做。
	 */
	bool RevertChangelog(
		const FString& SourcePath,
		int32& OutRestored,
		int32& OutSkipped,
		int32& OutFailed,
		FString& OutLogPath,
		bool& bOutCancelled,
		FString& OutError);
}

#endif // WITH_EDITOR
