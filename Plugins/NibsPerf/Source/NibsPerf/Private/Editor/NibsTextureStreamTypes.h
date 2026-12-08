#pragma once

#include "CoreMinimal.h"

class UTexture2D;

/**
 * Quest 3 设备档（DefaultDeviceProfiles.ini 的 NIBS-T03 段）对应的纹理组上限。
 * 0 表示该组没有写入上限，继承引擎默认 16384。
 */
namespace NibsTextureStreamCaps
{
	inline int32 MaxLODSizeForGroup(const FString& GroupKey)
	{
		if (GroupKey == TEXT("TEXTUREGROUPWORLD"))
		{
			return 4096;
		}
		if (GroupKey == TEXT("TEXTUREGROUPWORLDNORMALMAP"))
		{
			return 2048;
		}
		if (GroupKey == TEXT("TEXTUREGROUPWORLDSPECULAR"))
		{
			return 2048;
		}
		if (GroupKey == TEXT("TEXTUREGROUPCHARACTER"))
		{
			return 2048;
		}
		if (GroupKey == TEXT("TEXTUREGROUPEFFECTS"))
		{
			return 1024;
		}
		if (GroupKey == TEXT("TEXTUREGROUPSKYBOX"))
		{
			return 4096;
		}
		return 0;
	}

	inline int32 FloorLog2(int32 Value)
	{
		int32 Result = 0;
		while (Value > 1)
		{
			Value >>= 1;
			++Result;
		}
		return Result;
	}

	inline int32 CeilLog2(int32 Value)
	{
		int32 Result = 0;
		int32 Pow = 1;
		while (Pow < Value)
		{
			Pow <<= 1;
			++Result;
		}
		return Result;
	}

	/** 最近的 2 的幂：3333 -> 4096，4747 -> 4096，4292 -> 4096。 */
	inline int32 NearestPowerOfTwo(int32 Value)
	{
		if (Value <= 1)
		{
			return 1;
		}
		int32 Lower = 1;
		while (Lower <= Value / 2)
		{
			Lower <<= 1;
		}
		const int32 Upper = Lower * 2;
		return (Value - Lower <= Upper - Value) ? Lower : Upper;
	}

	/**
	 * 「逼近压缩」目标尺寸：先各轴取最近 2 的幂，再按设备档上限成对减半（保持长宽比）。
	 * 例：3333x4747（World，上限 4096）-> 4096x4096；4292x864（World）-> 4096x1024。
	 */
	inline bool ComputeResizeTarget(int32 SizeX, int32 SizeY, int32 CapMaxLOD, int32& OutX, int32& OutY)
	{
		if (SizeX <= 0 || SizeY <= 0)
		{
			return false;
		}
		int32 X = NearestPowerOfTwo(SizeX);
		int32 Y = NearestPowerOfTwo(SizeY);
		constexpr int32 MaxDimension = 16384; // 非 VT 纹理的引擎上限
		while ((CapMaxLOD > 0 && (X > CapMaxLOD || Y > CapMaxLOD)) || X > MaxDimension || Y > MaxDimension)
		{
			X = FMath::Max(1, X >> 1);
			Y = FMath::Max(1, Y >> 1);
		}
		OutX = X;
		OutY = Y;
		return true;
	}
}

