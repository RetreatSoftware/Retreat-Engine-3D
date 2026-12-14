// The smallest material shader, magenta. It proves the material prelude compiles, and gives the renderer the
// appended text it needs to compile a material's file again.
fn material_color(in: VertexOutput) -> vec4<f32> {
    return vec4<f32>(1.0, 0.0, 1.0, 1.0);
}
