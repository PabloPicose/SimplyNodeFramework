#include <gtest/gtest.h>

#include <SNFJson/JsonArray.h>
#include <SNFJson/JsonObject.h>
#include <SNFJson/JsonValue.h>
#include <SNFJson/JsonVariant.h>

#include <string>
#include <vector>

using namespace snf;

TEST(JsonValueTest, StoresPrimitiveTypes)
{
    EXPECT_TRUE(JsonValue().isNull());
    EXPECT_TRUE(JsonValue(nullptr).isNull());
    EXPECT_TRUE(JsonValue(true).isBool());
    EXPECT_TRUE(JsonValue(42).isInteger());
    EXPECT_TRUE(JsonValue(42U).isUnsigned());
    EXPECT_TRUE(JsonValue(3.5).isFloat());
    EXPECT_TRUE(JsonValue("hello").isString());

    EXPECT_TRUE(JsonValue(true).asBool());
    EXPECT_EQ(JsonValue(42).asInt(), 42);
    EXPECT_EQ(JsonValue(42ULL).asUInt64(), 42ULL);
    EXPECT_DOUBLE_EQ(JsonValue(3.5).asDouble(), 3.5);
    EXPECT_EQ(JsonValue("hello").asString(), "hello");
}

TEST(JsonValueTest, WrapsObjectAndArray)
{
    JsonObject object;
    object.set("name", "SNF");
    object.set("enabled", true);

    JsonArray array;
    array.append(1);
    array.append(object);

    const JsonValue objectValue(object);
    const JsonValue arrayValue(array);

    ASSERT_TRUE(objectValue.isObject());
    ASSERT_TRUE(arrayValue.isArray());
    EXPECT_EQ(objectValue.asObject().value("name").asString(), "SNF");
    EXPECT_EQ(arrayValue.asArray().at(1).asObject().value("enabled").asBool(), true);
}

TEST(JsonValueTest, SerializesCompactAndFormattedText)
{
    JsonObject object;
    object.set("name", "demo");
    object.set("count", 2);

    const JsonValue value(object);

    EXPECT_EQ(value.toString(), R"({"count":2,"name":"demo"})");
    EXPECT_NE(value.formatted(2).find("\n  \"count\": 2"), std::string::npos);
}

TEST(JsonValueTest, EqualityComparesJsonContent)
{
    JsonObject first;
    first.set("a", 1);

    JsonObject second;
    second.set("a", 1);

    JsonObject third;
    third.set("a", 2);

    EXPECT_EQ(JsonValue(first), JsonValue(second));
    EXPECT_NE(JsonValue(first), JsonValue(third));
}

TEST(JsonValueTest, AsStringOr)
{
    EXPECT_EQ(snf::JsonValue("a").asStringOr("x"), "a");
    EXPECT_EQ(snf::JsonValue().asStringOr(), "");
    EXPECT_EQ(snf::JsonValue(1).asStringOr("x"), "x");
    EXPECT_EQ(snf::JsonObject().value("missing").asStringOr("x"), "x");
}

TEST(JsonValueTest, AsObjectOr)
{
    snf::JsonObject object;
    object.set("a", 1);
    snf::JsonObject fallback;
    fallback.set("b", 2);

    EXPECT_TRUE(snf::JsonValue(object).asObjectOr().contains("a"));
    EXPECT_TRUE(snf::JsonValue(object).asObjectOr(fallback).contains("a"));
    EXPECT_FALSE(snf::JsonValue(1).asObjectOr().contains("a"));
    EXPECT_TRUE(snf::JsonValue().asObjectOr(fallback).contains("b"));
}

TEST(JsonVariantTest, ToVariant)
{
    EXPECT_EQ(snf::toVariant(snf::JsonValue()), snf::Variant());
    EXPECT_EQ(snf::toVariant(snf::JsonValue::object()), snf::Variant());
    EXPECT_EQ(snf::toVariant(true), snf::Variant(true));
    EXPECT_EQ(snf::toVariant(9007199254740993LL), snf::Variant(std::int64_t{9007199254740993}));
    EXPECT_EQ(snf::toVariant(18446744073709551615ULL), snf::Variant(18446744073709551615.0));
    EXPECT_EQ(snf::toVariant(1.5), snf::Variant(1.5));
    EXPECT_EQ(snf::toVariant("a"), snf::Variant("a"));

    snf::JsonArray array;
    array.append("a");
    array.append(2);
    array.append(nullptr);
    EXPECT_EQ(snf::toVariant(array), snf::Variant(std::vector<std::string>{"a", "2", ""}));
}

TEST(JsonVariantTest, ToJsonValue)
{
    EXPECT_TRUE(snf::toJsonValue(snf::Variant()).isNull());
    EXPECT_TRUE(snf::toJsonValue(snf::Variant(snf::ModelColor{})).isNull());
    EXPECT_EQ(snf::toJsonValue(true), snf::JsonValue(true));
    EXPECT_EQ(snf::toJsonValue(7), snf::JsonValue(7));
    EXPECT_EQ(snf::toJsonValue(1.5), snf::JsonValue(1.5));
    EXPECT_EQ(snf::toJsonValue("a"), snf::JsonValue("a"));
    EXPECT_EQ(snf::toJsonValue(std::vector<std::string>{"a", "b"}).toString(), "[\"a\",\"b\"]");
}
