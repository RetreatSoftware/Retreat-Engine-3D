#include "runtime.hpp"

#include <RmlUi/Core.h>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include <stb_image.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <optional>

#include "default_font_generated.hpp"
#include "render.hpp"
#include "retreat_engine_api/error.hpp"
#include "retreat_engine_ui/images.hpp"

namespace retreat::engine_ui {
namespace {

using engine_api::UiTheme;

// The one runtime of the process.
bool runtime_exists = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): RmlUi is global

class SystemInterface final : public Rml::SystemInterface {
public:
    // Nothing animates: the UI's picture depends on the model only.
    double GetElapsedTime() override {
        return 0.0;
    }
    // Image names are ours (view.hpp), not paths relative to a document.
    void JoinPath(Rml::String& translated, const Rml::String& /*document*/, const Rml::String& path) override {
        translated = path;
    }
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override {
        if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_WARNING || type == Rml::Log::LT_ASSERT) {
            messages.push_back(message);
        }
        return true;
    }
    std::vector<std::string> messages;
};

// RmlUi opens no file: documents, fonts and images all come from memory, so nothing depends on the working folder.
class NoFiles final : public Rml::FileInterface {
public:
    Rml::FileHandle Open(const Rml::String& /*path*/) override {
        return 0;
    }
    void Close(Rml::FileHandle /*file*/) override {}
    size_t Read(void* /*buffer*/, size_t /*size*/, Rml::FileHandle /*file*/) override {
        return 0;
    }
    bool Seek(Rml::FileHandle /*file*/, long /*offset*/, int /*origin*/) override {
        return false;
    }
    size_t Tell(Rml::FileHandle /*file*/) override {
        return 0;
    }
};

// A string attribute, read by reference: Element::GetAttribute<T> converts through a template clang-analyzer rejects.
std::string attribute(const Rml::Element& element, const char* name) {
    const Rml::ElementAttributes& attributes = element.GetAttributes();
    const auto found = attributes.find(name);
    return found != attributes.end() ? found->second.GetReference<Rml::String>() : std::string();
}

class Clicks final : public Rml::EventListener {
public:
    void ProcessEvent(Rml::Event& event) override {
        for (const Rml::Element* element = event.GetTargetElement(); element != nullptr;
             element = element->GetParentNode()) {
            if (element->HasAttribute("data-entry")) {
                clicks.emplace_back(attribute(*element, "data-panel"), attribute(*element, "data-entry"));
                return;
            }
        }
    }
    std::vector<std::pair<std::string, std::string>> clicks;
};

// An element and what was last set on it.
struct Live {
    ViewNode shown;  // without its children
    Rml::Element* element = nullptr;
    std::vector<Live> children;
};

void set_attributes(Live& live, const ViewNode& wanted) {
    Rml::Element& element = *live.element;
    if (live.shown.classes != wanted.classes) {
        element.SetClassNames(wanted.classes);
        live.shown.classes = wanted.classes;
    }
    if (live.shown.style != wanted.style) {
        // Setting the attribute only adds properties: the old ones are removed by name first.
        const std::string_view old = live.shown.style;
        for (std::size_t from = 0; from < old.size();) {
            const std::size_t end = std::min(old.find(';', from), old.size());
            const std::string_view declaration = old.substr(from, end - from);
            if (const std::size_t colon = declaration.find(':'); colon != std::string_view::npos) {
                element.RemoveProperty(std::string(declaration.substr(0, colon)));
            }
            from = end + 1;
        }
        element.SetAttribute("style", wanted.style);
        live.shown.style = wanted.style;
    }
    if (live.shown.text != wanted.text) {
        if (auto* text = rmlui_dynamic_cast<Rml::ElementText*>(element.GetFirstChild()); text != nullptr) {
            text->SetText(wanted.text);
        } else {
            element.AppendChild(element.GetOwnerDocument()->CreateTextNode(wanted.text));
        }
        live.shown.text = wanted.text;
    }
    if (live.shown.entry != wanted.entry || live.shown.panel != wanted.panel) {
        element.SetAttribute("data-panel", wanted.panel);
        element.SetAttribute("data-entry", wanted.entry);
        live.shown.panel = wanted.panel;
        live.shown.entry = wanted.entry;
    }
}

