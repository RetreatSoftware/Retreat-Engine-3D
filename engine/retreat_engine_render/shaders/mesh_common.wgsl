// What the mesh shaders share: the frame and object uniforms, the vertex outputs and the tonemapper. Appended to
// scene_mesh.wgsl and to every material shader at build time (and when a material is reloaded).
struct Sun {
    to_sun: vec4<f32>,  // w: 1 when this sun is the shadowed one
    color: vec4<f32>,
    bias: vec4<f32>,    // depth bias, normal bias
}
struct Cascade {
    clip_from_world: mat4x4<f32>,
    bounds: vec4<f32>,  // far distance, texel size, atlas column, atlas row
}
struct Lamp {
    position: vec4<f32>,  // w: 1 / range^2
    color: vec4<f32>,     // w: radius
    shadow: vec4<f32>,    // slot (below 0: none), depth bias, normal bias, near plane
}
struct Frame {
    view_proj: mat4x4<f32>,
    view_z: vec4<f32>,  // world to view-space z
    eye: vec4<f32>,
    ambient: vec4<f32>,
    counts: vec4<f32>,  // suns, lamps, cascades, exposure
    atlas: vec4<f32>,   // sun atlas columns (rows alike), lamp atlas columns, rows
    time: vec4<f32>,    // x: seconds, wrapping at 3600
    fog_color: vec4<f32>,  // w: alpha, 0 when there is no fog
    look: vec4<f32>,       // fog start, fog end, exposure scale, post saturation
    suns: array<Sun, 4>,
    cascades: array<Cascade, 4>,
    lamps: array<Lamp, 64>,
}
struct Material {
    color: vec4<f32>,     // linear RGB, alpha
    emissive: vec4<f32>,  // linear RGB; w: 1 when unlit (base color only)
    params: vec4<f32>,    // metallic, roughness, alpha cutoff (below 0: no mask), blended (0 or 1)
}
@group(0) @binding(0) var<uniform> frame: Frame;
@group(0) @binding(4) var tonemap_lut: texture_2d<f32>;
@group(0) @binding(5) var tonemap_sampler: sampler;
@group(1) @binding(0) var<uniform> material: Material;
// Per instance (locations 4 to 11).
struct Instance {
    @location(4) model_0: vec4<f32>,
    @location(5) model_1: vec4<f32>,
    @location(6) model_2: vec4<f32>,
    @location(7) model_3: vec4<f32>,
    @location(8) normal_0: vec4<f32>,
    @location(9) normal_1: vec4<f32>,
    @location(10) normal_2: vec4<f32>,
    @location(11) flags: vec4<f32>,  // x: receives shadows, y: the transform mirrors
}
struct VertexOutput {
    @builtin(position) clip: vec4<f32>,
    @location(0) world: vec3<f32>,
    @location(1) normal: vec3<f32>,
    @location(2) uv: vec2<f32>,
    @location(3) color: vec4<f32>,
    @location(4) flags: vec2<f32>,
}

// `vs_main` is in the vertex part (static_vertex.wgsl or skinned_vertex.wgsl).
fn vertex_output(position: vec3<f32>, normal: vec3<f32>, uv: vec2<f32>, color: vec4<f32>,
                 instance: Instance) -> VertexOutput {
    var out: VertexOutput;
    let model = mat4x4<f32>(instance.model_0, instance.model_1, instance.model_2, instance.model_3);
    let world = model * vec4<f32>(position, 1.0);
    out.clip = frame.view_proj * world;
    out.world = world.xyz;
    out.normal = mat3x3<f32>(instance.normal_0.xyz, instance.normal_1.xyz, instance.normal_2.xyz) * normal;
    out.flags = instance.flags.xy;
    out.uv = uv;
    out.color = color;
    return out;
}

fn lut_slice(uv: vec2<f32>, slice: f32) -> vec3<f32> {
    let row = floor((slice + 0.5) / 8.0);
    let at = (vec2<f32>(slice - row * 8.0, row) + uv) / vec2<f32>(8.0, 6.0);
    return textureSampleLevel(tonemap_lut, tonemap_sampler, at, 0.0).rgb;
}

fn tony_mc_mapface(color: vec3<f32>) -> vec3<f32> {
    let uvw = clamp(color / (color + 1.0) * (47.0 / 48.0) + 0.5 / 48.0, vec3<f32>(0.0), vec3<f32>(1.0));
    let z = clamp(uvw.z * 48.0 - 0.5, 0.0, 47.0);
    let low = floor(z);
    return mix(lut_slice(uvw.xy, low), lut_slice(uvw.xy, min(low + 1.0, 47.0)), z - low);
}

// Bevy's linear distance fog, its exposure before tone mapping and its saturation after it. Each is skipped when the
// camera does not ask, so the picture is then exactly the one without them.
fn graded(light: vec3<f32>, world: vec3<f32>) -> vec3<f32> {
    var color = light;
    if (frame.fog_color.w > 0.0) {
        let distance = length(world - frame.eye.xyz);
        let amount = frame.fog_color.w
            * (1.0 - clamp((frame.look.y - distance) / (frame.look.y - frame.look.x), 0.0, 1.0));
        color = mix(color, frame.fog_color.rgb, amount);
    }
    if (frame.look.z != 1.0) {
        color *= frame.look.z;
    }
    var mapped = tony_mc_mapface(color);
    if (frame.look.w != 1.0) {
        let grey = vec3<f32>(dot(mapped, vec3<f32>(0.2126, 0.7152, 0.0722)));
        mapped = mix(grey, mapped, frame.look.w);
    }
    return mapped;
}

fn dithered(color: vec3<f32>, pixel: vec2<f32>) -> vec3<f32> {
    let noise = fract(vec3<f32>(dot(vec2<f32>(171.0, 231.0), pixel)) / vec3<f32>(103.0, 71.0, 97.0));
    // Sign-preserving (Bevy's powsafe): saturation above 1 can leave a channel below zero.
    let encoded = sign(color) * pow(abs(color), vec3<f32>(1.0 / 2.2)) + (noise - 0.5) / 255.0;
    return pow(max(encoded, vec3<f32>(0.0)), vec3<f32>(2.2));
}
