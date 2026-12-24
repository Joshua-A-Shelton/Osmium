#include "core/File.h"
#include "platform/Process.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <format>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

namespace osmium::platform {

namespace {

// A file descriptor, closed when it goes.
class Descriptor
{
public:
    explicit Descriptor(int descriptor = -1) : value(descriptor)
    {
    }
    Descriptor(Descriptor&& other) noexcept : value(std::exchange(other.value, -1))
    {
    }
    Descriptor& operator=(Descriptor&& other) noexcept
    {
        std::swap(value, other.value);
        return *this;
    }
    ~Descriptor()
    {
        close();
    }
    void close()
    {
        if (value >= 0)
        {
            ::close(std::exchange(value, -1));
        }
    }
    int get() const // -1 if it's closed, which poll() skips
    {
        return value;
    }

private:
    int value;
};

struct Pipe
{
    Descriptor readEnd;
    Descriptor writeEnd;
};

// Neither end goes to programs we start, unless it's given to them.
bool makePipe(Pipe& made)
{
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0)
    {
        return false;
    }
    made = {Descriptor(ends[0]), Descriptor(ends[1])};
    return true;
}

void dontWait(const Descriptor& descriptor)
{
    fcntl(descriptor.get(), F_SETFL, fcntl(descriptor.get(), F_GETFL) | O_NONBLOCK);
}

class LinuxProcess : public Process
{
public:
    LinuxProcess(pid_t processId, Host processHost, Descriptor in, Descriptor out, Descriptor err, Descriptor wakeUp)
        : id(processId), host(std::move(processHost)), input(std::move(in)), output(std::move(out)),
          errors(std::move(err)), wake(std::move(wakeUp)), thread([this] { run(); })
    {
    }

    ~LinuxProcess() override
    {
        {
            std::lock_guard lock(mutex);
            ending = true;
            if (!ended) // else the number may be another program's by now
            {
                kill(id, SIGKILL);
            }
        }
        wakeThread();
        thread.join();
    }

    void write(std::string text) override
    {
        {
            std::lock_guard lock(mutex);
            waiting += text;
        }
        wakeThread();
    }

    void closeInput() override
    {
        {
            std::lock_guard lock(mutex);
            closing = true;
        }
        wakeThread();
    }

    bool waitForEnd(std::chrono::milliseconds longest) override
    {
        std::unique_lock lock(mutex);
        return hasEnded.wait_for(lock, longest, [this] { return ended; });
    }

private:
    void wakeThread()
    {
        uint64_t one = 1;
        [[maybe_unused]] ssize_t written = ::write(wake.get(), &one, sizeof(one));
    }

    void run()
    {
        // Writing to a program that has ended is an error here, not a signal
        // that ends Osmium.
        sigset_t pipeSignal;
        sigemptyset(&pipeSignal);
        sigaddset(&pipeSignal, SIGPIPE);
        pthread_sigmask(SIG_BLOCK, &pipeSignal, nullptr);

        std::string toWrite;
        size_t written = 0;
        while (output.get() >= 0 || errors.get() >= 0)
        {
            {
                std::lock_guard lock(mutex);
                if (ending)
                {
                    break;
                }
                if (written == toWrite.size())
                {
                    toWrite = std::exchange(waiting, {});
                    written = 0;
                    if (toWrite.empty() && closing)
                    {
                        input.close();
                    }
                }
            }
            bool wants = written < toWrite.size() && input.get() >= 0;
            pollfd sources[] = {{wake.get(), POLLIN, 0},
                                {output.get(), POLLIN, 0},
                                {errors.get(), POLLIN, 0},
                                {wants ? input.get() : -1, POLLOUT, 0}};
            if (poll(sources, std::size(sources), -1) < 0)
            {
                continue; // a signal
            }
            if (sources[0].revents)
            {
                uint64_t count;
                [[maybe_unused]] ssize_t taken = ::read(wake.get(), &count, sizeof(count));
            }
            if (sources[1].revents)
            {
                read(output, host.output);
            }
            if (sources[2].revents)
            {
                read(errors, host.errors);
            }
            if (sources[3].revents)
            {
                ssize_t count = ::write(input.get(), toWrite.data() + written, toWrite.size() - written);
                if (count >= 0)
                {
                    written += static_cast<size_t>(count);
                }
                else if (errno != EAGAIN && errno != EINTR)
                {
                    input.close(); // it doesn't read any more
                    written = toWrite.size();
                }
            }
        }

        // It has closed its outputs, which is as good as over: what it might
        // still do can't be seen.
        int status = 0;
        siginfo_t info;
        while (waitid(P_PID, static_cast<id_t>(id), &info, WEXITED | WNOWAIT) < 0 && errno == EINTR)
        {
        }
        {
            // Its number is given back only while the destructor can't use it.
            std::lock_guard lock(mutex);
            waitpid(id, &status, 0);
            ended = true;
        }
        hasEnded.notify_all();
        if (host.ended && !isEnding())
        {
            host.ended(WIFSIGNALED(status) ? -WTERMSIG(status) : WEXITSTATUS(status));
        }
    }