void reconcile(Live& live, const ViewNode& wanted);

// Gives `live` exactly the wanted children, keyed. A child that stays is never detached unless its order changed:
// RmlUi drops a half-done click on an element that leaves the document.
void reconcile_children(Live& live, const std::vector<ViewNode>& wanted) {
    std::erase_if(live.children, [&](const Live& child) {
        const bool gone =
            std::ranges::none_of(wanted, [&](const ViewNode& node) { return node.key == child.shown.key; });
        if (gone) {
            live.element->RemoveChild(child.element);
        }
        return gone;
    });
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        const ViewNode& node = wanted[i];
        if (i < live.children.size() && live.children[i].shown.key == node.key) {
            continue;
        }
        Rml::Element* before = i < live.children.size() ? live.children[i].element : nullptr;
        const auto found = std::ranges::find_if(live.children, [&](const Live& c) { return c.shown.key == node.key; });
        Live child;
        Rml::ElementPtr owned;
        if (found != live.children.end()) {
            owned = live.element->RemoveChild(found->element);
            child = std::move(*found);
            live.children.erase(found);
        } else {
            child.shown.key = node.key;
            owned = live.element->GetOwnerDocument()->CreateElement(node.text.empty() ? "div" : "span");
        }
        child.element = before != nullptr ? live.element->InsertBefore(std::move(owned), before)
                                          : live.element->AppendChild(std::move(owned));
        live.children.insert(live.children.begin() + static_cast<std::ptrdiff_t>(i), std::move(child));
    }
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        reconcile(live.children[i], wanted[i]);
    }
}

void reconcile(Live& live, const ViewNode& wanted) {
    set_attributes(live, wanted);
    // A text element's one child is its text node, which the view does not list.
    if (wanted.text.empty()) {
        reconcile_children(live, wanted.children);
    }
}

std::expected<UiImage, std::string> decode_png(std::span<const std::uint8_t> bytes) {
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels =
        stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 4);
    if (pixels == nullptr) {
        return std::unexpected(std::string("not a readable PNG: ") + stbi_failure_reason());
    }
    UiImage image{.width = static_cast<std::uint32_t>(width), .height = static_cast<std::uint32_t>(height), .rgba = {}};
    image.rgba.assign(pixels, pixels + std::size_t{4} * image.width * image.height);
    stbi_image_free(pixels);
    return image;
}

}  // namespace

struct UiRuntime::State {
    explicit State(engine_gpu::GpuDevice& device)
        : render(device, [this](std::string_view name) { return image(name); }) {}

    SystemInterface system;
    NoFiles files;
    Clicks clicks;
    UiRenderInterface render;
    Rml::Context* context = nullptr;
    Rml::ElementDocument* document = nullptr;
    Live root;
    UiTheme theme;
    std::map<std::string, UiImage, std::less<>> images;           // by the name a stylesheet gives them
    std::map<std::string, UiImage, std::less<>> icons;            // item images, kept across themes
    std::map<std::string, std::vector<std::uint8_t>> font_files;  // RmlUi reads them while it runs
    std::map<std::pair<std::string, int>, std::string> families;  // (path, weight) -> family
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    std::optional<std::pair<int, int>> pointer;

    // The image a stylesheet or style names, made or already loaded.
    const UiImage* image(std::string_view name);
    std::expected<std::string, std::string> family(const std::string& path, int weight, const AssetReader& assets);
};

