// Asset meshes, lit and tonemapped as the Rust build (Bevy 0.20's standard material): Burley diffuse, GGX specular
// with multiscattering, suns, point lights, flat ambient, shadows from the two atlases, TonyMcMapface and deband
// dither. Colors are linear; the sRGB target encodes.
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
    suns: array<Sun, 4>,
    cascades: array<Cascade, 4>,
    lamps: array<Lamp, 64>,
}
struct Material {
    color: vec4<f32>,     // linear RGB, alpha
    emissive: vec4<f32>,  // linear RGB
    params: vec4<f32>,    // metallic, roughness, alpha cutoff (below 0: no mask), blended (0 or 1)
}
@group(0) @binding(0) var<uniform> frame: Frame;
@group(0) @binding(1) var sun_atlas: texture_depth_2d;
@group(0) @binding(2) var lamp_atlas: texture_depth_2d;
@group(0) @binding(3) var shadow_sampler: sampler_comparison;
@group(0) @binding(4) var tonemap_lut: texture_2d<f32>;
@group(0) @binding(5) var tonemap_sampler: sampler;
@group(1) @binding(0) var<uniform> material: Material;
@group(2) @binding(0) var base_texture: texture_2d<f32>;
@group(2) @binding(1) var base_sampler: sampler;
@group(2) @binding(2) var emissive_texture: texture_2d<f32>;
@group(2) @binding(3) var emissive_sampler: sampler;

const PI = 3.14159265;
const SQRT_2 = 1.41421356;
const SUN_TILE = 2048.0;
const LAMP_TILE = 1024.0;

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

// `vs_main` is in the vertex part appended to this file (static_vertex.wgsl or skinned_vertex.wgsl).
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

// ---- shadows ----

fn sun_tap(cascade: u32, tile_uv: vec2<f32>, depth: f32) -> f32 {
    let inside = clamp(tile_uv, vec2<f32>(0.5 / SUN_TILE), vec2<f32>(1.0 - 0.5 / SUN_TILE));
    let uv = (inside + frame.cascades[cascade].bounds.zw) / frame.atlas.x;
    return textureSampleCompareLevel(sun_atlas, shadow_sampler, uv, depth);
}

// Castano's 13 texel filter (Bevy's Gaussian for directional lights).
fn sun_cascade(cascade: u32, sun: u32, world: vec3<f32>, normal: vec3<f32>) -> f32 {
    let bias = frame.suns[sun].bias;
    let offset = world + normal * (bias.y * SQRT_2 * frame.cascades[cascade].bounds.y)
        + frame.suns[sun].to_sun.xyz * bias.x;
    let clip = frame.cascades[cascade].clip_from_world * vec4<f32>(offset, 1.0);
    if (abs(clip.x) > 1.0 || abs(clip.y) > 1.0 || clip.z < 0.0 || clip.z > 1.0) {
        return 1.0;
    }
    let texel = (clip.xy * vec2<f32>(0.5, -0.5) + 0.5) * SUN_TILE;
    var base = floor(texel + 0.5);
    let st = texel + 0.5 - base;
    base -= 0.5;
    let w0 = 4.0 - 3.0 * st;
    let w1 = vec2<f32>(7.0);
    let w2 = 1.0 + 3.0 * st;
    let o0 = (3.0 - 2.0 * st) / w0 - 2.0;
    let o1 = (3.0 + st) / w1;
    let o2 = st / w2 + 2.0;
    var sum = w0.x * w0.y * sun_tap(cascade, (base + vec2<f32>(o0.x, o0.y)) / SUN_TILE, clip.z);
    sum += w1.x * w0.y * sun_tap(cascade, (base + vec2<f32>(o1.x, o0.y)) / SUN_TILE, clip.z);
    sum += w2.x * w0.y * sun_tap(cascade, (base + vec2<f32>(o2.x, o0.y)) / SUN_TILE, clip.z);
    sum += w0.x * w1.y * sun_tap(cascade, (base + vec2<f32>(o0.x, o1.y)) / SUN_TILE, clip.z);
    sum += w1.x * w1.y * sun_tap(cascade, (base + vec2<f32>(o1.x, o1.y)) / SUN_TILE, clip.z);
    sum += w2.x * w1.y * sun_tap(cascade, (base + vec2<f32>(o2.x, o1.y)) / SUN_TILE, clip.z);
    sum += w0.x * w2.y * sun_tap(cascade, (base + vec2<f32>(o0.x, o2.y)) / SUN_TILE, clip.z);
    sum += w1.x * w2.y * sun_tap(cascade, (base + vec2<f32>(o1.x, o2.y)) / SUN_TILE, clip.z);
    sum += w2.x * w2.y * sun_tap(cascade, (base + vec2<f32>(o2.x, o2.y)) / SUN_TILE, clip.z);
    return sum / 144.0;
}

