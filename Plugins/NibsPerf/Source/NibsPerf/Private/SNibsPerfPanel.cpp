#include "SNibsPerfPanel.h"

#include "NibsPerfSubsystem.h"

#include "Styling/CoreStyle.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	const FLinearColor ColorPass(0.10f, 0.85f, 0.35f, 1.f);
	const FLinearColor ColorWarn(1.00f, 0.75f, 0.10f, 1.f);
	const FLinearColor ColorFail(1.00f, 0.20f, 0.20f, 1.f);
	const FLinearColor ColorNA(0.45f, 0.45f, 0.45f, 1.f);
}

FLinearColor SNibsPerfPanel::ColorOf(ENibsPerfVerdict Verdict)
{
	switch (Verdict)
	{
	case ENibsPerfVerdict::Pass: return ColorPass;
	case ENibsPerfVerdict::Warn: return ColorWarn;
	case ENibsPerfVerdict::Fail: return ColorFail;
	case ENibsPerfVerdict::Veto: return ColorFail;
	default: return ColorNA;
	}
}

const TCHAR* SNibsPerfPanel::PageName(ENibsPerfPage InPage)
{
	switch (InPage)
	{
	case ENibsPerfPage::Overview: return TEXT("OVERVIEW");
	case ENibsPerfPage::Geometry: return TEXT("GEOMETRY");
	case ENibsPerfPage::Memory: return TEXT("MEMORY");
	default: return TEXT("OVERVIEW");
	}
}

const TCHAR* SNibsPerfPanel::VerdictName(ENibsPerfVerdict InVerdict)
{
	switch (InVerdict)
	{
	case ENibsPerfVerdict::Pass: return TEXT("PASS");
	case ENibsPerfVerdict::Warn: return TEXT("WARN");
	case ENibsPerfVerdict::Fail: return TEXT("FAIL");
	case ENibsPerfVerdict::Veto: return TEXT("VETO");
	default: return TEXT("PASS");
	}
}

void SNibsPerfPanel::Construct(const FArguments& InArgs)
{
	Subsystem = InArgs._Subsystem;

	const FSlateFontInfo TitleFont = FCoreStyle::GetDefaultFontStyle("Bold", 30);
	const FSlateFontInfo BodyFont = FCoreStyle::GetDefaultFontStyle("Mono", 24);
	const FSlateFontInfo FootFont = FCoreStyle::GetDefaultFontStyle("Regular", 15);

	TSharedPtr<SVerticalBox> Root;

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
		.BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.86f))
		.Padding(FMargin(18.f))
		[
			SAssignNew(Root, SVerticalBox)
		]
	];

	Root->AddSlot()
		.AutoHeight()
		.Padding(FMargin(0, 0, 0, 6))
		[
			SAssignNew(TitleText, STextBlock)
			.Font(TitleFont)
			.ColorAndOpacity(FSlateColor(FLinearColor::White))
			.Text(FText::FromString(TEXT("NibsPerf")))
		];

	Root->AddSlot()
		.AutoHeight()
		.Padding(FMargin(0, 0, 0, 8))
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.25f))
			.Padding(FMargin(0))
			[
				SNew(SBox).HeightOverride(1.f)
			]
		];

	Rows.SetNum(10);
	for (int32 Index = 0; Index < Rows.Num(); ++Index)
	{
		FRowWidgets& Row = Rows[Index];
		Root->AddSlot()
			.AutoHeight()
			.Padding(FMargin(0, 2))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					SAssignNew(Row.Dot, SBorder)
					.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.BorderBackgroundColor(FSlateColor(ColorNA))
					.Padding(FMargin(0))
					[
						SNew(SBox).WidthOverride(16.f).HeightOverride(16.f)
					]
				]
				+ SHorizontalBox::Slot()
				.FillWidth(1.f)
				.Padding(FMargin(12.f, 0, 0, 0))
				.VAlign(VAlign_Center)
				[
					SAssignNew(Row.Label, STextBlock)
					.Font(BodyFont)
					.ColorAndOpacity(FSlateColor(FLinearColor(0.85f, 0.85f, 0.85f)))
				]
				+ SHorizontalBox::Slot()
				.FillWidth(1.2f)
				.VAlign(VAlign_Center)
				[
					SAssignNew(Row.Value, STextBlock)
					.Font(BodyFont)
					.ColorAndOpacity(FSlateColor(FLinearColor::White))
				]
			];
	}

	Root->AddSlot()
		.AutoHeight()
		.Padding(FMargin(0, 10, 0, 0))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			[
				SAssignNew(RecordButton, SButton)
				.OnClicked(FOnClicked::CreateSP(this, &SNibsPerfPanel::OnRecordClicked))
				.ContentPadding(FMargin(14.f, 6.f))
				[
					SAssignNew(RecordText, STextBlock)
					.Font(FootFont)
					.ColorAndOpacity(FSlateColor(FLinearColor::White))
				]
			]
		];

	Root->AddSlot()
		.AutoHeight()
		.Padding(FMargin(0, 10, 0, 0))
		[
			SAssignNew(FooterText, STextBlock)
			.Font(FootFont)
			.ColorAndOpacity(FSlateColor(FLinearColor(0.6f, 0.6f, 0.6f)))
		];

	Refresh();
}

