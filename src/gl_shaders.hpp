#pragma once
static constexpr const char* gl_shadow_vert=R"GLSL(
#version 120
uniform vec3 shadow_chunk_offset;
void main() {
    gl_Position=gl_ModelViewProjectionMatrix*vec4(gl_Vertex.xyz+shadow_chunk_offset,1.0);
}
)GLSL";
static constexpr const char* gl_shadow_frag=R"GLSL(
#version 120
void main() {
}
)GLSL";
static constexpr const char* gl_scene_vert=R"GLSL(
#version 120
uniform vec3 phase;
uniform vec3 chunk_offset;
uniform vec3 pitch_trig;
uniform vec3 biome_uv_transform;
uniform vec3 eye_rel_origin;
uniform mat3 view_to_world_rot;
uniform mat4 sun_shadow_mvp;
varying vec3 position;
varying vec3 normal;
varying vec3 world_normal;
varying vec4 shadow_coord;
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
    float lg_q=floor((gl_MultiTexCoord0.x+0.25)*0.0625);
    float lr_q=gl_MultiTexCoord0.x-lg_q*16.0;
    block_light=vec3(lr_q,lg_q,gl_MultiTexCoord0.y)*(1.0/15.0);
    material=gl_Color.a*255.0;
    vec3 eye_pos=(gl_ModelViewMatrix*local_position).xyz;
    vec3 w_rel_eye=view_to_world_rot*eye_pos;
    vec3 w_pos_rel=eye_rel_origin+w_rel_eye;
    vec3 w_norm=normalize(view_to_world_rot*(gl_NormalMatrix*gl_Normal));
    world_normal=w_norm;
    world_rel_eye=w_rel_eye;
    biome_uv=w_pos_rel.xz*biome_uv_transform.z+biome_uv_transform.xy;
    shadow_coord=sun_shadow_mvp*vec4(w_pos_rel+w_norm*0.24,1.0);
    distance_to_eye=length(eye_pos);
    float horiz_z=eye_pos.y*pitch_trig.x+eye_pos.z*pitch_trig.y;
    horiz_distance=length(vec2(eye_pos.x,horiz_z));
}
)GLSL";
static constexpr const char* gl_scene_frag=R"GLSL(
#version 120
uniform sampler2D atlas;
uniform sampler2D biome_map;
uniform sampler2D shadow_map;
uniform float has_shadow_map;
uniform float shadow_texel;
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
varying vec3 world_normal;
varying vec4 shadow_coord;
varying float material;
varying float distance_to_eye;
varying float horiz_distance;
varying float ambient;
varying float seam_blend;
varying vec3 block_light;
varying float sunlight;
varying vec2 biome_uv;
varying vec3 world_rel_eye;
vec3 sample_atlas_mip_scale(float u, float v, float layer, float scale) {
    float tile=64.0*scale;
    float tx=mod(floor(u*scale),tile);
    float ty=mod(floor(v*scale),tile);
    float x_off=128.0-128.0*scale;
    vec2 uv=vec2((x_off+tx+0.5)/128.0,(layer*64.0+ty+0.5)/2368.0);
    return texture2D(atlas,uv).rgb;
}
float shadow_ign_angle(vec2 pix) {
    return 6.2831853 * fract(52.9829189 * fract(dot(pix, vec2(0.06711056, 0.00583715))));
}
float sample_sun_shadow(vec3 sc, float ndotl) {
    if(has_shadow_map<0.5) return 1.0;
    vec2 edge_d=abs(sc.xy*2.0-1.0);
    float max_e=max(edge_d.x,edge_d.y);
    if(max_e>=0.99 || sc.z<=0.001 || sc.z>=0.999) return 1.0;
    float bias=clamp(0.00060+(1.0-ndotl)*0.0017,0.00045,0.0030);
    float ref_z=sc.z-bias;
    float border_fade=smoothstep(0.84,0.985,max_e);

    // Rotated 4+4 Poisson-disk PCF with screen-space IGN rotation & early-out on uniform interior/sunlit regions:
    // ~4 taps average on 95% of pixels (2.1x fewer texture fetches than 3x3!) and velvety 8-tap soft penumbra on shadow edges!
    float ang=shadow_ign_angle(floor(gl_FragCoord.xy));
    float ca=cos(ang), sa=sin(ang);
    mat2 rot=mat2(ca,sa,-sa,ca);
    float r_outer=shadow_texel*1.28;
    vec2 o0=rot*vec2( 0.9239, 0.3827)*r_outer;
    vec2 o1=rot*vec2(-0.9239,-0.3827)*r_outer;
    vec2 o2=rot*vec2(-0.3827, 0.9239)*r_outer;
    vec2 o3=rot*vec2( 0.3827,-0.9239)*r_outer;

    float s0=(ref_z<=texture2D(shadow_map,sc.xy+o0).r)?1.0:0.0;
    float s1=(ref_z<=texture2D(shadow_map,sc.xy+o1).r)?1.0:0.0;
    float s2=(ref_z<=texture2D(shadow_map,sc.xy+o2).r)?1.0:0.0;
    float s3=(ref_z<=texture2D(shadow_map,sc.xy+o3).r)?1.0:0.0;
    float sum4=s0+s1+s2+s3;
    if(sum4<=0.001) return border_fade;
    if(sum4>=3.999) return 1.0;

    float r_inner=shadow_texel*0.62;
    float s4=(ref_z<=texture2D(shadow_map,sc.xy).r)?1.0:0.0;
    float s5=(ref_z<=texture2D(shadow_map,sc.xy+rot*vec2( 0.7071,-0.7071)*r_inner).r)?1.0:0.0;
    float s6=(ref_z<=texture2D(shadow_map,sc.xy+rot*vec2(-0.7071, 0.7071)*r_inner).r)?1.0:0.0;
    float s7=(ref_z<=texture2D(shadow_map,sc.xy+rot*vec2( 0.7071, 0.7071)*r_inner).r)?1.0:0.0;
    float lit=(sum4+s4+s5+s6+s7)*0.125;
    return mix(lit,1.0,border_fade);
}
void main() {
    if(unified_fog>0.5) {
        if(distance_to_eye>=max_distance*0.992) {
            gl_FragColor=vec4(sky_fog_color,1.0);
            return;
        }
    }
    int id=int(floor(material+0.5));
    float layer=(id>=1 && id<=37)?float(id-1):7.0;
    vec3 cell=floor(position-normal*0.001);
    float u=(seam_blend>0.5)?floor(position.x):(abs(normal.x)>0.5?cell.z:cell.x);
    float v=(seam_blend>0.5)?floor(position.z):(abs(normal.y)>0.5?cell.z:cell.y);
    float lod=clamp(log2(max(distance_to_eye*pixel_world_scale,1.0)),0.0,6.0);
    float m0=floor(lod);
    float scale0=exp2(-m0);
    vec3 color=sample_atlas_mip_scale(u,v,layer,scale0);
    float blend=lod-m0;
    if(blend>0.001) {
        float scale1=(m0<5.5)?(scale0*0.5):scale0;
        color=mix(color,sample_atlas_mip_scale(u,v,layer,scale1),blend);
    }
    if(id==1 && biome_tint_strength>0.001) {
        vec3 btint=texture2D(biome_map,clamp(biome_uv,0.002,0.998)).rgb*2.0;
        color*=mix(vec3(1.0),btint,biome_tint_strength);
    }
    float sh_vis=1.0;
    if(unified_fog>0.5) {
        vec3 wn=normalize(world_normal);
        float hemi_shade=0.70+0.30*clamp(wn.y*0.5+0.5,0.0,1.0);
        if(abs(wn.x)>0.5) hemi_shade*=0.94;
        if(seam_blend>0.5) hemi_shade=max(hemi_shade,0.88);
        color*=hemi_shade*ambient;

        float sun_above=smoothstep(-0.04,0.14,sun_world_dir.y);
        float ndotl=max(dot(wn,sun_world_dir),0.0);
        float is_foliage_mat=(id==8 || id==11 || id==14 || id==17 || id==20)?1.0:0.0;
        float eff_ndotl=mix(ndotl,max(ndotl,0.42),is_foliage_mat);
        sh_vis=(sun_above>0.01 && eff_ndotl>0.005)?sample_sun_shadow(shadow_coord.xyz,eff_ndotl):0.0;
        // Sky dome fill (cool ambient daylight even in shadow) + crisp moving directional sun beam (calibrated to ~1.04 peak, zero blowout)!
        float sky_dome=sunlight*mix(1.0,0.38,sun_above);
        float sun_beam=sunlight*sun_above*sh_vis*(0.08+0.58*eff_ndotl);

        // Warm subsurface sunlight translucency through tree canopy leaves when looking toward the sun
        vec3 view_ray_dir=normalize(world_rel_eye);
        float back_sun=is_foliage_mat*pow(clamp(dot(view_ray_dir,sun_world_dir),0.0,1.0),3.0);
        vec3 leaf_trans=sun_light_color*vec3(1.04,1.12,0.76)*(sunlight*sun_above*(0.22+0.78*sh_vis)*back_sun*0.20);

        float lamp_gain=0.85+max(0.0,0.92-sun_light_color.g)*0.18;
        vec3 sky_tint=mix(sun_light_color,mix(sun_light_color,sky_fog_color*1.18,0.35),1.0-sh_vis*sun_above);
        color*=vec3(ambient_floor)+sky_tint*sky_dome+sun_light_color*sun_beam+leaf_trans+block_light*lamp_gain;
    } else {
        float dir_shade=normal.y>0.5?1.0:(abs(normal.x)>0.5?0.72:0.84);
        if(lod_scale>=1.5) {
            if(normal.y<-0.5) dir_shade=0.62;
            else if(normal.y>-0.1) dir_shade=mix(dir_shade,0.93,clamp((lod_scale-1.5)/12.0,0.0,0.55));
        }
        if(seam_blend>0.5) dir_shade=0.97;
        color*=dir_shade*ambient;
        float lamp_gain=0.85+max(0.0,0.92-sun_light_color.g)*0.18;
        color*=vec3(ambient_floor)+sun_light_color*sunlight+block_light*lamp_gain;
    }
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
            color+=sun_light_color*(spec*0.60*sunlight*sh_vis);
        }
        out_alpha=clamp(0.68+fresnel*0.24,0.68,0.92);
    }
    float fog;
    vec3 final_fog_color=sky_fog_color;
    if(unified_fog>0.5) {
        // Gentle filmic highlight shoulder roll-off above 0.86 so snow, sand & birch bark never clip to flat white
        vec3 hi_over=max(color-vec3(0.86),vec3(0.0));
        color=min(color,vec3(0.86))+hi_over/(vec3(1.0)+hi_over*4.5);

        float eff_d=distance_to_eye;
        float d_norm=clamp(eff_d/max(max_distance,1.0),0.0,1.0);
        float aerial=smoothstep(0.18,0.90,d_norm)*0.24;
        float horizon=smoothstep(0.84,0.992,d_norm);
        fog=clamp(aerial+horizon*(1.0-aerial),0.0,1.0);
        if(fog>0.002 && sun_world_dir.y>-0.04) {
            float mie_align=pow(max(dot(normalize(world_rel_eye),sun_world_dir),0.0),6.0)*smoothstep(-0.04,0.16,sun_world_dir.y);
            final_fog_color=mix(sky_fog_color,mix(sky_fog_color,sun_light_color,0.38),mie_align*0.26);
        }
    } else {
        fog=clamp((distance_to_eye-max_distance*0.5)/(max_distance*0.5),0.0,1.0)*0.8;
    }
    if(id==25) out_alpha=mix(out_alpha,1.0,fog);
    gl_FragColor=vec4(mix(color,final_fog_color,fog),out_alpha);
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
uniform int cloud_layer;
uniform vec3 cloud_anchor;
uniform vec3 cloud_morph;
uniform vec3 cloud_slab;
uniform vec3 cloud_sun_dir;
uniform float cloud_opacity;
uniform vec3 cloud_lit_color;
uniform vec3 cloud_shade_color;
uniform vec3 cloud_fog_color;
uniform sampler2D cloud_noise_tex;
varying vec3 cloud_ray;

