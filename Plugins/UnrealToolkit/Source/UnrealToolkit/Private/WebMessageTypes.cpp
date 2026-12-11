#include "WebMessageTypes.h"

#include "Dom/JsonObject.h"
#include "JsonObjectConverter.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace UnrealToolkit::ValueText
{
	/** Writer that emits JSON with no whitespace, the form every message travels in. */
	using FCondensedWriterFactory = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>;

	/**
	 * Serializes one JSON value of any kind. The engine's writer starts with an object or an array, so the value is
	 * written as the only element of an array and the brackets are cut off.
	 */
	static FString SerializeValue(const TSharedRef<FJsonValue>& JsonValue)
	{
		TArray<TSharedPtr<FJsonValue>> Wrapper;
		Wrapper.Add(JsonValue);
		FString ArrayText;
		FJsonSerializer::Serialize(Wrapper, FCondensedWriterFactory::Create(&ArrayText));
		const int32 BracketCount = 2;
		return ArrayText.Mid(1, ArrayText.Len() - BracketCount);
	}

	/** Parses one JSON value of any kind, wrapped in an array for the same reason as SerializeValue. */
	static TSharedPtr<FJsonValue> ParseValue(const FString& JsonText)
	{
		TArray<TSharedPtr<FJsonValue>> Wrapper;
		const TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(TEXT("[") + JsonText + TEXT("]"));
		if (!FJsonSerializer::Deserialize(Reader, Wrapper) || Wrapper.Num() != 1)
		{
			return nullptr;
		}
		return Wrapper[0];
	}
}

FWebMessageValue::FWebMessageValue()
{
}

FWebMessageValue::FWebMessageValue(TSharedPtr<FJsonValue> InJsonValue)
	: JsonValue(MoveTemp(InJsonValue))
{
}

FWebMessageValue FWebMessageValue::FromText(const FString& Text)
{
	return FWebMessageValue(MakeShared<FJsonValueString>(Text));
}

FWebMessageValue FWebMessageValue::FromNumber(double Number)
{
	return FWebMessageValue(MakeShared<FJsonValueNumber>(Number));
}

FWebMessageValue FWebMessageValue::FromBoolean(bool bBoolean)
{
	return FWebMessageValue(MakeShared<FJsonValueBoolean>(bBoolean));
}

FWebMessageValue FWebMessageValue::FromArray(const TArray<FWebMessageValue>& Elements)
{
	TArray<TSharedPtr<FJsonValue>> JsonElements;
	JsonElements.Reserve(Elements.Num());
	for (const FWebMessageValue& Element : Elements)
	{
		JsonElements.Add(Element.GetJsonValue());
	}
	return FWebMessageValue(MakeShared<FJsonValueArray>(JsonElements));
}

FWebMessageValue FWebMessageValue::FromObject(const TMap<FString, FWebMessageValue>& Fields)
{
	const TSharedRef<FJsonObject> JsonObject = MakeShared<FJsonObject>();
	for (const TPair<FString, FWebMessageValue>& Field : Fields)
	{
		JsonObject->SetField(Field.Key, Field.Value.GetJsonValue());
	}
	return FWebMessageValue(MakeShared<FJsonValueObject>(JsonObject));
}

FWebMessageValue FWebMessageValue::FromStruct(const UStruct* StructType, const void* StructData)
{
	if (StructType == nullptr || StructData == nullptr)
	{
		return FWebMessageValue();
	}
	const TSharedRef<FJsonObject> JsonObject = MakeShared<FJsonObject>();
	if (!FJsonObjectConverter::UStructToJsonObject(StructType, StructData, JsonObject))
	{
		return FWebMessageValue();
	}
	return FWebMessageValue(MakeShared<FJsonValueObject>(JsonObject));
}

bool FWebMessageValue::FromJsonString(const FString& JsonText, FWebMessageValue& OutValue)
{
	const TSharedPtr<FJsonValue> Parsed = UnrealToolkit::ValueText::ParseValue(JsonText);
	OutValue = FWebMessageValue(Parsed);
	return Parsed.IsValid();
}

TSharedRef<FJsonValue> FWebMessageValue::GetJsonValue() const
{
	if (JsonValue.IsValid())
	{
		return JsonValue.ToSharedRef();
	}
	return MakeShared<FJsonValueNull>();
}

bool FWebMessageValue::IsNull() const
{
	return !JsonValue.IsValid() || JsonValue->IsNull();
}

FString FWebMessageValue::ToJsonString() const
{
	return UnrealToolkit::ValueText::SerializeValue(GetJsonValue());
}

