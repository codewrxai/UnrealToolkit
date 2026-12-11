#include "WebMessageRequestAction.h"

#include "UnrealToolkitLog.h"
#include "WebMessageBus.h"

UWebMessageRequestAction* UWebMessageRequestAction::RequestMessage(UObject* WorldContextObject, FName MessageName, FWebMessageValue Data, float TimeoutSeconds)
{
	UWebMessageRequestAction* Action = NewObject<UWebMessageRequestAction>();
	Action->WorldContext = WorldContextObject;
	Action->MessageName = MessageName;
	Action->Data = MoveTemp(Data);
	Action->TimeoutSeconds = TimeoutSeconds;
	Action->RegisterWithGameInstance(WorldContextObject);
	return Action;
}

void UWebMessageRequestAction::Activate()
{
	UWebMessageBus* Bus = UWebMessageBus::Get(WorldContext.Get());
	if (Bus == nullptr)
	{
		UE_LOG(LogUnrealToolkit, Warning, TEXT("Request Message %s: no web message bus (is a game running?)"), *MessageName.ToString());
		HandleTimeout();
		return;
	}
	Bus->SendRequest(MessageName, Data, TimeoutSeconds,
		FWebMessageNativeHandler::CreateUObject(this, &UWebMessageRequestAction::HandleReply),
		FSimpleDelegate::CreateUObject(this, &UWebMessageRequestAction::HandleTimeout));
}

void UWebMessageRequestAction::HandleReply(const FWebMessage& Reply)
{
	Outcome = EWebMessageRequestOutcome::Replied;
	OnReply.Broadcast(Reply);
	SetReadyToDestroy();
}

void UWebMessageRequestAction::HandleTimeout()
{
	Outcome = EWebMessageRequestOutcome::TimedOut;
	FWebMessage TimedOutRequest;
	TimedOutRequest.MessageName = MessageName;
	OnTimeout.Broadcast(TimedOutRequest);
	SetReadyToDestroy();
}
