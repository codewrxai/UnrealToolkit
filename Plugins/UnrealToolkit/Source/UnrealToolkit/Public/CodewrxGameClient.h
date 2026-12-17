// UCodewrxGameClient: the game's way to the page's Discord Game Client (D53), over the web message bus.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "WebMessageTypes.h"
#include "CodewrxGameClient.generated.h"

class FJsonObject;
class UWebMessageBus;

/**
 * One answer of the page's Discord Game Client, as GameClientResult is in the page: "ok" with a value, "refused" with a reason,
 * or "notSent" when the backend could not be reached.
 */
USTRUCT(BlueprintType)
struct UNREALTOOLKIT_API FGameClientResult
{
	GENERATED_BODY()

	/** "ok", "refused" or "notSent". */
	UPROPERTY(BlueprintReadOnly, Category = "Discord Game Client")
	FString Status;

	/** Why the call was refused (for example "signInRequired"); empty unless Status is "refused". */
	UPROPERTY(BlueprintReadOnly, Category = "Discord Game Client")
	FString Reason;

	/** A sentence to show the player when the call did not succeed; empty when it did. */
	UPROPERTY(BlueprintReadOnly, Category = "Discord Game Client")
	FString Message;

	/** The call's value as JSON text ("null" for a call that answers nothing); empty unless Status is "ok". */
	UPROPERTY(BlueprintReadOnly, Category = "Discord Game Client")
	FString ValueJson;

	/** @return True when the call succeeded. */
	bool IsOk() const { return Status == TEXT("ok"); }
};

/** Called once with a call's answer. */
DECLARE_DYNAMIC_DELEGATE_OneParam(FOnGameClientResult, const FGameClientResult&, Result);

/** Raised for each Discord Game Client event the page forwards: its name and its data as JSON text. */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnGameClientEvent, const FString&, EventName, const FString&, DataJson);

/**
 * The game side of the Discord Game Client bridge, one per game instance. Sign-in, saves, leaderboards, the shop and the
 * multiplayer hand-over run in the page's Discord Game Client: Call posts gameClient:call on the web message bus and the page
 * answers gameClient:result. The game never talks to Supabase itself. In the editor and desktop builds (no page) a call
 * waits until something answers it on the loopback (WebMessageBus.Inject gameClient:result <json>).
 */
UCLASS()
class UNREALTOOLKIT_API UCodewrxGameClient : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	/** Game to page: run one call. Text {"callId", "part", "method", "arguments"}. */
	static const FName CallMessage;

	/** Page to game: one call's answer. Text {"callId", "result"}. */
	static const FName ResultMessage;

	/** Page to game: a Discord Game Client event. Text {"name", "data"}. */
	static const FName EventMessage;

	/**
	 * Returns the Discord Game Client bridge of the game instance that owns WorldContextObject.
	 * @param WorldContextObject Any object in a game world, or the game instance itself.
	 * @return The bridge, or null outside a game.
	 */
	UFUNCTION(BlueprintPure, Category = "Discord Game Client", meta = (WorldContext = "WorldContextObject", DisplayName = "Get Discord Game Client"))
	static UCodewrxGameClient* Get(const UObject* WorldContextObject);

	/** Subscribes to the page's answers and events on the game instance's web message bus. */
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;

	/** Unsubscribes and answers every waiting call "notSent", so no callback is left hanging. */
	virtual void Deinitialize() override;

	/**
	 * Calls one method of one part of the page's Discord Game Client.
	 * @param Part The part: signIn, access, profile, saves, friendsAndInvites, leaderboards, shop, multiplayer, voice or client.
	 * @param Method The part's method, for example "read".
	 * @param ArgumentsJson The method's arguments as a JSON array, for example ["sample"]; empty for none.
	 * @param Callback Called once with the answer. An unknown part or method is refused "invalidRequest"; a project
	 *     without a Game Backend is refused "notConfigured"; arguments that are not a JSON array are refused at once.
	 */
	UFUNCTION(BlueprintCallable, Category = "Discord Game Client")
	void Call(const FString& Part, const FString& Method, const FString& ArgumentsJson, FOnGameClientResult Callback);

	/** Raised for each Discord Game Client event: signedIn, signedOut, purchased, entitlementsChanged, sessionChanged. */
	UPROPERTY(BlueprintAssignable, Category = "Discord Game Client")
	FOnGameClientEvent OnGameClientEvent;

private:
	/** Completes the call a gameClient:result answers. An answer to no waiting call is ignored. */
	void HandleResult(const FWebMessage& Message);

	/** Raises OnGameClientEvent for a gameClient:event. */
	void HandleEvent(const FWebMessage& Message);

	/**
	 * Answers a call at once, without asking the page.
	 * @param Callback The call's callback.
	 * @param Status The answer's status.
	 * @param Reason The answer's reason.
	 * @param Message The answer's sentence.
	 */
	static void AnswerNow(const FOnGameClientResult& Callback, const FString& Status, const FString& Reason, const FString& Message);

	/**
	 * Reads a message's JSON text (or object) as fields.
	 * @param Message The page's message.
	 * @return The fields, or null when the data is not a JSON object.
	 */
	static TSharedPtr<FJsonObject> ReadFields(const FWebMessage& Message);

	/**
	 * Turns the page's result object into an FGameClientResult.
	 * @param ResultObject The result object, or null.
	 * @return The result; a missing result reads as "notSent".
	 */
	static FGameClientResult ToResult(const TSharedPtr<FJsonObject>& ResultObject);

	/** The bus the bridge posts on and listens to. */
	UPROPERTY()
	TObjectPtr<UWebMessageBus> Bus;

	/** The subscription to gameClient:result. */
	FWebMessageSubscription ResultSubscription;

	/** The subscription to gameClient:event. */
	FWebMessageSubscription EventSubscription;

	/** Calls waiting for their answer, by call id. */
	TMap<int32, FOnGameClientResult> PendingCalls;

	/** The id of the next call. */
	int32 NextCallId = 1;
};
