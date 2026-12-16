// The files of the served web build (native only; used by SignalingHttpServer): which file a request names, and which
// copy of it the browser gets. `build_web.mjs` writes `<file>.br` and `<file>.gz` beside each file that compresses
// well; a browser gets the best one it accepts, with the original file's type. Nothing is compressed here. Chrome
// accepts Brotli only over HTTPS or from localhost, so a LAN player on plain HTTP gets the gzip copy.
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace retreat::engine_net {

struct WebFile {
    std::string bytes;
    std::string content_type;
    // The `Content-Encoding` of `bytes` ("br" or "gzip"); empty for the file itself.
    std::string encoding;
};

// Whether an `Accept-Encoding` value allows `coding`: listed (or `*`) and not refused with `q=0`.
[[nodiscard]] bool accepts_encoding(std::string_view accept_encoding, std::string_view coding);

// The file under the site that `path` (already percent-decoded, starting with `/`) names, relative to the root; `/` is
// `index.html`. Nothing when it could name anything outside the site.
[[nodiscard]] std::optional<std::string> site_path(std::string_view path);

[[nodiscard]] std::string_view web_content_type(std::string_view path);

// The answer to a GET of `path` from the folder `root`; nothing when there is no such file.
[[nodiscard]] std::optional<WebFile> open_web_file(const std::string& root, std::string_view path,
                                                   std::string_view accept_encoding);

}  // namespace retreat::engine_net
