#pragma once

#include "CoreMinimal.h"
#include "NibsPerfTypes.h"

class UWorld;
class UTexture;
class FTextureResource;

/**
 * 指标采集器：每帧收帧时间，2 Hz 做一次慢采样并出判定。
 * 全部走只读引擎计数器，不做 stat 字符串解析。
 */
class FNibsPerfSampler
{
public:
	FNibsPerfSampler() = default;

	void Reset(UWorld* World);
	void Tick(UWorld* World, float DeltaTime);

	const FNibsPerfSnapshot& GetSnapshot() const { return Snapshot; }
	const FNibsPerfThresholds& GetThresholds() const { return Thresholds; }

	TArray<FNibsPerfEvent> ConsumeEvents();

private:
	void RebuildThresholds();
	void PushFrame(float DeltaTime);
	void SampleSlow(UWorld* World);
	void ScanTextures();
	void CheckSkyLight(UWorld* World);
	void CheckConfig();
	void Evaluate();
	void EmitEvent(const FString& Type, const FString& Metric, const FString& Value,
		const FString& Threshold, const FString& Severity, const FString& Note);
	void SetMetricVerdict(const FString& MetricId, ENibsPerfVerdict Verdict,
		const FString& Value, const FString& Threshold);

	FNibsPerfSnapshot Snapshot;
	FNibsPerfThresholds Thresholds;

	TArray<float> FrameWindow;
	int32 WindowCursor = 0;
	float TimeSinceSlow = 0.f;
	float TimeSinceConfig = 0.f;
	int32 FrameCount = 0;
	bool bSessionActive = false;

	// 纹理增量扫描（避免单帧遍历全量贴图）
	int32 ScanCursor = 0;
	int32 ScanCount = 0;
	int64 ScanBytes = 0;
	TSet<FTextureResource*> ScanSeen;

	TArray<FNibsPerfEvent> PendingEvents;
	TMap<FString, uint8> LastVerdicts;
	FString LastConfigSignature;

	static constexpr int32 WindowSize = 120;
	static constexpr int32 TextureScanPerTick = 128;
};