// The Request Message Blueprint node: asks the host page and waits for its answer.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintAsyncActionBase.h"
#include "WebMessageTypes.h"
#include "WebMessageRequestAction.generated.h"

/** Where a request stands. */
enum class EWebMessageRequestOutcome : uint8
{
	/** Sent (or about to be), no answer yet. */
	Pending,
	/** The host answered; On Reply fired. */
	Replied,
	/** No answer arrived in time, or the bus was not available; On Timeout fired. */
	TimedOut,
};

/**
 * Latent Blueprint node that posts a request to the host page and fires On Reply with the answer, or On Timeout when
 * none arrives in time. The host answers with its bus's reply mechanism (the reply repeats the request id).
 */
UCLASS()
class UNREALTOOLKIT_API UWebMessageRequestAction : public UBlueprintAsyncActionBase
{
	GENERATED_BODY()

public:
	/** Fired once with the host's answer. */
	UPROPERTY(BlueprintAssignable)
	FOnWebMessageEvent OnReply;

	/** Fired once when no answer arrived in time. The message holds only the request's name. */
	UPROPERTY(BlueprintAssignable)
	FOnWebMessageEvent OnTimeout;

	/**
	 * Posts a request to the host page and waits for the answer.
	 * @param WorldContextObject Any object in the game world.
	 * @param MessageName The request's message name, for example demo:ping.
	 * @param Data The request's payload.
	 * @param TimeoutSeconds Seconds to wait; zero uses the project setting Request Timeout Seconds.
	 * @return The action; its pins fire later.
	 */
	UFUNCTION(BlueprintCallable, Category = "Web Message Bus", meta = (BlueprintInternalUseOnly = "true", WorldContext = "WorldContextObject", DisplayName = "Request Message"))
	static UWebMessageRequestAction* RequestMessage(UObject* WorldContextObject, FName MessageName, FWebMessageValue Data, float TimeoutSeconds = 0.0f);

	/** Sends the request. Called by the Blueprint node once its pins are bound. */
	virtual void Activate() override;

	/** @return Where the request stands. */
	EWebMessageRequestOutcome GetOutcome() const { return Outcome; }

private:
	/** Fires On Reply and lets the action go. */
	void HandleReply(const FWebMessage& Reply);

	/** Fires On Timeout and lets the action go. */
	void HandleTimeout();

	/** The object whose game instance owns the bus. */
	TWeakObjectPtr<UObject> WorldContext;

	/** The request's message name. */
	FName MessageName;

	/** The request's payload. */
	FWebMessageValue Data;

	/** Seconds to wait; zero uses the project setting. */
	float TimeoutSeconds = 0.0f;

	/** Where the request stands. */
	EWebMessageRequestOutcome Outcome = EWebMessageRequestOutcome::Pending;
};
