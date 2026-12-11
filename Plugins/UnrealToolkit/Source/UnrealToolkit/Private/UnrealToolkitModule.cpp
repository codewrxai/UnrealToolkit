#include "UnrealToolkitModule.h"

#include "Misc/CoreDelegates.h"
#include "Modules/ModuleManager.h"
#include "UnrealToolkitLog.h"
#include "WebMessageBusSettings.h"
#include "WebMessageTransport.h"

DEFINE_LOG_CATEGORY(LogUnrealToolkit);

namespace UnrealToolkit::Module
{
	/** The process-wide transport. Created on first use. */
	static TUniquePtr<IWebMessageTransport> GTransport;

	/** True once the transport's page side was installed. */
	static bool bTransportInstalled = false;

	/** Creates the transport if needed and installs its page side once, from the project settings. */
	static IWebMessageTransport& EnsureInstalledTransport()
	{
		if (!GTransport.IsValid())
		{
			GTransport = CreatePlatformWebMessageTransport();
		}
		if (!bTransportInstalled)
		{
			bTransportInstalled = true;
			const UWebMessageBusSettings* Settings = GetDefault<UWebMessageBusSettings>();
			FWebMessageTransportOptions Options;
			Options.AllowedOrigins = Settings->GetEffectiveAllowedOrigins();
			Options.bForwardLoadEvents = Settings->bForwardLoadEvents;
			GTransport->Install(Options);
			UE_LOG(LogUnrealToolkit, Log, TEXT("%s transport installed (%d allowed origins configured)"), GTransport->GetName(), Options.AllowedOrigins.Num());
		}
		return *GTransport;
	}
}

void FUnrealToolkitModule::StartupModule()
{
	PostEngineInitHandle = FCoreDelegates::GetOnPostEngineInit().AddRaw(this, &FUnrealToolkitModule::HandlePostEngineInit);
}

void FUnrealToolkitModule::ShutdownModule()
{
	FCoreDelegates::GetOnPostEngineInit().Remove(PostEngineInitHandle);
	UnrealToolkit::Module::GTransport.Reset();
	UnrealToolkit::Module::bTransportInstalled = false;
}

IWebMessageTransport& FUnrealToolkitModule::GetTransport()
{
	return UnrealToolkit::Module::EnsureInstalledTransport();
}

void FUnrealToolkitModule::HandlePostEngineInit()
{
	UnrealToolkit::Module::EnsureInstalledTransport();
}

IMPLEMENT_MODULE(FUnrealToolkitModule, UnrealToolkit)
