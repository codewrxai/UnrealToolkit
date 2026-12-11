// UWebMessageBus: the Blueprint and C++ API of the web message bridge between the game and the page that embeds it.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "WebMessageTypes.h"
#include "WebMessageBus.generated.h"

// Windows headers define PostMessage as a macro (PostMessageW); the bus's PostMessage node must keep its name
#ifdef PostMessage
#undef PostMessage
#endif

class IWebMessageTransport;
struct FWebMessageInboundPacket;

/**
 * The game side of the web message bridge, one per game instance, so it and every subscription survive level changes.
 *
 * Outbound: every post of a frame goes into one batch, serialized once to UTF-8 at the end of the frame and handed to the
 * transport without waiting. Inbound: the transport queues raw messages from any thread; the bus drains the queue at the
 * start of the frame and calls the subscribers of each message's name. On Wasm the transport is the browser page shim; on
 * every other platform it is a loopback that logs posts and takes inbound messages from the console command
 * WebMessageBus.Inject <MessageName> <json>.
 *
 * The bus answers bridge:open-level itself (levels in the cooked map list only) and posts bridge:level-changed after every
 * map load. The page can never call a Blueprint function by name: it can only post messages the game subscribed to.
 */
UCLASS()
class UNREALTOOLKIT_API UWebMessageBus : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	/** Version of the bridge handshake, posted with bridge:ready and expected in bridge:hello. */
	static constexpr int32 ProtocolVersion = 1;

	/**
	 * Returns the bus of the game instance that owns WorldContextObject.
	 * @param WorldContextObject Any object in a game world, or the game instance itself.
	 * @return The bus, or null outside a game (for example in the editor without Play In Editor).
	 */
	static UWebMessageBus* Get(const UObject* WorldContextObject);

	/** Starts the bus: hooks the frame start and end, map loads, and the platform transport. */
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;

	/** Stops the bus: flushes what is left, times out pending requests and unhooks everything. */
	virtual void Deinitialize() override;

	/** Posts a message with any value to the host page. Sent at the end of the frame, with the frame's other posts. */
	UFUNCTION(BlueprintCallable, Category = "Web Message Bus")
	void PostMessage(FName MessageName, FWebMessageValue Data);

	/** Posts a message whose payload is one piece of text. */
	UFUNCTION(BlueprintCallable, Category = "Web Message Bus")
	void PostText(FName MessageName, const FString& Text);

	/** Posts a message whose payload is one number. */
	UFUNCTION(BlueprintCallable, Category = "Web Message Bus")
	void PostNumber(FName MessageName, double Number);

	/** Posts a message whose payload is one boolean. */
	UFUNCTION(BlueprintCallable, Category = "Web Message Bus")
	void PostBoolean(FName MessageName, bool bBoolean);

	/** Posts any Blueprint or C++ struct (wildcard pin) as a JSON object, one field per property. */
	UFUNCTION(BlueprintCallable, CustomThunk, Category = "Web Message Bus", meta = (CustomStructureParam = "Struct"))
	void PostStruct(FName MessageName, const int32& Struct);
	DECLARE_FUNCTION(execPostStruct);

	/** Posts raw bytes beside a value. The page receives them as an ArrayBuffer, never as text. */
	UFUNCTION(BlueprintCallable, Category = "Web Message Bus")
	void PostBytes(FName MessageName, FWebMessageValue Data, const TArray<uint8>& Bytes);

	/**
	 * Calls Handler for every message named MessageName, until Unsubscribe.
	 * @return The handle to pass to Unsubscribe.
	 */
	UFUNCTION(BlueprintCallable, Category = "Web Message Bus")
	FWebMessageSubscription Subscribe(FName MessageName, FOnWebMessage Handler);

	/** Stops the subscription Subscribe returned. Unknown or already removed handles are ignored. */
	UFUNCTION(BlueprintCallable, Category = "Web Message Bus")
	void Unsubscribe(FWebMessageSubscription Subscription);

	/** Answers a request from the host (a received message whose Request Id is set) with Data. */
	UFUNCTION(BlueprintCallable, Category = "Web Message Bus")
	void Reply(const FWebMessage& Request, FWebMessageValue Data);

	/** @return True once the host page answered the handshake (bridge:hello). */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus")
	bool IsHostConnected() const;

	/** Lets the page take the pointer (true) or makes it release the pointer (false), for in-game menus. */
	UFUNCTION(BlueprintCallable, Category = "Web Message Bus")
	void SetPointerLockWanted(bool bWanted);

	/** Raised once the host page answered the handshake. */
	UPROPERTY(BlueprintAssignable, Category = "Web Message Bus")
	FOnWebMessageHostConnected OnHostConnected;

	/** C++: calls Handler for every message named MessageName, until Unsubscribe. */
	FWebMessageSubscription SubscribeNative(FName MessageName, FWebMessageNativeHandler Handler);

	/** C++: posts a struct as a JSON object. */
	void PostStructValue(FName MessageName, const UStruct* StructType, const void* StructData);

	/** C++: posts a USTRUCT as a JSON object. */
	template <typename TStruct>
	void PostStructValue(FName MessageName, const TStruct& Struct)
	{
		PostStructValue(MessageName, TStruct::StaticStruct(), &Struct);
	}

	/**
	 * C++: posts a request and calls OnReply with the host's answer, or OnTimeout when none arrives in time.
	 * @param MessageName The request's message name.
	 * @param Data The request's payload.
	 * @param TimeoutSeconds Seconds to wait; zero or less uses the project setting.
	 * @param OnReply Called once with the reply.
	 * @param OnTimeout Called once when no reply arrived in time (or the bus stopped).
	 * @return The request id.
	 */
	int32 SendRequest(FName MessageName, FWebMessageValue Data, float TimeoutSeconds, FWebMessageNativeHandler OnReply, FSimpleDelegate OnTimeout);

	/** C++: forgets a pending request; neither of its callbacks is called. */
	void CancelRequest(int32 RequestId);

	/** Delivers every queued inbound message to its subscribers. Called at the start of each frame. */
	void DrainInbound();

	/** Serializes this frame's posts once and hands them to the transport. Called at the end of each frame. */
	void FlushOutbound();

	/**
	 * Times out every pending request whose deadline passed. Called at the start of each frame.
	 * @param NowSeconds The current time, FPlatformTime::Seconds().
	 */
	void ExpireRequests(double NowSeconds);

	/**
	 * Posts bridge:level-changed for a loaded level. Called after every map load of this game instance.
	 * @param LevelPath The level's package path, for example /Game/Maps/Lvl_Test02.
	 */
	void NotifyLevelLoaded(const FString& LevelPath);

	/**
	 * @param LevelPath A level package path, for example /Game/Maps/Lvl_Test02 (an object path is accepted too).
	 * @return True when the level is in the project's cooked map list (MapsToCook, or the start-up map) and exists.
	 */
	static bool IsLevelOpenable(const FString& LevelPath);

	/** @return The project's cooked map list: MapsToCook from the packaging settings plus the game's start-up map. */
	static TArray<FString> GetCookedLevels();

	/** Replaces the platform transport, so tests can capture flushes. Null restores the platform transport. */
	void SetTransportForTesting(IWebMessageTransport* Transport);

	/** Replaces how a level is opened, so tests can observe bridge:open-level without travelling. Unset restores OpenLevel. */
	void SetLevelOpenerForTesting(TFunction<void(const FString&)> LevelOpener);

