// The unhandled exception filter behind crash_dump.hpp. Everything the filter needs is prepared at install time: the
// crashed process may hold the heap or loader lock, so it allocates nothing and writes with Win32 calls only, on the
// faulting thread. It then ends the process itself, so Windows Error Reporting cannot hold it open behind a dialog.
// Only the installing thread has stack reserved for this: a stack overflow on another thread may leave no dump.
#include "retreat_engine_platform/crash_dump.hpp"

#ifdef _WIN32

// clang-format off
#include <windows.h>
#include <dbghelp.h>
// clang-format on

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace retreat::engine_platform {
namespace {

constexpr std::size_t path_capacity = 1024;

// Written once by `install_crash_dumps`, read by the filter.
std::array<wchar_t, path_capacity> dump_folder{};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
std::array<wchar_t, 128> app_name{};               // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void create_folders(std::array<wchar_t, path_capacity> path) {
    for (std::size_t i = 1; i < path.size() && path[i] != L'\0'; ++i) {
        if (path[i] == L'\\' && path[i - 1] != L':') {
            path[i] = L'\0';
            CreateDirectoryW(path.data(), nullptr);
            path[i] = L'\\';
        }
    }
    CreateDirectoryW(path.data(), nullptr);
}

LONG WINAPI write_dump(EXCEPTION_POINTERS* exception) {
    // The first crash wins: a second thread waits here until the first ends the process.
    static volatile LONG entered = 0;
    if (InterlockedExchange(&entered, 1) != 0) {
        Sleep(INFINITE);
    }
    create_folders(dump_folder);
    // Static, not on the stack: there may be little of it left.
    static std::array<wchar_t, path_capacity> path{};
    _snwprintf_s(path.data(), path.size(), _TRUNCATE, L"%ls\\%ls-%lu-%llu.dmp", dump_folder.data(), app_name.data(),
                 GetCurrentProcessId(), GetTickCount64());
    bool written = false;
    HANDLE file = CreateFileW(path.data(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION information{
            .ThreadId = GetCurrentThreadId(), .ExceptionPointers = exception, .ClientPointers = FALSE};
        constexpr int flags = MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules;
        const auto kind =
            static_cast<MINIDUMP_TYPE>(flags);  // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): a flag set
        written = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, kind, &information, nullptr,
                                    nullptr) != FALSE;
        CloseHandle(file);
    }
    static std::array<char, path_capacity * 3> utf8{};
    WideCharToMultiByte(CP_UTF8, 0, path.data(), -1, utf8.data(), static_cast<int>(utf8.size()) - 1, nullptr, nullptr);
    static std::array<char, path_capacity * 3 + 128> line{};
    const int length =
        _snprintf_s(line.data(), line.size(), _TRUNCATE, "crash: exception 0x%08lX; minidump %s%s\n",
                    exception->ExceptionRecord->ExceptionCode, written ? "" : "could not be written: ", utf8.data());
    DWORD ignored = 0;
    if (length > 0) {
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), line.data(), static_cast<DWORD>(length), &ignored, nullptr);
    }
    TerminateProcess(GetCurrentProcess(),
                     exception->ExceptionRecord->ExceptionCode);  // the exit code it would have had
    return EXCEPTION_CONTINUE_SEARCH;
}

// Keeps the newest dumps, leaving room for one more. (Win32 rather than a directory_iterator: clang-analyzer reports
// an error inside MSVC's own header for that.)
void prune(const std::filesystem::path& folder) {
    std::vector<std::pair<std::uint64_t, std::wstring>> dumps;  // last write time, path
    WIN32_FIND_DATAW found{};
    HANDLE search = FindFirstFileW((folder / L"*.dmp").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        const std::uint64_t written =
            (std::uint64_t{found.ftLastWriteTime.dwHighDateTime} << 32U) | found.ftLastWriteTime.dwLowDateTime;
        dumps.emplace_back(written, (folder / std::data(found.cFileName)).wstring());
    } while (FindNextFileW(search, &found) != FALSE);
    FindClose(search);
    std::ranges::sort(dumps, [](const auto& left, const auto& right) { return left > right; });
    for (std::size_t i = kept_crash_dumps - 1; i < dumps.size(); ++i) {
        DeleteFileW(dumps[i].second.c_str());
    }
}

}  // namespace

void install_crash_dumps() {
    std::array<wchar_t, path_capacity> given{};
    const DWORD length = GetEnvironmentVariableW(L"RETREAT_CRASH_DIR", given.data(), static_cast<DWORD>(given.size()));
    const std::filesystem::path chosen = length > 0 && length < given.size()
                                             ? std::filesystem::path(given.data())
                                             : std::filesystem::path(L"target/checks/crashes");
    std::error_code error;
    std::filesystem::path folder = std::filesystem::absolute(chosen, error);
    if (error) {
        return;
    }
    folder.make_preferred();
    std::array<wchar_t, path_capacity> program{};
    GetModuleFileNameW(nullptr, program.data(), static_cast<DWORD>(program.size()) - 1);
    const std::wstring name = std::filesystem::path(program.data()).stem().wstring();
    wcsncpy_s(app_name.data(), app_name.size(), name.c_str(), _TRUNCATE);
    wcsncpy_s(dump_folder.data(), dump_folder.size(), folder.c_str(), _TRUNCATE);
    prune(folder);
    ULONG stack_for_the_filter = 64UL * 1024;  // so a stack overflow can still be reported
    SetThreadStackGuarantee(&stack_for_the_filter);
    SetUnhandledExceptionFilter(&write_dump);
}

}  // namespace retreat::engine_platform

#else

namespace retreat::engine_platform {
void install_crash_dumps() {}
}  // namespace retreat::engine_platform

#endif
