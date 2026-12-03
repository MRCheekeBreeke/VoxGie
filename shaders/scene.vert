#version 450
layout(location=0) in vec3 in_position;
layout(location=1) in vec3 in_color;
layout(location=2) in vec3 in_normal;
layout(location=3) in vec3 in_light;
layout(push_constant) uniform Scene { mat4 matrix; vec4 eye_distance; ivec4 selection; ivec4 origin; vec4 chunk_offset; } scene;
layout(location=0) out vec3 world_position;
layout(location=1) flat out vec3 color;
layout(location=2) flat out vec3 normal;
layout(location=3) out float ambient;
layout(location=4) out vec3 block_light;
layout(location=5) out float sunlight;
void main() {
    vec3 position=in_position+scene.chunk_offset.xyz;
    gl_Position=scene.matrix*vec4(position,1.0);
    world_position=position; color=in_color; normal=in_normal; ambient=in_color.g; block_light=in_light; sunlight=in_color.b;
}