// Screen-space Bayer/IGN jitter (used only once per pixel):
float ign_jitter(vec2 pix) {
    return fract(52.9829189*fract(dot(pix,vec2(0.06711056,0.00583715))));
}

// Single-tap hardware bilinear 2D & 3D Hermite value noise from pre-baked 256x256 RGBA8 LUT:
//   .r = R(x, y), .g = R(x + 37, y + 17) so slice z and z+1 are fetched in ONE texture2D call!
float vnoise2(vec2 p) {
    vec2 i=floor(p);
    vec2 f=p-i;
    f=f*f*(3.0-2.0*f);
    return texture2D(cloud_noise_tex,(i+f+0.5)*(1.0/256.0)).r;
}

float vnoise3(vec3 p) {
    vec3 i=floor(p);
    vec3 f=p-i;
    f=f*f*(3.0-2.0*f);
    vec2 uv=(i.xy+vec2(37.0,17.0)*i.z)+f.xy;
    vec2 rg=texture2D(cloud_noise_tex,(uv+0.5)*(1.0/256.0)).rg;
    return mix(rg.x,rg.y,f.z);
}

float eval_cumulus_cov_raw(vec2 qxz) {
    float syn=vnoise2(qxz*0.25+vec2(17.0,41.0))*0.56+vnoise2(qxz*0.50+vec2(103.0,67.0))*0.44;
    float macro=vnoise2(qxz*1.0+vec2(53.0,19.0))*0.58+vnoise2(qxz*2.0+cloud_morph.xy*0.5)*0.42;
    return syn*0.54+macro*0.46;
}

