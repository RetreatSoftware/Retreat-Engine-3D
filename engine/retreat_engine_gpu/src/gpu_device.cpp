// GpuDevice: handle tables and the rules of the interface, shared by both backends.
#include "retreat_engine_gpu/gpu_device.hpp"

#include <algorithm>
#include <bit>
#include <format>
#include <utility>

#include "backend.hpp"
#include "retreat_engine_gpu/image.hpp"
#include "slot_table.hpp"

namespace retreat::engine_gpu {
namespace {

struct BufferInfo {
    BufferUsage usage = BufferUsage::Vertex;
    std::size_t size = 0;
};

struct GroupInfo {
    BindGroupLayoutId layout{};
    std::vector<BindGroupEntry> entries{};
};

struct PipelineInfo {
    std::vector<VertexBufferLayout> vertex_buffers{};
    std::vector<BindGroupLayoutId> layouts{};
    std::vector<TextureFormat> color_formats{};
    std::optional<DepthState> depth{};
    std::uint32_t samples = 1;
    bool checked = false;
};

std::size_t round_up(std::size_t value, std::size_t to) {
    return (value + to - 1) / to * to;
}

std::uint32_t vertex_format_size(VertexFormat format) {
    switch (format) {
        case VertexFormat::Float32x2:
            return 8;
        case VertexFormat::Float32x3:
            return 12;
        case VertexFormat::Float32x4:
            return 16;
        case VertexFormat::Unorm8x4:
        case VertexFormat::Uint8x4:
            return 4;
    }
    return 0;
}

bool visible(ShaderStages stages, ShaderStages one) {
    return stages == ShaderStages::VertexAndFragment || stages == one;
}

}  // namespace

struct GpuDevice::State {
    /// The backend of the device this state belongs to.
    GpuBackend* backend = nullptr;
    SlotTable<BufferId, BufferInfo> buffers;
    SlotTable<TextureId, TextureDesc> textures;
    SlotTable<SamplerId, SamplerDesc> samplers;
    SlotTable<BindGroupLayoutId, BindGroupLayoutDesc> layouts;
    SlotTable<BindGroupId, GroupInfo> groups;
    SlotTable<PipelineId, PipelineInfo> pipelines;
    std::string error;

    void fail(std::string message) {
        if (error.empty()) {
            error = std::move(message);
        }
    }

    /// The entry of a live handle, or null after recording why.
    template <typename Table, typename Id>
    auto* find(Table& table, Id id, const char* what, const char* where) {
        auto* info = table.find(id);
        if (info == nullptr) {
            fail(std::format("{}: the {} handle is null or destroyed (index {}, generation {})", where, what, id.index,
                             id.generation));
        }
        return info;
    }

    bool check_layout(const BindGroupLayoutDesc& desc) {
        std::uint32_t dynamic = 0;
        for (std::size_t i = 0; i < desc.bindings.size(); ++i) {
            const BindingDesc& binding = desc.bindings[i];
            for (std::size_t j = 0; j < i; ++j) {
                if (desc.bindings[j].binding == binding.binding) {
                    fail(std::format("create_bind_group_layout: binding {} is declared twice", binding.binding));
                    return false;
                }
            }
            if (binding.type != BindingType::Uniform) {
                if (binding.dynamic_offset) {
                    fail("create_bind_group_layout: only a uniform binding can have a dynamic offset");
                    return false;
                }
                continue;
            }
            dynamic += binding.dynamic_offset ? 1 : 0;
            if (binding.size == 0 || binding.size > max_uniform_binding_size) {
                fail(std::format("create_bind_group_layout: uniform binding {} needs a size of 1 to {} bytes, got {}",
                                 binding.binding, max_uniform_binding_size, binding.size));
                return false;
            }
        }
        if (dynamic > 1) {
            fail("create_bind_group_layout: a group has at most one dynamic-offset binding");
            return false;
        }
        return true;
    }

