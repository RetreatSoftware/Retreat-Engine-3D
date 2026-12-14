// The vertex stage of a skinned mesh, appended to scene_mesh.wgsl and skin.wgsl.
@vertex
fn vs_main(@location(0) position: vec3<f32>, @location(1) normal: vec3<f32>, @location(2) uv: vec2<f32>,
           @location(3) color: vec4<f32>, @location(12) joints: vec4<u32>,
           @location(13) weights: vec4<f32>, instance: Instance) -> VertexOutput {
    let pose = skin_matrix(joints, weights);
    // Normals turn by the cofactor matrix (the inverse transpose times the determinant, whose sign is undone).
    let a = pose[0].xyz;
    let b = pose[1].xyz;
    let c = pose[2].xyz;
    let turned = mat3x3<f32>(cross(b, c), cross(c, a), cross(a, b)) * normal;
    let side = select(1.0, -1.0, dot(a, cross(b, c)) < 0.0);
    return vertex_output((pose * vec4<f32>(position, 1.0)).xyz, turned * side, uv, color, instance);
}
