#pragma once
static constexpr const char* gl_scene_vert=R"GLSL(
#version 120
uniform vec3 phase;
uniform vec3 chunk_offset;
uniform vec3 pitch_trig;
uniform vec3 biome_uv_transform;
uniform vec3 eye_rel_origin;
varying vec3 position;
varying vec3 normal;
varying float material;
varying float distance_to_eye;
varying float horiz_distance;
varying float ambient;
varying float seam_blend;
varying vec3 block_light;
varying float sunlight;
varying vec2 biome_uv;
varying vec3 world_rel_eye;
void main() {
    vec4 local_position=vec4(gl_Vertex.xyz+chunk_offset,1.0);
    gl_Position=gl_ModelViewProjectionMatrix*local_position;
    position=gl_Vertex.xyz+phase;
    normal=gl_Normal;
    ambient=gl_Color.r;
    sunlight=gl_Color.g;
    seam_blend=1.0-gl_Color.b;
    block_light=gl_MultiTexCoord0.xyz;
    material=gl_Color.a*255.0;
    biome_uv=local_position.xz*biome_uv_transform.z+biome_uv_transform.xy;
    world_rel_eye=local_position.xyz-eye_rel_origin;
    vec3 eye_pos=(gl_ModelViewMatrix*local_position).xyz;
    distance_to_eye=length(eye_pos);
    float horiz_z=eye_pos.y*pitch_trig.x+eye_pos.z*pitch_trig.y;
    horiz_distance=length(vec2(eye_pos.x,horiz_z));
}
)GLSL";
static constexpr const char* gl_scene_frag=R"GLSL(
#version 120
uniform sampler2D atlas;
uniform sampler2D biome_map;
uniform float biome_tint_strength;
uniform float max_distance;
uniform float pixel_world_scale;
uniform float unified_fog;
uniform float lod_scale;
uniform vec3 sky_fog_color;
uniform vec3 sun_light_color;
uniform float ambient_floor;
uniform vec3 sun_world_dir;
uniform float water_time;
varying vec3 position;
varying vec3 normal;
varying float material;
varying float distance_to_eye;
varying float horiz_distance;
varying float ambient;
varying float seam_blend;
varying vec3 block_light;
varying float sunlight;
varying vec2 biome_uv;
varying vec3 world_rel_eye;
vec3 sample_atlas_mip(float u, float v, float layer, float m) {
    float scale=exp2(-m);
    float tile=64.0*scale;
    float tx=mod(floor(u*scale),tile);
    float ty=mod(floor(v*scale),tile);
    float x_off=128.0-128.0*scale;
    vec2 uv=vec2((x_off+tx+0.5)/128.0,(layer*64.0+ty+0.5)/2368.0);
    return texture2D(atlas,uv).rgb;
}
void main() {
    if(unified_fog>0.5) {
        float eff_d_early=max(horiz_distance,distance_to_eye*0.16);
        if(eff_d_early>=max_distance*0.992) {
            gl_FragColor=vec4(sky_fog_color,1.0);
            return;
        }
    }
    int id=int(floor(material+0.5));
    float layer=7.0;
    if(id==1) layer=0.0;
    else if(id==2) layer=1.0;
    else if(id==3) layer=2.0;
    else if(id==4) layer=3.0;
    else if(id==5) layer=4.0;
    else if(id==6) layer=5.0;
    else if(id>=7 && id<=37) layer=float(id-1);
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
    if(id==1 && biome_tint_strength>0.001) {
        vec3 btint=texture2D(biome_map,clamp(biome_uv,0.002,0.998)).rgb*2.0;
        color*=mix(vec3(1.0),btint,biome_tint_strength);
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
    float lamp_gain=0.85+max(0.0,0.92-sun_light_color.g)*0.18;
    color*=vec3(ambient_floor)+sun_light_color*sunlight+block_light*lamp_gain;
    float out_alpha=1.0;
    if(id==25) {
        vec2 wp=position.xz;
        float w1=sin(wp.x*0.21+wp.y*0.16+water_time*1.85);
        float w2=cos(wp.x*0.13-wp.y*0.27-water_time*1.35);
        float wave=0.5*(w1+w2);
        color*=(0.94+0.06*wave);
        vec3 V=normalize(-world_rel_eye);
        vec3 N=normalize(vec3(w1*0.040,1.0,w2*0.040));
        float ndotv=clamp(abs(dot(N,V)),0.0,1.0);
        float fresnel=pow(1.0-ndotv,3.2);
        color=mix(color,sky_fog_color*0.90+sun_light_color*0.14,fresnel*0.50);
        if(sun_world_dir.y>0.01) {
            vec3 H=normalize(sun_world_dir+V);
            float spec=pow(max(dot(N,H),0.0),44.0);
            color+=sun_light_color*(spec*0.60*sunlight);
        }
        out_alpha=clamp(0.68+fresnel*0.24,0.68,0.92);
    }
    float fog;
    if(unified_fog>0.5) {
        float eff_d=max(horiz_distance,distance_to_eye*0.16);
        float d_norm=clamp(eff_d/max(max_distance,1.0),0.0,1.0);
        float aerial=smoothstep(0.18,0.90,d_norm)*0.24;
        float horizon=smoothstep(0.84,0.992,d_norm);
        fog=clamp(aerial+horizon*(1.0-aerial),0.0,1.0);
    } else {
        fog=clamp((distance_to_eye-max_distance*0.5)/(max_distance*0.5),0.0,1.0)*0.8;
    }
    if(id==25) out_alpha=mix(out_alpha,1.0,fog);
    gl_FragColor=vec4(mix(color,sky_fog_color,fog),out_alpha);
}
)GLSL";
static constexpr const char* gl_cloud_vert=R"GLSL(
#version 120
uniform vec3 cloud_eye_rel;
varying vec3 cloud_ray;
void main() {
    gl_Position=gl_ModelViewProjectionMatrix*gl_Vertex;
    cloud_ray=gl_Vertex.xyz-cloud_eye_rel;
}
)GLSL";
static constexpr const char* gl_cloud_frag=R"GLSL(
#version 120
uniform sampler2D cloud_tex;
uniform int cloud_layer;
uniform vec3 cloud_slab;
uniform vec3 cloud_uv_main;
uniform vec3 cloud_uv_morph;
uniform vec3 cloud_uv_cirrus;
uniform vec3 cloud_uv_synoptic;
uniform vec3 cloud_sun_dir;
uniform float cloud_opacity;
uniform vec3 cloud_lit_color;
uniform vec3 cloud_shade_color;
uniform vec3 cloud_fog_color;
varying vec3 cloud_ray;

