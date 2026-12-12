// Saves in the page's `localStorage` under `retreat.save.<key>`. localStorage holds text and belongs to the page's
// origin, so saves survive reloads but are not shared between sites. It can be unavailable (private windows, blocked
// site data): every call then returns an error that says so. Text crosses to JavaScript as UTF-8 and is decoded to the
// page's UTF-16 and back, which keeps every valid document byte for byte.
#include <emscripten.h>

#include <algorithm>

#include "retreat_engine_store/platform_save.hpp"

// Each helper returns the byte length of its text result (0 when none) and sets *status: 0 = ok, 1 = nothing stored,
// 2 = the browser's storage call failed (the text is its message), 3 = no storage at all (the text is the complete
// message). The text itself waits in `globalThis.retreatSaveText` until `retreat_save_take` copies it into a buffer C++
// owns, so no memory is allocated on the JavaScript side (no malloc, no free). The helper functions the glue needs are
// named in EM_JS_DEPS.
// NOLINTBEGIN(modernize-use-trailing-return-type,readability-identifier-naming)
EM_JS_DEPS(retreat_save_deps, "$UTF8ToString,$stringToUTF8,$lengthBytesUTF8");
EM_JS(int, retreat_save_get, (const char* key, int* status), {
    try {
        if (typeof window == "undefined") {
            HEAP32[status >> 2] = 3;
            globalThis.retreatSaveText = "there is no browser window";
            return lengthBytesUTF8(globalThis.retreatSaveText);
        }
        const storage = window.localStorage;
        if (!storage) {
            HEAP32[status >> 2] = 3;
            globalThis.retreatSaveText = "localStorage is not available (private window or blocked site data?)";
            return lengthBytesUTF8(globalThis.retreatSaveText);
        }
        const value = storage.getItem(UTF8ToString(key));
        if (value == null) {
            HEAP32[status >> 2] = 1;
            return 0;
        }
        HEAP32[status >> 2] = 0;
        globalThis.retreatSaveText = value;
        return lengthBytesUTF8(globalThis.retreatSaveText);
    } catch (error) {
        HEAP32[status >> 2] = 2;
        globalThis.retreatSaveText = String(error && error.message ? error.message : error);
        return lengthBytesUTF8(globalThis.retreatSaveText);
    }
});

EM_JS(int, retreat_save_set, (const char* key, const char* text, int* status), {
    try {
        if (typeof window == "undefined") {
            HEAP32[status >> 2] = 3;
            globalThis.retreatSaveText = "there is no browser window";
            return lengthBytesUTF8(globalThis.retreatSaveText);
        }
        const storage = window.localStorage;
        if (!storage) {
            HEAP32[status >> 2] = 3;
            globalThis.retreatSaveText = "localStorage is not available (private window or blocked site data?)";
            return lengthBytesUTF8(globalThis.retreatSaveText);
        }
        storage.setItem(UTF8ToString(key), UTF8ToString(text));
        HEAP32[status >> 2] = 0;
        return 0;
    } catch (error) {
        HEAP32[status >> 2] = 2;
        globalThis.retreatSaveText = String(error && error.message ? error.message : error);
        return lengthBytesUTF8(globalThis.retreatSaveText);
    }
});

EM_JS(int, retreat_save_remove, (const char* key, int* status), {
    try {
        if (typeof window == "undefined") {
            HEAP32[status >> 2] = 3;
            globalThis.retreatSaveText = "there is no browser window";
            return lengthBytesUTF8(globalThis.retreatSaveText);
        }
        const storage = window.localStorage;
        if (!storage) {
            HEAP32[status >> 2] = 3;
            globalThis.retreatSaveText = "localStorage is not available (private window or blocked site data?)";
            return lengthBytesUTF8(globalThis.retreatSaveText);
        }
        const name = UTF8ToString(key);
        const existed = storage.getItem(name) != null;
        storage.removeItem(name);
        HEAP32[status >> 2] = existed ? 0 : 1;
        return 0;
    } catch (error) {
        HEAP32[status >> 2] = 2;
        globalThis.retreatSaveText = String(error && error.message ? error.message : error);
        return lengthBytesUTF8(globalThis.retreatSaveText);
    }
});

