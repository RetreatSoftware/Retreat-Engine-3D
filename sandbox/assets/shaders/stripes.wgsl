// The C++ build of stripes.wesl (the sandbox's `stripes` material): moving diagonal stripes in world space, lit by one
// fixed direction. The engine appends the vertex stage and the tonemapper (material_prelude.wgsl).
struct Stripes {
    first_color: vec4<f32>,
    second_color: vec4<f32>,
    stripes_per_unit: f32,
    speed: f32,
}
@group(2) @binding(0) var<uniform> stripes: Stripes;

fn material_color(in: VertexOutput) -> vec4<f32> {
    let along = (in.world.x + in.world.y + in.world.z) * stripes.stripes_per_unit - frame.time.x * stripes.speed;
    var color = stripes.second_color;
    if (fract(along) < 0.5) {
        color = stripes.first_color;
    }
    let light = max(dot(normalize(in.normal), normalize(vec3<f32>(0.4, 1.0, 0.3))), 0.0);
    return vec4<f32>(color.rgb * (0.55 + 0.45 * light), 1.0);
}
