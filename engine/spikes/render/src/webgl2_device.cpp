// The WebGL2 backend (browser only): OpenGL ES 3.0 through Emscripten.
// Shaders are Tint's GLSL, which flips y and remaps depth the way Dawn's own GL backend expects:
// an offscreen target then has its top row first in memory (as WebGPU), front faces turn
// clockwise, and showing it on the canvas needs a flipped copy.
#include <GLES3/gl3.h>
#include <emscripten/html5.h>

#include <algorithm>
#include <utility>

#include "glsl_es300.hpp"
#include "retreat_spike_render/gpu_device.hpp"

namespace retreat_spike_render {
namespace {

constexpr GLenum UNMASKED_RENDERER = 0x9246;  // WEBGL_debug_renderer_info
constexpr GLuint MAX_ATTRIBUTES = 16;

struct Buffer {
    GLuint name = 0;
    GLenum target = GL_ARRAY_BUFFER;
};

struct Texture {
    GLuint name = 0;          // sampled textures and color targets
    GLuint renderbuffer = 0;  // depth targets
    TextureDesc desc;
};

struct Sampler {
    GLuint name = 0;
};

struct CombinedSampler {
    std::uint32_t texture_binding = 0;
    std::uint32_t sampler_binding = 0;
    GLuint unit = 0;
};

struct Pipeline {
    GLuint program = 0;
    std::vector<VertexBufferLayout> vertex_buffers;
    std::vector<CombinedSampler> samplers;
    bool depth = true;
};

GLint components(VertexFormat format) {
    switch (format) {
        case VertexFormat::Float32x2:
            return 2;
        case VertexFormat::Float32x3:
            return 3;
        case VertexFormat::Float32x4:
            return 4;
    }
    return 4;
}

class WebGl2Device final : public GpuDevice {
public:
    WebGl2Device(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context, std::uint32_t width, std::uint32_t height)
        : context_(context), width_(width), height_(height) {
        glGenVertexArrays(1, &vertex_array_);
        glBindVertexArray(vertex_array_);
        glGenFramebuffers(1, &framebuffer_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
    }
    WebGl2Device(const WebGl2Device&) = delete;
    WebGl2Device& operator=(const WebGl2Device&) = delete;
    WebGl2Device(WebGl2Device&&) = delete;
    WebGl2Device& operator=(WebGl2Device&&) = delete;

    ~WebGl2Device() override {
        // Destroying the context frees every GL object.
        emscripten_webgl_destroy_context(context_);
    }

    [[nodiscard]] BackendKind backend() const override {
        return BackendKind::WebGl2;
    }

    [[nodiscard]] std::string adapter_name() const override {
        const bool unmasked = emscripten_webgl_enable_extension(context_, "WEBGL_debug_renderer_info") != 0;
        const auto* name = glGetString(unmasked ? UNMASKED_RENDERER : GL_RENDERER);
        return name == nullptr ? "unknown WebGL2 renderer" : reinterpret_cast<const char*>(name);  // NOLINT
    }

    BufferId create_buffer(BufferUsage usage, std::span<const std::byte> data) override {
        Buffer buffer;
        buffer.target = usage == BufferUsage::Uniform ? GL_UNIFORM_BUFFER
                        : usage == BufferUsage::Index ? GL_ELEMENT_ARRAY_BUFFER
                                                      : GL_ARRAY_BUFFER;
        glGenBuffers(1, &buffer.name);
        glBindBuffer(buffer.target, buffer.name);
        glBufferData(buffer.target, static_cast<GLsizeiptr>(data.size()), data.data(), GL_DYNAMIC_DRAW);
        buffers_.push_back(buffer);
        return {static_cast<std::uint32_t>(buffers_.size())};
    }

    void write_buffer(BufferId id, std::span<const std::byte> data) override {
        const Buffer& buffer = buffers_[id.id - 1];
        glBindBuffer(buffer.target, buffer.name);
        glBufferSubData(buffer.target, 0, static_cast<GLsizeiptr>(data.size()), data.data());
    }

    TextureId create_texture(const TextureDesc& desc, std::span<const std::uint8_t> rgba) override {
        Texture texture;
        texture.desc = desc;
        const auto width = static_cast<GLsizei>(desc.width);
        const auto height = static_cast<GLsizei>(desc.height);
        if (desc.format == TextureFormat::Depth24Plus) {
            glGenRenderbuffers(1, &texture.renderbuffer);
            glBindRenderbuffer(GL_RENDERBUFFER, texture.renderbuffer);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
        } else {
            glGenTextures(1, &texture.name);
            glBindTexture(GL_TEXTURE_2D, texture.name);
            glTexStorage2D(GL_TEXTURE_2D, 1, desc.format == TextureFormat::Rgba8UnormSrgb ? GL_SRGB8_ALPHA8 : GL_RGBA8,
                           width, height);
            if (!rgba.empty()) {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
            }
        }
        textures_.push_back(texture);
        return {static_cast<std::uint32_t>(textures_.size())};
    }

    SamplerId create_sampler(const SamplerDesc& desc) override {
        Sampler sampler;
        glGenSamplers(1, &sampler.name);
        const GLint filter = desc.linear ? GL_LINEAR : GL_NEAREST;
        const GLint wrap = desc.repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE;
        glSamplerParameteri(sampler.name, GL_TEXTURE_MIN_FILTER, filter);
        glSamplerParameteri(sampler.name, GL_TEXTURE_MAG_FILTER, filter);
        glSamplerParameteri(sampler.name, GL_TEXTURE_WRAP_S, wrap);
        glSamplerParameteri(sampler.name, GL_TEXTURE_WRAP_T, wrap);
        samplers_.push_back(sampler);
        return {static_cast<std::uint32_t>(samplers_.size())};
    }

    PipelineId create_pipeline(const PipelineDesc& desc) override {
        Pipeline pipeline;
        pipeline.vertex_buffers = desc.vertex_buffers;
        pipeline.depth = desc.depth;
        const GlslEs300 vertex = to_glsl_es300(desc.shader.glsl_vertex);
        const GlslEs300 fragment = to_glsl_es300(desc.shader.glsl_fragment);
        const GLuint vertex_shader = compile(GL_VERTEX_SHADER, vertex.source);
        const GLuint fragment_shader = compile(GL_FRAGMENT_SHADER, fragment.source);
        pipeline.program = glCreateProgram();
        glAttachShader(pipeline.program, vertex_shader);
        glAttachShader(pipeline.program, fragment_shader);
        glLinkProgram(pipeline.program);
        glDeleteShader(vertex_shader);
        glDeleteShader(fragment_shader);
        GLint linked = GL_FALSE;
        glGetProgramiv(pipeline.program, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            char log[1024] = {};
            glGetProgramInfoLog(pipeline.program, sizeof log, nullptr, log);
            fail(std::string("shader link: ") + log);
        }
        glUseProgram(pipeline.program);
        // A WGSL binding is the GL uniform buffer binding point, for both stages.
        for (const GlslEs300* stage : {&vertex, &fragment}) {
            for (const UniformBlock& block : stage->uniform_blocks) {
                const GLuint index = glGetUniformBlockIndex(pipeline.program, block.name.c_str());
                if (index != GL_INVALID_INDEX) {
                    glUniformBlockBinding(pipeline.program, index, block.binding);
                }
            }
        }
        bind_samplers(desc, pipeline);
        pipelines_.push_back(std::move(pipeline));
        return {static_cast<std::uint32_t>(pipelines_.size())};
    }

    BindGroupId create_bind_group(PipelineId, std::span<const BindGroupEntry> entries) override {
        bind_groups_.emplace_back(entries.begin(), entries.end());
        return {static_cast<std::uint32_t>(bind_groups_.size())};
    }

    void render(const PassDesc& pass, std::span<const Draw> draws) override {
        const Texture& color = textures_[pass.color.id - 1];
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color.name, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                                  textures_[pass.depth.id - 1].renderbuffer);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            fail("the framebuffer is incomplete");
        }
        glViewport(0, 0, static_cast<GLsizei>(color.desc.width), static_cast<GLsizei>(color.desc.height));
        glClearColor(pass.clear_color[0], pass.clear_color[1], pass.clear_color[2], pass.clear_color[3]);
        glClearDepthf(1.0F);
        glDepthMask(GL_TRUE);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glFrontFace(GL_CW);  // counterclockwise in WebGPU terms; Tint's y flip reverses it
        glDepthFunc(GL_LESS);
        for (const Draw& draw : draws) {
            draw_one(draw);
        }
        const GLenum status = glGetError();
        if (status != GL_NO_ERROR) {
            fail("GL error " + std::to_string(status));
        }
    }

