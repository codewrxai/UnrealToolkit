#include "WebMessageBusSettings.h"

#include "UnrealToolkitLog.h"

const TCHAR* const UWebMessageBusSettings::AnyOrigin = TEXT("*");

UWebMessageBusSettings::UWebMessageBusSettings()
{
	CategoryName = TEXT("Plugins");
	SectionName = TEXT("WebMessageBus");
}

bool UWebMessageBusSettings::IsOriginAcceptedByBuildRule(const FString& Origin, bool bShippingBuild)
{
	const FString Trimmed = Origin.TrimStartAndEnd();
	if (Trimmed == AnyOrigin)
	{
		return !bShippingBuild;
	}

	// An origin is scheme://host[:port]: anything after the authority (a path, a query) would never match event.origin
	FString Scheme;
	FString Authority;
	if (!Trimmed.Split(TEXT("://"), &Scheme, &Authority))
	{
		return false;
	}
	const bool bWebScheme = Scheme == TEXT("https") || Scheme == TEXT("http");
	const bool bHasHost = !Authority.IsEmpty() && !Authority.StartsWith(TEXT(":"));
	const bool bAuthorityOnly = !Authority.Contains(TEXT("/")) && !Authority.Contains(TEXT("?")) && !Authority.Contains(TEXT("#"));
	return bWebScheme && bHasHost && bAuthorityOnly;
}

TArray<FString> UWebMessageBusSettings::FilterOriginsForBuild(const TArray<FString>& ConfiguredOrigins, bool bShippingBuild)
{
	TArray<FString> AcceptedOrigins;
	for (const FString& Origin : ConfiguredOrigins)
	{
		if (!IsOriginAcceptedByBuildRule(Origin, bShippingBuild))
		{
			UE_LOG(LogUnrealToolkit, Warning, TEXT("Allowed origin '%s' refused%s"), *Origin,
				Origin.TrimStartAndEnd() == AnyOrigin ? TEXT(": '*' is not allowed in Shipping builds") : TEXT(": an origin is scheme://host[:port]"));
			continue;
		}
		AcceptedOrigins.AddUnique(Origin.TrimStartAndEnd());
	}
	return AcceptedOrigins;
}

TArray<FString> UWebMessageBusSettings::GetEffectiveAllowedOrigins() const
{
	return FilterOriginsForBuild(AllowedOrigins, UE_BUILD_SHIPPING != 0);
}
