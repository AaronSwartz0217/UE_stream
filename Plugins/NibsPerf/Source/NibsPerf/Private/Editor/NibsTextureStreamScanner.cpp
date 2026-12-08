#include "Editor/NibsTextureStreamScanner.h"

#if WITH_EDITOR

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Components/DecalComponent.h"
#include "Components/MeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "ContentBrowserModule.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "EditorBuildUtils.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureDefines.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformTime.h"
#include "IContentBrowserSingleton.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopedSlowTask.h"
#include "Modules/ModuleManager.h"
#include "NibsPerfLog.h"
#include "PixelFormat.h"
#include "RHI.h"
#include "ScopedTransaction.h"
#include "Selection.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Subsystems/EditorAssetSubsystem.h"
#include "UObject/UObjectIterator.h"

#define LOCTEXT_NAMESPACE "NibsTextureStream"

namespace
{
	constexpr int32 MinStreamSize = 256;

	/** 受保护 LOD 组：不参与流送或不应改动（与 Python 工具一致）。 */
	const TSet<FString>& ProtectedGroupKeys()
	{
		static const TSet<FString> Keys = {
			TEXT("TEXTUREGROUPUI"),
			TEXT("TEXTUREGROUPLIGHTMAP"),
			TEXT("TEXTUREGROUPSHADOWMAP"),
			TEXT("TEXTUREGROUPRENDERTARGET"),
			TEXT("TEXTUREGROUPPIXELS2D"),
			TEXT("TEXTUREGROUP8BITDATA"),
			TEXT("TEXTUREGROUP16BITDATA"),
			TEXT("TEXTUREGROUPCOLORLOOKUPTABLE"), // LUT 压缩会偏色
			TEXT("TEXTUREGROUPHIERARCHICALLOD"),
			TEXT("TEXTUREGROUPBOKEH")
		};
		return Keys;
	}

	/** 枚举名压成大写字母数字串：TEXTUREGROUP_World -> TEXTUREGROUPWORLD。 */
	FString NormalizeKey(const FString& Name)
	{
		FString Key;
		Key.Reserve(Name.Len());
		for (int32 Index = 0; Index < Name.Len(); ++Index)
		{
			const TCHAR Char = Name[Index];
			if (FChar::IsAlnum(Char))
			{
				Key.AppendChar(FChar::ToUpper(Char));
			}
		}
		return Key;
	}

	FString EnumKey(const UEnum* Enum, int64 Value)
	{
		const FString Name = Enum ? Enum->GetNameStringByValue(Value) : FString();
		return NormalizeKey(Name);
	}

	FString GroupKey(TextureGroup Group)
	{
		return EnumKey(StaticEnum<TextureGroup>(), (int64)Group);
	}

	bool IsPowerOfTwo(int32 Value)
	{
		return Value > 0 && (Value & (Value - 1)) == 0;
	}

	FString PackagePath(const UObject* Object)
	{
		return Object && Object->GetOutermost() ? Object->GetOutermost()->GetName() : FString();
	}

	struct FPlanResult
	{
		FString Skip;           // 非空表示不进表（SKIP_ENGINE / SKIP_UI …）
		TArray<FString> Fixes;  // STREAM / GROUP / MIP / RESIZE / COMP，可同时命中多项
		TArray<FString> Reasons;
		FString TargetLodGroup;
		int32 SuggestedX = 0;   // 逼近压缩目标；0 表示不需要
		int32 SuggestedY = 0;
	};

	/** 常驻显存的未压缩像素格式：移动端应改走 ASTC。 */
	bool IsUncompressedFormat(EPixelFormat Format)
	{
		if (Format == PF_Unknown)
		{
			return false;
		}
		// 用格式名比较，避免不同引擎版本里枚举常量可见性差异
		const FString Name = GetPixelFormatString(Format);
		return Name == TEXT("PF_B8G8R8A8")
			|| Name == TEXT("PF_R8G8B8A8")
			|| Name == TEXT("PF_FloatRGBA")
			|| Name == TEXT("PF_A16B16G16R16F")
			|| Name == TEXT("PF_R32G32B32A32_FLOAT");
	}

	/**
	 * HDR / 遮罩 / 位移 / 灰度等专用压缩设置：像素即使未压缩也不能直接改 Default，
	 * 否则会改变数据语义或破坏 HDR。此类项只提示，不自动写 CompressionSettings。
	 */
	bool IsSpecialCompressionKey(const FString& CompKey)
	{
		return CompKey == TEXT("TCHDR")
			|| CompKey == TEXT("TCHDRCOMPRESSED")
			|| CompKey == TEXT("TCVECTORDISPLACEMENTMAP")
			|| CompKey == TEXT("TCMASKS")
			|| CompKey == TEXT("TCGRAYSCALE")
			|| CompKey == TEXT("TCALPHA")
			|| CompKey == TEXT("TCDISPLACEMENTMAP");
	}

