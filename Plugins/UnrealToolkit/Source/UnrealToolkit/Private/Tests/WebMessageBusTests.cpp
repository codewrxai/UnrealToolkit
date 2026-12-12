// Automation tests of the web message bridge. Run headless:
//   UnrealEditor-Cmd <Project>.uproject -ExecCmds="Automation RunTests UnrealToolkit; Quit" -nullrhi -unattended
// Each test starts its own standalone game instance, so the real UWebMessageBus runs, with a capturing transport in place
// of the platform one.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UObjectGlobals.h"
#include "WebMessageBus.h"
#include "WebMessageBusSettings.h"
#include "WebMessageFrameStats.h"
#include "WebMessageListenerComponent.h"
#include "WebMessageRequestAction.h"
#include "WebMessageTransport.h"
#include "WebMessageTypes.h"

namespace UnrealToolkit::Tests
{
	/** Flags every test of this file uses: editor and game contexts, product filter. */
	static constexpr EAutomationTestFlags TestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter;

	/** A level of the test project that is in its cooked map list. */
	static const TCHAR* const CookedLevel = TEXT("/Game/Maps/Lvl_Test02");

	/** A second cooked level, for the level-change survival test. */
	static const TCHAR* const OtherCookedLevel = TEXT("/Game/Maps/Lvl_Test03");

	/** A level that is not in the cooked map list. */
	static const TCHAR* const UncookedLevel = TEXT("/Game/Maps/Lvl_NotCooked");

	/** Transport that keeps every flush instead of sending it. */
	class FCaptureTransport final : public IWebMessageTransport
	{
	public:
		/** Every batch flushed, in order. */
		TArray<FWebMessageOutboundBatch> Flushes;

		/** The last pointer-lock wish. */
		bool bPointerLockWanted = true;

		virtual void Install(const FWebMessageTransportOptions& Options) override {}
		virtual void Flush(FWebMessageOutboundBatch&& Batch) override { Flushes.Add(MoveTemp(Batch)); }
		virtual void SetPointerLockWanted(bool bWanted) override { bPointerLockWanted = bWanted; }
		virtual const TCHAR* GetName() const override { return TEXT("Capture"); }

		/** @return The envelopes of one flush, decoded from its UTF-8 JSON. */
		TArray<TSharedPtr<FJsonObject>> DecodeEnvelopes(int32 FlushIndex) const
		{
			TArray<TSharedPtr<FJsonObject>> Envelopes;
			if (!Flushes.IsValidIndex(FlushIndex))
			{
				return Envelopes;
			}
			const TArray<uint8>& JsonUtf8 = Flushes[FlushIndex].JsonUtf8;
			const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(JsonUtf8.GetData()), JsonUtf8.Num());
			TArray<TSharedPtr<FJsonValue>> Values;
			FJsonSerializer::Deserialize(TJsonReaderFactory<TCHAR>::Create(FString(Converted.Length(), Converted.Get())), Values);
			for (const TSharedPtr<FJsonValue>& Value : Values)
			{
				Envelopes.Add(Value->AsObject());
			}
			return Envelopes;
		}

