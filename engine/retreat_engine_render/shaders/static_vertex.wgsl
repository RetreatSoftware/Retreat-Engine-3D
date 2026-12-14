// The vertex stage of a mesh without a skin, appended to scene_mesh.wgsl.
@vertex
fn vs_main(@location(0) position: vec3<f32>, @location(1) normal: vec3<f32>, @location(2) uv: vec2<f32>,
           @location(3) color: vec4<f32>, instance: Instance) -> VertexOutput {
    return vertex_output(position, normal, uv, color, instance);
}