	/**
	 * 逐条对应 Python 工具 texture_stream._evaluate 的判定顺序。
	 *
	 * 修复项拆分：
	 *   STREAM  NeverStream 1 -> 0（安全，不重编）
	 *   GROUP   法线图 World -> WorldNormalMap（会重编）
	 *   MIP     MipGenSettings -> FromTextureGroup（会重编）
	 *   RESIZE  非 2 的幂 -> 最近 2 的幂（逼近压缩，会重编）
	 *   COMP    未压缩像素格式 -> Default（会重编）
	 */
	FPlanResult EvaluatePlan(
		const FString& Path,
		const FString& LodKey,
		const FString& MipKey,
		const FString& CompKey,
		int32 SizeX,
		int32 SizeY,
		int32 NumMips,
		bool bNeverStream,
		bool bVirtualTexture,
		bool bForcedPow2,
		bool bUncompressedFormat)
	{
		const bool bPow2 = IsPowerOfTwo(SizeX) && IsPowerOfTwo(SizeY);
		const int32 CapMaxLOD = NibsTextureStreamCaps::MaxLODSizeForGroup(LodKey);

		FPlanResult Result;
		if (!Path.StartsWith(TEXT("/Game/")))
		{
			Result.Skip = TEXT("SKIP_ENGINE");
			Result.Reasons.Add(TEXT("非 /Game/ 内容，不处理"));
			return Result;
		}
		if (bVirtualTexture)
		{
			Result.Skip = TEXT("SKIP_VT");
			Result.Reasons.Add(TEXT("已开启 VirtualTextureStreaming"));
			return Result;
		}
		if (CompKey == TEXT("TCUSERINTERFACE2D") || CompKey == TEXT("TCEDITORICON"))
		{
			Result.Skip = TEXT("SKIP_UI");
			Result.Reasons.Add(TEXT("压缩设置为 UI 用途（TC_UserInterface2D / TC_EditorIcon），不参与场景流送"));
			return Result;
		}
		if (ProtectedGroupKeys().Contains(LodKey))
		{
			Result.Skip = TEXT("SKIP_PROTECTED");
			Result.Reasons.Add(FString::Printf(TEXT("LOD 组 %s 不允许流送或不应改动"), *LodKey));
			return Result;
		}
		if (FMath::Min(SizeX, SizeY) < MinStreamSize)
		{
			Result.Skip = TEXT("SKIP_SMALL");
			Result.Reasons.Add(FString::Printf(TEXT("尺寸 %dx%d 小于 %d，流送无收益"), SizeX, SizeY, MinStreamSize));
			return Result;
		}

		// 仅 1 级 mip 且尺寸已是 2 的幂、MipGen 已从纹理组生成时，改属性无法补出 mip 链；
		// 这类贴图必须缩尺寸或重导源图，不能当作「可一键修复」列出。
		// 非 2 的幂的 1 级 mip 可以走「逼近压缩」重建，重建后会重新生成 mip。
		if (NumMips == 1 && MipKey != TEXT("TMGSNOMIPMAPS") && bPow2)
		{
			Result.Skip = TEXT("SKIP_NEEDS_REIMPORT");
			Result.Reasons.Add(TEXT("仅 1 级 mip 且 MipGen 已从纹理组生成，改属性无法补 mip；需缩尺寸或重导源图"));
			return Result;
		}

		if (CompKey.StartsWith(TEXT("TCNORMALMAP")) && LodKey == TEXT("TEXTUREGROUPWORLD"))
		{
			Result.TargetLodGroup = TEXT("TEXTUREGROUP_WORLDNORMALMAP");
		}

		const bool bNeedsResize = !bPow2 && !bForcedPow2;

		// 1) 流送状态：取消 NeverStream（安全项，不重编）。
		//    非 2 的幂贴图不能单独取消：引擎 ValidateSettingsAfterImportOrEdit 会强制改回 1，
		//    必须和「逼近压缩」一起写入，让 PowerOfTwoMode 先成立。
		if (bNeverStream && !bNeedsResize)
		{
			Result.Fixes.Add(TEXT("STREAM"));
			Result.Reasons.Add(TEXT("NeverStream=1：整张贴图常驻显存；安全项，不重编贴图"));
		}

		// 2) 法线图归组：单独成项，避免一键 STREAM 顺带重编
		if (!Result.TargetLodGroup.IsEmpty())
		{
			Result.Fixes.Add(TEXT("GROUP"));
			Result.Reasons.Add(FString::Printf(
				TEXT("法线图归组 %s -> %s（会重编贴图，可能影响采样）"), *LodKey, *Result.TargetLodGroup));
		}

		// 3) 逼近压缩：非 2 的幂 -> 最近 2 的幂（带设备档上限）
		if (bNeedsResize)
		{
			int32 TargetX = 0;
			int32 TargetY = 0;
			if (NibsTextureStreamCaps::ComputeResizeTarget(SizeX, SizeY, CapMaxLOD, TargetX, TargetY))
			{
				Result.SuggestedX = TargetX;
				Result.SuggestedY = TargetY;
				FString ResizeReason = FString::Printf(
					TEXT("尺寸 %dx%d 非 2 的幂；逼近压缩到 %dx%d（重编贴图，长宽比会变）"),
					SizeX, SizeY, TargetX, TargetY);
				if (NumMips <= 1)
				{
					ResizeReason += TEXT("；重建后会按 MipGen 生成 mip 链");
				}
				if (bNeverStream)
				{
					ResizeReason += TEXT("；会一并取消 NeverStream（非 2 的幂下单独取消会被引擎校验还原）");
				}
				Result.Fixes.Add(TEXT("RESIZE"));
				Result.Reasons.Add(ResizeReason);
			}
		}

		// 4) 无 mip 链：NoMipmaps 必须改 FromTextureGroup；
		//    LeaveExistingMips 会阻止缩放，勾选逼近时一并改。
		if (MipKey == TEXT("TMGSNOMIPMAPS"))
		{
			Result.Fixes.Add(TEXT("MIP"));
			Result.Reasons.Add(TEXT("MipGenSettings=NoMipmaps：无 mip 链无法流送；改为 FromTextureGroup 会重编贴图并生成 mip"));
		}
		else if (MipKey == TEXT("TMGSLEAVEEXISTINGMIPS") && bNeedsResize)
		{
			Result.Fixes.Add(TEXT("MIP"));
			Result.Reasons.Add(TEXT("MipGenSettings=LeaveExistingMips 会阻止缩放；应用逼近压缩时一并改为 FromTextureGroup"));
		}

		// 5) 未压缩像素格式：只对可安全改 Default 的压缩设置生效。
		// HDR / 遮罩 / 位移 / 灰度等设置改 Default 会破坏数据，留给人工处理。
		const bool bSpecialCompression = IsSpecialCompressionKey(CompKey);
		if (bUncompressedFormat && !bSpecialCompression && CompKey != TEXT("TCDEFAULT"))
		{
			Result.Fixes.Add(TEXT("COMP"));
			Result.Reasons.Add(TEXT("未压缩像素格式（B8G8R8A8 / FloatRGBA 等）；压缩改为 Default（PC 走 DXT，Android 走 ASTC，会重编）"));
		}

		if (Result.Fixes.Num() == 0)
		{
			if (bUncompressedFormat)
			{
				Result.Skip = TEXT("SKIP_UNCOMPRESSED_NO_FIX");
				Result.Reasons.Add(TEXT("像素格式未压缩，但当前压缩设置不宜自动改 Default（HDR/遮罩/位移或已是 Default）；需人工确认"));
			}
			else
			{
				Result.Skip = TEXT("SKIP_NOOP");
				Result.Reasons.Add(TEXT("已是可流送状态且无需修复"));
			}
		}
		return Result;
	}

	using FTextureList = TArray<TPair<UTexture2D*, FString>>;

	void AddTexture(UTexture* Texture, const FString& Source, FTextureList& Out, TSet<FString>& Seen, int32& NonTexture2D)
	{
		UTexture2D* Texture2D = Cast<UTexture2D>(Texture);
		if (!Texture2D)
		{
			// 立方体贴图 / RenderTarget / 体积贴图等不在本工具处理范围内，只计数
			if (Texture)
			{
				++NonTexture2D;
			}
			return;
		}
		const FString Path = PackagePath(Texture2D);
		if (Path.IsEmpty() || Seen.Contains(Path))
		{
			return;
		}
		Seen.Add(Path);
		Out.Emplace(Texture2D, Source);
	}

	/** 材质沿父级链收集贴图；材质实例单独覆盖的参数需要额外取。 */
	void CollectFromMaterial(UMaterialInterface* Material, const FString& Source, FTextureList& Out, TSet<FString>& Seen, int32& NonTexture2D)
	{
		UMaterialInterface* Node = Material;
		for (int32 Guard = 0; Node && Guard < 16; ++Guard)
		{
			TArray<UTexture*> UsedTextures;
			Node->GetUsedTextures(UsedTextures, EMaterialQualityLevel::Num, false, GMaxRHIFeatureLevel, true);
			for (UTexture* Used : UsedTextures)
			{
				AddTexture(Used, Source, Out, Seen, NonTexture2D);
			}

			UMaterialInstance* Instance = Cast<UMaterialInstance>(Node);
			if (!Instance)
			{
				break;
			}
			for (const FTextureParameterValue& Parameter : Instance->TextureParameterValues)
			{
				AddTexture(Parameter.ParameterValue, Source, Out, Seen, NonTexture2D);
			}
			Node = Instance->Parent;
		}
	}

