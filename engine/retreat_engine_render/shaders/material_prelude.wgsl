// The end of every material shader: its `material_color` is the linear color on screen. As in the Rust build, a
// custom material is not tonemapped or dithered. Appended after the material's own file, so its line numbers stay true.
@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    return vec4<f32>(material_color(in).rgb, 1.0);
}
