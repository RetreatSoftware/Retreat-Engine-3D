// Lit, textured, instanced material (renderer spike). One source for WebGPU and, through Tint, WebGL2.
// WebGL2 baseline: uniform buffers only.
struct Frame {
    view_proj: mat4x4<f32>,
    light_direction: vec4<f32>,  // xyz: towards the light
    time: vec4<f32>,             // x: seconds
}

@group(0) @binding(0) var<uniform> frame: Frame;
@group(0) @binding(1) var base_texture: texture_2d<f32>;
@group(0) @binding(2) var base_sampler: sampler;

struct VertexInput {
    @location(0) position: vec3<f32>,
    @location(1) normal: vec3<f32>,
    @location(2) uv: vec2<f32>,
    // The instance's model matrix, one column per attribute (uniform scale only).
    @location(3) model_0: vec4<f32>,
    @location(4) model_1: vec4<f32>,
    @location(5) model_2: vec4<f32>,
    @location(6) model_3: vec4<f32>,
}

struct VertexOutput {
    @builtin(position) clip: vec4<f32>,
    @location(0) normal: vec3<f32>,
    @location(1) uv: vec2<f32>,
}

@vertex
fn vs_main(in: VertexInput) -> VertexOutput {
    let model = mat4x4<f32>(in.model_0, in.model_1, in.model_2, in.model_3);
    var out: VertexOutput;
    out.clip = frame.view_proj * (model * vec4<f32>(in.position, 1.0));
    out.normal = (model * vec4<f32>(in.normal, 0.0)).xyz;
    out.uv = in.uv;
    return out;
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    let base = textureSample(base_texture, base_sampler, in.uv);
    let facing = max(dot(normalize(in.normal), normalize(frame.light_direction.xyz)), 0.0);
    let lit = base.rgb * (0.25 + 0.85 * facing);
    // The color target is not sRGB (both backends), so encode here.
    return vec4<f32>(pow(lit, vec3<f32>(1.0 / 2.2)), base.a);
}
