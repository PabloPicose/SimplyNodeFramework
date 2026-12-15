#include <gtest/gtest.h>

#include <SNFJson/JsonDocument.h>

#include <chrono>
#include <filesystem>
#include <fstream>

using namespace snf;

namespace {

std::filesystem::path makeTemporaryJsonPath()
{
    const auto uniqueId = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
           ("snf_json_document_test_" + std::to_string(uniqueId) + ".json");
}

class JsonDocumentTest : public ::testing::Test
{
protected:
    void TearDown() override
    {
        for (const auto& path : m_pathsToDelete) {
            std::error_code errorCode;
            std::filesystem::remove(path, errorCode);
        }
    }

    std::filesystem::path newTempPath()
    {
        auto path = makeTemporaryJsonPath();
        m_pathsToDelete.push_back(path);
        return path;
    }

private:
    std::vector<std::filesystem::path> m_pathsToDelete;
};

}  // namespace

TEST_F(JsonDocumentTest, ParseReadsObjectDocument)
{
    const auto document = JsonDocument::parse(R"({"name":"demo","items":[1,2,3]})");

    ASSERT_TRUE(document.isObject());
    const JsonObject root = document.object();
    EXPECT_EQ(root.value("name").asString(), "demo");
    EXPECT_EQ(root.value("items").asArray().at(2).asInt(), 3);
}

TEST_F(JsonDocumentTest, ParseReportsJsonParseErrorWithPosition)
{
    try {
        (void)JsonDocument::parse("{\n  \"name\": \n}");
        FAIL() << "Expected JsonParseError";
    } catch (const JsonParseError& error) {
        EXPECT_GT(error.byte(), 0U);
        EXPECT_GE(error.line(), 2U);
        EXPECT_GT(error.column(), 0U);
        EXPECT_NE(std::string(error.what()).find("JSON parse error"), std::string::npos);
    }
}

TEST_F(JsonDocumentTest, LoadFromStringReturnsFalseAndStoresErrorText)
{
    JsonDocument document(JsonObject{{"keep", true}});

    const auto result = document.loadFromString(R"({"broken": )");

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code(), JsonParseError::Code::ParseFailed);
    EXPECT_GT(result.error().line(), 0u);
    EXPECT_FALSE(document.errorText().empty());
    EXPECT_TRUE(document.object().value("keep").asBool());
}

TEST_F(JsonDocumentTest, FormatsDocumentForReadableOutput)
{
    JsonObject root;
    root.set("name", "demo");
    root.set("items", JsonArray{1, 2});

    const JsonDocument document(root);
    const std::string formatted = document.formatted(2);

    EXPECT_NE(formatted.find('\n'), std::string::npos);
    EXPECT_NE(formatted.find("  \"items\""), std::string::npos);
    EXPECT_EQ(document.toString(), R"({"items":[1,2],"name":"demo"})");
}

TEST_F(JsonDocumentTest, SavesAndLoadsFile)
{
    JsonObject root;
    root.set("name", "from-file");
    root.set("enabled", true);

    const auto path = newTempPath();
    const JsonDocument saved(root);

    ASSERT_TRUE(saved.save(path.string(), 2));

    const JsonDocument loaded = JsonDocument::fromFile(path.string());
    ASSERT_TRUE(loaded.isObject());
    EXPECT_EQ(loaded.object().value("name").asString(), "from-file");
    EXPECT_TRUE(loaded.object().value("enabled").asBool());
}

TEST_F(JsonDocumentTest, LoadReturnsOpenFailedForMissingFile)
{
    JsonDocument document;
    const auto path = newTempPath();

    const auto result = document.load(path.string());

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code(), JsonParseError::Code::OpenFailed);
    EXPECT_NE(std::string(result.error().what()).find(path.string()), std::string::npos);
    EXPECT_EQ(document.errorText(), result.error().what());
}

TEST_F(JsonDocumentTest, LoadReturnsReadFailedForADirectory)
{
    JsonDocument document;
    const auto directory = std::filesystem::temp_directory_path();

    const auto result = document.load(directory.string());

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code(), JsonParseError::Code::ReadFailed);
}

TEST_F(JsonDocumentTest, LoadReturnsParseFailedWithPositionForABrokenFile)
{
    const auto path = newTempPath();
    {
        std::ofstream output(path);
        output << "{\n  \"name\": }";
    }

    JsonDocument document;
    const auto result = document.load(path.string());

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code(), JsonParseError::Code::ParseFailed);
    EXPECT_EQ(result.error().line(), 2u);
}

TEST_F(JsonDocumentTest, SaveReportsWhyItFailed)
{
    const JsonDocument document(JsonObject{{"a", 1}});

    const auto missingDirectory = document.save("/no/such/directory/doc.json");
    ASSERT_TRUE(missingDirectory.isErr());
    EXPECT_EQ(missingDirectory.error().code(), JsonParseError::Code::OpenFailed);
    EXPECT_NE(std::string(missingDirectory.error().what()).find("/no/such/directory/doc.json"), std::string::npos);

    if (std::filesystem::exists("/dev/full")) {
        const auto full = document.save("/dev/full");
        ASSERT_TRUE(full.isErr());
        EXPECT_EQ(full.error().code(), JsonParseError::Code::WriteFailed);
    }
}

TEST_F(JsonDocumentTest, TryParseReturnsDocument)
{
    const auto result = JsonDocument::tryParse(R"({"name":"demo"})");

    ASSERT_TRUE(result.isOk());
    EXPECT_TRUE(result.value().isObject());
}

TEST_F(JsonDocumentTest, TryParseReturnsErrorWithPosition)
{
    const auto result = JsonDocument::tryParse("{\n  \"name\": }");

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().line(), 2u);
    EXPECT_GT(result.error().column(), 1u);
}

TEST_F(JsonDocumentTest, TryParseReturnsErrorForNumberOutOfRange)
{
    const auto result = JsonDocument::tryParse("1e400");

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().line(), 0u);
    EXPECT_EQ(result.error().code(), JsonParseError::Code::ParseFailed);
}
