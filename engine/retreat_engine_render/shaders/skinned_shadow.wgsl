// The vertex stage of a skinned shadow caster, appended to shadow_mesh.wgsl and skin.wgsl.
@vertex
fn vs_main(@location(0) position: vec3<f32>, @location(2) uv: vec2<f32>, @location(3) color: vec4<f32>,
           @location(12) joints: vec4<u32>, @location(13) weights: vec4<f32>, instance: Instance) -> VertexOutput {
    return vertex_output((skin_matrix(joints, weights) * vec4<f32>(position, 1.0)).xyz, uv, color, instance);
}