bool FWebMessageValue::ToStruct(const UStruct* StructType, void* OutStructData) const
{
	const TSharedPtr<FJsonObject>* JsonObject = nullptr;
	if (StructType == nullptr || OutStructData == nullptr || IsNull() || !JsonValue->TryGetObject(JsonObject))
	{
		return false;
	}
	return FJsonObjectConverter::JsonObjectToUStruct(JsonObject->ToSharedRef(), StructType, OutStructData);
}

bool FWebMessageValue::Equals(const FWebMessageValue& Other) const
{
	return FJsonValue::CompareEqual(*GetJsonValue(), *Other.GetJsonValue());
}

FWebMessageValue UWebMessageValueLibrary::MakeText(const FString& Text)
{
	return FWebMessageValue::FromText(Text);
}

FWebMessageValue UWebMessageValueLibrary::MakeNumber(double Number)
{
	return FWebMessageValue::FromNumber(Number);
}

FWebMessageValue UWebMessageValueLibrary::MakeBoolean(bool bBoolean)
{
	return FWebMessageValue::FromBoolean(bBoolean);
}

FWebMessageValue UWebMessageValueLibrary::MakeArray(const TArray<FWebMessageValue>& Elements)
{
	return FWebMessageValue::FromArray(Elements);
}

FWebMessageValue UWebMessageValueLibrary::MakeObject(const TMap<FString, FWebMessageValue>& Fields)
{
	return FWebMessageValue::FromObject(Fields);
}

FWebMessageValue UWebMessageValueLibrary::ParseJson(const FString& JsonText, bool& bValid)
{
	FWebMessageValue Parsed;
	bValid = FWebMessageValue::FromJsonString(JsonText, Parsed);
	return Parsed;
}

FString UWebMessageValueLibrary::ToJsonString(const FWebMessageValue& Value)
{
	return Value.ToJsonString();
}

FString UWebMessageValueLibrary::AsText(const FWebMessageValue& Value)
{
	FString Text;
	if (!Value.IsNull())
	{
		Value.GetJsonValue()->TryGetString(Text);
	}
	return Text;
}

double UWebMessageValueLibrary::AsNumber(const FWebMessageValue& Value)
{
	double Number = 0.0;
	if (!Value.IsNull())
	{
		Value.GetJsonValue()->TryGetNumber(Number);
	}
	return Number;
}

bool UWebMessageValueLibrary::AsBoolean(const FWebMessageValue& Value)
{
	bool bBoolean = false;
	if (!Value.IsNull())
	{
		Value.GetJsonValue()->TryGetBool(bBoolean);
	}
	return bBoolean;
}

bool UWebMessageValueLibrary::IsNull(const FWebMessageValue& Value)
{
	return Value.IsNull();
}

FWebMessageValue UWebMessageValueLibrary::GetField(const FWebMessageValue& Value, const FString& FieldName)
{
	const TSharedPtr<FJsonObject>* JsonObject = nullptr;
	if (Value.IsNull() || !Value.GetJsonValue()->TryGetObject(JsonObject))
	{
		return FWebMessageValue();
	}
	return FWebMessageValue((*JsonObject)->TryGetField(FieldName));
}

FWebMessageValue UWebMessageValueLibrary::GetElement(const FWebMessageValue& Value, int32 Index)
{
	const TArray<TSharedPtr<FJsonValue>>* JsonArray = nullptr;
	if (Value.IsNull() || !Value.GetJsonValue()->TryGetArray(JsonArray) || !JsonArray->IsValidIndex(Index))
	{
		return FWebMessageValue();
	}
	return FWebMessageValue((*JsonArray)[Index]);
}

int32 UWebMessageValueLibrary::GetLength(const FWebMessageValue& Value)
{
	const TArray<TSharedPtr<FJsonValue>>* JsonArray = nullptr;
	if (Value.IsNull() || !Value.GetJsonValue()->TryGetArray(JsonArray))
	{
		return 0;
	}
	return JsonArray->Num();
}

bool UWebMessageValueLibrary::ToStruct(const FWebMessageValue& Value, int32& OutStruct)
{
	// Never called: the custom thunk below reads the wildcard pin's real struct type.
	checkNoEntry();
	return false;
}

DEFINE_FUNCTION(UWebMessageValueLibrary::execToStruct)
{
	P_GET_STRUCT_REF(FWebMessageValue, Value);

	Stack.MostRecentProperty = nullptr;
	Stack.StepCompiledIn<FStructProperty>(nullptr);
	const FStructProperty* StructProperty = CastField<FStructProperty>(Stack.MostRecentProperty);
	void* StructData = Stack.MostRecentPropertyAddress;
	P_FINISH;

	if (StructProperty == nullptr || StructData == nullptr)
	{
		*static_cast<bool*>(RESULT_PARAM) = false;
		return;
	}
	P_NATIVE_BEGIN;
	*static_cast<bool*>(RESULT_PARAM) = Value.ToStruct(StructProperty->Struct, StructData);
	P_NATIVE_END;
}
