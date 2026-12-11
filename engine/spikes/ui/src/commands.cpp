#include "commands.hpp"

#include <utility>

namespace retreat_spike_ui {

bool CommandRegistry::add(const std::string& id, CommandHandler&& handler) {
    return handlers_.try_emplace(id, std::move(handler)).second;
}

CommandResult CommandRegistry::run(std::string_view line) const {
    std::vector<std::string> words = split_words(line);
    if (words.empty()) {
        return {};
    }
    const auto handler = handlers_.find(words.front());
    if (handler == handlers_.end()) {
        return std::unexpected("unknown command `" + words.front() + "`");
    }
    words.erase(words.begin());
    return handler->second(words);
}

std::vector<std::string> split_words(std::string_view line) {
    std::vector<std::string> words;
    std::string word;
    bool quoted = false;
    bool started = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char character = line[i];
        if (quoted && character == '\\' && i + 1 < line.size()) {
            word += line[++i];
        } else if (character == '"') {
            quoted = !quoted;
            started = true;
        } else if (!quoted && (character == ' ' || character == '\t' || character == '\r')) {
            if (started) {
                words.push_back(word);
                word.clear();
                started = false;
            }
        } else {
            word += character;
            started = true;
        }
    }
    if (started) {
        words.push_back(word);
    }
    return words;
}

std::string quote_word(std::string_view word) {
    std::string quoted = "\"";
    for (const char character : word) {
        if (character == '"' || character == '\\') {
            quoted += '\\';
        }
        quoted += character;
    }
    return quoted + '"';
}

std::vector<std::string> script_lines(std::string_view text) {
    std::vector<std::string> lines;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        const std::size_t first = line.find_first_not_of(" \t\r");
        if (first != std::string_view::npos && line[first] != '#') {
            line.remove_prefix(first);
            line.remove_suffix(line.size() - 1 - line.find_last_not_of(" \t\r"));
            lines.emplace_back(line);
        }
    }
    return lines;
}

}  // namespace retreat_spike_ui