	void CollectFromActor(AActor* Actor, FTextureList& Out, TSet<FString>& Seen, int32& NonTexture2D)
	{
		if (!Actor)
		{
			return;
		}
		const FString Label = FString::Printf(TEXT("Actor:%s"), *Actor->GetActorLabel());

		TArray<UMeshComponent*> MeshComponents;
		Actor->GetComponents<UMeshComponent>(MeshComponents);
		for (UMeshComponent* Component : MeshComponents)
		{
			for (const TObjectPtr<UMaterialInterface>& Material : Component->OverrideMaterials)
			{
				if (Material)
				{
					CollectFromMaterial(Material.Get(), Label, Out, Seen, NonTexture2D);
				}
			}

			if (UStaticMeshComponent* StaticComponent = Cast<UStaticMeshComponent>(Component))
			{
				if (UStaticMesh* Mesh = StaticComponent->GetStaticMesh())
				{
					for (const FStaticMaterial& Slot : Mesh->GetStaticMaterials())
					{
						if (Slot.MaterialInterface)
						{
							CollectFromMaterial(Slot.MaterialInterface.Get(), Label, Out, Seen, NonTexture2D);
						}
					}
				}
			}
			else if (USkinnedMeshComponent* SkinnedComponent = Cast<USkinnedMeshComponent>(Component))
			{
				if (USkeletalMesh* SkinnedMesh = Cast<USkeletalMesh>(SkinnedComponent->GetSkinnedAsset()))
				{
					for (const FSkeletalMaterial& Slot : SkinnedMesh->GetMaterials())
					{
						if (Slot.MaterialInterface)
						{
							CollectFromMaterial(Slot.MaterialInterface.Get(), Label, Out, Seen, NonTexture2D);
						}
					}
				}
			}
		}

		TArray<UDecalComponent*> DecalComponents;
		Actor->GetComponents<UDecalComponent>(DecalComponents);
		for (UDecalComponent* Decal : DecalComponents)
		{
			if (UMaterialInterface* DecalMaterial = Decal->GetDecalMaterial())
			{
				CollectFromMaterial(DecalMaterial, Label, Out, Seen, NonTexture2D);
			}
		}
	}

	/** 按 LOD 组 / 压缩设置判断资源类型，用于表内「类型」列与 UI 判定。 */
	FString KindOf(const FString& LodKey, const FString& CompKey)
	{
		if (LodKey == TEXT("TEXTUREGROUPUI") || LodKey == TEXT("TEXTUREGROUPPIXELS2D")
			|| CompKey == TEXT("TCUSERINTERFACE2D") || CompKey == TEXT("TCEDITORICON"))
		{
			return TEXT("UI");
		}
		if (LodKey == TEXT("TEXTUREGROUPLIGHTMAP"))
		{
			return TEXT("光照图");
		}
		if (LodKey == TEXT("TEXTUREGROUPSHADOWMAP"))
		{
			return TEXT("阴影图");
		}
		if (LodKey == TEXT("TEXTUREGROUPRENDERTARGET"))
		{
			return TEXT("渲染目标");
		}
		if (LodKey == TEXT("TEXTUREGROUPWORLDNORMALMAP") || CompKey.StartsWith(TEXT("TCNORMALMAP")))
		{
			return TEXT("法线图");
		}
		if (LodKey == TEXT("TEXTUREGROUPCHARACTER"))
		{
			return TEXT("角色");
		}
		if (LodKey == TEXT("TEXTUREGROUPEFFECTS"))
		{
			return TEXT("特效");
		}
		if (LodKey == TEXT("TEXTUREGROUPSKYBOX"))
		{
			return TEXT("天空盒");
		}
		if (LodKey == TEXT("TEXTUREGROUPWORLD") || LodKey == TEXT("TEXTUREGROUPWORLDSPECULAR"))
		{
			return TEXT("场景贴图");
		}
		return FString::Printf(TEXT("其他（%s）"), *LodKey);
	}

	FString FormatLabel(UTexture2D* Texture, const FString& CompressionKey)
	{
		if (const FTexturePlatformData* PlatformData = Texture ? Texture->GetPlatformData() : nullptr)
		{
			if (PlatformData->PixelFormat != PF_Unknown)
			{
				return FString(GetPixelFormatString(PlatformData->PixelFormat));
			}
		}
		return CompressionKey;
	}

	int32 PlanPriority(const FNibsTextureRow& Row)
	{
		if (Row.HasFix(TEXT("STREAM")))
		{
			return 0;
		}
		if (Row.HasFix(TEXT("MIP")))
		{
			return 1;
		}
		if (Row.HasFix(TEXT("RESIZE")))
		{
			return 2;
		}
		if (Row.HasFix(TEXT("COMP")))
		{
			return 3;
		}
		return 4;
	}

	void SortRows(TArray<TSharedPtr<FNibsTextureRow>>& Rows)
	{
		Rows.Sort([](const TSharedPtr<FNibsTextureRow>& Left, const TSharedPtr<FNibsTextureRow>& Right)
		{
			const int32 LeftPriority = PlanPriority(*Left);
			const int32 RightPriority = PlanPriority(*Right);
			if (LeftPriority != RightPriority)
			{
				return LeftPriority < RightPriority;
			}
			return Left->AssetPath < Right->AssetPath;
		});
	}

