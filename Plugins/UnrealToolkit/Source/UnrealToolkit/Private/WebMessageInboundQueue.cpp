// The lock-free inbound queue (WebMessageTransport.h). Producers push onto an atomic stack; the game thread takes the
// whole stack at once and reverses it, which gives first-in, first-out order without locks or ABA hazards.

#include "WebMessageTransport.h"

#include <atomic>
#include <stdlib.h>
#include <string.h>

namespace UnrealToolkit::InboundQueue
{
	/** Header placed in front of every payload, in the same block. */
	struct FNode
	{
		/** The node pushed before this one (newer to older). */
		FNode* Next;

		/** Bytes of JSON at the start of the payload. */
		uint32 JsonLength;

		/** Bytes of JSON plus binary. */
		uint32 TotalLength;
	};

	/** The newest queued node. C malloc and free are used because the browser's main thread pushes on Wasm. */
	static std::atomic<FNode*> GNewestNode{ nullptr };

	/** @return The header of the block whose payload starts at Payload. */
	static FNode* NodeFromPayload(void* Payload)
	{
		return reinterpret_cast<FNode*>(static_cast<uint8*>(Payload) - sizeof(FNode));
	}

	/** @return The payload that follows Node's header. */
	static uint8* PayloadFromNode(FNode* Node)
	{
		return reinterpret_cast<uint8*>(Node) + sizeof(FNode);
	}

	/** Takes every queued node at once and returns them oldest first. */
	static FNode* TakeAllOldestFirst()
	{
		FNode* NewestFirst = GNewestNode.exchange(nullptr, std::memory_order_acquire);
		FNode* OldestFirst = nullptr;
		while (NewestFirst != nullptr)
		{
			FNode* Following = NewestFirst->Next;
			NewestFirst->Next = OldestFirst;
			OldestFirst = NewestFirst;
			NewestFirst = Following;
		}
		return OldestFirst;
	}

	void* AllocatePayload(SIZE_T PayloadSize)
	{
		FNode* Node = static_cast<FNode*>(malloc(sizeof(FNode) + PayloadSize));
		if (Node == nullptr)
		{
			return nullptr;
		}
		Node->Next = nullptr;
		Node->JsonLength = 0;
		Node->TotalLength = 0;
		return PayloadFromNode(Node);
	}

	void PushPayload(void* Payload, uint32 JsonLength, uint32 TotalLength)
	{
		if (Payload == nullptr)
		{
			return;
		}
		FNode* Node = NodeFromPayload(Payload);
		Node->JsonLength = FMath::Min(JsonLength, TotalLength);
		Node->TotalLength = TotalLength;
		Node->Next = GNewestNode.load(std::memory_order_relaxed);
		while (!GNewestNode.compare_exchange_weak(Node->Next, Node, std::memory_order_release, std::memory_order_relaxed))
		{
		}
	}

	void PushCopy(const ANSICHAR* JsonUtf8, uint32 JsonLength, const uint8* Binary, uint32 BinaryLength)
	{
		const uint32 TotalLength = JsonLength + BinaryLength;
		uint8* Payload = static_cast<uint8*>(AllocatePayload(TotalLength));
		if (Payload == nullptr)
		{
			return;
		}
		memcpy(Payload, JsonUtf8, JsonLength);
		if (Binary != nullptr && BinaryLength > 0)
		{
			memcpy(Payload + JsonLength, Binary, BinaryLength);
		}
		PushPayload(Payload, JsonLength, TotalLength);
	}

	void Drain(TArray<FWebMessageInboundPacket>& OutPackets)
	{
		FNode* Node = TakeAllOldestFirst();
		while (Node != nullptr)
		{
			FNode* Following = Node->Next;
			const uint8* Payload = PayloadFromNode(Node);
			FWebMessageInboundPacket& Packet = OutPackets.AddDefaulted_GetRef();
			Packet.JsonUtf8.Append(Payload, Node->JsonLength);
			Packet.Binary.Append(Payload + Node->JsonLength, Node->TotalLength - Node->JsonLength);
			free(Node);
			Node = Following;
		}
	}

	void Discard()
	{
		FNode* Node = TakeAllOldestFirst();
		while (Node != nullptr)
		{
			FNode* Following = Node->Next;
			free(Node);
			Node = Following;
		}
	}
}
