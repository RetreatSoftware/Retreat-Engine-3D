#include "shader_host.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iterator>
#include <sstream>
#include <utility>
#include <vector>

#include "retreat_engine_api/time.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"

namespace retreat::engine_platform {

using engine_api::World;
using engine_assets::ShaderMaterialRegistry;

namespace {

/// Frames between two looks at the watched files.
constexpr std::uint32_t watch_interval = 15;

std::size_t line_count(const std::string& text) {
    const auto ends = static_cast<std::size_t>(std::ranges::count(text, '\n'));
    return ends + (text.empty() || text.back() == '\n' ? 0 : 1);
}

/// The file's text with Unix line ends, empty when it cannot be read.
std::string read_text(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(text, '\r');
    return text;
}

void read_file_again(World& world, engine_render::MeshScene& meshes, const std::string& name,
                     const std::filesystem::path& file) {
    const std::string text = read_text(file);
    if (!text.empty()) {
        auto& watch = world.resource<ShaderWatch>();
        watch.lines[name] = line_count(text);
        watch.reported.erase(name);
        meshes.reload_shader(name, text);
    }
}

void watch_files(World& world, engine_render::MeshScene& meshes) {
    const auto* folder = world.try_resource<const engine_assets::AssetFolder>();
    auto& watch = world.resource<ShaderWatch>();
    if (folder == nullptr) {
        return;
    }
    const bool look = ++watch.frame >= watch_interval;
    if (look) {
        watch.frame = 0;
    }
    for (const auto& [name, desc] : world.resource<const ShaderMaterialRegistry>().materials) {
        const std::filesystem::path file = engine_assets::asset_file(*folder, desc.path);
        // The file in the assets folder wins over the one built in, from the first frame on.
        const bool first = watch.read.insert(name).second;
        if (first) {
            static_cast<void>(watch.stamps.changed(file));
            read_file_again(world, meshes, name, file);
        } else if (look && watch.stamps.changed(file)) {
            read_file_again(world, meshes, name, file);
        }
    }
}

}  // namespace

std::string shader_failure(const std::string& path, std::size_t file_lines, const std::string& message) {
    std::string text = "shader `" + path + "` does not compile:";
    std::istringstream lines(message);
    for (std::string line; std::getline(lines, line);) {
        std::size_t number = 0;
        const auto [end, error] = std::from_chars(line.data(), line.data() + line.size(), number);
        if (error != std::errc{} || end == line.data() + line.size() || *end != ':') {
            text += "\n  " + line;
        } else if (file_lines != 0 && number > file_lines) {
            text += "\n  in the engine's appended shader code: " + line;
        } else {
            text.append("\n  ").append(path).append(":").append(line);
        }
    }
    return text +
           "\nfix the file and save it (it is read again while the app runs); a change of its uniforms or bindings "
           "needs a rebuild";
}

float shader_seconds(World& world) {
    const auto& time = world.resource<const engine_api::FixedTime>();
    constexpr engine_api::DurationNs hour = 3'600'000'000'000;
    return static_cast<float>(static_cast<double>((time.elapsed_ns() + time.overstep_ns()) % hour) * 1e-9);
}

void define_shaders(World& world, engine_render::MeshScene& meshes) {
    for (const auto& [name, desc] : world.resource<const ShaderMaterialRegistry>().materials) {
        if (!meshes.has_shader(name)) {
            engine_gpu::ShaderSource source = desc.source;
            source.name = desc.path;
            engine_gpu::ShaderSource skinned = desc.skinned;
            skinned.name = desc.path;
            meshes.define_shader(name, std::move(source), std::move(skinned), desc.uniforms);
        }
    }
}

void update_shaders(World& world, engine_render::MeshScene& meshes) {
    define_shaders(world, meshes);
    watch_files(world, meshes);
    auto& registry = world.resource<ShaderMaterialRegistry>();
    auto& watch = world.resource<ShaderWatch>();
    auto& pending = world.resource<engine_core::PendingCommandWork>();
    std::erase_if(registry.awaiting,
                  [&](const engine_assets::AwaitedShader& wait) { return wait.epoch != pending.epoch(); });
    const auto is_awaited = [&registry](const std::string& name) {
        return std::ranges::find(registry.awaiting, name, &engine_assets::AwaitedShader::material) !=
               registry.awaiting.end();
    };
    // Failures of materials compiled or reloaded are told once. One that nothing uses is left alone.
    for (const auto& [name, desc] : registry.materials) {
        if (!meshes.shader_started(name) && !is_awaited(name)) {
            continue;
        }
        const engine_gpu::PipelineStatus status = meshes.shader_status(name);
        if (status.state != engine_gpu::PipelineState::Failed || watch.reported[name] == status.message) {
            continue;
        }
        watch.reported[name] = status.message;
        const std::string failure = shader_failure(desc.path, watch.lines[name], status.message);
        engine_core::log_error(world, failure);
        if (!is_awaited(name)) {
            engine_core::fail_running_script(world, failure);
        }
    }
    std::erase_if(registry.awaiting, [&](const engine_assets::AwaitedShader& wait) {
        const std::string& name = wait.material;
        const engine_gpu::PipelineStatus status = meshes.shader_status(name);
        if (status.state == engine_gpu::PipelineState::Pending) {
            return false;
        }
        if (status.state == engine_gpu::PipelineState::Failed) {
            pending.fail(shader_failure(registry.materials.at(name).path, watch.lines[name], status.message));
        } else {
            pending.finish();
        }
        return true;
    });
}

}  // namespace retreat::engine_platform
