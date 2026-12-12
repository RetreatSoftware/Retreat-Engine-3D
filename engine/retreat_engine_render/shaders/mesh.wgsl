// A lit, textured mesh with one directional light and its shadow map. Colors are linear; the sRGB target encodes.
struct Frame {
    view_proj: mat4x4<f32>,
    light_view_proj: mat4x4<f32>,
    light_direction: vec4<f32>,  // xyz: towards the light
}
struct Object {
    model_matrix: mat4x4<f32>,
    color: vec4<f32>,  // linear RGB, alpha
}

@group(0) @binding(0) var<uniform> frame: Frame;
@group(0) @binding(1) var shadow_map: texture_depth_2d;
@group(0) @binding(2) var shadow_sampler: sampler_comparison;
@group(1) @binding(0) var<uniform> object: Object;
@group(2) @binding(0) var albedo: texture_2d<f32>;
@group(2) @binding(1) var albedo_sampler: sampler;

struct VertexInput {
    @location(0) position: vec3<f32>,
    @location(1) normal: vec3<f32>,
    @location(2) uv: vec2<f32>,
}
struct VertexOutput {
    @builtin(position) clip: vec4<f32>,
    @location(0) normal: vec3<f32>,
    @location(1) uv: vec2<f32>,
    @location(2) light_clip: vec4<f32>,
}

@vertex
fn vs_main(in: VertexInput) -> VertexOutput {
    var out: VertexOutput;
    let world = object.model_matrix * vec4<f32>(in.position, 1.0);
    out.clip = frame.view_proj * world;
    out.normal = (object.model_matrix * vec4<f32>(in.normal, 0.0)).xyz;
    out.uv = in.uv;
    out.light_clip = frame.light_view_proj * world;
    return out;
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    let ndc = in.light_clip.xyz / in.light_clip.w;
    let shadow_uv = ndc.xy * vec2<f32>(0.5, -0.5) + vec2<f32>(0.5, 0.5);
    let compared = textureSampleCompare(shadow_map, shadow_sampler, shadow_uv, ndc.z);
    // Outside the map everything is lit.
    let inside = all(shadow_uv >= vec2<f32>(0.0)) && all(shadow_uv <= vec2<f32>(1.0)) && ndc.z <= 1.0;
    let visible = select(1.0, compared, inside);
    let facing = max(dot(normalize(in.normal), normalize(frame.light_direction.xyz)), 0.0);
    let base = textureSample(albedo, albedo_sampler, in.uv) * object.color;
    return vec4<f32>(base.rgb * (0.25 + 0.85 * facing * visible), base.a);
}
