#include "lyoko_host.h"

#include <cstdlib>
#include <cstring>
#include <system_error>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <SDL3/SDL_locale.h>
#include <SDL3/SDL_stdinc.h>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <crt_externs.h>
#include <mach-o/dyld.h>
#else
#include <sys/prctl.h>
#endif
extern char** environ;
#endif

namespace LyokoHost {

namespace fs = std::filesystem;

Tongue SystemTongue() {
#if defined(_WIN32)
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
    case LANG_SPANISH: return Tongue::Spanish;
    case LANG_FRENCH: return Tongue::French;
    case LANG_ITALIAN: return Tongue::Italian;
    default: return Tongue::English;
    }
#else
    Tongue found = Tongue::English;
    int count = 0;
    if (SDL_Locale** locales = SDL_GetPreferredLocales(&count)) {
        // the first one of the player's that the disc has
        for (int i = 0; i < count; ++i) {
            const char* language = locales[i]->language;
            if (language == nullptr) {
                continue;
            }
            const bool english = std::strncmp(language, "en", 2) == 0;
            found = std::strncmp(language, "es", 2) == 0   ? Tongue::Spanish
                    : std::strncmp(language, "fr", 2) == 0 ? Tongue::French
                    : std::strncmp(language, "it", 2) == 0 ? Tongue::Italian
                                                           : Tongue::English;
            if (english || found != Tongue::English) {
                break;
            }
        }
        SDL_free(locales);
    }
    return found;
#endif
}

fs::path ProgramPath() {
#if defined(_WIN32)
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return fs::path(path);
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) {
        return {};
    }
    std::error_code ec;
    const fs::path real = fs::canonical(path.c_str(), ec);
    return ec ? fs::path(path.c_str()) : real;
#else
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec);
#endif
}

bool Relaunch() {
#if defined(_WIN32)
    // the new one waits until this one has let go of the saves
    SetEnvironmentVariableW(L"LYOKO_WAIT_FOR", std::to_wstring(GetCurrentProcessId()).c_str());
    std::wstring command = GetCommandLineW();
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        return false;
    }
    AllowSetForegroundWindow(process.dwProcessId);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
#else
    std::vector<std::string> words;
#if defined(__APPLE__)
    for (int i = 0; i < *_NSGetArgc(); ++i) {
        words.emplace_back((*_NSGetArgv())[i]);
    }
#else
    if (FILE* file = std::fopen("/proc/self/cmdline", "rb")) {
        std::string text;
        char buffer[4096];
        for (size_t got; (got = std::fread(buffer, 1, sizeof(buffer), file)) > 0;) {
            text.append(buffer, got);
        }
        std::fclose(file);
        for (size_t at = 0; at < text.size(); at += std::strlen(text.c_str() + at) + 1) {
            words.emplace_back(text.c_str() + at);
        }
    }
#endif
    const std::string program = ProgramPath().string();
    if (program.empty()) {
        return false;
    }
    if (words.empty()) {
        words.push_back(program);
    }
    std::vector<char*> arguments;
    for (auto& word : words) {
        arguments.push_back(word.data());
    }
    arguments.push_back(nullptr);
    setenv("LYOKO_WAIT_FOR", std::to_string(getpid()).c_str(), 1);
    pid_t child = 0;
    // Nothing of this process goes on in the new one: its output is a pipe that ends with it, and writing there would end the other too.
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&files, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_adddup2(&files, 1, 2);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
#if defined(__APPLE__)
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);
#else
    posix_spawn_file_actions_addclosefrom_np(&files, 3);
#endif
    const int problem = posix_spawn(&child, program.c_str(), &files, &attributes, arguments.data(), environ);
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&files);
    unsetenv("LYOKO_WAIT_FOR");
    return problem == 0;
#endif
}

void WaitForPrevious() {
    const char* previous = std::getenv("LYOKO_WAIT_FOR");
    if (previous == nullptr) {
        return;
    }
#if defined(_WIN32)
    if (const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(std::strtoul(previous, nullptr, 10)))) {
        WaitForSingleObject(process, 15000);
        CloseHandle(process);
    }
    SetEnvironmentVariableW(L"LYOKO_WAIT_FOR", nullptr);
#else
    // it is this one's parent, so it is gone once somebody else is
    const auto process = static_cast<pid_t>(std::strtol(previous, nullptr, 10));
    for (int i = 0; i < 300 && process > 1 && getppid() == process; ++i) {
        usleep(50000);
    }
    unsetenv("LYOKO_WAIT_FOR");
#endif
}

std::string RunHidden(const fs::path& program, const std::vector<std::string>& arguments, const std::atomic<bool>& cancel) {
#if defined(_WIN32)
    const auto wide = [](const std::string& text) {
        std::wstring out(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), static_cast<int>(out.size()));
        return out;
    };
    std::wstring command = L"\"" + program.wstring() + L"\"";
    for (const auto& argument : arguments) {
        command += L" \"" + wide(argument) + L"\"";
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    // the job makes it end with the game, however the game ends
    static const HANDLE job = [] {
        const HANDLE handle = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(handle, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        return handle;
    }();
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr, program.parent_path().c_str(), &startup,
                        &process)) {
        return "it could not be started (error " + std::to_string(GetLastError()) + ")";
    }
    AssignProcessToJobObject(job, process.hProcess);
    ResumeThread(process.hThread);
    while (WaitForSingleObject(process.hProcess, 100) == WAIT_TIMEOUT) {
        if (cancel) {
            TerminateProcess(process.hProcess, 1);
        }
    }
    DWORD code = 0;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return code == 0 || cancel ? "" : "it ended with code " + std::to_string(code);
#else
    std::vector<std::string> words{program.string()};
    words.insert(words.end(), arguments.begin(), arguments.end());
    std::vector<char*> list;
    for (auto& word : words) {
        list.push_back(word.data());
    }
    list.push_back(nullptr);
    const std::string folder = program.parent_path().string();
    const pid_t game = getpid();
    const pid_t child = fork();
    if (child < 0) {
        return "it could not be started (error " + std::to_string(errno) + ")";
    }
    if (child == 0) {
        // only calls that are safe between fork and exec
#if defined(__linux__)
        prctl(PR_SET_PDEATHSIG, SIGKILL); // ends with the game, however the game ends
        if (getppid() != game) {
            _exit(127);
        }
#else
        static_cast<void>(game);
#endif
        setpriority(PRIO_PROCESS, 0, 10);
        if (const int nothing = open("/dev/null", O_RDWR); nothing >= 0) {
            dup2(nothing, 0);
            dup2(nothing, 1);
            dup2(nothing, 2);
        }
        if (chdir(folder.c_str()) != 0) {
            _exit(127);
        }
        execv(list[0], list.data());
        _exit(127);
    }
    int state = 0;
    bool stopped = false;
    while (waitpid(child, &state, WNOHANG) == 0) {
        if (cancel && !stopped) {
            kill(child, SIGKILL);
            stopped = true;
        }
        usleep(100000);
    }
    if (stopped || (WIFEXITED(state) && WEXITSTATUS(state) == 0)) {
        return "";
    }
    if (WIFEXITED(state) && WEXITSTATUS(state) == 127) {
        return "it could not be started";
    }
    return WIFSIGNALED(state) ? "it was ended by signal " + std::to_string(WTERMSIG(state)) : "it ended with code " + std::to_string(WEXITSTATUS(state));
#endif
}

} // namespace LyokoHost
