#include "WebMessageListenerComponent.h"

#include "UnrealToolkitLog.h"
#include "WebMessageBus.h"

UWebMessageListenerComponent::UWebMessageListenerComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UWebMessageListenerComponent::BeginPlay()
{
	Super::BeginPlay();
	UWebMessageBus* Bus = UWebMessageBus::Get(this);
	if (Bus == nullptr || MessageName.IsNone())
	{
		UE_LOG(LogUnrealToolkit, Warning, TEXT("%s: not listening (%s)"), *GetPathName(),
			MessageName.IsNone() ? TEXT("Message Name is empty") : TEXT("no web message bus in this world"));
		return;
	}
	Subscription = Bus->SubscribeNative(MessageName, FWebMessageNativeHandler::CreateUObject(this, &UWebMessageListenerComponent::HandleMessage));
}

void UWebMessageListenerComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (Subscription.IsValid())
	{
		if (UWebMessageBus* Bus = UWebMessageBus::Get(this))
		{
			Bus->Unsubscribe(Subscription);
		}
		Subscription = FWebMessageSubscription();
	}
	Super::EndPlay(EndPlayReason);
}

void UWebMessageListenerComponent::HandleMessage(const FWebMessage& Message)
{
	OnMessage.Broadcast(Message);
	OnMessageNative.Broadcast(Message);
}
