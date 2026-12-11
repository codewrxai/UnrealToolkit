// The value and message types of the web message bridge, and the Blueprint nodes that build and read them.

#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonValue.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "WebMessageTypes.generated.h"

/**
 * One JSON value carried by a web message: null, a boolean, a number, text, an array or an object.
 * Values are immutable once made, so copies share the same JSON tree safely.
 */
USTRUCT(BlueprintType)
struct UNREALTOOLKIT_API FWebMessageValue
{
	GENERATED_BODY()

	/** Makes a null value. */
	FWebMessageValue();

	/**
	 * Wraps an existing JSON value.
	 * @param InJsonValue The JSON value to carry. A null pointer means a JSON null.
	 */
	explicit FWebMessageValue(TSharedPtr<FJsonValue> InJsonValue);

	/** @return A value holding Text. */
	static FWebMessageValue FromText(const FString& Text);

	/** @return A value holding Number. */
	static FWebMessageValue FromNumber(double Number);

	/** @return A value holding bBoolean. */
	static FWebMessageValue FromBoolean(bool bBoolean);

	/** @return An array value holding Elements in order. */
	static FWebMessageValue FromArray(const TArray<FWebMessageValue>& Elements);

	/** @return An object value holding Fields. */
	static FWebMessageValue FromObject(const TMap<FString, FWebMessageValue>& Fields);

	/**
	 * Converts a struct to a JSON object value, field by field (FJsonObjectConverter).
	 * @param StructType The struct's reflection data.
	 * @param StructData The struct's memory.
	 * @return The object value, or a null value when the conversion fails.
	 */
	static FWebMessageValue FromStruct(const UStruct* StructType, const void* StructData);

	/**
	 * Parses JSON text of any kind (object, array, text, number, boolean or null).
	 * @param JsonText The JSON text.
	 * @param OutValue Receives the parsed value; a null value when parsing fails.
	 * @return True when JsonText was valid JSON.
	 */
	static bool FromJsonString(const FString& JsonText, FWebMessageValue& OutValue);

	/** @return The JSON value this value carries. Never null: a JSON null is an FJsonValueNull. */
	TSharedRef<FJsonValue> GetJsonValue() const;

	/** @return True when the value is a JSON null. */
	bool IsNull() const;

	/** @return The value as condensed JSON text, for example {"value":1}. */
	FString ToJsonString() const;

	/**
	 * Copies an object value into a struct, field by field (FJsonObjectConverter). Field names match case-insensitively.
	 * @param StructType The struct's reflection data.
	 * @param OutStructData The struct's memory, written in place.
	 * @return True when the value is an object and the conversion succeeded.
	 */
	bool ToStruct(const UStruct* StructType, void* OutStructData) const;

	/** @return True when both values hold equal JSON (deep comparison). */
	bool Equals(const FWebMessageValue& Other) const;

private:
	/** The JSON tree. Null means a JSON null. */
	TSharedPtr<FJsonValue> JsonValue;
};

/** One message received from, or sent to, the page that embeds the game. */
USTRUCT(BlueprintType)
struct UNREALTOOLKIT_API FWebMessage
{
	GENERATED_BODY()

	/** Message name, for example game:paused. */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	FName MessageName;

	/** Structured payload. Null when the message carries none. */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	FWebMessageValue Data;

	/** Raw bytes sent beside the payload. Empty when the message carries none. */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	TArray<uint8> Bytes;

	/** Set (above zero) when the sender asks for an answer: pass the message to Reply. Zero otherwise. */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	int32 RequestId = 0;

	/** Set (above zero) on a reply: the request id it answers. Zero otherwise. */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	int32 ReplyTo = 0;

	/** @return True when the sender waits for a Reply to this message. */
	bool IsRequest() const { return RequestId > 0; }
};

/** Handle of one Subscribe call. Pass it to Unsubscribe to stop receiving. */
USTRUCT(BlueprintType)
struct UNREALTOOLKIT_API FWebMessageSubscription
{
	GENERATED_BODY()

	/** The message name the subscription listens to. */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	FName MessageName;

	/** Unique id of the subscription within the bus. Zero for an invalid handle. */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	int64 SubscriptionId = 0;

	/** @return True when the handle came from a successful Subscribe call. */
	bool IsValid() const { return SubscriptionId > 0; }
};

/** Frame statistics the bus reports for the development-only debug:stats request (used by bt-optimize). */
USTRUCT(BlueprintType)
struct UNREALTOOLKIT_API FWebMessageBusStats
{
	GENERATED_BODY()

	/** Duration of the last frame, in milliseconds. */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	float FrameTimeMilliseconds = 0.0f;

