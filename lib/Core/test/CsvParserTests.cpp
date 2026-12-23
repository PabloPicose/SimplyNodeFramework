#include <SNFCore/CsvParser.h>
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace snf;

namespace {

using Row = CsvParser::Row;
using Rows = std::vector<Row>;

CsvOptions withoutHeader()
{
    CsvOptions options;
    options.hasHeader = false;
    return options;
}

/** Parses @p text without a header; a failure is reported and gives no rows. */
Rows parseRows(const std::string& text, const CsvOptions& options = withoutHeader())
{
    CsvParser parser(options);
    const auto loaded = parser.loadFromString(text);
    EXPECT_TRUE(loaded.isOk()) << (loaded.isErr() ? loaded.error().message : "");
    return parser.rows();
}

void expectParseError(const std::string& text, std::size_t line, const std::string& reason)
{
    CsvParser parser(withoutHeader());
    const auto loaded = parser.loadFromString(text);
    ASSERT_TRUE(loaded.isErr()) << text;
    EXPECT_EQ(loaded.error().code, CsvError::Code::ParseFailed);
    EXPECT_EQ(loaded.error().line, line);
    EXPECT_NE(loaded.error().message.find(reason), std::string::npos) << loaded.error().message;
    EXPECT_NE(loaded.error().message.find("line " + std::to_string(line)), std::string::npos) << loaded.error().message;
}

class CsvParserFileTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        const auto uniqueId = std::chrono::steady_clock::now().time_since_epoch().count();
        m_path = std::filesystem::temp_directory_path() / ("snf_csv_parser_test_" + std::to_string(uniqueId) + ".csv");
    }

    void TearDown() override
    {
        std::error_code errorCode;
        std::filesystem::remove(m_path, errorCode);
    }

    void write(const std::string& content) const { std::ofstream(m_path, std::ios::binary) << content; }

    std::filesystem::path m_path;
};

}  // namespace

TEST(CsvParserTest, IsEmptyBeforeLoading)
{
    const CsvParser parser;

    EXPECT_TRUE(parser.header().empty());
    EXPECT_EQ(parser.rowCount(), 0U);
    EXPECT_EQ(parser.columnCount(), 0U);
    EXPECT_EQ(parser.value(0, 0, "none"), "none");
}

TEST(CsvParserTest, ReadsHeaderAndRows)
{
    CsvParser parser;

    ASSERT_TRUE(parser.loadFromString("name,age\nAna,31\nLuis,42\n"));
    EXPECT_EQ(parser.header(), (Row{"name", "age"}));
    EXPECT_EQ(parser.rows(), (Rows{{"Ana", "31"}, {"Luis", "42"}}));
    EXPECT_EQ(parser.rowCount(), 2U);
    EXPECT_EQ(parser.columnCount(), 2U);
}

TEST(CsvParserTest, WithoutHeaderTheFirstRecordIsARow)
{
    CsvParser parser(withoutHeader());

    ASSERT_TRUE(parser.loadFromString("a,b,c\nd,e,f"));
    EXPECT_TRUE(parser.header().empty());
    EXPECT_EQ(parser.rows(), (Rows{{"a", "b", "c"}, {"d", "e", "f"}}));
    EXPECT_EQ(parser.columnCount(), 3U);
    EXPECT_FALSE(parser.columnIndex("a").has_value());
}

TEST(CsvParserTest, HeaderOnlyHasColumnsButNoRows)
{
    CsvParser parser;

    ASSERT_TRUE(parser.loadFromString("name,age\n"));
    EXPECT_EQ(parser.columnCount(), 2U);
    EXPECT_EQ(parser.rowCount(), 0U);
}

TEST(CsvParserTest, TextWithoutRecordsIsValid)
{
    EXPECT_TRUE(parseRows("").empty());
    EXPECT_TRUE(parseRows("\n\r\n\n").empty());
    EXPECT_TRUE(parseRows("\xEF\xBB\xBF").empty());
}

TEST(CsvParserTest, FindsValuesByColumnName)
{
    CsvParser parser;

    ASSERT_TRUE(parser.loadFromString("name,age\nAna,31\n"));
    EXPECT_EQ(parser.columnIndex("age"), std::optional<std::size_t>(1));
    EXPECT_FALSE(parser.columnIndex("Age").has_value());
    EXPECT_EQ(parser.value(0, "age"), "31");
    EXPECT_EQ(parser.value(0, 0), "Ana");
}

TEST(CsvParserTest, DefaultValueIsOnlyForMissingFields)
{
    CsvParser parser;

    ASSERT_TRUE(parser.loadFromString("name,age\nAna,\n"));
    EXPECT_EQ(parser.value(0, "age", "unknown"), "");
    EXPECT_EQ(parser.value(0, "city", "unknown"), "unknown");
    EXPECT_EQ(parser.value(1, "name", "unknown"), "unknown");
    EXPECT_EQ(parser.value(0, 2, "unknown"), "unknown");
}