void SNibsPerfPanel::SetRow(int32 Index, const FString& InLabel, const FString& InValue, ENibsPerfVerdict Verdict, bool bShow)
{
	if (!Rows.IsValidIndex(Index))
	{
		return;
	}
	FRowWidgets& Row = Rows[Index];
	const EVisibility Vis = bShow ? EVisibility::Visible : EVisibility::Collapsed;

	Row.Label->SetVisibility(Vis);
	Row.Value->SetVisibility(Vis);
	Row.Dot->SetVisibility(Vis);

	if (!bShow)
	{
		return;
	}

	const FLinearColor Color = ColorOf(Verdict);
	Row.Label->SetText(FText::FromString(InLabel));
	Row.Label->SetColorAndOpacity(FSlateColor(FLinearColor(0.85f, 0.85f, 0.85f)));
	Row.Value->SetText(FText::FromString(InValue));
	Row.Value->SetColorAndOpacity(FSlateColor(Color));
	Row.Dot->SetBorderBackgroundColor(FSlateColor(Color));
}

void SNibsPerfPanel::SetRowNA(int32 Index, const FString& InLabel)
{
	if (!Rows.IsValidIndex(Index))
	{
		return;
	}
	FRowWidgets& Row = Rows[Index];
	Row.Label->SetVisibility(EVisibility::Visible);
	Row.Value->SetVisibility(EVisibility::Visible);
	Row.Dot->SetVisibility(EVisibility::Visible);

	Row.Label->SetText(FText::FromString(InLabel));
	Row.Label->SetColorAndOpacity(FSlateColor(FLinearColor(0.7f, 0.7f, 0.7f)));
	Row.Value->SetText(FText::FromString(TEXT("n/a")));
	Row.Value->SetColorAndOpacity(FSlateColor(ColorNA));
	Row.Dot->SetBorderBackgroundColor(FSlateColor(ColorNA));
}