		/** @return Every envelope of every flush named MessageName, in order. */
		TArray<TSharedPtr<FJsonObject>> FindEnvelopes(const FString& MessageName) const
		{
			TArray<TSharedPtr<FJsonObject>> Found;
			for (int32 FlushIndex = 0; FlushIndex < Flushes.Num(); ++FlushIndex)
			{
				for (const TSharedPtr<FJsonObject>& Envelope : DecodeEnvelopes(FlushIndex))
				{
					if (Envelope.IsValid() && Envelope->GetStringField(TEXT("message")) == MessageName)
					{
						Found.Add(Envelope);
					}
				}
			}
			return Found;
		}
	};

	/** Queues one inbound envelope (UTF-8 JSON text) as the page shim would. */
	static void PushInbound(const FString& EnvelopeJson, const TArray<uint8>& Binary = TArray<uint8>())
	{
		const FTCHARToUTF8 JsonUtf8(*EnvelopeJson, EnvelopeJson.Len());
		InboundQueue::PushCopy(JsonUtf8.Get(), JsonUtf8.Length(), Binary.GetData(), Binary.Num());
	}

	/** A standalone game instance with its bus and a capturing transport, torn down when the scope ends. */
	class FBusScope
	{
	public:
		/** The transport that captures every flush. */
		FCaptureTransport Transport;

		/** The game instance; null until Start. */
		UGameInstance* GameInstance = nullptr;

		/** The bus of the game instance; null until Start. */
		UWebMessageBus* Bus = nullptr;

		/** @param bStartNow False to queue inbound messages before the bus exists, then call Start. */
		explicit FBusScope(bool bStartNow = true)
		{
			InboundQueue::Discard();
			if (bStartNow)
			{
				Start();
			}
		}

		~FBusScope()
		{
			Stop();
			InboundQueue::Discard();
		}

		/** Creates the game instance, which starts its bus. */
		void Start()
		{
			GameInstance = NewObject<UGameInstance>(GEngine);
			GameInstance->AddToRoot();
			GameInstance->InitializeStandalone();
			Bus = GameInstance->GetSubsystem<UWebMessageBus>();
			if (Bus != nullptr)
			{
				Bus->SetTransportForTesting(&Transport);
			}
		}

		/** Simulates LoadMap finishing LevelPath in this game instance's world: the URL is set, then the map-load event fires. */
		void SimulateLevelLoaded(const FString& LevelPath) const
		{
			UWorld* World = GameInstance->GetWorld();
			World->URL.Map = LevelPath;
			FCoreUObjectDelegates::PostLoadMapWithWorld.Broadcast(World);
		}

	private:
		/** Shuts the game instance down and destroys its world. */
		void Stop()
		{
			if (GameInstance == nullptr)
			{
				return;
			}
			UWorld* World = GameInstance->GetWorld();
			GameInstance->Shutdown();
			if (World != nullptr)
			{
				GEngine->DestroyWorldContext(World);
				World->DestroyWorld(false);
			}
			GameInstance->RemoveFromRoot();
			GameInstance->MarkAsGarbage();
			GameInstance = nullptr;
			Bus = nullptr;
		}
	};

	/** @return True when Needle occurs in Haystack as a byte sequence. */
	static bool ContainsBytes(const TArray<uint8>& Haystack, const FTCHARToUTF8& Needle)
	{
		const uint8* NeedleBytes = reinterpret_cast<const uint8*>(Needle.Get());
		for (int32 Start = 0; Start + Needle.Length() <= Haystack.Num(); ++Start)
		{
			if (FMemory::Memcmp(Haystack.GetData() + Start, NeedleBytes, Needle.Length()) == 0)
			{
				return true;
			}
		}
		return false;
	}

	/** @return The envelope as condensed JSON text, ready to be pushed inbound again. */
	static FString EnvelopeToJson(const TSharedPtr<FJsonObject>& Envelope)
	{
		FString JsonText;
		FJsonSerializer::Serialize(Envelope.ToSharedRef(), TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&JsonText));
		return JsonText;
	}
}