	/** 有修复项的才进表，其余只记统计。 */
	TSharedPtr<FNibsTextureRow> BuildRow(UTexture2D* Texture, const FString& Source, NibsTextureStream::FScanSummary& Summary)
	{
		if (!Texture)
		{
			return nullptr;
		}
		++Summary.Scanned;

		const FString Path = PackagePath(Texture);
		const FString LodKey = GroupKey((TextureGroup)Texture->LODGroup.GetValue());
		const FString MipKey = EnumKey(StaticEnum<TextureMipGenSettings>(), (int64)Texture->MipGenSettings.GetValue());
		const FString CompKey = EnumKey(StaticEnum<TextureCompressionSettings>(), (int64)Texture->CompressionSettings.GetValue());
		const bool bNeverStream = Texture->NeverStream != 0;
		const bool bVirtualTexture = Texture->VirtualTextureStreaming != 0;
		const bool bForcedPow2 = Texture->PowerOfTwoMode.GetValue() != ETexturePowerOfTwoSetting::None;

		const int32 SizeX = Texture->GetSizeX();
		const int32 SizeY = Texture->GetSizeY();
		const int32 NumMips = Texture->GetNumMips();
		EPixelFormat PixelFormat = PF_Unknown;
		if (const FTexturePlatformData* PlatformData = Texture->GetPlatformData())
		{
			PixelFormat = PlatformData->PixelFormat;
		}
		const FPlanResult Plan = EvaluatePlan(
			Path, LodKey, MipKey, CompKey, SizeX, SizeY, NumMips,
			bNeverStream, bVirtualTexture, bForcedPow2, IsUncompressedFormat(PixelFormat));

		if (!Plan.Skip.IsEmpty())
		{
			Summary.SkippedByPlan.FindOrAdd(Plan.Skip)++;
			return nullptr;
		}

		TSharedPtr<FNibsTextureRow> Row = MakeShared<FNibsTextureRow>();
		Row->AssetPath = Path;
		Row->AssetName = Texture->GetName();
		Row->Source = Source;
		Row->SizeX = SizeX;
		Row->SizeY = SizeY;
		Row->NumMips = NumMips;
		Row->Format = FormatLabel(Texture, CompKey);
		Row->Compression = CompKey;
		Row->Kind = KindOf(LodKey, CompKey);
		Row->LodGroup = LodKey;
		Row->MipGen = MipKey;
		Row->Fixes = Plan.Fixes;
		Row->Plan = FString::Join(Plan.Fixes, TEXT("+"));
		Row->Reason = FString::Join(Plan.Reasons, TEXT("；"));
		Row->TargetLodGroup = Plan.TargetLodGroup;
		Row->SuggestedSizeX = Plan.SuggestedX;
		Row->SuggestedSizeY = Plan.SuggestedY;
		Row->CapMaxLOD = NibsTextureStreamCaps::MaxLODSizeForGroup(LodKey);
		Row->bNoMipmaps = MipKey == TEXT("TMGSNOMIPMAPS");
		Row->Texture = Texture;

		// 默认只打开安全项 STREAM；其余会重编贴图的修复必须人工勾选
		Row->bFixStream = Row->HasFix(TEXT("STREAM"));
		Row->bFixGroup = false;
		Row->bFixMip = false;
		Row->bFixResize = false;
		Row->bFixComp = false;
		Row->bChecked = false;

		TArray<FName> Referencers;
		FAssetRegistryDependencyOptions Options;
		Options.bIncludeSoftPackageReferences = true;
		Options.bIncludeHardPackageReferences = true;
		IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		if (Registry.K2_GetReferencers(FName(*Path), Options, Referencers))
		{
			Row->ReferencerCount = Referencers.Num();
		}

		for (const FString& Fix : Plan.Fixes)
		{
			Summary.ByPlan.FindOrAdd(Fix)++;
		}
		++Summary.Actionable;
		return Row;
	}

	int32 CollectRows(const FTextureList& Collected, TArray<TSharedPtr<FNibsTextureRow>>& OutRows, NibsTextureStream::FScanSummary& Summary)
	{
		for (const TPair<UTexture2D*, FString>& Item : Collected)
		{
			if (TSharedPtr<FNibsTextureRow> Row = BuildRow(Item.Key, Item.Value, Summary))
			{
				OutRows.Add(Row);
			}
		}
		SortRows(OutRows);
		return OutRows.Num();
	}

	FString BuildJsonLine(const TSharedRef<FJsonObject>& Object)
	{
		FString Line;
		// 必须用紧凑输出策略：回退按「一行一条 JSON」逐行解析
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Line);
		FJsonSerializer::Serialize(Object, Writer);
		return Line;
	}

	struct FFieldChange
	{
		FString Field;
		FString Before;
		FString After;
	};

	/** 把 EnumKey 生成的字符串还原成枚举值：TEXTUREGROUPWORLD -> TEXTUREGROUP_World。 */
	template <typename EnumType>
	bool EnumFromKey(const FString& Key, EnumType& OutValue)
	{
		const UEnum* Enum = StaticEnum<EnumType>();
		if (!Enum)
		{
			return false;
		}
		for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
		{
			const int64 Value = Enum->GetValueByIndex(Index);
			if (Value == INDEX_NONE)
			{
				continue;
			}
			if (EnumKey(Enum, Value) == Key)
			{
				OutValue = (EnumType)Value;
				return true;
			}
		}
		return false;
	}

	/** 日志里的一条字段记录。 */
	struct FRevertRecord
	{
		FString Asset;
		FString Field;
		FString BeforeText;
		bool bBeforeNumber = false;
		double BeforeNumber = 0.0;
	};

	/** 待回退的一条：记录本身 + 当前值（写回退日志用）。 */
	struct FRevertPending
	{
		FRevertRecord Record;
		FString CurrentText;
		bool bCurrentNumber = false;
		double CurrentNumber = 0.0;
	};

	void ParseChangelog(const FString& Path, TArray<FRevertRecord>& OutRecords)
	{
		TArray<FString> Lines;
		FFileHelper::LoadFileToStringArray(Lines, *Path);
		for (const FString& Line : Lines)
		{
			const FString Trimmed = Line.TrimStartAndEnd();
			if (Trimmed.IsEmpty())
			{
				continue;
			}
			TSharedPtr<FJsonObject> Object;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Trimmed);
			if (!FJsonSerializer::Deserialize(Reader, Object) || !Object.IsValid())
			{
				continue;
			}
			FString Result;
			Object->TryGetStringField(TEXT("result"), Result);
			if (Result != TEXT("ok"))
			{
				continue;
			}
			FRevertRecord Record;
			if (!Object->TryGetStringField(TEXT("asset"), Record.Asset)
				|| !Object->TryGetStringField(TEXT("field"), Record.Field))
			{
				continue;
			}
			double Number = 0.0;
			if (Object->TryGetNumberField(TEXT("before"), Number))
			{
				Record.bBeforeNumber = true;
				Record.BeforeNumber = Number;
				Record.BeforeText = FString::SanitizeFloat(Number);
			}
			else
			{
				Object->TryGetStringField(TEXT("before"), Record.BeforeText);
			}
			OutRecords.Add(Record);
		}
	}
}

void NibsTextureStream::ListChangelogs(TArray<FString>& OutPaths)
{
	OutPaths.Reset();

	const FString Dir = OutputDir();
	TArray<FString> Names;
	IFileManager::Get().FindFiles(Names, *(Dir / TEXT("apply_*.jsonl")), true, false);

	TArray<TPair<FDateTime, FString>> Found;
	for (const FString& Name : Names)
	{
		const FString Full = Dir / Name;
		Found.Emplace(IFileManager::Get().GetTimeStamp(*Full), Full);
	}
	Found.Sort([](const TPair<FDateTime, FString>& Left, const TPair<FDateTime, FString>& Right)
	{
		return Left.Key > Right.Key;
	});
	for (const TPair<FDateTime, FString>& Item : Found)
	{
		OutPaths.Add(Item.Value);
	}
}

