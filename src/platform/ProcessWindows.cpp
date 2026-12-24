#include "core/File.h"
#include "platform/Process.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <format>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

namespace osmium::platform {

namespace {

class Handle
{
public:
    explicit Handle(HANDLE handle = nullptr) : value(handle == INVALID_HANDLE_VALUE ? nullptr : handle)
    {
    }
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr))
    {
    }
    Handle& operator=(Handle&& other) noexcept
    {
        std::swap(value, other.value);
        return *this;
    }
    ~Handle()
    {
        close();
    }
    void close()
    {
        if (value)
        {
            CloseHandle(std::exchange(value, nullptr));
        }
    }
    HANDLE get() const
    {
        return value;
    }
    explicit operator bool() const
    {
        return value != nullptr;
    }

private:
    HANDLE value;
};

constexpr DWORD pipeSize = 64 * 1024;

struct Pipe
{
    Handle ours; // doesn't wait: what it does is reported by an event
    Handle theirs;
};

// CreatePipe's can't be used without waiting, so these have names, which no
// one else has.
bool makePipe(Pipe& made, bool weWrite)
{
    static std::atomic<unsigned> count = 0;
    std::wstring name = std::format(L"\\\\.\\pipe\\osmium-{}-{}", GetCurrentProcessId(), ++count);
    made.ours = Handle(CreateNamedPipeW(
        name.c_str(),
        (weWrite ? PIPE_ACCESS_OUTBOUND : PIPE_ACCESS_INBOUND) | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, pipeSize, pipeSize, 0, nullptr));
    if (!made.ours)
    {
        return false;
    }
    SECURITY_ATTRIBUTES inherited = {sizeof(inherited), nullptr, TRUE};
    made.theirs = Handle(CreateFileW(name.c_str(), weWrite ? GENERIC_READ : GENERIC_WRITE, 0, &inherited,
                                     OPEN_EXISTING, 0, nullptr));
    return static_cast<bool>(made.theirs);
}

std::wstring wide(std::string_view text)
{
    std::wstring result(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0)),
                        L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(),
                        static_cast<int>(result.size()));
    return result;
}

// An argument as programs take a command line apart again: in quotes, with a
// backslash before each quote in it, and those before a quote doubled.
std::wstring asArgument(std::string_view argument)
{
    std::wstring result = L"\"";
    size_t backslashes = 0;
    for (wchar_t c : wide(argument))
    {
        if (c == L'"')
        {
            result.append(backslashes + 1, L'\\');
        }
        backslashes = c == L'\\' ? backslashes + 1 : 0;
        result += c;
    }
    result.append(backslashes, L'\\');
    return result + L"\"";
}

// Something that's being read or written.
struct Transfer
{
    Handle pipe;
    Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    OVERLAPPED state = {};
    bool underWay = false;

    void prepare()
    {
        ResetEvent(event.get());
        state = {};
        state.hEvent = event.get();
    }
    // It mustn't use its memory any more when that goes.
    void cancel()
    {
        if (std::exchange(underWay, false))
        {
            CancelIoEx(pipe.get(), &state);
            DWORD count = 0;
            GetOverlappedResult(pipe.get(), &state, &count, TRUE);
        }
    }
};

struct Source : Transfer
{
    std::array<char, pipeSize> buffer;

    void start()
    {
        prepare();
        underWay = ReadFile(pipe.get(), buffer.data(), pipeSize, nullptr, &state) || GetLastError() == ERROR_IO_PENDING;
        if (!underWay)
        {
            pipe.close();
        }
    }
    void finish(const std::function<void(std::string_view)>& to)
    {
        DWORD count = 0;
        underWay = false;
        if (!GetOverlappedResult(pipe.get(), &state, &count, FALSE))
        {
            pipe.close(); // the program has closed its end
            return;
        }
        if (to && count > 0)
        {
            to(std::string_view(buffer.data(), count));
        }
        start();
    }
};

class WindowsProcess : public Process
{
public:
    WindowsProcess(Handle processHandle, Handle jobHandle, Host processHost, Handle in, Handle out, Handle err)
        : process(std::move(processHandle)), job(std::move(jobHandle)), host(std::move(processHost)),
          wake(CreateEventW(nullptr, FALSE, FALSE, nullptr))
    {
        input.pipe = std::move(in);
        output.pipe = std::move(out);
        errors.pipe = std::move(err);
        thread = std::thread([this] { run(); });
    }

    ~WindowsProcess() override
    {
        {
            std::lock_guard lock(mutex);
            ending = true;
        }
        TerminateProcess(process.get(), 1);
        SetEvent(wake.get());
        thread.join();
    }

    void write(std::string text) override
    {
        {
            std::lock_guard lock(mutex);
            waiting += text;
        }
        SetEvent(wake.get());
    }

    void closeInput() override
    {
        {
            std::lock_guard lock(mutex);
            closing = true;
        }
        SetEvent(wake.get());
    }

    bool waitForEnd(std::chrono::milliseconds longest) override
    {
        std::unique_lock lock(mutex);
        return hasEnded.wait_for(lock, longest, [this] { return ended; });
    }

private:
    // Writes what's waiting, if nothing is being written.
    void writeNext()
    {
        while (!input.underWay && input.pipe)
        {
            {
                std::lock_guard lock(mutex);
                toWrite = std::exchange(waiting, {});
                if (toWrite.empty())
                {
                    if (closing)
                    {
                        input.pipe.close();
                    }
                    return;
                }
            }
            written = 0;
            startWriting();
        }
    }
    void startWriting()
    {
        input.prepare();
        DWORD count = static_cast<DWORD>(std::min<size_t>(toWrite.size() - written, 1 << 20));
        input.underWay = WriteFile(input.pipe.get(), toWrite.data() + written, count, nullptr, &input.state) ||
                         GetLastError() == ERROR_IO_PENDING;
        if (!input.underWay)
        {
            input.pipe.close(); // it doesn't read any more
        }
    }
    void finishWriting()
    {
        DWORD count = 0;
        input.underWay = false;
        if (!GetOverlappedResult(input.pipe.get(), &input.state, &count, FALSE))
        {
            input.pipe.close();
            return;
        }
        written += count;
        if (written < toWrite.size())
        {
            startWriting();
        }
    }

