// Loading where a file can only be asked for and waited on (the browser): fetch the file, then the files a model
// names, then import. The platform supplies the Fetcher; nothing here blocks.
#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "retreat_engine_assets/asset_server.hpp"

namespace retreat::engine_assets {

struct Fetched {
    std::uint64_t id = 0;
    std::expected<Bytes, ReadError> bytes;
};

class Fetcher {
public:
    Fetcher() = default;
    Fetcher(const Fetcher&) = delete;
    Fetcher& operator=(const Fetcher&) = delete;
    Fetcher(Fetcher&&) = delete;
    Fetcher& operator=(Fetcher&&) = delete;
    virtual ~Fetcher() = default;

    /// `path` is a normalized path inside the assets folder.
    virtual void start(std::uint64_t id, const std::string& path) = 0;
    [[nodiscard]] virtual std::vector<Fetched> poll() = 0;
};

class FetchingAssetBackend : public AssetBackend {
public:
    /// The web imports on the only thread there is: a frame imports until this much time has passed (and always at
    /// least one asset), so a burst of arrivals is spread over frames.
    static constexpr std::chrono::microseconds default_import_budget{8000};

    explicit FetchingAssetBackend(std::unique_ptr<Fetcher> fetcher,
                                  std::chrono::microseconds import_budget = default_import_budget)
        : fetcher_(std::move(fetcher)), import_budget_(import_budget) {}

    void start(AssetRequest request) override;
    [[nodiscard]] std::vector<AssetResult> poll() override;

private:
    struct File {
        std::uint64_t id = 0;
        std::optional<std::expected<Bytes, ReadError>> bytes{};
        int users = 0;
    };
    struct Job {
        AssetRequest request{};
        std::vector<std::string> files{};
        bool expanded = false;
    };

    void need(Job& job, const std::string& path);
    void expand(Job& job);
    [[nodiscard]] bool is_complete(const Job& job) const;

    std::unique_ptr<Fetcher> fetcher_;
    std::chrono::microseconds import_budget_;
    std::map<std::uint64_t, std::string> file_of_id_;
    std::map<std::string, File> files_;
    std::vector<Job> jobs_;
    std::uint64_t last_file_ = 0;
};

}  // namespace retreat::engine_assets
