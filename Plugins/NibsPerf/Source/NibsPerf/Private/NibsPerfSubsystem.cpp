#include "NibsPerfSubsystem.h"

#include "NibsPerfCsvWriter.h"
#include "NibsPerfLog.h"
#include "NibsPerfPanelActor.h"
#include "NibsPerfSampler.h"

#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"
#include "Kismet/GameplayStatics.h"

static TAutoConsoleVariable<int32> CVarNibsPerfEnable(
	TEXT("nibs.Perf.Enable"), 1,
	TEXT("NibsPerf 采集总开关，0 关闭全部采样与面板"), ECVF_Default);

static TAutoConsoleVariable<int32> CVarNibsPerfHud(
	TEXT("nibs.Perf.Hud"), 0,
	TEXT("NibsPerf 面板显隐，Shipping 下默认值由配置提供"), ECVF_Default);

static TAutoConsoleVariable<int32> CVarNibsPerfLog(
	TEXT("nibs.Perf.Log"), 1,
	TEXT("NibsPerf CSV 落盘开关"), ECVF_Default);

namespace
{
	const TCHAR* VerdictText(ENibsPerfVerdict V)
	{
		switch (V)
		{
		case ENibsPerfVerdict::Pass: return TEXT("PASS");
		case ENibsPerfVerdict::Warn: return TEXT("WARN");
		case ENibsPerfVerdict::Fail: return TEXT("FAIL");
		case ENibsPerfVerdict::Veto: return TEXT("VETO");
		default: return TEXT("UNKNOWN");
		}
	}

	FString MakeLevelKey(const UWorld* World)
	{
		FString Name = UWorld::RemovePIEPrefix(World->GetMapName());
		Name.ReplaceInline(TEXT("/"), TEXT("_"));
		Name.ReplaceInline(TEXT(":"), TEXT("_"));
		Name.ReplaceInline(TEXT(" "), TEXT("_"));
		return Name;
	}
}

bool UNibsPerfSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	return true;
}

void UNibsPerfSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	const UNibsPerfSettings& Settings = UNibsPerfSettings::Get();

	Sampler = new FNibsPerfSampler();
	Csv = new FNibsPerfCsvWriter();

	// bEnableOnStartup 只决定启动默认值，运行中仍可用 nibs.Perf.Enable 临时开启
	CVarNibsPerfEnable.AsVariable()->Set(Settings.bEnableOnStartup ? 1 : 0, ECVF_SetByCode);

	bHudVisible = Settings.bHudVisibleOnStartup;
	CVarNibsPerfHud.AsVariable()->Set(bHudVisible ? 1 : 0, ECVF_SetByCode);

	// 供日志分析使用：执行 nibs.Perf.Dump 会把当前快照整段打进日志
	DumpCommand = IConsoleManager::Get().RegisterConsoleCommand(
		TEXT("nibs.Perf.Dump"),
		TEXT("Dump the current NibsPerf snapshot into the log"),
		FConsoleCommandDelegate::CreateLambda([this]() { LogSnapshot(); }),
		ECVF_Default);

	UE_LOG(LogNibsPerf, Log, TEXT("UNibsPerfSubsystem initialized (hud=%d, log=%d)"),
		bHudVisible ? 1 : 0, Settings.bLogOnStartup ? 1 : 0);
}

void UNibsPerfSubsystem::Deinitialize()
{
	if (DumpCommand)
	{
		IConsoleManager::Get().UnregisterConsoleObject(DumpCommand);
		DumpCommand = nullptr;
	}

	if (Csv)
	{
		if (Csv->IsActive() && Sampler)
		{
			Csv->End(Sampler->GetSnapshot());
			LogSummaryLine();
		}
		delete Csv;
		Csv = nullptr;
	}

	if (PanelActor)
	{
		PanelActor->Destroy();
		PanelActor = nullptr;
	}

	delete Sampler;
	Sampler = nullptr;

	Super::Deinitialize();
}

UNibsPerfSubsystem* UNibsPerfSubsystem::Get(const UObject* WorldContextObject)
{
	if (const UGameInstance* GameInstance = UGameplayStatics::GetGameInstance(WorldContextObject))
	{
		return GameInstance->GetSubsystem<UNibsPerfSubsystem>();
	}
	return nullptr;
}

UWorld* UNibsPerfSubsystem::GetTickableGameObjectWorld() const
{
	return GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr;
}

TStatId UNibsPerfSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UNibsPerfSubsystem, STATGROUP_Tickables);
}

