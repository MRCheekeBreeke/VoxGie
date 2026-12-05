#pragma once
static constexpr const char* gl_scene_vert=R"GLSL(
#version 120
uniform vec3 phase;
uniform vec3 chunk_offset;
uniform vec3 pitch_trig;
varying vec3 position;
varying vec3 normal;
varying float material;
varying float distance_to_eye;
varying float horiz_distance;
varying float ambient;
varying float seam_blend;
varying vec3 block_light;
varying float sunlight;
void main() {
    vec4 local_position=vec4(gl_Vertex.xyz+chunk_offset,1.0);
    gl_Position=gl_ModelViewProjectionMatrix*local_position;
    position=gl_Vertex.xyz+phase;
    normal=gl_Normal;
    ambient=gl_Color.r;
    sunlight=gl_Color.g;
    seam_blend=1.0-gl_Color.b;
    block_light=gl_MultiTexCoord0.xyz;
    material=gl_Color.a*32.0;
    vec3 eye_pos=(gl_ModelViewMatrix*local_position).xyz;
    distance_to_eye=length(eye_pos);
    float horiz_z=eye_pos.y*pitch_trig.x+eye_pos.z*pitch_trig.y;
    horiz_distance=length(vec2(eye_pos.x,horiz_z));
}
)GLSL";
static constexpr const char* gl_scene_frag=R"GLSL(
#version 120
uniform sampler2D atlas;
uniform float max_distance;
uniform float pixel_world_scale;
uniform float unified_fog;
uniform float lod_scale;
varying vec3 position;
varying vec3 normal;
varying float material;
varying float distance_to_eye;
varying float horiz_distance;
varying float ambient;
varying float seam_blend;
varying vec3 block_light;
varying float sunlight;
vec3 sample_atlas_mip(float u, float v, float layer, float m) {
    float scale=exp2(-m);
    float tile=64.0*scale;
    float tx=mod(floor(u*scale),tile);
    float ty=mod(floor(v*scale),tile);
    float x_off=128.0-128.0*scale;
    vec2 uv=vec2((x_off+tx+0.5)/128.0,(layer*64.0+ty+0.5)/1600.0);
    return texture2D(atlas,uv).rgb;
}
void main() {
    int id=int(floor(material+0.5));
    float layer=7.0;
    if(id==1) layer=(normal.y>0.5 || lod_scale>=1.5 || seam_blend>0.5)?0.0:1.0;
    else if(id==2) layer=1.0;
    else if(id==3) layer=2.0;
    else if(id==4) layer=3.0;
    else if(id==5) layer=4.0;
    else if(id==6) layer=5.0;
    else if(id>=7 && id<=25) layer=float(id-1);
    vec3 cell=floor(position-normal*0.001);
    float u=(seam_blend>0.5)?floor(position.x):(abs(normal.x)>0.5?cell.z:cell.x);
    float v=(seam_blend>0.5)?floor(position.z):(abs(normal.y)>0.5?cell.z:cell.y);
    float lod=clamp(log2(max(distance_to_eye*pixel_world_scale,1.0)),0.0,6.0);
    float m0=floor(lod);
    vec3 color=sample_atlas_mip(u,v,layer,m0);
    float blend=lod-m0;
    if(blend>0.001) {
        color=mix(color,sample_atlas_mip(u,v,layer,min(m0+1.0,6.0)),blend);
    }
    float dir_shade=normal.y>0.5?1.0:(abs(normal.x)>0.5?0.72:0.84);
    if(lod_scale>=1.5) {
        if(normal.y<-0.5) dir_shade=0.62;
        else if(normal.y>-0.1) dir_shade=mix(dir_shade,0.93,clamp((lod_scale-1.5)/12.0,0.0,0.55));
    }
    if(seam_blend>0.5) {
        dir_shade=0.97;
    }
    color*=dir_shade*ambient;
    color*=vec3(0.08+0.92*sunlight)+block_light*0.85;
    float fog;
    if(unified_fog>0.5) {
        float eff_d=max(horiz_distance,distance_to_eye*0.75);
        float d_norm=clamp(eff_d/max(max_distance,1.0),0.0,1.0);
        float aerial=smoothstep(0.15,0.85,d_norm)*0.30;
        float horizon=smoothstep(0.66,0.96,d_norm);
        fog=clamp(aerial+horizon*(1.0-aerial),0.0,1.0);
    } else {
        fog=clamp((distance_to_eye-max_distance*0.5)/(max_distance*0.5),0.0,1.0)*0.8;
    }
    gl_FragColor=vec4(mix(color,vec3(.59,.72,.80),fog),1.0);
}
)GLSL";
