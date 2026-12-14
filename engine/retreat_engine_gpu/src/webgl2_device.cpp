// The WebGL2 backend (browser only): OpenGL ES 3.0 through Emscripten. The front (gpu_device.cpp) has validated
// every call; vectors are indexed by the handle's slot.
//
// Conventions: shaders are Tint's GLSL, which flips y and remaps depth the way Dawn's own GL backend does. So an
// offscreen target has its top row first in memory (as WebGPU: viewport, scissor, texture coordinates and
// read-back need no flip), front faces turn clockwise, and only the canvas is bottom-up (present.wgsl is told).
#include <GLES3/gl3.h>
#include <emscripten/html5.h>

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

#include "backend.hpp"
#include "gpu_shaders_generated.hpp"

namespace retreat::engine_gpu {
namespace {

constexpr GLenum UNMASKED_RENDERER = 0x9246;       // WEBGL_debug_renderer_info
constexpr GLenum TEXTURE_MAX_ANISOTROPY = 0x84FE;  // EXT_texture_filter_anisotropic
constexpr GLuint MAX_ATTRIBUTES = 16;

struct Buffer {
    GLuint name = 0;
    GLenum target = GL_ARRAY_BUFFER;
};

struct Texture {
    GLuint name = 0;          // single-sample textures
    GLuint renderbuffer = 0;  // multisampled attachments
    TextureDesc desc{};
};

struct Group {
    std::uint32_t layout = 0;
    std::vector<BindGroupEntry> entries{};
};

struct UniformPoint {
    std::uint32_t group = 0;
    std::uint32_t binding = 0;
    GLuint point = 0;
};

struct TextureUnit {
    std::uint32_t group = 0;
    std::uint32_t binding = 0;
    int sampler_group = -1;
    int sampler_binding = -1;
    GLuint unit = 0;
};

struct Pipeline {
    GLuint program = 0;
    std::vector<VertexBufferLayout> vertex_buffers{};
    std::vector<UniformPoint> uniforms{};
    std::vector<TextureUnit> textures{};
    std::optional<DepthState> depth{};
    BlendMode blend = BlendMode::Opaque;
    CullMode cull = CullMode::Back;
    /// A checked pipeline that did not compile; empty when it did.
    std::string failure{};
};

template <typename T>
T& at_slot(std::vector<T>& items, std::uint32_t slot) {
    if (slot >= items.size()) {
        items.resize(std::size_t{slot} + 1);
    }
    return items[slot];
}

GLint components(VertexFormat format) {
    switch (format) {
        case VertexFormat::Float32x2:
            return 2;
        case VertexFormat::Float32x3:
            return 3;
        case VertexFormat::Float32x4:
        case VertexFormat::Unorm8x4:
        case VertexFormat::Uint8x4:
            return 4;
    }
    return 4;
}

GLenum internal_format(TextureFormat format) {
    switch (format) {
        case TextureFormat::Rgba8Unorm:
            return GL_RGBA8;
        case TextureFormat::Rgba8UnormSrgb:
            return GL_SRGB8_ALPHA8;
        case TextureFormat::Depth24Plus:
            return GL_DEPTH_COMPONENT24;
        case TextureFormat::Depth32Float:
            return GL_DEPTH_COMPONENT32F;
    }
    return GL_RGBA8;
}

GLenum compare_of(CompareFunction compare) {
    switch (compare) {
        case CompareFunction::Always:
            return GL_ALWAYS;
        case CompareFunction::Less:
            return GL_LESS;
        case CompareFunction::LessEqual:
            return GL_LEQUAL;
        case CompareFunction::Greater:
            return GL_GREATER;
        case CompareFunction::GreaterEqual:
            return GL_GEQUAL;
    }
    return GL_ALWAYS;
}

GLint wrap_of(AddressMode address) {
    switch (address) {
        case AddressMode::ClampToEdge:
            return GL_CLAMP_TO_EDGE;
        case AddressMode::Repeat:
            return GL_REPEAT;
        case AddressMode::MirrorRepeat:
            return GL_MIRRORED_REPEAT;
    }
    return GL_CLAMP_TO_EDGE;
}

GLint min_filter_of(const SamplerDesc& desc) {
    const bool linear = desc.filter == Filter::Linear;
    const bool mip_linear = desc.mip_filter == Filter::Linear;
    if (linear) {
        return mip_linear ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST;
    }
    return mip_linear ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST;
}

class WebGl2Backend final : public GpuBackend {
public:
    WebGl2Backend(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context, const SurfaceTarget& surface)
        : context_(context), canvas_(surface.canvas_selector), width_(surface.width), height_(surface.height) {
        glGenVertexArrays(1, &vertex_array_);
        glBindVertexArray(vertex_array_);
        glGenFramebuffers(1, &framebuffer_);
        glGenFramebuffers(1, &resolve_framebuffer_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        anisotropic_ = emscripten_webgl_enable_extension(context_, "EXT_texture_filter_anisotropic") != 0;
        GLint alignment = 0;
        GLint samples = 0;
        glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &alignment);
        glGetIntegerv(GL_MAX_SAMPLES, &samples);
        if (alignment > static_cast<GLint>(uniform_offset_alignment) || samples < static_cast<GLint>(msaa_samples)) {
            fail("this WebGL2 renderer is below the engine's baseline (uniform offset alignment " +
                 std::to_string(alignment) + ", samples " + std::to_string(samples) + ")");
        }
        emscripten_set_webglcontextlost_callback(canvas_.c_str(), this, 0, &on_context_lost);
    }
    WebGl2Backend(const WebGl2Backend&) = delete;
    WebGl2Backend& operator=(const WebGl2Backend&) = delete;
    WebGl2Backend(WebGl2Backend&&) = delete;
    WebGl2Backend& operator=(WebGl2Backend&&) = delete;

