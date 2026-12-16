// Crashes a child process (this test binary again) on purpose and finds what it left behind.
#include <gtest/gtest.h>

#ifdef _WIN32

// clang-format off
#include <windows.h>
// clang-format on

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "retreat_engine_platform/crash_dump.hpp"

namespace retreat::engine_platform {
namespace {

// Runs only in the child: `a_crash_writes_a_dump_and_keeps_the_exit_code` starts it.
TEST(CrashDumpChild, crash_on_purpose) {
    if (GetEnvironmentVariableW(L"RETREAT_CRASH_CHILD", nullptr, 0) == 0) {
        GTEST_SKIP() << "only as the child of the crash dump test";
    }
    install_crash_dumps();
    // The crash under test, raised rather than caused: UBSan would report a null write itself.
    RaiseException(static_cast<DWORD>(EXCEPTION_ACCESS_VIOLATION), EXCEPTION_NONCONTINUABLE, 0, nullptr);
}

std::size_t dumps_in(const std::filesystem::path& folder) {
    std::size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        count += entry.path().extension() == ".dmp" ? 1U : 0U;
    }
    return count;
}

DWORD run_child(const std::filesystem::path& log) {
    std::array<wchar_t, 1024> program{};
    GetModuleFileNameW(nullptr, program.data(), static_cast<DWORD>(program.size()) - 1);
    std::wstring command =
        L"\"" + std::wstring(program.data()) + L"\" --gtest_filter=CrashDumpChild.* --gtest_catch_exceptions=0";
    SECURITY_ATTRIBUTES inherit{
        .nLength = sizeof(SECURITY_ATTRIBUTES), .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
    HANDLE out = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = out;
    startup.hStdError = out;
    PROCESS_INFORMATION process{};
    DWORD code = 0;
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process) !=
        FALSE) {
        if (WaitForSingleObject(process.hProcess, 60000) != WAIT_OBJECT_0) {
            TerminateProcess(process.hProcess, 1);  // the child this test started; the exit code check then fails
            WaitForSingleObject(process.hProcess, 5000);
        }
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
    }
    CloseHandle(out);
    return code;
}

TEST(CrashDump, a_crash_writes_a_dump_and_keeps_the_exit_code) {
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / ("retreat_crash_" + std::to_string(GetCurrentProcessId())) / "crashes";
    std::filesystem::remove_all(folder.parent_path());
    std::filesystem::create_directories(folder);
    // Old dumps beyond the limit go.
    for (std::size_t i = 0; i < kept_crash_dumps + 3; ++i) {
        std::ofstream(folder / ("old" + std::to_string(i) + ".dmp")) << "old";
    }
    SetEnvironmentVariableW(L"RETREAT_CRASH_DIR", folder.c_str());
    SetEnvironmentVariableW(L"RETREAT_CRASH_CHILD", L"1");
    // In the ASan build the child's crash must reach our filter, not ASan's handler.
    SetEnvironmentVariableW(L"ASAN_OPTIONS", L"handle_segv=0");
    const std::filesystem::path log = folder.parent_path() / "child.log";
    const DWORD code = run_child(log);
    SetEnvironmentVariableW(L"RETREAT_CRASH_CHILD", nullptr);
    SetEnvironmentVariableW(L"ASAN_OPTIONS", nullptr);
    SetEnvironmentVariableW(L"RETREAT_CRASH_DIR", nullptr);

    EXPECT_EQ(code, static_cast<DWORD>(EXCEPTION_ACCESS_VIOLATION));
    std::ifstream in(log);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    in.close();
    const std::size_t at = text.find("crash: exception 0xC0000005; minidump ");
    ASSERT_NE(at, std::string::npos) << text;
    EXPECT_EQ(dumps_in(folder), kept_crash_dumps) << "the newest are kept, the new one among them";
    std::uintmax_t largest = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        largest = (std::max)(largest, entry.file_size());
    }
    EXPECT_GT(largest, 1000U) << "a real minidump, not an empty file";
    std::error_code ignored;  // a scanner may still hold the dump
    std::filesystem::remove_all(folder.parent_path(), ignored);
}

}  // namespace
}  // namespace retreat::engine_platform

#endif
