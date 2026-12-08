#pragma once

#include "CoreMinimal.h"
#include "Editor/NibsTextureStreamTypes.h"
#include "Types/SlateEnums.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Views/SListView.h"

#if WITH_EDITOR

class SHeaderRow;
template <typename OptionType> class SComboBox;

/**
 * 「NIBS 纹理流送」可勾选列表面板。
 *
 * 每行拆成 5 个修复开关：STREAM / GROUP / MIP / RESIZE / COMP。
 * 默认只打开 STREAM（NeverStream 1 -> 0，不重编贴图）；
 * 会重编贴图的修复项必须逐项人工勾选，原因列显示风险。
 */
class SNibsTextureStreamPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SNibsTextureStreamPanel) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	TSharedRef<SHeaderRow> MakeHeaderRow();
	TSharedRef<SWidget> MakeToolbar();
	TSharedRef<ITableRow> OnGenerateRow(TSharedPtr<FNibsTextureRow> Item, const TSharedRef<STableViewBase>& OwnerTable);

	FReply OnScanLevelClicked();
	FReply OnScanSelectionClicked();
	FReply OnScanProjectClicked();
	FReply OnSelectAllClicked();
	FReply OnSelectNoneClicked();
	FReply OnSelectApplyOnlyClicked();
	FReply OnApplyClicked();
	FReply OnRevertClicked();
	FReply OnOpenOutputDirClicked();
	FReply OnApplyPoolClicked();
	FReply OnRestorePoolClicked();

	/** 回退批次下拉框 */
	TSharedRef<SWidget> MakeChangelogWidget(TSharedPtr<FString> Item);
	void OnChangelogSelected(TSharedPtr<FString> Item, ESelectInfo::Type SelectInfo);
	void RefreshChangelogOptions();
	FText GetSelectedChangelogText() const;

	/** 目标设备下拉框（当前只有 Meta Quest 3 生效） */
	TSharedRef<SWidget> MakeDeviceWidget(TSharedPtr<FString> Item);
	void OnDeviceSelected(TSharedPtr<FString> Item, ESelectInfo::Type SelectInfo);
	FText GetSelectedDeviceText() const;

	enum class EScanMode : uint8 { Level, Selection, Project };
	void RunScan(EScanMode Mode);
	int32 CheckedCount() const;
	int32 SelectedFixCount() const;

	FText GetStatsText() const;
	FText GetStatusText() const;
	FText GetApplyButtonText() const;
	bool IsApplyEnabled() const;

	TArray<TSharedPtr<FNibsTextureRow>> Rows;
	TSharedPtr<SListView<TSharedPtr<FNibsTextureRow>>> RowListView;
	FString StatusMessage;
	int32 LastScanned = 0;

	TArray<TSharedPtr<FString>> ChangelogOptions;
	TSharedPtr<SComboBox<TSharedPtr<FString>>> ChangelogCombo;
	TSharedPtr<FString> SelectedChangelog;

	TArray<TSharedPtr<FString>> DeviceOptions;
	TSharedPtr<SComboBox<TSharedPtr<FString>>> DeviceCombo;
	TSharedPtr<FString> SelectedDevice;

	/** 流送池上限输入框（MB，仅当前会话生效） */
	TSharedPtr<class SEditableTextBox> PoolSizeBox;
	FString DefaultPoolText;
};

#endif // WITH_EDITOR
