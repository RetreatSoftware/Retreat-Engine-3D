#include "retreat_engine_assets/fetch_backend.hpp"

#include <algorithm>
#include <utility>

namespace retreat::engine_assets {

void FetchingAssetBackend::need(Job& job, const std::string& path) {
    if (std::ranges::find(job.files, path) != job.files.end()) {
        return;
    }
    job.files.push_back(path);
    File& file = files_[path];
    ++file.users;
    if (file.id == 0) {
        file.id = ++last_file_;
        file_of_id_.emplace(file.id, path);
        fetcher_->start(file.id, path);
    }
}

void FetchingAssetBackend::start(AssetRequest request) {
    Job job{.request = std::move(request)};
    need(job, job.request.path);
    jobs_.push_back(std::move(job));
}

// Once a model's file is here, asks for the files it names.
void FetchingAssetBackend::expand(Job& job) {
    const auto& main = files_.at(job.request.path).bytes;
    if (job.expanded || !main) {
        return;
    }
    job.expanded = true;
    if (job.request.kind != AssetKind::Model || !*main) {
        return;
    }
    // A broken file is reported by the import itself.
    if (const auto named = gltf_dependencies(**main, job.request.path)) {
        for (const std::string& path : *named) {
            need(job, path);
        }
    }
}

bool FetchingAssetBackend::is_complete(const Job& job) const {
    return job.expanded && std::ranges::all_of(job.files, [this](const std::string& path) {
               return files_.at(path).bytes.has_value();
           });
}

std::vector<AssetResult> FetchingAssetBackend::poll() {
    for (Fetched& fetched : fetcher_->poll()) {
        const auto path = file_of_id_.find(fetched.id);
        if (path == file_of_id_.end()) {
            continue;
        }
        files_.at(path->second).bytes = std::move(fetched.bytes);
        file_of_id_.erase(path);
    }
    for (Job& job : jobs_) {
        expand(job);
    }
    const FileReader read = [this](const std::string& path) -> std::expected<Bytes, ReadError> {
        const auto found = files_.find(path);
        if (found == files_.end() || !found->second.bytes) {
            return std::unexpected(ReadError("the file " + path + " was not fetched"));
        }
        return *found->second.bytes;
    };
    std::vector<AssetResult> done;
    const auto start = std::chrono::steady_clock::now();
    do {
        const auto ready = std::ranges::find_if(jobs_, [this](const Job& job) { return is_complete(job); });
        if (ready == jobs_.end()) {
            break;
        }
        done.push_back(load_asset(ready->request, read));
        for (const std::string& path : ready->files) {
            if (--files_.at(path).users == 0) {
                files_.erase(path);
            }
        }
        jobs_.erase(ready);
    } while (std::chrono::steady_clock::now() - start < import_budget_);
    return done;
}

}  // namespace retreat::engine_assets