fn sun_shadow(sun: u32, world: vec3<f32>, normal: vec3<f32>) -> f32 {
    let distance = -dot(frame.view_z, vec4<f32>(world, 1.0));
    let count = u32(frame.counts.z);
    for (var i = 0u; i < count; i++) {
        let far = frame.cascades[i].bounds.x;
        if (distance < far) {
            var shadow = sun_cascade(i, sun, world, normal);
            let blend_from = 0.8 * far;
            if (i + 1u < count && distance >= blend_from) {
                let next = sun_cascade(i + 1u, sun, world, normal);
                shadow = mix(shadow, next, (distance - blend_from) / (far - blend_from));
            }
            return shadow;
        }
    }
    return 1.0;
}

// The face of a lamp's shadow a direction falls in, and the texture coordinates inside it: +X -X +Y -Y +Z -Z.
fn lamp_tap(slot: f32, direction: vec3<f32>, depth: f32) -> f32 {
    let size = abs(direction);
    var face: f32;
    var forward: f32;
    var across: vec2<f32>;  // along the face's right and up
    if (size.x >= size.y && size.x >= size.z) {
        forward = size.x;
        if (direction.x >= 0.0) {
            face = 0.0;
            across = vec2<f32>(direction.z, direction.y);
        } else {
            face = 1.0;
            across = vec2<f32>(-direction.z, direction.y);
        }
    } else if (size.y >= size.z) {
        forward = size.y;
        if (direction.y >= 0.0) {
            face = 2.0;
            across = vec2<f32>(direction.x, direction.z);
        } else {
            face = 3.0;
            across = vec2<f32>(direction.x, -direction.z);
        }
    } else {
        forward = size.z;
        if (direction.z >= 0.0) {
            face = 4.0;
            across = vec2<f32>(-direction.x, direction.y);
        } else {
            face = 5.0;
            across = vec2<f32>(direction.x, direction.y);
        }
    }
    let tile_uv = clamp(across / forward * vec2<f32>(0.5, -0.5) + 0.5, vec2<f32>(0.5 / LAMP_TILE),
                        vec2<f32>(1.0 - 0.5 / LAMP_TILE));
    let tile = slot * 6.0 + face;
    let row = floor((tile + 0.5) / frame.atlas.y);
    let uv = (vec2<f32>(tile - row * frame.atlas.y, row) + tile_uv) / frame.atlas.yz;
    return textureSampleCompareLevel(lamp_atlas, shadow_sampler, uv, depth);
}

// Bevy's 8 tap Gaussian over a small disc facing the light.
fn lamp_shadow(lamp: u32, world: vec3<f32>, normal: vec3<f32>) -> f32 {
    let light = frame.lamps[lamp].position.xyz;
    let settings = frame.lamps[lamp].shadow;
    let away = world - light;
    let major = max(max(abs(away.x), abs(away.y)), abs(away.z));
    let biased = world + normal * (settings.z * 2.0 / LAMP_TILE * SQRT_2 * major) - normalize(away) * settings.y;
    let direction = biased - light;
    let size = abs(direction);
    let depth = settings.w / max(max(size.x, size.y), size.z);
    let along = normalize(direction);
    var helper = vec3<f32>(0.0, 1.0, 0.0);
    if (abs(along.y) > 0.999) {
        helper = vec3<f32>(0.0, 0.0, 1.0);
    }
    let right = normalize(cross(helper, along));
    let above = cross(along, right);
    let scale = 0.003 * length(direction);
    let x = right * scale;
    let y = above * scale;
    var sum = 0.157112 * lamp_tap(settings.x, direction + x * 0.125 - y * 0.375, depth);
    sum += 0.157112 * lamp_tap(settings.x, direction - x * 0.125 + y * 0.375, depth);
    sum += 0.138651 * lamp_tap(settings.x, direction + x * 0.625 + y * 0.125, depth);
    sum += 0.130251 * lamp_tap(settings.x, direction - x * 0.375 - y * 0.625, depth);
    sum += 0.114946 * lamp_tap(settings.x, direction - x * 0.625 + y * 0.625, depth);
    sum += 0.114946 * lamp_tap(settings.x, direction - x * 0.875 - y * 0.125, depth);
    sum += 0.107982 * lamp_tap(settings.x, direction + x * 0.375 + y * 0.875, depth);
    sum += 0.079001 * lamp_tap(settings.x, direction + x * 0.875 - y * 0.875, depth);
    return sum;
}

