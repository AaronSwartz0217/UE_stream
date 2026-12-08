#include "Editor/SNibsTextureStreamPanel.h"

#if WITH_EDITOR

#include "Editor/NibsTextureStreamScanner.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"
#include "NibsPerfLog.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/SHeaderRow.h"
#include "Widgets/Views/STableRow.h"

namespace
{
	FSlateColor NormalText()
	{
		return FSlateColor::UseForeground();
	}

	FSlateColor WarnText()
	{
		return FSlateColor(FLinearColor(0.95f, 0.70f, 0.24f));
	}
}

/** 表格行：行勾选 + 5 个修复开关 + 只读信息列。 */
class SNibsTextureStreamRow : public SMultiColumnTableRow<TSharedPtr<FNibsTextureRow>>
{
public:
	SLATE_BEGIN_ARGS(SNibsTextureStreamRow) {}
		SLATE_ARGUMENT(TSharedPtr<FNibsTextureRow>, Item)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, const TSharedRef<STableViewBase>& OwnerTable)
	{
		Item = InArgs._Item;
		FSuperRowType::Construct(FTableRowArgs(), OwnerTable);
	}

	virtual TSharedRef<SWidget> GenerateWidgetForColumn(const FName& ColumnName) override
	{
		if (!Item.IsValid())
		{
			return SNullWidget::NullWidget;
		}

		if (ColumnName == TEXT("Check"))
		{
			return SNew(SBox)
				.HAlign(HAlign_Center)
				.VAlign(VAlign_Center)
				[
					SNew(SCheckBox)
					.IsChecked_Lambda([this]()
					{
						return Item->bChecked ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
					})
					.OnCheckStateChanged_Lambda([this](ECheckBoxState NewState)
					{
						if (Item.IsValid())
						{
							Item->bChecked = NewState == ECheckBoxState::Checked;
						}
					})
					.ToolTipText(FText::FromString(TEXT("勾选本行后，才会写入本行打开的修复项")))
				];
		}

		if (ColumnName == TEXT("Path"))
		{
			const FString Tooltip = FString::Printf(
				TEXT("%s\n来源：%s\nLOD 组：%s\nMipGen：%s\n压缩：%s\n原始 mip0：%.2f MB"),
				*Item->AssetPath, *Item->Source, *Item->LodGroup, *Item->MipGen, *Item->Compression, Item->RawMegaBytes());
			return MakeCell(Item->AssetPath, Tooltip, NormalText());
		}

		if (ColumnName == TEXT("Kind"))
		{
			return MakeCell(Item->Kind, FString::Printf(TEXT("按 LOD 组与压缩设置判定：%s"), *Item->Kind), NormalText());
		}

		if (ColumnName == TEXT("Size"))
		{
			const FString Suggested = Item->SuggestedSizeLabel();
			const FString Tooltip = Suggested.IsEmpty()
				? FString::Printf(TEXT("当前 %s（已是 2 的幂或已设置缩放模式）"), *Item->SizeLabel())
				: FString::Printf(
					TEXT("当前 %s\n逼近压缩建议：%s（最近 2 的幂，受 Quest 3 设备档上限约束）\n会重编贴图，长宽比可能变化"),
					*Item->SizeLabel(), *Suggested);
			return MakeCell(Item->SizeColumnLabel(), Tooltip, Suggested.IsEmpty() ? NormalText() : WarnText());
		}

		if (ColumnName == TEXT("Mips"))
		{
			const FString Tooltip = Item->bNoMipmaps
				? TEXT("MipGenSettings=NoMipmaps：没有 mip 链，无法流送，也不受 MaxLODSize 限制")
				: FString::Printf(TEXT("%d 级 mip"), Item->NumMips);
			return MakeCell(Item->MipLabel(), Tooltip, Item->bNoMipmaps ? WarnText() : NormalText());
		}

		if (ColumnName == TEXT("Format"))
		{
			return MakeCell(Item->Format, FString::Printf(TEXT("压缩设置：%s"), *Item->Compression), NormalText());
		}

		if (ColumnName == TEXT("Effective"))
		{
			const bool bCapped = Item->CapMaxLOD > 0
				&& !Item->bNoMipmaps
				&& Item->EffectiveSizeLabel() != Item->SizeLabel();
			return MakeCell(Item->EffectiveSizeLabel(), Item->EffectiveTooltip(), bCapped ? WarnText() : NormalText());
		}

		if (ColumnName == TEXT("Stream"))
		{
			return MakeFixCell(
				&FNibsTextureRow::bFixStream,
				TEXT("STREAM"),
				TEXT("取消 NeverStream（1 -> 0）。安全项，不重编贴图。"));
		}

		if (ColumnName == TEXT("Group"))
		{
			return MakeFixCell(
				&FNibsTextureRow::bFixGroup,
				TEXT("GROUP"),
				TEXT("法线图 LOD 组 World -> WorldNormalMap。会重编贴图，可能影响采样。"));
		}

		if (ColumnName == TEXT("MipFix"))
		{
			return MakeFixCell(
				&FNibsTextureRow::bFixMip,
				TEXT("MIP"),
				TEXT("MipGenSettings 改为 FromTextureGroup，生成 mip 链。会重编贴图。"));
		}

		if (ColumnName == TEXT("Resize"))
		{
			const FString Tip = Item->SuggestedSizeX > 0
				? FString::Printf(
					TEXT("逼近压缩：%s -> %s。会重编贴图，长宽比会变。"),
					*Item->SizeLabel(), *Item->SuggestedSizeLabel())
				: TEXT("仅非 2 的幂贴图可用：按最近 2 的幂重设尺寸。");
			return MakeFixCell(&FNibsTextureRow::bFixResize, TEXT("RESIZE"), Tip);
		}

		if (ColumnName == TEXT("Comp"))
		{
			return MakeFixCell(
				&FNibsTextureRow::bFixComp,
				TEXT("COMP"),
				TEXT("未压缩像素格式改为压缩设置 Default（PC DXT / Android ASTC）。会重编贴图。"));
		}

		if (ColumnName == TEXT("Reason"))
		{
			return MakeCell(Item->Reason, Item->Reason, NormalText());
		}

		if (ColumnName == TEXT("Refs"))
		{
			return MakeCell(Item->RefLabel(), TEXT("引用该贴图的包数量"), NormalText());
		}

		return SNullWidget::NullWidget;
	}