TEST(CsvParserTest, RepeatedColumnNameFindsTheFirst)
{
    CsvParser parser;

    ASSERT_TRUE(parser.loadFromString("id,x,x\n1,2,3\n"));
    EXPECT_EQ(parser.value(0, "x"), "2");
    EXPECT_EQ(parser.value(0, 2), "3");
}

TEST(CsvParserTest, KeepsEmptyFields)
{
    EXPECT_EQ(parseRows(",,\n,b,\n"), (Rows{{"", "", ""}, {"", "b", ""}}));
    EXPECT_EQ(parseRows("a,"), (Rows{{"a", ""}}));
    EXPECT_EQ(parseRows("a,\"\""), (Rows{{"a", ""}}));
}

TEST(CsvParserTest, KeepsSpaces) { EXPECT_EQ(parseRows(" a , b\t\n"), (Rows{{" a ", " b\t"}})); }

TEST(CsvParserTest, AcceptsAnyLineEnding)
{
    const Rows expected{{"a", "b"}, {"c", "d"}};

    EXPECT_EQ(parseRows("a,b\nc,d\n"), expected);
    EXPECT_EQ(parseRows("a,b\r\nc,d\r\n"), expected);
    EXPECT_EQ(parseRows("a,b\rc,d\r"), expected);
    EXPECT_EQ(parseRows("a,b\r\nc,d"), expected);
}

TEST(CsvParserTest, SkipsEmptyLinesButNotEmptyQuotedFields)
{
    EXPECT_EQ(parseRows("\na\n\n\r\nb\n\n"), (Rows{{"a"}, {"b"}}));
    EXPECT_EQ(parseRows("a\n\"\"\nb\n"), (Rows{{"a"}, {""}, {"b"}}));
}

TEST(CsvParserTest, QuotedFieldHoldsDelimitersAndQuotes)
{
    EXPECT_EQ(parseRows("\"Perez, Ana\",\"said \"\"hi\"\"\"\n"), (Rows{{"Perez, Ana", "said \"hi\""}}));
    EXPECT_EQ(parseRows("\"\"\"\",x"), (Rows{{"\"", "x"}}));
}

TEST(CsvParserTest, QuotedFieldKeepsItsLineBreaks)
{
    EXPECT_EQ(parseRows("\"one\ntwo\r\nthree\rfour\",x\ny,z"), (Rows{{"one\ntwo\r\nthree\rfour", "x"}, {"y", "z"}}));
    EXPECT_EQ(parseRows("\"\n\n\""), (Rows{{"\n\n"}}));
}

TEST(CsvParserTest, SkipsByteOrderMarkOnlyAtTheStart)
{
    CsvParser parser;

    ASSERT_TRUE(parser.loadFromString("\xEF\xBB\xBF\"id\",name\n1,\xEF\xBB\xBFx\n"));
    EXPECT_EQ(parser.value(0, "id"), "1");
    EXPECT_EQ(parser.value(0, "name"), "\xEF\xBB\xBFx");
}

TEST(CsvParserTest, KeepsUtf8AndNulBytes)
{
    const std::string nul("a\0b", 3);

    EXPECT_EQ(parseRows("Espa\xC3\xB1"
                        "a," +
                        nul + "\n"),
              (Rows{{"Espa\xC3\xB1"
                     "a",
                     nul}}));
}

TEST(CsvParserTest, UsesTheConfiguredDelimiterAndQuote)
{
    CsvOptions options = withoutHeader();
    options.delimiter = ';';
    options.quote = '\'';
    EXPECT_EQ(parseRows("1,5;'a;b';\"c\"\n", options), (Rows{{"1,5", "a;b", "\"c\""}}));

    options.delimiter = '\t';
    EXPECT_EQ(parseRows("a\t\tb\n", options), (Rows{{"a", "", "b"}}));
}

TEST(CsvParserTest, RejectsInvalidOptions)
{
    const std::vector<std::pair<char, char>> invalid{{'"', '"'}, {'\n', '"'}, {'\r', '"'}, {',', '\n'}, {',', '\r'}};
    for (const auto& [delimiter, quote] : invalid) {
        CsvOptions options;
        options.delimiter = delimiter;
        options.quote = quote;
        CsvParser parser(options);

        const auto loaded = parser.loadFromString("a,b\n");
        ASSERT_TRUE(loaded.isErr());
        EXPECT_EQ(loaded.error().code, CsvError::Code::InvalidOptions);
        EXPECT_EQ(loaded.error().line, 0U);
    }
}

TEST(CsvParserTest, RejectsMalformedQuotes)
{
    expectParseError("a,b\nc,d\"e\n", 2, "Quote inside an unquoted field");
    expectParseError("a, \"b\"\n", 1, "Quote inside an unquoted field");
    expectParseError("\"a\"b,c\n", 1, "after a closing quote");
}

