// The one place the picture is encoded for the screen: the scene target holds linear light in an sRGB format (so
// sampling it gives linear values) and the window or canvas is not sRGB, so encode here. Snapshots read the scene
// target's stored bytes, which are already sRGB.
struct Present {
    // x: 1 when the surface is addressed bottom-up (WebGL2's canvas), so the picture must be flipped.
    flip_y: vec4<f32>,
}

@group(0) @binding(0) var scene: texture_2d<f32>;
@group(0) @binding(1) var scene_sampler: sampler;
@group(0) @binding(2) var<uniform> present: Present;

struct Out {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> Out {
    // One triangle that covers the screen.
    let corner = vec2<f32>(f32((index << 1u) & 2u), f32(index & 2u));
    var out: Out;
    out.position = vec4<f32>(corner * 2.0 - 1.0, 0.0, 1.0);
    let uv = vec2<f32>(corner.x, 1.0 - corner.y);
    out.uv = vec2<f32>(uv.x, mix(uv.y, 1.0 - uv.y, present.flip_y.x));
    return out;
}

fn srgb_from_linear(linear: vec3<f32>) -> vec3<f32> {
    let low = linear * 12.92;
    let high = 1.055 * pow(linear, vec3<f32>(1.0 / 2.4)) - 0.055;
    return select(high, low, linear <= vec3<f32>(0.0031308));
}

@fragment
fn fs_main(in: Out) -> @location(0) vec4<f32> {
    return vec4<f32>(srgb_from_linear(textureSample(scene, scene_sampler, in.uv).rgb), 1.0);
}
