#include "NibsPerfPanelActor.h"

#include "NibsPerfSubsystem.h"
#include "NibsPerfTypes.h"
#include "SNibsPerfPanel.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/WidgetComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"

ANibsPerfPanelActor::ANibsPerfPanelActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	WidgetComponent = CreateDefaultSubobject<UWidgetComponent>(TEXT("PerfPanel"));
	SetRootComponent(WidgetComponent);

	WidgetComponent->SetWidgetSpace(EWidgetSpace::World);
	WidgetComponent->SetDrawSize(FVector2D(1024.f, 716.f));
	WidgetComponent->SetPivot(FVector2D(0.5f, 0.5f));
	WidgetComponent->SetTwoSided(false);
	WidgetComponent->SetBlendMode(EWidgetBlendMode::Transparent);
	WidgetComponent->SetGenerateOverlapEvents(false);
	WidgetComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	WidgetComponent->SetCastShadow(false);
	WidgetComponent->SetVisibility(false);
}

void ANibsPerfPanelActor::InitializePanel(UNibsPerfSubsystem* InSubsystem)
{
	Subsystem = InSubsystem;
	PanelWidget = SNew(SNibsPerfPanel).Subsystem(InSubsystem);

	if (WidgetComponent)
	{
		const UNibsPerfSettings& Settings = UNibsPerfSettings::Get();
		WidgetComponent->SetDrawSize(FVector2D(Settings.PanelDrawSize.X, Settings.PanelDrawSize.Y));
		WidgetComponent->SetSlateWidget(PanelWidget);
		WidgetComponent->SetVisibility(true);

		// 世界空间下 1 draw unit ≈ 1 cm × Scale，按面板宽度换算
		const float Scale = Settings.PanelWidthCm / FMath::Max(1, Settings.PanelDrawSize.X);
		SetActorScale3D(FVector(Scale));
	}
}

void ANibsPerfPanelActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	UWorld* World = GetWorld();
	if (!World || !WidgetComponent)
	{
		return;
	}

	APlayerController* PC = World->GetFirstPlayerController();
	if (!PC || !PC->PlayerCameraManager)
	{
		return;
	}

	const UNibsPerfSettings& Settings = UNibsPerfSettings::Get();
	if (!Settings.bFollowHead && bPlaced)
	{
		return;
	}

	const FVector CameraLocation = PC->PlayerCameraManager->GetCameraLocation();
	FRotator FollowRotation = PC->PlayerCameraManager->GetCameraRotation();
	FollowRotation.Pitch += Settings.FollowPitchDeg;

	const FVector PanelLocation = CameraLocation + FollowRotation.Vector() * Settings.FollowDistanceCm;

	SetActorLocation(PanelLocation);
	SetActorRotation((CameraLocation - PanelLocation).Rotation());
	bPlaced = true;
}