    bool check_entry(const BindingDesc& binding, const BindGroupEntry& entry) {
        const auto where = "create_bind_group";
        switch (binding.type) {
            case BindingType::Uniform: {
                const BufferInfo* buffer = find(buffers, entry.buffer, "buffer", where);
                if (buffer == nullptr) {
                    return false;
                }
                if (buffer->usage != BufferUsage::Uniform || entry.buffer_offset % uniform_offset_alignment != 0 ||
                    std::size_t{entry.buffer_offset} + binding.size > buffer->size) {
                    fail(std::format(
                        "create_bind_group: binding {} needs a Uniform buffer with {} bytes at an offset multiple of "
                        "{} (offset {}, buffer size {})",
                        binding.binding, binding.size, uniform_offset_alignment, entry.buffer_offset, buffer->size));
                    return false;
                }
                return true;
            }
            case BindingType::Texture:
            case BindingType::DepthTexture: {
                const TextureDesc* texture = find(textures, entry.texture, "texture", where);
                if (texture == nullptr) {
                    return false;
                }
                const bool depth = binding.type == BindingType::DepthTexture;
                if (!texture->sampled || texture->samples != 1 || is_depth_format(texture->format) != depth) {
                    fail(std::format("create_bind_group: binding {} needs a sampled, single-sample {} texture",
                                     binding.binding, depth ? "depth" : "color"));
                    return false;
                }
                return true;
            }
            case BindingType::Sampler:
            case BindingType::ComparisonSampler: {
                const SamplerDesc* sampler = find(samplers, entry.sampler, "sampler", where);
                if (sampler == nullptr) {
                    return false;
                }
                const bool comparison = binding.type == BindingType::ComparisonSampler;
                if (sampler->compare.has_value() != comparison) {
                    fail(std::format("create_bind_group: binding {} needs a {} sampler", binding.binding,
                                     comparison ? "comparison" : "non-comparison"));
                    return false;
                }
                return true;
            }
        }
        return false;
    }

    bool check_pipeline(const PipelineDesc& desc) {
        const std::string where = "create_pipeline `" + desc.shader.name + "`";
        if (desc.layouts.size() > max_bind_groups || desc.vertex_buffers.size() > max_vertex_buffers ||
            desc.color_formats.size() > max_color_attachments) {
            fail(where + ": too many bind groups, vertex buffers or color formats");
            return false;
        }
        if (desc.samples != 1 && desc.samples != msaa_samples) {
            fail(std::format("{}: samples must be 1 or {}", where, msaa_samples));
            return false;
        }
        if (std::ranges::any_of(desc.color_formats, is_depth_format) ||
            (desc.depth && !is_depth_format(desc.depth->format))) {
            fail(where + ": a color format is a depth format, or the depth format is not one");
            return false;
        }
        if (!desc.color_formats.empty() && !desc.shader.has_fragment) {
            fail(where + ": the pipeline has color targets but the shader has no fs_main");
            return false;
        }
        for (const VertexBufferLayout& buffer : desc.vertex_buffers) {
            for (const VertexAttribute& attribute : buffer.attributes) {
                if (attribute.location >= 16 ||
                    attribute.offset + vertex_format_size(attribute.format) > buffer.stride) {
                    fail(std::format("{}: vertex attribute {} is above location 15 or outside its stride", where,
                                     attribute.location));
                    return false;
                }
            }
        }
        std::vector<const BindGroupLayoutDesc*> found;
        for (const BindGroupLayoutId id : desc.layouts) {
            const BindGroupLayoutDesc* layout = find(layouts, id, "bind group layout", "create_pipeline");
            if (layout == nullptr) {
                return false;
            }
            found.push_back(layout);
        }
        for (const ShaderBinding& need : desc.shader.bindings) {
            const BindingDesc* have = nullptr;
            if (need.group < found.size()) {
                for (const BindingDesc& binding : found[need.group]->bindings) {
                    have = binding.binding == need.binding ? &binding : have;
                }
            }
            if (have == nullptr || have->type != need.type) {
                fail(std::format("{}: the shader declares @group({}) @binding({}), which the pipeline's layouts {}",
                                 where, need.group, need.binding,
                                 have == nullptr ? "do not have" : "give another type"));
                return false;
            }
        }
        // WebGL2 guarantees 12 uniform blocks per stage and 16 fragment texture units.
        for (const ShaderStages stage : {ShaderStages::Vertex, ShaderStages::Fragment}) {
            std::uint32_t uniforms = 0;
            std::uint32_t textures_seen = 0;
            for (const BindGroupLayoutDesc* layout : found) {
                for (const BindingDesc& binding : layout->bindings) {
                    if (!visible(binding.stages, stage)) {
                        continue;
                    }
                    uniforms += binding.type == BindingType::Uniform ? 1 : 0;
                    textures_seen +=
                        binding.type == BindingType::Texture || binding.type == BindingType::DepthTexture ? 1 : 0;
                }
            }
            if (uniforms > 12 || textures_seen > 16) {
                fail(where + ": more than 12 uniform buffers or 16 textures in one stage (WebGL2 limits)");
                return false;
            }
        }
        return true;
    }

