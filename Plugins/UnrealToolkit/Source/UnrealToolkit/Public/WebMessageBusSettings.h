// Project settings of the web message bridge: Project Settings > Plugins > Web Message Bus (DefaultGame.ini).

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "WebMessageBusSettings.generated.h"

/** Settings of the web message bridge, saved in DefaultGame.ini. */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Web Message Bus"))
class UNREALTOOLKIT_API UWebMessageBusSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** The origin that allows any page, accepted only outside Shipping builds. */
	static const TCHAR* const AnyOrigin;

	UWebMessageBusSettings();

	/**
	 * Origins of the pages allowed to embed the game and talk to it, for example https://play.example.com or
	 * http://localhost:5173 (scheme, host and optional port; no path). Empty: only the game page's own origin.
	 * "*" allows any page, and is refused in Shipping builds.
	 * A subdomain pattern, https:// then *.example.com (the whole first label a wildcard, a domain with at least one dot,
	 * no port, no path), allows the embedding page when its origin is a subdomain of example.com with that scheme, for a
	 * host whose subdomain changes between sessions such as a WebContainer preview (*.webcontainer-api.io). It is refused
	 * in Shipping builds, like "*". The game resolves it once at start-up against the embedding page's exact origin, and
	 * talks only to that origin.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Security")
	TArray<FString> AllowedOrigins;

	/** Seconds a Request Message node waits for the host's reply before it fires On Timeout. */
	UPROPERTY(Config, EditAnywhere, Category = "Requests", meta = (ClampMin = "0.1", UIMin = "0.1"))
	float RequestTimeoutSeconds = 5.0f;

	/** Forward the page's loading events to the host: progress as OnLoadProgress, ready as OnLoadComplete, exit and errors as bridge:exit. */
	UPROPERTY(Config, EditAnywhere, Category = "Page")
	bool bForwardLoadEvents = true;

	/** Open a level when the host posts bridge:open-level (only levels in the cooked map list), and post bridge:level-changed after every map load. */
	UPROPERTY(Config, EditAnywhere, Category = "Levels")
	bool bHandleOpenLevelRequests = true;

	/**
	 * Applies the build rule to one configured origin.
	 * @param Origin A configured origin, for example https://play.example.com, "*" or a subdomain pattern (*.example.com after the scheme).
	 * @param bShippingBuild True for the Shipping rule, which refuses "*" and subdomain patterns.
	 * @return True when the origin may be used.
	 */
	static bool IsOriginAcceptedByBuildRule(const FString& Origin, bool bShippingBuild);

	/**
	 * Filters configured origins by the build rule and logs every refused entry.
	 * @param ConfiguredOrigins The origins from the settings.
	 * @param bShippingBuild True for the Shipping rule.
	 * @return The origins that may be used, trimmed, without duplicates.
	 */
	static TArray<FString> FilterOriginsForBuild(const TArray<FString>& ConfiguredOrigins, bool bShippingBuild);

	/** @return This project's allowed origins under the rule of the running build configuration. */
	TArray<FString> GetEffectiveAllowedOrigins() const;
};
