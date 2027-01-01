#include "Program.h"
#include <vector>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <fcntl.h>
 #include <poll.h>
 #include <signal.h>
 #include <sys/wait.h>
 #include <unistd.h>
 #include <string>
extern char** environ;
#endif

namespace nd::ai
{
using juce::String;

String Program::commandLine (const juce::StringArray& arguments)
{
    String line;
    for (auto& a : arguments)
    {
        if (line.isNotEmpty())
            line << ' ';
        line << '"';
        // backslashes only mean something in front of a quotation mark
        int slashes = 0;
        for (auto t = a.getCharPointer(); ! t.isEmpty(); ++t)
        {
            if (*t == '\\')
            {
                ++slashes;
                continue;
            }
            line << String::repeatedString ("\\", *t == '"' ? 2 * slashes + 1 : slashes) << String::charToString (*t);
            slashes = 0;
        }
        line << String::repeatedString ("\\", 2 * slashes) << '"';
    }
    return line;
}

#if JUCE_WINDOWS
namespace
{
struct Handle
{
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle (HANDLE x) : h (x == INVALID_HANDLE_VALUE ? nullptr : x) {}
    ~Handle()                                   { close(); }
    void close()                                { if (h != nullptr) CloseHandle (h); h = nullptr; }
    JUCE_DECLARE_NON_COPYABLE (Handle)
};

struct Running : Program
{
    Handle job, out;