// Copies the waiting text (`length` bytes, as the helper returned) into `buffer` and forgets it.
EM_JS(void, retreat_save_take, (char* buffer, int capacity), {
    stringToUTF8(globalThis.retreatSaveText, buffer, capacity);
    globalThis.retreatSaveText = "";
});

// Every key that starts with `prefix`, joined by newlines (a key never holds one: module ids are letters, digits, `_`
// and `-`).
EM_JS(int, retreat_save_keys, (const char* prefix, int* status), {
    try {
        if (typeof window == "undefined") {
            HEAP32[status >> 2] = 3;
            globalThis.retreatSaveText = "there is no browser window";
            return lengthBytesUTF8(globalThis.retreatSaveText);
        }
        const storage = window.localStorage;
        if (!storage) {
            HEAP32[status >> 2] = 3;
            globalThis.retreatSaveText = "localStorage is not available (private window or blocked site data?)";
            return lengthBytesUTF8(globalThis.retreatSaveText);
        }
        const wanted = UTF8ToString(prefix);
        const names = [];
        for (let index = 0; index < storage.length; index++) {
            const name = storage.key(index);
            if (name != null && name.startsWith(wanted)) {
                names.push(name.substring(wanted.length));
            }
        }
        HEAP32[status >> 2] = 0;
        globalThis.retreatSaveText = names.join("\n");
        return lengthBytesUTF8(globalThis.retreatSaveText);
    } catch (error) {
        HEAP32[status >> 2] = 2;
        globalThis.retreatSaveText = String(error && error.message ? error.message : error);
        return lengthBytesUTF8(globalThis.retreatSaveText);
    }
});
// NOLINTEND(modernize-use-trailing-return-type,readability-identifier-naming)

namespace retreat::engine_store {

namespace {

// The text a helper left waiting (`length` bytes).
std::string take(int length) {
    if (length <= 0) {
        return {};
    }
    std::string text(static_cast<std::size_t>(length), '\0');
    retreat_save_take(text.data(), length + 1);  // the +1 is the terminator slot every std::string has
    return text;
}

std::string full_key(std::string_view key) {
    return std::string(web_save_key_prefix) + std::string(key);
}

class LocalStorageSaveBackend final : public SaveBackend {
public:
    [[nodiscard]] std::expected<std::optional<std::string>, std::string> read(std::string_view key) const override {
        int status = 0;
        std::string text = take(retreat_save_get(full_key(key).c_str(), &status));
        if (status >= 2) {
            return std::unexpected(text);
        }
        if (status == 1) {
            return std::optional<std::string>{};
        }
        return std::optional<std::string>{std::move(text)};
    }

    [[nodiscard]] std::expected<void, std::string> write(std::string_view key, std::string_view text) override {
        int status = 0;
        const std::string message = take(retreat_save_set(full_key(key).c_str(), std::string(text).c_str(), &status));
        if (status == 3) {
            return std::unexpected(message);
        }
        if (status == 2) {
            return std::unexpected("cannot store `" + std::string(key) + "` (storage full?): " + message);
        }
        return {};
    }

    [[nodiscard]] std::expected<bool, std::string> remove(std::string_view key) override {
        int status = 0;
        const std::string message = take(retreat_save_remove(full_key(key).c_str(), &status));
        if (status >= 2) {
            return std::unexpected(message);
        }
        return status == 0;
    }

    [[nodiscard]] std::expected<std::vector<std::string>, std::string> keys() const override {
        int status = 0;
        const std::string joined = take(retreat_save_keys(std::string(web_save_key_prefix).c_str(), &status));
        if (status >= 2) {
            return std::unexpected(joined);
        }
        std::vector<std::string> keys;
        std::size_t begin = 0;
        while (begin < joined.size()) {
            const std::size_t end = joined.find('\n', begin);
            keys.push_back(joined.substr(begin, end == std::string::npos ? std::string::npos : end - begin));
            if (end == std::string::npos) {
                break;
            }
            begin = end + 1;
        }
        std::ranges::sort(keys);
        return keys;
    }
};

}  // namespace

std::unique_ptr<SaveBackend> make_platform_save_backend() {
    return std::make_unique<LocalStorageSaveBackend>();
}

std::string_view platform_save_location() {
    return "the browser's localStorage (keys start with `retreat.save.`)";
}

}  // namespace retreat::engine_store
