#include "SNFCore/Process.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <future>
#include <memory>
#include <thread>
#include <utility>

#include "SNFCore/EventLoop.h"
#include "SNFCore/NodePtr.h"
#include "SNFCore/Pipe.h"
#include "SNFCore/Timer.h"

extern char** environ;

namespace snf {

namespace {

void closeFd(int& fd)
{
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

/** @brief In the child: makes @p fd the standard descriptor @p target, open across exec. */
void redirect(int fd, int target)
{
    if (fd == target) {
        ::fcntl(fd, F_SETFD, 0);
    } else {
        ::dup2(fd, target);
    }
}

std::vector<char*> makeArgv(const std::string& program,
                            const std::vector<std::string>& arguments,
                            std::vector<std::string>& storage)
{
    storage.clear();
    storage.reserve(arguments.size() + 1);
    storage.push_back(program);
    storage.insert(storage.end(), arguments.begin(), arguments.end());

    std::vector<char*> argv;
    argv.reserve(storage.size() + 1);
    for (std::string& entry : storage) {
        argv.push_back(entry.data());
    }
    argv.push_back(nullptr);
    return argv;
}

void applyEnvironment(const std::vector<std::string>& entries)
{
    ::clearenv();
    for (const std::string& entry : entries) {
        const std::size_t split = entry.find('=');
        if (split == std::string::npos) {
            continue;
        }

        const std::string key = entry.substr(0, split);
        const std::string value = entry.substr(split + 1);
        ::setenv(key.c_str(), value.c_str(), 1);
    }
}

}  // namespace

Process::Process(Node* parent) : Node(parent)
{
    requireEventLoopOwner("Process");
    const NodePtr<Process> self(this);
    m_stdin = new Pipe(this);
    m_stdin->bytesWritten.connect(self,
                                  [](Process& process, std::size_t written) { process.emitBytesWritten(written); });
    m_stdin->errorOccurred.connect(
        self, [](Process& process, const std::string& message) { process.reportPipeError(message); });
    m_stdout = new Pipe(this);
    m_stdout->readyRead.connect(self, [](Process& process) { process.emitReadyReadStandardOutput(); });
    m_stdout->errorOccurred.connect(
        self, [](Process& process, const std::string& message) { process.reportPipeError(message); });
    m_stderr = new Pipe(this);
    m_stderr->readyRead.connect(self, [](Process& process) { process.emitReadyReadStandardError(); });
    m_stderr->errorOccurred.connect(
        self, [](Process& process, const std::string& message) { process.reportPipeError(message); });
    m_exitPollTimer = new Timer(this);
    m_exitPollTimer->setInterval(15);
    m_exitPollTimer->timeout.connect(NodePtr<Process>(this), [](Process& self) { self.pollChildExit(); });
}

Process::~Process()
{
    if (m_exitPollTimer) {
        m_exitPollTimer->stop();
    }

    if (m_pid > 0) {
        ::kill(m_pid, SIGKILL);
        int status = 0;
        while (::waitpid(m_pid, &status, 0) < 0 && errno == EINTR) {
        }
        m_pid = -1;
    }

    cleanupProcessResources();
}

Result<void, Process::Error> Process::start(const std::string& program, const std::vector<std::string>& arguments)
{
    if (EventLoop* loop = ownerEventLoop(); loop && ! loop->isInThisThread()) {
        loop->post([self = NodePtr<Process>(this), program, arguments]() {
            if (self) {
                static_cast<void>(self->startImpl(program, arguments));
            }
        });
        return Result<void, Error>::ok();
    }

    if (m_state != ProcessState::NotRunning) {
        return Result<void, Error>::err(Error{ProcessError::AlreadyRunning, "Process is already running"});
    }

    return startImpl(program, arguments);
}

Result<void, Process::Error> Process::waitForFinished(int timeoutMs)
{
    using Res = Result<void, Error>;

    if (state() == ProcessState::NotRunning) {
        return Res::ok();
    }

    if (EventLoop* loop = ownerEventLoop(); loop && ! loop->isInThisThread()) {
        // The posted request may be dropped (owner loop destroyed) or arrive after the caller gave up:
        // `state` is shared with the caller, `guard` only lives inside the request, so its destructor
        // answers `Gone` if the request is destroyed without having run.
        struct State {
            std::promise<Res> promise;
            std::atomic<bool> cancelled{false};
            std::atomic<bool> answered{false};
            void answer(Res value)
            {
                if (! answered.exchange(true)) {
                    promise.set_value(std::move(value));
                }
            }
        };
        struct Guard {
            explicit Guard(std::shared_ptr<State> s) : state(std::move(s)) {}
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;
            std::shared_ptr<State> state;
            ~Guard()
            {
                state->answer(Res::err({ProcessError::Gone, "The wait request was dropped before it could run"}));
            }
        };

        auto state = std::make_shared<State>();
        std::future<Res> result = state->promise.get_future();
        auto guard = std::make_shared<Guard>(state);

        loop->post([self = NodePtr<Process>(this), state, guard = std::move(guard), timeoutMs]() {
            if (state->cancelled.load()) {
                return;  // The caller timed out: do not block the owner loop for nobody.
            }
            if (! self) {
                state->answer(Res::err({ProcessError::Gone, "The process was destroyed before the wait could run"}));
                return;
            }
            state->answer(self->waitForFinished(timeoutMs));
        });

        if (timeoutMs < 0) {
            return result.get();
        }

        const auto timeout = std::chrono::milliseconds(timeoutMs);
        if (result.wait_for(timeout) == std::future_status::ready) {
            return result.get();
        }

        state->cancelled = true;
        return Res::err({ProcessError::Timeout, "Timed out waiting for the process to finish"});
    }

    const bool waitForever = timeoutMs < 0;
    const auto startedAt = std::chrono::steady_clock::now();

    while (true) {
        if (state() == ProcessState::NotRunning) {
            return Res::ok();
        }

        if (m_exitStatus) {
            finishExit();
            return Res::ok();
        }

        const int pid = processId();
        if (pid <= 0) {
            if (state() == ProcessState::NotRunning) {
                return Res::ok();
            }
            return Res::err({ProcessError::WaitFailed, "The process has no valid pid"});
        }

        int waitStatus = 0;
        const pid_t result = ::waitpid(pid, &waitStatus, WNOHANG);
        if (result > 0) {
            handleChildExit(waitStatus);
            return Res::ok();
        }

        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == ECHILD) {
                setState(ProcessState::NotRunning);
                m_pid = -1;
                cleanupProcessResources();
                return Res::ok();
            }

            std::string message = std::string("waitpid() failed: ") + std::strerror(errno);
            emitErrorOccurred(message);
            return Res::err({ProcessError::WaitFailed, std::move(message)});
        }

