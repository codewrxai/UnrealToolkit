#include "WebMessageEchoActor.h"

#include "Components/SceneComponent.h"
#include "WebMessageBus.h"

DEFINE_LOG_CATEGORY_STATIC(LogWebMessageEcho, Log, All);

AWebMessageEchoActor::AWebMessageEchoActor()
{
	PrimaryActorTick.bCanEverTick = false;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void AWebMessageEchoActor::BeginPlay()
{
	Super::BeginPlay();
	UWebMessageBus* Bus = UWebMessageBus::Get(this);
	if (Bus == nullptr)
	{
		UE_LOG(LogWebMessageEcho, Warning, TEXT("No web message bus: the echo actor stays silent"));
		return;
	}
	SubscribeHandler(*Bus, TEXT("test:echo"), GET_FUNCTION_NAME_CHECKED(AWebMessageEchoActor, HandleEcho));
	SubscribeHandler(*Bus, TEXT("demo:ping"), GET_FUNCTION_NAME_CHECKED(AWebMessageEchoActor, HandlePing));
	SubscribeHandler(*Bus, TEXT("test:burst"), GET_FUNCTION_NAME_CHECKED(AWebMessageEchoActor, HandleBurst));
	UE_LOG(LogWebMessageEcho, Log, TEXT("Echo actor listening in %s (host connected: %s)"), *GetWorld()->GetMapName(), Bus->IsHostConnected() ? TEXT("yes") : TEXT("no"));
}

void AWebMessageEchoActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UWebMessageBus* Bus = UWebMessageBus::Get(this))
	{
		for (const FWebMessageSubscription& Subscription : Subscriptions)
		{
			Bus->Unsubscribe(Subscription);
		}
	}
	Subscriptions.Reset();
	Super::EndPlay(EndPlayReason);
}

void AWebMessageEchoActor::SubscribeHandler(UWebMessageBus& Bus, FName MessageName, FName HandlerName)
{
	FOnWebMessage Handler;
	Handler.BindUFunction(this, HandlerName);
	Subscriptions.Add(Bus.Subscribe(MessageName, Handler));
}

void AWebMessageEchoActor::HandleEcho(const FWebMessage& Message)
{
	UWebMessageBus* Bus = UWebMessageBus::Get(this);
	if (Bus == nullptr)
	{
		return;
	}
	if (Message.IsRequest())
	{
		Bus->Reply(Message, Message.Data);
	}
	else if (Message.Bytes.Num() > 0)
	{
		Bus->PostBytes(Message.MessageName, Message.Data, Message.Bytes);
	}
	else
	{
		Bus->PostMessage(Message.MessageName, Message.Data);
	}
	UE_LOG(LogWebMessageEcho, Log, TEXT("Echo answered %s with %s (%d bytes)"), *Message.MessageName.ToString(), *Message.Data.ToJsonString(), Message.Bytes.Num());
}

void AWebMessageEchoActor::HandlePing(const FWebMessage& Message)
{
	UWebMessageBus* Bus = UWebMessageBus::Get(this);
	if (Bus == nullptr)
	{
		return;
	}
	TMap<FString, FWebMessageValue> Pong;
	Pong.Add(TEXT("pong"), FWebMessageValue::FromBoolean(true));
	const FWebMessageValue Answer = FWebMessageValue::FromObject(Pong);
	if (Message.IsRequest())
	{
		Bus->Reply(Message, Answer);
		return;
	}
	Bus->PostMessage(Message.MessageName, Answer);
}

void AWebMessageEchoActor::HandleBurst(const FWebMessage& Message)
{
	UWebMessageBus* Bus = UWebMessageBus::Get(this);
	if (Bus == nullptr)
	{
		return;
	}
	const double RequestedCount = UWebMessageValueLibrary::AsNumber(UWebMessageValueLibrary::GetField(Message.Data, TEXT("count")));
	const int32 BurstCount = FMath::Clamp(FMath::FloorToInt32(RequestedCount), 0, MaxBurstCount);
	const FWebMessageValue CountValue = FWebMessageValue::FromNumber(BurstCount);
	for (int32 Index = 0; Index < BurstCount; ++Index)
	{
		TMap<FString, FWebMessageValue> Item;
		Item.Add(TEXT("index"), FWebMessageValue::FromNumber(Index));
		Item.Add(TEXT("count"), CountValue);
		Bus->PostMessage(TEXT("test:burst-item"), FWebMessageValue::FromObject(Item));
	}
	UE_LOG(LogWebMessageEcho, Log, TEXT("Burst of %d test:burst-item messages posted in one frame"), BurstCount);
}
