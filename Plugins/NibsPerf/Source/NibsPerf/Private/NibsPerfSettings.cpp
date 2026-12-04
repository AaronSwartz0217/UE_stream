#include "NibsPerfTypes.h"

UNibsPerfSettings::UNibsPerfSettings()
{
	// Quest 左手柄 X（MetaXR 键名），工程已映射为 Action FaceButton01Left
	ToggleInputKeys.Add(TEXT("OculusTouch_Left_X_Click"));

	// 记录开关兜底键：右手 A（面板按钮在接上 WidgetInteraction 前点不到时用）
	RecordInputKeys.Add(TEXT("OculusTouch_Right_A_Click"));

	// 预置为工程当前实际值，避免开箱即 VETO；FFR 一项需按产品口径单独确认。
	ConfigCheckItems.Add(TEXT("vr.VRS.HMDFixedFoveationLevel=0"));
	ConfigCheckItems.Add(TEXT("r.Mobile.AntiAliasing=3"));
	ConfigCheckItems.Add(TEXT("r.MobileMSAA=4"));
	ConfigCheckItems.Add(TEXT("r.MobileHDR=False"));
	ConfigCheckItems.Add(TEXT("r.DefaultFeature.Bloom=False"));
	ConfigCheckItems.Add(TEXT("r.DefaultFeature.AmbientOcclusion=False"));
	ConfigCheckItems.Add(TEXT("r.DefaultFeature.AutoExposure=False"));
	ConfigCheckItems.Add(TEXT("r.DefaultFeature.MotionBlur=False"));
	ConfigCheckItems.Add(TEXT("r.GenerateMeshDistanceFields=False"));
	ConfigCheckItems.Add(TEXT("r.VirtualTextures=False"));
	ConfigCheckItems.Add(TEXT("r.Mobile.AmbientOcclusion=False"));
	ConfigCheckItems.Add(TEXT("r.Mobile.DBuffer=False"));
}