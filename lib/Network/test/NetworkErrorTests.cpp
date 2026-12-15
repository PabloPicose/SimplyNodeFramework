#include <gtest/gtest.h>

#include <SNFNetwork/NetworkError.h>

#include <cerrno>

using namespace snf;

TEST(NetworkErrorTests, fromErrnoMapsTheCommonCauses)
{
    EXPECT_EQ(NetworkError::fromErrno(EADDRINUSE, "bind").code, NetworkError::Code::AddressInUse);
    EXPECT_EQ(NetworkError::fromErrno(EADDRNOTAVAIL, "bind").code, NetworkError::Code::AddressNotAvailable);
    EXPECT_EQ(NetworkError::fromErrno(EACCES, "bind").code, NetworkError::Code::PermissionDenied);
    EXPECT_EQ(NetworkError::fromErrno(EPERM, "bind").code, NetworkError::Code::PermissionDenied);
    EXPECT_EQ(NetworkError::fromErrno(ENAMETOOLONG, "bind").code, NetworkError::Code::PathTooLong);
    EXPECT_EQ(NetworkError::fromErrno(EAGAIN, "send").code, NetworkError::Code::WouldBlock);
    EXPECT_EQ(NetworkError::fromErrno(EMSGSIZE, "send").code, NetworkError::Code::MessageTooLarge);
    EXPECT_EQ(NetworkError::fromErrno(ENOTCONN, "send").code, NetworkError::Code::NotConnected);
    EXPECT_EQ(NetworkError::fromErrno(EMFILE, "socket").code, NetworkError::Code::SocketFailed);
}

TEST(NetworkErrorTests, fromErrnoKeepsTheContextAndTheSystemError)
{
    const NetworkError error = NetworkError::fromErrno(EADDRINUSE, "bind() failed");

    EXPECT_EQ(error.sysError, EADDRINUSE);
    EXPECT_NE(error.message.find("bind() failed"), std::string::npos);
    EXPECT_NE(error.message.find("Address already in use"), std::string::npos);
}