// The tests' names stay inside each test body: a file-level using-directive would leak into the other source files
// Unreal merges into the same translation unit (unity builds) and collide with their names.

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageValueRoundTripTest, "UnrealToolkit.Value.RoundTrip", UnrealToolkit::Tests::TestFlags)
bool FWebMessageValueRoundTripTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	FBusScope Scope;
	if (!TestNotNull(TEXT("Bus exists"), Scope.Bus))
	{
		return false;
	}
	const FString NonAsciiText = TEXT("Grüße, 世界 — ✓ 🎮");
	TMap<FString, FWebMessageValue> NestedFields;
	NestedFields.Add(TEXT("label"), FWebMessageValue::FromText(TEXT("ünïcödé")));
	NestedFields.Add(TEXT("list"), FWebMessageValue::FromArray({ FWebMessageValue::FromNumber(1), FWebMessageValue::FromNumber(2), FWebMessageValue::FromNumber(3) }));
	TMap<FString, FWebMessageValue> ObjectFields;
	ObjectFields.Add(TEXT("nested"), FWebMessageValue::FromObject(NestedFields));
	ObjectFields.Add(TEXT("flag"), FWebMessageValue::FromBoolean(false));

	const TArray<FWebMessageValue> SentValues = {
		FWebMessageValue::FromText(NonAsciiText),
		FWebMessageValue::FromNumber(-1234.5625),
		FWebMessageValue::FromBoolean(true),
		FWebMessageValue::FromArray({ FWebMessageValue::FromNumber(1), FWebMessageValue::FromText(TEXT("two")), FWebMessageValue::FromBoolean(false), FWebMessageValue() }),
		FWebMessageValue::FromObject(ObjectFields),
	};
	for (const FWebMessageValue& Value : SentValues)
	{
		Scope.Bus->PostMessage(TEXT("test:value"), Value);
	}
	Scope.Bus->FlushOutbound();
	TestEqual(TEXT("One flush"), Scope.Transport.Flushes.Num(), 1);
	TestTrue(TEXT("Non-ASCII text travels as real UTF-8 bytes"), ContainsBytes(Scope.Transport.Flushes[0].JsonUtf8, FTCHARToUTF8(TEXT("世界 — ✓ 🎮"))));

	// Decode: the outbound envelopes come back in as inbound messages, through the bus's UTF-8 decoder
	TArray<FWebMessage> Received;
	Scope.Bus->SubscribeNative(TEXT("test:value"), FWebMessageNativeHandler::CreateLambda([&Received](const FWebMessage& Message) { Received.Add(Message); }));
	for (const TSharedPtr<FJsonObject>& Envelope : Scope.Transport.DecodeEnvelopes(0))
	{
		TestEqual(TEXT("Envelope source tag"), Envelope->GetStringField(TEXT("source")), FString(TEXT("eventbus")));
		PushInbound(EnvelopeToJson(Envelope));
	}
	Scope.Bus->DrainInbound();

	if (!TestEqual(TEXT("Every value received"), Received.Num(), SentValues.Num()))
	{
		return false;
	}
	for (int32 Index = 0; Index < SentValues.Num(); ++Index)
	{
		TestTrue(FString::Printf(TEXT("Value %d unchanged: %s"), Index, *Received[Index].Data.ToJsonString()), Received[Index].Data.Equals(SentValues[Index]));
	}
	TestEqual(TEXT("Text"), UWebMessageValueLibrary::AsText(Received[0].Data), NonAsciiText);
	TestEqual(TEXT("Number"), UWebMessageValueLibrary::AsNumber(Received[1].Data), -1234.5625);
	TestTrue(TEXT("Boolean"), UWebMessageValueLibrary::AsBoolean(Received[2].Data));
	TestEqual(TEXT("Array length"), UWebMessageValueLibrary::GetLength(Received[3].Data), 4);
	TestTrue(TEXT("Array null element"), UWebMessageValueLibrary::IsNull(UWebMessageValueLibrary::GetElement(Received[3].Data, 3)));
	const FWebMessageValue NestedLabel = UWebMessageValueLibrary::GetField(UWebMessageValueLibrary::GetField(Received[4].Data, TEXT("nested")), TEXT("label"));
	TestEqual(TEXT("Nested object text"), UWebMessageValueLibrary::AsText(NestedLabel), FString(TEXT("ünïcödé")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageValueStructTest, "UnrealToolkit.Value.Struct", UnrealToolkit::Tests::TestFlags)
bool FWebMessageValueStructTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	FBusScope Scope;
	if (!TestNotNull(TEXT("Bus exists"), Scope.Bus))
	{
		return false;
	}
	FWebMessageBusStats Sent;
	Sent.FrameTimeMilliseconds = 16.5f;
	Sent.DrawCalls = 123;
	Sent.PrimitivesDrawn = 45678;
	Scope.Bus->PostStructValue(TEXT("test:struct"), Sent);
	Scope.Bus->FlushOutbound();

	const TArray<TSharedPtr<FJsonObject>> Envelopes = Scope.Transport.DecodeEnvelopes(0);
	if (!TestEqual(TEXT("One envelope"), Envelopes.Num(), 1))
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* DataObject = nullptr;
	if (!TestTrue(TEXT("The struct posts as a JSON object"), Envelopes[0]->TryGetObjectField(TEXT("data"), DataObject)))
	{
		return false;
	}
	TestEqual(TEXT("Object has one field per property"), (*DataObject)->Values.Num(), 5);

	FWebMessageBusStats Restored;
	const FWebMessageValue DataValue(MakeShared<FJsonValueObject>(*DataObject));
	TestTrue(TEXT("ToStruct succeeds"), DataValue.ToStruct(FWebMessageBusStats::StaticStruct(), &Restored));
	TestEqual(TEXT("FrameTimeMilliseconds"), Restored.FrameTimeMilliseconds, Sent.FrameTimeMilliseconds);
	TestEqual(TEXT("DrawCalls"), Restored.DrawCalls, Sent.DrawCalls);
	TestEqual(TEXT("PrimitivesDrawn"), Restored.PrimitivesDrawn, Sent.PrimitivesDrawn);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageBatchOneFlushPerFrameTest, "UnrealToolkit.Batch.OneFlushPerFrame", UnrealToolkit::Tests::TestFlags)
