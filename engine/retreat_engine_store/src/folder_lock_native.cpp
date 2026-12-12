// The folder lock on Windows (LockFileEx) and POSIX (flock). See folder_lock.hpp.
#include <utility>

#include "retreat_engine_store/file_io.hpp"
#include "retreat_engine_store/folder_lock.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#endif

namespace retreat::engine_store {

#ifdef _WIN32

struct FolderLock::State {
    HANDLE handle = INVALID_HANDLE_VALUE;
    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    State(State&&) = delete;
    State& operator=(State&&) = delete;
    ~State() {
        if (handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
    }
};

std::expected<FolderLock, std::string> FolderLock::open(const std::filesystem::path& path) {
    auto state = std::make_unique<State>();
    state->handle =
        CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (state->handle == INVALID_HANDLE_VALUE) {
        return std::unexpected("cannot open `" + path_text(path) + "`: Windows error " +
                               std::to_string(GetLastError()));
    }
    return FolderLock(std::move(state), path);
}

std::expected<void, std::string> FolderLock::lock() {
    OVERLAPPED overlapped{};
    if (LockFileEx(state_->handle, LOCKFILE_EXCLUSIVE_LOCK, 0, MAXDWORD, MAXDWORD, &overlapped) == 0) {
        return std::unexpected("cannot lock `" + path_text(path_) + "`: Windows error " +
                               std::to_string(GetLastError()));
    }
    return {};
}

void FolderLock::unlock() {
    OVERLAPPED overlapped{};
    // Closing the handle releases it too; a failure here leaves nothing half done.
    UnlockFileEx(state_->handle, 0, MAXDWORD, MAXDWORD, &overlapped);
}

#else

struct FolderLock::State {
    int descriptor = -1;
    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    State(State&&) = delete;
    State& operator=(State&&) = delete;
    ~State() {
        if (descriptor >= 0) {
            close(descriptor);
        }
    }
};

std::expected<FolderLock, std::string> FolderLock::open(const std::filesystem::path& path) {
    auto state = std::make_unique<State>();
    state->descriptor = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC,
                               0644);  // NOLINT(cppcoreguidelines-pro-type-vararg,hicpp-vararg)
    if (state->descriptor < 0) {
        return std::unexpected("cannot open `" + path_text(path) + "`: " + std::strerror(errno));
    }
    return FolderLock(std::move(state), path);
}

std::expected<void, std::string> FolderLock::lock() {
    while (flock(state_->descriptor, LOCK_EX) != 0) {
        if (errno != EINTR) {
            return std::unexpected("cannot lock `" + path_text(path_) + "`: " + std::strerror(errno));
        }
    }
    return {};
}

void FolderLock::unlock() {
    flock(state_->descriptor, LOCK_UN);
}

#endif

FolderLock::FolderLock(std::unique_ptr<State> state, std::filesystem::path path)
    : state_(std::move(state)), path_(std::move(path)) {}
FolderLock::FolderLock(FolderLock&&) noexcept = default;
FolderLock& FolderLock::operator=(FolderLock&&) noexcept = default;
FolderLock::~FolderLock() = default;

}  // namespace retreat::engine_store
