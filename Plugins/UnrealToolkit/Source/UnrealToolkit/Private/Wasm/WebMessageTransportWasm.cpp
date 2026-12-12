// The Wasm transport (PLATFORM_WASM). The game thread is a pthread Worker (-sPROXY_TO_PTHREAD) and the page lives on the
// browser's main thread, so:
//   - The shim (inline JavaScript below) is installed on the main thread with an asynchronous proxied call. It listens for
//     window messages from the parent page, checks event.source and event.origin before anything is copied into wasm
//     memory, forwards the page's ue-progress / ue-exit / ue-error events and the game's readiness (OnLoadComplete when the
//     intro shell reports the page's cover lifting, else at ue-ready), and posts bridge:ready to the parent
//     (to its origin when location.ancestorOrigins names it, so no post goes to an allowed origin that is not the parent).
//   - Subdomain patterns (an AllowedOrigins entry of https:// then *.<domain>, which only non-Shipping builds pass on) are
//     resolved once, at install, against location.ancestorOrigins[0]: a parent with that scheme, no port and a host ending
//     in .<domain> joins the list as its exact origin, and every pattern is then dropped, so the per-message match and the
//     bridge:ready target only ever see exact origins. A parent message refused for its origin is reported once.
//   - Pointer lock: the shim wraps the page hook Module.ueWebPage ({ lock(), wanted }, PageContract.md) in a gate, so
//     wanted reads "the game wants the mouse captured AND the host allows it" while the engine keeps writing its own wish
//     (WasmApplication_SetPointerCapture). bridge:pointer-lock { wanted: false } (a host menu is open) releases the lock and
//     marks the exit as the game's own (Module.ueWebExitingLock), so the engine's lock-loss watch sends no Escape.
//   - Outbound: one buffer per frame (C malloc: a header, the UTF-8 JSON array, the binary payloads). Its ownership passes
//     to one asynchronous call proxied to the main thread, which hands the bytes to the shim and frees the buffer. The game
//     thread never waits.
//   - Inbound: the shim asks the module for one block (UnrealToolkit_AllocateInbound), copies the envelope's JSON and bytes
//     into it, and calls UnrealToolkit_ReceiveInbound, which only pushes the block onto the lock-free queue the game thread
//     drains at the start of each frame.
// The UE 5.9 link exports only callMain, FS, UTF8ToString and stringToUTF8 as runtime methods
// (WasmToolChain.cs, EXPORTED_RUNTIME_METHODS), so the shim uses none of the others: it reads memory through the module's
// current buffer on every call (memory grows), converts pointers that may arrive as BigInt (wasm64), and passes every
// address across the boundary as a double.

#if PLATFORM_WASM

#include "Dom/JsonObject.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UnrealToolkitLog.h"
#include "WebMessageBus.h"
#include "WebMessageTransport.h"

#include <emscripten/em_asm.h>
#include <emscripten/em_js.h>
#include <emscripten/emscripten.h>
#include <emscripten/proxying.h>
#include <emscripten/threading.h>
#include <stdlib.h>
#include <string.h>

extern "C"
{
	/**
	 * Main thread (the shim): reserves one inbound block of PayloadSize bytes.
	 * @return The payload address as a double, or 0 when out of memory.
	 */
	EMSCRIPTEN_KEEPALIVE double UnrealToolkit_AllocateInbound(double PayloadSize)
	{
		return double(UPTRINT(UnrealToolkit::InboundQueue::AllocatePayload(SIZE_T(PayloadSize))));
	}

	/**
	 * Main thread (the shim): queues a block filled after UnrealToolkit_AllocateInbound. Lock-free; touches no engine state.
	 * @param PayloadAddress The address UnrealToolkit_AllocateInbound returned.
	 * @param JsonLength Bytes of envelope JSON at the start of the block.
	 * @param TotalLength Bytes of JSON plus binary.
	 */
	EMSCRIPTEN_KEEPALIVE void UnrealToolkit_ReceiveInbound(double PayloadAddress, double JsonLength, double TotalLength)
	{
		UnrealToolkit::InboundQueue::PushPayload(reinterpret_cast<void*>(UPTRINT(PayloadAddress)), uint32(JsonLength), uint32(TotalLength));
	}
}

/**
 * Main thread: installs the page shim as Module.unrealToolkitBridge. Options is UTF-8 JSON in wasm memory:
 * { protocol, allowedOrigins: string[], forwardLoadEvents: boolean }; allowedOrigins may hold subdomain patterns.
 * Statements end with semicolons: the preprocessor joins this code onto one line.
 */
