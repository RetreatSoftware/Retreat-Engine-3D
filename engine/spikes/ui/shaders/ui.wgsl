// RmlUi's triangles: positions are already transformed on the CPU (target pixels, w kept for
// perspective), colours are premultiplied. One source for WebGPU and, through Tint, WebGL2.
struct Frame {
    viewport: vec4<f32>,  // xy: target size in pixels
}

@group(0) @binding(0) var<uniform> frame: Frame;
@group(0) @binding(1) var base_texture: texture_2d<f32>;
@group(0) @binding(2) var base_sampler: sampler;

struct VertexInput {
    @location(0) position: vec4<f32>,
    @location(1) color: vec4<f32>,
    @location(2) uv: vec2<f32>,
}

struct VertexOutput {
    @builtin(position) clip: vec4<f32>,
    @location(0) color: vec4<f32>,
    @location(1) uv: vec2<f32>,
}

@vertex
fn vs_main(in: VertexInput) -> VertexOutput {
    var out: VertexOutput;
    let size = frame.viewport.xy;
    out.clip = vec4<f32>(in.position.x * 2.0 / size.x - in.position.w,
                         in.position.w - in.position.y * 2.0 / size.y, 0.0, in.position.w);
    out.color = in.color;
    out.uv = in.uv;
    return out;
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    return textureSample(base_texture, base_sampler, in.uv) * in.color;
}