    ~WebGl2Backend() override {
        emscripten_set_webglcontextlost_callback(canvas_.c_str(), nullptr, 0, nullptr);
        // Destroying the context frees every GL object.
        emscripten_webgl_destroy_context(context_);
    }

    [[nodiscard]] BackendKind kind() const override {
        return BackendKind::WebGl2;
    }

    [[nodiscard]] std::string adapter_name() const override {
        const bool unmasked = emscripten_webgl_enable_extension(context_, "WEBGL_debug_renderer_info") != 0;
        const auto* name = glGetString(unmasked ? UNMASKED_RENDERER : GL_RENDERER);
        return name == nullptr ? "unknown WebGL2 renderer" : reinterpret_cast<const char*>(name);  // NOLINT
    }

    void create_buffer(std::uint32_t slot, BufferUsage usage, std::size_t size) override {
        Buffer buffer;
        buffer.target = usage == BufferUsage::Uniform ? GL_UNIFORM_BUFFER
                        : usage == BufferUsage::Index ? GL_ELEMENT_ARRAY_BUFFER
                                                      : GL_ARRAY_BUFFER;
        glGenBuffers(1, &buffer.name);
        glBindBuffer(buffer.target, buffer.name);
        glBufferData(buffer.target, static_cast<GLsizeiptr>(size), nullptr, GL_DYNAMIC_DRAW);
        at_slot(buffers_, slot) = buffer;
    }

    void write_buffer(std::uint32_t slot, std::span<const std::byte> data, std::size_t offset) override {
        const Buffer& buffer = buffers_[slot];
        glBindBuffer(buffer.target, buffer.name);
        glBufferSubData(buffer.target, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(data.size()),
                        data.data());
    }

    void create_texture(std::uint32_t slot, const TextureDesc& desc) override {
        Texture texture;
        texture.desc = desc;
        const auto width = static_cast<GLsizei>(desc.width);
        const auto height = static_cast<GLsizei>(desc.height);
        if (desc.samples > 1) {
            glGenRenderbuffers(1, &texture.renderbuffer);
            glBindRenderbuffer(GL_RENDERBUFFER, texture.renderbuffer);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, static_cast<GLsizei>(desc.samples),
                                             internal_format(desc.format), width, height);
        } else {
            glGenTextures(1, &texture.name);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, texture.name);
            glTexStorage2D(GL_TEXTURE_2D, static_cast<GLsizei>(desc.mip_levels), internal_format(desc.format), width,
                           height);
            // Used when a shader reads it without a sampler; every other use brings its own sampler object.
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        }
        at_slot(textures_, slot) = texture;
    }