private:
	TSharedRef<SWidget> MakeCell(const FString& Text, const FString& Tooltip, const FSlateColor& Color) const
	{
		return SNew(SBox)
			.Padding(FMargin(4.f, 0.f))
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(FText::FromString(Text))
				.ToolTipText(FText::FromString(Tooltip))
				.ColorAndOpacity(Color)
			];
	}

	TSharedRef<SWidget> MakeFixCell(bool FNibsTextureRow::*Flag, const FString& Fix, const FString& Tip)
	{
		const bool bAvailable = Item.IsValid() && Item->HasFix(Fix);
		return SNew(SBox)
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				SNew(SCheckBox)
				.IsEnabled(bAvailable)
				.IsChecked_Lambda([this, Flag, bAvailable]()
				{
					return bAvailable && Item.IsValid() && (Item.Get()->*Flag)
						? ECheckBoxState::Checked
						: ECheckBoxState::Unchecked;
				})
				.OnCheckStateChanged_Lambda([this, Flag, bAvailable](ECheckBoxState NewState)
				{
					if (!Item.IsValid() || !bAvailable)
					{
						return;
					}
					const bool bOn = NewState == ECheckBoxState::Checked;
					Item.Get()->*Flag = bOn;
					if (bOn)
					{
						// 打开修复项时顺手勾上本行，避免「开了修复但行没勾」的误判
						Item->bChecked = true;
					}
				})
				.ToolTipText(FText::FromString(Tip))
			];
	}

	TSharedPtr<FNibsTextureRow> Item;
};

