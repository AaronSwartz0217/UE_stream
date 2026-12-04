#include "NibsPerfCsvWriter.h"

#include "NibsPerfLog.h"

#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace
{
	const TCHAR* FramesHeader = TEXT(
		"ts_ms,session_id,level,fps_instant,frame_ms,frame_p50,frame_p95,frame_p99,"
		"cpu_ms,gpu_ms,stale_pct,drawcalls_base,drawcalls_shadow,drawcalls_total,"
		"tris_submitted,tris_asset_lod0,visible_meshes,texture_mb,texture_count,"
		"particles,translucent_pct,translucent_source,skylight_present,"
		"config_mismatch_count,vt_pool_resident_p95,vt_oversub_count,thermal_c,battery_pct");

	const TCHAR* SummaryHeader = TEXT(
		"session_id,start_ts,end_ts,level,build_ver,device,preset,duration_s,frame_count,"
		"avg_fps,p50_frame_ms,p95_frame_ms,p99_frame_ms,over_budget_pct,stale_pct,"
		"max_drawcalls_total,max_tris,max_texture_mb,skylight_present,config_mismatch_count,"
		"verdict,veto_reason,notes");

	const TCHAR* EventsHeader = TEXT("ts_ms,session_id,level,event_type,metric,value,threshold,severity,note");
}

FString FNibsPerfCsvWriter::CsvField(const FString& In)
{
	if (In.Contains(TEXT(",")) || In.Contains(TEXT("\"")) || In.Contains(TEXT("\n")))
	{
		FString Escaped = In;
		Escaped.ReplaceInline(TEXT("\""), TEXT("\"\""));
		return FString::Printf(TEXT("\"%s\""), *Escaped);
	}
	return In;
}

FString FNibsPerfCsvWriter::BoolStr(bool bValue)
{
	return bValue ? TEXT("1") : TEXT("0");
}

FString FNibsPerfCsvWriter::VerdictStr(ENibsPerfVerdict In)
{
	switch (In)
	{
	case ENibsPerfVerdict::Pass: return TEXT("PASS");
	case ENibsPerfVerdict::Warn: return TEXT("WARN");
	case ENibsPerfVerdict::Fail: return TEXT("FAIL");
	case ENibsPerfVerdict::Veto: return TEXT("VETO");
	default: return TEXT("UNKNOWN");
	}
}

void FNibsPerfCsvWriter::EnsurePaths(const FNibsPerfSnapshot& Snapshot)
{
	Directory = FPaths::Combine(FPaths::ProjectPersistentDownloadDir(), TEXT("NibsPerf"));
	if (Directory.IsEmpty() || Directory.StartsWith(TEXT("NibsPerf")))
	{
		Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("NibsPerf"));
	}
	FPlatformFileManager::Get().GetPlatformFile().CreateDirectoryTree(*Directory);

	const FString Stamp = FDateTime::Now().ToString(TEXT("%Y%m%d-%H%M%S"));
	const FString Base = FString::Printf(TEXT("NibsPerf_%s_%s_%s"), *Level, *BuildVer, *Stamp);

	SummaryPath = FPaths::Combine(Directory, Base + TEXT("_summary.csv"));
	FramesPath = FPaths::Combine(Directory, Base + TEXT("_frames.csv"));
	EventsPath = FPaths::Combine(Directory, Base + TEXT("_events.csv"));
}

void FNibsPerfCsvWriter::Begin(const FNibsPerfSnapshot& Snapshot)
{
	Level = Snapshot.LevelName;
	BuildVer = Snapshot.BuildVersion.Replace(TEXT(","), TEXT("_"));
	Device = Snapshot.DeviceName.Replace(TEXT(","), TEXT("_"));
	SessionId = Snapshot.SessionId;
	SessionStart = Snapshot.StartUtc;

	EnsurePaths(Snapshot);

	FrameRows.Reset();
	EventRows.Reset();
	EventRows.Add(EventsHeader);
	LastFlushSeconds = FPlatformTime::Seconds();
	bActive = true;

	UE_LOG(LogNibsPerf, Log, TEXT("CSV session -> %s"), *Directory);
}

