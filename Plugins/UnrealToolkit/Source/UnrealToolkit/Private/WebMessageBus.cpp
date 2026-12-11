#include "WebMessageBus.h"

#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CoreDelegates.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "UnrealToolkitLog.h"
#include "UnrealToolkitModule.h"
#include "WebMessageBusSettings.h"
#include "WebMessageTransport.h"

#if !UE_BUILD_SHIPPING
#include "RHIStats.h"
#include "WebMessageFrameStats.h"
#endif

namespace UnrealToolkit::Bus
{
	/** Longest message name accepted from the page; longer names are dropped before an FName is made of them. */
	static constexpr int32 MaxMessageNameLength = 256;

	/** Config section and key of the packaging settings' cooked map list. */
	static const TCHAR* const PackagingSettingsSection = TEXT("/Script/UnrealEd.ProjectPackagingSettings");
	static const TCHAR* const MapsToCookKey = TEXT("MapsToCook");

	/** Config section and key of the game's start-up map. */
	static const TCHAR* const GameMapsSettingsSection = TEXT("/Script/EngineSettings.GameMapsSettings");
	static const TCHAR* const GameDefaultMapKey = TEXT("GameDefaultMap");

	/** The handshake belongs to the page, not to one game instance: once the host said hello, every bus is connected. */
	static bool bHostConnected = false;

	/** Writer that emits JSON with no whitespace. */
	using FCondensedWriterFactory = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>;

	/** @return The FName of a wire name, made once. */
	static const FName& HelloName() { static const FName Name(Wire::Hello); return Name; }
	static const FName& OpenLevelName() { static const FName Name(Wire::OpenLevel); return Name; }
	static const FName& LevelChangedName() { static const FName Name(Wire::LevelChanged); return Name; }
	static const FName& DebugStatsName() { static const FName Name(Wire::DebugStats); return Name; }

	/**
	 * Turns a level reference into a package path: /Game/Maps/Lvl_Test02.Lvl_Test02 and /Game/Maps/Lvl_Test02 both give
	 * /Game/Maps/Lvl_Test02.
	 */
	static FString ToLevelPackagePath(const FString& LevelReference)
	{
		const FString Trimmed = LevelReference.TrimStartAndEnd();
		return Trimmed.Contains(TEXT(".")) ? FPackageName::ObjectPathToPackageName(Trimmed) : Trimmed;
	}

	/** Builds the wire envelope of one post; its bytes go to the end of BatchBinary. */
	static TSharedRef<FJsonObject> BuildEnvelope(FName MessageName, const TSharedPtr<FJsonValue>& Data, const TArray<uint8>& Bytes,
		int32 RequestId, int32 ReplyTo, TArray<uint8>& BatchBinary)
	{
		const TSharedRef<FJsonObject> Envelope = MakeShared<FJsonObject>();
		Envelope->SetStringField(TEXT("source"), Wire::SourceTag);
		Envelope->SetStringField(TEXT("message"), MessageName.ToString());
		if (Data.IsValid() && !Data->IsNull())
		{
			Envelope->SetField(TEXT("data"), Data);
		}
		if (RequestId > 0)
		{
			Envelope->SetNumberField(TEXT("requestId"), RequestId);
		}
		if (ReplyTo > 0)
		{
			Envelope->SetNumberField(TEXT("replyTo"), ReplyTo);
		}
		if (Bytes.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> BinaryRange;
			BinaryRange.Add(MakeShared<FJsonValueNumber>(BatchBinary.Num()));
			BinaryRange.Add(MakeShared<FJsonValueNumber>(Bytes.Num()));
			Envelope->SetArrayField(TEXT("binaryRange"), BinaryRange);
			BatchBinary.Append(Bytes);
		}
		return Envelope;
	}

	/** Reads an optional positive whole-number id field; 0 when absent or not a valid id. */
	static int32 ReadIdField(const FJsonObject& Envelope, const TCHAR* FieldName)
	{
		double Number = 0.0;
		if (!Envelope.TryGetNumberField(FieldName, Number))
		{
			return 0;
		}
		const bool bValidId = Number >= 1.0 && Number <= double(MAX_int32) && FMath::IsNearlyEqual(Number, FMath::RoundToDouble(Number));
		return bValidId ? int32(Number) : 0;
	}