void SNibsTextureStreamPanel::Construct(const FArguments& InArgs)
{
	StatusMessage = TEXT(
		"检测后逐项勾选要执行的修复。默认只开 STREAM（取消 NeverStream，不重编贴图）；"
		"MIP / 归组 / 逼近 / COMP 会重编贴图，必须逐项勾选并确认原因列的风险。"
		"「逼近」按最近 2 的幂重设尺寸，例如 3333x4747 -> 4096x4096。"
		"应用或回退后会自动重建当前关卡的纹理流送数据（Build Texture Streaming），与 NIBS 批量 LOD 工具保持一致。");

	if (IConsoleVariable* PoolCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Streaming.PoolSize")))
	{
		DefaultPoolText = FString::FromInt(PoolCVar->GetInt());
	}
	else
	{
		DefaultPoolText = TEXT("512");
	}

	DeviceOptions.Add(MakeShared<FString>(TEXT("Meta Quest 3")));
	SelectedDevice = DeviceOptions[0];
	RefreshChangelogOptions();

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(FCoreStyle::Get().GetBrush("ToolPanel.GroupBorder"))
		.Padding(8.f)
		[
			SNew(SVerticalBox)

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.f, 0.f, 0.f, 6.f)
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("NIBS 纹理流送 · 可勾选列表")))
				.Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.f, 0.f, 0.f, 6.f)
			[
				MakeToolbar()
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.f, 0.f, 0.f, 4.f)
			[
				SNew(STextBlock)
				.Text(this, &SNibsTextureStreamPanel::GetStatsText)
			]

			+ SVerticalBox::Slot()
			.FillHeight(1.f)
			[
				SNew(SBorder)
				.Padding(FMargin(1.f))
				[
					SAssignNew(RowListView, SListView<TSharedPtr<FNibsTextureRow>>)
					.ListItemsSource(&Rows)
					.OnGenerateRow(this, &SNibsTextureStreamPanel::OnGenerateRow)
					.SelectionMode(ESelectionMode::None)
					.HeaderRow(MakeHeaderRow())
				]
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.f, 6.f, 0.f, 0.f)
			[
				SNew(STextBlock)
				.AutoWrapText(true)
				.ColorAndOpacity(FSlateColor(FLinearColor(0.72f, 0.72f, 0.72f)))
				.Text(this, &SNibsTextureStreamPanel::GetStatusText)
			]
		]
	];
}

TSharedRef<SHeaderRow> SNibsTextureStreamPanel::MakeHeaderRow()
{
	return SNew(SHeaderRow)
		+ SHeaderRow::Column(TEXT("Check"))
		.FixedWidth(34.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("选")))

		+ SHeaderRow::Column(TEXT("Path"))
		.FillWidth(2.4f)
		.DefaultLabel(FText::FromString(TEXT("资产")))

		+ SHeaderRow::Column(TEXT("Kind"))
		.FixedWidth(74.f)
		.DefaultLabel(FText::FromString(TEXT("类型")))

		+ SHeaderRow::Column(TEXT("Size"))
		.FixedWidth(160.f)
		.DefaultLabel(FText::FromString(TEXT("尺寸（建议）")))

		+ SHeaderRow::Column(TEXT("Mips"))
		.FixedWidth(44.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("Mip")))

		+ SHeaderRow::Column(TEXT("Format"))
		.FixedWidth(100.f)
		.DefaultLabel(FText::FromString(TEXT("格式")))

		+ SHeaderRow::Column(TEXT("Effective"))
		.FixedWidth(124.f)
		.DefaultLabel(FText::FromString(TEXT("Quest3 打包")))

		+ SHeaderRow::Column(TEXT("Stream"))
		.FixedWidth(58.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("STREAM")))

		+ SHeaderRow::Column(TEXT("Group"))
		.FixedWidth(52.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("归组")))

		+ SHeaderRow::Column(TEXT("MipFix"))
		.FixedWidth(46.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("MIP")))

		+ SHeaderRow::Column(TEXT("Resize"))
		.FixedWidth(52.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("逼近")))

		+ SHeaderRow::Column(TEXT("Comp"))
		.FixedWidth(48.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("COMP")))

		+ SHeaderRow::Column(TEXT("Reason"))
		.FillWidth(3.2f)
		.DefaultLabel(FText::FromString(TEXT("原因 / 风险")))

		+ SHeaderRow::Column(TEXT("Refs"))
		.FixedWidth(52.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("引用")));
}