    ~Running() override                         { stop(); }
    void stop() override                        { TerminateJobObject (job.h, 1); }
    int read (char* into, int most) override
    {
        DWORD n = 0;
        return ReadFile (out.h, into, (DWORD) most, &n, nullptr) ? (int) n : 0;
    }
};

/** The environment of this program, with some of its own. */
std::vector<wchar_t> environmentWith (const juce::StringPairArray& more)
{
    std::vector<wchar_t> block;
    const auto add = [&] (const String& s)
    {
        const auto* w = s.toWideCharPointer();
        block.insert (block.end(), w, w + wcslen (w) + 1);
    };
    if (auto* all = GetEnvironmentStringsW())
    {
        for (auto* p = all; *p != 0; p += wcslen (p) + 1)
            if (const String line (p); ! more.getAllKeys().contains (line.upToFirstOccurrenceOf ("=", false, false), true))
                add (line);
        FreeEnvironmentStringsW (all);
    }
    for (auto& k : more.getAllKeys())
        add (k + "=" + more[k]);
    block.push_back (0);
    return block;
}
} // namespace

std::unique_ptr<Program> Program::start (const Order& o)
{
    SECURITY_ATTRIBUTES inherited { sizeof (SECURITY_ATTRIBUTES), nullptr, TRUE };
    Handle in (CreateFileW (o.input.getFullPathName().toWideCharPointer(), GENERIC_READ, FILE_SHARE_READ, &inherited, OPEN_EXISTING, 0, nullptr));
    Handle errors (CreateFileW (o.errors.getFullPathName().toWideCharPointer(), GENERIC_WRITE, FILE_SHARE_READ, &inherited, CREATE_ALWAYS, 0, nullptr));
    auto r = std::make_unique<Running>();
    Handle write;
    if (in.h == nullptr || errors.h == nullptr || ! CreatePipe (&r->out.h, &write.h, &inherited, 0))
        return {};
    SetHandleInformation (r->out.h, HANDLE_FLAG_INHERIT, 0);

    // whatever it starts ends together with it, also if TORCH itself ends
    r->job.h = CreateJobObjectW (nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (r->job.h == nullptr || ! SetInformationJobObject (r->job.h, JobObjectExtendedLimitInformation, &limits, sizeof (limits)))
        return {};

    // these three and nothing else that is open here
    HANDLE theirs[] = { in.h, write.h, errors.h };
    SIZE_T size = 0;
    InitializeProcThreadAttributeList (nullptr, 1, 0, &size);
    std::vector<char> room (size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST> (room.data());
    if (! InitializeProcThreadAttributeList (list, 1, 0, &size))
        return {};
    STARTUPINFOEXW s {};
    s.StartupInfo.cb = sizeof (s);
    s.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    s.StartupInfo.hStdInput = in.h;
    s.StartupInfo.hStdOutput = write.h;
    s.StartupInfo.hStdError = errors.h;
    s.lpAttributeList = list;
    juce::StringArray all { o.file.getFullPathName() };
    all.addArray (o.arguments);
    const auto text = commandLine (all);
    std::vector<wchar_t> line (text.toWideCharPointer(), text.toWideCharPointer() + wcslen (text.toWideCharPointer()) + 1);
    auto environment = environmentWith (o.environment);
    PROCESS_INFORMATION p {};
    const bool done = UpdateProcThreadAttribute (list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, theirs, sizeof (theirs), nullptr, nullptr)
                   && CreateProcessW (o.file.getFullPathName().toWideCharPointer(), line.data(), nullptr, nullptr, TRUE,
                                      CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                                      environment.data(), o.folder.getFullPathName().toWideCharPointer(), &s.StartupInfo, &p);
    DeleteProcThreadAttributeList (list);
    if (! done)
        return {};
    Handle process (p.hProcess), thread (p.hThread);
    if (! AssignProcessToJobObject (r->job.h, process.h))
    {
        TerminateProcess (process.h, 1);
        return {};
    }
    ResumeThread (thread.h);
    return r;
}

#else
namespace
{
struct Running : Program
{
    pid_t pid = 0;
    int out = -1;
    std::atomic<bool> stopped { false };

    ~Running() override
    {
        stop();
        close (out);
        int how = 0;
        while (waitpid (pid, &how, 0) < 0 && errno == EINTR) {}
    }
    /** The process is only waited for at the end, so the number still belongs to it. */
    void stop() override
    {
        stopped = true;
        kill (-pid, SIGKILL);
    }
    int read (char* into, int most) override
    {
        while (! stopped)
        {
            pollfd p { out, POLLIN, 0 };
            if (const auto n = poll (&p, 1, 100); n < 0 && errno != EINTR)
                return 0;
            else if (n <= 0)
                continue;
            if (const auto n = ::read (out, into, (size_t) most); n >= 0)
                return (int) n;
            if (errno != EINTR)
                return 0;
        }
        return 0;
    }
};
} // namespace

std::unique_ptr<Program> Program::start (const Order& o)
{
    // everything is got ready before, as little may be done between fork and exec
    std::vector<std::string> words { o.file.getFullPathName().toStdString() }, values;
    for (auto& a : o.arguments)
        words.push_back (a.toStdString());
    for (auto** e = environ; *e != nullptr; ++e)
        if (const auto line = String::fromUTF8 (*e); ! o.environment.getAllKeys().contains (line.upToFirstOccurrenceOf ("=", false, false)))
            values.push_back (*e);
    for (auto& k : o.environment.getAllKeys())
        values.push_back ((k + "=" + o.environment[k]).toStdString());
    std::vector<char*> argv, envp;
    for (auto& w : words)   argv.push_back (w.data());
    for (auto& v : values)  envp.push_back (v.data());
    argv.push_back (nullptr);
    envp.push_back (nullptr);
    const auto folder = o.folder.getFullPathName().toStdString(), input = o.input.getFullPathName().toStdString(), errors = o.errors.getFullPathName().toStdString();
    const auto most = (int) juce::jlimit (256L, 65536L, sysconf (_SC_OPEN_MAX));

    int pipes[2];
    if (! o.file.existsAsFile() || pipe (pipes) != 0)
        return {};
    fcntl (pipes[0], F_SETFD, FD_CLOEXEC);
    const auto pid = fork();
    if (pid == 0)
    {
        setpgid (0, 0);
        const auto in = open (input.c_str(), O_RDONLY), wrong = open (errors.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (in < 0 || wrong < 0 || dup2 (in, 0) < 0 || dup2 (pipes[1], 1) < 0 || dup2 (wrong, 2) < 0 || chdir (folder.c_str()) != 0)
            _exit (127);
        for (int i = 3; i < most; ++i)
            close (i);
        sigset_t none;
        sigemptyset (&none);
        sigprocmask (SIG_SETMASK, &none, nullptr);
        signal (SIGPIPE, SIG_DFL);
        execve (argv[0], argv.data(), envp.data());
        _exit (127);
    }
    close (pipes[1]);
    if (pid < 0)
    {
        close (pipes[0]);
        return {};
    }
    setpgid (pid, pid);             // both do it, so that it is done whoever comes first
    auto r = std::make_unique<Running>();
    r->pid = pid;
    r->out = pipes[0];
    return r;
}
#endif
} // namespace nd::ai
