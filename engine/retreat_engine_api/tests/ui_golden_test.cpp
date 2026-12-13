// The UI layout rules against the frozen Rust build's output (migration/reference/values: panel_layout.json,
// panel_stacking.json, hud_layout.json). Every number must be equal as f32.
#include <gtest/gtest.h>

#include <charconv>
#include <cstdint>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "retreat_engine_api/ui_hud.hpp"
#include "retreat_engine_api/ui_panel.hpp"

namespace {

namespace api = retreat::engine_api;
using Json = nlohmann::json;

Json read_golden(const char* path) {
    std::ifstream file(path, std::ios::binary);
    EXPECT_TRUE(file.good()) << "cannot open " << path;
    return Json::parse(file);
}

void expect_rect(const api::UiRect& actual, const Json& expected, const std::string& where) {
    EXPECT_EQ(actual.left, expected[0].get<float>()) << where;
    EXPECT_EQ(actual.top, expected[1].get<float>()) << where;
    EXPECT_EQ(actual.width, expected[2].get<float>()) << where;
    EXPECT_EQ(actual.height, expected[3].get<float>()) << where;
}

void expect_slots(const std::vector<api::UiSlot>& actual, const Json& expected, const std::string& where) {
    ASSERT_EQ(actual.size(), expected.size()) << where;
    for (std::size_t index = 0; index < actual.size(); ++index) {
        EXPECT_EQ(actual[index].id, expected[index][0].get<std::string>()) << where;
        expect_rect(actual[index].rect, expected[index][1], where + " " + actual[index].id);
    }
}

void expect_layout(const api::PanelLayout& actual, const Json& expected, const std::string& where) {
    expect_rect(actual.bounds, expected["bounds"], where + " bounds");
    ASSERT_EQ(actual.title.has_value(), !expected["title"].is_null()) << where;
    if (actual.title) {
        expect_rect(*actual.title, expected["title"], where + " title");
    }
    expect_slots(actual.fields, expected["fields"], where + " fields");
    expect_slots(actual.buttons, expected["buttons"], where + " buttons");
}

api::PanelAnchor anchor_of(const std::string& name) {
    if (name == "TopLeft") {
        return api::PanelAnchor::TopLeft;
    }
    if (name == "TopRight") {
        return api::PanelAnchor::TopRight;
    }
    if (name == "BottomLeft") {
        return api::PanelAnchor::BottomLeft;
    }
    EXPECT_EQ(name, "Center");
    return api::PanelAnchor::Center;
}

api::PanelDirection direction_of(const std::string& name) {
    return name == "Row" ? api::PanelDirection::Row : api::PanelDirection::Column;
}

api::UiVec2 vec(const Json& value) {
    return {value[0].get<float>(), value[1].get<float>()};
}

std::vector<api::UiButtonEntry> entries(std::size_t count) {
    std::vector<api::UiButtonEntry> out;
    for (std::size_t index = 0; index < count; ++index) {
        const std::string id = "e" + std::to_string(index);
        out.push_back({.id = id, .label = id, .command_line = "x." + id});
    }
    return out;
}

TEST(UiGolden, PanelLayout) {
    const Json cases = read_golden(RETREAT_PANEL_LAYOUT_GOLDEN);
    ASSERT_GT(cases.size(), 100U);
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const Json& item = cases[index];
        std::vector<api::UiTextField> fields;
        for (std::size_t field = 0; field < item["fields"].get<std::size_t>(); ++field) {
            api::UiTextField text;
            text.id = "f" + std::to_string(field);
            fields.push_back(text);
        }
        const api::PanelLayout layout = api::compute_panel_layout(
            fields, entries(item["entries"].get<std::size_t>()), item["has_title"].get<bool>(),
            anchor_of(item["anchor"]), direction_of(item["direction"]), vec(item["viewport"]));
        expect_layout(layout, item["layout"], "case " + std::to_string(index));
    }
}

TEST(UiGolden, PanelStackingAndTextFields) {
    const Json golden = read_golden(RETREAT_PANEL_STACKING_GOLDEN);
    api::UiPanels panels;
    for (const Json& item : golden["panels_registered"]) {
        api::UiPanel panel;
        panel.id = item["id"];
        if (!item["title"].is_null()) {
            panel.title = item["title"].get<std::string>();
        }
        panel.anchor = anchor_of(item["anchor"]);
        panel.direction = direction_of(item["direction"]);
        panel.entries = entries(item["entries"].get<std::size_t>());
        panel.visible = item["visible"];
        panels.add(panel);
    }
    for (const Json& item : golden["cases"]) {
        panels.set_debug_shown(item["debug_shown"]);
        const auto layouts = panels.layouts(vec(item["viewport"]));
        ASSERT_EQ(layouts.size(), item["layouts"].size()) << item.dump();
        for (std::size_t index = 0; index < layouts.size(); ++index) {
            EXPECT_EQ(layouts[index].first, item["layouts"][index]["panel"].get<std::string>());
            expect_layout(layouts[index].second, item["layouts"][index]["layout"], layouts[index].first);
        }
    }
    const Json& text = golden["text_field"];
    api::UiTextField field;
    field.id = "say";
    field.max_chars = text["max_chars"];
    field.submit_command = text["submit_command"];
    field.empty_submit_line = text["empty_submit_line"].get<std::string>();
    for (const Json& item : text["cases"]) {
        const std::string typed = item["text"];
        EXPECT_EQ(api::fit_text_field(field, typed), item["fit"].get<std::string>()) << typed;
        const auto line = api::text_field_submit_line(field, typed);
        ASSERT_EQ(line.has_value(), !item["submit_line"].is_null()) << typed;
        if (line) {
            EXPECT_EQ(*line, item["submit_line"].get<std::string>());
        }
    }
}