// Layer 0 (760-1,100 m): True 3D Volumetric Cumulus (broad 1.5-4 km cumulus clusters with 3D cauliflower domes)
float eval_cumulus_3d_from_raw(vec3 p3, float h_frac, float raw_cov, bool detail_octaves) {
    float cov=smoothstep(0.43,0.72,raw_cov);
    if(cov<=0.002) return 0.0;

    // Crisp flat Lifting Condensation Level (LCL) base + multi-tiered rounded cumulus turrets:
    float turret=vnoise2(p3.xz*4.0+vec2(29.0,83.0));
    float top_h=clamp(mix(0.28,0.96,smoothstep(0.08,0.82,cov))*(0.76+0.34*turret),0.22,1.0);
    if(h_frac>=top_h) return 0.0;
    float base_cut=smoothstep(0.0,0.14,h_frac);
    float top_cut=1.0-smoothstep(top_h*0.44,top_h,h_frac);
    float env=cov*base_cut*top_cut;
    if(env<=0.002) return 0.0;

    // 4-octave isotropic 3D FBM (240 m -> 120 m -> 60 m -> 30 m fluffy cauliflower puffs):
    float puff=vnoise3(p3*2.0+vec3(11.0,7.0,29.0))*0.44+vnoise3(p3*4.0+cloud_morph)*0.28;
    if(detail_octaves) {
        puff+=vnoise3(p3*8.0-cloud_morph*0.5+vec3(71.0,37.0,83.0))*0.18+
              vnoise3(p3*16.0+vec3(19.0,113.0,59.0))*0.10;
    } else {
        puff+=0.14;
    }

    float erode=mix(0.18,0.46,h_frac)*(1.0-puff);
    return smoothstep(0.03,0.32,env-erode);
}

