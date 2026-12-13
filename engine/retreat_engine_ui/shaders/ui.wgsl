// The UI's triangles: positions are already transformed on the CPU (target pixels, w kept), colors arrive as the
// premultiplied sRGB bytes RmlUi made and are turned into premultiplied linear light here, because the UI blends in
// linear light into an sRGB target, as the Rust build does. Textures already hold that form (src/pixels.hpp).
struct Frame {
    viewport: vec4<f32>,  // xy: target size in pixels
}

@group(0) @binding(0) var<uniform> frame: Frame;
@group(1) @binding(0) var base_texture: texture_2d<f32>;
@group(1) @binding(1) var base_sampler: sampler;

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

fn linear_of(c: vec3<f32>) -> vec3<f32> {
    let low = c / 12.92;
    let high = pow((c + vec3<f32>(0.055)) / 1.055, vec3<f32>(2.4));
    return select(high, low, c <= vec3<f32>(0.04045));
}

@vertex
fn vs_main(in: VertexInput) -> VertexOutput {
    var out: VertexOutput;
    let size = frame.viewport.xy;
    out.clip = vec4<f32>(in.position.x * 2.0 / size.x - in.position.w,
                         in.position.w - in.position.y * 2.0 / size.y, 0.0, in.position.w);
    var straight = vec3<f32>(0.0);
    if (in.color.a > 0.0) {
        straight = min(in.color.rgb / in.color.a, vec3<f32>(1.0));
    }
    out.color = vec4<f32>(linear_of(straight) * in.color.a, in.color.a);
    out.uv = in.uv;
    return out;
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    return textureSample(base_texture, base_sampler, in.uv) * in.color;
}
