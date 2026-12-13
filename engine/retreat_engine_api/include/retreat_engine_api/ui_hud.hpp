// HUD readouts modules show over the game (port of retreat_engine_api/src/ui_hud.rs): text, a crosshair, bars (also
// stacked with a diamond badge) and maps.
//
// A module declares widgets with register_hud_widget and changes them through the UiHud resource. Layout is computed
// from what is shown (compute_hud_layout): widgets stack per anchor in id order, button panels at the top corners push
// them down, and a hidden or empty widget takes no room.
#pragma once

#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/ui_color.hpp"
#include "retreat_engine_api/ui_panel.hpp"

namespace retreat::engine_api {

inline constexpr float hud_text_width = 420.0F;  // the column a text widget takes
inline constexpr float hud_line_height = 1.3F;   // line height per font size
inline constexpr UiVec2 hud_panel_padding{10.0F, 4.0F};
inline constexpr float hud_stack_gap = 3.0F;    // between the bars of a stack
inline constexpr float hud_stack_inset = 3.0F;  // between a stack's frame and its bars
inline constexpr float hud_badge_gap = 4.0F;    // between a badge and its stack

enum class HudAnchor : std::uint8_t { TopLeft, TopCenter, TopRight, Center, BottomLeft, BottomCenter, BottomRight };

struct HudKind {
    enum class Type : std::uint8_t { Text, Crosshair, Bar, Badge, Map };
    Type type = Type::Text;
    float font_size = 0.0F;  // Text
    UiVec2 size;             // Bar (width, height); Crosshair, Badge and Map (side, side)
    std::string stack;       // Bar and Badge: the stack's name (empty: a bar of its own)

    [[nodiscard]] static HudKind text(float font_size);
    [[nodiscard]] static HudKind crosshair(float size);
    [[nodiscard]] static HudKind bar(float width, float height, std::string stack = {});
    [[nodiscard]] static HudKind badge(float size, std::string stack);
    [[nodiscard]] static HudKind map(float size);
};

// A filled rectangle of a map, corners from 0 to 1.
struct HudMapRect {
    UiVec2 min;
    UiVec2 max;
    SrgbColor color;
    [[nodiscard]] bool operator==(const HudMapRect&) const = default;
};
// A dot on a map: its middle (0 to 1), width in pixels and color.
struct HudMapMarker {
    UiVec2 at;
    float size = 0.0F;
    SrgbColor color;
    [[nodiscard]] bool operator==(const HudMapMarker&) const = default;
};
// Rectangles are drawn first, then markers in order. Points outside 0..1 are not drawn.
struct HudMap {
    std::vector<HudMapRect> rects;
    std::vector<HudMapMarker> markers;
    [[nodiscard]] bool operator==(const HudMap&) const = default;
};

struct HudWidget {
    std::string id;  // unique, one word
    HudAnchor anchor = HudAnchor::TopLeft;
    HudKind kind;
    bool visible = false;  // shown from the start
};

// White without a panel unless a module changes it.
struct HudStyle {
    SrgbColor color = SrgbColor::white();
    std::optional<SrgbColor> panel;  // behind a text widget; a crosshair has none
    [[nodiscard]] bool operator==(const HudStyle&) const = default;
};

struct HudState {
    HudWidget widget;
    std::string text;
    bool visible = false;
    HudStyle style;
    float fill = 0.0F;  // how full a bar is, 0 to 1
    HudMap map;

    // Visible, and a text widget has text.
    [[nodiscard]] bool is_drawn() const {
        return visible && (widget.kind.type != HudKind::Type::Text || !text.empty());
    }
};

// Every widget of the app (a resource).
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map allocates when moved
class UiHud {
public:
    // FatalError on a bad or repeated id, or a second badge naming one stack.
    void add(HudWidget widget);
    [[nodiscard]] std::vector<const HudState*> widgets() const;  // in id order
    [[nodiscard]] const HudState* widget(std::string_view id) const;
    [[nodiscard]] std::expected<void, std::string> set_text(std::string_view id, std::string text);
    [[nodiscard]] std::expected<void, std::string> set_visible(std::string_view id, bool visible);
    [[nodiscard]] std::expected<void, std::string> set_style(std::string_view id, const HudStyle& style);
    // Clamped to 0..1; a NaN counts as 0. Only a bar.
    [[nodiscard]] std::expected<void, std::string> set_fill(std::string_view id, float fill);
    [[nodiscard]] std::expected<void, std::string> set_map(std::string_view id, HudMap map);  // only a map

private:
    [[nodiscard]] std::expected<HudState*, std::string> state_mut(std::string_view id);
    std::map<std::string, HudState, std::less<>> widgets_;
};

// The height button panels take at the top corners (and up from the bottom left), margin excluded.
struct HudOccupied {
    float top_left = 0.0F;
    float top_right = 0.0F;
    float bottom_left = 0.0F;
};

// Widgets drawn together: a crosshair, a text line, a bar or map, the lines sharing a panel, or a stack of bars.
struct HudBlock {
    HudAnchor anchor = HudAnchor::TopLeft;
    UiRect rect;  // text blocks are hud_text_width wide; the panel drawn in one is only as wide as its text
    std::optional<SrgbColor> panel;
    std::vector<std::pair<std::string, UiRect>> lines;  // (widget id, its line), top to bottom
    bool stack = false;                                 // one frame around `rect`, the lines the bars inside
};

[[nodiscard]] HudOccupied hud_occupied_by_panels(const UiPanels& panels, UiVec2 viewport);
// Pure: where every drawn widget goes. `widgets` in id order.
[[nodiscard]] std::vector<HudBlock> compute_hud_layout(const std::vector<const HudState*>& widgets, UiVec2 viewport,
                                                       const HudOccupied& occupied);
// How far down the top panels and top HUD text reach (item windows start below it).
[[nodiscard]] float top_area_bottom(const UiPanels& panels, const std::vector<const HudState*>& hud, UiVec2 viewport);
// How much of the bottom the bottom-anchored HUD takes.
[[nodiscard]] float bottom_area_height(const UiPanels& panels, const std::vector<const HudState*>& hud,
                                       UiVec2 viewport);

void register_hud_widget(App& app, HudWidget widget);

}  // namespace retreat::engine_api
