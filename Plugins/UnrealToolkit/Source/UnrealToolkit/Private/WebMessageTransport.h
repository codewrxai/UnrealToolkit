// The transport layer under UWebMessageBus: how serialized messages leave the game and how raw inbound messages wait for
// the game thread. Two transports implement it, chosen at compile time: the Wasm transport (PLATFORM_WASM, the browser
// page shim) and the loopback transport (every other platform, with the WebMessageBus.Inject console command).

#pragma once

#include "CoreMinimal.h"

/** Names and fields of the wire contract (src/messaging/protocol.ts in the web templates). */
namespace UnrealToolkit::Wire
{
	/** Tag every bridge envelope carries, so unrelated window messages are ignored. */
	inline constexpr const TCHAR* SourceTag = TEXT("eventbus");

	/** Game to host: the game side is listening. Data: { protocol }. */
	inline constexpr const TCHAR* Ready = TEXT("bridge:ready");

	/** Host to game: the host accepts the game. Data: { protocol }. */
	inline constexpr const TCHAR* Hello = TEXT("bridge:hello");

	/** Host to game: open another level of the running game. Data: { level }. */
	inline constexpr const TCHAR* OpenLevel = TEXT("bridge:open-level");

	/** Game to host: a level finished loading. Data: { level }. */
	inline constexpr const TCHAR* LevelChanged = TEXT("bridge:level-changed");

	/** Host to game: whether the game may hold the pointer. Data: { wanted }. */
	inline constexpr const TCHAR* PointerLock = TEXT("bridge:pointer-lock");

	/** Host to game, development builds only: a request for frame statistics. */
	inline constexpr const TCHAR* DebugStats = TEXT("debug:stats");
}

/**
 * Every message posted during one frame, serialized once. The JSON array holds the envelopes in posting order; an
 * envelope that carries bytes names its slice of Binary with "binaryRange": [offset, length].
 */
struct FWebMessageOutboundBatch
{
	/** UTF-8 bytes of the JSON array of envelopes, without a terminator. */
	TArray<uint8> JsonUtf8;

	/** The binary payloads of the batch, back to back. */
	TArray<uint8> Binary;

	/** Number of envelopes in the array. */
	int32 MessageCount = 0;
};

/** What the page side needs to know when it is installed. */
struct FWebMessageTransportOptions
{
	/** Origins the page side accepts messages from and posts to, already filtered by the build rule. */
	TArray<FString> AllowedOrigins;

	/** Forward the page's ue-progress, ue-ready, ue-exit and ue-error events to the host. */
	bool bForwardLoadEvents = true;
};

/** One way of moving serialized messages between the game and the page that embeds it. */
class IWebMessageTransport
{
public:
	virtual ~IWebMessageTransport() = default;

	/**
	 * Installs the page side once (the Wasm shim, or the loopback host). Game thread.
	 * The page side posts bridge:ready when it is listening.
	 * @param Options Allowed origins and load-event forwarding.
	 */
	virtual void Install(const FWebMessageTransportOptions& Options) = 0;

	/**
	 * Sends one frame's batch. Takes ownership of the batch; never blocks the game thread. Game thread.
	 * @param Batch The serialized envelopes.
	 */
	virtual void Flush(FWebMessageOutboundBatch&& Batch) = 0;

	/**
	 * Lets the page take the pointer (true) or makes it release the pointer (false), for in-game menus. Game thread.
	 * @param bWanted Whether the game wants pointer lock.
	 */
	virtual void SetPointerLockWanted(bool bWanted) = 0;

	/** @return A short name for logs, for example Wasm or Loopback. */
	virtual const TCHAR* GetName() const = 0;
};

/** @return The transport of the platform this module was compiled for. */
TUniquePtr<IWebMessageTransport> CreatePlatformWebMessageTransport();

/** One raw inbound message: the UTF-8 JSON of its envelope (without binary) and the bytes sent beside it. */
struct FWebMessageInboundPacket
{
	/** UTF-8 JSON of the envelope: message, and optionally data, requestId and replyTo. */
	TArray<uint8> JsonUtf8;

	/** Raw bytes sent beside the payload; empty when there are none. */
	TArray<uint8> Binary;
};

/**
 * The process-wide inbound queue. Any thread pushes (the browser's main thread on Wasm), the game thread drains. It lives
 * outside the bus, so messages that arrive before the bus exists wait for it. Pushing is lock-free and never uses the
 * engine's allocator, because on Wasm the browser's main thread calls it.
 */
namespace UnrealToolkit::InboundQueue
{
	/**
	 * Reserves one block for a message of PayloadSize bytes (JSON, then binary).
	 * @return The payload address to fill, or null when out of memory.
	 */
	void* AllocatePayload(SIZE_T PayloadSize);

	/**
	 * Queues a block filled after AllocatePayload. Takes ownership of the block.
	 * @param Payload The address AllocatePayload returned.
	 * @param JsonLength Bytes of JSON at the start of the payload.
	 * @param TotalLength Bytes of the whole payload: JSON plus binary.
	 */
	void PushPayload(void* Payload, uint32 JsonLength, uint32 TotalLength);

	/** Copies an envelope's JSON (and optional bytes) into a new block and queues it. Any thread. */
	void PushCopy(const ANSICHAR* JsonUtf8, uint32 JsonLength, const uint8* Binary = nullptr, uint32 BinaryLength = 0);

	/** Moves every queued message, oldest first, into OutPackets. Game thread. */
	void Drain(TArray<FWebMessageInboundPacket>& OutPackets);

	/** Drops every queued message. Used by tests to start from an empty queue. */
	void Discard();
}
