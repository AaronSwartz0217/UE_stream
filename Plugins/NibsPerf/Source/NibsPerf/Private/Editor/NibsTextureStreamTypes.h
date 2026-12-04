#pragma once

#include "CoreMinimal.h"

class UTexture2D;

/**
 * 单条检测结果，只保留工具可执行的三类计划：APPLY / FIX_MIP / FIX_POW2。
 * 与 Content/Python/NibsTools/texture_stream.py 的 CSV 行字段保持同义。
 */
struct FNibsTextureRow
{
	FString AssetPath;
	FString AssetName;
	FString Source;
	int32 SizeX = 0;
	int32 SizeY = 0;
	int32 NumMips = 0;
	int32 ReferencerCount = INDEX_NONE; // INDEX_NONE 表示取不到，界面显示 unknown
	FString Format;       // 平台像素格式，例如 PF_DXT1；取不到时退回压缩设置
	FString Compression;  // TextureCompressionSettings 枚举键
	FString Kind;         // 资源类型：UI / 法线图 / 场景贴图 / 特效 / 角色 / 天空盒 / 光照图 …
	FString LodGroup;     // LOD 组枚举键，例如 TEXTUREGROUPWORLD
	FString MipGen;       // MipGenSettings 枚举键
	FString Plan;         // 组合标签：STREAM / MIP / POW2 / COMP，多项用 + 连接
	TArray<FString> Fixes;
	FString Reason;
	FString TargetLodGroup; // 仅法线图需要归组时非空
	TWeakObjectPtr<UTexture2D> Texture;
	bool bChecked = false;

	bool HasFix(const FString& Fix) const { return Fixes.Contains(Fix); }
	FString SizeLabel() const { return FString::Printf(TEXT("%dx%d"), SizeX, SizeY); }
	FString MipLabel() const { return FString::FromInt(NumMips); }
	FString RefLabel() const
	{
		return ReferencerCount == INDEX_NONE ? FString(TEXT("unknown")) : FString::FromInt(ReferencerCount);
	}
	double RawMegaBytes() const
	{
		return (double)SizeX * (double)SizeY * 4.0 / 1048576.0;
	}
};