bool NibsTextureStream::RevertChangelog(
	const FString& SourcePath,
	int32& OutRestored,
	int32& OutSkipped,
	int32& OutFailed,
	FString& OutLogPath,
	bool& bOutCancelled,
	FString& OutError)
{
	OutRestored = 0;
	OutSkipped = 0;
	OutFailed = 0;
	bOutCancelled = false;
	OutLogPath.Reset();
	OutError.Reset();

	if (SourcePath.IsEmpty() || !IFileManager::Get().FileExists(*SourcePath))
	{
		OutError = TEXT("找不到所选变更日志（Saved/NibsTextureStream/apply_*.jsonl）");
		return false;
	}

	TArray<FRevertRecord> Records;
	ParseChangelog(SourcePath, Records);
	if (Records.Num() == 0)
	{
		OutError = FString::Printf(TEXT("日志里没有可回退的记录：%s"), *SourcePath);
		return false;
	}

	TMap<FString, TArray<FRevertRecord>> ByAsset;
	for (const FRevertRecord& Record : Records)
	{
		ByAsset.FindOrAdd(Record.Asset).Add(Record);
	}

	const FScopedTransaction Transaction(LOCTEXT("RevertTextureStreamFixes", "NIBS 纹理流送：回退修复"));
	FScopedSlowTask SlowTask(
		(float)ByAsset.Num(),
		LOCTEXT("RevertTextureStreamTask", "NIBS 纹理流送：正在回退所选批次…"));
	SlowTask.MakeDialog(true);

	FString LogText;
	for (const TPair<FString, TArray<FRevertRecord>>& Pair : ByAsset)
	{
		if (SlowTask.ShouldCancel())
		{
			bOutCancelled = true;
			break;
		}
		SlowTask.EnterProgressFrame();

		UTexture2D* Texture = LoadObject<UTexture2D>(nullptr, *Pair.Key);
		if (!Texture)
		{
			OutFailed += Pair.Value.Num();
			UE_LOG(LogNibsPerf, Error, TEXT("[NibsTS] 回退失败 %s：加载贴图失败"), *Pair.Key);
			continue;
		}

		TArray<FRevertPending> Pending;
		for (const FRevertRecord& Record : Pair.Value)
		{
			FRevertPending Item;
			Item.Record = Record;
			bool bNeedsChange = false;

			if (Record.Field == TEXT("NeverStream"))
			{
				const int32 Target = Record.bBeforeNumber
					? (int32)Record.BeforeNumber
					: FCString::Atoi(*Record.BeforeText);
				bNeedsChange = (Texture->NeverStream != 0) != (Target != 0);
				Item.bCurrentNumber = true;
				Item.CurrentNumber = Texture->NeverStream != 0 ? 1.0 : 0.0;
				Item.CurrentText = Texture->NeverStream != 0 ? TEXT("1") : TEXT("0");
			}
			else if (Record.Field == TEXT("MipGenSettings"))
			{
				TextureMipGenSettings Value = TMGS_FromTextureGroup;
				if (EnumFromKey(Record.BeforeText, Value))
				{
					bNeedsChange = Texture->MipGenSettings.GetValue() != Value;
				}
				Item.CurrentText = EnumKey(StaticEnum<TextureMipGenSettings>(), (int64)Texture->MipGenSettings.GetValue());
			}
			else if (Record.Field == TEXT("PowerOfTwoMode"))
			{
				ETexturePowerOfTwoSetting::Type Value = ETexturePowerOfTwoSetting::None;
				if (EnumFromKey(Record.BeforeText, Value))
				{
					bNeedsChange = Texture->PowerOfTwoMode.GetValue() != Value;
				}
				Item.CurrentText = EnumKey(
					StaticEnum<ETexturePowerOfTwoSetting::Type>(), (int64)Texture->PowerOfTwoMode.GetValue());
			}
			else if (Record.Field == TEXT("LODGroup"))
			{
				TextureGroup Value = TEXTUREGROUP_World;
				if (EnumFromKey(Record.BeforeText, Value))
				{
					bNeedsChange = (TextureGroup)Texture->LODGroup.GetValue() != Value;
				}
				Item.CurrentText = GroupKey((TextureGroup)Texture->LODGroup.GetValue());
			}
			else if (Record.Field == TEXT("CompressionSettings"))
			{
				TextureCompressionSettings Value = TC_Default;
				if (EnumFromKey(Record.BeforeText, Value))
				{
					bNeedsChange = Texture->CompressionSettings.GetValue() != Value;
				}
				Item.CurrentText = EnumKey(
					StaticEnum<TextureCompressionSettings>(), (int64)Texture->CompressionSettings.GetValue());
			}

			if (bNeedsChange)
			{
				Pending.Add(Item);
			}
			else
			{
				++OutSkipped;
			}
		}

		if (Pending.Num() == 0)
		{
			continue;
		}

		Texture->Modify();
		Texture->PreEditChange(nullptr);
		for (const FRevertPending& Item : Pending)
		{
			const FRevertRecord& Record = Item.Record;
			if (Record.Field == TEXT("NeverStream"))
			{
				const int32 Target = Record.bBeforeNumber
					? (int32)Record.BeforeNumber
					: FCString::Atoi(*Record.BeforeText);
				Texture->NeverStream = Target != 0 ? 1 : 0;
			}
			else if (Record.Field == TEXT("MipGenSettings"))
			{
				TextureMipGenSettings Value = TMGS_FromTextureGroup;
				if (EnumFromKey(Record.BeforeText, Value))
				{
					Texture->MipGenSettings = Value;
				}
			}
			else if (Record.Field == TEXT("PowerOfTwoMode"))
			{
				ETexturePowerOfTwoSetting::Type Value = ETexturePowerOfTwoSetting::None;
				if (EnumFromKey(Record.BeforeText, Value))
				{
					Texture->PowerOfTwoMode = Value;
				}
			}
			else if (Record.Field == TEXT("LODGroup"))
			{
				TextureGroup Value = TEXTUREGROUP_World;
				if (EnumFromKey(Record.BeforeText, Value))
				{
					Texture->LODGroup = Value;
				}
			}
			else if (Record.Field == TEXT("CompressionSettings"))
			{
				TextureCompressionSettings Value = TC_Default;
				if (EnumFromKey(Record.BeforeText, Value))
				{
					Texture->CompressionSettings = Value;
				}
			}
		}
		Texture->PostEditChange();
		Texture->MarkPackageDirty();

		bool bSaved = false;
		if (UEditorAssetSubsystem* AssetSubsystem = GEditor ? GEditor->GetEditorSubsystem<UEditorAssetSubsystem>() : nullptr)
		{
			bSaved = AssetSubsystem->SaveLoadedAsset(Texture, true);
		}
		if (!bSaved)
		{
			OutFailed += Pending.Num();
			UE_LOG(LogNibsPerf, Error, TEXT("[NibsTS] 回退保存失败 %s：改动只在内存中"), *Pair.Key);
			continue;
		}

		OutRestored += Pending.Num();
		UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS] 已回退 %s（%d 个字段）"), *Pair.Key, Pending.Num());

		for (const FRevertPending& Item : Pending)
		{
			TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
			Object->SetStringField(TEXT("time"), FDateTime::Now().ToIso8601());
			Object->SetStringField(TEXT("asset"), Item.Record.Asset);
			Object->SetStringField(TEXT("field"), Item.Record.Field);
			if (Item.bCurrentNumber)
			{
				Object->SetNumberField(TEXT("before"), Item.CurrentNumber);
				Object->SetNumberField(TEXT("after"), Item.Record.bBeforeNumber
					? Item.Record.BeforeNumber
					: FCString::Atoi(*Item.Record.BeforeText));
			}
			else
			{
				Object->SetStringField(TEXT("before"), Item.CurrentText);
				Object->SetStringField(TEXT("after"), Item.Record.BeforeText);
			}
			Object->SetStringField(TEXT("result"), TEXT("ok"));
			LogText += BuildJsonLine(Object) + LINE_TERMINATOR;
		}
	}

	if (OutRestored > 0)
	{
		OutLogPath = FString::Printf(
			TEXT("%s/revert_%s.jsonl"), *OutputDir(), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
		FFileHelper::SaveStringToFile(LogText, *OutLogPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS] 回退完成：还原 %d，已是原值 %d，失败 %d；来源 %s"),
		OutRestored, OutSkipped, OutFailed, *SourcePath);
	if (OutRestored == 0 && OutFailed == 0 && !bOutCancelled)
	{
		OutError = FString::Printf(TEXT("日志中的字段已是改前值，无需回退（来源 %s）"), *SourcePath);
		return false;
	}
	return true;
}

