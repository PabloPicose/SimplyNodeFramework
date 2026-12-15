#include <SNFCore/Application.h>
#include <SNFCore/IODevice.h>
#include <SNFCore/Pipe.h>
#include <gtest/gtest.h>
#include <unistd.h>

#include <string>

using namespace snf;

namespace {

/** Moves what @p source has to @p destination. Knows nothing of the concrete types. */
std::size_t transfer(IODevice& source, IODevice& destination)
{
    return destination.write(source.readAll());
}

class IODeviceTest : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }

    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

    Application* app = nullptr;
};

struct PipePair {
    PipePair()
    {
        int fds[2] = {-1, -1};
        EXPECT_EQ(::pipe(fds), 0);
        reader.openForReading(fds[0]);
        writer.openForWriting(fds[1]);
    }

    Pipe reader;
    Pipe writer;
};

}  // namespace

TEST_F(IODeviceTest, StreamDeviceIsAnIODevice)
{
    PipePair pair;
    IODevice& reader = pair.reader;
    IODevice& writer = pair.writer;

    EXPECT_TRUE(reader.isOpen());
    EXPECT_TRUE(writer.isOpen());

    reader.close();
    EXPECT_FALSE(reader.isOpen());
}

TEST_F(IODeviceTest, GenericCodeMovesBytesBetweenPipes)
{
    PipePair first;
    PipePair second;

    first.writer.write(std::string("hello"));
    first.reader.readPending();

    IODevice& source = first.reader;
    IODevice& destination = second.writer;
    EXPECT_EQ(source.bytesAvailable(), 5u);
    EXPECT_EQ(transfer(source, destination), 5u);
    EXPECT_EQ(source.bytesAvailable(), 0u);

    second.reader.readPending();
    EXPECT_EQ(second.reader.readAll().toString(), "hello");
}

TEST_F(IODeviceTest, ErrorStringKeepsTheLastErrorOfTheDevice)
{
    PipePair pair;
    IODevice& writer = pair.writer;
    EXPECT_TRUE(writer.errorString().empty());

    std::string reported;
    writer.errorOccurred.connect([&reported](const std::string& message) { reported = message; });

    // Written on a descriptor that is not a pipe end: the failure is not EPIPE.
    ::close(pair.writer.descriptor());
    pair.writer.write(std::string("x"));

    EXPECT_FALSE(reported.empty());
    EXPECT_EQ(writer.errorString(), reported);
}