// Layer 0 (680-980 m): Synoptic blend of Fair-Weather Cumulus humilis, Towering Cumulus congestus, & Stratocumulus rolls
float eval_low_deck(vec2 rel_xz, float h_frac) {
    vec2 uv_syn=cloud_uv_synoptic.xy+rel_xz*cloud_uv_synoptic.z;
    vec4 syn=texture2D(cloud_tex,uv_syn);
    // Regional weather regimes: stratocumulus streets vs puffy fair-weather cumulus vs tall congestus domes
    float strato_reg=smoothstep(0.62,0.88,syn.b);
    float congestus_reg=smoothstep(0.56,0.84,syn.r);

    vec2 uv1=cloud_uv_main.xy+rel_xz*cloud_uv_main.z+vec2(h_frac*0.020,h_frac*0.012);
    vec4 s1=texture2D(cloud_tex,uv1);
    vec2 uv2=cloud_uv_morph.xy+rel_xz*cloud_uv_morph.z-vec2(h_frac*0.028,-h_frac*0.021);
    vec4 s2=texture2D(cloud_tex,uv2);

    // Stratocumulus roll modulation (elongated cloud streets in strato_reg sectors):
    vec2 uv_roll=vec2(uv1.x*0.65+uv1.y*0.25,uv1.y*2.10);
    float roll_band=texture2D(cloud_tex,uv_roll).r;
    float macro_field=mix(s1.r,mix(s1.r,roll_band,0.58),strato_reg);

    float thresh_lo=mix(0.44,0.38,strato_reg*0.65);
    float base_cov=smoothstep(thresh_lo,0.74,macro_field);
    if(base_cov<=0.002) return 0.0;

    float billow=0.62*s1.g+0.38*s2.b;
    // Fair-weather humilis caps at ~0.52 of slab; congestus towers billow all the way to 1.0; stratocumulus stays flatter (~0.42):
    float max_cap=mix(mix(0.56,1.00,congestus_reg),0.44,strato_reg*0.75);
    float tower_cap=clamp(0.24+max_cap*smoothstep(0.44,0.86,macro_field*0.78+s2.g*0.22),0.24,1.0);
    float v_bot=smoothstep(0.0,0.15,h_frac);
    float v_top=1.0-smoothstep(tower_cap*0.56,tower_cap,h_frac);
    float env=v_bot*v_top;
    if(env<=0.002) return 0.0;
    float raw=base_cov*env*(0.64+0.58*billow)-0.12*(1.0-s2.b)*h_frac;
    return clamp(raw*1.68,0.0,1.0);
}

