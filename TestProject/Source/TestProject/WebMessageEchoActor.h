// The test project's echo actor: answers the bridge's test messages through the same API Blueprints use.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "WebMessageTypes.h"
#include "WebMessageEchoActor.generated.h"

/**
 * Answers the host page's test messages, so the bridge can be proven end to end in every level:
 *   test:echo  - posts test:echo back with the same data and bytes (a request is answered with Reply instead).
 *   demo:ping  - answers { pong: true }.
 *   test:burst - { count } posts count messages named test:burst-item, { index, count }, in one frame.
 * It subscribes with the Blueprint-callable Subscribe node and UFUNCTION handlers, exactly as a Blueprint graph would.
 */
UCLASS()
class TESTPROJECT_API AWebMessageEchoActor : public AActor
{
	GENERATED_BODY()

public:
	AWebMessageEchoActor();

protected:
	/** Subscribes to the test messages. */
	virtual void BeginPlay() override;

	/** Unsubscribes. */
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	/** Most test:burst-item messages one test:burst may ask for. */
	static constexpr int32 MaxBurstCount = 100000;

	/** Echoes test:echo. */
	UFUNCTION()
	void HandleEcho(const FWebMessage& Message);

	/** Answers demo:ping. */
	UFUNCTION()
	void HandlePing(const FWebMessage& Message);

	/** Posts a burst of messages in one frame. */
	UFUNCTION()
	void HandleBurst(const FWebMessage& Message);

	/** Subscribes HandlerName to MessageName through the Blueprint-callable Subscribe node. */
	void SubscribeHandler(class UWebMessageBus& Bus, FName MessageName, FName HandlerName);

	/** The live subscriptions, removed at EndPlay. */
	TArray<FWebMessageSubscription> Subscriptions;
};
