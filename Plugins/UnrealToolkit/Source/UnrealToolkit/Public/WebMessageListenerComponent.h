// A component that receives one named web message, for designers who prefer a component to a Subscribe call.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "WebMessageTypes.h"
#include "WebMessageListenerComponent.generated.h"

/**
 * Receives every message named MessageName from the host page while its actor is in play: it subscribes on BeginPlay and
 * unsubscribes on EndPlay, so it re-subscribes by itself when a level change spawns its actor again.
 */
UCLASS(ClassGroup = (Web), meta = (BlueprintSpawnableComponent))
class UNREALTOOLKIT_API UWebMessageListenerComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UWebMessageListenerComponent();

	/** The message name to receive, for example game:pause. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Web Message Bus")
	FName MessageName;

	/** Raised for every message named MessageName between BeginPlay and EndPlay. */
	UPROPERTY(BlueprintAssignable, Category = "Web Message Bus")
	FOnWebMessageEvent OnMessage;

	/** C++ twin of OnMessage, raised right after it. */
	FWebMessageNativeEvent OnMessageNative;

	/** @return True while the component is subscribed to the bus. */
	bool IsListening() const { return Subscription.IsValid(); }

protected:
	/** Subscribes to MessageName. */
	virtual void BeginPlay() override;

	/** Unsubscribes. */
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	/** Raises the events for one received message. */
	void HandleMessage(const FWebMessage& Message);

	/** The live subscription; invalid outside play. */
	FWebMessageSubscription Subscription;
};
