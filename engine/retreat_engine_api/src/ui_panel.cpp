#include "retreat_engine_api/ui_panel.hpp"

#include <algorithm>

#include "retreat_engine_api/error.hpp"

namespace retreat::engine_api {

namespace {

[[nodiscard]] bool is_word(std::string_view id) {
    return !id.empty() && std::ranges::none_of(id, [](char character) {
        return character == ' ' || character == '\t' || character == '\n' || character == '\r';
    });
}

[[nodiscard]] std::string first_word(std::string_view line) {
    const std::size_t start = line.find_first_not_of(" \t\n\r");
    if (start == std::string_view::npos) {
        return {};
    }
    const std::size_t end = line.find_first_of(" \t\n\r", start);
    return std::string(line.substr(start, end == std::string_view::npos ? end : end - start));
}

template <class Items>
[[nodiscard]] std::string joined_ids(const Items& items) {
    std::string out;
    for (const auto& item : items) {
        out += out.empty() ? "" : ", ";
        out += item.id;
    }
    return out;
}

[[nodiscard]] bool is_blank(char character) {
    return character == ' ' || character == '\t' || character == '\n' || character == '\r' || character == '\v' ||
           character == '\f';
}

}  // namespace

void PanelLayout::shift_down(float by) {
    bounds.top += by;
    if (title) {
        title->top += by;
    }
    for (UiSlot& field : fields) {
        field.rect.top += by;
    }
    for (UiSlot& button : buttons) {
        button.rect.top += by;
    }
}

PanelLayout compute_panel_layout(const std::vector<UiTextField>& fields, const std::vector<UiButtonEntry>& entries,
                                 bool has_title, PanelAnchor anchor, PanelDirection direction, UiVec2 viewport) {
    PanelLayout layout;
    if (fields.empty() && entries.empty()) {
        return layout;
    }
    const auto count = static_cast<float>(fields.size() + entries.size());
    const float title_block = has_title ? title_height + panel_gap : 0.0F;
    const bool row = direction == PanelDirection::Row;
    float width = 0.0F;
    float height = 0.0F;
    if (row) {
        const float room = viewport.x - 2.0F * panel_margin - panel_gap * (count - 1.0F);
        width = std::clamp(room / count, 0.0F, row_max_button_width);
        height = button_height;
    } else {
        const float room = viewport.y - 2.0F * panel_margin - title_block - panel_gap * (count - 1.0F);
        width = std::clamp(viewport.x - 2.0F * panel_margin, 0.0F, column_button_width);
        height = std::clamp(room / count, min_button_height, button_height);
    }
    const UiVec2 size = row ? UiVec2(count * width + panel_gap * (count - 1.0F), title_block + height)
                            : UiVec2(width, title_block + (count * height + panel_gap * (count - 1.0F)));
    UiVec2 origin(panel_margin, panel_margin);
    switch (anchor) {
        case PanelAnchor::TopLeft:
            break;
        case PanelAnchor::TopRight:
            origin.x = viewport.x - panel_margin - size.x;
            break;
        case PanelAnchor::BottomLeft:
            origin.y = viewport.y - panel_margin - size.y;
            break;
        case PanelAnchor::Center:
            origin = UiVec2((viewport.x - size.x) / 2.0F, (viewport.y - size.y) / 2.0F);
            break;
    }
    const auto slot = [&](std::size_t index) {
        const auto step = static_cast<float>(index);
        return UiRect{.left = row ? origin.x + step * (width + panel_gap) : origin.x,
                      .top = row ? origin.y + title_block : origin.y + title_block + step * (height + panel_gap),
                      .width = width,
                      .height = height};
    };
    layout.bounds = UiRect{.left = origin.x, .top = origin.y, .width = size.x, .height = size.y};
    if (has_title) {
        layout.title = UiRect{.left = origin.x, .top = origin.y, .width = size.x, .height = title_height};
    }
    for (std::size_t index = 0; index < fields.size(); ++index) {
        layout.fields.push_back(UiSlot{.id = fields[index].id, .rect = slot(index)});
    }
    for (std::size_t index = 0; index < entries.size(); ++index) {
        layout.buttons.push_back(UiSlot{.id = entries[index].id, .rect = slot(fields.size() + index)});
    }
    return layout;
}

void UiPanels::add(UiPanel panel) {
    if (!is_word(panel.id)) {
        throw FatalError("register_panel: invalid panel id `" + panel.id + "`; an id is one word like `pause_menu`");
    }
    if (panels_.contains(panel.id)) {
        throw FatalError("register_panel: panel `" + panel.id + "` is registered twice; panel ids must be unique");
    }
    std::set<std::string, std::less<>> seen;
    for (const UiButtonEntry& entry : panel.entries) {
        if (!is_word(entry.id)) {
            throw FatalError("register_panel: panel `" + panel.id + "` has an invalid entry id `" + entry.id + "`");
        }
        if (!seen.insert(entry.id).second) {
            throw FatalError("register_panel: panel `" + panel.id + "` lists entry `" + entry.id +
                             "` twice; entry ids must be unique");
        }
    }
    State state;
    state.visible = panel.visible;
    std::string id = panel.id;
    state.panel = std::move(panel);
    panels_.emplace(std::move(id), std::move(state));
}

void UiPanels::add_text_fields(std::string_view panel, std::vector<UiTextField> fields) {
    const std::string name(panel);
    const auto found = panels_.find(panel);
    if (found == panels_.end()) {
        throw FatalError("register_text_fields: panel `" + name + "` is not registered; register the panel first");
    }
    State& state = found->second;
    if (!state.text_fields.empty()) {
        throw FatalError("register_text_fields: panel `" + name + "` already has text fields; give them in one call");
    }
    std::set<std::string, std::less<>> seen;
    for (const UiButtonEntry& entry : state.panel.entries) {
        seen.insert(entry.id);
    }
    for (const UiTextField& field : fields) {
        if (!is_word(field.id) || !is_word(field.submit_command)) {
            throw FatalError("register_text_fields: panel `" + name + "` has a text field with an invalid id `" +
                             field.id + "` or submit command `" + field.submit_command + "` (both one word)");
        }
        if (field.max_chars == 0) {
            throw FatalError("register_text_fields: text field `" + name + "/" + field.id +
                             "` takes 0 characters; set max_chars");
        }
        if (!seen.insert(field.id).second) {
            throw FatalError("register_text_fields: panel `" + name + "` lists `" + field.id +
                             "` twice; field and entry ids must be unique");
        }
    }
    state.text_fields = std::move(fields);
}

std::vector<std::pair<std::string, PanelLayout>> UiPanels::layouts(UiVec2 viewport) const {
    float below_left = 0.0F;
    float below_right = 0.0F;
    float above_bottom_left = 0.0F;  // the height bottom-left panels already take
    std::vector<std::pair<std::string, PanelLayout>> out;
    for (const auto& [id, state] : panels_) {
        if (!is_drawn(id)) {
            continue;
        }
        const UiPanel& panel = state.panel;
        PanelLayout layout = compute_panel_layout(state.text_fields, visible_entries(id), panel.title.has_value(),
                                                  panel.anchor, panel.direction, viewport);
        if (layout.is_empty()) {
            continue;
        }
        switch (panel.anchor) {
            case PanelAnchor::BottomLeft:
                layout.shift_down(-above_bottom_left);
                above_bottom_left += layout.bounds.height + panel_gap;
                break;
            case PanelAnchor::TopLeft:
                layout.shift_down(below_left);
                below_left += layout.bounds.height + panel_gap;
                break;
            case PanelAnchor::TopRight:
                layout.shift_down(below_right);
                below_right += layout.bounds.height + panel_gap;
                break;
            case PanelAnchor::Center:
                break;
        }
        out.emplace_back(id, std::move(layout));
    }
    return out;
}

bool UiPanels::is_drawn(std::string_view id) const {
    const auto found = panels_.find(id);
    return found != panels_.end() && found->second.visible && !found->second.covered &&
           (debug_shown_ || !id.ends_with(debug_panel_suffix));
}

std::expected<const UiPanels::State*, std::string> UiPanels::state(std::string_view id) const {
    const auto found = panels_.find(id);
    if (found != panels_.end()) {
        return &found->second;
    }
    std::string known;
    for (const auto& [name, unused] : panels_) {
        known += known.empty() ? "" : ", ";
        known += name;
    }
    return std::unexpected("no panel `" + std::string(id) + "`; panels: " + known);
}

std::expected<UiPanels::State*, std::string> UiPanels::state_mut(std::string_view id) {
    const auto found = panels_.find(id);
    if (found != panels_.end()) {
        return &found->second;
    }
    return std::unexpected(state(id).error());
}

std::expected<void, std::string> UiPanels::set_covered(std::string_view id, bool covered) {
    const auto found = state_mut(id);
    if (!found) {
        return std::unexpected(found.error());
    }
    (*found)->covered = covered;
    return {};
}

std::expected<void, std::string> UiPanels::insert_entry(std::string_view id, std::optional<std::string_view> before,
                                                        UiButtonEntry entry) {
    if (this->entry(id, entry.id)) {
        return std::unexpected("panel `" + std::string(id) + "` already has an entry `" + entry.id + "`");
    }
    if (before) {
        const auto known = this->entry(id, *before);
        if (!known) {
            return std::unexpected(known.error());
        }
    }
    const auto found = state_mut(id);
    if (!found) {
        return std::unexpected(found.error());
    }
    std::vector<UiButtonEntry>& entries = (*found)->panel.entries;
    const auto at = before ? std::ranges::find(entries, *before, &UiButtonEntry::id) : entries.end();
    entries.insert(at, std::move(entry));
    return {};
}

std::vector<std::string> UiPanels::labels() const {
    std::vector<std::string> out;
    for (const auto& [id, state] : panels_) {
        if (state.panel.title) {
            out.push_back(*state.panel.title);
        }
        for (const UiButtonEntry& entry : state.panel.entries) {
            out.push_back(entry.label);
        }
    }
    return out;
}

std::vector<std::string> UiPanels::ids() const {
    std::vector<std::string> out;
    out.reserve(panels_.size());
    for (const auto& [id, unused] : panels_) {
        out.push_back(id);
    }
    return out;
}

const UiPanel* UiPanels::panel(std::string_view id) const {
    const auto found = panels_.find(id);
    return found == panels_.end() ? nullptr : &found->second.panel;
}

bool UiPanels::is_visible(std::string_view id) const {
    const auto found = panels_.find(id);
    return found != panels_.end() && found->second.visible;
}

std::expected<void, std::string> UiPanels::set_visible(std::string_view id, bool visible) {
    const auto found = state_mut(id);
    if (!found) {
        return std::unexpected(found.error());
    }
    (*found)->visible = visible;
    return {};
}

std::vector<UiButtonEntry> UiPanels::visible_entries(std::string_view id) const {
    std::vector<UiButtonEntry> out;
    const auto found = panels_.find(id);
    if (found != panels_.end()) {
        for (const UiButtonEntry& entry : found->second.panel.entries) {
            if (!found->second.hidden_entries.contains(entry.id)) {
                out.push_back(entry);
            }
        }
    }
    return out;
}

std::vector<UiTextField> UiPanels::text_fields(std::string_view id) const {
    const auto found = panels_.find(id);
    return found == panels_.end() ? std::vector<UiTextField>{} : found->second.text_fields;
}

std::expected<UiTextField, std::string> UiPanels::text_field(std::string_view panel, std::string_view field) const {
    const auto found = state(panel);
    if (!found) {
        return std::unexpected(found.error());
    }
    const std::vector<UiTextField>& fields = (*found)->text_fields;
    const auto match = std::ranges::find(fields, field, &UiTextField::id);
    if (match != fields.end()) {
        return *match;
    }
    return std::unexpected("panel `" + std::string(panel) + "` has no text field `" + std::string(field) +
                           "`; text fields: " + (fields.empty() ? "none" : joined_ids(fields)));
}

std::expected<void, std::string> UiPanels::hide_entry(std::string_view id, std::string_view entry) {
    const auto known = this->entry(id, entry);
    if (!known) {
        return std::unexpected(known.error());
    }
    const auto found = state_mut(id);
    if (!found) {
        return std::unexpected(found.error());
    }
    (*found)->hidden_entries.insert(known->id);
    return {};
}

std::expected<void, std::string> UiPanels::show_entry(std::string_view id, std::string_view entry) {
    const auto known = this->entry(id, entry);
    if (!known) {
        return std::unexpected(known.error());
    }
    const auto found = state_mut(id);
    if (!found) {
        return std::unexpected(found.error());
    }
    (*found)->hidden_entries.erase(known->id);
    return {};
}

std::expected<UiButtonEntry, std::string> UiPanels::entry(std::string_view id, std::string_view entry) const {
    const auto found = state(id);
    if (!found) {
        return std::unexpected(found.error());
    }
    const std::vector<UiButtonEntry>& entries = (*found)->panel.entries;
    const auto match = std::ranges::find(entries, entry, &UiButtonEntry::id);
    if (match != entries.end()) {
        return *match;
    }
    return std::unexpected("panel `" + std::string(id) + "` has no entry `" + std::string(entry) +
                           "`; entries: " + joined_ids(entries));
}

std::vector<std::pair<std::string, std::string>> UiPanels::entries_with_unknown_commands(
    const std::function<bool(std::string_view)>& is_registered) const {
    std::vector<std::pair<std::string, std::string>> unknown;
    for (const auto& [id, state] : panels_) {
        for (const UiButtonEntry& entry : state.panel.entries) {
            std::string command = first_word(entry.command_line);
            if (!is_registered(command)) {
                unknown.emplace_back(id + "/" + entry.id, std::move(command));
            }
        }
        for (const UiTextField& field : state.text_fields) {
            if (!is_registered(field.submit_command)) {
                unknown.emplace_back(id + "/" + field.id, field.submit_command);
            }
            if (field.empty_submit_line) {
                std::string command = first_word(*field.empty_submit_line);
                if (!command.empty() && !is_registered(command)) {
                    unknown.emplace_back(id + "/" + field.id + " (empty submit)", std::move(command));
                }
            }
        }
    }
    return unknown;
}

std::string UiTextFields::text(std::string_view panel, std::string_view field) const {
    const auto found = texts.find({std::string(panel), std::string(field)});
    return found == texts.end() ? std::string() : found->second;
}

std::optional<std::string> text_field_submit_line(const UiTextField& field, std::string_view text) {
    while (!text.empty() && is_blank(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_blank(text.back())) {
        text.remove_suffix(1);
    }
    if (text.empty()) {
        return field.empty_submit_line;
    }
    return field.submit_command + " " + std::string(text);
}

std::string fit_text_field(const UiTextField& field, std::string_view text) {
    std::string out;
    std::size_t characters = 0;
    bool taking = true;
    for (const char byte : text) {
        if (byte == '\n' || byte == '\r') {
            continue;
        }
        // A UTF-8 continuation byte belongs to the character before it.
        if ((static_cast<unsigned char>(byte) & 0xC0U) != 0x80U) {
            taking = characters < field.max_chars;
            characters += 1;
        }
        if (taking) {
            out += byte;
        }
    }
    return out;
}

void register_panel(App& app, UiPanel panel) {
    app.world().init_resource<UiPanels>().add(std::move(panel));
}

void register_text_fields(App& app, std::string_view panel, std::vector<UiTextField> fields) {
    app.world().init_resource<UiPanels>().add_text_fields(panel, std::move(fields));
}

}  // namespace retreat::engine_api
