// Custom material (port of sandbox/assets/shaders/stripes.wesl): sliding diagonal stripes.
struct Frame {
    view_proj: mat4x4<f32>,
    light_direction: vec4<f32>,
    time: vec4<f32>,
}

struct StripesSettings {
    first_color: vec4<f32>,
    second_color: vec4<f32>,
    // x: stripes per unit, y: speed
    shape: vec4<f32>,
}

@group(0) @binding(0) var<uniform> frame: Frame;
@group(0) @binding(1) var<uniform> settings: StripesSettings;

struct VertexInput {
    @location(0) position: vec3<f32>,
    @location(1) normal: vec3<f32>,
    @location(2) uv: vec2<f32>,
    @location(3) model_0: vec4<f32>,
    @location(4) model_1: vec4<f32>,
    @location(5) model_2: vec4<f32>,
    @location(6) model_3: vec4<f32>,
}

struct VertexOutput {
    @builtin(position) clip: vec4<f32>,
    @location(0) normal: vec3<f32>,
    @location(1) world: vec3<f32>,
}

@vertex
fn vs_main(in: VertexInput) -> VertexOutput {
    let model = mat4x4<f32>(in.model_0, in.model_1, in.model_2, in.model_3);
    let world = model * vec4<f32>(in.position, 1.0);
    var out: VertexOutput;
    out.clip = frame.view_proj * world;
    out.normal = (model * vec4<f32>(in.normal, 0.0)).xyz;
    out.world = world.xyz;
    return out;
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    let along = (in.world.x + in.world.y + in.world.z) * settings.shape.x - frame.time.x * settings.shape.y;
    let color = select(settings.second_color, settings.first_color, fract(along) < 0.5);
    let facing = max(dot(normalize(in.normal), normalize(frame.light_direction.xyz)), 0.0);
    return vec4<f32>(color.rgb * (0.55 + 0.45 * facing), color.a);
}
