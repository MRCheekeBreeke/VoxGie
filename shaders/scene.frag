#version 450
layout(location=0) in vec3 world_position;
layout(location=1) flat in vec3 color;
layout(location=2) flat in vec3 normal;
layout(location=3) in float ambient;
layout(location=4) in vec3 block_light;
layout(location=5) in float sunlight;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform Scene { mat4 matrix; vec4 eye_distance; ivec4 selection; ivec4 origin; vec4 chunk_offset; } scene;
layout(std430,set=0,binding=0) readonly buffer Materials { uint pixels[]; } atlas;
int layer_for(int id,vec3 n) {
    if(id==1) return n.y>0.5?0:1;
    if(id==2) return 1;
    if(id==3) return 2;
    if(id==4) return 3;
    if(id==5) return 4;
    if(id==6) return 5;
    if(id==59) return n.y>0.5?58:1;
    if(id>=7 && id<=63) return id-1;
    return 7;
}
void main() {
    bool voxel=dot(normal,normal)>0.5;
    vec3 cell=floor(world_position-normal*0.001);
    vec3 base=color;
    if(voxel) {
        ivec3 pos=ivec3(cell)+scene.origin.xyz;
        int u=abs(normal.x)>0.5?pos.z:pos.x;
        int v=abs(normal.y)>0.5?pos.z:pos.y;
        int layer=layer_for(int(color.r+0.5),normal);
        uint packed=atlas.pixels[layer*4096+(v&63)*64+(u&63)];
        base=vec3(packed&255u,(packed>>8)&255u,(packed>>16)&255u)/255.0;
        base*=(normal.y>0.5?1.0:abs(normal.x)>0.5?0.72:0.84)*ambient;
        base*=vec3(0.08+0.92*sunlight)+block_light*0.85;
    }
    float d=distance(world_position,scene.eye_distance.xyz);
    float fog=clamp((d-scene.eye_distance.w*0.5)/(scene.eye_distance.w*0.5),0.0,1.0)*0.8;
    if(!voxel && color.r>0.99 && color.g>0.9) fog=0.0; // sun
    vec3 result=mix(base,vec3(.59,.72,.80),fog);
    if(scene.selection.w>=0 && voxel) {
        vec3 diff=cell-vec3(scene.selection.xyz);
        if(dot(diff,diff)<=float(scene.selection.w*scene.selection.w)) result=mix(result,vec3(1,.88,.59),.32);
    }
    output_color=vec4(result,1);
}
