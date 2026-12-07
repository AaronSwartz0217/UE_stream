#include "Editor/SNibsTextureStreamPanel.h"

#if WITH_EDITOR

#include "Editor/NibsTextureStreamScanner.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "NibsPerfLog.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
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
	FSlateColor PlanColor(const FString& Plan)
	{
		if (Plan.Contains(TEXT("STREAM")))
		{
			return FSlateColor(FLinearColor(0.32f, 0.76f, 0.42f));
		}
		if (Plan.Contains(TEXT("COMP")))
		{
			return FSlateColor(FLinearColor(0.62f, 0.56f, 0.95f));
		}
		return FSlateColor(FLinearColor(0.95f, 0.70f, 0.24f));
	}
}

/** 表格行：勾选框 + 7 列只读信息。 */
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
							Item->bChecked = (NewState == ECheckBoxState::Checked);
						}
					})
				];
		}

		if (ColumnName == TEXT("Path"))
		{
			const FString Tooltip = FString::Printf(
				TEXT("%s\n来源：%s\nLOD 组：%s\nMipGen：%s\n压缩：%s\n原始 mip0：%.2f MB"),
				*Item->AssetPath, *Item->Source, *Item->LodGroup, *Item->MipGen, *Item->Compression, Item->RawMegaBytes());
			return MakeCell(Item->AssetPath, Tooltip, FSlateColor::UseForeground());
		}

		if (ColumnName == TEXT("Kind"))
		{
			return MakeCell(Item->Kind, FString::Printf(TEXT("按 LOD 组与压缩设置判定：%s"), *Item->Kind), FSlateColor::UseForeground());
		}

		if (ColumnName == TEXT("Size"))
		{
			return MakeCell(Item->SizeLabel(), Item->SizeLabel(), FSlateColor::UseForeground());
		}

		if (ColumnName == TEXT("Mips"))
		{
			return MakeCell(Item->MipLabel(), FString::Printf(TEXT("%d 级 mip"), Item->NumMips), FSlateColor::UseForeground());
		}

		if (ColumnName == TEXT("Format"))
		{
			return MakeCell(Item->Format, Item->Compression, FSlateColor::UseForeground());
		}

		if (ColumnName == TEXT("Plan"))
		{
			return MakeCell(Item->Plan, Item->Reason, PlanColor(Item->Plan));
		}

		if (ColumnName == TEXT("Reason"))
		{
			return MakeCell(Item->Reason, Item->Reason, FSlateColor::UseForeground());
		}

		if (ColumnName == TEXT("Refs"))
		{
			return MakeCell(Item->RefLabel(), TEXT("引用该贴图的包数量"), FSlateColor::UseForeground());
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

	TSharedPtr<FNibsTextureRow> Item;
};

void SNibsTextureStreamPanel::Construct(const FArguments& InArgs)
{
	StatusMessage = TEXT(
		"先点「检测当前关卡」或「检测选中内容」。列表只显示可处理的贴图，勾选后才会写入。"
		"计划标签可叠加：STREAM=取消 NeverStream/法线图归组，MIP=补 mip 链，POW2=补成 2 的幂，COMP=改默认压缩（PC 走 DXT，Android 走 ASTC）。");

	if (IConsoleVariable* PoolCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Streaming.PoolSize")))
	{
		DefaultPoolText = FString::FromInt(PoolCVar->GetInt());
	}
	else
	{
		DefaultPoolText = TEXT("1000");
	}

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
		.FixedWidth(76.f)
		.DefaultLabel(FText::FromString(TEXT("类型")))

		+ SHeaderRow::Column(TEXT("Size"))
		.FixedWidth(96.f)
		.DefaultLabel(FText::FromString(TEXT("尺寸")))

		+ SHeaderRow::Column(TEXT("Mips"))
		.FixedWidth(44.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("Mip")))

		+ SHeaderRow::Column(TEXT("Format"))
		.FixedWidth(104.f)
		.DefaultLabel(FText::FromString(TEXT("格式")))

		+ SHeaderRow::Column(TEXT("Plan"))
		.FixedWidth(160.f)
		.DefaultLabel(FText::FromString(TEXT("计划")))

		+ SHeaderRow::Column(TEXT("Reason"))
		.FillWidth(3.2f)
		.DefaultLabel(FText::FromString(TEXT("原因")))

		+ SHeaderRow::Column(TEXT("Refs"))
		.FixedWidth(52.f)
		.HAlignCell(HAlign_Center)
		.DefaultLabel(FText::FromString(TEXT("引用")));
}