EM_JS(void, UnrealToolkit_InstallShim, (double OptionsAddress, double OptionsLength), {
	if (Module.unrealToolkitBridge) { return; }
	const SOURCE_TAG = "eventbus";
	const ANY_ORIGIN = "*";
	const toNumber = (value) => (typeof value === "bigint" ? Number(value) : value);
	const currentBuffer = () => ((typeof wasmMemory !== "undefined" && wasmMemory) ? wasmMemory.buffer : HEAPU8.buffer);
	const copyFromMemory = (address, length) => new Uint8Array(currentBuffer(), toNumber(address), toNumber(length)).slice();
	const exportedFunction = (name) => Module["_" + name] || ((typeof wasmExports !== "undefined" && wasmExports) ? wasmExports[name] : undefined);
	const decoder = new TextDecoder();
	const encoder = new TextEncoder();

	const SCHEME_SEPARATOR = "://";
	const SUBDOMAIN_WILDCARD_LABEL = "*.";
	const knownParentOrigin = () => {
		const ancestors = location.ancestorOrigins;
		return ancestors && ancestors.length > 0 ? ancestors[0] : null;
	};
	const isSubdomainPattern = (entry) => {
		const separatorIndex = entry.indexOf(SCHEME_SEPARATOR);
		return separatorIndex !== -1 && entry.startsWith(SUBDOMAIN_WILDCARD_LABEL, separatorIndex + SCHEME_SEPARATOR.length);
	};
	const parentMatchingPattern = (pattern, parentOrigin) => {
		if (parentOrigin === null) { return null; }
		const separatorIndex = pattern.indexOf(SCHEME_SEPARATOR);
		const scheme = pattern.substring(0, separatorIndex) + ":";
		const domain = pattern.substring(separatorIndex + SCHEME_SEPARATOR.length + SUBDOMAIN_WILDCARD_LABEL.length);
		const domainSuffix = ("." + domain).toLowerCase();
		let parent = null;
		try { parent = new URL(parentOrigin); }
		catch (error) { return null; }
		const isMatch = parent.protocol === scheme && parent.port === "" && parent.hostname.endsWith(domainSuffix);
		return isMatch ? parent.origin : null;
	};
	const resolveSubdomainPatterns = (entries) => {
		const parentOrigin = knownParentOrigin();
		const exactOrigins = entries.filter((entry) => !isSubdomainPattern(entry));
		entries.filter(isSubdomainPattern).forEach((pattern) => {
			const resolved = parentMatchingPattern(pattern, parentOrigin);
			if (resolved !== null && exactOrigins.indexOf(resolved) === -1) { exactOrigins.push(resolved); }
		});
		return exactOrigins;
	};

	const options = JSON.parse(decoder.decode(copyFromMemory(OptionsAddress, OptionsLength)));
	const configuredOrigins = Array.isArray(options.allowedOrigins) ? options.allowedOrigins : [];
	const resolvedOrigins = resolveSubdomainPatterns(configuredOrigins);
	const allowedOrigins = resolvedOrigins.length > 0 ? resolvedOrigins : [location.origin];
	const allowsAnyOrigin = allowedOrigins.indexOf(ANY_ORIGIN) !== -1;
	const isEmbedded = window.parent !== window;
	const isAllowedOrigin = (origin) => allowsAnyOrigin || allowedOrigins.indexOf(origin) !== -1;
	let hasReportedRefusedOrigin = false;
	const reportRefusedOrigin = (origin) => {
		if (hasReportedRefusedOrigin) { return; }
		hasReportedRefusedOrigin = true;
		console.error("UnrealToolkit: refused a message from the embedding page " + origin + ": the package must allow this origin (add it to AllowedOrigins in Project Settings > Plugins > Web Message Bus, then package again)");
	};

	let hostOrigin = null;
	const waitingForHello = [];

	const postToHost = (envelope, transfer) => {
		if (!isEmbedded) { return; }
		if (hostOrigin === null) { waitingForHello.push({ envelope: envelope, transfer: transfer }); return; }
		window.parent.postMessage(envelope, hostOrigin, transfer);
	};
	const flushWaiting = () => {
		const waiting = waitingForHello.splice(0, waitingForHello.length);
		waiting.forEach((entry) => window.parent.postMessage(entry.envelope, hostOrigin, entry.transfer));
	};
	const readyTargets = () => {
		const parentOrigin = knownParentOrigin();
		if (parentOrigin === null) { return allowsAnyOrigin ? [ANY_ORIGIN] : allowedOrigins; }
		return isAllowedOrigin(parentOrigin) ? [parentOrigin] : [];
	};
	const postReady = () => {
		if (!isEmbedded) { return; }
		const envelope = { source: SOURCE_TAG, message: "bridge:ready", data: { protocol: options.protocol } };
		const targets = readyTargets();
		if (targets.length === 0) { console.warn("UnrealToolkit: the embedding page " + knownParentOrigin() + " is not an allowed origin: bridge:ready is not posted"); return; }
		targets.forEach((target) => {
			try { window.parent.postMessage(envelope, target); }
			catch (error) { console.warn("UnrealToolkit: allowed origin " + target + " is not a valid origin (" + error + ")"); }
		});
	};

	let hostAllowsPointerLock = true;
	let gameWantsPointerLock = !!Module["ueWebPageWanted"];
	const lockCanvas = () => {
		const canvas = Module["canvas"];
		if (document.pointerLockElement || !canvas || !canvas.requestPointerLock) { return; }
		const requestPlainLock = () => {
			try { const retry = canvas.requestPointerLock(); if (retry && retry.catch) { retry.catch(() => {}); } }
			catch (error) { console.warn("UnrealToolkit: pointer lock request failed (" + error + ")"); }
		};
		try { const request = canvas.requestPointerLock({ unadjustedMovement: true }); if (request && request.catch) { request.catch(requestPlainLock); } }
		catch (error) { requestPlainLock(); }
	};
	const installPointerLockGate = () => {
		const existing = Module["ueWebPage"];
		if (existing && existing.unrealToolkitGate) { return; }
		if (existing && typeof existing.wanted === "boolean") { gameWantsPointerLock = existing.wanted; }
		const pageLock = existing && typeof existing.lock === "function" ? existing.lock.bind(existing) : lockCanvas;
		Module["ueWebPage"] = {
			unrealToolkitGate: true,
			get wanted() { return gameWantsPointerLock && hostAllowsPointerLock; },
			set wanted(value) { gameWantsPointerLock = !!value; },
			lock() { if (gameWantsPointerLock && hostAllowsPointerLock) { pageLock(); } },
		};
	};
	const applyPointerLock = (wanted) => {
		installPointerLockGate();
		hostAllowsPointerLock = wanted;
		if (!wanted && document.pointerLockElement && document.exitPointerLock) {
			Module["ueWebExitingLock"] = true;
			document.exitPointerLock();
		}
	};

	const deliverToGame = (envelope) => {
		const record = { message: envelope.message };
		if (envelope.data !== undefined) { record.data = envelope.data; }
		if (typeof envelope.requestId === "number") { record.requestId = envelope.requestId; }
		if (typeof envelope.replyTo === "number") { record.replyTo = envelope.replyTo; }
		let jsonBytes = null;
		try { jsonBytes = encoder.encode(JSON.stringify(record)); }
		catch (error) { console.warn("UnrealToolkit: dropped " + envelope.message + ": its data is not JSON (" + error + ")"); return; }
		const binary = envelope.binary instanceof ArrayBuffer ? new Uint8Array(envelope.binary) : null;
		const totalLength = jsonBytes.length + (binary ? binary.length : 0);
		const address = toNumber(exportedFunction("UnrealToolkit_AllocateInbound")(totalLength));
		if (!address) { console.warn("UnrealToolkit: dropped " + envelope.message + ": out of memory"); return; }
		const memory = new Uint8Array(currentBuffer());
		memory.set(jsonBytes, address);
		if (binary) { memory.set(binary, address + jsonBytes.length); }
		exportedFunction("UnrealToolkit_ReceiveInbound")(address, jsonBytes.length, totalLength);
	};

	const handleWindowMessage = (event) => {
		if (!isEmbedded || event.source !== window.parent) { return; }
		const envelope = event.data;
		if (!envelope || typeof envelope !== "object" || envelope.source !== SOURCE_TAG || typeof envelope.message !== "string") { return; }
		if (!isAllowedOrigin(event.origin)) { reportRefusedOrigin(event.origin); return; }
		if (envelope.message === "bridge:hello" && hostOrigin === null) {
			hostOrigin = event.origin;
			flushWaiting();
		}
		if (hostOrigin !== null && event.origin !== hostOrigin) { return; }
		if (envelope.message === "bridge:pointer-lock") {
			const wanted = !(envelope.data && envelope.data.wanted === false);
			applyPointerLock(wanted);
		}
		deliverToGame(envelope);
	};

	const deliverFromGame = (address, jsonLength, totalLength) => {
		const jsonStart = toNumber(address);
		const binaryStart = jsonStart + toNumber(jsonLength);
		const envelopes = JSON.parse(decoder.decode(copyFromMemory(jsonStart, jsonLength)));
		envelopes.forEach((envelope) => {
			if (!Array.isArray(envelope.binaryRange)) { postToHost(envelope, []); return; }
			const binary = copyFromMemory(binaryStart + envelope.binaryRange[0], envelope.binaryRange[1]).buffer;
			delete envelope.binaryRange;
			envelope.binary = binary;
			postToHost(envelope, [binary]);
		});
	};

	const forwardLoadEvents = () => {
		const PERCENT = 100;
		window.addEventListener("ue-progress", (event) => {
			const fraction = event.detail && typeof event.detail.fraction === "number" ? event.detail.fraction : 0;
			const shell = window.unrealToolkitShell;
			const floor = shell && typeof shell.handOver === "function" ? shell.handOver() : 0;
			const progress = Math.round(floor + Math.min(1, Math.max(0, fraction)) * (PERCENT - floor));
			postToHost({ source: SOURCE_TAG, message: "OnLoadProgress", data: { progress: progress } }, []);
		});
		const COVER_WAIT_LIMIT_MILLISECONDS = 8000;
		window.addEventListener("ue-ready", () => {
			postToHost({ source: SOURCE_TAG, message: "OnLoadProgress", data: { progress: PERCENT } }, []);
			let isComplete = false;
			const postComplete = () => {
				if (isComplete) { return; }
				isComplete = true;
				postToHost({ source: SOURCE_TAG, message: "OnLoadComplete" }, []);
			};
			const shell = window.unrealToolkitShell;
			if (!shell || !shell.isRegistered || shell.isCoverLifting) { postComplete(); return; }
			window.addEventListener(shell.coverLiftingEvent, postComplete, { once: true });
			setTimeout(postComplete, COVER_WAIT_LIMIT_MILLISECONDS);
		}, { once: true });
		window.addEventListener("ue-exit", (event) => {
			const detail = event.detail || {};
			const code = typeof detail.code === "number" ? detail.code : 0;
			postToHost({ source: SOURCE_TAG, message: "bridge:exit", data: { code: code, message: detail.message || "" } }, []);
		});
		window.addEventListener("ue-error", (event) => {
			const detail = event.detail || {};
			const text = detail.message || detail.kind || "error";
			postToHost({ source: SOURCE_TAG, message: "bridge:exit", data: { code: -1, message: String(text) } }, []);
		});
	};

	Module.unrealToolkitBridge = { deliverFromGame: deliverFromGame, setPointerLockWanted: applyPointerLock };
	installPointerLockGate();
	window.addEventListener("message", handleWindowMessage);
	if (options.forwardLoadEvents) { forwardLoadEvents(); }
	postReady();
	console.log("UnrealToolkit: bridge shim installed (" + (isEmbedded ? "embedded, allowed origins: " + allowedOrigins.join(" ") : "not embedded: posts are dropped") + ")");
});