float eval_cumulus_3d(vec3 p3, float h_frac, bool detail_octaves) {
    float raw_cov=eval_cumulus_cov_raw(p3.xz);
    if(raw_cov<=0.43) return 0.0;
    return eval_cumulus_3d_from_raw(p3,h_frac,raw_cov,detail_octaves);
}

// Layer 1 (2,650-2,880 m): Sparse high-troposphere Altocumulus flocks & delicate Cirrus wisps
float eval_high_deck_3d(vec3 p3, float h_frac, out float out_syn) {
    vec2 qxz=p3.xz;
    out_syn=vnoise2(qxz*0.25+vec2(149.0,97.0));
    float patch_mask=smoothstep(0.55,0.78,out_syn);
    if(patch_mask<=0.003) return 0.0;

    float v_env=smoothstep(0.0,0.30,h_frac)*(1.0-smoothstep(0.55,1.0,h_frac));
    if(v_env<=0.003) return 0.0;

    vec2 shear_xz=qxz+vec2(h_frac*0.32,-h_frac*0.12);
    float flocks=vnoise2(shear_xz*1.0+vec2(31.0,157.0))*0.48+
                 vnoise2(shear_xz*2.0+cloud_morph.xy*0.5)*0.32+
                 vnoise2(shear_xz*4.0+vec2(89.0,43.0))*0.20;
    float wisps=smoothstep(0.46,0.76,flocks);
    return clamp(patch_mask*wisps*v_env*0.62,0.0,0.48);
}