    void write_texture(std::uint32_t slot, std::uint32_t level, std::uint32_t width, std::uint32_t height,
                       std::span<const std::uint8_t> rgba) override {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, textures_[slot].name);
        glTexSubImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), 0, 0, static_cast<GLsizei>(width),
                        static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    }

    void create_sampler(std::uint32_t slot, const SamplerDesc& desc) override {
        GLuint sampler = 0;
        glGenSamplers(1, &sampler);
        glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, min_filter_of(desc));
        glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, desc.filter == Filter::Linear ? GL_LINEAR : GL_NEAREST);
        glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, wrap_of(desc.address));
        glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, wrap_of(desc.address_v.value_or(desc.address)));
        if (desc.compare) {
            glSamplerParameteri(sampler, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            glSamplerParameteri(sampler, GL_TEXTURE_COMPARE_FUNC, static_cast<GLint>(compare_of(*desc.compare)));
        }
        if (desc.max_anisotropy > 1 && anisotropic_) {
            glSamplerParameterf(sampler, TEXTURE_MAX_ANISOTROPY, static_cast<GLfloat>(desc.max_anisotropy));
        }
        at_slot(samplers_, slot) = sampler;
    }

    void create_layout(std::uint32_t slot, const BindGroupLayoutDesc& desc) override {
        at_slot(layouts_, slot) = desc;
    }

    void create_bind_group(std::uint32_t slot, std::uint32_t layout_slot,
                           std::span<const BindGroupEntry> entries) override {
        at_slot(groups_, slot) = {.layout = layout_slot, .entries = {entries.begin(), entries.end()}};
    }

    void create_pipeline(std::uint32_t slot, const PipelineDesc& desc) override {
        std::string problems;
        make_pipeline(slot, desc, problems);
        if (!problems.empty()) {
            fail(problems);
        }
    }

    void create_checked_pipeline(std::uint32_t slot, const PipelineDesc& desc) override {
        std::string problems;
        make_pipeline(slot, desc, problems);
        pipelines_[slot].failure = problems;
    }

    [[nodiscard]] PipelineStatus pipeline_status(std::uint32_t slot) override {
        const std::string& failure = pipelines_[slot].failure;
        if (failure.empty()) {
            return {};
        }
        return {.state = PipelineState::Failed, .message = failure};
    }

    void make_pipeline(std::uint32_t slot, const PipelineDesc& desc, std::string& problems) {
        Pipeline pipeline;
        pipeline.vertex_buffers = desc.vertex_buffers;
        pipeline.depth = desc.depth;
        pipeline.blend = desc.blend;
        pipeline.cull = desc.cull;
        pipeline.program = link(desc.shader, problems);
        if (!problems.empty()) {
            at_slot(pipelines_, slot) = std::move(pipeline);
            return;
        }
        glUseProgram(pipeline.program);
        for (const GlslUniform& uniform : desc.shader.glsl_uniforms) {
            const auto binding = std::ranges::find_if(desc.shader.bindings, [&](const ShaderBinding& candidate) {
                return candidate.group == uniform.group && candidate.binding == uniform.binding;
            });
            if (binding != desc.shader.bindings.end() && binding->type == BindingType::Uniform) {
                bind_block(desc.shader.name, uniform, pipeline);
            } else {
                bind_sampler(desc.shader.name, uniform, pipeline);
            }
        }
        at_slot(pipelines_, slot) = std::move(pipeline);
        check("create pipeline `" + desc.shader.name + "`");
    }

    void release_buffer(std::uint32_t slot) override {
        if (slot < buffers_.size() && buffers_[slot].name != 0) {
            glDeleteBuffers(1, &buffers_[slot].name);
            buffers_[slot] = {};
        }
    }
    void release_texture(std::uint32_t slot) override {
        if (slot < textures_.size()) {
            glDeleteTextures(1, &textures_[slot].name);
            glDeleteRenderbuffers(1, &textures_[slot].renderbuffer);
            textures_[slot] = {};
        }
    }
    void release_sampler(std::uint32_t slot) override {
        if (slot < samplers_.size() && samplers_[slot] != 0) {
            glDeleteSamplers(1, &samplers_[slot]);
            samplers_[slot] = 0;
        }
    }
    void release_layout(std::uint32_t slot) override {
        if (slot < layouts_.size()) {
            layouts_[slot] = {};
        }
    }
    void release_bind_group(std::uint32_t slot) override {
        if (slot < groups_.size()) {
            groups_[slot] = {};
        }
    }
    void release_pipeline(std::uint32_t slot) override {
        if (slot < pipelines_.size() && pipelines_[slot].program != 0) {
            glDeleteProgram(pipelines_[slot].program);
            pipelines_[slot] = {};
        }
    }

    void render(const PassDesc& pass, std::span<const Draw> draws) override {
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
        std::array<GLenum, max_color_attachments> buffers{GL_NONE, GL_NONE, GL_NONE, GL_NONE};
        for (std::uint32_t i = 0; i < max_color_attachments; ++i) {
            const bool used = i < pass.colors.size();
            attach(GL_COLOR_ATTACHMENT0 + i, used ? &textures_[pass.colors[i].texture.index] : nullptr);
            buffers[i] = used ? GL_COLOR_ATTACHMENT0 + i : GL_NONE;
        }
        attach(GL_DEPTH_ATTACHMENT, pass.depth ? &textures_[pass.depth->texture.index] : nullptr);
        glDrawBuffers(max_color_attachments, buffers.data());
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            fail("the framebuffer is incomplete");
            return;
        }
        const TextureDesc& target =
            textures_[pass.colors.empty() ? pass.depth->texture.index : pass.colors.front().texture.index].desc;
        const Rect viewport = pass.viewport.value_or(Rect{.width = target.width, .height = target.height});
        glViewport(static_cast<GLint>(viewport.x), static_cast<GLint>(viewport.y), static_cast<GLsizei>(viewport.width),
                   static_cast<GLsizei>(viewport.height));
        glDisable(GL_SCISSOR_TEST);
        glDepthMask(GL_TRUE);
        for (std::uint32_t i = 0; i < pass.colors.size(); ++i) {
            if (pass.colors[i].load == LoadOp::Clear) {
                glClearBufferfv(GL_COLOR, static_cast<GLint>(i), pass.colors[i].clear.data());
            }
        }
        if (pass.depth && pass.depth->load == LoadOp::Clear) {
            glClearBufferfv(GL_DEPTH, 0, &pass.depth->clear);
        }
        glCullFace(GL_BACK);
        glFrontFace(GL_CW);  // counterclockwise in WebGPU terms; Tint's y flip reverses it
        for (const Draw& draw : draws) {
            draw_one(draw);
        }
        glDisable(GL_SCISSOR_TEST);
        resolve(pass, target);
        check("render");
    }

    [[nodiscard]] bool has_surface() const override {
        return true;
    }

    void resize_surface(std::uint32_t width, std::uint32_t height) override {
        width_ = width;
        height_ = height;
        emscripten_set_canvas_element_size(canvas_.c_str(), static_cast<int>(width), static_cast<int>(height));
    }

    void present(std::uint32_t texture_slot) override {
        if (present_program_ == 0) {
            create_present();
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, static_cast<GLsizei>(width_), static_cast<GLsizei>(height_));
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        glUseProgram(present_program_);
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, present_flip_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, textures_[texture_slot].name);
        glBindSampler(0, present_sampler_);
        for (GLuint location = 0; location < MAX_ATTRIBUTES; ++location) {
            glDisableVertexAttribArray(location);
        }
        glDrawArrays(GL_TRIANGLES, 0, 3);
        check("present");
    }

    void read_pixels(std::uint32_t texture_slot, std::function<void(Pixels)> done) override {
        const Texture& source = textures_[texture_slot];
        Pixels pixels;
        pixels.width = source.desc.width;
        pixels.height = source.desc.height;
        pixels.rgba.resize(std::size_t{pixels.width} * pixels.height * 4);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, resolve_framebuffer_);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, source.name, 0);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glReadPixels(0, 0, static_cast<GLsizei>(pixels.width), static_cast<GLsizei>(pixels.height), GL_RGBA,
                     GL_UNSIGNED_BYTE, pixels.rgba.data());
        check("read pixels");
        done(std::move(pixels));
    }

    [[nodiscard]] std::string error() const override {
        return error_;
    }

