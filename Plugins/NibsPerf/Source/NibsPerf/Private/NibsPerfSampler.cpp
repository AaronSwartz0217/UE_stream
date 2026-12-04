#include "NibsPerfSampler.h"

#include "NibsPerfLog.h"
#include "NibsPerfTypes.h"

#include "Engine/World.h"
#include "Engine/Texture.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/SkyLight.h"
#include "EngineUtils.h"
#include "Components/SkyLightComponent.h"
#include "TextureResource.h"

#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformMemory.h"
#include "Misc/App.h"
#include "UObject/UObjectIterator.h"

#include "RHI.h"
#include "DynamicRHI.h"
#include "RHIStats.h"

namespace
{
	float PercentileOf(TArray<float>& Values, float P)
	{
		if (Values.Num() == 0)
		{
			return 0.f;
		}
		Values.Sort();
		const int32 Idx = FMath::Clamp(FMath::CeilToInt(P * Values.Num()) - 1, 0, Values.Num() - 1);
		return Values[Idx];
	}

	FString SanitizeLevelName(const FString& In)
	{
		FString Out = In;
		Out.ReplaceInline(TEXT("/"), TEXT("_"));
		Out.ReplaceInline(TEXT(":"), TEXT("_"));
		Out.ReplaceInline(TEXT(" "), TEXT("_"));
		return Out;
	}

	const TCHAR* VerdictToString(ENibsPerfVerdict V)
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

	ENibsPerfVerdict LowIsGood(float Value, float Accept, float Warn)
	{
		if (Value <= Accept) return ENibsPerfVerdict::Pass;
		if (Value <= Warn) return ENibsPerfVerdict::Warn;
		return ENibsPerfVerdict::Fail;
	}
}

void FNibsPerfSampler::Reset(UWorld* World)
{
	Snapshot = FNibsPerfSnapshot();
	Snapshot.SessionId = FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(24);
	Snapshot.StartUtc = FDateTime::UtcNow();
	Snapshot.BuildVersion = FApp::GetBuildVersion();

#if PLATFORM_ANDROID
	Snapshot.DeviceName = FPlatformMisc::GetDeviceModel();
#else
	Snapshot.DeviceName = FPlatformMisc::GetCPUBrand();
#endif

	if (World)
	{
		Snapshot.LevelName = SanitizeLevelName(UWorld::RemovePIEPrefix(World->GetMapName()));
	}
	if (Snapshot.LevelName.IsEmpty())
	{
		Snapshot.LevelName = TEXT("Unknown");
	}

	FrameWindow.Reset();
	WindowCursor = 0;
	TimeSinceSlow = 0.f;
	TimeSinceConfig = 0.f;
	FrameCount = 0;

	ScanCursor = 0;
	ScanCount = 0;
	ScanBytes = 0;
	ScanSeen.Reset();

	PendingEvents.Reset();
	LastVerdicts.Reset();
	LastConfigSignature.Reset();
	bSessionActive = true;

	RebuildThresholds();

	UE_LOG(LogNibsPerf, Log, TEXT("Session start: level=%s build=%s device=%s session=%s"),
		*Snapshot.LevelName, *Snapshot.BuildVersion, *Snapshot.DeviceName, *Snapshot.SessionId);
}

void FNibsPerfSampler::RebuildThresholds()
{
	Thresholds = FNibsPerfThresholds();
	const float Target = UNibsPerfSettings::Get().TargetFrameRate;
	if (Target > 0.f)
	{
		Thresholds.TargetFps = Target;
	}
	// 文档备注：72 Hz 方案只改 fps / P50 / P95 三项
	if (Thresholds.TargetFps <= 72.5f)
	{
		Thresholds.P50Accept = 13.0f;
		Thresholds.P50Warn = 13.9f;
		Thresholds.P95Accept = 13.9f;
		Thresholds.P95Warn = 13.9f;
	}
}

void FNibsPerfSampler::Tick(UWorld* World, float DeltaTime)
{
	if (!World || DeltaTime <= 0.f)
	{
		return;
	}

	const FString CurrentLevel = SanitizeLevelName(UWorld::RemovePIEPrefix(World->GetMapName()));
	if (!bSessionActive || CurrentLevel != Snapshot.LevelName)
	{
		Reset(World);
	}

	PushFrame(DeltaTime);
	ScanTextures();

	TimeSinceSlow += DeltaTime;
	TimeSinceConfig += DeltaTime;

	if (TimeSinceSlow >= 0.5f)
	{
		TimeSinceSlow = 0.f;
		SampleSlow(World);
	}
}