bool UNibsPerfSubsystem::IsTickable() const
{
	if (IsTemplate() || !Sampler)
	{
		return false;
	}
	const UWorld* World = GetTickableGameObjectWorld();
	return World && World->IsGameWorld();
}

void UNibsPerfSubsystem::Tick(float DeltaTime)
{
	if (!Sampler)
	{
		return;
	}

	if (CVarNibsPerfEnable.GetValueOnGameThread() == 0)
	{
		if (bHudVisible)
		{
			SetHudVisible(false);
		}
		return;
	}

	UWorld* World = GetTickableGameObjectWorld();
	if (!World)
	{
		return;
	}

	const UNibsPerfSettings& Settings = UNibsPerfSettings::Get();

	// 全程记录模式：首次进入游戏世界就开记录
	if (!Settings.bRecordOnlyWhenHudVisible && !bRecording)
	{
		StartRecording();
	}

	const bool bWantedHud = CVarNibsPerfHud.GetValueOnGameThread() != 0;
	if (bWantedHud != bHudVisible)
	{
		SetHudVisible(bWantedHud);
	}

	// 按键始终解析：面板隐藏时也要能靠手柄唤出
	if (APlayerController* PC = World->GetFirstPlayerController())
	{
		if (UNibsPerfSettings::Get().bEnableLongPressToggle)
		{
			UpdateToggleInput(PC, DeltaTime);
		}
		UpdatePageInput(PC);
		UpdateRecordInput(PC);
	}

	const bool bShouldSample = bHudVisible || bRecording || !Settings.bRecordOnlyWhenHudVisible;

	if (bHudVisible)
	{
		EnsurePanelActor();
	}

	// 未唤起且未在记录时，不采样、不写 CSV
	if (!bShouldSample)
	{
		return;
	}

	// 关卡切换：先用旧会话的最后一帧快照收尾，再让采集器重置，避免 summary 被清零
	const FString WorldLevelKey = MakeLevelKey(World);
	if (Csv && Csv->IsActive() && !ActiveCsvLevel.IsEmpty() && WorldLevelKey != ActiveCsvLevel)
	{
		Csv->End(Sampler->GetSnapshot());
		LogSummaryLine();
		ActiveCsvLevel.Reset();
	}

	Sampler->Tick(World, DeltaTime);

	if (bRecording)
	{
		UpdateCsv(DeltaTime);
	}
}

void UNibsPerfSubsystem::EnsurePanelActor()
{
	if (bHudVisible && !PanelActor)
	{
		UWorld* World = GetTickableGameObjectWorld();
		if (World && World->IsGameWorld())
		{
			if (ANibsPerfPanelActor* Actor = World->SpawnActor<ANibsPerfPanelActor>())
			{
				Actor->InitializePanel(this);
				PanelActor = Actor;
				UE_LOG(LogNibsPerf, Log, TEXT("Perf panel spawned"));
			}
		}
	}
	else if (!bHudVisible && PanelActor)
	{
		PanelActor->Destroy();
		PanelActor = nullptr;
		UE_LOG(LogNibsPerf, Log, TEXT("Perf panel destroyed"));
	}
}

void UNibsPerfSubsystem::UpdateToggleInput(APlayerController* PC, float DeltaTime)
{
	const UNibsPerfSettings& Settings = UNibsPerfSettings::Get();

	bool bAnyDown = false;
	for (const FString& KeyName : Settings.ToggleInputKeys)
	{
		const FKey Key(*KeyName);
		if (Key.IsValid() && PC->IsInputKeyDown(Key))
		{
			bAnyDown = true;
			break;
		}
	}

	if (!bAnyDown)
	{
		bToggleKeyWasDown = false;
		LongPressHeld = 0.f;
		return;
	}

	if (!Settings.bLongPressToggle)
	{
		// 短按：只在按下的那一帧切换，避免连发
		if (!bToggleKeyWasDown)
		{
			bToggleKeyWasDown = true;
			ToggleHud();
			UE_LOG(LogNibsPerf, Log, TEXT("HUD toggled by key -> %d"), bHudVisible ? 1 : 0);
		}
		return;
	}

	bToggleKeyWasDown = true;
	LongPressHeld += DeltaTime;
	if (LongPressHeld >= Settings.LongPressSeconds)
	{
		LongPressHeld = 0.f;
		ToggleHud();
		UE_LOG(LogNibsPerf, Log, TEXT("HUD toggled by long press -> %d"), bHudVisible ? 1 : 0);
	}
}

