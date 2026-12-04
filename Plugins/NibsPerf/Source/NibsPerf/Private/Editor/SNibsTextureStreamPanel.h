#pragma once

#include "CoreMinimal.h"
#include "Editor/NibsTextureStreamTypes.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Views/SListView.h"

#if WITH_EDITOR

class SHeaderRow;

/**
 * 「NIBS 纹理流送」可勾选列表面板。
 * 检测结果只包含 APPLY / FIX_MIP / FIX_POW2，勾选行才会写入资产。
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

	enum class EScanMode : uint8 { Level, Selection, Project };
	void RunScan(EScanMode Mode);
	int32 CheckedCount() const;

	FText GetStatsText() const;
	FText GetStatusText() const;
	FText GetApplyButtonText() const;
	bool IsApplyEnabled() const;

	TArray<TSharedPtr<FNibsTextureRow>> Rows;
	TSharedPtr<SListView<TSharedPtr<FNibsTextureRow>>> RowListView;
	FString StatusMessage;
	int32 LastScanned = 0;

	/** 流送池上限输入框（MB，仅当前会话生效） */
	TSharedPtr<class SEditableTextBox> PoolSizeBox;
	FString DefaultPoolText;
};

#endif // WITH_EDITOR