// The number after `key: ` in a Rust Debug text such as `Bar { width: 220.0, height: 18.0, stack: None }`.
float number_of(const std::string& kind, const std::string& key) {
    const std::size_t at = kind.find(key + ": ");
    EXPECT_NE(at, std::string::npos) << kind;
    float value = 0.0F;
    const char* begin = kind.data() + at + key.size() + 2;
    static_cast<void>(std::from_chars(begin, kind.data() + kind.size(), value));
    return value;
}

std::string stack_of(const std::string& kind) {
    const std::size_t at = kind.find('"');
    return at == std::string::npos ? std::string() : kind.substr(at + 1, kind.rfind('"') - at - 1);
}

api::HudKind kind_of(const std::string& kind) {
    if (kind.starts_with("Text")) {
        return api::HudKind::text(number_of(kind, "font_size"));
    }
    if (kind.starts_with("Crosshair")) {
        return api::HudKind::crosshair(number_of(kind, "size"));
    }
    if (kind.starts_with("Bar")) {
        return api::HudKind::bar(number_of(kind, "width"), number_of(kind, "height"), stack_of(kind));
    }
    if (kind.starts_with("Badge")) {
        return api::HudKind::badge(number_of(kind, "size"), stack_of(kind));
    }
    EXPECT_TRUE(kind.starts_with("Map")) << kind;
    return api::HudKind::map(number_of(kind, "size"));
}

api::HudAnchor hud_anchor_of(const std::string& name) {
    const std::vector<std::string> names{"TopLeft",    "TopCenter",    "TopRight",   "Center",
                                         "BottomLeft", "BottomCenter", "BottomRight"};
    for (std::size_t index = 0; index < names.size(); ++index) {
        if (names[index] == name) {
            return static_cast<api::HudAnchor>(index);
        }
    }
    ADD_FAILURE() << "unknown anchor " << name;
    return api::HudAnchor::TopLeft;
}

TEST(UiGolden, HudLayout) {
    const Json golden = read_golden(RETREAT_HUD_LAYOUT_GOLDEN);
    // In the golden file's order, which is what the Rust capture passed (not id order).
    std::vector<api::HudState> states;
    for (const Json& item : golden["widgets"]) {
        api::HudState state;
        state.widget.id = item["id"];
        state.widget.anchor = hud_anchor_of(item["anchor"]);
        state.widget.kind = kind_of(item["kind"]);
        state.visible = true;
        state.text = item["text"];
        if (item["panel"].get<bool>()) {
            state.style.panel = api::SrgbColor(0.0F, 0.0F, 0.0F, 0.5F);
        }
        states.push_back(state);
    }
    std::vector<const api::HudState*> widgets;
    widgets.reserve(states.size());
    for (const api::HudState& state : states) {
        widgets.push_back(&state);
    }
    for (const Json& item : golden["cases"]) {
        const api::HudOccupied occupied{.top_left = item["occupied"]["top_left"],
                                        .top_right = item["occupied"]["top_right"],
                                        .bottom_left = item["occupied"]["bottom_left"]};
        const auto blocks = api::compute_hud_layout(widgets, vec(item["viewport"]), occupied);
        ASSERT_EQ(blocks.size(), item["blocks"].size()) << item["viewport"].dump();
        for (std::size_t index = 0; index < blocks.size(); ++index) {
            const Json& expected = item["blocks"][index];
            const std::string where = item["viewport"].dump() + " block " + std::to_string(index);
            EXPECT_EQ(blocks[index].anchor, hud_anchor_of(expected["anchor"])) << where;
            EXPECT_EQ(blocks[index].panel.has_value(), expected["has_panel"].get<bool>()) << where;
            EXPECT_EQ(blocks[index].stack, expected["stack"].get<bool>()) << where;
            expect_rect(blocks[index].rect, expected["rect"], where);
            ASSERT_EQ(blocks[index].lines.size(), expected["lines"].size()) << where;
            for (std::size_t line = 0; line < blocks[index].lines.size(); ++line) {
                EXPECT_EQ(blocks[index].lines[line].first, expected["lines"][line][0].get<std::string>()) << where;
                expect_rect(blocks[index].lines[line].second, expected["lines"][line][1], where);
            }
        }
    }
}

}  // namespace