FString NibsTextureStream::OutputDir()
{
	const FString Dir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("NibsTextureStream"));
	FPlatformFileManager::Get().GetPlatformFile().CreateDirectoryTree(*Dir);
	return Dir;
}

FString NibsTextureStream::RebuildCurrentLevelTextureStreaming()
{
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!World)
	{
		return TEXT(" 没有已打开的关卡，未重建纹理流送；请打开关卡后执行 Build > Build Texture Streaming。");
	}

	const double StartSeconds = FPlatformTime::Seconds();
	const bool bOk = FEditorBuildUtils::EditorBuildTextureStreaming(World);
	const double ElapsedSeconds = FPlatformTime::Seconds() - StartSeconds;

	const FString Message = FString::Printf(
		TEXT(" %s当前关卡的纹理流送数据（Build Texture Streaming，%.2f 秒）。关卡已标记修改，请保存关卡；"
			"其他关卡需分别打开后重建。"),
		bOk ? TEXT("已重建") : TEXT("重建纹理流送失败或已取消"),
		ElapsedSeconds);
	UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS]%s"), *Message);
	return Message;
}

bool NibsTextureStream::ScanCurrentLevel(TArray<TSharedPtr<FNibsTextureRow>>& OutRows, FScanSummary& OutSummary, FString& OutError)
{
	OutRows.Reset();
	OutSummary = FScanSummary();
	OutError.Reset();

	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!World)
	{
		OutError = TEXT("没有已打开的关卡，请先打开一个关卡再检测");
		return false;
	}

	// 用「关卡包依赖闭包 ∩ 内存驻留贴图」取数：
	// 这样能覆盖粒子、UMG、关卡蓝图、Landscape 等非网格引用，
	// 口径与 ListTextures 一致，且不加载任何资产。
	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	const FName LevelPackage(*World->GetOutermost()->GetName());

	TSet<FName> Closure;
	TArray<FName> PendingPackages;
	PendingPackages.Add(LevelPackage);
	while (PendingPackages.Num() > 0 && Closure.Num() < 20000)
	{
		const FName Current = PendingPackages.Pop();
		if (Closure.Contains(Current))
		{
			continue;
		}
		Closure.Add(Current);
		TArray<FName> Dependencies;
		if (Registry.GetDependencies(Current, Dependencies))
		{
			for (const FName& Dependency : Dependencies)
			{
				if (!Closure.Contains(Dependency))
				{
					PendingPackages.Add(Dependency);
				}
			}
		}
	}

	FTextureList Collected;
	TSet<FString> Seen;
	int32 NonTexture2D = 0;
	int32 ActorCount = 0;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		++ActorCount;
	}
	for (TObjectIterator<UTexture2D> It; It; ++It)
	{
		UTexture2D* Texture = *It;
		if (!Texture || Texture->HasAnyFlags(RF_Transient) || !Texture->GetOutermost())
		{
			continue;
		}
		if (!Closure.Contains(Texture->GetOutermost()->GetFName()))
		{
			continue;
		}
		AddTexture(Texture, TEXT("关卡依赖"), Collected, Seen, NonTexture2D);
	}
	UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS] 关卡依赖扫描：%d 个 Actor，依赖包 %d 个，命中驻留贴图 %d 张"),
		ActorCount, Closure.Num(), Collected.Num());

	if (Collected.Num() == 0)
	{
		OutError = TEXT("当前关卡没有命中驻留贴图（关卡可能未完全加载，或贴图尚未载入内存）");
		return false;
	}

	CollectRows(Collected, OutRows, OutSummary);
	OutSummary.NonTexture2D = NonTexture2D;
	OutSummary.Notes.Add(FString::Printf(TEXT("Actor %d 个，贴图 %d 张"), ActorCount, Collected.Num()));
	if (NonTexture2D > 0)
	{
		OutSummary.Notes.Add(FString::Printf(
			TEXT("跳过非 Texture2D 资源 %d 次（立方体贴图 / 渲染目标 / 体积贴图），本工具不处理"), NonTexture2D));
	}
	if (OutRows.Num() == 0)
	{
		OutError = TEXT("本关卡没有可执行项：贴图要么已可流送，要么不满足流送条件");
		return false;
	}
	return true;
}