// ---- lighting ----

struct Surface {
    normal: vec3<f32>,
    view: vec3<f32>,
    n_v: f32,
    diffuse: vec3<f32>,
    f0: vec3<f32>,
    roughness: f32,
    f_ab: vec2<f32>,
}

fn f_schlick(f0: vec3<f32>, f90: f32, v_h: f32) -> vec3<f32> {
    return f0 + (vec3<f32>(f90) - f0) * pow(1.0 - v_h, 5.0);
}

// Burley diffuse, with its 1 / pi.
fn burley(roughness: f32, n_v: f32, n_l: f32, l_h: f32) -> f32 {
    let f90 = 0.5 + 2.0 * roughness * l_h * l_h;
    let light = 1.0 + (f90 - 1.0) * pow(1.0 - n_l, 5.0);
    let view = 1.0 + (f90 - 1.0) * pow(1.0 - n_v, 5.0);
    return light * view / PI;
}

fn specular(surface: Surface, light: vec3<f32>, roughness: f32) -> vec3<f32> {
    let half_way = normalize(surface.view + light);
    let n_l = clamp(dot(surface.normal, light), 0.0, 1.0);
    let n_h = clamp(dot(surface.normal, half_way), 0.0, 1.0);
    let l_h = clamp(dot(light, half_way), 0.0, 1.0);
    let n_v = surface.n_v;
    let scaled = n_h * roughness;
    let k = roughness / (1.0 - n_h * n_h + scaled * scaled);
    let distribution = k * k / PI;
    let a2 = roughness * roughness;
    let lambda_v = n_l * sqrt((n_v - a2 * n_v) * n_v + a2);
    let lambda_l = n_v * sqrt((n_l - a2 * n_l) * n_l + a2);
    let visibility = 0.5 / (lambda_v + lambda_l);
    let f90 = clamp(dot(surface.f0, vec3<f32>(50.0 * 0.33)), 0.0, 1.0);
    let lobe = distribution * visibility * f_schlick(surface.f0, f90, l_h);
    return lobe * (1.0 + surface.f0 * (1.0 / (surface.f_ab.x + surface.f_ab.y) - 1.0));
}

fn diffuse_of(surface: Surface, light: vec3<f32>) -> vec3<f32> {
    let half_way = normalize(surface.view + light);
    let n_l = clamp(dot(surface.normal, light), 0.0, 1.0);
    let l_h = clamp(dot(light, half_way), 0.0, 1.0);
    return surface.diffuse * burley(surface.roughness, surface.n_v, n_l, l_h);
}

// A point light: its sphere's representative point gives the specular highlight.
fn lamp_light(surface: Surface, lamp: u32, world: vec3<f32>) -> vec3<f32> {
    let position = frame.lamps[lamp].position;
    let color = frame.lamps[lamp].color;
    let to_light = position.xyz - world;
    let d2 = dot(to_light, to_light);
    let factor = d2 * position.w;
    let window = clamp(1.0 - factor * factor, 0.0, 1.0);
    let attenuation = window * window / max(d2, 0.0001);
    let light = to_light / sqrt(d2);
    let radius = color.w;
    let n_l = clamp(dot(surface.normal, light), 0.0, 1.0);
    let a = surface.roughness;
    let reflected = reflect(-surface.view, surface.normal);
    let along = max(0.0001, dot(to_light, reflected));
    let center_to_ray = along * reflected - to_light;
    let closest = to_light + center_to_ray
        * clamp(radius * inverseSqrt(max(dot(center_to_ray, center_to_ray), 1.0e-8)), 0.0, 1.0);
    let widened = clamp(a + radius / (2.0 * sqrt(d2)), 0.0, 1.0);
    let normalization = a / widened;
    let inverse = 1.0 - a;
    let used = mix(a, widened, 1.0 - inverse * inverse * inverse * inverse);
    var shine = specular(surface, normalize(closest), used) * (normalization * normalization);
    if (radius > 0.0) {
        shine *= clamp(n_l / max(n_l + radius * radius / d2, 0.0001), 0.0, 1.0);
    }
    let shine_n_l = clamp(dot(surface.normal, normalize(closest)), 0.0, 1.0);
    return (diffuse_of(surface, light) * n_l + shine * shine_n_l) * color.rgb * attenuation;
}