bool FWebMessageBatchOneFlushPerFrameTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	FBusScope Scope;
	if (!TestNotNull(TEXT("Bus exists"), Scope.Bus))
	{
		return false;
	}
	const int32 PostCount = 100;
	for (int32 Index = 0; Index < PostCount; ++Index)
	{
		Scope.Bus->PostNumber(TEXT("test:batch"), Index);
	}
	TestEqual(TEXT("Nothing leaves before the end of the frame"), Scope.Transport.Flushes.Num(), 0);
	Scope.Bus->FlushOutbound();
	Scope.Bus->FlushOutbound();

	if (!TestEqual(TEXT("One flush for the frame (an empty frame flushes nothing)"), Scope.Transport.Flushes.Num(), 1))
	{
		return false;
	}
	TestEqual(TEXT("Message count"), Scope.Transport.Flushes[0].MessageCount, PostCount);
	const TArray<TSharedPtr<FJsonObject>> Envelopes = Scope.Transport.DecodeEnvelopes(0);
	if (!TestEqual(TEXT("Envelopes in the flush"), Envelopes.Num(), PostCount))
	{
		return false;
	}
	bool bInOrder = true;
	for (int32 Index = 0; Index < PostCount; ++Index)
	{
		bInOrder &= FMath::IsNearlyEqual(Envelopes[Index]->GetNumberField(TEXT("data")), double(Index));
	}
	TestTrue(TEXT("Posting order kept"), bInOrder);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageInboundPerNameDispatchTest, "UnrealToolkit.Inbound.PerNameDispatch", UnrealToolkit::Tests::TestFlags)
bool FWebMessageInboundPerNameDispatchTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	FBusScope Scope;
	if (!TestNotNull(TEXT("Bus exists"), Scope.Bus))
	{
		return false;
	}
	int32 AlphaCalls = 0;
	int32 BetaCalls = 0;
	const FWebMessageSubscription AlphaSubscription = Scope.Bus->SubscribeNative(TEXT("test:alpha"), FWebMessageNativeHandler::CreateLambda([&AlphaCalls](const FWebMessage&) { ++AlphaCalls; }));
	Scope.Bus->SubscribeNative(TEXT("test:beta"), FWebMessageNativeHandler::CreateLambda([&BetaCalls](const FWebMessage&) { ++BetaCalls; }));

	PushInbound(TEXT("{\"message\":\"test:alpha\",\"data\":{\"value\":1}}"));
	Scope.Bus->DrainInbound();
	TestEqual(TEXT("The subscriber of the posted name is called once"), AlphaCalls, 1);
	TestEqual(TEXT("Other names' subscribers are not called"), BetaCalls, 0);

	Scope.Bus->Unsubscribe(AlphaSubscription);
	PushInbound(TEXT("{\"message\":\"test:alpha\"}"));
	Scope.Bus->DrainInbound();
	TestEqual(TEXT("Unsubscribed handlers are not called"), AlphaCalls, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageInboundQueuedBeforeSubsystemTest, "UnrealToolkit.Inbound.QueuedBeforeSubsystem", UnrealToolkit::Tests::TestFlags)