    bool check_pass(const PassDesc& pass, std::uint32_t& width, std::uint32_t& height, std::uint32_t& samples) {
        width = 0;
        const auto fits = [&](const TextureDesc& desc) {
            if (width == 0) {
                width = desc.width;
                height = desc.height;
                samples = desc.samples;
                return true;
            }
            return desc.width == width && desc.height == height && desc.samples == samples;
        };
        if (pass.colors.size() > max_color_attachments || (pass.colors.empty() && !pass.depth)) {
            fail("render: a pass needs 1 to 4 color attachments, or a depth attachment");
            return false;
        }
        for (const ColorAttachment& color : pass.colors) {
            const TextureDesc* target = find(textures, color.texture, "color texture", "render");
            if (target == nullptr) {
                return false;
            }
            if (!target->render_target || is_depth_format(target->format) || !fits(*target)) {
                fail("render: color attachments must be color render targets of one size and sample count");
                return false;
            }
            if (color.resolve) {
                const TextureDesc* resolve = find(textures, color.resolve, "resolve texture", "render");
                if (resolve == nullptr) {
                    return false;
                }
                if (target->samples == 1 || resolve->samples != 1 || !resolve->render_target ||
                    resolve->format != target->format || resolve->width != target->width ||
                    resolve->height != target->height) {
                    fail("render: a resolve target needs a multisampled source and the same format and size");
                    return false;
                }
            }
        }
        if (pass.depth) {
            const TextureDesc* target = find(textures, pass.depth->texture, "depth texture", "render");
            if (target == nullptr) {
                return false;
            }
            if (!target->render_target || !is_depth_format(target->format) || !fits(*target)) {
                fail(
                    "render: the depth attachment must be a depth render target of the color targets' size and "
                    "sample count");
                return false;
            }
        }
        if (pass.viewport && (pass.viewport->width == 0 || pass.viewport->height == 0 ||
                              std::uint64_t{pass.viewport->x} + pass.viewport->width > width ||
                              std::uint64_t{pass.viewport->y} + pass.viewport->height > height)) {
            fail("render: the viewport must be a non-empty rectangle inside the target");
            return false;
        }
        return true;
    }

    static bool is_attachment(const PassDesc& pass, TextureId texture) {
        return (pass.depth && pass.depth->texture == texture) ||
               std::ranges::any_of(pass.colors, [texture](const ColorAttachment& color) {
                   return color.texture == texture || color.resolve == texture;
               });
    }