// Lazarov's fit of the split-sum environment BRDF terms.
fn f_ab(roughness: f32, n_v: f32) -> vec2<f32> {
    let c0 = vec4<f32>(-1.0, -0.0275, -0.572, 0.022);
    let c1 = vec4<f32>(1.0, 0.0425, 1.04, -0.04);
    let r = roughness * c0 + c1;
    let a004 = min(r.x * r.x, exp2(-9.28 * n_v)) * r.x + r.y;
    return max(vec2<f32>(-1.04, 1.04) * a004 + r.zw, vec2<f32>(0.00005));
}

// ---- output ----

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

fn dithered(color: vec3<f32>, pixel: vec2<f32>) -> vec3<f32> {
    let noise = fract(vec3<f32>(dot(vec2<f32>(171.0, 231.0), pixel)) / vec3<f32>(103.0, 71.0, 97.0));
    let encoded = pow(color, vec3<f32>(1.0 / 2.2)) + (noise - 0.5) / 255.0;
    return pow(max(encoded, vec3<f32>(0.0)), vec3<f32>(2.2));
}

@fragment
fn fs_main(in: VertexOutput, @builtin(front_facing) front: bool) -> @location(0) vec4<f32> {
    let base = textureSample(base_texture, base_sampler, in.uv) * material.color * in.color;
    let glow = textureSample(emissive_texture, emissive_sampler, in.uv).rgb * material.emissive.rgb;
    if (base.a < material.params.z) {
        discard;
    }
    var normal = normalize(in.normal);
    // The back of a double-sided surface is lit from its own side. A mirrored mesh has its winding reversed, so
    // there the side that faces "front" is the back.
    if (front == (in.flags.y > 0.5)) {
        normal = -normal;
    }
    var surface: Surface;
    surface.normal = normal;
    surface.view = normalize(frame.eye.xyz - in.world);
    surface.n_v = max(dot(normal, surface.view), 0.0001);
    let metallic = clamp(material.params.x, 0.0, 1.0);
    let perceptual = clamp(material.params.y, 0.089, 1.0);
    surface.roughness = perceptual * perceptual;
    surface.diffuse = base.rgb * (1.0 - metallic);
    surface.f0 = mix(vec3<f32>(0.04), base.rgb, metallic);
    surface.f_ab = f_ab(perceptual, surface.n_v);
    let receives = in.flags.x > 0.5;

    let f90 = clamp(dot(surface.f0, vec3<f32>(50.0 * 0.33)), 0.0, 1.0);
    let diffuse_ab = f_ab(1.0, surface.n_v);
    let ambient = (surface.diffuse * diffuse_ab.x + diffuse_ab.y
        + (surface.f0 * surface.f_ab.x + surface.f_ab.y) * f90) * frame.ambient.rgb;

    var lit = ambient;
    for (var i = 0u; i < u32(frame.counts.x); i++) {
        let to_sun = frame.suns[i].to_sun.xyz;
        let n_l = clamp(dot(normal, to_sun), 0.0, 1.0);
        var shadow = 1.0;
        if (receives && frame.suns[i].to_sun.w > 0.5 && n_l > 0.0) {
            shadow = sun_shadow(i, in.world, normal);
        }
        lit += (diffuse_of(surface, to_sun) + specular(surface, to_sun, surface.roughness))
            * frame.suns[i].color.rgb * (n_l * shadow);
    }
    for (var i = 0u; i < u32(frame.counts.y); i++) {
        var shadow = 1.0;
        if (receives && frame.lamps[i].shadow.x >= 0.0) {
            shadow = lamp_shadow(i, in.world, normal);
        }
        lit += lamp_light(surface, i, in.world) * shadow;
    }
    let color = dithered(tony_mc_mapface(lit * frame.counts.w + glow), in.clip.xy);
    var alpha = 1.0;
    if (material.params.w > 0.5) {
        alpha = base.a;
    }
    return vec4<f32>(color, alpha);
}