TSharedRef<SWidget> SNibsTextureStreamPanel::MakeToolbar()
{
	return SNew(SVerticalBox)

		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.f, 0.f, 0.f, 4.f)
		[
			SNew(SHorizontalBox)

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 4.f, 0.f)
			[
				SNew(SButton)
				.Text(FText::FromString(TEXT("检测当前关卡")))
				.ToolTipText(FText::FromString(TEXT("遍历当前关卡所有 Actor 的网格/贴花材质，列出可处理的贴图，不写资产")))
				.OnClicked(this, &SNibsTextureStreamPanel::OnScanLevelClicked)
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 4.f, 0.f)
			[
				SNew(SButton)
				.Text(FText::FromString(TEXT("检测选中内容")))
				.ToolTipText(FText::FromString(TEXT("扫描内容浏览器选中的贴图/材质/文件夹，或关卡中选中的物体")))
				.OnClicked(this, &SNibsTextureStreamPanel::OnScanSelectionClicked)
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 12.f, 0.f)
			[
				SNew(SButton)
				.Text(FText::FromString(TEXT("检测全项目")))
				.ToolTipText(FText::FromString(TEXT("扫描已加载到内存的全部贴图（等价 ListTextures 的常驻口径），只读不加载资产")))
				.OnClicked(this, &SNibsTextureStreamPanel::OnScanProjectClicked)
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 4.f, 0.f)
			[
				SNew(SButton)
				.Text(FText::FromString(TEXT("全选")))
				.ToolTipText(FText::FromString(TEXT("勾选列表中的全部行")))
				.OnClicked(this, &SNibsTextureStreamPanel::OnSelectAllClicked)
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 4.f, 0.f)
			[
				SNew(SButton)
				.Text(FText::FromString(TEXT("全不选")))
				.ToolTipText(FText::FromString(TEXT("清空所有行勾选")))
				.OnClicked(this, &SNibsTextureStreamPanel::OnSelectNoneClicked)
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 12.f, 0.f)
			[
				SNew(SButton)
				.Text(FText::FromString(TEXT("只选 STREAM（安全）")))
				.ToolTipText(FText::FromString(TEXT("所有行只保留 STREAM 修复：取消 NeverStream，不重编贴图；并清空其余会重编的修复开关")))
				.OnClicked(this, &SNibsTextureStreamPanel::OnSelectApplyOnlyClicked)
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			[
				SNew(SButton)
				.Text(this, &SNibsTextureStreamPanel::GetApplyButtonText)
				.ToolTipText(FText::FromString(TEXT("只对已勾选行、已勾选的修复项写入资产；未勾选内容不动")))
				.IsEnabled(this, &SNibsTextureStreamPanel::IsApplyEnabled)
				.OnClicked(this, &SNibsTextureStreamPanel::OnApplyClicked)
			]
		]

		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			SNew(SHorizontalBox)

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 2.f, 0.f)
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("目标设备")))
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 4.f, 0.f)
			[
				SNew(SBox)
				.WidthOverride(132.f)
				[
					SAssignNew(DeviceCombo, SComboBox<TSharedPtr<FString>>)
					.OptionsSource(&DeviceOptions)
					.InitiallySelectedItem(SelectedDevice)
					.OnGenerateWidget(this, &SNibsTextureStreamPanel::MakeDeviceWidget)
					.OnSelectionChanged(this, &SNibsTextureStreamPanel::OnDeviceSelected)
					[
						SNew(STextBlock)
						.Text(this, &SNibsTextureStreamPanel::GetSelectedDeviceText)
					]
				]
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(12.f, 0.f, 2.f, 0.f)
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("回退批次")))
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 4.f, 0.f)
			[
				SNew(SBox)
				.WidthOverride(230.f)
				[
					SAssignNew(ChangelogCombo, SComboBox<TSharedPtr<FString>>)
					.OptionsSource(&ChangelogOptions)
					.InitiallySelectedItem(SelectedChangelog)
					.OnGenerateWidget(this, &SNibsTextureStreamPanel::MakeChangelogWidget)
					.OnSelectionChanged(this, &SNibsTextureStreamPanel::OnChangelogSelected)
					[
						SNew(STextBlock)
						.Text(this, &SNibsTextureStreamPanel::GetSelectedChangelogText)
					]
				]
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 12.f, 0.f)
			[
				SNew(SButton)
				.Text(FText::FromString(TEXT("回退所选批次")))
				.ToolTipText(FText::FromString(TEXT("按所选 apply_*.jsonl 把字段还原为改前值；回退本身也会写 revert_*.jsonl")))
				.IsEnabled_Lambda([this]() { return SelectedChangelog.IsValid(); })
				.OnClicked(this, &SNibsTextureStreamPanel::OnRevertClicked)
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 12.f, 0.f)
			[
				SNew(SButton)
				.Text(FText::FromString(TEXT("打开输出目录")))
				.ToolTipText(FText::FromString(TEXT("打开 Saved/NibsTextureStream，查看 apply_*.jsonl 变更日志")))
				.OnClicked(this, &SNibsTextureStreamPanel::OnOpenOutputDirClicked)
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 2.f, 0.f)
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("流送池(MB)")))
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 4.f, 0.f)
			.VAlign(VAlign_Center)
			[
				SNew(SBox)
				.WidthOverride(72.f)
				[
					SAssignNew(PoolSizeBox, SEditableTextBox)
					.Text(FText::FromString(DefaultPoolText))
				]
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.f, 0.f, 4.f, 0.f)
			[
				SNew(SButton)
				.Text(FText::FromString(TEXT("应用池上限")))
				.ToolTipText(FText::FromString(TEXT("设置 r.Streaming.PoolSize，仅当前编辑器会话生效；Quest 目标建议 512")))
				.OnClicked(this, &SNibsTextureStreamPanel::OnApplyPoolClicked)
			]

			+ SHorizontalBox::Slot()
			.AutoWidth()
			[
				SNew(SButton)
				.Text(FText::FromString(TEXT("恢复默认")))
				.ToolTipText(FText::FromString(TEXT("恢复面板打开时读到的池上限")))
				.OnClicked(this, &SNibsTextureStreamPanel::OnRestorePoolClicked)
			]
		];
}