const UiImage* UiRuntime::State::image(std::string_view name) {
    if (const auto found = images.find(name); found != images.end()) {
        return &found->second;
    }
    if (const auto found = icons.find(name); found != icons.end()) {
        return &found->second;
    }
    if (name == window_shadow_image_name && theme.window.shadow) {
        ShadowImage shadow = box_shadow_image(*theme.window.shadow, theme.window.radius, shadow_blur, shadow_spread);
        return &images.emplace(std::string(name), std::move(shadow.image)).first->second;
    }
    if (name == shadow_image_name && theme.menu.shadow) {
        ShadowImage shadow = box_shadow_image(*theme.menu.shadow, theme.menu.radius, shadow_blur, shadow_spread);
        return &images.emplace(std::string(name), std::move(shadow.image)).first->second;
    }
    if (!name.starts_with(badge_image_prefix)) {
        return nullptr;
    }
    float size = 0.0F;
    const std::string_view digits = name.substr(badge_image_prefix.size());
    std::from_chars(digits.data(), digits.data() + digits.size(), size);
    const auto& look = theme.hud;
    const UiImage* art = nullptr;
    float slice = 0.0F;
    if (theme.art.badge) {
        art = image(std::string(asset_image_prefix) + theme.art.badge->image);
        slice = theme.art.badge->slice;
    }
    const DiamondLook diamond{.fill = look.badge_fill,
                              .border = look.badge_border,
                              .border_width = look.badge_border_width,
                              .outline = look.box_outline,
                              .outline_width = look.box_outline_width};
    return &images.emplace(std::string(name), diamond_image(size, diamond, art, slice)).first->second;
}

std::expected<std::string, std::string> UiRuntime::State::family(const std::string& path, int weight,
                                                                 const AssetReader& assets) {
    if (path.empty()) {
        return std::string(default_font_family);
    }
    const auto key = std::pair(path, weight);
    if (const auto found = families.find(key); found != families.end()) {
        return found->second;
    }
    auto file = font_files.find(path);
    if (file == font_files.end()) {
        auto bytes = assets(path);
        if (!bytes) {
            return std::unexpected(
                std::format("the UI theme's font `{}` failed to load ({}); put the file in the "
                            "game's assets folder or fix UiTheme",
                            path, bytes.error()));
        }
        file = font_files.emplace(path, *std::move(bytes)).first;
    }
    std::string name = std::format("ui-font-{}", families.size());
    const Rml::Span<const Rml::byte> data(file->second.data(), file->second.size());
    if (!Rml::LoadFontFace(data, name, Rml::Style::FontStyle::Normal, static_cast<Rml::Style::FontWeight>(weight))) {
        return std::unexpected(
            std::format("the UI theme's font `{}` failed to load (not a font FreeType reads); fix UiTheme", path));
    }
    families.emplace(key, name);
    return name;
}

UiRuntime::UiRuntime(engine_gpu::GpuDevice& device) {
    if (runtime_exists) {
        throw engine_api::FatalError(
            "engine.ui: only one app that draws UI may exist at a time (RmlUi is process-wide)");
    }
    state_ = std::make_unique<State>(device);
    Rml::SetSystemInterface(&state_->system);
    Rml::SetFileInterface(&state_->files);
    Rml::SetRenderInterface(&state_->render);
    if (!Rml::Initialise()) {
        throw engine_api::FatalError("engine.ui: RmlUi failed to start");
    }
    runtime_exists = true;
    // A constructor that throws runs no destructor: RmlUi must not keep the interfaces that die with state_.
    try {
        const Rml::Span<const Rml::byte> font(default_font.data(), default_font.size());
        if (!Rml::LoadFontFace(font, std::string(default_font_family), Rml::Style::FontStyle::Normal,
                               Rml::Style::FontWeight::Normal, true)) {
            throw engine_api::FatalError("engine.ui: the built-in font failed to load");
        }
        state_->context = Rml::CreateContext("ui", {static_cast<int>(state_->width), static_cast<int>(state_->height)});
        if (state_->context == nullptr) {
            throw engine_api::FatalError("engine.ui: RmlUi could not make its context");
        }
    } catch (...) {
        Rml::Shutdown();
        runtime_exists = false;
        throw;
    }
}