    bool isEnding()
    {
        std::lock_guard lock(mutex);
        return ending;
    }

    void run()
    {
        output.start();
        errors.start();
        while (!isEnding() && (output.underWay || errors.underWay))
        {
            writeNext();
            HANDLE events[4] = {wake.get()};
            Transfer* transfers[4] = {nullptr};
            DWORD count = 1;
            for (Transfer* transfer : {static_cast<Transfer*>(&output), static_cast<Transfer*>(&errors), &input})
            {
                if (transfer->underWay)
                {
                    events[count] = transfer->event.get();
                    transfers[count++] = transfer;
                }
            }
            DWORD first = WaitForMultipleObjects(count, events, FALSE, INFINITE);
            if (first == WAIT_FAILED)
            {
                break;
            }
            Transfer* done = transfers[first - WAIT_OBJECT_0];
            if (done == &output)
            {
                output.finish(host.output);
            }
            else if (done == &errors)
            {
                errors.finish(host.errors);
            }
            else if (done == &input)
            {
                finishWriting();
            }
        }
        output.cancel();
        errors.cancel();
        input.cancel();

        WaitForSingleObject(process.get(), INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(process.get(), &code);
        {
            std::lock_guard lock(mutex);
            ended = true;
        }
        hasEnded.notify_all();
        if (host.ended && !isEnding())
        {
            host.ended(static_cast<int>(code));
        }
    }

    const Handle process;
    const Handle job; // ends the program, and those it started, when Osmium ends in any way
    const Host host;
    const Handle wake;
    Source output; // these are the thread's
    Source errors;
    Transfer input;
    std::string toWrite;
    size_t written = 0;

    std::mutex mutex; // for what follows
    std::condition_variable hasEnded;
    std::string waiting; // to be written
    bool closing = false;
    bool ending = false;
    bool ended = false;

    std::thread thread;
};

} // namespace

Result<std::unique_ptr<Process>> Process::start(const ProcessCommand& command, Host host)
{
    auto failure = [&](DWORD error) {
        return fail(error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ErrorCode::NotFound
                                                                                   : ErrorCode::Platform,
                    std::format("couldn't start '{}': {}", command.program,
                                std::system_category().message(static_cast<int>(error))));
    };
    // Looked for here rather than by CreateProcess, which looks in the
    // current folder first: that may be a project with a program of that name.
    std::wstring program = wide(command.program);
    if (program.find_first_of(L"\\/") == std::wstring::npos)
    {
        DWORD size = GetEnvironmentVariableW(L"PATH", nullptr, 0);
        std::wstring folders(size, L'\0');
        folders.resize(GetEnvironmentVariableW(L"PATH", folders.data(), size));
        std::array<wchar_t, 32768> found;
        DWORD length = SearchPathW(folders.c_str(), program.c_str(), L".exe", static_cast<DWORD>(found.size()),
                                   found.data(), nullptr);
        if (length == 0 || length >= found.size())
        {
            return failure(ERROR_FILE_NOT_FOUND);
        }
        program.assign(found.data(), length);
    }

    Pipe in;
    Pipe out;
    Pipe err;
    if (!makePipe(in, true) || !makePipe(out, false) || !makePipe(err, false))
    {
        return failure(GetLastError());
    }

    std::wstring line = asArgument(command.program);
    for (const std::string& argument : command.arguments)
    {
        line += L" " + asArgument(argument);
    }

    // It gets these three handles, and none that happen to be open.
    HANDLE given[] = {in.theirs.get(), out.theirs.get(), err.theirs.get()};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<std::byte> memory(size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size))
    {
        return failure(GetLastError());
    }
    UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, given, sizeof(given), nullptr, nullptr);
    STARTUPINFOEXW startup = {};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = given[0];
    startup.StartupInfo.hStdOutput = given[1];
    startup.StartupInfo.hStdError = given[2];
    startup.lpAttributeList = attributes;

    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits));

    // Without a console window. It runs only once it's in the job.
    PROCESS_INFORMATION started = {};
    BOOL made = CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE,
                               CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                               command.folder.empty() ? nullptr : command.folder.c_str(), &startup.StartupInfo,
                               &started);
    DWORD error = GetLastError();
    DeleteProcThreadAttributeList(attributes);
    if (!made)
    {
        std::error_code ignored;
        bool noFolder = !command.folder.empty() && !std::filesystem::is_directory(command.folder, ignored);
        return noFolder ? fail(ErrorCode::Platform, std::format("couldn't start '{}': there's no folder {}",
                                                                command.program, pathText(command.folder)))
                        : failure(error);
    }
    Handle process(started.hProcess);
    Handle mainThread(started.hThread);
    AssignProcessToJobObject(job.get(), process.get());
    ResumeThread(mainThread.get());
    return std::make_unique<WindowsProcess>(std::move(process), std::move(job), std::move(host), std::move(in.ours),
                                            std::move(out.ours), std::move(err.ours));
}

} // namespace osmium::platform