TSharedRef<SWidget> SNibsTextureStreamPanel::MakeToolbar()
{
	return SNew(SHorizontalBox)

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
		.Padding(0.f, 0.f, 8.f, 0.f)
		[
			SNew(SButton)
			.Text(FText::FromString(TEXT("检测选中内容")))
			.ToolTipText(FText::FromString(TEXT("扫描内容浏览器选中的贴图/材质/文件夹，或关卡中选中的物体")))
			.OnClicked(this, &SNibsTextureStreamPanel::OnScanSelectionClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(0.f, 0.f, 8.f, 0.f)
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
			.ToolTipText(FText::FromString(TEXT("清空所有勾选")))
			.OnClicked(this, &SNibsTextureStreamPanel::OnSelectNoneClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(0.f, 0.f, 8.f, 0.f)
		[
			SNew(SButton)
			.Text(FText::FromString(TEXT("只选 STREAM")))
			.ToolTipText(FText::FromString(TEXT("只勾选「仅需 STREAM」的项；这些项不会重编压缩或 mip，勾选执行不会影响外观")))
			.OnClicked(this, &SNibsTextureStreamPanel::OnSelectApplyOnlyClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(0.f, 0.f, 8.f, 0.f)
		[
			SNew(SButton)
			.Text(this, &SNibsTextureStreamPanel::GetApplyButtonText)
			.ToolTipText(FText::FromString(TEXT("只对勾选行写入纹理流送，未勾选行不动")))
			.IsEnabled(this, &SNibsTextureStreamPanel::IsApplyEnabled)
			.OnClicked(this, &SNibsTextureStreamPanel::OnApplyClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(0.f, 0.f, 8.f, 0.f)
		[
			SNew(SButton)
			.Text(FText::FromString(TEXT("回退最近一次")))
			.ToolTipText(FText::FromString(TEXT("读最近的 apply_*.jsonl，把字段还原为改前值；回退也会写 revert_*.jsonl")))
			.OnClicked(this, &SNibsTextureStreamPanel::OnRevertClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(0.f, 0.f, 0.f, 0.f)
		[
			SNew(SButton)
			.Text(FText::FromString(TEXT("打开输出目录")))
			.ToolTipText(FText::FromString(TEXT("打开 Saved/NibsTextureStream，查看 apply_*.jsonl 变更日志")))
			.OnClicked(this, &SNibsTextureStreamPanel::OnOpenOutputDirClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(12.f, 0.f, 2.f, 0.f)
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
			.ToolTipText(FText::FromString(TEXT("设置 r.Streaming.PoolSize，仅当前编辑器会话生效；建议 Quest 目标用 512")))
			.OnClicked(this, &SNibsTextureStreamPanel::OnApplyPoolClicked)
		]

		+ SHorizontalBox::Slot()
		.AutoWidth()
		[
			SNew(SButton)
			.Text(FText::FromString(TEXT("恢复默认")))
			.ToolTipText(FText::FromString(TEXT("恢复面板打开时读到的池上限")))
			.OnClicked(this, &SNibsTextureStreamPanel::OnRestorePoolClicked)
		];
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
		TEXT("检测完成：扫到 %d 张贴图，可处理 %d 项，用时 %.1f 秒。勾选后点「执行勾选」写入，未勾选项不会改动。"),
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
		if (Row.IsValid())
		{
			// 只勾「纯 STREAM」行：若该行还带 MIP/POW2/COMP，
			// ApplyChecked 会一次写入全部字段，届时就不再是「不改外观」。
			Row->bChecked = Row->Fixes.Num() == 1 && Row->HasFix(TEXT("STREAM"));
		}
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

	NibsTextureStream::ApplyChecked(Rows, Changed, Noop, Failed, ChangelogPath, AppliedPaths);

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

	StatusMessage = ChangelogPath.IsEmpty()
		? FString::Printf(TEXT("已写入 %d 项，无变化 %d，失败 %d。"), Changed, Noop, Failed)
		: FString::Printf(TEXT("已写入 %d 项，无变化 %d，失败 %d。变更日志：%s（可点「回退最近一次」）"), Changed, Noop, Failed, *ChangelogPath);

	return FReply::Handled();
}

FReply SNibsTextureStreamPanel::OnRevertClicked()
{
	int32 Restored = 0;
	int32 Skipped = 0;
	int32 Failed = 0;
	FString RevertLog;
	FString Error;

	const bool bOk = NibsTextureStream::RevertLatest(Restored, Skipped, Failed, RevertLog, Error);
	if (!bOk)
	{
		StatusMessage = FString::Printf(TEXT("回退未执行：%s"), *Error);
		return FReply::Handled();
	}

	StatusMessage = FString::Printf(
		TEXT("回退完成：还原 %d 项，已是改前值 %d，失败 %d。回退日志：%s。请重新检测刷新列表。"),
		Restored, Skipped, Failed, *RevertLog);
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

FText SNibsTextureStreamPanel::GetStatsText() const
{
	if (Rows.Num() == 0)
	{
		return FText::FromString(FString::Printf(TEXT("已扫到 %d 张贴图，当前没有可处理项"), LastScanned));
	}

	int32 StreamCount = 0;
	int32 MipCount = 0;
	int32 Pow2Count = 0;
	int32 CompCount = 0;
	for (const TSharedPtr<FNibsTextureRow>& Row : Rows)
	{
		if (!Row.IsValid())
		{
			continue;
		}
		StreamCount += Row->HasFix(TEXT("STREAM")) ? 1 : 0;
		MipCount += Row->HasFix(TEXT("MIP")) ? 1 : 0;
		Pow2Count += Row->HasFix(TEXT("POW2")) ? 1 : 0;
		CompCount += Row->HasFix(TEXT("COMP")) ? 1 : 0;
	}

	return FText::FromString(FString::Printf(
		TEXT("可处理 %d 项（STREAM %d / MIP %d / POW2 %d / COMP %d，可叠加） | 已勾选 %d"),
		Rows.Num(), StreamCount, MipCount, Pow2Count, CompCount, CheckedCount()));
}

FText SNibsTextureStreamPanel::GetStatusText() const
{
	return FText::FromString(StatusMessage);
}

FText SNibsTextureStreamPanel::GetApplyButtonText() const
{
	return FText::FromString(FString::Printf(TEXT("执行勾选（%d）"), CheckedCount()));
}

bool SNibsTextureStreamPanel::IsApplyEnabled() const
{
	return CheckedCount() > 0;
}

#endif // WITH_EDITOR