bool NibsTextureStream::ScanSelection(TArray<TSharedPtr<FNibsTextureRow>>& OutRows, FScanSummary& OutSummary, FString& OutError)
{
	OutRows.Reset();
	OutSummary = FScanSummary();
	OutError.Reset();

	TArray<FAssetData> SelectedAssetData;
	TArray<FString> SelectedFolders;
	if (FContentBrowserModule* ContentBrowser = FModuleManager::GetModulePtr<FContentBrowserModule>(TEXT("ContentBrowser")))
	{
		ContentBrowser->Get().GetSelectedAssets(SelectedAssetData);
		ContentBrowser->Get().GetSelectedFolders(SelectedFolders);
	}

	TArray<AActor*> SelectedActors;
	if (GEditor)
	{
		if (USelection* Selection = GEditor->GetSelectedActors())
		{
			for (FSelectionIterator It(*Selection); It; ++It)
			{
				if (AActor* Actor = Cast<AActor>(*It))
				{
					SelectedActors.Add(Actor);
				}
			}
		}
	}

	if (SelectedAssetData.Num() == 0 && SelectedActors.Num() == 0 && SelectedFolders.Num() == 1)
	{
		IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		TArray<FAssetData> FolderAssets;
		Registry.GetAssetsByPath(FName(*SelectedFolders[0]), FolderAssets, true);
		SelectedAssetData.Append(FolderAssets);
		OutSummary.Notes.Add(FString::Printf(TEXT("未选中资产，按目录 %s 递归收集 %d 个资产"), *SelectedFolders[0], FolderAssets.Num()));
	}

	if (SelectedAssetData.Num() == 0 && SelectedActors.Num() == 0)
	{
		OutError = TEXT("没有可选内容：请在内容浏览器选中贴图/材质/文件夹，或在关卡中选中物体");
		return false;
	}

	FTextureList Collected;
	TSet<FString> Seen;
	int32 NonTexture2D = 0;

	for (AActor* Actor : SelectedActors)
	{
		CollectFromActor(Actor, Collected, Seen, NonTexture2D);
	}

	TMap<FString, int32> SkippedClasses;
	for (const FAssetData& Data : SelectedAssetData)
	{
		UObject* Asset = Data.GetAsset();
		if (!Asset)
		{
			continue;
		}
		if (UTexture2D* Texture = Cast<UTexture2D>(Asset))
		{
			AddTexture(Texture, TEXT("选中"), Collected, Seen, NonTexture2D);
		}
		else if (UMaterialInterface* Material = Cast<UMaterialInterface>(Asset))
		{
			CollectFromMaterial(Material, TEXT("材质展开"), Collected, Seen, NonTexture2D);
		}
		else if (Asset->IsA(UWorld::StaticClass()))
		{
			OutSummary.Notes.Add(FString::Printf(TEXT("选中项包含关卡 %s：场景扫描请用「检测当前关卡」"), *PackagePath(Asset)));
		}
		else
		{
			SkippedClasses.FindOrAdd(Asset->GetClass()->GetName())++;
		}
	}

	for (const TPair<FString, int32>& Pair : SkippedClasses)
	{
		OutSummary.Notes.Add(FString::Printf(TEXT("跳过 %s × %d"), *Pair.Key, Pair.Value));
	}

	UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS] 选区扫描：资产 %d 个、Actor %d 个，收集到 %d 张贴图"),
		SelectedAssetData.Num(), SelectedActors.Num(), Collected.Num());

	if (Collected.Num() == 0)
	{
		OutError = TEXT("选区没有收集到贴图");
		return false;
	}

	CollectRows(Collected, OutRows, OutSummary);
	OutSummary.NonTexture2D = NonTexture2D;
	if (NonTexture2D > 0)
	{
		OutSummary.Notes.Add(FString::Printf(
			TEXT("跳过非 Texture2D 资源 %d 次（立方体贴图 / 渲染目标 / 体积贴图），本工具不处理"), NonTexture2D));
	}
	if (OutRows.Num() == 0)
	{
		OutError = TEXT("选区没有可执行项：贴图要么已可流送，要么不满足流送条件");
		return false;
	}
	return true;
}

bool NibsTextureStream::ScanProject(TArray<TSharedPtr<FNibsTextureRow>>& OutRows, FScanSummary& OutSummary, FString& OutError)
{
	OutRows.Reset();
	OutSummary = FScanSummary();
	OutError.Reset();

	// 只遍历常驻内存的贴图：NonStreaming 的图必然已加载，
	// 这样不会触发贴图构建（曾有 25062x25063 的图构建需 18 GB 导致编辑器崩溃）。
	FTextureList Collected;
	TSet<FString> Seen;
	int32 NonTexture2D = 0;
	int32 ScannedObjects = 0;
	for (TObjectIterator<UTexture2D> It; It; ++It)
	{
		UTexture2D* Texture = *It;
		if (!Texture || Texture->HasAnyFlags(RF_Transient) || Texture->GetOutermost() == GetTransientPackage())
		{
			continue;
		}
		++ScannedObjects;
		AddTexture(Texture, TEXT("常驻内存"), Collected, Seen, NonTexture2D);
	}
	UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS] 常驻内存扫描：Texture2D 对象 %d 个，收集 %d 张"),
		ScannedObjects, Collected.Num());

	if (Collected.Num() == 0)
	{
		OutError = TEXT("内存里没有收集到贴图");
		return false;
	}

	CollectRows(Collected, OutRows, OutSummary);
	OutSummary.NonTexture2D = NonTexture2D;
	OutSummary.Notes.Add(FString::Printf(TEXT("常驻内存贴图 %d 张（Texture2D 对象 %d 个）"), Collected.Num(), ScannedObjects));
	if (NonTexture2D > 0)
	{
		OutSummary.Notes.Add(FString::Printf(
			TEXT("跳过非 Texture2D 资源 %d 次（立方体贴图 / 渲染目标 / 体积贴图），本工具不处理"), NonTexture2D));
	}
	if (OutRows.Num() == 0)
	{
		OutError = TEXT("全项目没有可执行项：贴图要么已可流送，要么不满足流送条件");
		return false;
	}
	return true;
}

