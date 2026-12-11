// The loopback transport: every platform except Wasm (the editor, Play In Editor, desktop builds). It plays the host page:
// posts are written to the log, the handshake is answered at once, and the console command
//   WebMessageBus.Inject <MessageName> <json>
// delivers an inbound message, so Blueprints and C++ that use the bus are testable without a browser.

#if !PLATFORM_WASM

#include "Dom/JsonObject.h"
#include "HAL/IConsoleManager.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UnrealToolkitLog.h"
#include "WebMessageBus.h"
#include "WebMessageTransport.h"

namespace UnrealToolkit::Loopback
{
	/** Writer that emits JSON with no whitespace. */
	using FCondensedWriterFactory = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>;

	/**
	 * Queues one inbound envelope, as the page shim does on Wasm.
	 * @param MessageName The message name.
	 * @param Data The payload; null for none.
	 */
	static void QueueInbound(const FString& MessageName, const TSharedPtr<FJsonValue>& Data)
	{
		const TSharedRef<FJsonObject> Envelope = MakeShared<FJsonObject>();
		Envelope->SetStringField(TEXT("message"), MessageName);
		if (Data.IsValid())
		{
			Envelope->SetField(TEXT("data"), Data);
		}
		FString JsonText;
		FJsonSerializer::Serialize(Envelope, FCondensedWriterFactory::Create(&JsonText));
		const FTCHARToUTF8 JsonUtf8(*JsonText, JsonText.Len());
		InboundQueue::PushCopy(JsonUtf8.Get(), JsonUtf8.Length());
	}

	/**
	 * Handles WebMessageBus.Inject <MessageName> <json>: the JSON is everything after the name (spaces allowed); no JSON
	 * means no payload.
	 */
	static void HandleInjectCommand(const TArray<FString>& Arguments)
	{
		if (Arguments.IsEmpty())
		{
			UE_LOG(LogUnrealToolkit, Warning, TEXT("Usage: WebMessageBus.Inject <MessageName> <json>, for example WebMessageBus.Inject test:echo {\"value\":1}"));
			return;
		}
		const FString& MessageName = Arguments[0];
		TArray<FString> JsonParts(Arguments);
		JsonParts.RemoveAt(0);
		const FString JsonText = FString::Join(JsonParts, TEXT(" "));

		FWebMessageValue Data;
		if (!JsonText.IsEmpty() && !FWebMessageValue::FromJsonString(JsonText, Data))
		{
			UE_LOG(LogUnrealToolkit, Error, TEXT("WebMessageBus.Inject %s: the payload is not valid JSON: %s"), *MessageName, *JsonText);
			return;
		}
		UE_LOG(LogUnrealToolkit, Log, TEXT("Injected %s %s"), *MessageName, *Data.ToJsonString());
		QueueInbound(MessageName, Data.IsNull() ? nullptr : Data.GetJsonValue().ToSharedPtr());
	}

	/** The console command that feeds the loopback. */
	static FAutoConsoleCommand InjectCommand(
		TEXT("WebMessageBus.Inject"),
		TEXT("Delivers an inbound web message as if the host page posted it: WebMessageBus.Inject <MessageName> <json>"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&HandleInjectCommand));

	/** Writes one outbound envelope of a batch to the log. */
	static void LogPostedEnvelope(const TSharedPtr<FJsonValue>& EnvelopeValue)
	{
		const TSharedPtr<FJsonObject>* Envelope = nullptr;
		if (!EnvelopeValue.IsValid() || !EnvelopeValue->TryGetObject(Envelope))
		{
			return;
		}
		const FString MessageName = (*Envelope)->GetStringField(TEXT("message"));
		const FString DataText = FWebMessageValue((*Envelope)->TryGetField(TEXT("data"))).ToJsonString();
		const TArray<TSharedPtr<FJsonValue>>* BinaryRange = nullptr;
		const int32 ByteCount = (*Envelope)->TryGetArrayField(TEXT("binaryRange"), BinaryRange) && BinaryRange->Num() == 2 ? int32((*BinaryRange)[1]->AsNumber()) : 0;
		double ReplyTo = 0.0;
		(*Envelope)->TryGetNumberField(TEXT("replyTo"), ReplyTo);
		UE_LOG(LogUnrealToolkit, Log, TEXT("Posted %s %s (%d bytes%s)"), *MessageName, *DataText, ByteCount,
			ReplyTo > 0.0 ? *FString::Printf(TEXT(", reply to request %d"), int32(ReplyTo)) : TEXT(""));
	}
}

/** The loopback transport: logs posts and answers the handshake like a host page would. */
class FWebMessageTransportLoopback final : public IWebMessageTransport
{
public:
	virtual void Install(const FWebMessageTransportOptions& Options) override
	{
		// The page shim posts bridge:ready when it is listening, and the host answers bridge:hello
		UE_LOG(LogUnrealToolkit, Log, TEXT("Posted %s {\"protocol\":%d} (loopback host answers %s)"), UnrealToolkit::Wire::Ready, UWebMessageBus::ProtocolVersion, UnrealToolkit::Wire::Hello);
		const TSharedRef<FJsonObject> HelloData = MakeShared<FJsonObject>();
		HelloData->SetNumberField(TEXT("protocol"), UWebMessageBus::ProtocolVersion);
		UnrealToolkit::Loopback::QueueInbound(UnrealToolkit::Wire::Hello, MakeShared<FJsonValueObject>(HelloData));
	}

	virtual void Flush(FWebMessageOutboundBatch&& Batch) override
	{
		const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Batch.JsonUtf8.GetData()), Batch.JsonUtf8.Num());
		const FString JsonText(Converted.Length(), Converted.Get());
		TArray<TSharedPtr<FJsonValue>> Envelopes;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<TCHAR>::Create(JsonText), Envelopes))
		{
			UE_LOG(LogUnrealToolkit, Error, TEXT("Loopback could not read an outbound batch of %d messages"), Batch.MessageCount);
			return;
		}
		for (const TSharedPtr<FJsonValue>& Envelope : Envelopes)
		{
			UnrealToolkit::Loopback::LogPostedEnvelope(Envelope);
		}
	}

	virtual void SetPointerLockWanted(bool bWanted) override
	{
		UE_LOG(LogUnrealToolkit, Log, TEXT("Pointer lock %s (loopback: no page to apply it to)"), bWanted ? TEXT("wanted") : TEXT("released"));
	}

	virtual const TCHAR* GetName() const override
	{
		return TEXT("Loopback");
	}
};

TUniquePtr<IWebMessageTransport> CreatePlatformWebMessageTransport()
{
	return MakeUnique<FWebMessageTransportLoopback>();
}

#endif // !PLATFORM_WASM