TSharedRef<SWidget> SNibsTextureStreamPanel::MakeChangelogWidget(TSharedPtr<FString> Item)
{
	const FString Label = Item.IsValid() ? FPaths::GetCleanFilename(*Item) : FString();
	return SNew(STextBlock).Text(FText::FromString(Label));
}

void SNibsTextureStreamPanel::OnChangelogSelected(TSharedPtr<FString> Item, ESelectInfo::Type SelectInfo)
{
	if (Item.IsValid())
	{
		SelectedChangelog = Item;
		StatusMessage = FString::Printf(TEXT("已选择回退批次：%s"), *FPaths::GetCleanFilename(*Item));
	}
}

void SNibsTextureStreamPanel::RefreshChangelogOptions()
{
	const FString Previous = SelectedChangelog.IsValid() ? *SelectedChangelog : FString();

	TArray<FString> Paths;
	NibsTextureStream::ListChangelogs(Paths);

	ChangelogOptions.Reset();
	SelectedChangelog.Reset();
	for (const FString& Path : Paths)
	{
		TSharedPtr<FString> Option = MakeShared<FString>(Path);
		ChangelogOptions.Add(Option);
		if (!Previous.IsEmpty() && Path == Previous)
		{
			SelectedChangelog = Option;
		}
	}
	if (!SelectedChangelog.IsValid() && ChangelogOptions.Num() > 0)
	{
		SelectedChangelog = ChangelogOptions[0];
	}

	if (ChangelogCombo.IsValid())
	{
		ChangelogCombo->RefreshOptions();
		ChangelogCombo->SetSelectedItem(SelectedChangelog);
	}
}

FText SNibsTextureStreamPanel::GetSelectedChangelogText() const
{
	return FText::FromString(SelectedChangelog.IsValid()
		? FPaths::GetCleanFilename(*SelectedChangelog)
		: FString(TEXT("无变更日志")));
}

TSharedRef<SWidget> SNibsTextureStreamPanel::MakeDeviceWidget(TSharedPtr<FString> Item)
{
	return SNew(STextBlock).Text(FText::FromString(Item.IsValid() ? *Item : FString(TEXT("Meta Quest 3"))));
}

