#include "retreat_engine_store/file_save_backend.hpp"
#include "retreat_engine_store/platform_save.hpp"

namespace retreat::engine_store {

std::unique_ptr<SaveBackend> make_platform_save_backend() {
    return std::make_unique<FileSaveBackend>(std::filesystem::path(native_save_directory));
}

std::string_view platform_save_location() {
    return "files in the `saves` folder (working directory)";
}

}  // namespace retreat::engine_store