    bool check_draw(const PassDesc& pass, const Draw& draw, std::uint32_t width, std::uint32_t height,
                    std::uint32_t samples) {
        const PipelineInfo* pipeline = find(pipelines, draw.pipeline, "pipeline", "render");
        if (pipeline == nullptr) {
            return false;
        }
        bool targets_match = pipeline->color_formats.size() == pass.colors.size() && pipeline->samples == samples &&
                             pipeline->depth.has_value() == pass.depth.has_value();
        for (std::size_t i = 0; targets_match && i < pass.colors.size(); ++i) {
            targets_match = textures.find(pass.colors[i].texture)->format == pipeline->color_formats[i];
        }
        if (targets_match && pass.depth) {
            targets_match = textures.find(pass.depth->texture)->format == pipeline->depth->format;
        }
        if (pipeline->checked && backend->pipeline_status(draw.pipeline.index).state != PipelineState::Ready) {
            fail("render: a draw uses a checked pipeline that is not ready");
            return false;
        }
        if (!targets_match) {
            fail("render: the pipeline's color formats, depth format or sample count differ from the pass's targets");
            return false;
        }
        for (std::size_t i = 0; i < pipeline->layouts.size(); ++i) {
            const GroupInfo* group = find(groups, draw.groups[i].group, "bind group", "render");
            if (group == nullptr) {
                return false;
            }
            if (!(group->layout == pipeline->layouts[i])) {
                fail(std::format("render: bind group {} was made with another layout than the pipeline's", i));
                return false;
            }
            const BindGroupLayoutDesc* layout = layouts.find(group->layout);
            for (const BindGroupEntry& entry : group->entries) {
                if (entry.texture && is_attachment(pass, entry.texture)) {
                    fail("render: a texture is sampled by a draw of the pass that renders into it");
                    return false;
                }
                const auto dynamic = std::ranges::find_if(layout->bindings, [&](const BindingDesc& binding) {
                    return binding.binding == entry.binding && binding.dynamic_offset;
                });
                if (dynamic == layout->bindings.end()) {
                    continue;
                }
                const std::uint32_t offset = draw.groups[i].dynamic_offset;
                if (offset % uniform_offset_alignment != 0 ||
                    std::size_t{entry.buffer_offset} + offset + dynamic->size > buffers.find(entry.buffer)->size) {
                    fail(std::format("render: dynamic offset {} is not a multiple of {} inside the buffer", offset,
                                     uniform_offset_alignment));
                    return false;
                }
            }
        }
        for (std::size_t slot = 0; slot < pipeline->vertex_buffers.size(); ++slot) {
            const VertexSlot& vertex = draw.vertex_buffers[slot];
            const BufferInfo* buffer = find(buffers, vertex.buffer, "vertex buffer", "render");
            if (buffer == nullptr) {
                return false;
            }
            // Indexed draws read the vertices their indices name: those are not checked here.
            const VertexBufferLayout& layout = pipeline->vertex_buffers[slot];
            const std::uint64_t read = layout.per_instance ? draw.instance_count
                                       : draw.index_buffer ? 0
                                                           : std::uint64_t{draw.first} + draw.count;
            if (buffer->usage != BufferUsage::Vertex || vertex.offset % 4 != 0 ||
                std::uint64_t{vertex.offset} + read * layout.stride > buffer->size) {
                fail("render: a vertex slot needs a Vertex buffer, an offset multiple of 4 and room for the draw");
                return false;
            }
        }
        if (draw.index_buffer) {
            const BufferInfo* buffer = find(buffers, draw.index_buffer, "index buffer", "render");
            if (buffer == nullptr) {
                return false;
            }
            const std::size_t width_bytes = draw.index_format == IndexFormat::Uint16 ? 2 : 4;
            if (buffer->usage != BufferUsage::Index ||
                (std::size_t{draw.first} + draw.count) * width_bytes > buffer->size) {
                fail("render: the indices to draw are outside the index buffer");
                return false;
            }
        }
        if (draw.scissor && (std::uint64_t{draw.scissor->x} + draw.scissor->width > width ||
                             std::uint64_t{draw.scissor->y} + draw.scissor->height > height)) {
            fail("render: the scissor rectangle reaches outside the target");
            return false;
        }
        return true;
    }