void SNibsTextureStreamPanel::OnDeviceSelected(TSharedPtr<FString> Item, ESelectInfo::Type SelectInfo)
{
	if (Item.IsValid())
	{
		SelectedDevice = Item;
		StatusMessage = FString::Printf(
			TEXT("目标设备：%s。有效尺寸列按该设备档的纹理组上限估算；其他设备继承引擎默认。"), **Item);
	}
}

FText SNibsTextureStreamPanel::GetSelectedDeviceText() const
{
	return FText::FromString(SelectedDevice.IsValid() ? *SelectedDevice : FString(TEXT("Meta Quest 3")));
}

TSharedRef<ITableRow> SNibsTextureStreamPanel::OnGenerateRow(
	TSharedPtr<FNibsTextureRow> Item, const TSharedRef<STableViewBase>& OwnerTable)
{
	return SNew(SNibsTextureStreamRow, OwnerTable).Item(Item);
}

void SNibsTextureStreamPanel::RunScan(EScanMode Mode)
{
	Rows.Reset();
	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}

	NibsTextureStream::FScanSummary Summary;
	FString Error;
	TArray<TSharedPtr<FNibsTextureRow>> NewRows;

	const double StartSeconds = FPlatformTime::Seconds();
	bool bOk = false;
	switch (Mode)
	{
	case EScanMode::Level:
		bOk = NibsTextureStream::ScanCurrentLevel(NewRows, Summary, Error);
		break;
	case EScanMode::Selection:
		bOk = NibsTextureStream::ScanSelection(NewRows, Summary, Error);
		break;
	default:
		bOk = NibsTextureStream::ScanProject(NewRows, Summary, Error);
		break;
	}
	const double ElapsedSeconds = FPlatformTime::Seconds() - StartSeconds;

	LastScanned = Summary.Scanned;
	FString SkippedText;
	for (const TPair<FString, int32>& Pair : Summary.SkippedByPlan)
	{
		if (!SkippedText.IsEmpty())
		{
			SkippedText += TEXT("，");
		}
		SkippedText += FString::Printf(TEXT("%s %d"), *Pair.Key, Pair.Value);
	}
	for (const FString& Note : Summary.Notes)
	{
		UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS] %s"), *Note);
	}

	if (!bOk)
	{
		StatusMessage = FString::Printf(TEXT("%s（用时 %.1f 秒）"), *Error, ElapsedSeconds);
		if (RowListView.IsValid())
		{
			RowListView->RequestListRefresh();
		}
		return;
	}

	Rows = MoveTemp(NewRows);
	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}

	StatusMessage = FString::Printf(
		TEXT("检测完成：扫到 %d 张贴图，可处理 %d 项，用时 %.1f 秒。默认只勾 STREAM；"
			"MIP / 归组 / 逼近 / COMP 会重编贴图，请逐项确认后再执行。"),
		Summary.Scanned, Summary.Actionable, ElapsedSeconds);
	if (!SkippedText.IsEmpty())
	{
		StatusMessage += FString::Printf(TEXT(" 排除：%s。"), *SkippedText);
	}
}

FReply SNibsTextureStreamPanel::OnScanLevelClicked()
{
	RunScan(EScanMode::Level);
	return FReply::Handled();
}

FReply SNibsTextureStreamPanel::OnScanSelectionClicked()
{
	RunScan(EScanMode::Selection);
	return FReply::Handled();
}

FReply SNibsTextureStreamPanel::OnScanProjectClicked()
{
	RunScan(EScanMode::Project);
	return FReply::Handled();
}

FReply SNibsTextureStreamPanel::OnSelectAllClicked()
{
	for (const TSharedPtr<FNibsTextureRow>& Row : Rows)
	{
		if (Row.IsValid())
		{
			Row->bChecked = true;
		}
	}
	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}
	return FReply::Handled();
}

FReply SNibsTextureStreamPanel::OnSelectNoneClicked()
{
	for (const TSharedPtr<FNibsTextureRow>& Row : Rows)
	{
		if (Row.IsValid())
		{
			Row->bChecked = false;
		}
	}
	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}
	return FReply::Handled();
}