        if (! waitForever) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - startedAt);
            if (elapsed >= std::chrono::milliseconds(timeoutMs)) {
                return Res::err({ProcessError::Timeout, "Timed out waiting for the process to finish"});
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

void Process::terminate()
{
    if (EventLoop* loop = ownerEventLoop(); loop && ! loop->isInThisThread()) {
        loop->post([self = NodePtr<Process>(this)]() {
            if (self) {
                self->terminateImpl(false);
            }
        });
        return;
    }

    terminateImpl(false);
}

void Process::kill()
{
    if (EventLoop* loop = ownerEventLoop(); loop && ! loop->isInThisThread()) {
        loop->post([self = NodePtr<Process>(this)]() {
            if (self) {
                self->terminateImpl(true);
            }
        });
        return;
    }

    terminateImpl(true);
}

std::size_t Process::write(ByteArray data)
{
    if (data.remainingSize() == 0) {
        return 0;
    }

    if (EventLoop* loop = ownerEventLoop(); loop && ! loop->isInThisThread()) {
        const bool canQueue = [this]() {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_state == ProcessState::Running && m_stdin->isOpen();
        }();

        if (! canQueue) {
            return 0;
        }

        const std::size_t accepted = data.remainingSize();
        loop->post([self = NodePtr<Process>(this), pending = std::move(data)]() mutable {
            if (self) {
                self->writeImpl(std::move(pending));
            }
        });
        return accepted;
    }

    return writeImpl(std::move(data));
}

std::size_t Process::write(const std::string& data)
{
    return write(ByteArray(data));
}

void Process::closeWriteChannel()
{
    if (EventLoop* loop = ownerEventLoop(); loop && ! loop->isInThisThread()) {
        loop->post([self = NodePtr<Process>(this)]() {
            if (self) {
                self->closeWriteChannel();
            }
        });
        return;
    }

    m_stdin->close();
}

IODevice* Process::standardInput() const { return m_stdin; }

IODevice* Process::standardOutput() const { return m_stdout; }

IODevice* Process::standardError() const { return m_stderr; }

ByteArray Process::readAllStandardOutput() { return m_stdout->readAll(); }

ByteArray Process::readAllStandardError() { return m_stderr->readAll(); }

void Process::setWorkingDirectory(const std::string& workingDirectory)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_state != ProcessState::NotRunning) {
        return;
    }
    m_workingDirectory = workingDirectory;
}