// Layer 1 (1,680-1,920 m): Dappled cellular Altocumulus ("mackerel sky") flocks & translucent Altostratus veils
float eval_mid_altocumulus(vec2 rel_xz, float h_frac) {
    vec2 uv_syn=cloud_uv_synoptic.xy+rel_xz*cloud_uv_synoptic.z+vec2(0.37,0.61);
    vec4 syn=texture2D(cloud_tex,uv_syn);
    float patch_mask=smoothstep(0.50,0.76,syn.r);
    if(patch_mask<=0.003) return 0.0;

    vec2 uv_ac=cloud_uv_main.xy+rel_xz*cloud_uv_main.z;
    vec4 ac=texture2D(cloud_tex,uv_ac);
    vec2 uv_det=cloud_uv_morph.xy+rel_xz*cloud_uv_morph.z;
    vec4 det=texture2D(cloud_tex,uv_det);

    // Cellular mackerel-sky cloudlets vs smooth altostratus sheet:
    float stratus_blend=smoothstep(0.64,0.88,syn.g);
    float cell_flocks=smoothstep(0.46,0.74,ac.g)*smoothstep(0.34,0.72,det.g);
    float sheet_veil=smoothstep(0.48,0.78,ac.r)*0.58;
    float cov=patch_mask*mix(cell_flocks,sheet_veil,stratus_blend);
    float v_env=smoothstep(0.0,0.28,h_frac)*(1.0-smoothstep(0.55,1.0,h_frac));
    return clamp(cov*v_env*1.45,0.0,0.88);
}

// Layer 2 (3,200-3,460 m): Wind-sheared feathery Cirrus fibratus / uncinus & thin ice Cirrostratus
float eval_high_cirrus(vec2 rel_xz, float h_frac) {
    vec2 uv_syn=cloud_uv_synoptic.xy+rel_xz*cloud_uv_synoptic.z+vec2(0.71,0.19);
    float region=smoothstep(0.36,0.72,texture2D(cloud_tex,uv_syn).a);
    if(region<=0.003) return 0.0;

    // Mare's-tail wind shear curl across upper troposphere:
    vec2 shear=vec2(h_frac*0.038,-h_frac*0.014);
    vec2 cuv=cloud_uv_cirrus.xy+rel_xz*cloud_uv_cirrus.z+shear;
    vec4 cs=texture2D(cloud_tex,cuv);
    vec2 fuv=cuv*vec2(1.85,0.75)+vec2(cs.g*0.05,-cs.b*0.04);
    vec4 cf=texture2D(cloud_tex,fuv);

    float wisps=smoothstep(0.50,0.84,cs.a)*(0.45+0.55*cf.a);
    float v_env=smoothstep(0.0,0.25,h_frac)*(1.0-smoothstep(0.62,1.0,h_frac));
    return clamp(region*wisps*v_env*0.85,0.0,0.55);
}

float eval_layer_density(vec2 rel_xz, float h_frac) {
    if(cloud_layer==0) return eval_low_deck(rel_xz,h_frac);
    if(cloud_layer==1) return eval_mid_altocumulus(rel_xz,h_frac);
    return eval_high_cirrus(rel_xz,h_frac);
}