private:
	/** One post waiting for the end of the frame. */
	struct FPendingPost
	{
		/** The message name. */
		FName MessageName;
		/** The payload; null when the message carries none. */
		TSharedPtr<FJsonValue> Data;
		/** Bytes sent beside the payload. */
		TArray<uint8> Bytes;
		/** Set on a request the game sends. */
		int32 RequestId = 0;
		/** Set on a reply: the host's request id. */
		int32 ReplyTo = 0;
	};

	/** One subscriber of one message name. Exactly one of the two handlers is bound. */
	struct FSubscriber
	{
		/** The id its FWebMessageSubscription carries. */
		int64 SubscriptionId = 0;
		/** The handler of a Blueprint Subscribe call. */
		FOnWebMessage BlueprintHandler;
		/** The handler of a C++ SubscribeNative call. */
		FWebMessageNativeHandler NativeHandler;
	};

	/** One request waiting for the host's reply. */
	struct FPendingRequest
	{
		/** When the request times out, FPlatformTime::Seconds(). */
		double DeadlineSeconds = 0.0;
		/** Called once with the reply. */
		FWebMessageNativeHandler OnReply;
		/** Called once when no reply arrived in time. */
		FSimpleDelegate OnTimeout;
	};

	/** Appends one post to this frame's batch. */
	void EnqueuePost(FName MessageName, const FWebMessageValue& Data, TArray<uint8> Bytes, int32 RequestId, int32 ReplyTo);

	/** Adds a subscriber and returns its handle. */
	FWebMessageSubscription AddSubscriber(FName MessageName, FSubscriber&& Subscriber);

	/** Decodes one raw inbound packet; false (with a warning) when it is not a valid envelope. */
	bool DecodePacket(const FWebMessageInboundPacket& Packet, FWebMessage& OutMessage) const;

	/** Routes one decoded message: replies, the handshake, bridge requests, then the subscribers of its name. */
	void DispatchMessage(const FWebMessage& Message);

	/** Calls every subscriber of the message's name, once each. */
	void CallSubscribers(const FWebMessage& Message);

	/** Completes the pending request a reply answers. */
	void CompleteRequest(const FWebMessage& Reply);

	/** Handles bridge:hello: marks the host connected and raises OnHostConnected once. */
	void HandleHostHello();

	/** Handles bridge:open-level: opens a cooked level, or refuses it. */
	void HandleOpenLevelRequest(const FWebMessage& Message);

	/** Answers the development-only debug:stats request. */
	void HandleStatsRequest(const FWebMessage& Message);

	/** Map-load hook: posts bridge:level-changed for maps of this game instance. */
	void HandlePostLoadMap(UWorld* LoadedWorld);

	/** Frame-start hook. */
	void HandleBeginFrame();

	/** Frame-end hook. */
	void HandleEndFrame();

	/** @return The transport in use: the testing override or the platform transport. */
	IWebMessageTransport& GetTransport() const;

	/** This frame's posts, in order. */
	TArray<FPendingPost> PendingPosts;

	/** Subscribers by message name. */
	TMap<FName, TArray<FSubscriber>> SubscribersByName;

	/** Pending requests by request id. */
	TMap<int32, FPendingRequest> PendingRequests;

	/** The id the next subscription gets. */
	int64 NextSubscriptionId = 1;

	/** The id the next request gets. JavaScript numbers carry it exactly. */
	int32 NextRequestId = 1;

	/** True once the host answered the handshake. */
	bool bHostConnected = false;

	/** Testing override of the transport; null in a game. */
	IWebMessageTransport* TransportOverride = nullptr;

	/** Testing override of level opening; unset in a game. */
	TFunction<void(const FString&)> LevelOpenerOverride;

	/** Engine hooks, removed in Deinitialize. */
	FDelegateHandle BeginFrameHandle;
	FDelegateHandle EndFrameHandle;
	FDelegateHandle PostLoadMapHandle;
};