std::string Process::workingDirectory() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_workingDirectory;
}

void Process::setEnvironment(const std::vector<std::string>& environment)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_state != ProcessState::NotRunning) {
        return;
    }
    m_environment = environment;
    m_inheritParentEnvironment = false;
}

std::vector<std::string> Process::environment() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_environment;
}

void Process::setInheritParentEnvironment(bool inherit)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_state != ProcessState::NotRunning) {
        return;
    }
    m_inheritParentEnvironment = inherit;
}

bool Process::inheritParentEnvironment() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_inheritParentEnvironment;
}

void Process::setMergedChannels(bool merged)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_state != ProcessState::NotRunning) {
        return;
    }
    m_mergedChannels = merged;
}

bool Process::mergedChannels() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_mergedChannels;
}

ProcessState Process::state() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_state;
}

int Process::processId() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pid;
}

void Process::update() {}

void Process::reportPipeError(const std::string& message)
{
    // start() reports its own failures, once it has cleaned up.
    if (m_state != ProcessState::Starting) {
        emitErrorOccurred(message);
    }
}

Result<void, Process::Error> Process::failStart(ProcessError code, std::string message)
{
    emitErrorOccurred(message);
    return Result<void, Error>::err(Error{code, std::move(message)});
}

Result<void, Process::Error> Process::startImpl(std::string program, std::vector<std::string> arguments)
{
    if (program.empty()) {
        return failStart(ProcessError::EmptyProgram, "Program path is empty");
    }

    setState(ProcessState::Starting);

    int stdinPipe[2] = {-1, -1};
    int stdoutPipe[2] = {-1, -1};
    int stderrPipe[2] = {-1, -1};

    if (::pipe2(stdinPipe, O_CLOEXEC) != 0 || ::pipe2(stdoutPipe, O_CLOEXEC) != 0) {
        closeFd(stdinPipe[0]);
        closeFd(stdinPipe[1]);
        closeFd(stdoutPipe[0]);
        closeFd(stdoutPipe[1]);
        const std::string message = std::string("Failed to create process pipes: ") + std::strerror(errno);
        setState(ProcessState::NotRunning);
        return failStart(ProcessError::PipeFailed, message);
    }

    if (! m_mergedChannels && ::pipe2(stderrPipe, O_CLOEXEC) != 0) {
        closeFd(stdinPipe[0]);
        closeFd(stdinPipe[1]);
        closeFd(stdoutPipe[0]);
        closeFd(stdoutPipe[1]);
        closeFd(stderrPipe[0]);
        closeFd(stderrPipe[1]);
        const std::string message = std::string("Failed to create stderr pipe: ") + std::strerror(errno);
        setState(ProcessState::NotRunning);
        return failStart(ProcessError::PipeFailed, message);
    }

    // The child reports a failed exec() through this pipe; a successful exec closes it.
    int execErrorPipe[2] = {-1, -1};
    if (::pipe2(execErrorPipe, O_CLOEXEC) != 0) {
        closeFd(stdinPipe[0]);
        closeFd(stdinPipe[1]);
        closeFd(stdoutPipe[0]);
        closeFd(stdoutPipe[1]);
        closeFd(stderrPipe[0]);
        closeFd(stderrPipe[1]);
        const std::string message = std::string("Failed to create exec pipe: ") + std::strerror(errno);
        setState(ProcessState::NotRunning);
        return failStart(ProcessError::PipeFailed, message);
    }

    // Before fork(), so that a program whose pipes cannot be watched never runs.
    m_stderr->close();  // Drops the output of the previous run, also when the channels are merged.
    const auto adopt = [](Pipe* pipe, bool (Pipe::*open)(int), int& fd) {
        return (pipe->*open)(std::exchange(fd, -1));
    };
    const Pipe* unusable = nullptr;
    if (! adopt(m_stdin, &Pipe::openForWriting, stdinPipe[1])) {
        unusable = m_stdin;
    } else if (! adopt(m_stdout, &Pipe::openForReading, stdoutPipe[0])) {
        unusable = m_stdout;
    } else if (stderrPipe[0] >= 0 && ! adopt(m_stderr, &Pipe::openForReading, stderrPipe[0])) {
        unusable = m_stderr;
    }
    if (unusable) {
        const std::string message = "Failed to open process pipes: " + unusable->errorString();
        cleanupProcessResources();
        for (int* fds : {stdinPipe, stdoutPipe, stderrPipe, execErrorPipe}) {
            closeFd(fds[0]);
            closeFd(fds[1]);
        }
        setState(ProcessState::NotRunning);
        return failStart(ProcessError::PipeFailed, message);
    }

    std::vector<std::string> argvStorage;
    std::vector<char*> argv = makeArgv(program, arguments, argvStorage);

    const std::string workingDirectory = m_workingDirectory;
    const bool inheritParentEnvironment = m_inheritParentEnvironment;
    const std::vector<std::string> environment = m_environment;

    const pid_t pid = ::fork();
    if (pid < 0) {
        const std::string message = std::string("fork() failed: ") + std::strerror(errno);
        cleanupProcessResources();
        closeFd(stdinPipe[0]);
        closeFd(stdoutPipe[1]);
        closeFd(stderrPipe[1]);
        closeFd(execErrorPipe[0]);
        closeFd(execErrorPipe[1]);
        setState(ProcessState::NotRunning);
        return failStart(ProcessError::ForkFailed, message);
    }

    if (pid == 0) {
        if (! workingDirectory.empty()) {
            ::chdir(workingDirectory.c_str());
        }

        // The pipe descriptors themselves are closed by exec.
        redirect(stdinPipe[0], STDIN_FILENO);
        redirect(stdoutPipe[1], STDOUT_FILENO);
        redirect(m_mergedChannels ? stdoutPipe[1] : stderrPipe[1], STDERR_FILENO);

        if (! inheritParentEnvironment) {
            applyEnvironment(environment);
        }

        ::execvp(program.c_str(), argv.data());
        const int execErrno = errno;
        const ssize_t reported = ::write(execErrorPipe[1], &execErrno, sizeof(execErrno));
        static_cast<void>(reported);
        _exit(127);
    }

    closeFd(stdinPipe[0]);
    closeFd(stdoutPipe[1]);
    closeFd(stderrPipe[1]);
    closeFd(execErrorPipe[1]);

    int execErrno = 0;
    ssize_t received = 0;
    do {
        received = ::read(execErrorPipe[0], &execErrno, sizeof(execErrno));
    } while (received < 0 && errno == EINTR);
    closeFd(execErrorPipe[0]);

    if (received == static_cast<ssize_t>(sizeof(execErrno))) {
        int status = 0;
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
        cleanupProcessResources();
        const std::string message = "Failed to start '" + program + "': " + std::strerror(execErrno);
        setState(ProcessState::NotRunning);
        return failStart(ProcessError::ExecFailed, message);
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_program = std::move(program);
        m_arguments = std::move(arguments);
        m_pid = static_cast<int>(pid);
    }

    beginExitPolling();
    setState(ProcessState::Running);
    emitStarted();
    return Result<void, Error>::ok();
}

