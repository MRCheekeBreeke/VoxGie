#version 450
layout(location=0) in vec3 world_position;
layout(location=1) in vec3 color;
layout(location=2) flat in vec3 normal;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform Scene { mat4 matrix; vec4 eye_distance; ivec4 selection; } scene;
void main() {
    float d=distance(world_position,scene.eye_distance.xyz);
    float fog=clamp((d-scene.eye_distance.w*0.5)/(scene.eye_distance.w*0.5),0.0,1.0)*0.8;
    vec3 result=mix(color,vec3(.59,.72,.80),fog);
    if(scene.selection.w>=0 && dot(normal,normal)>0.5) {
        vec3 cell=floor(world_position-normal*0.001);
        vec3 diff=cell-vec3(scene.selection.xyz);
        if(dot(diff,diff)<=float(scene.selection.w*scene.selection.w)) result=mix(result,vec3(1,.88,.59),.32);
    }
    output_color=vec4(result,1);
}