    bool isEnding()
    {
        std::lock_guard lock(mutex);
        return ending;
    }

    void read(Descriptor& from, const std::function<void(std::string_view)>& to)
    {
        ssize_t count = ::read(from.get(), buffer.data(), buffer.size());
        if (count > 0)
        {
            if (to)
            {
                to(std::string_view(buffer.data(), static_cast<size_t>(count)));
            }
        }
        else if (count == 0 || (errno != EAGAIN && errno != EINTR))
        {
            from.close();
        }
    }

    const pid_t id;
    const Host host;
    Descriptor input; // these are the thread's
    Descriptor output;
    Descriptor errors;
    std::array<char, 64 * 1024> buffer;
    Descriptor wake;

    std::mutex mutex; // for what follows
    std::condition_variable hasEnded;
    std::string waiting; // to be written
    bool closing = false;
    bool ending = false;
    bool ended = false;

    std::thread thread; // last: it uses all of these
};

} // namespace

Result<std::unique_ptr<Process>> Process::start(const ProcessCommand& command, Host host)
{
    auto failure = [&](int error) {
        return fail(error == ENOENT ? ErrorCode::NotFound : ErrorCode::Platform,
                    std::format("couldn't start '{}': {}", command.program, std::generic_category().message(error)));
    };
    Pipe in;
    Pipe out;
    Pipe err;
    Descriptor wake(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
    if (!makePipe(in) || !makePipe(out) || !makePipe(err) || wake.get() < 0)
    {
        return failure(errno);
    }
    dontWait(in.writeEnd);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in.readEnd.get(), STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, out.writeEnd.get(), STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, err.writeEnd.get(), STDERR_FILENO);
    if (!command.folder.empty())
    {
        posix_spawn_file_actions_addchdir_np(&actions, command.folder.c_str());
    }
    // A group of its own, so Ctrl+C in a terminal that Osmium was started from
    // isn't for it; and signals as programs expect them.
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    posix_spawnattr_setpgroup(&attributes, 0);
    sigset_t signals;
    sigemptyset(&signals);
    posix_spawnattr_setsigmask(&attributes, &signals);
    sigaddset(&signals, SIGPIPE);
    posix_spawnattr_setsigdefault(&attributes, &signals);

    std::vector<std::string> words = {command.program};
    words.insert(words.end(), command.arguments.begin(), command.arguments.end());
    std::vector<char*> pointers;
    for (std::string& word : words)
    {
        pointers.push_back(word.data());
    }
    pointers.push_back(nullptr);
    pid_t id = 0;
    int error = posix_spawnp(&id, command.program.c_str(), &actions, &attributes, pointers.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    if (error != 0)
    {
        // The folder may be what's missing.
        std::error_code ignored;
        bool noFolder = !command.folder.empty() && !std::filesystem::is_directory(command.folder, ignored);
        return noFolder ? fail(ErrorCode::Platform, std::format("couldn't start '{}': there's no folder {}",
                                                                command.program, pathText(command.folder)))
                        : failure(error);
    }
    return std::make_unique<LinuxProcess>(id, std::move(host), std::move(in.writeEnd), std::move(out.readEnd),
                                          std::move(err.readEnd), std::move(wake));
}

} // namespace osmium::platform
