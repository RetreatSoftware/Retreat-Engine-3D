// Asset meshes: a small PBR subset (GGX specular, Lambert diffuse) under one sun and a flat ambient light. Colors are
// linear; the sRGB target encodes. The sun is scaled so that a white surface facing it comes out white, which folds
// the usual 1/pi into the light.
struct Frame {
    view_proj: mat4x4<f32>,
    eye: vec4<f32>,
    to_sun: vec4<f32>,
    sun: vec4<f32>,
    ambient: vec4<f32>,
}
struct Object {
    model_matrix: mat4x4<f32>,
    normal_matrix: mat4x4<f32>,
    color: vec4<f32>,     // linear RGB, alpha
    emissive: vec4<f32>,  // linear RGB; w: 1 when the transform mirrors
    params: vec4<f32>,    // metallic, roughness, alpha cutoff (below 0: no mask), blended (0 or 1)
}

@group(0) @binding(0) var<uniform> frame: Frame;
@group(1) @binding(0) var<uniform> object: Object;
@group(2) @binding(0) var base_texture: texture_2d<f32>;
@group(2) @binding(1) var base_sampler: sampler;
@group(2) @binding(2) var emissive_texture: texture_2d<f32>;
@group(2) @binding(3) var emissive_sampler: sampler;

struct VertexInput {
    @location(0) position: vec3<f32>,
    @location(1) normal: vec3<f32>,
    @location(2) uv: vec2<f32>,
    @location(3) color: vec4<f32>,
}
struct VertexOutput {
    @builtin(position) clip: vec4<f32>,
    @location(0) world: vec3<f32>,
    @location(1) normal: vec3<f32>,
    @location(2) uv: vec2<f32>,
    @location(3) color: vec4<f32>,
}

@vertex
fn vs_main(in: VertexInput) -> VertexOutput {
    var out: VertexOutput;
    let world = object.model_matrix * vec4<f32>(in.position, 1.0);
    out.clip = frame.view_proj * world;
    out.world = world.xyz;
    out.normal = (object.normal_matrix * vec4<f32>(in.normal, 0.0)).xyz;
    out.uv = in.uv;
    out.color = in.color;
    return out;
}

@fragment
fn fs_main(in: VertexOutput, @builtin(front_facing) front: bool) -> @location(0) vec4<f32> {
    let base = textureSample(base_texture, base_sampler, in.uv) * object.color * in.color;
    let glow = textureSample(emissive_texture, emissive_sampler, in.uv).rgb * object.emissive.rgb;
    if (base.a < object.params.z) {
        discard;
    }
    let view = normalize(frame.eye.xyz - in.world);
    var normal = normalize(in.normal);
    // The back of a double-sided surface is lit from its own side. A mirrored mesh has its winding reversed, so
    // there the side that faces "front" is the back.
    if (front == (object.emissive.w > 0.5)) {
        normal = -normal;
    }
    let sun = normalize(frame.to_sun.xyz);
    let half_way = normalize(view + sun);
    let n_l = max(dot(normal, sun), 0.0);
    let n_v = max(dot(normal, view), 0.0001);
    let n_h = max(dot(normal, half_way), 0.0);
    let v_h = max(dot(view, half_way), 0.0);
    let metallic = clamp(object.params.x, 0.0, 1.0);
    let roughness = clamp(object.params.y, 0.089, 1.0);
    let a2 = roughness * roughness * roughness * roughness;
    let spread = n_h * n_h * (a2 - 1.0) + 1.0;
    let distribution = a2 / (spread * spread);  // GGX, times pi
    let k = (roughness + 1.0) * (roughness + 1.0) / 8.0;
    let visibility = 0.25 / ((n_l * (1.0 - k) + k) * (n_v * (1.0 - k) + k));
    let f0 = mix(vec3<f32>(0.04), base.rgb, metallic);
    let fresnel = f0 + (vec3<f32>(1.0) - f0) * pow(1.0 - v_h, 5.0);
    let diffuse = base.rgb * (1.0 - metallic);
    let direct = (diffuse * (vec3<f32>(1.0) - fresnel) + fresnel * (distribution * visibility)) * frame.sun.rgb * n_l;
    // Metals keep their color in the ambient light: there is no environment map to reflect.
    let color = direct + mix(diffuse, f0, metallic) * frame.ambient.rgb + glow;
    var alpha = 1.0;
    if (object.params.w > 0.5) {
        alpha = base.a;
    }
    return vec4<f32>(color, alpha);
}
