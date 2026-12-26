#pragma once

#include <cstdio>
#include <cstdlib>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace HostExit {

// Ends the process without unloading libraries. After Frame Generation ran, ExitProcess (also behind exit and _Exit)
// waits for ever in the unload code of NVIDIA's DLLs; the process then stays for good, with its video memory.
[[noreturn]] inline void Now(int code) noexcept {
    std::fflush(nullptr);
#if defined(_WIN32)
    ::TerminateProcess(::GetCurrentProcess(), static_cast<UINT>(code));
#endif
    std::_Exit(code);
}

inline int g_code = 0;

// exit(code): the registered handlers run, then Now
[[noreturn]] inline void Exit(int code) {
    g_code = code;
    std::exit(code);
}

// To be called before anything else registers a handler, so that this one runs last.
inline void Install() {
    std::atexit([] { Now(g_code); });
}

} // namespace HostExit
