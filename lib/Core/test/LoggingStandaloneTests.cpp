// Logging.h must be the only SNF include of this file: it checks that the header compiles on its own.
#include <SNFCore/Logging.h>

#include <gtest/gtest.h>

TEST(LoggingStandalone, MacrosWithoutApplicationDiscardTheMessage)
{
    ASSERT_EQ(snf::Application::instance(), nullptr);
    ASSERT_EQ(snf::detail::globalLogger(), nullptr);

    sDebug() << "debug " << 1;
    sInfo() << "info " << 2.5;
    sWarning() << "warning " << true;
    sError() << "error " << 'c';
    sCritical() << "critical";
}

TEST(LoggingStandalone, MacrosReachTheApplicationLogger)
{
    snf::Application app(0, nullptr);
    app.logger().clearSinks();

    const auto before = app.logger().stats().enqueued;
    sDebug() << "debug";
    sInfo() << "info";
    sWarning() << "warning";
    sError() << "error";
    sCritical() << "critical";

    EXPECT_EQ(app.logger().stats().enqueued, before + 5);
}
