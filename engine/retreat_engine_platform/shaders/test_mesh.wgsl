// The frame renderer's test cube (task E3; replaced by the real renderer's materials in R1). One source for WebGPU
// and, through Tint, WebGL2 (uniform buffers only). Flat face colors with one directional light.
struct Frame {
    view_proj: mat4x4<f32>,
    model_matrix: mat4x4<f32>,
    light_direction: vec4<f32>,  // xyz: towards the light
}

@group(0) @binding(0) var<uniform> frame: Frame;

struct VertexInput {
    @location(0) position: vec3<f32>,
    @location(1) normal: vec3<f32>,
    @location(2) color: vec3<f32>,
}

struct VertexOutput {
    @builtin(position) clip: vec4<f32>,
    @location(0) normal: vec3<f32>,
    @location(1) color: vec3<f32>,
}

@vertex
fn vs_main(in: VertexInput) -> VertexOutput {
    var out: VertexOutput;
    out.clip = frame.view_proj * (frame.model_matrix * vec4<f32>(in.position, 1.0));
    out.normal = (frame.model_matrix * vec4<f32>(in.normal, 0.0)).xyz;
    out.color = in.color;
    return out;
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    let facing = max(dot(normalize(in.normal), normalize(frame.light_direction.xyz)), 0.0);
    let lit = in.color * (0.3 + 0.8 * facing);
    // The color target is not sRGB on either backend, so encode here (one stated place).
    return vec4<f32>(pow(lit, vec3<f32>(1.0 / 2.2)), 1.0);
}