FReply SNibsTextureStreamPanel::OnSelectApplyOnlyClicked()
{
	for (const TSharedPtr<FNibsTextureRow>& Row : Rows)
	{
		if (!Row.IsValid())
		{
			continue;
		}
		// 只保留安全项：有 STREAM 的行才勾选，其余会重编的修复全部清空
		const bool bHasStream = Row->HasFix(TEXT("STREAM"));
		Row->bChecked = bHasStream;
		Row->bFixStream = bHasStream;
		Row->bFixGroup = false;
		Row->bFixMip = false;
		Row->bFixResize = false;
		Row->bFixComp = false;
	}
	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}
	return FReply::Handled();
}

FReply SNibsTextureStreamPanel::OnApplyClicked()
{
	int32 Changed = 0;
	int32 Noop = 0;
	int32 Failed = 0;
	FString ChangelogPath;
	TArray<FString> AppliedPaths;
	bool bCancelled = false;

	NibsTextureStream::ApplyChecked(Rows, Changed, Noop, Failed, ChangelogPath, AppliedPaths, bCancelled);

	if (AppliedPaths.Num() > 0)
	{
		const TSet<FString> Applied(AppliedPaths);
		Rows.RemoveAll([&Applied](const TSharedPtr<FNibsTextureRow>& Row)
		{
			return Row.IsValid() && Applied.Contains(Row->AssetPath);
		});
	}
	if (RowListView.IsValid())
	{
		RowListView->RequestListRefresh();
	}
	RefreshChangelogOptions();

	const FString CancelText = bCancelled ? TEXT("已取消（仅处理了部分行）。") : FString();
	StatusMessage = ChangelogPath.IsEmpty()
		? FString::Printf(TEXT("%s已写入 %d 项，无变化 %d，失败 %d。"), *CancelText, Changed, Noop, Failed)
		: FString::Printf(
			TEXT("%s已写入 %d 项，无变化 %d，失败 %d。变更日志：%s（可在下方选择批次回退）"),
			*CancelText, Changed, Noop, Failed, *FPaths::GetCleanFilename(ChangelogPath));

	// 贴图的 NeverStream / mip / 尺寸都会进入组件流送数据，改完必须重建当前关卡，否则与 LOD 工具的自动重建不对称
	if (Changed > 0)
	{
		StatusMessage += NibsTextureStream::RebuildCurrentLevelTextureStreaming();
	}

	return FReply::Handled();
}

FReply SNibsTextureStreamPanel::OnRevertClicked()
{
	if (!SelectedChangelog.IsValid())
	{
		StatusMessage = TEXT("没有可回退的变更日志，请先执行一次应用。");
		return FReply::Handled();
	}

	int32 Restored = 0;
	int32 Skipped = 0;
	int32 Failed = 0;
	FString RevertLog;
	FString Error;
	bool bCancelled = false;

	const FString SourcePath = *SelectedChangelog;
	const bool bOk = NibsTextureStream::RevertChangelog(
		SourcePath, Restored, Skipped, Failed, RevertLog, bCancelled, Error);
	if (!bOk)
	{
		StatusMessage = FString::Printf(TEXT("回退未执行：%s"), *Error);
		return FReply::Handled();
	}

	StatusMessage = FString::Printf(
		TEXT("%s回退完成：还原 %d 项，已是改前值 %d，失败 %d。来源：%s。请重新检测刷新列表。"),
		bCancelled ? TEXT("已取消（仅处理了部分行）。") : TEXT(""),
		Restored, Skipped, Failed, *FPaths::GetCleanFilename(SourcePath));
	if (!RevertLog.IsEmpty())
	{
		StatusMessage += FString::Printf(TEXT(" 回退日志：%s"), *FPaths::GetCleanFilename(RevertLog));
	}

	// 回退同样改了贴图属性，需要重建流送，避免与 LOD 工具产出的关卡数据不一致
	if (Restored > 0)
	{
		StatusMessage += NibsTextureStream::RebuildCurrentLevelTextureStreaming();
	}
	return FReply::Handled();
}

FReply SNibsTextureStreamPanel::OnOpenOutputDirClicked()
{
	FPlatformProcess::ExploreFolder(*NibsTextureStream::OutputDir());
	return FReply::Handled();
}

