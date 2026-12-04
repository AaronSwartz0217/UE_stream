#include "NibsPerfModule.h"

#include "NibsPerfLog.h"
#include "Modules/ModuleManager.h"

#if WITH_EDITOR
#include "Editor/NibsTextureStreamRegistration.h"
#endif

DEFINE_LOG_CATEGORY(LogNibsPerf);

void FNibsPerfModule::StartupModule()
{
	UE_LOG(LogNibsPerf, Log, TEXT("NibsPerf module started"));

#if WITH_EDITOR
	NibsTextureStream::RegisterPanel();
#endif
}

void FNibsPerfModule::ShutdownModule()
{
#if WITH_EDITOR
	NibsTextureStream::UnregisterPanel();
#endif

	UE_LOG(LogNibsPerf, Log, TEXT("NibsPerf module shutdown"));
}

IMPLEMENT_MODULE(FNibsPerfModule, NibsPerf)