void FNibsPerfSampler::PushFrame(float DeltaTime)
{
	const float FrameMs = DeltaTime * 1000.f;
	if (FrameWindow.Num() < WindowSize)
	{
		FrameWindow.Add(FrameMs);
	}
	else
	{
		FrameWindow[WindowCursor] = FrameMs;
		WindowCursor = (WindowCursor + 1) % WindowSize;
	}

	++FrameCount;
	Snapshot.FrameCount = FrameCount;
	Snapshot.DurationSec += DeltaTime;
	Snapshot.FrameMs = FrameMs;
}

void FNibsPerfSampler::SampleSlow(UWorld* World)
{
	if (FrameWindow.Num() == 0)
	{
		return;
	}

	float SumMs = 0.f;
	const float BudgetMs = 1000.f / FMath::Max(1.f, Thresholds.TargetFps);
	int32 OverCount = 0;
	for (const float Ms : FrameWindow)
	{
		SumMs += Ms;
		if (Ms > BudgetMs)
		{
			++OverCount;
		}
	}

	const float AvgMs = SumMs / FrameWindow.Num();
	Snapshot.CpuMs = AvgMs;
	Snapshot.Fps = (AvgMs > 0.f) ? (1000.f / AvgMs) : 0.f;
	Snapshot.OverBudgetPct = 100.f * OverCount / FrameWindow.Num();

	TArray<float> Scratch = FrameWindow;
	Snapshot.P50 = PercentileOf(Scratch, 0.50f);
	Scratch = FrameWindow;
	Snapshot.P95 = PercentileOf(Scratch, 0.95f);
	Scratch = FrameWindow;
	Snapshot.P99 = PercentileOf(Scratch, 0.99f);

	// GPU：Vulkan 上由 Swappy tracer / timestamp query 写入 GGPUFrameTime，取不到时为 0
	Snapshot.GpuMs = GDynamicRHI ? FPlatformTime::ToMilliseconds64(GDynamicRHI->RHIGetGPUFrameCycles(0)) : 0.f;

	Snapshot.DrawCallsTotal = GNumDrawCallsRHI[0];
	Snapshot.TrisSubmittedK = GNumPrimitivesDrawnRHI[0] / 3.f / 1000.f;
	Snapshot.GCMB = FPlatformMemory::GetStats().UsedPhysical / (1024.f * 1024.f);

	Snapshot.MaxDrawCalls = FMath::Max(Snapshot.MaxDrawCalls, Snapshot.DrawCallsTotal);
	Snapshot.MaxTrisK = FMath::Max(Snapshot.MaxTrisK, Snapshot.TrisSubmittedK);
	Snapshot.MaxTextureMB = FMath::Max(Snapshot.MaxTextureMB, Snapshot.TextureMB);

	CheckSkyLight(World);

	if (TimeSinceConfig >= 2.f)
	{
		TimeSinceConfig = 0.f;
		CheckConfig();
	}

	Evaluate();
}

void FNibsPerfSampler::ScanTextures()
{
	if (!IsInGameThread())
	{
		return;
	}

	int32 Index = 0;
	int32 Processed = 0;
	for (TObjectIterator<UTexture> It; It; ++It, ++Index)
	{
		if (Index < ScanCursor)
		{
			continue;
		}

		UTexture* Tex = *It;
		if (Tex && !Tex->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject)
			&& !Tex->IsA(UTextureRenderTarget2D::StaticClass()))
		{
			if (FTextureResource* Resource = Tex->GetResource())
			{
				if (!ScanSeen.Contains(Resource))
				{
					ScanSeen.Add(Resource);
					ScanBytes += static_cast<int64>(Tex->GetResourceSizeBytes(EResourceSizeMode::EstimatedTotal));
					++ScanCount;
				}
			}
		}

		if (++Processed >= TextureScanPerTick)
		{
			ScanCursor = Index + 1;
			return;
		}
	}

	// 一轮遍历结束：发布结果并重置游标
	if (ScanCount > 0)
	{
		Snapshot.TextureMB = static_cast<float>(ScanBytes) / (1024.f * 1024.f);
		Snapshot.TextureCount = ScanCount;
	}
	ScanCursor = 0;
	ScanCount = 0;
	ScanBytes = 0;
	ScanSeen.Reset();
}

void FNibsPerfSampler::CheckSkyLight(UWorld* World)
{
	bool bFound = false;
	for (TActorIterator<ASkyLight> It(World); It; ++It)
	{
		const ASkyLight* Sky = *It;
		if (Sky && Sky->GetLightComponent() && Sky->GetLightComponent()->IsVisible())
		{
			bFound = true;
			break;
		}
	}
	Snapshot.bSkyLight = bFound;
}