    void present(TextureId color) override {
        const Texture& source = textures_[color.id - 1];
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer_);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, source.name, 0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glBlitFramebuffer(0, 0, static_cast<GLint>(source.desc.width), static_cast<GLint>(source.desc.height), 0,
                          static_cast<GLint>(height_), static_cast<GLint>(width_), 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }

    void read_pixels(TextureId color, std::function<void(Pixels)> done) override {
        const Texture& source = textures_[color.id - 1];
        Pixels pixels;
        pixels.width = source.desc.width;
        pixels.height = source.desc.height;
        pixels.rgba.resize(std::size_t{pixels.width} * pixels.height * 4);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer_);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, source.name, 0);
        glReadPixels(0, 0, static_cast<GLsizei>(pixels.width), static_cast<GLsizei>(pixels.height), GL_RGBA,
                     GL_UNSIGNED_BYTE, pixels.rgba.data());
        done(std::move(pixels));
    }

    [[nodiscard]] std::string error() const override {
        return error_;
    }

private:
    void fail(const std::string& message) {
        if (error_.empty()) {
            error_ = message;
        }
    }

    GLuint compile(GLenum stage, const std::string& source) {
        const GLuint shader = glCreateShader(stage);
        const char* text = source.c_str();
        glShaderSource(shader, 1, &text, nullptr);
        glCompileShader(shader);
        GLint compiled = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (compiled != GL_TRUE) {
            char log[1024] = {};
            glGetShaderInfoLog(shader, sizeof log, nullptr, log);
            fail(std::string("shader compile: ") + log);
        }
        return shader;
    }

    // Tint merges a texture and a sampler into one GLSL uniform named `<stage>_<texture>_<sampler>`.
    static void bind_samplers(const PipelineDesc& desc, Pipeline& pipeline) {
        GLuint unit = 0;
        for (const BindingLayout& texture : desc.bindings) {
            if (texture.kind != BindingKind::Texture) {
                continue;
            }
            for (const BindingLayout& sampler : desc.bindings) {
                if (sampler.kind != BindingKind::Sampler) {
                    continue;
                }
                for (const char* stage : {"v_", "f_"}) {
                    const std::string name = stage + texture.name + "_" + sampler.name;
                    const GLint location = glGetUniformLocation(pipeline.program, name.c_str());
                    if (location >= 0) {
                        glUniform1i(location, static_cast<GLint>(unit));
                        pipeline.samplers.push_back({texture.binding, sampler.binding, unit});
                        ++unit;
                    }
                }
            }
        }
    }

    void draw_one(const Draw& draw) {
        const Pipeline& pipeline = pipelines_[draw.pipeline.id - 1];
        glUseProgram(pipeline.program);
        if (pipeline.depth) {
            glEnable(GL_DEPTH_TEST);
        } else {
            glDisable(GL_DEPTH_TEST);
        }
        const std::vector<BindGroupEntry>& group = bind_groups_[draw.bind_group.id - 1];
        const auto entry_of = [&group](std::uint32_t binding) {
            return std::find_if(group.begin(), group.end(),
                                [binding](const BindGroupEntry& entry) { return entry.binding == binding; });
        };
        for (const BindGroupEntry& entry : group) {
            if (entry.buffer.id != 0) {
                glBindBufferBase(GL_UNIFORM_BUFFER, entry.binding, buffers_[entry.buffer.id - 1].name);
            }
        }
        for (const CombinedSampler& combined : pipeline.samplers) {
            glActiveTexture(GL_TEXTURE0 + combined.unit);
            glBindTexture(GL_TEXTURE_2D, textures_[entry_of(combined.texture_binding)->texture.id - 1].name);
            glBindSampler(combined.unit, samplers_[entry_of(combined.sampler_binding)->sampler.id - 1].name);
        }
        for (GLuint location = 0; location < MAX_ATTRIBUTES; ++location) {
            glDisableVertexAttribArray(location);
        }
        for (std::size_t slot = 0; slot < pipeline.vertex_buffers.size(); ++slot) {
            const VertexBufferLayout& layout = pipeline.vertex_buffers[slot];
            glBindBuffer(GL_ARRAY_BUFFER, buffers_[draw.vertex_buffers[slot].id - 1].name);
            for (const VertexAttribute& attribute : layout.attributes) {
                glEnableVertexAttribArray(attribute.location);
                glVertexAttribPointer(attribute.location, components(attribute.format), GL_FLOAT, GL_FALSE,
                                      static_cast<GLsizei>(layout.stride),
                                      reinterpret_cast<const void*>(std::uintptr_t{attribute.offset}));  // NOLINT
                glVertexAttribDivisor(attribute.location, layout.per_instance ? 1 : 0);
            }
        }
        glDrawArraysInstanced(GL_TRIANGLES, 0, static_cast<GLsizei>(draw.vertex_count),
                              static_cast<GLsizei>(draw.instance_count));
    }

    EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context_;
    std::uint32_t width_;
    std::uint32_t height_;
    GLuint vertex_array_ = 0;
    GLuint framebuffer_ = 0;
    std::string error_;
    std::vector<Buffer> buffers_;
    std::vector<Texture> textures_;
    std::vector<Sampler> samplers_;
    std::vector<Pipeline> pipelines_;
    std::vector<std::vector<BindGroupEntry>> bind_groups_;
};

}  // namespace

void create_webgl2_device(const DeviceRequest& request, DeviceReady ready) {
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
    ready(std::make_unique<WebGl2Device>(context, request.surface.width, request.surface.height), "");
}

}  // namespace retreat_spike_render
