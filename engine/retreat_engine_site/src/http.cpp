#include "retreat_engine_site/http.hpp"

#include <curl/curl.h>

#include <array>
#include <memory>

namespace retreat::engine_site {
namespace {

// Longest one HTTP request may take.
constexpr long request_timeout_seconds = 10;
// An answer larger than this fails the request.
constexpr std::size_t max_answer_bytes = std::size_t{1} << 20;

std::size_t collect(char* data, std::size_t size, std::size_t count, void* body) {
    auto& text = *static_cast<std::string*>(body);
    if (text.size() + size * count > max_answer_bytes) {
        return 0;
    }
    text.append(data, size * count);
    return size * count;
}

int cancelled(void* flag, curl_off_t /*dl*/, curl_off_t /*dn*/, curl_off_t /*ul*/, curl_off_t /*un*/) {
    return static_cast<const std::atomic<bool>*>(flag)->load() ? 1 : 0;
}

}  // namespace

void init_curl() {
    // curl_global_init is not thread safe; a function-local static runs it exactly once. No curl_global_cleanup: the
    // library lives as long as the process.
    static const CURLcode initialised = curl_global_init(CURL_GLOBAL_DEFAULT);
    static_cast<void>(initialised);
}

std::expected<HttpAnswer, std::string> send_http(const PlatformConfig& config, const PlatformRequest& request,
                                                 const std::atomic<bool>& cancel) {
    init_curl();
    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> easy(curl_easy_init(), &curl_easy_cleanup);
    if (!easy) {
        return std::unexpected(std::string("libcurl could not start a request"));
    }
    const std::string url = config.base_url + request.path;
    const std::string authorization = "Authorization: Bearer " + config.server_key;
    curl_slist* list = curl_slist_append(nullptr, authorization.c_str());
    list = curl_slist_append(list, "Content-Type: application/json");
    list = curl_slist_append(list, "Expect:");
    const std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(list, &curl_slist_free_all);
    HttpAnswer answer;
    std::array<char, CURL_ERROR_SIZE> detail{};
    CURL* handle = easy.get();
    curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
    curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, request_timeout_seconds);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, &collect);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &answer.body);
    curl_easy_setopt(handle, CURLOPT_ERRORBUFFER, detail.data());
    curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, &cancelled);
    curl_easy_setopt(handle, CURLOPT_XFERINFODATA, &cancel);
    if (request.method == HttpMethod::Post) {
        curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE, static_cast<long>(request.body.size()));
        curl_easy_setopt(handle, CURLOPT_POSTFIELDS, request.body.c_str());
    }
    const CURLcode result = curl_easy_perform(handle);
    if (result != CURLE_OK) {
        return std::unexpected(std::string(detail[0] != '\0' ? detail.data() : curl_easy_strerror(result)));
    }
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &answer.status);
    return answer;
}

}  // namespace retreat::engine_site