void FNibsPerfSampler::CheckConfig()
{
	Snapshot.ConfigIssues.Reset();
	Snapshot.ConfigMismatch = 0;
	Snapshot.ConfigChecked = 0;

	IConsoleManager& ConsoleManager = IConsoleManager::Get();
	for (const FString& Item : UNibsPerfSettings::Get().ConfigCheckItems)
	{
		FString Name;
		FString Expected;
		if (!Item.Split(TEXT("="), &Name, &Expected))
		{
			continue;
		}
		Name.TrimStartAndEndInline();
		Expected.TrimStartAndEndInline();
		if (Name.IsEmpty())
		{
			continue;
		}

		++Snapshot.ConfigChecked;
		IConsoleVariable* CVar = ConsoleManager.FindConsoleVariable(*Name);
		if (!CVar)
		{
			++Snapshot.ConfigMismatch;
			Snapshot.ConfigIssues.Add(FString::Printf(TEXT("%s missing"), *Name));
			continue;
		}

		const FString Actual = CVar->GetString();
		if (!Actual.Equals(Expected, ESearchCase::IgnoreCase))
		{
			++Snapshot.ConfigMismatch;
			Snapshot.ConfigIssues.Add(FString::Printf(TEXT("%s actual=%s expect=%s"), *Name, *Actual, *Expected));
		}
	}
}

void FNibsPerfSampler::SetMetricVerdict(const FString& MetricId, ENibsPerfVerdict Verdict,
	const FString& Value, const FString& Threshold)
{
	const uint8 NewValue = static_cast<uint8>(Verdict);
	const uint8* Prev = LastVerdicts.Find(MetricId);
	const bool bChanged = (!Prev || *Prev != NewValue);
	LastVerdicts.Add(MetricId, NewValue);

	if (!bChanged || Verdict == ENibsPerfVerdict::Pass)
	{
		return;
	}

	EmitEvent(TEXT("THRESHOLD_BREACH"), MetricId, Value, Threshold,
		Verdict == ENibsPerfVerdict::Warn ? TEXT("WARN") : TEXT("FAIL"), FString());
}