void SNibsPerfPanel::Refresh()
{
	if (!Subsystem.IsValid())
	{
		return;
	}

	const FNibsPerfSnapshot& S = Subsystem->GetSnapshot();
	const ENibsPerfPage Page = Subsystem->GetPage();

	TitleText->SetText(FText::FromString(FString::Printf(TEXT("NibsPerf   %s   [%s]   %s"),
		*S.LevelName, PageName(Page), VerdictName(S.Verdict))));
	TitleText->SetColorAndOpacity(FSlateColor(ColorOf(S.Verdict)));

	for (int32 Index = 0; Index < Rows.Num(); ++Index)
	{
		SetRow(Index, FString(), FString(), ENibsPerfVerdict::Pass, false);
	}

	switch (Page)
	{
	case ENibsPerfPage::Overview:
		SetRow(0, TEXT("SkyLight"), S.bSkyLight ? TEXT("OK") : TEXT("MISSING"),
			S.bSkyLight ? ENibsPerfVerdict::Pass : ENibsPerfVerdict::Veto, true);
		SetRow(1, TEXT("Config"),
			FString::Printf(TEXT("%d/%d OK"), S.ConfigChecked - S.ConfigMismatch, S.ConfigChecked),
			S.ConfigMismatch > 0 ? ENibsPerfVerdict::Veto : ENibsPerfVerdict::Pass, true);
		SetRow(2, TEXT("FPS"), FString::Printf(TEXT("%.1f"), S.Fps), S.VFps, true);
		SetRow(3, TEXT("Frame"), FString::Printf(TEXT("%.1f ms"), S.FrameMs), ENibsPerfVerdict::Pass, true);
		SetRow(4, TEXT("P50"), FString::Printf(TEXT("%.2f ms"), S.P50), S.VP50, true);
		SetRow(5, TEXT("P95"), FString::Printf(TEXT("%.2f ms"), S.P95), S.VP95, true);
		SetRow(6, TEXT("P99"), FString::Printf(TEXT("%.2f ms"), S.P99), S.VP99, true);
		SetRow(7, TEXT("CPU"), FString::Printf(TEXT("%.2f ms"), S.CpuMs), S.VCpu, true);
		if (S.GpuMs > 0.f)
		{
			SetRow(8, TEXT("GPU"), FString::Printf(TEXT("%.2f ms"), S.GpuMs), S.VGpu, true);
		}
		else
		{
			SetRowNA(8, TEXT("GPU"));
		}
		SetRow(9, TEXT("Over"), FString::Printf(TEXT("%.2f %%"), S.OverBudgetPct), S.VOver, true);
		break;

	case ENibsPerfPage::Geometry:
		// Shipping 下 RHI 统计可能不可用，0 视为无数据源，避免误显示为绿
		if (S.DrawCallsTotal > 0)
		{
			SetRow(0, TEXT("DC Total"), FString::Printf(TEXT("%d"), S.DrawCallsTotal), S.VDraw, true);
		}
		else
		{
			SetRowNA(0, TEXT("DC Total"));
		}
		SetRowNA(1, TEXT("DC Base"));
		SetRowNA(2, TEXT("DC Shadow"));
		if (S.TrisSubmittedK > 0.f)
		{
			SetRow(3, TEXT("Tris"), FString::Printf(TEXT("%.0f K"), S.TrisSubmittedK), S.VTris, true);
		}
		else
		{
			SetRowNA(3, TEXT("Tris"));
		}
		SetRowNA(4, TEXT("Tris LOD0"));
		SetRowNA(5, TEXT("Visible Meshes"));
		SetRowNA(6, TEXT("Instanced Batches"));
		SetRow(7, TEXT("DC Budget"), FString::Printf(TEXT("<= %d"), Subsystem->GetThresholds().DrawCallAccept),
			ENibsPerfVerdict::Pass, true);
		SetRow(8, TEXT("Peak DC"), FString::Printf(TEXT("%d"), S.MaxDrawCalls), ENibsPerfVerdict::Pass, true);
		SetRow(9, TEXT("Peak Tris"), FString::Printf(TEXT("%.0f K"), S.MaxTrisK), ENibsPerfVerdict::Pass, true);
		break;

	case ENibsPerfPage::Memory:
		SetRow(0, TEXT("Texture"), FString::Printf(TEXT("%.1f MB"), S.TextureMB), S.VTexture, true);
		SetRow(1, TEXT("Tex Count"), FString::Printf(TEXT("%d"), S.TextureCount), ENibsPerfVerdict::Pass, true);
		SetRowNA(2, TEXT("Top5 Texture"));
		SetRow(3, TEXT("GC / Phys"), FString::Printf(TEXT("%.0f MB"), S.GCMB), ENibsPerfVerdict::Pass, true);
		SetRowNA(4, TEXT("VT Resident"));
		SetRowNA(5, TEXT("VT Over"));
		SetRowNA(6, TEXT("Thermal"));
		SetRowNA(7, TEXT("Battery"));
		SetRow(8, TEXT("Peak Texture"), FString::Printf(TEXT("%.1f MB"), S.MaxTextureMB), ENibsPerfVerdict::Pass, true);
		SetRow(9, TEXT("Texture Budget"), FString::Printf(TEXT("<= %.0f MB"), Subsystem->GetThresholds().TextureMBAccept),
			ENibsPerfVerdict::Pass, false);
		break;
	}

	FooterText->SetText(FText::FromString(FString::Printf(
		TEXT("Accept preset   Build %s   |   X (left) toggle   |   Stick L/R pages   |   1/2/3 pages"),
		*S.BuildVersion)));

	if (RecordText.IsValid())
	{
		RecordText->SetText(GetRecordButtonText());
		RecordText->SetColorAndOpacity(FSlateColor(Subsystem->IsRecording() ? ColorFail : FLinearColor::White));
	}
}

FText SNibsPerfPanel::GetRecordButtonText() const
{
	if (!Subsystem.IsValid() || !Subsystem->IsRecording())
	{
		return FText::FromString(TEXT("\u25CF  START REC"));
	}

	const int32 Secs = FMath::FloorToInt(Subsystem->GetRecordedSeconds());
	return FText::FromString(FString::Printf(TEXT("\u25A0  STOP REC   %02d:%02d"), Secs / 60, Secs % 60));
}

FReply SNibsPerfPanel::OnRecordClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->ToggleRecording();
	}
	return FReply::Handled();
}

void SNibsPerfPanel::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);

	RefreshAccum += InDeltaTime;
	if (RefreshAccum >= 0.5f)
	{
		RefreshAccum = 0.f;
		Refresh();
	}
}