/** Main thread: hands one outbound batch to the shim. */
EM_JS(void, UnrealToolkit_DeliverOutbound, (double JsonAddress, double JsonLength, double TotalLength), {
	if (Module.unrealToolkitBridge) { Module.unrealToolkitBridge.deliverFromGame(JsonAddress, JsonLength, TotalLength); }
});

namespace UnrealToolkit::Wasm
{
	/** Header of one outbound block; the UTF-8 JSON and the binary payloads follow it in the same allocation. */
	struct FOutboundBlock
	{
		/** Bytes of JSON right after the header. */
		uint32 JsonLength;

		/** Bytes of JSON plus binary. */
		uint32 TotalLength;
	};

	/** Header of the install request; the UTF-8 options JSON follows it. */
	struct FInstallRequest
	{
		/** Bytes of options JSON right after the header. */
		uint32 OptionsLength;
	};

	/** @return The bytes that follow a block header. */
	template <typename THeader>
	static uint8* BytesAfter(THeader* Header)
	{
		return reinterpret_cast<uint8*>(Header + 1);
	}

	/** Main thread: installs the shim, then frees the request. */
	static void InstallOnMainThread(void* Context)
	{
		FInstallRequest* Request = static_cast<FInstallRequest*>(Context);
		UnrealToolkit_InstallShim(double(UPTRINT(BytesAfter(Request))), double(Request->OptionsLength));
		free(Request);
	}