void NibsTextureStream::ApplyChecked(
	const TArray<TSharedPtr<FNibsTextureRow>>& Rows,
	int32& OutChanged,
	int32& OutNoop,
	int32& OutFailed,
	FString& OutLogPath,
	TArray<FString>& OutAppliedPaths,
	bool& bOutCancelled)
{
	OutChanged = 0;
	OutNoop = 0;
	OutFailed = 0;
	bOutCancelled = false;
	OutAppliedPaths.Reset();
	OutLogPath.Reset();

	TArray<TSharedPtr<FNibsTextureRow>> Selected;
	for (const TSharedPtr<FNibsTextureRow>& Row : Rows)
	{
		if (Row.IsValid() && Row->bChecked && Row->SelectedFixCount() > 0)
		{
			Selected.Add(Row);
		}
	}

	const FScopedTransaction Transaction(LOCTEXT("ApplyTextureStreamFixes", "NIBS 纹理流送：应用修复"));
	FScopedSlowTask SlowTask(
		(float)Selected.Num(),
		LOCTEXT("ApplyTextureStreamTask", "NIBS 纹理流送：正在写入资产…"));
	SlowTask.MakeDialog(true);

	FString LogText;
	for (const TSharedPtr<FNibsTextureRow>& Row : Selected)
	{
		if (SlowTask.ShouldCancel())
		{
			bOutCancelled = true;
			break;
		}
		SlowTask.EnterProgressFrame();

		UTexture2D* Texture = Row->Texture.Get();
		if (!Texture)
		{
			Texture = LoadObject<UTexture2D>(nullptr, *Row->AssetPath);
		}
		if (!Texture)
		{
			++OutFailed;
			TSharedRef<FJsonObject> Failed = MakeShared<FJsonObject>();
			Failed->SetStringField(TEXT("time"), FDateTime::Now().ToIso8601());
			Failed->SetStringField(TEXT("asset"), Row->AssetPath);
			Failed->SetStringField(TEXT("result"), TEXT("failed"));
			Failed->SetStringField(TEXT("error"), TEXT("加载贴图失败"));
			LogText += BuildJsonLine(Failed) + LINE_TERMINATOR;
			UE_LOG(LogNibsPerf, Error, TEXT("[NibsTS] 修改失败 %s：加载贴图失败"), *Row->AssetPath);
			continue;
		}

		TArray<FFieldChange> Changes;
		bool bStreamChangeAdded = false;
		if (Row->bFixStream && Row->HasFix(TEXT("STREAM")) && Texture->NeverStream != 0)
		{
			Changes.Add({ TEXT("NeverStream"), TEXT("1"), TEXT("0") });
			bStreamChangeAdded = true;
		}

		if (Row->bFixGroup && !Row->TargetLodGroup.IsEmpty())
		{
			const FString CurrentGroup = GroupKey((TextureGroup)Texture->LODGroup.GetValue());
			const FString TargetKey = NormalizeKey(Row->TargetLodGroup);
			if (CurrentGroup != TargetKey)
			{
				Changes.Add({ TEXT("LODGroup"), CurrentGroup, TargetKey });
			}
		}

		if (Texture->MipGenSettings.GetValue() != TMGS_FromTextureGroup)
		{
			// LeaveExistingMips 会阻止缩放，勾选逼近时必须一并改 mip 生成方式
			const bool bMipNeededByResize = Row->bFixResize
				&& Texture->MipGenSettings.GetValue() == TMGS_LeaveExistingMips;
			if (Row->bFixMip || bMipNeededByResize)
			{
				Changes.Add({
					TEXT("MipGenSettings"),
					EnumKey(StaticEnum<TextureMipGenSettings>(), (int64)Texture->MipGenSettings.GetValue()),
					TEXT("TMGSFROMTEXTUREGROUP") });
			}
		}

		if (Row->bFixResize && Row->SuggestedSizeX > 0 && Row->SuggestedSizeY > 0)
		{
			// 非 2 的幂下单独取消 NeverStream 会被引擎校验还原，必须和缩放一起写
			if (Texture->NeverStream != 0 && !bStreamChangeAdded)
			{
				Changes.Add({ TEXT("NeverStream"), TEXT("1"), TEXT("0") });
				bStreamChangeAdded = true;
			}

			const bool bResizeDiffers =
				Texture->PowerOfTwoMode.GetValue() != ETexturePowerOfTwoSetting::ResizeToSpecificResolution
				|| Texture->ResizeDuringBuildX != Row->SuggestedSizeX
				|| Texture->ResizeDuringBuildY != Row->SuggestedSizeY;
			if (bResizeDiffers)
			{
				Changes.Add({
					TEXT("PowerOfTwoMode"),
					EnumKey(StaticEnum<ETexturePowerOfTwoSetting::Type>(), (int64)Texture->PowerOfTwoMode.GetValue()),
					EnumKey(StaticEnum<ETexturePowerOfTwoSetting::Type>(), (int64)ETexturePowerOfTwoSetting::ResizeToSpecificResolution) });
			}
		}

		if (Row->bFixComp && Row->HasFix(TEXT("COMP")) && Texture->CompressionSettings.GetValue() != TC_Default)
		{
			Changes.Add({
				TEXT("CompressionSettings"),
				EnumKey(StaticEnum<TextureCompressionSettings>(), (int64)Texture->CompressionSettings.GetValue()),
				TEXT("TCDEFAULT") });
		}

		if (Changes.Num() == 0)
		{
			++OutNoop;
			continue;
		}

		Texture->Modify();
		Texture->PreEditChange(nullptr);
		for (const FFieldChange& Change : Changes)
		{
			if (Change.Field == TEXT("NeverStream"))
			{
				Texture->NeverStream = 0;
			}
			else if (Change.Field == TEXT("MipGenSettings"))
			{
				Texture->MipGenSettings = TMGS_FromTextureGroup;
			}
			else if (Change.Field == TEXT("PowerOfTwoMode"))
			{
				Texture->PowerOfTwoMode = ETexturePowerOfTwoSetting::ResizeToSpecificResolution;
				Texture->ResizeDuringBuildX = Row->SuggestedSizeX;
				Texture->ResizeDuringBuildY = Row->SuggestedSizeY;
			}
			else if (Change.Field == TEXT("LODGroup"))
			{
				TextureGroup Value = TEXTUREGROUP_WorldNormalMap;
				if (EnumFromKey(NormalizeKey(Row->TargetLodGroup), Value))
				{
					Texture->LODGroup = Value;
				}
			}
			else if (Change.Field == TEXT("CompressionSettings"))
			{
				Texture->CompressionSettings = TC_Default;
			}
		}
		Texture->PostEditChange();
		Texture->MarkPackageDirty();

		bool bSaved = false;
		if (UEditorAssetSubsystem* AssetSubsystem = GEditor ? GEditor->GetEditorSubsystem<UEditorAssetSubsystem>() : nullptr)
		{
			bSaved = AssetSubsystem->SaveLoadedAsset(Texture, true);
		}
		if (!bSaved)
		{
			++OutFailed;
			TSharedRef<FJsonObject> Failed = MakeShared<FJsonObject>();
			Failed->SetStringField(TEXT("time"), FDateTime::Now().ToIso8601());
			Failed->SetStringField(TEXT("asset"), Row->AssetPath);
			Failed->SetStringField(TEXT("result"), TEXT("failed"));
			Failed->SetStringField(TEXT("error"), TEXT("保存资产失败；改动只在内存中"));
			LogText += BuildJsonLine(Failed) + LINE_TERMINATOR;
			UE_LOG(LogNibsPerf, Error, TEXT("[NibsTS] 保存失败 %s：改动只在内存中"), *Row->AssetPath);
			continue;
		}

		++OutChanged;
		OutAppliedPaths.Add(Row->AssetPath);

		for (const FFieldChange& Change : Changes)
		{
			TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
			Object->SetStringField(TEXT("time"), FDateTime::Now().ToIso8601());
			Object->SetStringField(TEXT("asset"), Row->AssetPath);
			Object->SetStringField(TEXT("field"), Change.Field);
			if (Change.Field == TEXT("NeverStream"))
			{
				// 回退里 bool(before) 依赖数值类型
				Object->SetNumberField(TEXT("before"), FCString::Atoi(*Change.Before));
				Object->SetNumberField(TEXT("after"), FCString::Atoi(*Change.After));
			}
			else
			{
				Object->SetStringField(TEXT("before"), Change.Before);
				Object->SetStringField(TEXT("after"), Change.After);
			}
			if (Change.Field == TEXT("PowerOfTwoMode") && Row->SuggestedSizeX > 0)
			{
				Object->SetStringField(TEXT("detail"), Row->SuggestedSizeLabel());
			}
			Object->SetStringField(TEXT("result"), TEXT("ok"));
			LogText += BuildJsonLine(Object) + LINE_TERMINATOR;
		}

		UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS] 已修改 %s"), *Row->AssetPath);
	}

	if (OutChanged > 0 || OutFailed > 0)
	{
		OutLogPath = FString::Printf(
			TEXT("%s/apply_%s.jsonl"), *OutputDir(), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
		FFileHelper::SaveStringToFile(LogText, *OutLogPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS] 应用完成：修改 %d，无变化 %d，失败 %d%s；日志 %s"),
			OutChanged, OutNoop, OutFailed, bOutCancelled ? TEXT("，已取消") : TEXT(""), *OutLogPath);
	}
	else
	{
		UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS] 应用完成：没有需要写入的字段（无变化 %d%s）"),
			OutNoop, bOutCancelled ? TEXT("，已取消") : TEXT(""));
	}
}

#endif // WITH_EDITOR

#undef LOCTEXT_NAMESPACE