void Process::terminateImpl(bool forceKill)
{
    if (m_state != ProcessState::Running) {
        return;
    }

    const int pid = m_pid;
    if (pid <= 0) {
        return;
    }

    const int signalToSend = forceKill ? SIGKILL : SIGTERM;
    if (::kill(pid, signalToSend) != 0 && errno != ESRCH) {
        emitErrorOccurred(std::string("kill() failed: ") + std::strerror(errno));
    }
}

std::size_t Process::writeImpl(ByteArray data)
{
    if (data.remainingSize() == 0) {
        return 0;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_state != ProcessState::Running) {
            return 0;
        }
    }

    return m_stdin->write(std::move(data));
}

void Process::setState(ProcessState state)
{
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_state != state) {
            m_state = state;
            changed = true;
        }
    }

    if (changed) {
        emitStateChanged(state);
    }
}

void Process::beginExitPolling()
{
    if (! m_exitPollTimer) {
        return;
    }
    m_exitPollTimer->start();
}

void Process::pollChildExit()
{
    const int pid = m_pid;
    if (pid <= 0) {
        if (m_exitPollTimer) {
            m_exitPollTimer->stop();
        }
        return;
    }

    while (true) {
        int waitStatus = 0;
        const pid_t result = ::waitpid(pid, &waitStatus, WNOHANG);
        if (result == 0) {
            return;
        }

        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }

            if (errno == ECHILD) {
                if (m_exitPollTimer) {
                    m_exitPollTimer->stop();
                }
                setState(ProcessState::NotRunning);
                m_pid = -1;
                return;
            }

            emitErrorOccurred(std::string("waitpid() failed: ") + std::strerror(errno));
            return;
        }

        handleChildExit(waitStatus);
        return;
    }
}

