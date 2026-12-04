#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "NibsPerfTypes.h"
#include "NibsPerfSubsystem.generated.h"

class APlayerController;
class UWorld;
class IConsoleObject;
class FNibsPerfSampler;
class FNibsPerfCsvWriter;
class ANibsPerfPanelActor;

/**
 * 运行时性能功能的唯一入口：采样、判定、CSV 留档、面板显隐与切页。
 * 功能编号 F-02，随 APK 发布。
 */
UCLASS()
class NIBSPERF_API UNibsPerfSubsystem : public UGameInstanceSubsystem, public FTickableGameObject
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	// FTickableGameObject
	virtual void Tick(float DeltaTime) override;
	virtual UWorld* GetTickableGameObjectWorld() const override;
	virtual TStatId GetStatId() const override;
	virtual ETickableTickType GetTickableTickType() const override { return ETickableTickType::Conditional; }
	virtual bool IsTickable() const override;

	static UNibsPerfSubsystem* Get(const UObject* WorldContextObject);

	void SetHudVisible(bool bVisible);
	void ToggleHud();
	bool IsHudVisible() const { return bHudVisible; }

	void CyclePage(int32 Delta);
	void SetPage(ENibsPerfPage InPage);
	ENibsPerfPage GetPage() const { return Page; }

	/** 记录开关：面板上的 REC 按钮与手柄键都走这里 */
	void StartRecording();
	void StopRecording();
	void ToggleRecording();
	bool IsRecording() const { return bRecording; }
	float GetRecordedSeconds() const;

	const FNibsPerfSnapshot& GetSnapshot() const;
	const FNibsPerfThresholds& GetThresholds() const;
	FString GetLogDirectory() const;

private:
	void UpdateToggleInput(APlayerController* PC, float DeltaTime);
	void UpdatePageInput(APlayerController* PC);
	void UpdateRecordInput(APlayerController* PC);
	/** 会话结束打一行结论，供 adb pull 不通时用 logcat 兜底 */
	void LogSummaryLine();
	void UpdateCsv(float DeltaTime);
	void EnsurePanelActor();
	void LogSnapshot() const;

	FNibsPerfSampler* Sampler = nullptr;
	FNibsPerfCsvWriter* Csv = nullptr;
	IConsoleObject* DumpCommand = nullptr;

	UPROPERTY()
	TObjectPtr<ANibsPerfPanelActor> PanelActor;

	bool bHudVisible = false;
	bool bRecording = false;
	bool bStickActive = false;
	ENibsPerfPage Page = ENibsPerfPage::Overview;

	float LongPressHeld = 0.f;
	bool bToggleKeyWasDown = false;
	float CsvAccum = 0.f;
	FString ActiveCsvLevel;
};