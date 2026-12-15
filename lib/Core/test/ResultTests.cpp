#include <SNFCore/Result.h>
#include <gtest/gtest.h>

#include <memory>
#include <string>

using namespace snf;

namespace {

using IntResult = Result<int, std::string>;

}  // namespace

TEST(ResultTest, OkHoldsValue)
{
    const auto result = IntResult::ok(7);

    ASSERT_TRUE(result.isOk());
    ASSERT_TRUE(static_cast<bool>(result));
    EXPECT_EQ(result.value(), 7);
    EXPECT_EQ(result.valueOr(1), 7);
    EXPECT_THROW(static_cast<void>(result.error()), BadResultAccess);
}

TEST(ResultTest, ErrHoldsError)
{
    const auto result = IntResult::err("boom");

    ASSERT_TRUE(result.isErr());
    ASSERT_FALSE(static_cast<bool>(result));
    EXPECT_EQ(result.error(), "boom");
    EXPECT_EQ(result.valueOr(1), 1);
    EXPECT_THROW(static_cast<void>(result.value()), BadResultAccess);
}

TEST(ResultTest, ValueAndErrorMayShareType)
{
    using StringResult = Result<std::string, std::string>;

    EXPECT_TRUE(StringResult::ok("a").isOk());
    EXPECT_TRUE(StringResult::err("a").isErr());
}

TEST(ResultTest, MoveOnlyValueCanBeTakenOut)
{
    auto result = Result<std::unique_ptr<int>, std::string>::ok(std::make_unique<int>(3));

    const std::unique_ptr<int> value = std::move(result).value();

    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, 3);
}

TEST(ResultTest, MapTransformsValueAndKeepsError)
{
    const auto twice = [](int value) { return std::to_string(value * 2); };

    EXPECT_EQ(IntResult::ok(4).map(twice).value(), "8");
    EXPECT_EQ(IntResult::err("boom").map(twice).error(), "boom");
}

TEST(ResultTest, AndThenChainsAndStopsAtFirstError)
{
    const auto positive = [](int value) { return value > 0 ? IntResult::ok(value) : IntResult::err("not positive"); };

    EXPECT_EQ(IntResult::ok(4).andThen(positive).value(), 4);
    EXPECT_EQ(IntResult::ok(-4).andThen(positive).error(), "not positive");
    EXPECT_EQ(IntResult::err("boom").andThen(positive).error(), "boom");
}

namespace {

using VoidResult = Result<void, std::string>;

}  // namespace

TEST(ResultVoidTest, OkHoldsNoValueAndNoError)
{
    const auto result = VoidResult::ok();

    ASSERT_TRUE(result.isOk());
    ASSERT_FALSE(result.isErr());
    ASSERT_TRUE(static_cast<bool>(result));
    EXPECT_NO_THROW(result.value());
    EXPECT_THROW(static_cast<void>(result.error()), BadResultAccess);
}

TEST(ResultVoidTest, ErrHoldsError)
{
    const auto result = VoidResult::err("boom");

    ASSERT_TRUE(result.isErr());
    ASSERT_FALSE(static_cast<bool>(result));
    EXPECT_EQ(result.error(), "boom");
    EXPECT_THROW(result.value(), BadResultAccess);
}

TEST(ResultVoidTest, MapProducesValueAndKeepsError)
{
    const auto answer = [] { return 42; };

    EXPECT_EQ(VoidResult::ok().map(answer).value(), 42);
    EXPECT_EQ(VoidResult::err("boom").map(answer).error(), "boom");
}

TEST(ResultVoidTest, AndThenChainsAndStopsAtFirstError)
{
    const auto next = [] { return IntResult::ok(5); };

    EXPECT_EQ(VoidResult::ok().andThen(next).value(), 5);
    EXPECT_EQ(VoidResult::err("boom").andThen(next).error(), "boom");
}

TEST(ResultVoidTest, ErrorCanBeTakenOut)
{
    auto result = VoidResult::err("moved");

    EXPECT_EQ(std::move(result).error(), "moved");
}
