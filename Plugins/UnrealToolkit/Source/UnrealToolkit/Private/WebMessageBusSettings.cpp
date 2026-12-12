#include "WebMessageBusSettings.h"

#include "UnrealToolkitLog.h"

const TCHAR* const UWebMessageBusSettings::AnyOrigin = TEXT("*");

namespace UnrealToolkit::OriginRule
{
	/** Separates an origin's scheme from its authority. */
	static const TCHAR* const SchemeSeparator = TEXT("://");

	/** The first label of a subdomain pattern: the whole label is the wildcard. */
	static const TCHAR* const SubdomainWildcardLabel = TEXT("*.");

	/**
	 * Splits a trimmed origin into its scheme and authority.
	 * @return False when the text has no scheme separator or the scheme is not http or https.
	 */
	static bool SplitWebOrigin(const FString& Origin, FString& OutScheme, FString& OutAuthority)
	{
		if (!Origin.Split(SchemeSeparator, &OutScheme, &OutAuthority))
		{
			return false;
		}
		return OutScheme == TEXT("https") || OutScheme == TEXT("http");
	}

	/** @return True when an authority holds nothing after the host and port (a path, a query or a fragment never matches event.origin). */
	static bool IsAuthorityOnly(const FString& Authority)
	{
		return !Authority.Contains(TEXT("/")) && !Authority.Contains(TEXT("?")) && !Authority.Contains(TEXT("#"));
	}

	/**
	 * @return True for a domain a subdomain pattern may name: at least two labels (so never a bare top-level domain), no
	 * empty label, no port and no further wildcard.
	 */
	static bool IsPatternDomain(const FString& Domain)
	{
		const bool bHasTwoLabels = Domain.Contains(TEXT(".")) && !Domain.StartsWith(TEXT(".")) && !Domain.EndsWith(TEXT("."));
		const bool bHasNoEmptyLabel = !Domain.Contains(TEXT(".."));
		const bool bHostOnly = !Domain.Contains(TEXT(":")) && !Domain.Contains(TEXT("*"));
		return bHasTwoLabels && bHasNoEmptyLabel && bHostOnly && IsAuthorityOnly(Domain);
	}

	/**
	 * @return True for a well-formed subdomain pattern, http or https then *.<domain>: the wildcard is the whole first
	 * label, and the domain has at least one dot, no port and no path.
	 */
	static bool IsSubdomainPattern(const FString& Origin)
	{
		FString Scheme;
		FString Authority;
		if (!SplitWebOrigin(Origin, Scheme, Authority) || !Authority.StartsWith(SubdomainWildcardLabel))
		{
			return false;
		}
		return IsPatternDomain(Authority.RightChop(FCString::Strlen(SubdomainWildcardLabel)));
	}

	/** @return True for an entry that stands for more than one page: "*" or a subdomain pattern. */
	static bool IsWildcardEntry(const FString& Origin)
	{
		return Origin == UWebMessageBusSettings::AnyOrigin || IsSubdomainPattern(Origin);
	}

	/** @return True for one exact origin, scheme://host[:port], with no wildcard anywhere. */
	static bool IsExactOrigin(const FString& Origin)
	{
		FString Scheme;
		FString Authority;
		if (!SplitWebOrigin(Origin, Scheme, Authority))
		{
			return false;
		}
		const bool bHasHost = !Authority.IsEmpty() && !Authority.StartsWith(TEXT(":"));
		return bHasHost && !Authority.Contains(TEXT("*")) && IsAuthorityOnly(Authority);
	}
}

UWebMessageBusSettings::UWebMessageBusSettings()
{
	CategoryName = TEXT("Plugins");
	SectionName = TEXT("WebMessageBus");
}

bool UWebMessageBusSettings::IsOriginAcceptedByBuildRule(const FString& Origin, bool bShippingBuild)
{
	using namespace UnrealToolkit::OriginRule;

	const FString Trimmed = Origin.TrimStartAndEnd();
	if (IsWildcardEntry(Trimmed))
	{
		return !bShippingBuild;
	}
	return IsExactOrigin(Trimmed);
}

TArray<FString> UWebMessageBusSettings::FilterOriginsForBuild(const TArray<FString>& ConfiguredOrigins, bool bShippingBuild)
{
	using namespace UnrealToolkit::OriginRule;

	TArray<FString> AcceptedOrigins;
	for (const FString& Origin : ConfiguredOrigins)
	{
		const FString Trimmed = Origin.TrimStartAndEnd();
		if (!IsOriginAcceptedByBuildRule(Trimmed, bShippingBuild))
		{
			UE_LOG(LogUnrealToolkit, Warning, TEXT("Allowed origin '%s' refused%s"), *Origin, IsWildcardEntry(Trimmed)
				? TEXT(": a wildcard ('*' or scheme://*.domain) is not allowed in Shipping builds")
				: TEXT(": an origin is scheme://host[:port], or scheme://*.domain outside Shipping"));
			continue;
		}
		AcceptedOrigins.AddUnique(Trimmed);
	}
	return AcceptedOrigins;
}

TArray<FString> UWebMessageBusSettings::GetEffectiveAllowedOrigins() const
{
	return FilterOriginsForBuild(AllowedOrigins, UE_BUILD_SHIPPING != 0);
}