void main() {
    float rlen=length(cloud_ray);
    if(rlen<1e-4) discard;
    vec3 rd=cloud_ray/rlen;
    float dy_bot=cloud_slab.x;
    float dy_top=cloud_slab.y;
    float slab_h=max(dy_top-dy_bot,1.0);
    float max_ext=max(cloud_slab.z,1000.0);

    float t0=0.0;
    float t1=0.0;
    bool hit_slab=true;
    if(dy_bot>0.0) {
        if(rd.y<=0.010) hit_slab=false;
        else {
            float ry=max(rd.y,0.075);
            t0=dy_bot/rd.y;
            t1=t0+slab_h/ry;
        }
    } else if(dy_top<0.0) {
        if(rd.y>=-0.010) hit_slab=false;
        else {
            float ry=min(rd.y,-0.075);
            t0=dy_top/rd.y;
            t1=t0-slab_h/ry;
        }
    } else {
        t0=0.0;
        float inside_cap=slab_h*5.5;
        if(rd.y>0.03) t1=min(dy_top/rd.y,inside_cap);
        else if(rd.y<-0.03) t1=min(dy_bot/rd.y,inside_cap);
        else t1=slab_h*3.8;
    }

    if(!hit_slab || t0>=max_ext*1.16) discard;
    vec2 mid_xz=rd.xz*(0.5*(t0+t1));
    if(length(mid_xz)>=max_ext*1.16) discard;

    vec3 accum_rgb=vec3(0.0);
    float trans=1.0;
    float avg_horiz=0.0;
    float weight_sum=0.0;
    float cos_sun=dot(rd,cloud_sun_dir);
    float mie_lining=pow(clamp(cos_sun*0.5+0.5,0.0,1.0),6.0)*0.28;

    // Layer-specific raymarch count (6 steps for volumetric cumulus, 4 for altocumulus, 3 for thin ice cirrus):
    int steps=(cloud_layer==0)?6:((cloud_layer==1)?4:3);
    float inv_steps=1.0/float(steps);
    float dt=(t1-t0)*inv_steps;
    float opt_norm=max(slab_h*0.125,1.0);
    float ext_k=(cloud_layer==0)?0.60:((cloud_layer==1)?0.46:0.32);
    vec2 sun_step_xz=cloud_sun_dir.xz*(slab_h*0.28);
    float sun_step_h=clamp(cloud_sun_dir.y*0.28,-0.25,0.35);

    for(int i=0;i<6;++i) {
        if(i>=steps || trans<0.025) break;
        float fi=(float(i)+0.5)*inv_steps;
        float t=t0+(t1-t0)*fi;
        vec2 rxz=rd.xz*t;
        float ry_rel=rd.y*t;
        float h_frac=clamp((ry_rel-dy_bot)/slab_h,0.0,1.0);
        float dens=eval_layer_density(rxz,h_frac);
        if(dens>0.004) {
            float sun_occ=0.0;
            if(cloud_layer<2) {
                sun_occ=eval_layer_density(rxz+sun_step_xz,clamp(h_frac+sun_step_h,0.0,1.0));
            }
            float base_lit=(cloud_layer==2)?0.76:0.28;
            float shadow_k=(cloud_layer==0)?2.35:1.65;
            float lit_f=clamp(base_lit+(1.0-base_lit)*exp(-sun_occ*shadow_k)+0.24*h_frac+mie_lining*(1.0-dens*0.40),0.0,1.08);
            vec3 c_step=mix(cloud_shade_color,cloud_lit_color,clamp(lit_f,0.0,1.0));
            if(lit_f>1.0) c_step+=cloud_lit_color*(lit_f-1.0)*0.38;
            float step_a=1.0-exp(-dens*ext_k*(dt/opt_norm));
            step_a=clamp(step_a,0.0,(cloud_layer==2)?0.42:0.96);
            float w=trans*step_a;
            accum_rgb+=c_step*w;
            avg_horiz+=length(rxz)*w;
            weight_sum+=w;
            trans*=1.0-step_a;
        }
    }

    float raw_alpha=(1.0-trans)*cloud_opacity;
    if(raw_alpha<0.004 || weight_sum<=1e-5) discard;
    vec3 body=accum_rgb/weight_sum;
    float mean_d=clamp((avg_horiz/weight_sum)/max_ext,0.0,1.0);
    float horizon_fade=1.0-smoothstep(0.56,0.98,mean_d);
    float final_alpha=raw_alpha*horizon_fade;
    if(final_alpha<0.004) discard;
    float aerial=smoothstep(0.24,0.94,mean_d)*((cloud_layer==2)?0.52:0.70);
    gl_FragColor=vec4(mix(body,cloud_fog_color,aerial),final_alpha);
}
)GLSL";