private:
    static EM_BOOL on_context_lost(int /*type*/, const void* /*event*/, void* backend) {
        static_cast<WebGl2Backend*>(backend)->fail(
            "the WebGL2 context was lost (the GPU was reset or the tab was too heavy). The engine does not recover "
            "a lost device: reload the page");
        return EM_TRUE;
    }

    void fail(const std::string& message) {
        if (error_.empty()) {
            error_ = message;
        }
    }

    void check(const std::string& where) {
        const GLenum status = glGetError();
        if (status != GL_NO_ERROR) {
            fail("GL error " + std::to_string(status) + " in " + where);
        }
    }

    static GLuint compile(GLenum stage, const std::string& source, const std::string& name, std::string& problems) {
        const GLuint shader = glCreateShader(stage);
        const char* text = source.c_str();
        glShaderSource(shader, 1, &text, nullptr);
        glCompileShader(shader);
        GLint compiled = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (compiled != GL_TRUE) {
            std::array<char, 1024> log{};
            glGetShaderInfoLog(shader, log.size(), nullptr, log.data());
            problems += "shader `" + name + "` does not compile (lines are of its GLSL translation): " + log.data();
        }
        return shader;
    }

    static GLuint link(const ShaderSource& source, std::string& problems) {
        const GLuint vertex = compile(GL_VERTEX_SHADER, source.glsl_vertex, source.name, problems);
        const GLuint fragment = compile(GL_FRAGMENT_SHADER, source.glsl_fragment, source.name, problems);
        const GLuint program = glCreateProgram();
        glAttachShader(program, vertex);
        glAttachShader(program, fragment);
        glLinkProgram(program);
        glDeleteShader(vertex);
        glDeleteShader(fragment);
        GLint linked = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            std::array<char, 1024> log{};
            glGetProgramInfoLog(program, log.size(), nullptr, log.data());
            problems += "shader `" + source.name + "` does not link: " + log.data();
        }
        return program;
    }

    // Each (group, binding) gets one GL binding point of this program, shared by both stages' blocks.
    void bind_block(const std::string& shader, const GlslUniform& uniform, Pipeline& pipeline) {
        const GLuint index = glGetUniformBlockIndex(pipeline.program, uniform.name.c_str());
        if (index == GL_INVALID_INDEX) {
            return;  // optimized away by the driver
        }
        const auto same = std::ranges::find_if(pipeline.uniforms, [&](const UniformPoint& point) {
            return point.group == uniform.group && point.binding == uniform.binding;
        });
        GLuint point = 0;
        if (same != pipeline.uniforms.end()) {
            point = same->point;
        } else {
            point = static_cast<GLuint>(pipeline.uniforms.size());
            pipeline.uniforms.push_back({.group = uniform.group, .binding = uniform.binding, .point = point});
        }
        if (point >= 24) {
            fail("shader `" + shader + "` uses more than 24 uniform blocks (a WebGL2 limit)");
            return;
        }
        glUniformBlockBinding(pipeline.program, index, point);
    }

    void bind_sampler(const std::string& shader, const GlslUniform& uniform, Pipeline& pipeline) {
        const GLint location = glGetUniformLocation(pipeline.program, uniform.name.c_str());
        if (location < 0) {
            return;  // optimized away by the driver
        }
        const auto unit = static_cast<GLuint>(pipeline.textures.size());
        if (unit >= 16) {
            fail("shader `" + shader + "` uses more than 16 textures in one program (a WebGL2 limit)");
            return;
        }
        glUniform1i(location, static_cast<GLint>(unit));
        pipeline.textures.push_back({.group = uniform.group,
                                     .binding = uniform.binding,
                                     .sampler_group = uniform.sampler_group,
                                     .sampler_binding = uniform.sampler_binding,
                                     .unit = unit});
    }

    static void attach(GLenum point, const Texture* texture) {
        if (texture == nullptr) {
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, point, GL_RENDERBUFFER, 0);
        } else if (texture->renderbuffer != 0) {
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, point, GL_RENDERBUFFER, texture->renderbuffer);
        } else {
            glFramebufferTexture2D(GL_FRAMEBUFFER, point, GL_TEXTURE_2D, texture->name, 0);
        }
    }

    // Multisampled color attachments with a resolve target are resolved by a blit, one attachment at a time.
    void resolve(const PassDesc& pass, const TextureDesc& target) {
        for (std::uint32_t i = 0; i < pass.colors.size(); ++i) {
            if (!pass.colors[i].resolve) {
                continue;
            }
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolve_framebuffer_);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                   textures_[pass.colors[i].resolve.index].name, 0);
            const GLenum first = GL_COLOR_ATTACHMENT0;
            glDrawBuffers(1, &first);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer_);
            glReadBuffer(GL_COLOR_ATTACHMENT0 + i);
            const auto width = static_cast<GLint>(target.width);
            const auto height = static_cast<GLint>(target.height);
            glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
    }

    void draw_one(const Draw& draw) {
        const Pipeline& pipeline = pipelines_[draw.pipeline.index];
        glUseProgram(pipeline.program);
        set_state(pipeline, draw);
        bind_resources(pipeline, draw);
        for (GLuint location = 0; location < MAX_ATTRIBUTES; ++location) {
            glDisableVertexAttribArray(location);
        }
        for (std::size_t slot = 0; slot < pipeline.vertex_buffers.size(); ++slot) {
            const VertexBufferLayout& layout = pipeline.vertex_buffers[slot];
            const VertexSlot& source = draw.vertex_buffers[slot];
            glBindBuffer(GL_ARRAY_BUFFER, buffers_[source.buffer.index].name);
            for (const VertexAttribute& attribute : layout.attributes) {
                const auto* offset = reinterpret_cast<const void*>(  // NOLINT: GL takes offsets as pointers
                    std::uintptr_t{attribute.offset} + source.offset);
                const auto stride = static_cast<GLsizei>(layout.stride);
                glEnableVertexAttribArray(attribute.location);
                if (attribute.format == VertexFormat::Uint8x4) {
                    glVertexAttribIPointer(attribute.location, 4, GL_UNSIGNED_BYTE, stride, offset);
                } else {
                    const bool bytes = attribute.format == VertexFormat::Unorm8x4;
                    glVertexAttribPointer(attribute.location, components(attribute.format),
                                          bytes ? GL_UNSIGNED_BYTE : GL_FLOAT, bytes ? GL_TRUE : GL_FALSE, stride,
                                          offset);
                }
                glVertexAttribDivisor(attribute.location, layout.per_instance ? 1 : 0);
            }
        }
        const auto instances = static_cast<GLsizei>(draw.instance_count);
        if (draw.index_buffer) {
            const bool small = draw.index_format == IndexFormat::Uint16;
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers_[draw.index_buffer.index].name);
            const auto* offset = reinterpret_cast<const void*>(  // NOLINT: GL takes offsets as pointers
                std::uintptr_t{draw.first} * (small ? 2 : 4));
            glDrawElementsInstanced(GL_TRIANGLES, static_cast<GLsizei>(draw.count),
                                    small ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, offset, instances);
        } else {
            glDrawArraysInstanced(GL_TRIANGLES, static_cast<GLint>(draw.first), static_cast<GLsizei>(draw.count),
                                  instances);
        }
    }

    void set_state(const Pipeline& pipeline, const Draw& draw) {
        if (draw.scissor) {
            glEnable(GL_SCISSOR_TEST);
            glScissor(static_cast<GLint>(draw.scissor->x), static_cast<GLint>(draw.scissor->y),
                      static_cast<GLsizei>(draw.scissor->width), static_cast<GLsizei>(draw.scissor->height));
        } else {
            glDisable(GL_SCISSOR_TEST);
        }
        if (pipeline.depth) {
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(compare_of(pipeline.depth->compare));
            glDepthMask(pipeline.depth->write ? GL_TRUE : GL_FALSE);
        } else {
            glDisable(GL_DEPTH_TEST);
        }
        if (pipeline.depth && (pipeline.depth->bias != 0 || pipeline.depth->bias_slope != 0.0F)) {
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(pipeline.depth->bias_slope, static_cast<GLfloat>(pipeline.depth->bias));
        } else {
            glDisable(GL_POLYGON_OFFSET_FILL);
        }
        if (pipeline.cull == CullMode::None) {
            glDisable(GL_CULL_FACE);
        } else {
            glEnable(GL_CULL_FACE);
            glCullFace(pipeline.cull == CullMode::Back ? GL_BACK : GL_FRONT);
        }
        if (pipeline.blend == BlendMode::Opaque) {
            glDisable(GL_BLEND);
            return;
        }
        glEnable(GL_BLEND);
        const GLenum source = pipeline.blend == BlendMode::AlphaPremultiplied ? GL_ONE : GL_SRC_ALPHA;
        const GLenum destination = pipeline.blend == BlendMode::Additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA;
        glBlendFuncSeparate(source, destination, GL_ONE, destination);
    }

    void bind_resources(const Pipeline& pipeline, const Draw& draw) {
        const auto entry_of = [&](std::uint32_t group, std::uint32_t binding) -> const BindGroupEntry& {
            const Group& bound = groups_[draw.groups[group].group.index];
            return *std::ranges::find(bound.entries, binding, &BindGroupEntry::binding);
        };
        for (const UniformPoint& uniform : pipeline.uniforms) {
            const Group& bound = groups_[draw.groups[uniform.group].group.index];
            const BindGroupLayoutDesc& layout = layouts_[bound.layout];
            const BindingDesc& desc = *std::ranges::find(layout.bindings, uniform.binding, &BindingDesc::binding);
            const BindGroupEntry& entry = entry_of(uniform.group, uniform.binding);
            const std::uint32_t offset =
                entry.buffer_offset + (desc.dynamic_offset ? draw.groups[uniform.group].dynamic_offset : 0);
            glBindBufferRange(GL_UNIFORM_BUFFER, uniform.point, buffers_[entry.buffer.index].name,
                              static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(desc.size));
        }
        for (const TextureUnit& texture : pipeline.textures) {
            glActiveTexture(GL_TEXTURE0 + texture.unit);
            glBindTexture(GL_TEXTURE_2D, textures_[entry_of(texture.group, texture.binding).texture.index].name);
            GLuint sampler = 0;
            if (texture.sampler_group >= 0) {
                const BindGroupEntry& entry = entry_of(static_cast<std::uint32_t>(texture.sampler_group),
                                                       static_cast<std::uint32_t>(texture.sampler_binding));
                sampler = samplers_[entry.sampler.index];
            }
            glBindSampler(texture.unit, sampler);
        }
    }

    void create_present() {
        const ShaderSource source = present_shader();
        std::string problems;
        present_program_ = link(source, problems);
        if (!problems.empty()) {
            fail(problems);
        }
        glUseProgram(present_program_);
        for (const GlslUniform& uniform : source.glsl_uniforms) {
            const GLuint block = glGetUniformBlockIndex(present_program_, uniform.name.c_str());
            if (block != GL_INVALID_INDEX) {
                glUniformBlockBinding(present_program_, block, 0);
            } else {
                glUniform1i(glGetUniformLocation(present_program_, uniform.name.c_str()), 0);
            }
        }
        glGenBuffers(1, &present_flip_);
        glBindBuffer(GL_UNIFORM_BUFFER, present_flip_);
        const std::array<float, 4> flip{1.0F, 0.0F, 0.0F, 0.0F};  // the canvas is bottom-up
        glBufferData(GL_UNIFORM_BUFFER, sizeof(flip), flip.data(), GL_STATIC_DRAW);
        glGenSamplers(1, &present_sampler_);
        glSamplerParameteri(present_sampler_, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glSamplerParameteri(present_sampler_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glSamplerParameteri(present_sampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(present_sampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context_;
    std::string canvas_;
    std::uint32_t width_;
    std::uint32_t height_;
    bool anisotropic_ = false;
    GLuint vertex_array_ = 0;
    GLuint framebuffer_ = 0;
    GLuint resolve_framebuffer_ = 0;
    GLuint present_program_ = 0;
    GLuint present_flip_ = 0;
    GLuint present_sampler_ = 0;
    std::string error_;
    std::vector<Buffer> buffers_;
    std::vector<Texture> textures_;
    std::vector<GLuint> samplers_;
    std::vector<BindGroupLayoutDesc> layouts_;
    std::vector<Group> groups_;
    std::vector<Pipeline> pipelines_;
};

}  // namespace

void create_webgl2_device(const DeviceRequest& request, const DeviceReady& ready) {
    EmscriptenWebGLContextAttributes attributes;
    emscripten_webgl_init_context_attributes(&attributes);
    attributes.majorVersion = 2;
    attributes.alpha = false;
    attributes.depth = false;
    attributes.antialias = false;
    attributes.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
    const EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context =
        emscripten_webgl_create_context(request.surface.canvas_selector.c_str(), &attributes);
    if (context <= 0 || emscripten_webgl_make_context_current(context) != EMSCRIPTEN_RESULT_SUCCESS) {
        ready(nullptr, "no WebGL2 context");
        return;
    }
    ready(std::make_unique<GpuDevice>(std::make_unique<WebGl2Backend>(context, request.surface)), "");
}

}  // namespace retreat::engine_gpu