    /// Destroys every bind group that uses a resource `uses` accepts.
    template <typename Uses>
    void invalidate_groups(const Uses& uses) {
        for (const BindGroupId id : groups.live_ids()) {
            const GroupInfo* group = groups.find(id);
            if (std::ranges::any_of(group->entries, uses)) {
                groups.destroy(id);
            }
        }
    }
};

GpuDevice::GpuDevice(std::unique_ptr<GpuBackend> backend)
    : backend_(std::move(backend)), state_(std::make_unique<State>()) {
    state_->backend = backend_.get();
}

GpuDevice::~GpuDevice() = default;

BackendKind GpuDevice::backend() const {
    return backend_->kind();
}

std::string GpuDevice::adapter_name() const {
    return backend_->adapter_name();
}

BufferId GpuDevice::create_buffer(BufferUsage usage, std::size_t size) {
    if (size == 0) {
        state_->fail("create_buffer: the size is 0");
        return {};
    }
    const std::size_t padded = round_up(size, 16);  // uniform buffers need 16, writes need 4
    const BufferId id = state_->buffers.insert({.usage = usage, .size = padded});
    backend_->create_buffer(id.index, usage, padded);
    return id;
}

BufferId GpuDevice::create_buffer(BufferUsage usage, std::span<const std::byte> data) {
    const BufferId id = create_buffer(usage, data.size());
    if (id) {
        write_buffer(id, data);
    }
    return id;
}

void GpuDevice::write_buffer(BufferId buffer, std::span<const std::byte> data, std::size_t offset) {
    const BufferInfo* info = state_->find(state_->buffers, buffer, "buffer", "write_buffer");
    if (info == nullptr || data.empty()) {
        return;
    }
    if (offset % 4 != 0 || offset + round_up(data.size(), 4) > info->size) {
        state_->fail(std::format("write_buffer: {} bytes at offset {} do not fit a buffer of {} (offset multiple of 4)",
                                 data.size(), offset, info->size));
        return;
    }
    backend_->write_buffer(buffer.index, data, offset);
}

TextureId GpuDevice::create_texture(const TextureDesc& desc) {
    const bool msaa = desc.samples == msaa_samples;
    if (desc.width == 0 || desc.height == 0 || (desc.samples != 1 && !msaa) || desc.mip_levels == 0 ||
        desc.mip_levels > mip_level_count(desc.width, desc.height) ||
        (msaa && (desc.sampled || !desc.render_target || desc.mip_levels != 1)) ||
        (!desc.sampled && !desc.render_target) || (is_depth_format(desc.format) && desc.mip_levels != 1)) {
        state_->fail(std::format(
            "create_texture: invalid description ({}x{}, {} mips, {} samples): a size above 0, samples 1 or {}, "
            "multisampled and depth textures without mips, multisampled ones only as attachments",
            desc.width, desc.height, desc.mip_levels, desc.samples, msaa_samples));
        return {};
    }
    if (desc.sampled && !desc.render_target && (desc.width > max_texture_size || desc.height > max_texture_size)) {
        state_->fail(std::format("create_texture: {}x{} is over the sampled texture limit of {} (WebGL2)", desc.width,
                                 desc.height, max_texture_size));
        return {};
    }
    const TextureId id = state_->textures.insert(desc);
    backend_->create_texture(id.index, desc);
    return id;
}

void GpuDevice::write_texture(TextureId texture, std::uint32_t level, std::span<const std::uint8_t> rgba) {
    const TextureDesc* desc = state_->find(state_->textures, texture, "texture", "write_texture");
    if (desc == nullptr) {
        return;
    }
    const std::uint32_t width = std::max(desc->width >> level, 1U);
    const std::uint32_t height = std::max(desc->height >> level, 1U);
    if (!desc->sampled || desc->samples != 1 || is_depth_format(desc->format) || level >= desc->mip_levels ||
        rgba.size() != std::size_t{width} * height * 4) {
        state_->fail(std::format("write_texture: level {} of a sampled color texture needs exactly {} bytes, got {}",
                                 level, std::size_t{width} * height * 4, rgba.size()));
        return;
    }
    backend_->write_texture(texture.index, level, width, height, rgba);
}

SamplerId GpuDevice::create_sampler(const SamplerDesc& desc) {
    if (desc.max_anisotropy == 0 ||
        (desc.max_anisotropy > 1 && (desc.filter != Filter::Linear || desc.mip_filter != Filter::Linear))) {
        state_->fail("create_sampler: anisotropy must be 1, or above 1 with linear filters");
        return {};
    }
    const SamplerId id = state_->samplers.insert(desc);
    backend_->create_sampler(id.index, desc);
    return id;
}

BindGroupLayoutId GpuDevice::create_bind_group_layout(const BindGroupLayoutDesc& desc) {
    if (!state_->check_layout(desc)) {
        return {};
    }
    const BindGroupLayoutId id = state_->layouts.insert(desc);
    backend_->create_layout(id.index, desc);
    return id;
}

BindGroupId GpuDevice::create_bind_group(BindGroupLayoutId layout, std::span<const BindGroupEntry> entries) {
    const BindGroupLayoutDesc* desc = state_->find(state_->layouts, layout, "bind group layout", "create_bind_group");
    if (desc == nullptr) {
        return {};
    }
    if (entries.size() != desc->bindings.size()) {
        state_->fail(std::format("create_bind_group: the layout has {} bindings, got {} entries", desc->bindings.size(),
                                 entries.size()));
        return {};
    }
    for (const BindingDesc& binding : desc->bindings) {
        const auto entry = std::ranges::find(entries, binding.binding, &BindGroupEntry::binding);
        if (entry == entries.end()) {
            state_->fail(std::format("create_bind_group: no entry for binding {}", binding.binding));
            return {};
        }
        if (!state_->check_entry(binding, *entry)) {
            return {};
        }
    }
    const BindGroupId id = state_->groups.insert({.layout = layout, .entries = {entries.begin(), entries.end()}});
    backend_->create_bind_group(id.index, layout.index, entries);
    return id;
}

PipelineId GpuDevice::create_pipeline(const PipelineDesc& desc) {
    if (!state_->check_pipeline(desc)) {
        return {};
    }
    const PipelineId id = state_->pipelines.insert({.vertex_buffers = desc.vertex_buffers,
                                                    .layouts = desc.layouts,
                                                    .color_formats = desc.color_formats,
                                                    .depth = desc.depth,
                                                    .samples = desc.samples});
    backend_->create_pipeline(id.index, desc);
    return id;
}

PipelineId GpuDevice::create_checked_pipeline(const PipelineDesc& desc) {
    if (!state_->check_pipeline(desc)) {
        return {};
    }
    const PipelineId id = state_->pipelines.insert({.vertex_buffers = desc.vertex_buffers,
                                                    .layouts = desc.layouts,
                                                    .color_formats = desc.color_formats,
                                                    .depth = desc.depth,
                                                    .samples = desc.samples,
                                                    .checked = true});
    backend_->create_checked_pipeline(id.index, desc);
    return id;
}

PipelineStatus GpuDevice::pipeline_status(PipelineId id) {
    const auto* pipeline = state_->pipelines.find(id);
    if (pipeline == nullptr) {
        return {.state = PipelineState::Failed, .message = "the pipeline was destroyed"};
    }
    return pipeline->checked ? backend_->pipeline_status(id.index) : PipelineStatus{};
}

void GpuDevice::destroy(BufferId id) {
    if (state_->find(state_->buffers, id, "buffer", "destroy") != nullptr) {
        state_->invalidate_groups([id](const BindGroupEntry& entry) { return entry.buffer == id; });
        state_->buffers.destroy(id);
    }
}

void GpuDevice::destroy(TextureId id) {
    if (state_->find(state_->textures, id, "texture", "destroy") != nullptr) {
        state_->invalidate_groups([id](const BindGroupEntry& entry) { return entry.texture == id; });
        state_->textures.destroy(id);
    }
}

void GpuDevice::destroy(SamplerId id) {
    if (state_->find(state_->samplers, id, "sampler", "destroy") != nullptr) {
        state_->invalidate_groups([id](const BindGroupEntry& entry) { return entry.sampler == id; });
        state_->samplers.destroy(id);
    }
}

void GpuDevice::destroy(BindGroupLayoutId id) {
    if (state_->find(state_->layouts, id, "bind group layout", "destroy") != nullptr) {
        for (const BindGroupId group : state_->groups.live_ids()) {
            if (state_->groups.find(group)->layout == id) {
                state_->groups.destroy(group);
            }
        }
        for (const PipelineId pipeline : state_->pipelines.live_ids()) {
            if (std::ranges::find(state_->pipelines.find(pipeline)->layouts, id) !=
                state_->pipelines.find(pipeline)->layouts.end()) {
                state_->pipelines.destroy(pipeline);
            }
        }
        state_->layouts.destroy(id);
    }
}

void GpuDevice::destroy(BindGroupId id) {
    // A group whose resource was destroyed is already gone: destroying it again is fine.
    if (state_->groups.find(id) != nullptr) {
        state_->groups.destroy(id);
    }
}

void GpuDevice::destroy(PipelineId id) {
    if (state_->find(state_->pipelines, id, "pipeline", "destroy") != nullptr) {
        state_->pipelines.destroy(id);
    }
}

void GpuDevice::render(const PassDesc& pass, std::span<const Draw> draws) {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t samples = 1;
    if (!state_->check_pass(pass, width, height, samples)) {
        return;
    }
    for (const Draw& draw : draws) {
        if (!state_->check_draw(pass, draw, width, height, samples)) {
            return;
        }
    }
    backend_->render(pass, draws);
}

void GpuDevice::present(TextureId color) {
    const TextureDesc* desc = state_->find(state_->textures, color, "texture", "present");
    if (desc == nullptr) {
        return;
    }
    if (desc->format != TextureFormat::Rgba8UnormSrgb || !desc->sampled || desc->samples != 1) {
        state_->fail("present: needs a sampled, single-sample Rgba8UnormSrgb texture");
        return;
    }
    if (backend_->has_surface()) {
        backend_->present(color.index);
    }
}

bool GpuDevice::has_surface() const {
    return backend_->has_surface();
}

void GpuDevice::resize_surface(std::uint32_t width, std::uint32_t height) {
    if (width > 0 && height > 0) {
        backend_->resize_surface(width, height);
    }
}

void GpuDevice::read_pixels(TextureId color, std::function<void(Pixels)> done) {
    const TextureDesc* desc = state_->find(state_->textures, color, "texture", "read_pixels");
    if (desc != nullptr && (is_depth_format(desc->format) || desc->samples != 1 || !desc->render_target)) {
        state_->fail("read_pixels: needs a single-sample color render target");
        desc = nullptr;
    }
    if (desc == nullptr) {
        done({});
        return;
    }
    backend_->read_pixels(color.index, std::move(done));
}

std::size_t GpuDevice::reads_in_flight() const {
    return backend_->reads_in_flight();
}

void GpuDevice::end_frame() {
    // Bind groups and pipelines go before what they refer to.
    state_->groups.release([this](std::uint32_t slot) { backend_->release_bind_group(slot); });
    state_->pipelines.release([this](std::uint32_t slot) { backend_->release_pipeline(slot); });
    state_->layouts.release([this](std::uint32_t slot) { backend_->release_layout(slot); });
    state_->samplers.release([this](std::uint32_t slot) { backend_->release_sampler(slot); });
    state_->textures.release([this](std::uint32_t slot) { backend_->release_texture(slot); });
    state_->buffers.release([this](std::uint32_t slot) { backend_->release_buffer(slot); });
    backend_->end_frame();
}

DeviceStats GpuDevice::stats() const {
    const State& s = *state_;
    return {.buffers = s.buffers.live_count(),
            .textures = s.textures.live_count(),
            .samplers = s.samplers.live_count(),
            .layouts = s.layouts.live_count(),
            .bind_groups = s.groups.live_count(),
            .pipelines = s.pipelines.live_count(),
            .pending_releases = s.buffers.pending_count() + s.textures.pending_count() + s.samplers.pending_count() +
                                s.layouts.pending_count() + s.groups.pending_count() + s.pipelines.pending_count()};
}

std::string GpuDevice::error() const {
    return state_->error.empty() ? backend_->error() : state_->error;
}

}  // namespace retreat::engine_gpu
