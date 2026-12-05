#pragma once
static constexpr const char* gl_scene_vert=R"GLSL(
#version 120
uniform vec3 phase;
uniform vec3 chunk_offset;
varying vec3 position;
varying vec3 normal;
varying float material;
varying float distance_to_eye;
varying float ambient;
varying vec3 block_light;
varying float sunlight;
void main() {
    vec4 local_position=vec4(gl_Vertex.xyz+chunk_offset,1.0);
    gl_Position=gl_ModelViewProjectionMatrix*local_position;
    position=gl_Vertex.xyz+phase;
    normal=gl_Normal;
    ambient=gl_Color.r;
    block_light=gl_MultiTexCoord0.xyz;
    sunlight=gl_Color.g;
    material=gl_Color.a*32.0;
    distance_to_eye=length((gl_ModelViewMatrix*local_position).xyz);
}
)GLSL";
static constexpr const char* gl_scene_frag=R"GLSL(
#version 120
uniform sampler2D atlas;
uniform float max_distance;
uniform float pixel_world_scale;
uniform float horizon_fade;
varying vec3 position;
varying vec3 normal;
varying float material;
varying float distance_to_eye;
varying float ambient;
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
    if(id==1) layer=normal.y>0.5?0.0:1.0;
    else if(id==2) layer=1.0;
    else if(id==3) layer=2.0;
    else if(id==4) layer=3.0;
    else if(id==5) layer=4.0;
    else if(id==6) layer=5.0;
    else if(id>=7 && id<=25) layer=float(id-1);
    vec3 cell=floor(position-normal*0.001);
    float u=abs(normal.x)>0.5?cell.z:cell.x;
    float v=abs(normal.y)>0.5?cell.z:cell.y;
    float lod=clamp(log2(max(distance_to_eye*pixel_world_scale,1.0)),0.0,6.0);
    float m0=floor(lod);
    vec3 color=sample_atlas_mip(u,v,layer,m0);
    float blend=lod-m0;
    if(blend>0.001) {
        color=mix(color,sample_atlas_mip(u,v,layer,min(m0+1.0,6.0)),blend);
    }
    color*=(normal.y>0.5?1.0:abs(normal.x)>0.5?0.72:0.84)*ambient;
    color*=vec3(0.08+0.92*sunlight)+block_light*0.85;
    float fog=horizon_fade>0.5
        ? smoothstep(max_distance*0.45,max_distance*0.98,distance_to_eye)
        : clamp((distance_to_eye-max_distance*0.5)/(max_distance*0.5),0.0,1.0)*0.8;
    gl_FragColor=vec4(mix(color,vec3(.59,.72,.80),fog),1.0);
}
)GLSL";
