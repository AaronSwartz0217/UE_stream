#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "NibsPerfSubsystem.h"
#include "NibsPerfTypes.h"

class STextBlock;
class SBorder;
class SButton;

/**
 * 世界空间 VR 面板：三页（Overview / Geometry / Memory），
 * 标签统一用英文，避免设备端缺中文字形。
 */
class SNibsPerfPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SNibsPerfPanel) {}
		SLATE_ARGUMENT(TWeakObjectPtr<UNibsPerfSubsystem>, Subsystem)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

private:
	struct FRowWidgets
	{
		TSharedPtr<STextBlock> Label;
		TSharedPtr<STextBlock> Value;
		TSharedPtr<SBorder> Dot;
	};

	void Refresh();
	FReply OnRecordClicked();
	FText GetRecordButtonText() const;
	void SetRow(int32 Index, const FString& InLabel, const FString& InValue, ENibsPerfVerdict Verdict, bool bShow);
	void SetRowNA(int32 Index, const FString& InLabel);
	static FLinearColor ColorOf(ENibsPerfVerdict Verdict);
	static const TCHAR* PageName(ENibsPerfPage InPage);
	static const TCHAR* VerdictName(ENibsPerfVerdict InVerdict);

	TWeakObjectPtr<UNibsPerfSubsystem> Subsystem;
	TArray<FRowWidgets> Rows;
	TSharedPtr<STextBlock> TitleText;
	TSharedPtr<STextBlock> FooterText;
	TSharedPtr<SButton> RecordButton;
	TSharedPtr<STextBlock> RecordText;
	float RefreshAccum = 0.f;
};