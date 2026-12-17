#include "CodewrxGameClient.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/GameInstance.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UnrealToolkitLog.h"
#include "WebMessageBus.h"

const FName UCodewrxGameClient::CallMessage(TEXT("gameClient:call"));
const FName UCodewrxGameClient::ResultMessage(TEXT("gameClient:result"));
const FName UCodewrxGameClient::EventMessage(TEXT("gameClient:event"));

namespace CodewrxGameClientText
{
	/** The answer of a call made while the bridge cannot reach the page. */
	static const TCHAR* NoBusMessage = TEXT("The game is not connected to its page.");

	/** The answer of a call whose arguments are not a JSON array. */
	static const TCHAR* BadArgumentsMessage = TEXT("A call's arguments must be a JSON array.");

	/** The answer of a call still waiting when the game stopped. */
	static const TCHAR* StoppedMessage = TEXT("The game stopped before the page answered.");

	/** The answer when the page's result carries no result object. */
	static const TCHAR* NoAnswerMessage = TEXT("The page sent no answer.");

	/**
	 * Writes a JSON object as condensed text.
	 * @param Object The object.
	 * @return The text.
	 */
	static FString Serialize(const TSharedRef<FJsonObject>& Object)
	{
		FString Text;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text);
		FJsonSerializer::Serialize(Object, Writer);
		return Text;
	}

	/**
	 * Writes any JSON value as condensed text.
	 * @param Value The value, or null.
	 * @return The text; "null" for a null value.
	 */
	static FString SerializeValue(const TSharedPtr<FJsonValue>& Value)
	{
		if (!Value.IsValid() || Value->IsNull())
		{
			return TEXT("null");
		}
		FString Text;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text);
		FJsonSerializer::Serialize(Value.ToSharedRef(), FString(), Writer);
		return Text;
	}

	/**
	 * Reads a call's arguments.
	 * @param ArgumentsJson A JSON array, or empty for none.
	 * @param OutArguments The array's elements.
	 * @return False when the text is not a JSON array.
	 */
	static bool ParseArguments(const FString& ArgumentsJson, TArray<TSharedPtr<FJsonValue>>& OutArguments)
	{
		if (ArgumentsJson.TrimStartAndEnd().IsEmpty())
		{
			return true;
		}
		const TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(ArgumentsJson);
		return FJsonSerializer::Deserialize(Reader, OutArguments);
	}
}

UCodewrxGameClient* UCodewrxGameClient::Get(const UObject* WorldContextObject)
{
	if (WorldContextObject == nullptr)
	{
		return nullptr;
	}
	if (const UGameInstance* GameInstance = Cast<UGameInstance>(WorldContextObject))
	{
		return GameInstance->GetSubsystem<UCodewrxGameClient>();
	}
	const UWorld* World = GEngine != nullptr ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
	const UGameInstance* GameInstance = World != nullptr ? World->GetGameInstance() : nullptr;
	return GameInstance != nullptr ? GameInstance->GetSubsystem<UCodewrxGameClient>() : nullptr;
}

void UCodewrxGameClient::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	// The bus must be running first: the bridge subscribes on it.
	Bus = Collection.InitializeDependency<UWebMessageBus>();
	if (Bus == nullptr)
	{
		UE_LOG(LogUnrealToolkit, Warning, TEXT("CodewrxGameClient: no web message bus; Discord Game Client calls are answered notSent."));
		return;
	}
	ResultSubscription = Bus->SubscribeNative(ResultMessage, FWebMessageNativeHandler::CreateUObject(this, &UCodewrxGameClient::HandleResult));
	EventSubscription = Bus->SubscribeNative(EventMessage, FWebMessageNativeHandler::CreateUObject(this, &UCodewrxGameClient::HandleEvent));
}

void UCodewrxGameClient::Deinitialize()
{
	if (Bus != nullptr)
	{
		Bus->Unsubscribe(ResultSubscription);
		Bus->Unsubscribe(EventSubscription);
	}
	TMap<int32, FOnGameClientResult> StoppedCalls = MoveTemp(PendingCalls);
	PendingCalls.Reset();
	for (const TPair<int32, FOnGameClientResult>& StoppedCall : StoppedCalls)
	{
		AnswerNow(StoppedCall.Value, TEXT("notSent"), FString(), CodewrxGameClientText::StoppedMessage);
	}
	Bus = nullptr;
	Super::Deinitialize();
}

