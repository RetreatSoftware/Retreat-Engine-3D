// Many copies of one mesh in one draw: place and color per instance.
struct Frame {
    view_proj: mat4x4<f32>,
    light_view_proj: mat4x4<f32>,
    light_direction: vec4<f32>,
}

@group(0) @binding(0) var<uniform> frame: Frame;

struct VertexInput {
    @location(0) position: vec3<f32>,
    @location(1) normal: vec3<f32>,
    @location(3) offset_scale: vec4<f32>,
    @location(4) color: vec4<f32>,
}
struct VertexOutput {
    @builtin(position) clip: vec4<f32>,
    @location(0) normal: vec3<f32>,
    @location(1) color: vec4<f32>,
}

@vertex
fn vs_main(in: VertexInput) -> VertexOutput {
    var out: VertexOutput;
    out.clip = frame.view_proj * vec4<f32>(in.position * in.offset_scale.w + in.offset_scale.xyz, 1.0);
    out.normal = in.normal;
    out.color = in.color;
    return out;
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    let facing = max(dot(normalize(in.normal), normalize(frame.light_direction.xyz)), 0.0);
    return vec4<f32>(in.color.rgb * (0.25 + 0.85 * facing), 1.0);
}
