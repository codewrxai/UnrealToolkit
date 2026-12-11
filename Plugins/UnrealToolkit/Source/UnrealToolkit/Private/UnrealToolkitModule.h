// The UnrealToolkit module: owns the platform transport, so the page side is installed once per process and survives every
// game instance and level change.

#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleInterface.h"

class IWebMessageTransport;

/** Module of the web message bridge. */
class FUnrealToolkitModule : public IModuleInterface
{
public:
	/** Installs the transport once the engine has started (the settings are readable then). */
	virtual void StartupModule() override;

	/** Releases the transport. */
	virtual void ShutdownModule() override;

	/**
	 * Returns the platform transport, creating and installing it on first use. Game thread.
	 * The bus can start before the engine finishes starting (a game instance initializes first), so whichever comes
	 * first, this call or the end of engine start-up, installs the page side.
	 * @return The process-wide transport.
	 */
	static IWebMessageTransport& GetTransport();

private:
	/** Installs the transport when the engine finished starting. */
	void HandlePostEngineInit();

	/** The engine start-up subscription, removed at shutdown. */
	FDelegateHandle PostEngineInitHandle;
};
