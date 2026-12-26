#include "lyoko_dlss_setup.h"

#include "runtime_log.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string_view>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace LyokoDlssSetup {

#ifdef _WIN32
namespace {

std::mutex g_mutex;
std::array<Status, 2> g_status;
std::thread g_worker;
std::atomic<bool> g_cancel{false};

std::filesystem::path GameDirectory() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return std::filesystem::path(path).parent_path();
}

std::filesystem::path SetupProgram() { return GameDirectory().parent_path() / L"CodeLyoko.exe"; }

State StateAtStart(Pack pack) {
    static constexpr std::array kDlssFiles{L"nvngx_dlss.dll", L"nvngx_dlssg.dll", L"sl.common.dll", L"sl.dlss.dll", L"sl.dlss_g.dll",
                                           L"sl.interposer.dll", L"sl.pcl.dll", L"sl.reflex.dll"};
    static constexpr std::array kFsrFiles{L"amd_fidelityfx_loader_dx12.dll", L"amd_fidelityfx_upscaler_dx12.dll",
                                          L"amd_fidelityfx_framegeneration_dx12.dll"};
    std::error_code ec;
    const auto complete = [&](const wchar_t* folder, const auto& files) {
        for (const auto* name : files) {
            if (!std::filesystem::exists(GameDirectory() / folder / name, ec)) {
                return false;
            }
        }
        return true;
    };
    const bool there = pack == Pack::Dlss ? complete(L"streamline", kDlssFiles) : complete(L"fsr", kFsrFiles);
    return there || (pack == Pack::Dlss && !HasNvidia()) || !std::filesystem::exists(SetupProgram(), ec) ? State::NotNeeded
                                                                                                         : State::Missing;
}

// "progress 0.123 what it is doing", or what went wrong
void TakeLine(Pack pack, std::string_view line, std::string& other) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
        line.remove_suffix(1);
    }
    constexpr std::string_view kProgress = "progress ";
    if (line.starts_with(kProgress)) {
        const float fraction = std::strtof(std::string(line.substr(kProgress.size())).c_str(), nullptr);
        std::lock_guard lock(g_mutex);
        g_status[static_cast<size_t>(pack)].fraction = fraction;
    } else if (!line.empty()) {
        other = line;
    }
}

// Returns an error, or nothing when it went well.
std::string Run(Pack pack) {
    SECURITY_ATTRIBUTES inherit{.nLength = sizeof(inherit), .bInheritHandle = TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &inherit, 0)) {
        return "error " + std::to_string(GetLastError());
    }
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    const auto program = SetupProgram();
    std::wstring command = L"\"" + program.wstring() + L"\"" + (pack == Pack::Dlss ? L" --add-dlss --accept-nvidia-license" : L" --add-fsr");
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = startup.hStdError = write;
    PROCESS_INFORMATION process{};
    // the job makes it end with the game, however the game ends
    static const HANDLE job = [] {
        const HANDLE handle = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(handle, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        return handle;
    }();
    const bool started = CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                                        program.parent_path().c_str(), &startup, &process) != 0;
    const DWORD problem = GetLastError();
    CloseHandle(write);
    if (!started) {
        CloseHandle(read);
        return "CodeLyoko.exe: error " + std::to_string(problem);
    }
    AssignProcessToJobObject(job, process.hProcess);
    ResumeThread(process.hThread);
    std::string text, other;
    for (;;) {
        DWORD ready = 0;
        if (!PeekNamedPipe(read, nullptr, 0, nullptr, &ready, nullptr)) {
            break; // it has ended
        }
        if (g_cancel) {
            TerminateProcess(process.hProcess, 1);
            break;
        }
        if (ready == 0) {
            Sleep(50);
            continue;
        }
        char buffer[1024];
        DWORD got = 0;
        if (!ReadFile(read, buffer, sizeof(buffer), &got, nullptr)) {
            break;
        }
        text.append(buffer, got);
        for (size_t end; (end = text.find('\n')) != std::string::npos; text.erase(0, end + 1)) {
            TakeLine(pack, std::string_view(text).substr(0, end), other);
        }
    }
    TakeLine(pack, text, other);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(read);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return code == 0 || g_cancel ? "" : other.empty() ? "code " + std::to_string(code) : other;
}

} // namespace

bool HasNvidia() {
    static const bool found = [] {
        std::wstring system(MAX_PATH, L'\0');
        system.resize(GetSystemDirectoryW(system.data(), MAX_PATH));
        std::error_code ec;
        return std::filesystem::exists(std::filesystem::path(system) / L"nvapi64.dll", ec);
    }();
    return found;
}

Status GetStatus(Pack pack) {
    static const std::array atStart{StateAtStart(Pack::Dlss), StateAtStart(Pack::Fsr)};
    std::lock_guard lock(g_mutex);
    static bool once = false;
    if (!once) {
        once = true;
        for (size_t i = 0; i < atStart.size(); ++i) {
            g_status[i].state = atStart[i];
        }
    }
    return g_status[static_cast<size_t>(pack)];
}

void Download(Pack pack) {
    if (GetStatus(pack).state != State::Missing || GetStatus(Pack::Dlss).state == State::Downloading ||
        GetStatus(Pack::Fsr).state == State::Downloading) {
        return;
    }
    if (g_worker.joinable()) {
        g_worker.join();
    }
    {
        std::lock_guard lock(g_mutex);
        g_status[static_cast<size_t>(pack)] = {.state = State::Downloading};
    }
    g_worker = std::thread([pack] {
        const std::string error = Run(pack);
        RT_LOG(RT_TAG_RUNTIME) << (pack == Pack::Dlss ? "[dlss] " : "[fsr] ") << (error.empty() ? "downloaded" : "not downloaded: " + error)
                               << std::endl;
        std::lock_guard lock(g_mutex);
        g_status[static_cast<size_t>(pack)] = {.state = error.empty() && !g_cancel ? State::Ready : State::Missing, .error = error};
    });
}

void Shutdown() {
    g_cancel = true;
    if (g_worker.joinable()) {
        g_worker.join();
    }
}
#else
bool HasNvidia() { return false; }
Status GetStatus(Pack) { return {}; }
void Download(Pack) {}
void Shutdown() {}
#endif

} // namespace LyokoDlssSetup