	/** Main thread: delivers one outbound block to the shim, then frees it (ownership came with the call). */
	static void DeliverOnMainThread(void* Context)
	{
		FOutboundBlock* Block = static_cast<FOutboundBlock*>(Context);
		UnrealToolkit_DeliverOutbound(double(UPTRINT(BytesAfter(Block))), double(Block->JsonLength), double(Block->TotalLength));
		free(Block);
	}

	/** Runs Function on the browser's main thread later, without waiting. */
	static void RunOnMainThreadAsync(void (*Function)(void*), void* Context)
	{
		emscripten_proxy_async(emscripten_proxy_get_system_queue(), emscripten_main_runtime_thread_id(), Function, Context);
	}

	/** @return The install options as condensed JSON text. */
	static FString SerializeOptions(const FWebMessageTransportOptions& Options)
	{
		const TSharedRef<FJsonObject> OptionsObject = MakeShared<FJsonObject>();
		OptionsObject->SetNumberField(TEXT("protocol"), UWebMessageBus::ProtocolVersion);
		TArray<TSharedPtr<FJsonValue>> Origins;
		for (const FString& Origin : Options.AllowedOrigins)
		{
			Origins.Add(MakeShared<FJsonValueString>(Origin));
		}
		OptionsObject->SetArrayField(TEXT("allowedOrigins"), Origins);
		OptionsObject->SetBoolField(TEXT("forwardLoadEvents"), Options.bForwardLoadEvents);
		FString JsonText;
		FJsonSerializer::Serialize(OptionsObject, TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&JsonText));
		return JsonText;
	}
}