bool FWebMessageInboundQueuedBeforeSubsystemTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	FBusScope Scope(false);
	PushInbound(TEXT("{\"message\":\"test:early\",\"data\":\"before the bus\"}"));

	Scope.Start();
	if (!TestNotNull(TEXT("Bus exists"), Scope.Bus))
	{
		return false;
	}
	FString ReceivedText;
	Scope.Bus->SubscribeNative(TEXT("test:early"), FWebMessageNativeHandler::CreateLambda([&ReceivedText](const FWebMessage& Message) { ReceivedText = UWebMessageValueLibrary::AsText(Message.Data); }));
	Scope.Bus->DrainInbound();
	TestEqual(TEXT("The message queued before the bus started is delivered"), ReceivedText, FString(TEXT("before the bus")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageRequestReplyAndTimeoutTest, "UnrealToolkit.Request.ReplyAndTimeout", UnrealToolkit::Tests::TestFlags)
bool FWebMessageRequestReplyAndTimeoutTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	FBusScope Scope;
	if (!TestNotNull(TEXT("Bus exists"), Scope.Bus))
	{
		return false;
	}
	int32 SubscriberCalls = 0;
	Scope.Bus->SubscribeNative(TEXT("demo:ping"), FWebMessageNativeHandler::CreateLambda([&SubscriberCalls](const FWebMessage&) { ++SubscriberCalls; }));

	UWebMessageRequestAction* Answered = UWebMessageRequestAction::RequestMessage(Scope.GameInstance, TEXT("demo:ping"), FWebMessageValue(), 5.0f);
	Answered->Activate();
	Scope.Bus->FlushOutbound();
	const TArray<TSharedPtr<FJsonObject>> Requests = Scope.Transport.FindEnvelopes(TEXT("demo:ping"));
	if (!TestEqual(TEXT("The request is posted"), Requests.Num(), 1))
	{
		return false;
	}
	const int32 RequestId = int32(Requests[0]->GetNumberField(TEXT("requestId")));
	TestTrue(TEXT("The request carries an id"), RequestId > 0);

	PushInbound(FString::Printf(TEXT("{\"message\":\"demo:ping\",\"replyTo\":%d,\"data\":{\"pong\":true}}"), RequestId));
	Scope.Bus->DrainInbound();
	TestTrue(TEXT("The reply completes the action"), Answered->GetOutcome() == EWebMessageRequestOutcome::Replied);
	TestEqual(TEXT("A reply goes to its request, not to subscribers"), SubscriberCalls, 0);

	UWebMessageRequestAction* Unanswered = UWebMessageRequestAction::RequestMessage(Scope.GameInstance, TEXT("demo:silent"), FWebMessageValue(), 0.5f);
	Unanswered->Activate();
	Scope.Bus->ExpireRequests(FPlatformTime::Seconds() + 0.1);
	TestTrue(TEXT("Still pending before the deadline"), Unanswered->GetOutcome() == EWebMessageRequestOutcome::Pending);
	Scope.Bus->ExpireRequests(FPlatformTime::Seconds() + 1.0);
	TestTrue(TEXT("No reply times out"), Unanswered->GetOutcome() == EWebMessageRequestOutcome::TimedOut);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageListenerLifecycleTest, "UnrealToolkit.Listener.Lifecycle", UnrealToolkit::Tests::TestFlags)
bool FWebMessageListenerLifecycleTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	FBusScope Scope;
	if (!TestNotNull(TEXT("Bus exists"), Scope.Bus))
	{
		return false;
	}
	UWorld* World = Scope.GameInstance->GetWorld();
	// A standalone world starts with its actors uninitialized, and an uninitialized actor never routes EndPlay
	World->InitializeActorsForPlay(FURL());
	AActor* Actor = World->SpawnActor<AActor>();
	UWebMessageListenerComponent* Listener = NewObject<UWebMessageListenerComponent>(Actor);
	Listener->MessageName = TEXT("test:listen");
	Listener->RegisterComponent();
	int32 Calls = 0;
	Listener->OnMessageNative.AddLambda([&Calls](const FWebMessage&) { ++Calls; });
	const FString Envelope = TEXT("{\"message\":\"test:listen\"}");

	PushInbound(Envelope);
	Scope.Bus->DrainInbound();
	TestEqual(TEXT("Nothing before BeginPlay"), Calls, 0);

	Actor->DispatchBeginPlay();
	TestTrue(TEXT("Listening after BeginPlay"), Listener->IsListening());
	PushInbound(Envelope);
	Scope.Bus->DrainInbound();
	TestEqual(TEXT("Received between BeginPlay and EndPlay"), Calls, 1);

	Actor->Destroy();
	TestFalse(TEXT("Not listening after EndPlay"), Listener->IsListening());
	PushInbound(Envelope);
	Scope.Bus->DrainInbound();
	TestEqual(TEXT("Nothing after EndPlay"), Calls, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageLevelOpenLevelRequestTest, "UnrealToolkit.Level.OpenLevelRequest", UnrealToolkit::Tests::TestFlags)
bool FWebMessageLevelOpenLevelRequestTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	FBusScope Scope;
	if (!TestNotNull(TEXT("Bus exists"), Scope.Bus))
	{
		return false;
	}
	TArray<FString> OpenedLevels;
	Scope.Bus->SetLevelOpenerForTesting([&Scope, &OpenedLevels](const FString& LevelPath)
	{
		OpenedLevels.Add(LevelPath);
		Scope.SimulateLevelLoaded(LevelPath);
	});

	TestTrue(TEXT("The level is in the cooked map list and exists"), UWebMessageBus::IsLevelOpenable(CookedLevel));
	PushInbound(FString::Printf(TEXT("{\"message\":\"bridge:open-level\",\"data\":{\"level\":\"%s\"}}"), CookedLevel));
	Scope.Bus->DrainInbound();
	Scope.Bus->FlushOutbound();
	TestEqual(TEXT("The cooked level opens"), OpenedLevels, TArray<FString>({ CookedLevel }));
	const TArray<TSharedPtr<FJsonObject>> Changes = Scope.Transport.FindEnvelopes(TEXT("bridge:level-changed"));
	if (TestEqual(TEXT("bridge:level-changed is posted once"), Changes.Num(), 1))
	{
		TestEqual(TEXT("bridge:level-changed names the level"), Changes[0]->GetObjectField(TEXT("data"))->GetStringField(TEXT("level")), FString(CookedLevel));
	}

	AddExpectedMessage(TEXT("the level is not in the cooked map list"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	PushInbound(FString::Printf(TEXT("{\"message\":\"bridge:open-level\",\"data\":{\"level\":\"%s\"}}"), UncookedLevel));
	Scope.Bus->DrainInbound();
	Scope.Bus->FlushOutbound();
	TestEqual(TEXT("A level outside the cooked list does not open"), OpenedLevels.Num(), 1);
	TestEqual(TEXT("No further bridge:level-changed"), Scope.Transport.FindEnvelopes(TEXT("bridge:level-changed")).Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageLevelSubscriptionsSurviveTest, "UnrealToolkit.Level.SubscriptionsSurvive", UnrealToolkit::Tests::TestFlags)
bool FWebMessageLevelSubscriptionsSurviveTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	FBusScope Scope;
	if (!TestNotNull(TEXT("Bus exists"), Scope.Bus))
	{
		return false;
	}
	Scope.Bus->SetLevelOpenerForTesting([&Scope](const FString& LevelPath) { Scope.SimulateLevelLoaded(LevelPath); });
	int32 Calls = 0;
	Scope.Bus->SubscribeNative(TEXT("test:after-level"), FWebMessageNativeHandler::CreateLambda([&Calls](const FWebMessage&) { ++Calls; }));

	PushInbound(FString::Printf(TEXT("{\"message\":\"bridge:open-level\",\"data\":{\"level\":\"%s\"}}"), OtherCookedLevel));
	Scope.Bus->DrainInbound();
	Scope.Bus->FlushOutbound();
	TestEqual(TEXT("The level changed"), Scope.Transport.FindEnvelopes(TEXT("bridge:level-changed")).Num(), 1);

	TestTrue(TEXT("The game instance keeps the same bus"), Scope.GameInstance->GetSubsystem<UWebMessageBus>() == Scope.Bus);
	PushInbound(TEXT("{\"message\":\"test:after-level\"}"));
	Scope.Bus->DrainInbound();
	TestEqual(TEXT("The subscription still receives after the level change"), Calls, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageBlueprintExposureTest, "UnrealToolkit.Blueprint.Exposure", UnrealToolkit::Tests::TestFlags)
bool FWebMessageBlueprintExposureTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	struct FNodeExpectation
	{
		const UClass* OwnerClass;
		const TCHAR* FunctionName;
		bool bPure;
	};
	const FNodeExpectation Nodes[] = {
		{ UWebMessageBus::StaticClass(), TEXT("PostMessage"), false },
		{ UWebMessageBus::StaticClass(), TEXT("PostText"), false },
		{ UWebMessageBus::StaticClass(), TEXT("PostNumber"), false },
		{ UWebMessageBus::StaticClass(), TEXT("PostBoolean"), false },
		{ UWebMessageBus::StaticClass(), TEXT("PostStruct"), false },
		{ UWebMessageBus::StaticClass(), TEXT("PostBytes"), false },
		{ UWebMessageBus::StaticClass(), TEXT("Subscribe"), false },
		{ UWebMessageBus::StaticClass(), TEXT("Unsubscribe"), false },
		{ UWebMessageBus::StaticClass(), TEXT("Reply"), false },
		{ UWebMessageBus::StaticClass(), TEXT("IsHostConnected"), true },
		{ UWebMessageBus::StaticClass(), TEXT("SetPointerLockWanted"), false },
		{ UWebMessageRequestAction::StaticClass(), TEXT("RequestMessage"), false },
		{ UWebMessageValueLibrary::StaticClass(), TEXT("AsText"), true },
		{ UWebMessageValueLibrary::StaticClass(), TEXT("AsNumber"), true },
		{ UWebMessageValueLibrary::StaticClass(), TEXT("AsBoolean"), true },
		{ UWebMessageValueLibrary::StaticClass(), TEXT("GetField"), true },
		{ UWebMessageValueLibrary::StaticClass(), TEXT("GetElement"), true },
		{ UWebMessageValueLibrary::StaticClass(), TEXT("ToStruct"), true },
	};
	for (const FNodeExpectation& Node : Nodes)
	{
		const UFunction* Function = Node.OwnerClass->FindFunctionByName(Node.FunctionName);
		if (!TestNotNull(FString::Printf(TEXT("%s exists"), Node.FunctionName), Function))
		{
			continue;
		}
		TestTrue(FString::Printf(TEXT("%s is BlueprintCallable"), Node.FunctionName), Function->HasAnyFunctionFlags(FUNC_BlueprintCallable));
		if (Node.bPure)
		{
			TestTrue(FString::Printf(TEXT("%s is BlueprintPure"), Node.FunctionName), Function->HasAnyFunctionFlags(FUNC_BlueprintPure));
		}
	}

	struct FEventExpectation
	{
		const UClass* OwnerClass;
		const TCHAR* PropertyName;
	};
	const FEventExpectation Events[] = {
		{ UWebMessageBus::StaticClass(), TEXT("OnHostConnected") },
		{ UWebMessageRequestAction::StaticClass(), TEXT("OnReply") },
		{ UWebMessageRequestAction::StaticClass(), TEXT("OnTimeout") },
		{ UWebMessageListenerComponent::StaticClass(), TEXT("OnMessage") },
	};
	for (const FEventExpectation& Event : Events)
	{
		const FProperty* Property = Event.OwnerClass->FindPropertyByName(Event.PropertyName);
		if (TestNotNull(FString::Printf(TEXT("%s exists"), Event.PropertyName), Property))
		{
			TestTrue(FString::Printf(TEXT("%s is BlueprintAssignable"), Event.PropertyName), Property->HasAnyPropertyFlags(CPF_BlueprintAssignable));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageSettingsWildcardRefusedInShippingTest, "UnrealToolkit.Settings.WildcardRefusedInShipping", UnrealToolkit::Tests::TestFlags)
bool FWebMessageSettingsWildcardRefusedInShippingTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	const bool bShipping = true;
	const bool bDevelopment = false;
	TestFalse(TEXT("'*' is refused by the Shipping rule"), UWebMessageBusSettings::IsOriginAcceptedByBuildRule(TEXT("*"), bShipping));
	TestTrue(TEXT("'*' is accepted outside Shipping"), UWebMessageBusSettings::IsOriginAcceptedByBuildRule(TEXT("*"), bDevelopment));
	TestTrue(TEXT("A real origin is accepted in Shipping"), UWebMessageBusSettings::IsOriginAcceptedByBuildRule(TEXT("https://play.example.com"), bShipping));
	TestFalse(TEXT("An origin with a path is refused"), UWebMessageBusSettings::IsOriginAcceptedByBuildRule(TEXT("https://play.example.com/game"), bShipping));

	AddExpectedMessage(TEXT("is not allowed in Shipping builds"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	const TArray<FString> Filtered = UWebMessageBusSettings::FilterOriginsForBuild({ TEXT("*"), TEXT("http://localhost:5173") }, bShipping);
	TestEqual(TEXT("The Shipping filter drops '*' and keeps the rest"), Filtered, TArray<FString>({ TEXT("http://localhost:5173") }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageSettingsSubdomainPatternRefusedInShippingTest, "UnrealToolkit.Settings.SubdomainPatternRefusedInShipping", UnrealToolkit::Tests::TestFlags)
bool FWebMessageSettingsSubdomainPatternRefusedInShippingTest::RunTest(const FString& Parameters)
{
	const bool bShipping = true;
	const bool bDevelopment = false;
	const FString PreviewPattern = TEXT("https://*.webcontainer-api.io");

	// A WebContainer preview's host changes between sessions, so a development build may trust the whole domain
	TestTrue(TEXT("A subdomain pattern is accepted outside Shipping"), UWebMessageBusSettings::IsOriginAcceptedByBuildRule(PreviewPattern, bDevelopment));
	TestFalse(TEXT("A subdomain pattern is refused by the Shipping rule"), UWebMessageBusSettings::IsOriginAcceptedByBuildRule(PreviewPattern, bShipping));

	AddExpectedMessage(TEXT("is not allowed in Shipping builds"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	TestEqual(TEXT("The Shipping filter drops the pattern"), UWebMessageBusSettings::FilterOriginsForBuild({ PreviewPattern }, bShipping), TArray<FString>());
	TestEqual(TEXT("The development filter keeps the pattern"), UWebMessageBusSettings::FilterOriginsForBuild({ PreviewPattern }, bDevelopment), TArray<FString>({ PreviewPattern }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageSettingsSubdomainPatternShapeTest, "UnrealToolkit.Settings.SubdomainPatternShape", UnrealToolkit::Tests::TestFlags)
bool FWebMessageSettingsSubdomainPatternShapeTest::RunTest(const FString& Parameters)
{
	const bool bDevelopment = false;
	const TCHAR* const MalformedPatterns[] = {
		TEXT("https://*.com:8080"),   // a bare top-level domain, and a port
		TEXT("https://*.x.io/path"),  // a path
		TEXT("https://a*.x.io"),      // the wildcard is not the whole first label
	};
	for (const TCHAR* const Pattern : MalformedPatterns)
	{
		TestFalse(FString::Printf(TEXT("'%s' is refused even outside Shipping"), Pattern), UWebMessageBusSettings::IsOriginAcceptedByBuildRule(Pattern, bDevelopment));
	}
	TestTrue(TEXT("http with a subdomain pattern is accepted outside Shipping"), UWebMessageBusSettings::IsOriginAcceptedByBuildRule(TEXT("http://*.example.test"), bDevelopment));

	// The expected text is a regular expression, so it stops before the brackets of "[:port]"
	AddExpectedMessage(TEXT("refused: an origin is scheme"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, UE_ARRAY_COUNT(MalformedPatterns));
	TArray<FString> Configured;
	for (const TCHAR* const Pattern : MalformedPatterns)
	{
		Configured.Add(Pattern);
	}
	TestEqual(TEXT("The development filter drops every malformed pattern"), UWebMessageBusSettings::FilterOriginsForBuild(Configured, bDevelopment), TArray<FString>());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebMessageStatsWebGpuFrameLineTest, "UnrealToolkit.Stats.WebGpuFrameLine", UnrealToolkit::Tests::TestFlags)
bool FWebMessageStatsWebGpuFrameLineTest::RunTest(const FString& Parameters)
{
	using namespace UnrealToolkit::Tests;

	// debug:stats reads the WebGPU RHI's draw counter from this log line on the web, where the RHI counters stay 0
	const TOptional<float> Draws = UnrealToolkit::FrameStats::ParseWebGpuFrameLine(
		TEXT("LogWebGPU: Display: WEBGPU_FRAME frame=600 frames=60 draws=231.5 skipped=0.0 dispatches=2.0 draws_indirect=0.0"));
	TestTrue(TEXT("A WEBGPU_FRAME line has a draws value"), Draws.IsSet());
	TestEqual(TEXT("The draws value is read, not draws_indirect"), Draws.Get(0.0f), 231.5f);
	TestFalse(TEXT("Other lines are ignored"), UnrealToolkit::FrameStats::ParseWebGpuFrameLine(TEXT("LogTemp: draws=4")).IsSet());
	const UnrealToolkit::FrameStats::FSceneMeshCount Count = UnrealToolkit::FrameStats::CountRecentlyRenderedMeshes(nullptr, 1.0f);
	TestEqual(TEXT("No world counts nothing"), Count.Draws, 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