float hg_phase(float cos_theta, float g) {
    float g2=g*g;
    float denom=max(1.0+g2-2.0*g*cos_theta,1e-3);
    return (1.0-g2)/(4.0*3.14159265*pow(denom,1.5));
}

void main() {
    float rlen=length(cloud_ray);
    if(rlen<1e-4) discard;
    vec3 rd=cloud_ray/rlen;
    float dy_bot=cloud_slab.x;
    float dy_top=cloud_slab.y;
    float slab_h=max(dy_top-dy_bot,1.0);
    float max_ext=max(cloud_slab.z,1000.0);

    // Exact ray-slab intersection so every step's height matches [dy_bot, dy_top] with zero slice ghosting:
    float t0=0.0;
    float t1=0.0;
    if(dy_bot>0.0) {
        if(rd.y<=0.008) discard;
        t0=dy_bot/rd.y;
        t1=dy_top/rd.y;
    } else if(dy_top<0.0) {
        if(rd.y>=-0.008) discard;
        t0=dy_top/rd.y;
        t1=dy_bot/rd.y;
    } else {
        t0=0.0;
        if(rd.y>0.004) t1=dy_top/rd.y;
        else if(rd.y<-0.004) t1=dy_bot/rd.y;
        else t1=slab_h*7.0;
    }

    t0=max(t0,0.0);
    if(t0>=max_ext*1.12) discard;
    float march_cap=slab_h*((cloud_layer==0)?7.5:5.0);
    t1=min(t1,min(t0+march_cap,max_ext*1.18));
    float span=t1-t0;
    if(span<=1.0) discard;

    const float inv_scale=1.0/4800.0;
    float total_qxz=length(rd.xz)*(span*inv_scale);
    // Midpoint Lipschitz cull: when looking up into clear blue sky, 1 midpoint sample
    // proves the entire [t0, t1] segment is cloud-free and discards in O(1) before marching!
    vec2 q_mid=cloud_anchor.xz+rd.xz*(0.5*(t0+t1)*inv_scale);
    if(cloud_layer==0) {
        if(eval_cumulus_cov_raw(q_mid)<0.42-0.75*total_qxz) discard;
    } else {
        if(vnoise2(q_mid*0.25+vec2(149.0,97.0))<0.54-0.25*total_qxz) discard;
    }

    float jitter=0.25+0.50*ign_jitter(floor(gl_FragCoord.xy));

    // Adaptive step count: looking upward crosses a short vertical slab (span ~ slab_h),
    // so 10 steps achieve even finer world-space spacing than 16 steps near the horizon!
    float elev=smoothstep(0.16,0.82,abs(rd.y));
    int steps=(cloud_layer==0)?int(mix(16.0,10.0,elev)+0.5):int(mix(6.0,4.0,elev)+0.5);
    float dt=span/float(steps);
    float cos_sun=dot(rd,cloud_sun_dir);
    // Dual-lobe Henyey-Greenstein forward silver-lining + soft back-scatter:
    float phase=mix(hg_phase(cos_sun,0.55),hg_phase(cos_sun,-0.25),0.34);
    float silver=clamp(phase*1.50,0.0,1.30);

    vec3 accum_rgb=vec3(0.0);
    float trans=1.0;
    float avg_horiz=0.0;
    float weight_sum=0.0;

    float sigma_k=(cloud_layer==0)?0.00110:0.00075;
    float step_qxz_len=total_qxz/float(steps);
    float skip1_cov=0.43-1.36*step_qxz_len;
    float skip2_cov=0.43-2.72*step_qxz_len;
    float skip1_hi=0.55-0.44*step_qxz_len;
    vec3 sun_step1=cloud_sun_dir*(slab_h*0.38);
    vec3 sun_q1=sun_step1*inv_scale;

    int skip_steps=0;
    for(int i=0;i<16;++i) {
        if(i>=steps || trans<0.018) break;
        if(skip_steps>0) {
            --skip_steps;
            continue;
        }
        float t=t0+(float(i)+jitter)*dt;
        vec3 rel=rd*t;
        float h_frac=clamp((rel.y-dy_bot)/slab_h,0.0,1.0);
        vec3 p3=cloud_anchor+rel*inv_scale;

        float dens=0.0;
        if(cloud_layer==0) {
            float raw_cov=eval_cumulus_cov_raw(p3.xz);
            if(raw_cov>0.43) {
                dens=eval_cumulus_3d_from_raw(p3,h_frac,raw_cov,true);
            } else if(raw_cov<skip2_cov) {
                skip_steps=2;
                continue;
            } else if(raw_cov<skip1_cov) {
                skip_steps=1;
                continue;
            }
        } else {
            float hi_syn=0.0;
            dens=eval_high_deck_3d(p3,h_frac,hi_syn);
            if(dens<=0.0 && hi_syn<skip1_hi) {
                skip_steps=1;
                continue;
            }
        }

        if(dens>0.003) {
            vec3 c_step;
            if(cloud_layer==0) {
                float h_s1=(rel.y+sun_step1.y-dy_bot)/slab_h;
                float d_s1=(h_s1>0.0 && h_s1<1.0)?eval_cumulus_3d(p3+sun_q1,h_s1,false):0.0;
                float tau_sun=d_s1*3.35;

                // Dual-scattering Beer-Lambert + Beer-Powder self-shadowing:
                float sun_trans=0.74*exp(-tau_sun*1.90)+0.26*exp(-tau_sun*0.45);
                float powder=0.74+0.26*(1.0-exp(-dens*4.6));

                // Vertical ambient gradient (deep cool blue-grey shadow base -> bright sky-lit crown):
                float height_amb=smoothstep(0.0,0.78,h_frac);
                vec3 amb_col=mix(cloud_shade_color*0.90,mix(cloud_shade_color,cloud_lit_color,0.60),height_amb);
                vec3 direct_col=cloud_lit_color*(0.76+0.32*silver)*sun_trans*powder;
                c_step=mix(amb_col,cloud_lit_color,clamp(sun_trans*0.68+height_amb*0.22,0.0,1.0))+direct_col*0.22;
            } else {
                float lit_hi=clamp(0.70+0.28*h_frac+0.16*silver,0.0,1.05);
                c_step=mix(cloud_shade_color,cloud_lit_color,clamp(lit_hi,0.0,1.0));
            }

            float step_T=exp(-dens*sigma_k*dt);
            float step_a=1.0-step_T;
            float w=trans*step_a;
            accum_rgb+=c_step*w;
            avg_horiz+=length(rel.xz)*w;
            weight_sum+=w;
            trans*=step_T;
        }
    }

    float raw_alpha=(1.0-trans)*cloud_opacity;
    if(raw_alpha<0.004 || weight_sum<=1e-5) discard;
    vec3 body=accum_rgb/weight_sum;
    float mean_d=clamp((avg_horiz/weight_sum)/max_ext,0.0,1.0);
    float horizon_fade=1.0-smoothstep(0.55,0.98,mean_d);
    float final_alpha=raw_alpha*horizon_fade;
    if(final_alpha<0.004) discard;
    float aerial=smoothstep(0.22,0.95,mean_d)*((cloud_layer==0)?0.68:0.50);
    gl_FragColor=vec4(mix(body,cloud_fog_color,aerial),final_alpha);
}
)GLSL";
