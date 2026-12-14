// Asset meshes into one tile of a shadow atlas. Depth is reversed (1 nearest the light, 0 farthest; cleared to 0,
// tested GreaterEqual). Masked materials cut their holes, blended ones cast where they are not nearly clear.
struct Tile {
    clip_from_world: mat4x4<f32>,  // sun
    light: vec4<f32>,              // lamp: position
    right: vec4<f32>,              // lamp: the face's axes
    up: vec4<f32>,
    forward: vec4<f32>,            // lamp: w is the near plane
    mode: vec4<f32>,               // x: 0 sun, 1 lamp
}
struct Material {
    color: vec4<f32>,
    emissive: vec4<f32>,
    params: vec4<f32>,  // metallic, roughness, alpha cutoff (below 0: no mask), blended (0 or 1)
}
@group(0) @binding(0) var<uniform> tile: Tile;
@group(1) @binding(0) var<uniform> material: Material;
@group(2) @binding(0) var base_texture: texture_2d<f32>;
@group(2) @binding(1) var base_sampler: sampler;

struct VertexOutput {
    @builtin(position) clip: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) alpha: f32,
    // The sun's depth before it is held inside the clip volume: casters nearer the sun than the cascade still cast.
    @location(2) depth: f32,
}

// Per instance: the model matrix (locations 4 to 7).
struct Instance {
    @location(4) model_0: vec4<f32>,
    @location(5) model_1: vec4<f32>,
    @location(6) model_2: vec4<f32>,
    @location(7) model_3: vec4<f32>,
}

// `vs_main` is in the vertex part appended to this file (static_shadow.wgsl or skinned_shadow.wgsl).
fn vertex_output(position: vec3<f32>, uv: vec2<f32>, color: vec4<f32>, instance: Instance) -> VertexOutput {
    var out: VertexOutput;
    let world = (mat4x4<f32>(instance.model_0, instance.model_1, instance.model_2, instance.model_3) * vec4<f32>(position, 1.0)).xyz;
    if (tile.mode.x > 0.5) {
        let d = world - tile.light.xyz;
        out.clip = vec4<f32>(dot(d, tile.right.xyz), dot(d, tile.up.xyz), tile.forward.w, dot(d, tile.forward.xyz));
        out.depth = 0.0;
    } else {
        out.clip = tile.clip_from_world * vec4<f32>(world, 1.0);
        out.depth = out.clip.z;
        out.clip.z = min(out.clip.z, 1.0);
    }
    out.uv = uv;
    out.alpha = material.color.a * color.a;
    return out;
}

@fragment
fn fs_main(in: VertexOutput) -> @builtin(frag_depth) f32 {
    let alpha = textureSample(base_texture, base_sampler, in.uv).a * in.alpha;
    var cutoff = material.params.z;
    if (material.params.w > 0.5) {
        cutoff = 0.05;
    }
    if (alpha < cutoff) {
        discard;
    }
    if (tile.mode.x > 0.5) {
        return in.clip.z;
    }
    return clamp(in.depth, 0.0, 1.0);
}