	/** Logs one message crossing the bridge. Every message in the editor and on desktop; only at VeryVerbose on Wasm, where the log is the browser console. */
	static void LogTraffic(const TCHAR* Direction, const FWebMessage& Message)
	{
#if PLATFORM_WASM
		UE_LOG(LogUnrealToolkit, VeryVerbose, TEXT("%s %s %s (%d bytes)"), Direction, *Message.MessageName.ToString(), *Message.Data.ToJsonString(), Message.Bytes.Num());
#else
		UE_LOG(LogUnrealToolkit, Log, TEXT("%s %s %s (%d bytes)"), Direction, *Message.MessageName.ToString(), *Message.Data.ToJsonString(), Message.Bytes.Num());
#endif
	}
}

UWebMessageBus* UWebMessageBus::Get(const UObject* WorldContextObject)
{
	if (WorldContextObject == nullptr)
	{
		return nullptr;
	}
	if (const UGameInstance* GameInstance = Cast<UGameInstance>(WorldContextObject))
	{
		return GameInstance->GetSubsystem<UWebMessageBus>();
	}
	const UWorld* World = GEngine != nullptr ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
	const UGameInstance* GameInstance = World != nullptr ? World->GetGameInstance() : nullptr;
	return GameInstance != nullptr ? GameInstance->GetSubsystem<UWebMessageBus>() : nullptr;
}

void UWebMessageBus::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	BeginFrameHandle = FCoreDelegates::OnBeginFrame.AddUObject(this, &UWebMessageBus::HandleBeginFrame);
	EndFrameHandle = FCoreDelegates::OnEndFrame.AddUObject(this, &UWebMessageBus::HandleEndFrame);
	PostLoadMapHandle = FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &UWebMessageBus::HandlePostLoadMap);
	FUnrealToolkitModule::GetTransport();
#if !UE_BUILD_SHIPPING
	UnrealToolkit::FrameStats::StartListening();
#endif
}

void UWebMessageBus::Deinitialize()
{
	FlushOutbound();
	FCoreDelegates::OnBeginFrame.Remove(BeginFrameHandle);
	FCoreDelegates::OnEndFrame.Remove(EndFrameHandle);
	FCoreUObjectDelegates::PostLoadMapWithWorld.Remove(PostLoadMapHandle);
#if !UE_BUILD_SHIPPING
	UnrealToolkit::FrameStats::StopListening();
#endif

	// Nothing can answer once the bus stops: every waiting request times out now
	TMap<int32, FPendingRequest> AbandonedRequests = MoveTemp(PendingRequests);
	PendingRequests.Reset();
	for (TPair<int32, FPendingRequest>& Abandoned : AbandonedRequests)
	{
		Abandoned.Value.OnTimeout.ExecuteIfBound();
	}
	SubscribersByName.Reset();
	Super::Deinitialize();
}

void UWebMessageBus::PostMessage(FName MessageName, FWebMessageValue Data)
{
	EnqueuePost(MessageName, Data, TArray<uint8>(), 0, 0);
}

void UWebMessageBus::PostText(FName MessageName, const FString& Text)
{
	PostMessage(MessageName, FWebMessageValue::FromText(Text));
}

void UWebMessageBus::PostNumber(FName MessageName, double Number)
{
	PostMessage(MessageName, FWebMessageValue::FromNumber(Number));
}

void UWebMessageBus::PostBoolean(FName MessageName, bool bBoolean)
{
	PostMessage(MessageName, FWebMessageValue::FromBoolean(bBoolean));
}

void UWebMessageBus::PostStruct(FName MessageName, const int32& Struct)
{
	// Never called: the custom thunk below reads the wildcard pin's real struct type.
	checkNoEntry();
}

DEFINE_FUNCTION(UWebMessageBus::execPostStruct)
{
	P_GET_PROPERTY(FNameProperty, MessageName);

	Stack.MostRecentProperty = nullptr;
	Stack.StepCompiledIn<FStructProperty>(nullptr);
	const FStructProperty* StructProperty = CastField<FStructProperty>(Stack.MostRecentProperty);
	const void* StructData = Stack.MostRecentPropertyAddress;
	P_FINISH;

	if (StructProperty == nullptr || StructData == nullptr)
	{
		UE_LOG(LogUnrealToolkit, Warning, TEXT("Post Struct %s: the Struct pin is not connected to a struct"), *MessageName.ToString());
		return;
	}
	P_NATIVE_BEGIN;
	P_THIS->PostStructValue(MessageName, StructProperty->Struct, StructData);
	P_NATIVE_END;
}

