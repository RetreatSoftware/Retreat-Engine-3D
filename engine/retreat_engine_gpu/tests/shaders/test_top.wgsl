// Fills the top half of the target with green (clip y from 0 to 1 is the top in WebGPU's convention).
@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
    var corners = array<vec2<f32>, 6>(vec2(-1.0, 0.0), vec2(1.0, 0.0), vec2(1.0, 1.0),
                                      vec2(-1.0, 0.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));
    return vec4<f32>(corners[index], 0.5, 1.0);
}

@fragment
fn fs_main() -> @location(0) vec4<f32> {
    return vec4<f32>(0.0, 1.0, 0.0, 1.0);
}
