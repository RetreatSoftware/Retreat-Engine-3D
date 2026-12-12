#include "retreat_engine_render/render_graph.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace retreat::engine_render {

using engine_gpu::is_depth_format;
using engine_gpu::LoadOp;

void RenderGraph::add_target(TargetDesc target) {
    targets_.push_back({.desc = std::move(target)});
}

void RenderGraph::add_pass(PassNode pass) {
    passes_.push_back(std::move(pass));
    clears_.push_back({0.0F, 0.0F, 0.0F, 1.0F});
}

const RenderGraph::Target* RenderGraph::find(std::string_view name) const {
    const auto found =
        std::ranges::find_if(targets_, [name](const Target& target) { return target.desc.name == name; });
    return found == targets_.end() ? nullptr : &*found;
}

std::expected<void, RenderError> RenderGraph::validate() const {
    const auto bad = [](std::string message) {
        return std::unexpected(RenderError{.code = RenderErrorCode::BadGraph, .message = std::move(message)});
    };
    for (std::size_t i = 0; i < targets_.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j) {
            if (targets_[i].desc.name == targets_[j].desc.name) {
                return bad(std::format("render graph: target `{}` is declared twice", targets_[i].desc.name));
            }
        }
    }
    std::vector<std::string> written;
    const auto was_written = [&written](const std::string& name) {
        return std::ranges::find(written, name) != written.end();
    };
    for (std::size_t i = 0; i < passes_.size(); ++i) {
        const PassNode& pass = passes_[i];
        const std::string where = "render graph pass `" + pass.name + "`: ";
        if (pass_index(pass.name) != i) {
            return bad(std::format("{}the name is used twice", where));
        }
        if (pass.colors.empty() && pass.depth.empty()) {
            return bad(std::format("{}it draws into nothing", where));
        }
        if (!pass.resolves.empty() && pass.resolves.size() != pass.colors.size()) {
            return bad(std::format("{}`resolves` needs one target per color target", where));
        }
        std::vector<std::string> outputs = pass.colors;
        outputs.insert(outputs.end(), pass.resolves.begin(), pass.resolves.end());
        if (!pass.depth.empty()) {
            outputs.push_back(pass.depth);
        }
        for (const std::string& name : outputs) {
            if (find(name) == nullptr) {
                return bad(std::format("{}unknown target `{}`", where, name));
            }
        }
        for (const std::string& name : pass.colors) {
            if (is_depth_format(find(name)->desc.format)) {
                return bad(std::format("{}`{}` is a depth target used as a color target", where, name));
            }
            if (pass.color_load == LoadOp::Load && !was_written(name)) {
                return bad(std::format("{}it loads `{}`, which no earlier pass wrote", where, name));
            }
        }
        if (!pass.depth.empty()) {
            if (!is_depth_format(find(pass.depth)->desc.format)) {
                return bad(std::format("{}`{}` is not a depth target", where, pass.depth));
            }
            if (pass.depth_load == LoadOp::Load && !was_written(pass.depth)) {
                return bad(std::format("{}it loads `{}`, which no earlier pass wrote", where, pass.depth));
            }
        }
        for (std::size_t c = 0; c < pass.resolves.size(); ++c) {
            if (find(pass.colors[c])->desc.samples == 1 || find(pass.resolves[c])->desc.samples != 1) {
                return bad(std::format(
                    "{}resolving needs a multisampled color target and a single-sample resolve target", where));
            }
        }
        for (const std::string& name : pass.reads) {
            const Target* target = find(name);
            if (target == nullptr || std::ranges::find(outputs, name) != outputs.end() || !was_written(name) ||
                target->desc.samples != 1) {
                return bad(std::format(
                    "{}it reads `{}`, which must be a single-sample target an earlier pass wrote and this one does not",
                    where, name));
            }
        }
        written.insert(written.end(), outputs.begin(), outputs.end());
    }
    return {};
}

void RenderGraph::resize(engine_gpu::GpuDevice& device, std::uint32_t width, std::uint32_t height) {
    for (Target& target : targets_) {
        const TargetDesc& desc = target.desc;
        const bool fixed = desc.width != 0 && desc.height != 0;
        if (target.texture) {
            if (fixed) {
                continue;
            }
            device.destroy(target.texture);
        }
        target.texture = device.create_texture({.width = fixed ? desc.width : width,
                                                .height = fixed ? desc.height : height,
                                                .format = desc.format,
                                                .sampled = desc.samples == 1,
                                                .render_target = true,
                                                .samples = desc.samples});
    }
    ++generation_;
}

engine_gpu::TextureId RenderGraph::texture(std::string_view target) const {
    const Target* found = find(target);
    return found == nullptr ? engine_gpu::TextureId{} : found->texture;
}

void RenderGraph::set_clear(std::string_view pass, const std::array<float, 4>& color) {
    const std::size_t index = pass_index(pass);
    if (index < clears_.size()) {
        clears_[index] = color;
    }
}

std::size_t RenderGraph::pass_index(std::string_view pass) const {
    const auto found = std::ranges::find_if(passes_, [pass](const PassNode& node) { return node.name == pass; });
    return static_cast<std::size_t>(found - passes_.begin());
}

void RenderGraph::execute(engine_gpu::GpuDevice& device, std::span<const std::vector<engine_gpu::Draw>> draws) const {
    for (std::size_t i = 0; i < passes_.size() && i < draws.size(); ++i) {
        const PassNode& node = passes_[i];
        engine_gpu::PassDesc pass;
        for (std::size_t c = 0; c < node.colors.size(); ++c) {
            pass.colors.push_back(
                {.texture = texture(node.colors[c]),
                 .resolve = node.resolves.empty() ? engine_gpu::TextureId{} : texture(node.resolves[c]),
                 .load = node.color_load,
                 .clear = clears_[i]});
        }
        if (!node.depth.empty()) {
            pass.depth = engine_gpu::DepthAttachment{.texture = texture(node.depth), .load = node.depth_load};
        }
        device.render(pass, draws[i]);
    }
}

}  // namespace retreat::engine_render