UiRuntime::~UiRuntime() {
    Rml::Shutdown();
    runtime_exists = false;
}

std::expected<void, std::string> UiRuntime::apply_theme(const UiTheme& theme, const AssetReader& files) {
    State& s = *state_;
    std::map<std::string, UiImage, std::less<>> images;
    ImageSizes sizes;
    for (const std::string& path : theme.art.image_paths()) {
        const auto failed = [&path](std::string_view why) {
            return std::unexpected(
                std::format("the UI theme's art image `{}` failed to load ({}); put the file in "
                            "the game's assets folder or fix UiTheme",
                            path, why));
        };
        const auto bytes = files(path);
        if (!bytes) {
            return failed(bytes.error());
        }
        auto image = decode_png(*bytes);
        if (!image) {
            return failed(image.error());
        }
        sizes.emplace(path, std::pair(image->width, image->height));
        images.emplace(std::string(asset_image_prefix) + path, *std::move(image));
    }
    const auto title = s.family(theme.title_font, static_cast<int>(std::lround(theme.title_weight)), files);
    if (!title) {
        return std::unexpected(title.error());
    }
    const auto body = s.family(theme.body_font, 400, files);
    if (!body) {
        return std::unexpected(body.error());
    }
    if (s.document != nullptr) {
        s.document->Close();
        s.context->Update();
        s.document = nullptr;
    }
    Rml::ReleaseTextures();
    s.theme = theme;
    s.images = std::move(images);
    const std::string rml = "<rml><head><style>" + stylesheet(theme, sizes, {.title = *title, .body = *body}) +
                            "</style></head><body></body></rml>";
    s.document = s.context->LoadDocumentFromMemory(rml);
    if (s.document == nullptr) {
        return std::unexpected(std::string("RmlUi could not load the UI document (engine bug)"));
    }
    s.document->AddEventListener(Rml::EventId::Click, &s.clicks);
    s.document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    s.root = Live{};
    s.root.element = s.document;
    return {};
}

void UiRuntime::sync(const ViewNode& view, std::uint32_t width, std::uint32_t height) {
    State& s = *state_;
    if (s.document == nullptr) {
        return;
    }
    if (width != s.width || height != s.height) {
        s.width = width;
        s.height = height;
        s.context->SetDimensions({static_cast<int>(width), static_cast<int>(height)});
    }
    // The view's root goes inside the body, so the body keeps the stylesheet's own look.
    reconcile_children(s.root, {view});
    s.context->Update();
}

std::expected<void, std::string> UiRuntime::add_icon(const std::string& path, std::span<const std::uint8_t> png) {
    auto image = decode_png(png);
    if (!image) {
        return std::unexpected(image.error());
    }
    state_->icons.insert_or_assign(std::string(asset_image_prefix) + path, *std::move(image));
    return {};
}

void UiRuntime::draw(engine_render::Renderer& renderer) {
    State& s = *state_;
    s.render.begin_frame(s.width, s.height);
    s.context->Render();
    s.render.add_draws(renderer);
}

void UiRuntime::pointer_move(float x, float y) {
    const std::pair<int, int> at(static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y)));
    state_->pointer = at;
    state_->context->ProcessMouseMove(at.first, at.second, 0);
}

void UiRuntime::pointer_button(bool down) {
    if (down) {
        state_->context->ProcessMouseButtonDown(0, 0);
    } else {
        state_->context->ProcessMouseButtonUp(0, 0);
    }
}

void UiRuntime::pointer_leave() {
    state_->pointer.reset();
    state_->context->ProcessMouseLeave();
}

std::vector<std::pair<std::string, std::string>> UiRuntime::take_clicks() {
    return std::exchange(state_->clicks.clicks, {});
}

std::vector<std::string> UiRuntime::take_messages() {
    return std::exchange(state_->system.messages, {});
}

}  // namespace retreat::engine_ui