void UNibsPerfSubsystem::UpdatePageInput(APlayerController* PC)
{
	if (PC->WasInputKeyJustPressed(EKeys::One))
	{
		SetPage(ENibsPerfPage::Overview);
	}
	else if (PC->WasInputKeyJustPressed(EKeys::Two))
	{
		SetPage(ENibsPerfPage::Geometry);
	}
	else if (PC->WasInputKeyJustPressed(EKeys::Three))
	{
		SetPage(ENibsPerfPage::Memory);
	}

	const float AxisX = PC->GetInputAnalogKeyState(EKeys::OculusTouch_Left_Thumbstick_X);
	if (AxisX > 0.7f && !bStickActive)
	{
		CyclePage(1);
		bStickActive = true;
	}
	else if (AxisX < -0.7f && !bStickActive)
	{
		CyclePage(-1);
		bStickActive = true;
	}
	else if (FMath::Abs(AxisX) < 0.3f)
	{
		bStickActive = false;
	}
}

void UNibsPerfSubsystem::UpdateCsv(float DeltaTime)
{
	if (!Csv || !Sampler)
	{
		return;
	}

	const FNibsPerfSnapshot& Snapshot = Sampler->GetSnapshot();
	const bool bLogEnabled = CVarNibsPerfLog.GetValueOnGameThread() != 0;

	if (Snapshot.LevelName != ActiveCsvLevel)
	{
		if (Csv->IsActive())
		{
			Csv->End(Snapshot);
		}
		ActiveCsvLevel = Snapshot.LevelName;
		if (bLogEnabled)
		{
			Csv->Begin(Snapshot);
		}
	}
	else if (bLogEnabled && !Csv->IsActive() && Snapshot.FrameCount > 0)
	{
		Csv->Begin(Snapshot);
	}

	CsvAccum += DeltaTime;
	if (CsvAccum < 1.f)
	{
		return;
	}
	CsvAccum = 0.f;

	if (Csv->IsActive())
	{
		Csv->AddFrameRow(Snapshot);
	}

	for (const FNibsPerfEvent& Event : Sampler->ConsumeEvents())
	{
		// 同步打日志，便于 adb logcat -s LogNibsPerf 直接抓事件
		UE_LOG(LogNibsPerf, Warning, TEXT("EVENT %s metric=%s value=%s threshold=%s severity=%s %s"),
			*Event.Type, *Event.Metric, *Event.Value, *Event.Threshold, *Event.Severity, *Event.Note);

		if (Csv->IsActive())
		{
			Csv->AddEvent(Event);
		}
	}
}

void UNibsPerfSubsystem::SetHudVisible(bool bVisible)
{
	if (bHudVisible == bVisible)
	{
		return;
	}
	bHudVisible = bVisible;
	CVarNibsPerfHud.AsVariable()->Set(bVisible ? 1 : 0, ECVF_SetByCode);

	// 唤起即开一段新会话，收起即收尾写 summary（bRecordOnlyWhenHudVisible 下即"按需记录"）
	if (bVisible)
	{
		StartRecording();
	}
	else
	{
		StopRecording();
	}

	EnsurePanelActor();
}

void UNibsPerfSubsystem::StartRecording()
{
	if (bRecording)
	{
		return;
	}

	bRecording = true;
	CsvAccum = 0.f;
	ActiveCsvLevel.Reset();

	if (Sampler)
	{
		if (UWorld* World = GetTickableGameObjectWorld())
		{
			if (World->IsGameWorld())
			{
				Sampler->Reset(World);
			}
		}
	}

	UE_LOG(LogNibsPerf, Log, TEXT("Recording started"));
}

void UNibsPerfSubsystem::StopRecording()
{
	if (!bRecording)
	{
		return;
	}

	bRecording = false;

	if (Csv && Csv->IsActive() && Sampler)
	{
		Csv->End(Sampler->GetSnapshot());
		LogSummaryLine();
	}
	ActiveCsvLevel.Reset();

	UE_LOG(LogNibsPerf, Log, TEXT("Recording stopped"));
}

void UNibsPerfSubsystem::LogSummaryLine()
{
	if (!Sampler)
	{
		return;
	}

	const FNibsPerfSnapshot& S = Sampler->GetSnapshot();

	// adb pull 不通时的兜底：结论压成一行，logcat 可直接捞
	UE_LOG(LogNibsPerf, Log,
		TEXT("SUMMARY_ONE_LINE level=%s verdict=%s fps=%.1f p95=%.2f dc=%d tris_k=%.1f tex_mb=%.1f over=%.2f skylight=%d cfg_mismatch=%d frames=%d dur_s=%.1f veto=%s"),
		*S.LevelName, VerdictText(S.Verdict), S.Fps, S.P95, S.DrawCallsTotal, S.TrisSubmittedK,
		S.TextureMB, S.OverBudgetPct, S.bSkyLight ? 1 : 0, S.ConfigMismatch, S.FrameCount, S.DurationSec,
		*S.VetoReason);
}

