#pragma once

#include "CoreMinimal.h"
#include "NibsPerfTypes.h"

/**
 * 三类 CSV 的落盘器：summary（会话结束一行）、frames（每秒一行）、events（异常与操作）。
 * 路径固定为 ProjectPersistentDownloadDir()/NibsPerf/，Android 上即
 * /sdcard/Android/data/com.Szzy.NIBS/files/NibsPerf/
 */
class FNibsPerfCsvWriter
{
public:
	void Begin(const FNibsPerfSnapshot& Snapshot);
	void AddFrameRow(const FNibsPerfSnapshot& Snapshot);
	void AddEvent(const FNibsPerfEvent& Event);
	void End(const FNibsPerfSnapshot& Snapshot);
	void Flush();

	bool IsActive() const { return bActive; }
	const FString& GetDirectory() const { return Directory; }

private:
	void EnsurePaths(const FNibsPerfSnapshot& Snapshot);
	static FString CsvField(const FString& In);
	static FString BoolStr(bool bValue);
	static FString VerdictStr(ENibsPerfVerdict In);

	FString Directory;
	FString SummaryPath;
	FString FramesPath;
	FString EventsPath;

	TArray<FString> FrameRows;
	TArray<FString> EventRows;

	FString Level;
	FString BuildVer;
	FString Device;
	FString SessionId;
	FDateTime SessionStart;
	double LastFlushSeconds = 0.0;

	bool bActive = false;
};