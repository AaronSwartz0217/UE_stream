#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "NibsPerfSubsystem.h"
#include "NibsPerfPanelActor.generated.h"

class UWidgetComponent;
class SWidget;

/**
 * 面板宿主：用世界空间 WidgetComponent 承载 Slate 面板，
 * 每帧按相机位置摆放到视线前 1.6 m、低 10°。
 */
UCLASS()
class NIBSPERF_API ANibsPerfPanelActor : public AActor
{
	GENERATED_BODY()

public:
	ANibsPerfPanelActor();

	virtual void Tick(float DeltaSeconds) override;

	void InitializePanel(UNibsPerfSubsystem* InSubsystem);

private:
	UPROPERTY()
	TObjectPtr<UWidgetComponent> WidgetComponent;

	TWeakObjectPtr<UNibsPerfSubsystem> Subsystem;
	TSharedPtr<SWidget> PanelWidget;
	bool bPlaced = false;
};