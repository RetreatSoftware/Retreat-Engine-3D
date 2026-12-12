// The exclusive operating-system lock every process holds while it reads or commits records in one folder
// (`<folder>/.lock`), so several world servers can share a record folder. Released when the guard ends or the process
// dies. Interop with the Rust build, which may share the folder during the migration: the same file, the whole file
// range (Windows `LockFileEx` from offset 0 over u32::MAX bytes, shared access for read, write and delete), and
// `flock` on POSIX (not `fcntl`: the two do not exclude each other). Native: folder_lock_native.cpp. The browser has
// no second process and keeps records in memory: folder_lock_web.cpp locks nothing.
#pragma once

#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

namespace retreat::engine_store {

class FolderLock {
public:
    // Opens (creating it) the lock file at `path`.
    [[nodiscard]] static std::expected<FolderLock, std::string> open(const std::filesystem::path& path);

    FolderLock(FolderLock&&) noexcept;
    FolderLock& operator=(FolderLock&&) noexcept;
    FolderLock(const FolderLock&) = delete;
    FolderLock& operator=(const FolderLock&) = delete;
    ~FolderLock();

    // Waits until this process holds the lock; unlock() releases it. Not re-entrant.
    [[nodiscard]] std::expected<void, std::string> lock();
    void unlock();

    // Holds the lock for its lifetime.
    class Guard {
    public:
        explicit Guard(FolderLock& owner) : owner_(&owner) {}
        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;
        Guard(Guard&& other) noexcept : owner_(std::exchange(other.owner_, nullptr)) {}
        Guard& operator=(Guard&&) = delete;
        ~Guard() {
            if (owner_ != nullptr) {
                owner_->unlock();
            }
        }

    private:
        FolderLock* owner_;
    };

private:
    struct State;
    explicit FolderLock(std::unique_ptr<State> state, std::filesystem::path path);
    std::unique_ptr<State> state_;
    std::filesystem::path path_;
};

}  // namespace retreat::engine_store