/**
 * 单条检测结果。
 *
 * 修复项拆成 5 个独立开关：STREAM / GROUP / MIP / RESIZE / COMP。
 * 默认只打开 STREAM（不重编贴图）；其余项必须由人工逐项勾选，并在原因列显示风险。
 * 与 Content/Python/NibsTools/texture_stream.py 的审计字段保持同义。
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
	FString Plan;         // 可用修复项组合标签，多项用 + 连接
	TArray<FString> Fixes;
	FString Reason;
	FString TargetLodGroup; // 仅法线图需要归组时非空

	/** 行是否纳入本次执行；修复开关决定具体写哪些字段。 */
	bool bChecked = false;
	bool bFixStream = false; // NeverStream 1 -> 0（安全，不重编）
	bool bFixGroup = false;  // 法线图 LOD 组归组（会重编）
	bool bFixMip = false;    // MipGenSettings -> FromTextureGroup（会重编）
	bool bFixResize = false; // 非 2 的幂 -> 最近 2 的幂（会重编，长宽比会变）
	bool bFixComp = false;   // CompressionSettings -> Default（会重编）

	int32 SuggestedSizeX = 0; // 逼近压缩目标；0 表示不需要
	int32 SuggestedSizeY = 0;
	int32 CapMaxLOD = 0;      // Quest 3 该组上限；0 表示未限制
	bool bNoMipmaps = false;

	TWeakObjectPtr<UTexture2D> Texture;

	bool HasFix(const FString& Fix) const { return Fixes.Contains(Fix); }

	int32 SelectedFixCount() const
	{
		int32 Count = 0;
		Count += bFixStream && HasFix(TEXT("STREAM")) ? 1 : 0;
		Count += bFixGroup && HasFix(TEXT("GROUP")) ? 1 : 0;
		Count += bFixMip && HasFix(TEXT("MIP")) ? 1 : 0;
		Count += bFixResize && HasFix(TEXT("RESIZE")) ? 1 : 0;
		Count += bFixComp && HasFix(TEXT("COMP")) ? 1 : 0;
		return Count;
	}

	FString SizeLabel() const { return FString::Printf(TEXT("%dx%d"), SizeX, SizeY); }
	FString MipLabel() const { return FString::FromInt(NumMips); }

	FString SuggestedSizeLabel() const
	{
		return SuggestedSizeX > 0 && SuggestedSizeY > 0
			? FString::Printf(TEXT("%dx%d"), SuggestedSizeX, SuggestedSizeY)
			: FString();
	}

	/** 勾选「逼近」后预计的打包尺寸；未勾选时显示当前尺寸。 */
	FString SizeColumnLabel() const
	{
		const FString Suggested = SuggestedSizeLabel();
		return Suggested.IsEmpty() ? SizeLabel() : FString::Printf(TEXT("%s → %s"), *SizeLabel(), *Suggested);
	}

	FString RefLabel() const
	{
		return ReferencerCount == INDEX_NONE ? FString(TEXT("unknown")) : FString::FromInt(ReferencerCount);
	}

	double RawMegaBytes() const
	{
		return (double)SizeX * (double)SizeY * 4.0 / 1048576.0;
	}

	/** Quest 3 设备档下、当前 mip 状态打包后的最大 mip 尺寸（与引擎 CalculateLODBias 同口径）。 */
	FString EffectiveSizeLabel() const
	{
		if (bNoMipmaps)
		{
			return TEXT("绕过上限（无 mip）");
		}
		if (CapMaxLOD <= 0)
		{
			return SizeLabel();
		}
		const int32 TopLOD = NibsTextureStreamCaps::FloorLog2(FMath::Max(SizeX, SizeY));
		const int32 CapLOD = NibsTextureStreamCaps::CeilLog2(CapMaxLOD);
		const int32 Bias = FMath::Max(0, TopLOD - CapLOD);
		return FString::Printf(
			TEXT("%dx%d"),
			FMath::Max(1, SizeX >> Bias),
			FMath::Max(1, SizeY >> Bias));
	}

	FString EffectiveTooltip() const
	{
		if (bNoMipmaps)
		{
			return TEXT("MipGenSettings=NoMipmaps 时引擎跳过 MaxLODSize 限制，尺寸不变；需先修 mip 才会受设备档约束。");
		}
		if (CapMaxLOD <= 0)
		{
			return FString::Printf(
				TEXT("LOD 组 %s 未写入 Quest 3 上限（继承引擎默认 16384），打包尺寸不受限。"), *LodGroup);
		}
		return FString::Printf(
			TEXT("按 Quest 3 设备档 %s 上限 %d 估算：%s -> %s。\n与引擎 CalculateLODBias 同口径（逐级减半，忽略纹理自身 LODBias）。"),
			*LodGroup, CapMaxLOD, *SizeLabel(), *EffectiveSizeLabel());
	}
};