void FNibsPerfSampler::Evaluate()
{
	const FNibsPerfThresholds& T = Thresholds;
	FNibsPerfSnapshot& S = Snapshot;

	S.VFps = (S.Fps >= T.TargetFps - 0.5f) ? ENibsPerfVerdict::Pass
		: (S.Fps >= T.WarnFpsFloor ? ENibsPerfVerdict::Warn : ENibsPerfVerdict::Fail);
	S.VP50 = LowIsGood(S.P50, T.P50Accept, T.P50Warn);
	S.VP95 = LowIsGood(S.P95, T.P95Accept, T.P95Warn);
	S.VP99 = LowIsGood(S.P99, T.P99Accept, T.P99Warn);
	S.VCpu = LowIsGood(S.CpuMs, T.CpuAccept, T.CpuWarn);
	S.VGpu = (S.GpuMs <= 0.f) ? ENibsPerfVerdict::Pass : LowIsGood(S.GpuMs, T.GpuAccept, T.GpuWarn);
	S.VDraw = (S.DrawCallsTotal <= T.DrawCallAccept) ? ENibsPerfVerdict::Pass
		: (S.DrawCallsTotal <= T.DrawCallWarn ? ENibsPerfVerdict::Warn : ENibsPerfVerdict::Fail);
	S.VTris = (S.TrisSubmittedK <= T.TrisAcceptK) ? ENibsPerfVerdict::Pass : ENibsPerfVerdict::Fail;
	S.VTexture = (S.TextureMB <= T.TextureMBAccept) ? ENibsPerfVerdict::Pass : ENibsPerfVerdict::Fail;
	S.VOver = LowIsGood(S.OverBudgetPct, T.OverBudgetAcceptPct, T.OverBudgetWarnPct);

	SetMetricVerdict(TEXT("fps"), S.VFps, FString::Printf(TEXT("%.1f"), S.Fps), FString::Printf(TEXT(">=%.0f"), T.TargetFps));
	SetMetricVerdict(TEXT("frame_p50"), S.VP50, FString::Printf(TEXT("%.2f"), S.P50), FString::Printf(TEXT("<=%.1f"), T.P50Accept));
	SetMetricVerdict(TEXT("frame_p95"), S.VP95, FString::Printf(TEXT("%.2f"), S.P95), FString::Printf(TEXT("<=%.1f"), T.P95Accept));
	SetMetricVerdict(TEXT("frame_p99"), S.VP99, FString::Printf(TEXT("%.2f"), S.P99), FString::Printf(TEXT("<=%.1f"), T.P99Accept));
	SetMetricVerdict(TEXT("cpu_ms"), S.VCpu, FString::Printf(TEXT("%.2f"), S.CpuMs), FString::Printf(TEXT("<=%.1f"), T.CpuAccept));
	SetMetricVerdict(TEXT("gpu_ms"), S.VGpu, FString::Printf(TEXT("%.2f"), S.GpuMs), FString::Printf(TEXT("<=%.1f"), T.GpuAccept));
	SetMetricVerdict(TEXT("drawcalls_total"), S.VDraw, FString::Printf(TEXT("%d"), S.DrawCallsTotal), FString::Printf(TEXT("<=%d"), T.DrawCallAccept));
	SetMetricVerdict(TEXT("tris_submitted"), S.VTris, FString::Printf(TEXT("%.1f"), S.TrisSubmittedK), FString::Printf(TEXT("<=%.0f"), T.TrisAcceptK));
	SetMetricVerdict(TEXT("texture_mb"), S.VTexture, FString::Printf(TEXT("%.1f"), S.TextureMB), FString::Printf(TEXT("<=%.0f"), T.TextureMBAccept));
	SetMetricVerdict(TEXT("over_budget_pct"), S.VOver, FString::Printf(TEXT("%.2f"), S.OverBudgetPct), FString::Printf(TEXT("<%.0f"), T.OverBudgetAcceptPct));

	// VETO 优先级最高
	S.VetoReason.Reset();
	TArray<FString> VetoParts;
	if (!S.bSkyLight)
	{
		VetoParts.Add(TEXT("skylight_present=0"));
	}
	if (S.ConfigMismatch > 0)
	{
		VetoParts.Add(FString::Printf(TEXT("config_check mismatch=%d"), S.ConfigMismatch));
	}
	if (VetoParts.Num() > 0)
	{
		S.VetoReason = FString::Join(VetoParts, TEXT("; "));
	}

	// 事件只在状态变化时写，避免 2 Hz 刷屏
	const uint8 SkyState = S.bSkyLight ? 1 : 0;
	const uint8* PrevSky = LastVerdicts.Find(TEXT("skylight_present"));
	if (!PrevSky || *PrevSky != SkyState)
	{
		LastVerdicts.Add(TEXT("skylight_present"), SkyState);
		if (!S.bSkyLight)
		{
			EmitEvent(TEXT("VETO_SKYLIGHT"), TEXT("skylight_present"), TEXT("0"), TEXT("1"), TEXT("VETO"),
				TEXT("Level has no visible SkyLight"));
		}
	}

	const FString ConfigSignature = FString::Join(S.ConfigIssues, TEXT("|"));
	if (ConfigSignature != LastConfigSignature)
	{
		LastConfigSignature = ConfigSignature;
		for (const FString& Issue : S.ConfigIssues)
		{
			EmitEvent(TEXT("CONFIG_MISMATCH"), Issue, Issue, TEXT("accept preset"), TEXT("VETO"), FString());
		}
	}

	if (!S.VetoReason.IsEmpty())
	{
		S.Verdict = ENibsPerfVerdict::Veto;
	}
	else if (S.VFps == ENibsPerfVerdict::Fail || S.VP50 == ENibsPerfVerdict::Fail || S.VP95 == ENibsPerfVerdict::Fail
		|| S.VP99 == ENibsPerfVerdict::Fail || S.VCpu == ENibsPerfVerdict::Fail || S.VGpu == ENibsPerfVerdict::Fail
		|| S.VDraw == ENibsPerfVerdict::Fail || S.VTris == ENibsPerfVerdict::Fail
		|| S.VTexture == ENibsPerfVerdict::Fail || S.VOver == ENibsPerfVerdict::Fail)
	{
		S.Verdict = ENibsPerfVerdict::Fail;
	}
	else if (S.VFps == ENibsPerfVerdict::Warn || S.VP50 == ENibsPerfVerdict::Warn || S.VP95 == ENibsPerfVerdict::Warn
		|| S.VP99 == ENibsPerfVerdict::Warn || S.VCpu == ENibsPerfVerdict::Warn || S.VGpu == ENibsPerfVerdict::Warn
		|| S.VDraw == ENibsPerfVerdict::Warn || S.VOver == ENibsPerfVerdict::Warn)
	{
		S.Verdict = ENibsPerfVerdict::Warn;
	}
	else
	{
		S.Verdict = ENibsPerfVerdict::Pass;
	}

	UE_LOG(LogNibsPerf, Verbose, TEXT("Verdict=%s fps=%.1f p95=%.2f dc=%d"), VerdictToString(S.Verdict), S.Fps, S.P95, S.DrawCallsTotal);
}

void FNibsPerfSampler::EmitEvent(const FString& Type, const FString& Metric, const FString& Value,
	const FString& Threshold, const FString& Severity, const FString& Note)
{
	FNibsPerfEvent Event;
	Event.Type = Type;
	Event.Metric = Metric;
	Event.Value = Value;
	Event.Threshold = Threshold;
	Event.Severity = Severity;
	Event.Note = Note;
	PendingEvents.Add(Event);
}

TArray<FNibsPerfEvent> FNibsPerfSampler::ConsumeEvents()
{
	TArray<FNibsPerfEvent> Out = MoveTemp(PendingEvents);
	PendingEvents.Reset();
	return Out;
}