void UWebMessageBus::PostStructValue(FName MessageName, const UStruct* StructType, const void* StructData)
{
	PostMessage(MessageName, FWebMessageValue::FromStruct(StructType, StructData));
}

void UWebMessageBus::PostBytes(FName MessageName, FWebMessageValue Data, const TArray<uint8>& Bytes)
{
	EnqueuePost(MessageName, Data, Bytes, 0, 0);
}

FWebMessageSubscription UWebMessageBus::Subscribe(FName MessageName, FOnWebMessage Handler)
{
	FSubscriber Subscriber;
	Subscriber.BlueprintHandler = MoveTemp(Handler);
	return AddSubscriber(MessageName, MoveTemp(Subscriber));
}

FWebMessageSubscription UWebMessageBus::SubscribeNative(FName MessageName, FWebMessageNativeHandler Handler)
{
	FSubscriber Subscriber;
	Subscriber.NativeHandler = MoveTemp(Handler);
	return AddSubscriber(MessageName, MoveTemp(Subscriber));
}

void UWebMessageBus::Unsubscribe(FWebMessageSubscription Subscription)
{
	TArray<FSubscriber>* Subscribers = SubscribersByName.Find(Subscription.MessageName);
	if (Subscribers == nullptr)
	{
		return;
	}
	Subscribers->RemoveAll([&Subscription](const FSubscriber& Subscriber) { return Subscriber.SubscriptionId == Subscription.SubscriptionId; });
	if (Subscribers->IsEmpty())
	{
		SubscribersByName.Remove(Subscription.MessageName);
	}
}

void UWebMessageBus::Reply(const FWebMessage& Request, FWebMessageValue Data)
{
	if (!Request.IsRequest())
	{
		UE_LOG(LogUnrealToolkit, Warning, TEXT("Reply to %s ignored: the message is not a request"), *Request.MessageName.ToString());
		return;
	}
	EnqueuePost(Request.MessageName, Data, TArray<uint8>(), 0, Request.RequestId);
}

bool UWebMessageBus::IsHostConnected() const
{
	return UnrealToolkit::Bus::bHostConnected;
}

void UWebMessageBus::SetPointerLockWanted(bool bWanted)
{
	GetTransport().SetPointerLockWanted(bWanted);
}

int32 UWebMessageBus::SendRequest(FName MessageName, FWebMessageValue Data, float TimeoutSeconds, FWebMessageNativeHandler OnReply, FSimpleDelegate OnTimeout)
{
	const int32 RequestId = NextRequestId;
	NextRequestId = NextRequestId == MAX_int32 ? 1 : NextRequestId + 1;

	const float EffectiveTimeout = TimeoutSeconds > 0.0f ? TimeoutSeconds : GetDefault<UWebMessageBusSettings>()->RequestTimeoutSeconds;
	FPendingRequest& Pending = PendingRequests.Add(RequestId);
	Pending.DeadlineSeconds = FPlatformTime::Seconds() + EffectiveTimeout;
	Pending.OnReply = MoveTemp(OnReply);
	Pending.OnTimeout = MoveTemp(OnTimeout);

	EnqueuePost(MessageName, Data, TArray<uint8>(), RequestId, 0);
	return RequestId;
}

void UWebMessageBus::CancelRequest(int32 RequestId)
{
	PendingRequests.Remove(RequestId);
}

void UWebMessageBus::DrainInbound()
{
	TArray<FWebMessageInboundPacket> Packets;
	UnrealToolkit::InboundQueue::Drain(Packets);
	for (const FWebMessageInboundPacket& Packet : Packets)
	{
		FWebMessage Message;
		if (DecodePacket(Packet, Message))
		{
			DispatchMessage(Message);
		}
	}
}

void UWebMessageBus::FlushOutbound()
{
	if (PendingPosts.IsEmpty())
	{
		return;
	}
	FWebMessageOutboundBatch Batch;
	TArray<TSharedPtr<FJsonValue>> Envelopes;
	Envelopes.Reserve(PendingPosts.Num());
	for (const FPendingPost& Post : PendingPosts)
	{
		const TSharedRef<FJsonObject> Envelope = UnrealToolkit::Bus::BuildEnvelope(Post.MessageName, Post.Data, Post.Bytes, Post.RequestId, Post.ReplyTo, Batch.Binary);
		Envelopes.Add(MakeShared<FJsonValueObject>(Envelope));
	}
	Batch.MessageCount = PendingPosts.Num();
	PendingPosts.Reset();

	FString JsonText;
	FJsonSerializer::Serialize(Envelopes, UnrealToolkit::Bus::FCondensedWriterFactory::Create(&JsonText));
	const FTCHARToUTF8 JsonUtf8(*JsonText, JsonText.Len());
	Batch.JsonUtf8.Append(reinterpret_cast<const uint8*>(JsonUtf8.Get()), JsonUtf8.Length());
	GetTransport().Flush(MoveTemp(Batch));
}