void UCodewrxGameClient::Call(const FString& Part, const FString& Method, const FString& ArgumentsJson, FOnGameClientResult Callback)
{
	if (Bus == nullptr)
	{
		AnswerNow(Callback, TEXT("notSent"), FString(), CodewrxGameClientText::NoBusMessage);
		return;
	}
	TArray<TSharedPtr<FJsonValue>> Arguments;
	if (!CodewrxGameClientText::ParseArguments(ArgumentsJson, Arguments))
	{
		AnswerNow(Callback, TEXT("refused"), TEXT("invalidRequest"), CodewrxGameClientText::BadArgumentsMessage);
		return;
	}
	const int32 CallId = NextCallId++;
	PendingCalls.Add(CallId, Callback);
	const TSharedRef<FJsonObject> CallObject = MakeShared<FJsonObject>();
	CallObject->SetNumberField(TEXT("callId"), CallId);
	CallObject->SetStringField(TEXT("part"), Part);
	CallObject->SetStringField(TEXT("method"), Method);
	CallObject->SetArrayField(TEXT("arguments"), Arguments);
	Bus->PostText(CallMessage, CodewrxGameClientText::Serialize(CallObject));
}

void UCodewrxGameClient::HandleResult(const FWebMessage& Message)
{
	const TSharedPtr<FJsonObject> Fields = ReadFields(Message);
	double CallIdNumber = 0;
	if (!Fields.IsValid() || !Fields->TryGetNumberField(TEXT("callId"), CallIdNumber))
	{
		return;
	}
	FOnGameClientResult Callback;
	if (!PendingCalls.RemoveAndCopyValue(static_cast<int32>(CallIdNumber), Callback))
	{
		return;
	}
	const TSharedPtr<FJsonObject>* ResultObject = nullptr;
	Fields->TryGetObjectField(TEXT("result"), ResultObject);
	Callback.ExecuteIfBound(ToResult(ResultObject != nullptr ? *ResultObject : nullptr));
}

void UCodewrxGameClient::HandleEvent(const FWebMessage& Message)
{
	const TSharedPtr<FJsonObject> Fields = ReadFields(Message);
	if (!Fields.IsValid())
	{
		return;
	}
	FString EventName;
	Fields->TryGetStringField(TEXT("name"), EventName);
	OnGameClientEvent.Broadcast(EventName, CodewrxGameClientText::SerializeValue(Fields->TryGetField(TEXT("data"))));
}

void UCodewrxGameClient::AnswerNow(const FOnGameClientResult& Callback, const FString& Status, const FString& Reason, const FString& Message)
{
	FGameClientResult Result;
	Result.Status = Status;
	Result.Reason = Reason;
	Result.Message = Message;
	Callback.ExecuteIfBound(Result);
}

TSharedPtr<FJsonObject> UCodewrxGameClient::ReadFields(const FWebMessage& Message)
{
	const TSharedRef<FJsonValue> Data = Message.Data.GetJsonValue();
	if (Data->Type == EJson::Object)
	{
		return Data->AsObject();
	}
	if (Data->Type != EJson::String)
	{
		return nullptr;
	}
	TSharedPtr<FJsonObject> Fields;
	const TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(Data->AsString());
	if (!FJsonSerializer::Deserialize(Reader, Fields))
	{
		UE_LOG(LogUnrealToolkit, Warning, TEXT("CodewrxGameClient: %s carried no JSON."), *Message.MessageName.ToString());
		return nullptr;
	}
	return Fields;
}

FGameClientResult UCodewrxGameClient::ToResult(const TSharedPtr<FJsonObject>& ResultObject)
{
	FGameClientResult Result;
	if (!ResultObject.IsValid())
	{
		Result.Status = TEXT("notSent");
		Result.Message = CodewrxGameClientText::NoAnswerMessage;
		return Result;
	}
	Result.Status = ResultObject->HasField(TEXT("status")) ? ResultObject->GetStringField(TEXT("status")) : TEXT("notSent");
	ResultObject->TryGetStringField(TEXT("reason"), Result.Reason);
	ResultObject->TryGetStringField(TEXT("message"), Result.Message);
	if (Result.IsOk())
	{
		Result.ValueJson = CodewrxGameClientText::SerializeValue(ResultObject->TryGetField(TEXT("value")));
	}
	return Result;
}