void UNibsPerfSubsystem::ToggleRecording()
{
	if (bRecording)
	{
		StopRecording();
	}
	else
	{
		StartRecording();
		// 记录按钮在手上面板可见时也保证面板在
		if (!bHudVisible)
		{
			SetHudVisible(true);
		}
	}
}

float UNibsPerfSubsystem::GetRecordedSeconds() const
{
	return (bRecording && Sampler) ? Sampler->GetSnapshot().DurationSec : 0.f;
}

void UNibsPerfSubsystem::UpdateRecordInput(APlayerController* PC)
{
	for (const FString& KeyName : UNibsPerfSettings::Get().RecordInputKeys)
	{
		const FKey Key(*KeyName);
		if (Key.IsValid() && PC->WasInputKeyJustPressed(Key))
		{
			ToggleRecording();
			UE_LOG(LogNibsPerf, Log, TEXT("Recording toggled by key %s -> %d"), *KeyName, bRecording ? 1 : 0);
			break;
		}
	}
}

void UNibsPerfSubsystem::ToggleHud()
{
	SetHudVisible(!bHudVisible);
}

void UNibsPerfSubsystem::CyclePage(int32 Delta)
{
	const int32 Count = static_cast<int32>(ENibsPerfPage::Memory) + 1;
	int32 Next = (static_cast<int32>(Page) + Delta) % Count;
	if (Next < 0)
	{
		Next += Count;
	}
	Page = static_cast<ENibsPerfPage>(Next);
}

void UNibsPerfSubsystem::SetPage(ENibsPerfPage InPage)
{
	Page = InPage;
}

const FNibsPerfSnapshot& UNibsPerfSubsystem::GetSnapshot() const
{
	static const FNibsPerfSnapshot Empty;
	return Sampler ? Sampler->GetSnapshot() : Empty;
}

const FNibsPerfThresholds& UNibsPerfSubsystem::GetThresholds() const
{
	static const FNibsPerfThresholds Default;
	return Sampler ? Sampler->GetThresholds() : Default;
}

FString UNibsPerfSubsystem::GetLogDirectory() const
{
	return Csv ? Csv->GetDirectory() : FString();
}

void UNibsPerfSubsystem::LogSnapshot() const
{
	if (!Sampler)
	{
		UE_LOG(LogNibsPerf, Warning, TEXT("SNAPSHOT unavailable: sampler not initialized"));
		return;
	}

	const FNibsPerfSnapshot& S = Sampler->GetSnapshot();
	const FNibsPerfThresholds& T = Sampler->GetThresholds();

	UE_LOG(LogNibsPerf, Warning, TEXT("SNAPSHOT level=%s build=%s device=%s session=%s frames=%d dur=%.1fs"),
		*S.LevelName, *S.BuildVersion, *S.DeviceName, *S.SessionId, S.FrameCount, S.DurationSec);
	UE_LOG(LogNibsPerf, Warning,
		TEXT("SNAPSHOT fps=%.1f frame=%.2f p50=%.2f p95=%.2f p99=%.2f cpu=%.2f gpu=%.2f over=%.2f%% target=%.0f p50<=%.1f p95<=%.1f p99<=%.1f"),
		S.Fps, S.FrameMs, S.P50, S.P95, S.P99, S.CpuMs, S.GpuMs, S.OverBudgetPct,
		T.TargetFps, T.P50Accept, T.P95Accept, T.P99Accept);
	UE_LOG(LogNibsPerf, Warning,
		TEXT("SNAPSHOT dc=%d tris=%.1fK texture=%.1fMB texcount=%d gc=%.0fMB skylight=%d config=%d/%d verdict=%s veto=%s"),
		S.DrawCallsTotal, S.TrisSubmittedK, S.TextureMB, S.TextureCount, S.GCMB,
		S.bSkyLight ? 1 : 0, S.ConfigChecked - S.ConfigMismatch, S.ConfigChecked,
		VerdictText(S.Verdict), *S.VetoReason);

	for (const FString& Issue : S.ConfigIssues)
	{
		UE_LOG(LogNibsPerf, Warning, TEXT("SNAPSHOT config_issue: %s"), *Issue);
	}

	UE_LOG(LogNibsPerf, Warning, TEXT("SNAPSHOT logdir=%s"), *GetLogDirectory());
}