void UWebMessageBus::ExpireRequests(double NowSeconds)
{
	TArray<int32> ExpiredIds;
	for (const TPair<int32, FPendingRequest>& Pending : PendingRequests)
	{
		if (Pending.Value.DeadlineSeconds <= NowSeconds)
		{
			ExpiredIds.Add(Pending.Key);
		}
	}
	for (const int32 ExpiredId : ExpiredIds)
	{
		FPendingRequest Expired;
		if (PendingRequests.RemoveAndCopyValue(ExpiredId, Expired))
		{
			Expired.OnTimeout.ExecuteIfBound();
		}
	}
}

void UWebMessageBus::NotifyLevelLoaded(const FString& LevelPath)
{
	if (!GetDefault<UWebMessageBusSettings>()->bHandleOpenLevelRequests)
	{
		return;
	}
	UE_LOG(LogUnrealToolkit, Log, TEXT("Level loaded: %s (posting %s)"), *LevelPath, UnrealToolkit::Wire::LevelChanged);
	TMap<FString, FWebMessageValue> Fields;
	Fields.Add(TEXT("level"), FWebMessageValue::FromText(LevelPath));
	PostMessage(UnrealToolkit::Bus::LevelChangedName(), FWebMessageValue::FromObject(Fields));
}

bool UWebMessageBus::IsLevelOpenable(const FString& LevelPath)
{
	const FString PackagePath = UnrealToolkit::Bus::ToLevelPackagePath(LevelPath);
	if (!FPackageName::IsValidLongPackageName(PackagePath))
	{
		return false;
	}
	const bool bListed = GetCookedLevels().ContainsByPredicate([&PackagePath](const FString& ListedLevel) { return ListedLevel.Equals(PackagePath, ESearchCase::IgnoreCase); });
	return bListed && FPackageName::DoesPackageExist(PackagePath);
}

TArray<FString> UWebMessageBus::GetCookedLevels()
{
	TArray<FString> CookedLevels;
	if (GConfig == nullptr)
	{
		return CookedLevels;
	}
	TArray<FString> MapEntries;
	GConfig->GetArray(UnrealToolkit::Bus::PackagingSettingsSection, UnrealToolkit::Bus::MapsToCookKey, MapEntries, GGameIni);
	for (const FString& MapEntry : MapEntries)
	{
		FString MapPath;
		if (FParse::Value(*MapEntry, TEXT("FilePath="), MapPath))
		{
			CookedLevels.AddUnique(UnrealToolkit::Bus::ToLevelPackagePath(MapPath));
		}
	}
	FString DefaultMap;
	if (GConfig->GetString(UnrealToolkit::Bus::GameMapsSettingsSection, UnrealToolkit::Bus::GameDefaultMapKey, DefaultMap, GEngineIni) && !DefaultMap.IsEmpty())
	{
		CookedLevels.AddUnique(UnrealToolkit::Bus::ToLevelPackagePath(DefaultMap));
	}
	return CookedLevels;
}

void UWebMessageBus::SetTransportForTesting(IWebMessageTransport* Transport)
{
	TransportOverride = Transport;
}

void UWebMessageBus::SetLevelOpenerForTesting(TFunction<void(const FString&)> LevelOpener)
{
	LevelOpenerOverride = MoveTemp(LevelOpener);
}

void UWebMessageBus::EnqueuePost(FName MessageName, const FWebMessageValue& Data, TArray<uint8> Bytes, int32 RequestId, int32 ReplyTo)
{
	FPendingPost& Post = PendingPosts.AddDefaulted_GetRef();
	Post.MessageName = MessageName;
	Post.Data = Data.IsNull() ? nullptr : Data.GetJsonValue().ToSharedPtr();
	Post.Bytes = MoveTemp(Bytes);
	Post.RequestId = RequestId;
	Post.ReplyTo = ReplyTo;
}