TEST(CsvParserTest, UnterminatedQuoteReportsWhereItStarts)
{
    expectParseError("a,b\nc,\"d\ne,f\ng,h\n", 2, "Unterminated");
    expectParseError("\"", 1, "Unterminated");
    expectParseError("\"a\"\"", 1, "Unterminated");
}

TEST(CsvParserTest, RejectsRowsWithAnotherNumberOfFields)
{
    expectParseError("a,b\nc\n", 2, "Expected 2 fields but found 1");
    expectParseError("a,b\nc,d,e\n", 2, "Expected 2 fields but found 3");
}

TEST(CsvParserTest, ErrorLineCountsQuotedAndEmptyLines)
{
    expectParseError("\"a\r\nb\",c\r\n\r\nd\r\n", 4, "Expected 2 fields but found 1");
}

TEST(CsvParserTest, AcceptsRaggedRowsWhenAllowed)
{
    CsvOptions options;
    options.allowRaggedRows = true;
    CsvParser parser(options);

    ASSERT_TRUE(parser.loadFromString("a,b\n1\n1,2,3\n"));
    EXPECT_EQ(parser.rows(), (Rows{{"1"}, {"1", "2", "3"}}));
    EXPECT_EQ(parser.columnCount(), 2U);
    EXPECT_EQ(parser.value(0, "b", "missing"), "missing");
    EXPECT_EQ(parser.value(1, 2), "3");
}

TEST(CsvParserTest, LoadingReplacesThePreviousData)
{
    CsvParser parser;

    ASSERT_TRUE(parser.loadFromString("a,b\n1,2\n"));
    ASSERT_TRUE(parser.loadFromString("c\n3\n4\n"));
    EXPECT_EQ(parser.header(), (Row{"c"}));
    EXPECT_EQ(parser.rows(), (Rows{{"3"}, {"4"}}));

    ASSERT_TRUE(parser.loadFromString(""));
    EXPECT_EQ(parser.columnCount(), 0U);
    EXPECT_EQ(parser.rowCount(), 0U);
}

TEST(CsvParserTest, FailureKeepsThePreviousData)
{
    CsvParser parser;

    ASSERT_TRUE(parser.loadFromString("a,b\n1,2\n"));
    ASSERT_TRUE(parser.loadFromString("c,d\n3,4\n5\n").isErr());
    ASSERT_TRUE(parser.load("/nonexistent/snf.csv").isErr());
    EXPECT_EQ(parser.header(), (Row{"a", "b"}));
    EXPECT_EQ(parser.rows(), (Rows{{"1", "2"}}));
}

TEST(CsvParserTest, ClearRemovesHeaderAndRows)
{
    CsvParser parser;

    ASSERT_TRUE(parser.loadFromString("a\n1\n"));
    parser.clear();
    EXPECT_TRUE(parser.header().empty());
    EXPECT_TRUE(parser.rows().empty());
}

TEST(CsvParserTest, ReadsManyRows)
{
    constexpr std::size_t Count = 50000;
    std::string text = "id,text\n";
    for (std::size_t i = 0; i < Count; ++i) {
        text += std::to_string(i) + ",\"row, " + std::to_string(i) + "\"\n";
    }
    CsvParser parser;

    ASSERT_TRUE(parser.loadFromString(text));
    ASSERT_EQ(parser.rowCount(), Count);
    EXPECT_EQ(parser.value(Count - 1, "text"), "row, 49999");
}

TEST_F(CsvParserFileTest, LoadsAFile)
{
    write("\xEF\xBB\xBFname,note\r\nAna,\"a\r\nb\"\r\n");
    CsvParser parser;

    ASSERT_TRUE(parser.load(m_path.string()));
    EXPECT_EQ(parser.value(0, "name"), "Ana");
    EXPECT_EQ(parser.value(0, "note"), "a\r\nb");
}

TEST_F(CsvParserFileTest, MissingFileReportsOpenFailed)
{
    CsvParser parser;

    const auto loaded = parser.load(m_path.string());
    ASSERT_TRUE(loaded.isErr());
    EXPECT_EQ(loaded.error().code, CsvError::Code::OpenFailed);
    EXPECT_NE(loaded.error().message.find(m_path.string()), std::string::npos) << loaded.error().message;
}

TEST_F(CsvParserFileTest, MalformedFileReportsTheLine)
{
    write("a,b\n1,2\n3\n");
    CsvParser parser;

    const auto loaded = parser.load(m_path.string());
    ASSERT_TRUE(loaded.isErr());
    EXPECT_EQ(loaded.error().code, CsvError::Code::ParseFailed);
    EXPECT_EQ(loaded.error().line, 3U);
}

TEST_F(CsvParserFileTest, DirectoryReportsReadFailed)
{
    CsvParser parser;

    const auto loaded = parser.load(std::filesystem::temp_directory_path().string());
    ASSERT_TRUE(loaded.isErr());
    EXPECT_EQ(loaded.error().code, CsvError::Code::ReadFailed);
}
