// One draw's joint matrices: from the mesh's bind pose to the pose, in the space of the entity that places it.
struct Joints {
    matrices: array<mat4x4<f32>, 256>,
}
@group(3) @binding(0) var<uniform> joint_palette: Joints;

fn skin_matrix(joints: vec4<u32>, weights: vec4<f32>) -> mat4x4<f32> {
    return joint_palette.matrices[joints.x] * weights.x + joint_palette.matrices[joints.y] * weights.y
        + joint_palette.matrices[joints.z] * weights.z + joint_palette.matrices[joints.w] * weights.w;
}