/** The Wasm transport: the page shim, the proxied outbound flush and the exported inbound functions. */
class FWebMessageTransportWasm final : public IWebMessageTransport
{
public:
	virtual void Install(const FWebMessageTransportOptions& Options) override
	{
		using namespace UnrealToolkit::Wasm;
		const FString OptionsText = SerializeOptions(Options);
		const FTCHARToUTF8 OptionsUtf8(*OptionsText, OptionsText.Len());
		FInstallRequest* Request = static_cast<FInstallRequest*>(malloc(sizeof(FInstallRequest) + OptionsUtf8.Length()));
		if (Request == nullptr)
		{
			UE_LOG(LogUnrealToolkit, Error, TEXT("Out of memory: the web message bridge was not installed"));
			return;
		}
		Request->OptionsLength = uint32(OptionsUtf8.Length());
		memcpy(BytesAfter(Request), OptionsUtf8.Get(), OptionsUtf8.Length());
		RunOnMainThreadAsync(&InstallOnMainThread, Request);
	}

	virtual void Flush(FWebMessageOutboundBatch&& Batch) override
	{
		using namespace UnrealToolkit::Wasm;
		const uint32 JsonLength = uint32(Batch.JsonUtf8.Num());
		const uint32 TotalLength = JsonLength + uint32(Batch.Binary.Num());
		FOutboundBlock* Block = static_cast<FOutboundBlock*>(malloc(sizeof(FOutboundBlock) + TotalLength));
		if (Block == nullptr)
		{
			UE_LOG(LogUnrealToolkit, Error, TEXT("Out of memory: dropped a batch of %d web messages"), Batch.MessageCount);
			return;
		}
		Block->JsonLength = JsonLength;
		Block->TotalLength = TotalLength;
		memcpy(BytesAfter(Block), Batch.JsonUtf8.GetData(), JsonLength);
		if (Batch.Binary.Num() > 0)
		{
			memcpy(BytesAfter(Block) + JsonLength, Batch.Binary.GetData(), Batch.Binary.Num());
		}
		RunOnMainThreadAsync(&DeliverOnMainThread, Block);
	}

	virtual void SetPointerLockWanted(bool bWanted) override
	{
		MAIN_THREAD_ASYNC_EM_ASM({
			if (Module.unrealToolkitBridge) { Module.unrealToolkitBridge.setPointerLockWanted($0 !== 0); }
		}, bWanted ? 1 : 0);
	}

	virtual const TCHAR* GetName() const override
	{
		return TEXT("Wasm");
	}
};

TUniquePtr<IWebMessageTransport> CreatePlatformWebMessageTransport()
{
	return MakeUnique<FWebMessageTransportWasm>();
}

#endif // PLATFORM_WASM
