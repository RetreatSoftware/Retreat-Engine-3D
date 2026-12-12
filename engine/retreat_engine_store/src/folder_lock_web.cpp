// The folder lock in the browser: there is no second process (records stay in memory there), so locking is a no-op.
#include <fstream>
#include <utility>

#include "retreat_engine_store/folder_lock.hpp"

namespace retreat::engine_store {

struct FolderLock::State {};

std::expected<FolderLock, std::string> FolderLock::open(const std::filesystem::path& path) {
    // Created for the same folder layout as the native build (nothing ever locks it here).
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    const std::ofstream created(path, std::ios::binary | std::ios::app);
    return FolderLock(std::make_unique<State>(), path);
}

std::expected<void, std::string> FolderLock::lock() {
    return {};
}

void FolderLock::unlock() {}

FolderLock::FolderLock(std::unique_ptr<State> state, std::filesystem::path path)
    : state_(std::move(state)), path_(std::move(path)) {}
FolderLock::FolderLock(FolderLock&&) noexcept = default;
FolderLock& FolderLock::operator=(FolderLock&&) noexcept = default;
FolderLock::~FolderLock() = default;

}  // namespace retreat::engine_store