void FNibsPerfCsvWriter::AddFrameRow(const FNibsPerfSnapshot& Snapshot)
{
	if (!bActive)
	{
		return;
	}

	const int64 TsMs = SessionStart.ToUnixTimestamp() * 1000 + static_cast<int64>(Snapshot.DurationSec * 1000.f);

	auto IntOrEmpty = [](int32 Value) { return Value < 0 ? FString() : FString::Printf(TEXT("%d"), Value); };
	auto FloatOrEmpty = [](float Value) { return Value < 0.f ? FString() : FString::Printf(TEXT("%.3f"), Value); };

	TArray<FString> F;
	F.Reserve(28);
	F.Add(FString::Printf(TEXT("%lld"), TsMs));
	F.Add(SessionId);
	F.Add(Level);
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.Fps));
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.FrameMs));
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.P50));
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.P95));
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.P99));
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.CpuMs));
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.GpuMs));
	F.Add(FString());                                  // stale_pct：取不到
	F.Add(IntOrEmpty(Snapshot.DrawCallsBase));         // Shipping 下为空
	F.Add(IntOrEmpty(Snapshot.DrawCallsShadow));
	F.Add(FString::Printf(TEXT("%d"), Snapshot.DrawCallsTotal));
	F.Add(FString::Printf(TEXT("%.1f"), Snapshot.TrisSubmittedK));
	F.Add(FString());                                  // tris_asset_lod0：仅记录，暂未采集
	F.Add(IntOrEmpty(Snapshot.VisibleMeshes));
	F.Add(FString::Printf(TEXT("%.1f"), Snapshot.TextureMB));
	F.Add(FString::Printf(TEXT("%d"), Snapshot.TextureCount));
	F.Add(IntOrEmpty(Snapshot.Particles));
	F.Add(FloatOrEmpty(Snapshot.TranslucentPct));
	F.Add(Snapshot.TranslucentPct < 0.f ? TEXT("none") : TEXT("material_count"));
	F.Add(BoolStr(Snapshot.bSkyLight));
	F.Add(FString::Printf(TEXT("%d"), Snapshot.ConfigMismatch));
	F.Add(FString());                                  // vt_pool_resident_p95
	F.Add(FString());                                  // vt_oversub_count
	F.Add(FString());                                  // thermal_c
	F.Add(FString());                                  // battery_pct

	FrameRows.Add(FString::Join(F, TEXT(",")));

	if (FrameRows.Num() >= 500 || (FPlatformTime::Seconds() - LastFlushSeconds) >= 60.0)
	{
		Flush();
	}
}

void FNibsPerfCsvWriter::AddEvent(const FNibsPerfEvent& Event)
{
	if (!bActive)
	{
		return;
	}

	const int64 TsMs = FDateTime::UtcNow().ToUnixTimestamp() * 1000;
	EventRows.Add(FString::Printf(TEXT("%lld,%s,%s,%s,%s,%s,%s,%s,%s"),
		TsMs, *SessionId, *Level,
		*CsvField(Event.Type), *CsvField(Event.Metric), *CsvField(Event.Value),
		*CsvField(Event.Threshold), *CsvField(Event.Severity), *CsvField(Event.Note)));

	if (EventRows.Num() >= 500 || (FPlatformTime::Seconds() - LastFlushSeconds) >= 60.0)
	{
		Flush();
	}
}

void FNibsPerfCsvWriter::Flush()
{
	LastFlushSeconds = FPlatformTime::Seconds();

	TArray<FString> FramesOut;
	FramesOut.Reserve(FrameRows.Num() + 1);
	FramesOut.Add(FramesHeader);
	FramesOut.Append(FrameRows);
	FFileHelper::SaveStringArrayToFile(FramesOut, *FramesPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);

	if (EventRows.Num() > 0)
	{
		FFileHelper::SaveStringArrayToFile(EventRows, *EventsPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}
}

void FNibsPerfCsvWriter::End(const FNibsPerfSnapshot& Snapshot)
{
	if (!bActive)
	{
		return;
	}

	Flush();

	const int64 StartMs = SessionStart.ToUnixTimestamp() * 1000;
	const int64 EndMs = FDateTime::UtcNow().ToUnixTimestamp() * 1000;

	TArray<FString> F;
	F.Reserve(23);
	F.Add(SessionId);
	F.Add(FString::Printf(TEXT("%lld"), StartMs));
	F.Add(FString::Printf(TEXT("%lld"), EndMs));
	F.Add(Level);
	F.Add(BuildVer);
	F.Add(Device);
	F.Add(TEXT("Accept"));
	F.Add(FString::Printf(TEXT("%.1f"), Snapshot.DurationSec));
	F.Add(FString::Printf(TEXT("%d"), Snapshot.FrameCount));
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.Fps));
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.P50));
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.P95));
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.P99));
	F.Add(FString::Printf(TEXT("%.2f"), Snapshot.OverBudgetPct));
	F.Add(FString());                                   // stale_pct
	F.Add(FString::Printf(TEXT("%d"), Snapshot.MaxDrawCalls));
	F.Add(FString::Printf(TEXT("%.1f"), Snapshot.MaxTrisK));
	F.Add(FString::Printf(TEXT("%.1f"), Snapshot.MaxTextureMB));
	F.Add(BoolStr(Snapshot.bSkyLight));
	F.Add(FString::Printf(TEXT("%d"), Snapshot.ConfigMismatch));
	F.Add(VerdictStr(Snapshot.Verdict));
	F.Add(CsvField(Snapshot.VetoReason));
	F.Add(FString());                                   // notes

	TArray<FString> Summary;
	Summary.Add(SummaryHeader);
	Summary.Add(FString::Join(F, TEXT(",")));
	FFileHelper::SaveStringArrayToFile(Summary, *SummaryPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);

	bActive = false;
	UE_LOG(LogNibsPerf, Log, TEXT("CSV session end: %s verdict=%s"), *Level, *VerdictStr(Snapshot.Verdict));
}