#pragma once

/**
 * @file Process.h
 * @brief Non-blocking child-process management with signal-based I/O.
 * @ingroup SNFCore_Process
 */

#include <SNFCore/ByteArray.h>
#include <SNFCore/Connection.h>
#include <SNFCore/IODevice.h>
#include <SNFCore/Node.h>
#include <SNFCore/Result.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace snf {

class Pipe;
class Timer;
class EventLoop;

/**
 * @enum ProcessState
 * @ingroup SNFCore_Process
 * @brief Lifecycle state of a Process instance.
 */
enum class ProcessState {
    NotRunning,
    Starting,
    Running,
};

/**
 * @enum ProcessExitStatus
 * @ingroup SNFCore_Process
 * @brief Indicates how the process terminated.
 */
enum class ProcessExitStatus {
    NormalExit,
    CrashExit,
};

/**
 * @enum ProcessError
 * @ingroup SNFCore_Process
 * @brief Why Process::start() did not start the program.
 */
enum class ProcessError {
    EmptyProgram,
    AlreadyRunning,
    PipeFailed,
    ForkFailed,
    ExecFailed,  ///< The program does not exist or cannot be executed.
    Timeout,     ///< waitForFinished() ran out of time. The process keeps running.
    WaitFailed,  ///< waitForFinished() could not wait: `waitpid()` failed or the process has no valid pid.
    Gone,        ///< The Process was destroyed before waitForFinished() could run.
};

/**
 * @class Process
 * @ingroup SNFCore_Process
 * @brief Non-blocking child process wrapper inspired by QProcess.
 *
 * Process starts child programs asynchronously and exposes all activity through
 * signals. Stdout and stderr can be consumed separately or merged into stdout.
 * Stdin writes are buffered and flushed when the pipe becomes writable.
 *
 * @note Process is available only in native Linux builds. It is excluded from
 *       WebAssembly builds.
 */
class Process final : public Node
{
public:
    explicit Process(Node* parent = nullptr);
    ~Process() override;

    /** @brief `true`: it watches the child's pipes through the owner EventLoop, so it cannot live in a TaskPool. */
    bool requiresEventLoop() const override { return true; }

    /** @brief Cause of a failed start() or waitForFinished(). A start failure is also emitted through `errorOccurred`.
     */
    struct Error {
        ProcessError code = ProcessError::ExecFailed;
        std::string message;
    };

    /**
     * @brief Starts @p program and returns once it is running or has failed to start.
     *
     * Called from a thread other than the owner's, the start is posted to the owner and the result
     * is Ok if it was accepted: a failure is then reported only through `errorOccurred`.
     *
     * @return `Ok`, or an `Error`: `AlreadyRunning`, `EmptyProgram`, `PipeFailed`, `ForkFailed` or `ExecFailed`.
     *         A failure is also emitted through `errorOccurred`.
     */
    Result<void, Error> start(const std::string& program, const std::vector<std::string>& arguments = {});
    /**
     * @brief Waits until the process has exited, processing its last output.
     * @param timeoutMs Time limit in milliseconds; a negative value waits forever.
     * @return `Ok` if the process has exited, or was not running. Otherwise an `Error`: `Timeout`,
     *         `WaitFailed` (also emitted through `errorOccurred`) or `Gone`. From a thread other than the
     *         owner's, the wait runs on the owner, whose loop must be running.
     */
    Result<void, Error> waitForFinished(int timeoutMs = 30000);
    void terminate();
    void kill();

    std::size_t write(ByteArray data);
    std::size_t write(const std::string& data);
    void closeWriteChannel();

    /**
     * @brief The child's streams as devices, owned by this Process.
     *
     * Output that arrived stays readable from standardOutput() and standardError() after `finished`.
     * Their `readyRead` is the one that Process forwards as `readyReadStandardOutput` and
     * `readyReadStandardError`. Do not close them: use closeWriteChannel() and terminate().
     */
    IODevice* standardInput() const;
    IODevice* standardOutput() const;
    IODevice* standardError() const;

    ByteArray readAllStandardOutput();
    ByteArray readAllStandardError();

    void setWorkingDirectory(const std::string& workingDirectory);
    std::string workingDirectory() const;

    void setEnvironment(const std::vector<std::string>& environment);
    std::vector<std::string> environment() const;
    void setInheritParentEnvironment(bool inherit);
    bool inheritParentEnvironment() const;

    void setMergedChannels(bool merged);
    bool mergedChannels() const;

    ProcessState state() const;
    int processId() const;

    Signal<>                         started;
    Signal<>                         readyReadStandardOutput;
    Signal<>                         readyReadStandardError;
    Signal<std::size_t>              bytesWritten;
    Signal<int, ProcessExitStatus>   finished;
    Signal<ProcessState>             stateChanged;
    Signal<std::string>              errorOccurred;

protected:
    void update() override;
private:
    Result<void, Error> startImpl(std::string program, std::vector<std::string> arguments);
    void reportPipeError(const std::string& message);
    Result<void, Error> failStart(ProcessError code, std::string message);
    void terminateImpl(bool forceKill);
    std::size_t writeImpl(ByteArray data);

    void setState(ProcessState state);
    void beginExitPolling();
    void pollChildExit();
    void handleChildExit(int waitStatus);
    void finishExit();

    void cleanupProcessResources();

    void emitStarted();
    void emitReadyReadStandardOutput();
    void emitReadyReadStandardError();
    void emitBytesWritten(std::size_t written);
    void emitFinished(int exitCode, ProcessExitStatus exitStatus);
    void emitStateChanged(ProcessState state);
    void emitErrorOccurred(std::string message);

private:
    mutable std::mutex m_mutex;

    ProcessState m_state = ProcessState::NotRunning;
    int m_pid = -1;
    std::optional<int> m_exitStatus;  ///< Set while the exit is being delivered.

    bool m_mergedChannels = false;
    bool m_inheritParentEnvironment = true;

    std::string m_program;
    std::vector<std::string> m_arguments;
    std::string m_workingDirectory;
    std::vector<std::string> m_environment;

    Pipe* m_stdin = nullptr;  ///< Child nodes, as the timer below.
    Pipe* m_stdout = nullptr;
    Pipe* m_stderr = nullptr;
    Timer* m_exitPollTimer = nullptr;
};

}  // namespace snf