FWebMessageSubscription UWebMessageBus::AddSubscriber(FName MessageName, FSubscriber&& Subscriber)
{
	FWebMessageSubscription Subscription;
	Subscription.MessageName = MessageName;
	Subscription.SubscriptionId = NextSubscriptionId++;
	Subscriber.SubscriptionId = Subscription.SubscriptionId;
	SubscribersByName.FindOrAdd(MessageName).Add(MoveTemp(Subscriber));
	return Subscription;
}

bool UWebMessageBus::DecodePacket(const FWebMessageInboundPacket& Packet, FWebMessage& OutMessage) const
{
	const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Packet.JsonUtf8.GetData()), Packet.JsonUtf8.Num());
	const FString JsonText(Converted.Length(), Converted.Get());

	TSharedPtr<FJsonObject> Envelope;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<TCHAR>::Create(JsonText), Envelope) || !Envelope.IsValid())
	{
		UE_LOG(LogUnrealToolkit, Warning, TEXT("Dropped an inbound message that is not a JSON object"));
		return false;
	}
	FString MessageName;
	if (!Envelope->TryGetStringField(TEXT("message"), MessageName) || MessageName.IsEmpty() || MessageName.Len() > UnrealToolkit::Bus::MaxMessageNameLength)
	{
		UE_LOG(LogUnrealToolkit, Warning, TEXT("Dropped an inbound message with a missing or overlong name"));
		return false;
	}
	OutMessage.MessageName = FName(*MessageName);
	OutMessage.Data = FWebMessageValue(Envelope->TryGetField(TEXT("data")));
	OutMessage.Bytes = Packet.Binary;
	OutMessage.RequestId = UnrealToolkit::Bus::ReadIdField(*Envelope, TEXT("requestId"));
	OutMessage.ReplyTo = UnrealToolkit::Bus::ReadIdField(*Envelope, TEXT("replyTo"));
	return true;
}

void UWebMessageBus::DispatchMessage(const FWebMessage& Message)
{
	UnrealToolkit::Bus::LogTraffic(TEXT("Received"), Message);
	if (Message.ReplyTo > 0)
	{
		CompleteRequest(Message);
		return;
	}
	if (Message.MessageName == UnrealToolkit::Bus::HelloName())
	{
		HandleHostHello();
	}
	else if (Message.MessageName == UnrealToolkit::Bus::OpenLevelName())
	{
		HandleOpenLevelRequest(Message);
	}
	else if (Message.MessageName == UnrealToolkit::Bus::DebugStatsName())
	{
		HandleStatsRequest(Message);
	}
	CallSubscribers(Message);
}

void UWebMessageBus::CallSubscribers(const FWebMessage& Message)
{
	const TArray<FSubscriber>* Subscribers = SubscribersByName.Find(Message.MessageName);
	if (Subscribers == nullptr)
	{
		return;
	}
	// A handler may subscribe or unsubscribe while it runs, so the call list is a copy
	const TArray<FSubscriber> CallList = *Subscribers;
	for (const FSubscriber& Subscriber : CallList)
	{
		if (Subscriber.NativeHandler.IsBound())
		{
			Subscriber.NativeHandler.Execute(Message);
			continue;
		}
		Subscriber.BlueprintHandler.ExecuteIfBound(Message);
	}
}

void UWebMessageBus::CompleteRequest(const FWebMessage& Reply)
{
	FPendingRequest Completed;
	if (!PendingRequests.RemoveAndCopyValue(Reply.ReplyTo, Completed))
	{
		UE_LOG(LogUnrealToolkit, Verbose, TEXT("Reply to request %d ignored: it already completed or timed out"), Reply.ReplyTo);
		return;
	}
	Completed.OnReply.ExecuteIfBound(Reply);
}

void UWebMessageBus::HandleHostHello()
{
	if (UnrealToolkit::Bus::bHostConnected)
	{
		return;
	}
	UnrealToolkit::Bus::bHostConnected = true;
	UE_LOG(LogUnrealToolkit, Log, TEXT("Host connected (%s)"), UnrealToolkit::Wire::Hello);
	OnHostConnected.Broadcast();
}