FReply SNibsTextureStreamPanel::OnApplyPoolClicked()
{
	const FString Text = PoolSizeBox.IsValid() ? PoolSizeBox->GetText().ToString().TrimStartAndEnd() : FString();
	const int32 Requested = FCString::Atoi(*Text);
	const int32 Clamped = FMath::Clamp(Requested, 64, 8192);

	if (IConsoleVariable* PoolCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Streaming.PoolSize")))
	{
		PoolCVar->Set(Clamped, ECVF_SetByCode);
		StatusMessage = FString::Printf(
			TEXT("已设置 r.Streaming.PoolSize = %d MB（仅当前会话）。观察 stat streaming 的 Cached Mips 是否开始下降。"),
			Clamped);
		UE_LOG(LogNibsPerf, Log, TEXT("[NibsTS] 流送池上限设为 %d MB"), Clamped);
	}
	else
	{
		StatusMessage = TEXT("未找到 r.Streaming.PoolSize，设置失败。");
	}
	return FReply::Handled();
}

FReply SNibsTextureStreamPanel::OnRestorePoolClicked()
{
	const int32 DefaultValue = FCString::Atoi(*DefaultPoolText);
	if (IConsoleVariable* PoolCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Streaming.PoolSize")))
	{
		PoolCVar->Set(DefaultValue, ECVF_SetByCode);
		if (PoolSizeBox.IsValid())
		{
			PoolSizeBox->SetText(FText::FromString(DefaultPoolText));
		}
		StatusMessage = FString::Printf(TEXT("流送池上限已恢复为 %d MB"), DefaultValue);
	}
	return FReply::Handled();
}

int32 SNibsTextureStreamPanel::CheckedCount() const
{
	int32 Count = 0;
	for (const TSharedPtr<FNibsTextureRow>& Row : Rows)
	{
		if (Row.IsValid() && Row->bChecked)
		{
			++Count;
		}
	}
	return Count;
}

int32 SNibsTextureStreamPanel::SelectedFixCount() const
{
	int32 Count = 0;
	for (const TSharedPtr<FNibsTextureRow>& Row : Rows)
	{
		if (Row.IsValid() && Row->bChecked)
		{
			Count += Row->SelectedFixCount();
		}
	}
	return Count;
}

FText SNibsTextureStreamPanel::GetStatsText() const
{
	if (Rows.Num() == 0)
	{
		return FText::FromString(FString::Printf(TEXT("已扫到 %d 张贴图，当前没有可处理项"), LastScanned));
	}

	int32 StreamCount = 0;
	int32 GroupCount = 0;
	int32 MipCount = 0;
	int32 ResizeCount = 0;
	int32 CompCount = 0;
	for (const TSharedPtr<FNibsTextureRow>& Row : Rows)
	{
		if (!Row.IsValid())
		{
			continue;
		}
		StreamCount += Row->HasFix(TEXT("STREAM")) ? 1 : 0;
		GroupCount += Row->HasFix(TEXT("GROUP")) ? 1 : 0;
		MipCount += Row->HasFix(TEXT("MIP")) ? 1 : 0;
		ResizeCount += Row->HasFix(TEXT("RESIZE")) ? 1 : 0;
		CompCount += Row->HasFix(TEXT("COMP")) ? 1 : 0;
	}

	return FText::FromString(FString::Printf(
		TEXT("可处理 %d 项（STREAM %d / 归组 %d / MIP %d / 逼近 %d / COMP %d，可叠加） | 已勾选 %d 行，已选修复 %d 项"),
		Rows.Num(), StreamCount, GroupCount, MipCount, ResizeCount, CompCount, CheckedCount(), SelectedFixCount()));
}

FText SNibsTextureStreamPanel::GetStatusText() const
{
	return FText::FromString(StatusMessage);
}

FText SNibsTextureStreamPanel::GetApplyButtonText() const
{
	return FText::FromString(FString::Printf(TEXT("执行勾选（%d 行 / %d 项）"), CheckedCount(), SelectedFixCount()));
}

bool SNibsTextureStreamPanel::IsApplyEnabled() const
{
	return SelectedFixCount() > 0;
}

#endif // WITH_EDITOR