	/** Draw calls the RHI issued in the last frame. */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	int32 DrawCalls = 0;

	/** Primitives (triangles, lines, points) the RHI drew in the last frame. */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	int32 PrimitivesDrawn = 0;

	/**
	 * Where DrawCalls comes from: "rhi" (the RHI's own counter, desktop RHIs), "webgpu" (the WebGPU RHI's draws per
	 * frame from its WEBGPU_FRAME log line, which the game logs when started with -WebGPUStats=N), or "scene" (mesh
	 * sections of the static meshes rendered in the last frames: main-pass draws only).
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	FString DrawCallsSource;

	/** Where PrimitivesDrawn comes from: "rhi" (the RHI's own counter) or "scene" (triangles of the rendered static meshes). */
	UPROPERTY(BlueprintReadOnly, Category = "Web Message Bus")
	FString PrimitivesSource;
};

/** Blueprint handler for one named message. */
DECLARE_DYNAMIC_DELEGATE_OneParam(FOnWebMessage, const FWebMessage&, Message);

/** Blueprint event carrying one message (listener components, request results). */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnWebMessageEvent, const FWebMessage&, Message);

/** Blueprint event raised once the page answered the handshake. */
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnWebMessageHostConnected);

/** C++ handler for one named message. */
DECLARE_DELEGATE_OneParam(FWebMessageNativeHandler, const FWebMessage&);

/** C++ event carrying one message. */
DECLARE_MULTICAST_DELEGATE_OneParam(FWebMessageNativeEvent, const FWebMessage&);

/** Blueprint nodes that make and read web message values. */
UCLASS()
class UNREALTOOLKIT_API UWebMessageValueLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** Makes a value holding text. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value", meta = (DisplayName = "Make Web Message Text"))
	static FWebMessageValue MakeText(const FString& Text);

	/** Makes a value holding a number. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value", meta = (DisplayName = "Make Web Message Number"))
	static FWebMessageValue MakeNumber(double Number);

	/** Makes a value holding a boolean. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value", meta = (DisplayName = "Make Web Message Boolean"))
	static FWebMessageValue MakeBoolean(bool bBoolean);

	/** Makes an array value from Elements, in order. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value", meta = (DisplayName = "Make Web Message Array"))
	static FWebMessageValue MakeArray(const TArray<FWebMessageValue>& Elements);

	/** Makes an object value from named Fields. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value", meta = (DisplayName = "Make Web Message Object"))
	static FWebMessageValue MakeObject(const TMap<FString, FWebMessageValue>& Fields);

	/**
	 * Parses JSON text into a value.
	 * @param JsonText Any JSON text, for example {"level":"/Game/Maps/Lvl_Test02"}.
	 * @param bValid False when the text is not valid JSON (the value is then null).
	 */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value", meta = (DisplayName = "Parse Web Message JSON"))
	static FWebMessageValue ParseJson(const FString& JsonText, bool& bValid);

	/** @return The value as condensed JSON text. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value", meta = (DisplayName = "To JSON String"))
	static FString ToJsonString(const FWebMessageValue& Value);

	/** @return The text the value holds; numbers and booleans are written out, anything else gives an empty string. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value")
	static FString AsText(const FWebMessageValue& Value);

	/** @return The number the value holds, or 0 when it holds no number. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value")
	static double AsNumber(const FWebMessageValue& Value);

	/** @return The boolean the value holds, or false when it holds no boolean. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value")
	static bool AsBoolean(const FWebMessageValue& Value);

	/** @return True when the value is a JSON null (for example a message with no payload). */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value")
	static bool IsNull(const FWebMessageValue& Value);

	/** @return The named field of an object value, or null when the value is no object or has no such field. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value")
	static FWebMessageValue GetField(const FWebMessageValue& Value, const FString& FieldName);

	/** @return The element at Index of an array value, or null when the value is no array or Index is out of range. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value")
	static FWebMessageValue GetElement(const FWebMessageValue& Value, int32 Index);

	/** @return The number of elements of an array value, or 0 for any other value. */
	UFUNCTION(BlueprintPure, Category = "Web Message Bus|Value")
	static int32 GetLength(const FWebMessageValue& Value);

	/**
	 * Copies an object value into any struct (wildcard pin). Field names match case-insensitively.
	 * @param Value The object value.
	 * @param OutStruct The struct to fill.
	 * @return True when the value is an object and every field could be read.
	 */
	UFUNCTION(BlueprintPure, CustomThunk, Category = "Web Message Bus|Value", meta = (CustomStructureParam = "OutStruct"))
	static bool ToStruct(const FWebMessageValue& Value, int32& OutStruct);
	DECLARE_FUNCTION(execToStruct);
};