void UWebMessageBus::HandleOpenLevelRequest(const FWebMessage& Message)
{
	if (!GetDefault<UWebMessageBusSettings>()->bHandleOpenLevelRequests)
	{
		return;
	}
	const FString RequestedLevel = UWebMessageValueLibrary::AsText(UWebMessageValueLibrary::GetField(Message.Data, TEXT("level")));
	const FString LevelPath = UnrealToolkit::Bus::ToLevelPackagePath(RequestedLevel);
	const bool bOpenable = IsLevelOpenable(LevelPath);

	if (Message.IsRequest())
	{
		TMap<FString, FWebMessageValue> Answer;
		Answer.Add(TEXT("level"), FWebMessageValue::FromText(LevelPath));
		Answer.Add(TEXT("accepted"), FWebMessageValue::FromBoolean(bOpenable));
		Reply(Message, FWebMessageValue::FromObject(Answer));
	}
	if (!bOpenable)
	{
		UE_LOG(LogUnrealToolkit, Warning, TEXT("Refused %s '%s': the level is not in the cooked map list"), UnrealToolkit::Wire::OpenLevel, *RequestedLevel);
		return;
	}
	UE_LOG(LogUnrealToolkit, Log, TEXT("Opening level %s (%s)"), *LevelPath, UnrealToolkit::Wire::OpenLevel);
	if (LevelOpenerOverride)
	{
		LevelOpenerOverride(LevelPath);
		return;
	}
	UGameplayStatics::OpenLevel(GetGameInstance(), FName(*LevelPath));
}

void UWebMessageBus::HandleStatsRequest(const FWebMessage& Message)
{
#if !UE_BUILD_SHIPPING
	if (!Message.IsRequest())
	{
		return;
	}
	const double MillisecondsPerSecond = 1000.0;
	// A component counts as rendered when it was drawn within this many seconds (a few frames even at 15 FPS)
	const float RecentlyRenderedSeconds = 0.25f;
	FWebMessageBusStats Stats;
	Stats.FrameTimeMilliseconds = float(FApp::GetDeltaTime() * MillisecondsPerSecond);
	// The WebGPU RHI leaves the RHI counters at 0 (WebMessageFrameStats.h): fall back to its own draw counter, then to the scene
	const UnrealToolkit::FrameStats::FSceneMeshCount SceneCount = UnrealToolkit::FrameStats::CountRecentlyRenderedMeshes(GetWorld(), RecentlyRenderedSeconds);
	const TOptional<float> WebGpuDraws = UnrealToolkit::FrameStats::LatestWebGpuDrawsPerFrame();
	if (GNumDrawCallsRHI[0] > 0)
	{
		Stats.DrawCalls = GNumDrawCallsRHI[0];
		Stats.DrawCallsSource = TEXT("rhi");
	}
	else if (WebGpuDraws.IsSet())
	{
		Stats.DrawCalls = FMath::RoundToInt32(WebGpuDraws.GetValue());
		Stats.DrawCallsSource = TEXT("webgpu");
	}
	else
	{
		Stats.DrawCalls = SceneCount.Draws;
		Stats.DrawCallsSource = TEXT("scene");
	}
	const bool bRhiCountsPrimitives = GNumPrimitivesDrawnRHI[0] > 0;
	Stats.PrimitivesDrawn = bRhiCountsPrimitives ? GNumPrimitivesDrawnRHI[0] : int32(FMath::Min<int64>(SceneCount.Triangles, MAX_int32));
	Stats.PrimitivesSource = bRhiCountsPrimitives ? TEXT("rhi") : TEXT("scene");
	Reply(Message, FWebMessageValue::FromStruct(FWebMessageBusStats::StaticStruct(), &Stats));
#endif
}

void UWebMessageBus::HandlePostLoadMap(UWorld* LoadedWorld)
{
	if (LoadedWorld == nullptr || LoadedWorld->GetGameInstance() != GetGameInstance())
	{
		return;
	}
	// LoadMap stores the level it loaded in the world's URL; a world that did not come through LoadMap (the first
	// Play In Editor world) is named by its package
	const FString MapFromUrl = UWorld::RemovePIEPrefix(LoadedWorld->URL.Map);
	const FString LevelPath = FPackageName::IsValidLongPackageName(MapFromUrl) ? MapFromUrl : UWorld::RemovePIEPrefix(LoadedWorld->GetOutermost()->GetName());
	NotifyLevelLoaded(LevelPath);
}

void UWebMessageBus::HandleBeginFrame()
{
	DrainInbound();
	ExpireRequests(FPlatformTime::Seconds());
}

void UWebMessageBus::HandleEndFrame()
{
	FlushOutbound();
}

IWebMessageTransport& UWebMessageBus::GetTransport() const
{
	return TransportOverride != nullptr ? *TransportOverride : FUnrealToolkitModule::GetTransport();
}