void Process::handleChildExit(int waitStatus)
{
    if (m_exitPollTimer) {
        m_exitPollTimer->stop();
    }

    m_stdin->close();
    m_exitStatus = waitStatus;
    finishExit();
}

void Process::finishExit()
{
    // Delivering the remaining output runs slots. One that calls waitForFinished() completes the
    // exit there and may start the process again, and one may destroy it: nothing is left to do then.
    const NodePtr<Process> self(this);
    m_stdout->readPending();
    if (! self || ! m_exitStatus) {
        return;
    }
    m_stderr->readPending();
    if (! self || ! m_exitStatus) {
        return;
    }

    const int waitStatus = *m_exitStatus;
    m_exitStatus.reset();
    // Not close(): what the child wrote and nobody read yet stays readable.
    m_stdout->finish();
    m_stderr->finish();

    ProcessExitStatus exitStatus = ProcessExitStatus::CrashExit;
    int exitCode = -1;

    if (WIFEXITED(waitStatus)) {
        exitStatus = ProcessExitStatus::NormalExit;
        exitCode = WEXITSTATUS(waitStatus);
    }

    m_pid = -1;
    setState(ProcessState::NotRunning);
    emitFinished(exitCode, exitStatus);
}

void Process::cleanupProcessResources()
{
    m_stdin->close();
    m_stdout->close();
    m_stderr->close();
}

void Process::emitStarted()
{
    started.emit();
}

void Process::emitReadyReadStandardOutput()
{
    readyReadStandardOutput.emit();
}

void Process::emitReadyReadStandardError()
{
    readyReadStandardError.emit();
}

void Process::emitBytesWritten(std::size_t written)
{
    bytesWritten.emit(written);
}

void Process::emitFinished(int exitCode, ProcessExitStatus exitStatus)
{
    finished.emit(exitCode, exitStatus);
}

void Process::emitStateChanged(ProcessState state)
{
    stateChanged.emit(state);
}

void Process::emitErrorOccurred(std::string message)
{
    errorOccurred.emit(std::move(message));
}

}  // namespace snf
