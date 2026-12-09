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
uniform float no_sharp_cubes;
uniform float lod_scale;
uniform float dynamic_leaves;
uniform vec4 leaf_wind_params;
varying vec4 v_pos_mat;
varying vec4 v_norm_dist;
varying vec4 v_wnorm_amb;
varying vec4 v_light_sun;
varying vec4 v_wrel_seam;
varying vec4 shadow_coord;
varying vec2 biome_uv;
void main() {
    vec4 local_position=vec4(gl_Vertex.xyz+chunk_offset,1.0);
    vec3 eye_pos=(gl_ModelViewMatrix*local_position).xyz;
    vec3 w_rel_eye=view_to_world_rot*eye_pos;
    vec3 w_pos_rel=eye_rel_origin+w_rel_eye;
    float mat_hi=floor((gl_MultiTexCoord0.y+0.25)*0.0625);
    float lb_q=gl_MultiTexCoord0.y-mat_hi*16.0;
    float full_mat_id=floor(gl_Color.a*255.0+0.5)+mat_hi*256.0;
    int mat_id=int(floor(full_mat_id+0.5));
    bool is_leaf=(mat_id==8 || mat_id==11 || mat_id==14 || mat_id==17 || mat_id==20 ||
                  mat_id==40 || mat_id==43 || mat_id==46 || mat_id==49 || mat_id==52 ||
                  mat_id==53 || (mat_id>=56 && mat_id<=58));
    if(dynamic_leaves>0.5 && lod_scale<1.5 && is_leaf) {
        vec3 wp=w_pos_rel+leaf_wind_params.yzw;
        float wt=leaf_wind_params.x;
        float gust=0.72+0.28*sin(wp.x*0.03+wp.z*0.02-wt*0.85);
        float sway1=sin(wp.x*0.09+wp.z*0.07+wp.y*0.05+wt*1.75);
        float sway2=cos(wp.z*0.11-wp.x*0.06+wp.y*0.08+wt*1.42);
        float flutter=sin(wp.x*0.38-wp.z*0.34+wp.y*0.46+wt*3.65)*0.32;
        vec3 w_disp=vec3((sway1+flutter)*0.24*gust,
                         (sway1*sway2+flutter*0.5)*0.09*gust,
                         (sway2-flutter*0.7)*0.22*gust);
        vec3 eye_disp=vec3(dot(view_to_world_rot[0],w_disp),
                           dot(view_to_world_rot[1],w_disp),
                           dot(view_to_world_rot[2],w_disp));
        eye_pos+=eye_disp;
        w_rel_eye+=w_disp;
        w_pos_rel+=w_disp;
        gl_Position=gl_ProjectionMatrix*vec4(eye_pos,1.0);
    } else {
        gl_Position=gl_ModelViewProjectionMatrix*local_position;
    }
    vec3 q_normal=(no_sharp_cubes>0.5)
        ?normalize(gl_Normal+vec3(0.0,1.0e-5,0.0))
        :(sign(gl_Normal)*step(vec3(0.5),abs(gl_Normal)));
    float lg_q=floor((gl_MultiTexCoord0.x+0.25)*0.0625);
    float lr_q=gl_MultiTexCoord0.x-lg_q*16.0;
    vec3 block_light=vec3(lr_q,lg_q,lb_q)*(1.0/15.0);
    vec3 w_norm=normalize(view_to_world_rot*(gl_NormalMatrix*q_normal));
    v_pos_mat=vec4(gl_Vertex.xyz+phase,full_mat_id);
    v_norm_dist=vec4(q_normal,length(eye_pos));
    v_wnorm_amb=vec4(w_norm,gl_Color.r);
    v_light_sun=vec4(block_light,gl_Color.g);
    v_wrel_seam=vec4(w_rel_eye,1.0-gl_Color.b);
    biome_uv=w_pos_rel.xz*biome_uv_transform.z+biome_uv_transform.xy;
    shadow_coord=sun_shadow_mvp*vec4(w_pos_rel+w_norm*0.24,1.0);
}
)GLSL";
static constexpr const char* gl_scene_frag=R"GLSL(
#version 120
uniform sampler2D atlas;
uniform vec3 atlas_params;
uniform sampler2D biome_map;
uniform sampler2D shadow_map;
uniform float has_shadow_map;
uniform float shadow_texel;
uniform float biome_tint_strength;
uniform float max_distance;
uniform float pixel_world_scale;
uniform float unified_fog;
uniform float fog_enabled;
uniform float lod_scale;
uniform vec3 sky_fog_color;
uniform vec3 sun_light_color;
uniform float ambient_floor;
uniform float fullbright_mode;
uniform float cave_enclosure;
uniform vec3 sun_world_dir;
uniform float water_time;
uniform float smooth_lighting;
uniform float no_sharp_cubes;
uniform vec3 color_grade;
uniform int num_point_lights;
uniform vec4 point_light_pos[8];
uniform vec3 point_light_col[8];
varying vec4 v_pos_mat;
varying vec4 v_norm_dist;
varying vec4 v_wnorm_amb;
varying vec4 v_light_sun;
varying vec4 v_wrel_seam;
varying vec4 shadow_coord;
varying vec2 biome_uv;
bool allow_tile_d4(int id, vec3 normal) {
    // Preserve directional grain on vertical tree bark & wood planks; allow D4 anti-tiling on natural rock/soil/snow/sand/turf!
    if(id==6 || id==7 || id==9 || id==10 || id==12 || id==13 || id==15 || id==16 || id==18 || id==19 ||
       (id>=38 && id<=55)) return false;
    if(id==1 && abs(normal.y)<0.5) return false;
    if(id==25) return false;
    return true;
}
vec3 sample_atlas_mip_scale(float u, float v, float slot, float scale, float d4_code) {
    float tile=64.0*scale;
    float tx=mod(floor(u*scale),tile);
    float ty=mod(floor(v*scale),tile);
    if(d4_code>=0.5 && tile>=8.0) {
        int c=int(mod(d4_code,8.0));
        float max_i=tile-1.0;
        if(c>=4) { tx=max_i-tx; c-=4; }
        if(c==1) { float t=tx; tx=max_i-ty; ty=t; }
        else if(c==2) { tx=max_i-tx; ty=max_i-ty; }
        else if(c==3) { float t=tx; tx=ty; ty=max_i-t; }
    }
    float col=floor(slot*(1.0/64.0));
    float row=slot-col*64.0;
    float inv_w=1.0/max(atlas_params.x,128.0);
    float inv_h=1.0/max(atlas_params.y,64.0);
    float x_off=col*128.0+(128.0-128.0*scale);
    vec2 uv=vec2((x_off+tx+0.5)*inv_w,(row*64.0+ty+0.5)*inv_h);
    return texture2D(atlas,uv).rgb;
}
vec3 sample_atlas_smooth_plane(float u, float v, float slot, float scale) {
    float tile=max(64.0*scale,1.0);
    float col=floor(slot*(1.0/64.0));
    float row=slot-col*64.0;
    float inv_w=1.0/max(atlas_params.x,128.0);
    float inv_h=1.0/max(atlas_params.y,64.0);
    float x_off=col*128.0+(128.0-128.0*scale);
    float y_base=row*64.0;
    if(tile<2.0) {
        return texture2D(atlas,vec2((x_off+0.5)*inv_w,(y_base+0.5)*inv_h)).rgb;
    }
    float gx=u*scale-0.5;
    float gy=v*scale-0.5;
    float ix0=mod(floor(gx),tile);
    float iy0=mod(floor(gy),tile);
    float ix1=mod(ix0+1.0,tile);
    float iy1=mod(iy0+1.0,tile);
    vec2 f=fract(vec2(gx,gy));
    f=f*f*(3.0-2.0*f);
    vec3 c00=texture2D(atlas,vec2((x_off+ix0+0.5)*inv_w,(y_base+iy0+0.5)*inv_h)).rgb;
    vec3 c10=texture2D(atlas,vec2((x_off+ix1+0.5)*inv_w,(y_base+iy0+0.5)*inv_h)).rgb;
    vec3 c01=texture2D(atlas,vec2((x_off+ix0+0.5)*inv_w,(y_base+iy1+0.5)*inv_h)).rgb;
    vec3 c11=texture2D(atlas,vec2((x_off+ix1+0.5)*inv_w,(y_base+iy1+0.5)*inv_h)).rgb;
    return mix(mix(c00,c10,f.x),mix(c01,c11,f.x),f.y);
}
vec3 sample_atlas_triplanar(vec3 pos, vec3 wn, float layer, float scale, bool full_tri) {
    vec3 aw=abs(wn);
    if(!full_tri) {
        if(aw.y>=aw.x && aw.y>=aw.z) return sample_atlas_smooth_plane(pos.x,pos.z,layer,scale);
        if(aw.x>=aw.z) return sample_atlas_smooth_plane(pos.z,pos.y,layer,scale);
        return sample_atlas_smooth_plane(pos.x,pos.y,layer,scale);
    }
    vec3 w=pow(max(aw,vec3(1.0e-3)),vec3(3.5));
    w/=max(w.x+w.y+w.z,1.0e-4);
    vec3 acc=vec3(0.0);
    float wsum=0.0;
    if(w.y>0.06) { acc+=sample_atlas_smooth_plane(pos.x,pos.z,layer,scale)*w.y; wsum+=w.y; }
    if(w.x>0.06) { acc+=sample_atlas_smooth_plane(pos.z,pos.y,layer,scale)*w.x; wsum+=w.x; }
    if(w.z>0.06) { acc+=sample_atlas_smooth_plane(pos.x,pos.y,layer,scale)*w.z; wsum+=w.z; }
    return acc/max(wsum,1.0e-4);
}
float shadow_ign_angle(vec2 pix) {
    return 6.2831853 * fract(52.9829189 * fract(dot(pix, vec2(0.06711056, 0.00583715))));
}
float sample_sun_shadow(vec3 sc, float ndotl, float far_lit) {
    if(has_shadow_map<0.5) return far_lit;
    vec2 edge_d=abs(sc.xy*2.0-1.0);
    float max_e=max(edge_d.x,edge_d.y);
    if(max_e>=0.99 || sc.z<=0.001 || sc.z>=0.999) return far_lit;
    float bias=clamp(0.00050+(1.0-ndotl)*0.0015,0.00038,0.0026);
    float ref_z=sc.z-bias;
    float border_fade=smoothstep(0.82,0.985,max_e);
    if(smooth_lighting<0.5) {
        float hard_s=(ref_z<=texture2D(shadow_map,sc.xy).r)?1.0:0.0;
        return mix(hard_s,far_lit,border_fade);
    }

    // Rotated 4+4 Poisson-disk PCF with screen-space IGN rotation & seamless blend to analytic distant relief shadow!
    float ang=shadow_ign_angle(floor(gl_FragCoord.xy));
    float ca=cos(ang), sa=sin(ang);
    mat2 rot=mat2(ca,sa,-sa,ca);
    float r_outer=shadow_texel*1.45;
    vec2 o0=rot*vec2( 0.9239, 0.3827)*r_outer;
    vec2 o1=rot*vec2(-0.9239,-0.3827)*r_outer;
    vec2 o2=rot*vec2(-0.3827, 0.9239)*r_outer;
    vec2 o3=rot*vec2( 0.3827,-0.9239)*r_outer;

    float s0=(ref_z<=texture2D(shadow_map,sc.xy+o0).r)?1.0:0.0;
    float s1=(ref_z<=texture2D(shadow_map,sc.xy+o1).r)?1.0:0.0;
    float s2=(ref_z<=texture2D(shadow_map,sc.xy+o2).r)?1.0:0.0;
    float s3=(ref_z<=texture2D(shadow_map,sc.xy+o3).r)?1.0:0.0;
    float sum4=s0+s1+s2+s3;
    if(sum4<=0.001) return mix(0.0,far_lit,border_fade);
    if(sum4>=3.999) return mix(1.0,far_lit,border_fade);

    float r_inner=shadow_texel*0.68;
    float s4=(ref_z<=texture2D(shadow_map,sc.xy).r)?1.0:0.0;
    float s5=(ref_z<=texture2D(shadow_map,sc.xy+rot*vec2( 0.7071,-0.7071)*r_inner).r)?1.0:0.0;
    float s6=(ref_z<=texture2D(shadow_map,sc.xy+rot*vec2(-0.7071, 0.7071)*r_inner).r)?1.0:0.0;
    float s7=(ref_z<=texture2D(shadow_map,sc.xy+rot*vec2( 0.7071, 0.7071)*r_inner).r)?1.0:0.0;
    float lit=(sum4+s4+s5+s6+s7)*0.125;
    return mix(lit,far_lit,border_fade);
}
void main() {
    float distance_to_eye=v_norm_dist.w;
    if(fog_enabled>0.5 && unified_fog>0.5) {
        if(distance_to_eye>=max_distance*0.992) {
            gl_FragColor=vec4(sky_fog_color,1.0);
            return;
        }
    }
    vec3 position=v_pos_mat.xyz;
    float material=v_pos_mat.w;
    vec3 normal=v_norm_dist.xyz;
    vec3 world_normal=v_wnorm_amb.xyz;
    float ambient=v_wnorm_amb.w;
    vec3 block_light=v_light_sun.xyz;
    float sunlight=v_light_sun.w;
    if(smooth_lighting<0.5 && no_sharp_cubes<0.5 && lod_scale<1.5) {
        ambient=clamp(floor(ambient*5.0+0.5)*0.20,0.18,1.0);
        sunlight=clamp(floor(sunlight*6.0+0.5)*(1.0/6.0),0.0,1.0);
        block_light=floor(max(block_light,vec3(0.0))*6.0+vec3(0.5))*(1.0/6.0);
    }
)GLSL"
R"GLSL(
    vec3 world_rel_eye=v_wrel_seam.xyz;
    float seam_blend=v_wrel_seam.w;
    int id=int(floor(material+0.5));
    int max_id=int(floor(max(atlas_params.z,63.0)+0.5));
    float layer=(id>=1 && id<=max_id)?float(id-1):7.0;
    bool is_soft_turf=(id==1 || id==2 || id==4 || id==5 || id==21 || id==26 || id==27 ||
                       (id>=28 && id<=33) || id==37 || (id>=59 && id<=62));
    float lod=clamp(log2(max(distance_to_eye*pixel_world_scale,1.0)),0.0,6.0);
    float m0=floor(lod);
    float scale0=exp2(-m0);
    float blend=lod-m0;
    vec3 color;
    float turf_tint_weight=1.0;
    if(no_sharp_cubes>0.5) {
        vec3 wn_tex=normalize(world_normal);
        if(unified_fog>0.5 && is_soft_turf && (seam_blend>0.5 || lod_scale>=1.5)) {
            float top_pull=(seam_blend>0.5)?0.92:smoothstep(96.0,260.0,distance_to_eye)*0.72;
            wn_tex=normalize(mix(wn_tex,vec3(0.0,1.0,0.0),top_pull));
        }
        bool full_tri=(distance_to_eye<220.0 && m0<3.5);
        color=sample_atlas_triplanar(position,wn_tex,layer,scale0,full_tri);
        if(blend>0.012) {
            float scale1=(m0<5.5)?(scale0*0.5):scale0;
            color=mix(color,sample_atlas_triplanar(position,wn_tex,layer,scale1,false),blend);
        }
        if(unified_fog>0.5) {
            if(id==1 || id==29 || id==30 || id==59) {
                float turf_w=smoothstep(0.28,0.72,wn_tex.y);
                turf_tint_weight=turf_w;
                if(turf_w<0.992) {
                    vec3 sub_col=sample_atlas_triplanar(position,wn_tex,1.0,scale0,false);
                    color=mix(sub_col,color,turf_w);
                }
            } else if(id==21 && wn_tex.y<0.54) {
                float snow_w=smoothstep(0.18,0.54,wn_tex.y);
                vec3 rock_col=sample_atlas_triplanar(position,wn_tex,2.0,scale0,false);
                color=mix(rock_col,color,snow_w);
            }
        }
        if(unified_fog>0.5 && id!=25 && !(id>=22 && id<=24)) {
            float macro_n=sin(position.x*0.043+position.z*0.037+position.y*0.029)*cos(position.z*0.051-position.x*0.031);
            color*=(1.0+0.032*macro_n);
        }
    } else {
        vec3 cell=floor(position-normal*0.015625);
        bool planar_lod_top=(unified_fog>0.5 && is_soft_turf && abs(normal.y)<0.5 &&
                             (seam_blend>0.5 || (lod_scale>=1.5 && distance_to_eye>96.0)));
        float u=planar_lod_top?cell.x:(abs(normal.x)>0.5?cell.z:cell.x);
        float v=planar_lod_top?cell.z:(abs(normal.y)>0.5?cell.z:cell.y);
        vec3 d4_norm=planar_lod_top?vec3(0.0,1.0,0.0):normal;
        float d4_code=0.0;
        if(unified_fog>0.5 && m0<3.0 && allow_tile_d4(id,d4_norm)) {
            vec2 tile_ij=floor(vec2(u,v)*(1.0/64.0));
            d4_code=floor(fract(sin(dot(tile_ij,vec2(127.1,311.7)))*43758.5453)*8.0);
        }
        color=sample_atlas_mip_scale(u,v,layer,scale0,d4_code);
        if(blend>0.012) {
            float scale1=(m0<5.5)?(scale0*0.5):scale0;
            color=mix(color,sample_atlas_mip_scale(u,v,layer,scale1,d4_code),blend);
        }
        if(unified_fog>0.5 && id==1 && abs(normal.y)<0.5 && lod_scale>=1.5 && seam_blend<=0.5 && distance_to_eye>64.0 && distance_to_eye<=140.0) {
            float riser_fade=smoothstep(64.0,140.0,distance_to_eye);
            vec3 top_col=sample_atlas_mip_scale(cell.x,cell.z,layer,scale0,0.0);
            color=mix(color,top_col,riser_fade);
        }
        if(unified_fog>0.5 && id!=25 && !(id>=22 && id<=24)) {
            // Subtle macro mineral/foliage tone variation (+-3.2%) breaks repetition across vast rock faces & plains
            float macro_n=sin(cell.x*0.043+cell.z*0.037+cell.y*0.029)*cos(cell.z*0.051-cell.x*0.031);
            color*=(1.0+0.032*macro_n);
        }
    }
    if(id==1 && biome_tint_strength>0.001) {
        vec3 btint=texture2D(biome_map,clamp(biome_uv,0.002,0.998)).rgb*2.0;
        color*=mix(vec3(1.0),btint,biome_tint_strength*turf_tint_weight);
    }
    if(fullbright_mode>0.5) {
        float fb_face=(no_sharp_cubes>0.5)
            ?(0.88+0.12*clamp(normalize(world_normal).y*0.5+0.5,0.0,1.0))
            :(normal.y>0.5?1.0:(normal.y<-0.5?0.88:(abs(normal.x)>0.5?0.93:0.96)));
        if(seam_blend>0.5) fb_face=0.98;
        vec3 fb_col=color*fb_face;
        float fb_alpha=(id==25)?0.78:1.0;
        if(unified_fog>0.5) {
            float d_norm=clamp(distance_to_eye/max(max_distance,1.0),0.0,1.0);
            float fb_fog=smoothstep(0.88,0.994,d_norm);
            if(id==25) fb_alpha=mix(fb_alpha,1.0,fb_fog);
            gl_FragColor=vec4(mix(fb_col,sky_fog_color,fb_fog),fb_alpha);
        } else {
            gl_FragColor=vec4(fb_col,fb_alpha);
        }
        return;
    }
    // Extended perceptual block light + analytic long-range halo (up to 5.2 m = 52 voxels) for nearby RGB lamps!
    vec3 soft_block=pow(max(block_light,vec3(0.0)),vec3(0.62))*(1.14+0.24*max(block_light.r,max(block_light.g,block_light.b)));
    vec3 point_halo=vec3(0.0);
    if(smooth_lighting>0.5 && unified_fog>0.5 && num_point_lights>0 && distance_to_eye<260.0) {
        vec3 wn_l=normalize(world_normal);
        float occ_gate=clamp(ambient*1.12,0.18,1.0);
        for(int li=0;li<8;++li) {
            if(li>=num_point_lights) break;
            vec3 to_l=point_light_pos[li].xyz-world_rel_eye;
            float d2=dot(to_l,to_l);
            float rad=point_light_pos[li].w;
            if(d2<rad*rad) {
                float d=sqrt(max(d2,0.25));
                vec3 ldir=to_l/d;
                float fall=pow(clamp(1.0-d/rad,0.0,1.0),2.1)/(1.0+0.0075*d2);
                float wrap_nl=0.35+0.65*max(dot(wn_l,ldir),0.0);
                // Smoothly hand off from voxel-occluded block_light inside 12 voxels to wide cave-hall halo up to 52 voxels
                float far_w=smoothstep(4.0,16.0,d);
                point_halo+=point_light_col[li]*(fall*wrap_nl*occ_gate*mix(0.28,0.82,far_w));
            }
        }
    }
    vec3 total_lamp=max(soft_block,soft_block*0.68+point_halo);
    float sh_vis=1.0;
    if(unified_fog>0.5) {
        vec3 wn=normalize(world_normal);
        float dist_riser_w=smoothstep(64.0,192.0,distance_to_eye);
        bool soft_lod_riser=(lod_scale>=1.5 && is_soft_turf && abs(wn.y)<0.5 && dist_riser_w>0.01);
        if(seam_blend>0.5) {
            if(is_soft_turf) {
                float sk_t=(lod_scale>=1.5)?clamp((lod_scale-1.0)/7.0,0.90,0.97):0.93;
                wn=normalize(mix(wn,vec3(0.0,1.0,0.0),sk_t));
                ambient=mix(ambient,0.92,0.68);
            } else {
                // Steep rock cliffs & mountains: preserve true rock slope normal & skylight so ring seams never glow!
                ambient=mix(ambient,0.93,0.45);
            }
        } else if(soft_lod_riser) {
            // Smooth quantization risers continuously across distance so LOD 0 -> LOD 1 -> LOD 7 has zero harsh step lines!
            float smooth_t=clamp((lod_scale-1.0)/8.0,0.64,0.94)*dist_riser_w;
            wn=normalize(mix(wn,vec3(0.0,1.0,0.0),smooth_t));
            ambient=mix(ambient,0.93,smooth_t*0.72);
        }
        float hemi_shade=0.70+0.30*clamp(wn.y*0.5+0.5,0.0,1.0);
        if(no_sharp_cubes<0.5 && abs(wn.x)>0.5 && !((seam_blend>0.5 || soft_lod_riser) && is_soft_turf)) hemi_shade*=0.94;
        color*=hemi_shade*ambient;

        float sun_above=smoothstep(-0.04,0.14,sun_world_dir.y);
        float ndotl=max(dot(wn,sun_world_dir),0.0);
        float is_foliage_mat=(id==8 || id==11 || id==14 || id==17 || id==20 || id==40 || id==43 || id==46 || id==49 || id==52 || id==53 || (id>=56 && id<=58))?1.0:0.0;
        float eff_ndotl=mix(ndotl,max(ndotl,0.42),is_foliage_mat);
        // Analytic distant slope & valley self-shadowing beyond the near shadow map cascade:
        float far_lit=clamp(smoothstep(0.02,0.28,eff_ndotl)*mix(0.62,1.0,clamp(sunlight,0.0,1.0)),0.0,1.0);
        if(sun_above>0.01 && eff_ndotl>0.005) {
            sh_vis=(distance_to_eye<235.0)?sample_sun_shadow(shadow_coord.xyz,eff_ndotl,far_lit):far_lit;
        } else {
            sh_vis=0.0;
        }
        if(is_soft_turf && sunlight>0.72) {
            // Eliminate artificial 1-step ring-skirt shadow lines across open sunlit turf, snow, and shorelines:
            if(seam_blend>0.5) sh_vis=max(sh_vis,far_lit*0.95);
            else if(soft_lod_riser) sh_vis=mix(sh_vis,max(sh_vis,far_lit*0.92),0.65);
        }
        // Sky dome fill (cool ambient daylight even in shadow) + crisp moving directional sun beam (calibrated to ~1.04 peak, zero blowout)!
        float sky_dome=sunlight*mix(1.0,0.38,sun_above);
        float sun_beam=sunlight*sun_above*sh_vis*(0.08+0.58*eff_ndotl);

        // Warm subsurface sunlight translucency through tree canopy leaves when looking toward the sun
        vec3 view_ray_dir=normalize(world_rel_eye);
        float back_sun=(smooth_lighting>0.5?is_foliage_mat:0.0)*pow(clamp(dot(view_ray_dir,sun_world_dir),0.0,1.0),3.0);
        vec3 leaf_trans=sun_light_color*vec3(1.04,1.12,0.76)*(sunlight*sun_above*(0.22+0.78*sh_vis)*back_sun*0.20);

        float lamp_gain=0.92+max(0.0,0.92-sun_light_color.g)*0.22;
        vec3 sky_tint=mix(sun_light_color,mix(sun_light_color,sky_fog_color*1.18,0.35),1.0-sh_vis*sun_above);
        // Attenuate surface ambient floor inside zero-sunlight cave interiors while preserving subtle dark eye adaptation!
        float local_amb_floor=ambient_floor*mix(0.32,1.0,clamp(sunlight*3.0+max(total_lamp.r,max(total_lamp.g,total_lamp.b))*1.5,0.0,1.0));
        color*=vec3(local_amb_floor)+sky_tint*sky_dome+sun_light_color*sun_beam+leaf_trans+total_lamp*lamp_gain;
    } else {
        float dir_shade=normal.y>0.5?1.0:(abs(normal.x)>0.5?0.72:0.84);
        if(lod_scale>=1.5) {
            if(normal.y<-0.5) dir_shade=0.62;
            else if(normal.y>-0.1) dir_shade=mix(dir_shade,0.93,clamp((lod_scale-1.5)/12.0,0.0,0.55));
        }
        if(seam_blend>0.5) dir_shade=mix(dir_shade,0.94,0.5);
        color*=dir_shade*ambient;
        float lamp_gain=0.85+max(0.0,0.92-sun_light_color.g)*0.18;
        color*=vec3(ambient_floor)+sun_light_color*sunlight+block_light*lamp_gain;
    }
    float out_alpha=1.0;
    if(id==25) {
        vec2 wp=position.xz;
        float w1=sin(wp.x*0.21+wp.y*0.16+water_time*1.85);
        float w2=cos(wp.x*0.13-wp.y*0.27-water_time*1.35);
        float w3=sin((wp.x-wp.y)*0.39+water_time*2.60);
        float wave=(w1*0.42+w2*0.42+w3*0.16);
        color*=(0.94+0.06*wave);
        vec3 V=normalize(-world_rel_eye);
        vec3 N=normalize(vec3(w1*0.036+w3*0.016,1.0,w2*0.036-w3*0.016));
        float ndotv=clamp(abs(dot(N,V)),0.0,1.0);
        float fresnel=pow(1.0-ndotv,3.2);
        // Context-aware reflection: open sky in lakes, emerald canopy/cliff tint in sheltered creeks, dark rock + lamp reflections in caves!
        float sky_open=clamp(sunlight*(1.0-cave_enclosure*0.95),0.0,1.0);
        float shelter=clamp((1.0-sunlight)*(1.0-cave_enclosure)+max(0.0,0.90-ambient)*1.4,0.0,1.0);
        vec3 open_sky_refl=sky_fog_color*0.90+sun_light_color*0.14;
        vec3 bank_canopy_refl=mix(vec3(0.09,0.16,0.14),sky_fog_color*0.42,clamp(sunlight,0.0,1.0));
        vec3 cave_refl=vec3(0.018,0.024,0.032)+total_lamp*0.55;
        vec3 env_refl=mix(cave_refl,mix(open_sky_refl,bank_canopy_refl,shelter*0.65),clamp(sky_open+shelter*0.35*(1.0-cave_enclosure),0.0,1.0));
        color=mix(color,env_refl,fresnel*0.52);
        if(sun_world_dir.y>0.01 && sky_open>0.02) {
            vec3 H=normalize(sun_world_dir+V);
            float spec=pow(max(dot(N,H),0.0),48.0);
            color+=sun_light_color*(spec*0.62*sky_open*sh_vis);
        }
        if(num_point_lights>0) {
            color+=total_lamp*(fresnel*0.28);
        }
        // Smooth optical Beer-Lambert alpha across viewing angles & vertical water faces so layered water blends cleanly
        float side_face=(abs(normal.y)<0.5)?0.82:1.0;
        out_alpha=clamp((0.66+fresnel*0.26)*side_face,0.54,0.92);
    }
    float fog=0.0;
    vec3 final_fog_color=sky_fog_color;
    if(unified_fog>0.5) {
        // Gentle filmic highlight shoulder roll-off above 0.86 so snow, sand & birch bark never clip to flat white
        vec3 hi_over=max(color-vec3(0.86),vec3(0.0));
        color=min(color,vec3(0.86))+hi_over/(vec3(1.0)+hi_over*4.5);

        if(fog_enabled>0.5) {
            float eff_d=distance_to_eye;
            float d_norm=clamp(eff_d/max(max_distance,1.0),0.0,1.0);
            // Never tint zero-sunlight subterranean rock walls with blue surface aerial haze!
            float sky_exposure=clamp(sunlight*2.2*(1.0-cave_enclosure*0.92),0.0,1.0);
            float aerial=smoothstep(0.18,0.90,d_norm)*0.24*sky_exposure;
            float horizon=smoothstep(0.84,0.992,d_norm);
            fog=clamp(aerial+horizon*(1.0-aerial),0.0,1.0);
            vec3 deep_cave_fog=vec3(0.007,0.008,0.011);
            final_fog_color=mix(deep_cave_fog,sky_fog_color,clamp(max(sunlight*1.8,1.0-cave_enclosure),0.0,1.0));
            if(fog>0.002 && sun_world_dir.y>-0.04 && sky_exposure>0.05) {
                float mie_align=pow(max(dot(normalize(world_rel_eye),sun_world_dir),0.0),6.0)*smoothstep(-0.04,0.16,sun_world_dir.y);
                final_fog_color=mix(final_fog_color,mix(final_fog_color,sun_light_color,0.38),mie_align*0.26*sky_exposure);
            }
        }
    } else if(fog_enabled>0.5) {
        fog=clamp((distance_to_eye-max_distance*0.5)/(max_distance*0.5),0.0,1.0)*0.8;
    }
    if(id==25) out_alpha=mix(out_alpha,1.0,fog);
    vec3 out_rgb=mix(color,final_fog_color,fog);
    if(abs(color_grade.x-1.0)+abs(color_grade.y-1.0)>0.002) {
        out_rgb=clamp((out_rgb*color_grade.x-0.5)*color_grade.y+0.5,0.0,1.0);
    }
    gl_FragColor=vec4(out_rgb,out_alpha);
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
uniform int cloud_mode;
uniform int cloud_layer;
uniform vec3 cloud_anchor;
uniform vec3 cloud_morph;
uniform vec3 cloud_slab;
uniform vec3 cloud_sun_dir;
uniform float cloud_opacity;
uniform vec3 cloud_lit_color;
uniform vec3 cloud_shade_color;
uniform vec3 cloud_fog_color;
uniform vec3 cloud_vox_eye;
uniform vec3 cloud_vox_anchor;
uniform sampler2D cloud_noise_tex;
uniform sampler2D cloud_scene_depth_tex;
uniform int cloud_has_scene_depth;
uniform int cloud_premult;
uniform vec4 cloud_viewport;
uniform vec3 cloud_proj_params;
uniform vec3 cloud_forward;
varying vec3 cloud_ray;

// Screen-space Interleaved Gradient Noise jitter:
float ign_jitter(vec2 pix) {
    return fract(52.9829189*fract(dot(pix,vec2(0.06711056,0.00583715))));
}

// Pre-baked 256x256 RGBA8 seamless LUT:
//   .rg = Value noise slice z and z+1 (offset +37, +17)
//   .ba = Inverted 3-octave Worley cellular FBM slice z and z+1 (offset +37, +17)
float vnoise2(vec2 p) {
    vec2 i=floor(p);
    vec2 f=p-i;
    f=f*f*(3.0-2.0*f);
    return texture2D(cloud_noise_tex,(i+f+0.5)*(1.0/256.0)).r;
}

float worley2(vec2 p) {
    return texture2D(cloud_noise_tex,p*(1.0/32.0)).b;
}

float vnoise3(vec3 p) {
    vec3 i=floor(p);
    vec3 f=p-i;
    f=f*f*(3.0-2.0*f);
    vec2 uv=(i.xy+vec2(37.0,17.0)*i.z)+f.xy;
    vec2 rg=texture2D(cloud_noise_tex,(uv+0.5)*(1.0/256.0)).rg;
    return mix(rg.x,rg.y,f.z);
}

// Single-tap 3D Perlin + 3D Cellular Worley in ONE texture2D fetch!
vec2 perlin_worley3(vec3 p) {
    vec3 i=floor(p);
    vec3 f=p-i;
    vec3 fs=f*f*(3.0-2.0*f);
    vec2 uv=(i.xy+vec2(37.0,17.0)*i.z)+fs.xy;
    vec4 rgba=texture2D(cloud_noise_tex,(uv+0.5)*(1.0/256.0));
    return vec2(mix(rgba.r,rgba.g,fs.z), mix(rgba.b,rgba.a,fs.z));
}

float eval_cumulus_cov_above(vec2 qxz, float min_val) {
    // Synoptic weather fronts + convective cloud streets + billowing meso-cells:
    vec2 warp=vec2(vnoise2(qxz*0.35+vec2(13.0,71.0)),vnoise2(qxz*0.35+vec2(91.0,29.0)))-0.5;
    vec2 wq=qxz+warp*0.55;
    float syn54=(vnoise2(wq*0.24+vec2(17.0,41.0))*0.56+vnoise2(wq*0.52+vec2(103.0,67.0))*0.44)*0.56;
    if(syn54+0.44<=min_val) return syn54;
    float s3=syn54+worley2(wq*5.5+vec2(11.0,37.0))*0.26;
    if(s3+0.18<=min_val) return s3;
    return s3+worley2(wq*12.0+cloud_morph.xy*0.6)*0.18;
}

// Hyper-realistic Nubis-style Perlin-Worley cumulus with crisp LCL dew-point base,
// wind-sheared convective cauliflower turrets & subtractive wispy edge erosion (NO snowbank blobs!):
float eval_realistic_cumulus_3d(vec3 p3, float h_frac, float raw_cov, bool detail_octaves) {
    float cov=smoothstep(0.41,0.75,raw_cov);
    if(cov<=0.002) return 0.0;

    // Convective turret height map + realistic upper-troposphere wind shear:
    vec2 shear_xz=p3.xz+vec2(0.22,-0.11)*(h_frac*h_frac);
    float turret_cell=worley2(shear_xz*9.0+vec2(29.0,83.0));
    float top_h=clamp(mix(0.24,0.98,smoothstep(0.06,0.84,cov))*(0.68+0.42*turret_cell),0.18,1.0);
    if(h_frac>=top_h) return 0.0;

    // Flat meteorological Lifting Condensation Level (LCL) base + anvil/turret taper:
    float base_cut=smoothstep(0.0,0.085,h_frac);
    float top_rel=h_frac/max(top_h,0.05);
    float top_cut=1.0-smoothstep(0.54,1.0,top_rel);
    // Slight anvil broadening in mature upper turrets, narrower wispy waist near edges:
    float profile=base_cut*top_cut*(0.88+0.18*smoothstep(0.15,0.65,top_rel));
    float base_shape=cov*profile;
    if(base_shape<=0.003) return 0.0;

    vec3 sp=vec3(shear_xz.x,p3.y*1.15,shear_xz.y);
    vec2 pw0=perlin_worley3(sp*2.6+vec3(11.0,7.0,29.0));
    vec2 pw1=perlin_worley3(sp*6.2+cloud_morph*0.65);

    // Hybrid Perlin-Worley core billow (cauliflower domes with sharp crevices, never smooth pillows):
    float billow=mix(pw0.x,pw0.y,0.66)*0.60+pw1.y*0.40;
    // Remap base_shape by billow (Nubis dimensional profile remap):
    float d_core=clamp((base_shape-(1.0-billow)*mix(0.24,0.52,top_rel))/max(0.28,billow*0.75),0.0,1.0);
    if(d_core<=0.002) return 0.0;

    if(!detail_octaves) {
        return clamp(d_core*1.12,0.0,1.0);
    }

    // High-frequency subtractive Worley + curl turbulence tears edges into airy wisps & tendrils:
    vec2 det0=perlin_worley3(sp*14.5-cloud_morph*0.9+vec3(71.0,37.0,83.0));
    vec2 det1=perlin_worley3(sp*31.0+vec3(19.0,113.0,59.0));
    float wispy_fbm=det0.y*0.62+mix(det1.x,det1.y,0.55)*0.38;
    // Stronger wispy erosion at thin peripheral edges & bases, preserving dense cauliflower cores:
    float edge_factor=1.0-smoothstep(0.08,0.58,d_core);
    float erode=(1.0-wispy_fbm)*mix(0.14,0.44,edge_factor)*mix(0.82,1.18,h_frac);
    return clamp((d_core-erode)*1.38,0.0,1.0);
}

// High-altitude Cirrus fibratus / uncinus streaks & delicate Cirrocumulus ripples (2,650-2,880 m):
float eval_realistic_cirrus_3d(vec3 p3, float h_frac) {
    vec2 qxz=p3.xz;
    // Jet-stream flow curl distortion for authentic mare's-tail cirrus filaments:
    float stream_curl=vnoise2(qxz*0.32+vec2(47.0,139.0))-0.5;
    vec2 aniso=vec2(qxz.x*0.55+qxz.y*0.22+stream_curl*1.35+h_frac*0.42,
                    qxz.y*2.35-qxz.x*0.45+stream_curl*0.55);
    float band=vnoise2(qxz*0.22+vec2(149.0,97.0));
    float patch_mask=smoothstep(0.47,0.78,band);
    if(patch_mask<=0.003) return 0.0;

    float v_env=smoothstep(0.0,0.28,h_frac)*(1.0-smoothstep(0.58,1.0,h_frac));
    if(v_env<=0.003) return 0.0;

    float streaks=vnoise2(aniso*1.35+vec2(31.0,157.0))*0.56+
                  vnoise2(aniso*3.40+cloud_morph.xy*0.35)*0.44;
    float mackerel=worley2(qxz*16.0+vec2(stream_curl*4.0,19.0));
    float fiber=mix(streaks,streaks*0.72+mackerel*0.28,smoothstep(0.55,0.85,band));
    float wisps=smoothstep(0.44,0.80,fiber);
    return clamp(patch_mask*wisps*v_env*0.66,0.0,0.52);
}

// Drifting continuous cloud density field sampled at stationary 3D world-voxel centers (Mode 2: Balanced):
float eval_voxel_cloud_field(vec3 p3, float h_frac) {
    float raw_cov=eval_cumulus_cov_above(p3.xz,0.40);
    if(raw_cov<=0.40) return 0.0;
    float cov=smoothstep(0.40,0.72,raw_cov);
    float dome=worley2(p3.xz*6.5+vec2(23.0,61.0));
    float top_h=clamp(mix(0.30,0.96,cov)*(0.76+0.30*dome),0.20,1.0);
    if(h_frac>=top_h) return 0.0;
    float v_prof=smoothstep(0.0,0.06,h_frac)*(1.0-smoothstep(top_h*0.52,top_h,h_frac));
    vec2 pw=perlin_worley3(p3*2.8+cloud_morph*0.35);
    float body=cov*v_prof-(1.0-mix(pw.x,pw.y,0.58))*0.14;
    return clamp(body*1.85,0.0,1.0);
}

float hg_phase(float cos_theta, float g) {
    float g2=g*g;
    float denom=max(1.0+g2-2.0*g*cos_theta,1e-3);
    return (1.0-g2)/pow(denom,1.5);
}

void main() {
    if(cloud_mode<=0) discard;
    float rlen=length(cloud_ray);
    if(rlen<1e-4) discard;
    vec3 rd=cloud_ray/rlen;
    float dy_bot=cloud_slab.x;
    float dy_top=cloud_slab.y;
    float slab_h=max(dy_top-dy_bot,1.0);
    float max_ext=max(cloud_slab.z,1000.0);
    float inv_scale=1.0/4800.0;

    // Scene depth reconstruction for accurate mountain/water occlusion:
    bool has_terrain_hit=false;
    float t_scene=1.0e12;
    float terrain_fog_tail=0.0;
    if(cloud_has_scene_depth!=0) {
        vec2 depth_uv=clamp((gl_FragCoord.xy-cloud_viewport.xy)*cloud_viewport.zw,vec2(0.0),vec2(1.0));
        float hw_z=texture2D(cloud_scene_depth_tex,depth_uv).r;
        if(hw_z<0.999992) {
            float z_near=cloud_proj_params.x;
            float z_far=cloud_proj_params.y;
            float fog_max=max(cloud_proj_params.z,256.0);
            float z_fwd=(z_far*z_near)/max(z_far-hw_z*(z_far-z_near),1e-5);
            t_scene=z_fwd/max(dot(rd,cloud_forward),1e-4);
            has_terrain_hit=true;
            float scene_horiz=length(rd.xz)*t_scene;
            terrain_fog_tail=smoothstep(0.84,0.992,scene_horiz/fog_max);
        }
    }

    // =========================================================================
    // MODE 1: FAST (Single-Sample 2D Texture Plane)
    // =========================================================================
    if(cloud_mode==1) {
        if(cloud_layer!=0) discard;
        float dy_plane=dy_bot+220.0;
        if(abs(rd.y)<0.004) discard;
        float t_hit=dy_plane/rd.y;
        if(t_hit<=0.5 || t_hit>=max_ext*1.08) discard;
        if(has_terrain_hit && terrain_fog_tail<=0.02 && t_scene<=t_hit) discard;

        vec2 hit_xz=rd.xz*t_hit;
        float horiz_d=length(hit_xz);
        float horizon_fade=1.0-smoothstep(0.48,0.96,horiz_d/max_ext);
        if(horizon_fade<=0.004) discard;

        // Crisp stylized 2D cloud texture texels (quantized 2D sheet with soft anti-aliased edge):
        vec2 uv_q=cloud_anchor.xz+hit_xz*inv_scale;
        vec2 texel_grid=floor(uv_q*24.0+0.5)/24.0;
        float raw2d=eval_cumulus_cov_above(mix(texel_grid,uv_q,0.25),0.44);
        float alpha2d=smoothstep(0.46,0.62,raw2d)*0.84*cloud_opacity*horizon_fade;
        if(has_terrain_hit && t_scene<=t_hit) alpha2d*=terrain_fog_tail;
        if(alpha2d<=0.004) discard;

        // Subtle 2D directional sun bevel across the 2D texture:
        float raw_sun=eval_cumulus_cov_above(texel_grid+cloud_sun_dir.xz*0.035,0.40);
        float sun_edge=clamp(0.68+0.42*(raw2d-raw_sun)*4.5,0.28,1.05);
        vec3 col2d=mix(cloud_shade_color,cloud_lit_color,sun_edge);
        float aerial2d=smoothstep(0.16,0.92,horiz_d/max_ext)*0.70;
        vec3 out2d=mix(col2d,cloud_fog_color,aerial2d);
        gl_FragColor=(cloud_premult!=0)?vec4(out2d*alpha2d,alpha2d):vec4(out2d,alpha2d);
        return;
    }
)GLSL"
R"GLSL(
    // Ray-slab intersection for 3D modes (Mode 2 & Mode 3):
    float t0=0.0;
    float t1=0.0;
    if(dy_bot>0.0) {
        if(rd.y<=0.004) discard;
        t0=dy_bot/rd.y;
        t1=dy_top/rd.y;
    } else if(dy_top<0.0) {
        if(rd.y>=-0.004) discard;
        t0=dy_top/rd.y;
        t1=dy_bot/rd.y;
    } else {
        t0=0.0;
        if(rd.y>0.003) t1=dy_top/rd.y;
        else if(rd.y<-0.003) t1=dy_bot/rd.y;
        else t1=slab_h*7.5;
    }

    t0=max(t0,0.0);
    if(t0>=max_ext*1.12) discard;
    float march_cap=slab_h*((cloud_layer==0)?7.8:5.2);
    t1=min(t1,min(t0+march_cap,max_ext*1.18));
    if(has_terrain_hit) {
        if(terrain_fog_tail<=0.01) {
            if(t_scene<=t0+0.5) discard;
            t1=min(t1,t_scene);
        } else if(t_scene<=t0+0.5 && terrain_fog_tail<0.02) {
            discard;
        }
    }
    float span=t1-t0;
    if(span<=1.0) discard;

    // =========================================================================
    // MODE 2: BALANCED (3D Volumetric Static-World Voxels — Motion via Opacity!)
    // =========================================================================
    if(cloud_mode==2) {
        if(cloud_layer!=0) discard;
        // Coarse sky clear cull along the segment:
        float total_qxz=length(rd.xz)*(span*inv_scale);
        vec2 qa=cloud_anchor.xz+rd.xz*((t0+0.22*span)*inv_scale);
        vec2 qb=cloud_anchor.xz+rd.xz*((t0+0.52*span)*inv_scale);
        vec2 qc=cloud_anchor.xz+rd.xz*((t0+0.82*span)*inv_scale);
        float c_thr=0.39-0.68*total_qxz;
        if(max(eval_cumulus_cov_above(qa,c_thr),
           max(eval_cumulus_cov_above(qb,c_thr),eval_cumulus_cov_above(qc,c_thr)))<c_thr) {
            discard;
        }

        // Stationary world-locked 3D macro-voxel grid (320 x 240 x 320 voxels = 32 x 24 x 32 m):
        // Voxels NEVER translate in space; wind drifts the density field through them, smoothly
        // modulating each stationary voxel's opacity!
        vec3 vox_size=vec3(320.0,240.0,320.0);
        vec3 inv_vox=vec3(1.0/320.0,1.0/240.0,1.0/320.0);
        float n_layers_y=floor(slab_h/240.0+0.5);

        vec3 p_entry=cloud_vox_eye+rd*(t0+0.25);
        vec3 cell=floor(p_entry*inv_vox);
        vec3 step_dir=vec3(rd.x>=0.0?1.0:-1.0, rd.y>=0.0?1.0:-1.0, rd.z>=0.0?1.0:-1.0);
        vec3 safe_rd=vec3(
            abs(rd.x)>1e-5?rd.x:(rd.x>=0.0?1e-5:-1e-5),
            abs(rd.y)>1e-5?rd.y:(rd.y>=0.0?1e-5:-1e-5),
            abs(rd.z)>1e-5?rd.z:(rd.z>=0.0?1e-5:-1e-5)
        );
        vec3 next_bound=(cell+max(step_dir,vec3(0.0)))*vox_size;
        vec3 t_max=(t0+0.25)+(next_bound-p_entry)/safe_rd;
        vec3 t_delta=vox_size/abs(safe_rd);

        // Determine initial entry face normal:
        vec3 face_n=vec3(0.0, rd.y>=0.0?-1.0:1.0, 0.0);
        if(t0<=0.01) {
            vec3 local_f=fract(p_entry*inv_vox);
            vec3 d_edge=min(local_f,1.0-local_f);
            if(d_edge.x<d_edge.y && d_edge.x<d_edge.z) face_n=vec3(-step_dir.x,0.0,0.0);
            else if(d_edge.z<d_edge.y) face_n=vec3(0.0,0.0,-step_dir.z);
        }

        vec3 accum_v=vec3(0.0);
        float trans_v=1.0;
        float w_sum_v=0.0;
        float avg_h_v=0.0;
        float t_cur=t0+0.25;
        float prev_dens=0.0;
        if(t0<=0.01 && cell.y>=0.0 && cell.y<n_layers_y) {
            float h_init=clamp((cell.y+0.5)/max(n_layers_y,1.0),0.0,1.0);
            prev_dens=smoothstep(0.02,0.56,eval_voxel_cloud_field(cloud_vox_anchor+((cell+0.5)*vox_size)*inv_scale,h_init));
        }

        float cos_sun_v=dot(rd,cloud_sun_dir);
        float phase_v=mix(hg_phase(cos_sun_v,0.45),hg_phase(cos_sun_v,-0.18),0.32)*0.12;

        for(int step_i=0;step_i<48;++step_i) {
            if(t_cur>=t1 || trans_v<0.015) break;
            float t_next=min(t_max.x,min(t_max.y,t_max.z));
            float seg_end=min(t_next,t1);
            float seg_len=max(seg_end-t_cur,0.0);

            if(cell.y>=0.0 && cell.y<n_layers_y && seg_len>0.25) {
                float t_mid=0.5*(t_cur+seg_end);
                float horiz_mid=length(rd.xz)*t_mid;
                float dist_smooth=smoothstep(0.24,0.80,horiz_mid/max_ext)*0.72;

                float h_cell=clamp((cell.y+0.5)/max(n_layers_y,1.0),0.0,1.0);
                vec3 cell_center=(cell+0.5)*vox_size;
                vec3 p_mid=cloud_vox_eye+rd*t_mid;
                float h_cont=clamp((p_mid.y-(cloud_vox_eye.y+dy_bot))/slab_h,0.0,1.0);
                vec3 q_cell=cloud_vox_anchor+mix(cell_center,p_mid,dist_smooth)*inv_scale;
                float h_eval=mix(h_cell,h_cont,dist_smooth);
                float dens_v=eval_voxel_cloud_field(q_cell,h_eval);

                float terr_w=1.0;
                if(has_terrain_hit) {
                    float cd=t_scene-t_mid;
                    terr_w=(cd<=0.0)?terrain_fog_tail:mix(smoothstep(0.0,140.0,cd),1.0,terrain_fog_tail);
                }
                dens_v*=terr_w;
                float eff_dens=smoothstep(0.02,0.56,dens_v);

                if(eff_dens>0.004) {
                    // Exact Beer-Lambert optical attenuation proportional to true segment length:
                    // eliminates diagonal/concentric grid-plane streaks on grazing corner intersections!
                    float vox_alpha=clamp(1.0-exp(-eff_dens*(seg_len*(1.0/195.0))),0.0,0.94);

                    // Check neighbor voxel above for soft translucent cloud roof occlusion:
                    float up_h=clamp(h_eval+240.0/slab_h,0.0,1.0);
                    float up_dens=(cell.y+1.0<n_layers_y)
                        ?eval_voxel_cloud_field(q_cell+vec3(0.0,240.0*inv_scale,0.0),up_h):0.0;
                    float sun_occ=1.0-0.22*smoothstep(0.08,0.62,up_dens);

                    // Apply sculpted cubic face bevel ONLY on exterior air->cloud shell transitions,
                    // keeping cloud interiors smoothly unified without internal venetian-blind walls!
                    float boundary_w=clamp((eff_dens-prev_dens*0.92)*3.4,0.0,1.0)*(1.0-dist_smooth*0.75);
                    float raw_face=0.92;
                    if(face_n.y>0.5) raw_face=1.03;
                    else if(face_n.y<-0.5) raw_face=0.84;
                    else if(abs(face_n.x)>0.5) raw_face=0.95;
                    else raw_face=0.90;
                    float face_dir=mix(0.95,raw_face,boundary_w);
                    float n_sun=max(dot(face_n,cloud_sun_dir),0.0)*0.15*boundary_w;
                    float shade_t=clamp((0.70+0.32*h_eval+n_sun+phase_v)*face_dir*sun_occ,0.46,1.06);

                    vec3 vox_col=mix(cloud_shade_color,cloud_lit_color,clamp(shade_t,0.0,1.0));
                    if(shade_t>1.0) vox_col+=cloud_lit_color*(shade_t-1.0)*0.32;

                    float w_v=trans_v*vox_alpha;
                    accum_v+=vox_col*w_v;
                    avg_h_v+=horiz_mid*w_v;
                    w_sum_v+=w_v;
                    trans_v*=(1.0-vox_alpha);
                }
                prev_dens=eff_dens;
            } else if(seg_len>0.25) {
                prev_dens=0.0;
            }

            t_cur=t_next;
            if(t_max.x<=t_max.y && t_max.x<=t_max.z) {
                cell.x+=step_dir.x;
                t_max.x+=t_delta.x;
                face_n=vec3(-step_dir.x,0.0,0.0);
            } else if(t_max.y<=t_max.z) {
                cell.y+=step_dir.y;
                t_max.y+=t_delta.y;
                face_n=vec3(0.0,-step_dir.y,0.0);
            } else {
                cell.z+=step_dir.z;
                t_max.z+=t_delta.z;
                face_n=vec3(0.0,0.0,-step_dir.z);
            }
        }

        float raw_a_v=(1.0-trans_v)*cloud_opacity;
        if(raw_a_v<0.003 || w_sum_v<=1e-5) discard;
        vec3 body_v=accum_v/w_sum_v;
        float mean_d_v=clamp((avg_h_v/w_sum_v)/max_ext,0.0,1.0);
        float h_fade_v=1.0-smoothstep(0.50,0.97,mean_d_v);
        float final_a_v=raw_a_v*h_fade_v;
        if(final_a_v<0.003) discard;
        float aerial_v=smoothstep(0.18,0.94,mean_d_v)*0.72;
        vec3 out_v=mix(body_v,cloud_fog_color,aerial_v);
        gl_FragColor=(cloud_premult!=0)?vec4(out_v*final_a_v,final_a_v):vec4(out_v,final_a_v);
        return;
    }

    // =========================================================================
    // MODE 3: FANCY (Hyper-Realistic Perlin-Worley Multi-Scattering Clouds)
    // =========================================================================
    float total_qxz=length(rd.xz)*(span*inv_scale);
    vec2 q_a=cloud_anchor.xz+rd.xz*((t0+0.20*span)*inv_scale);
    vec2 q_b=cloud_anchor.xz+rd.xz*((t0+0.50*span)*inv_scale);
    vec2 q_c=cloud_anchor.xz+rd.xz*((t0+0.80*span)*inv_scale);
    if(cloud_layer==0) {
        float c_thr=0.39-0.68*total_qxz;
        float max_c=eval_cumulus_cov_above(q_a,c_thr);
        if(max_c<c_thr) max_c=max(max_c,eval_cumulus_cov_above(q_b,c_thr));
        if(max_c<c_thr) max_c=max(max_c,eval_cumulus_cov_above(q_c,c_thr));
        if(max_c<c_thr) discard;
    } else {
        float max_h=max(vnoise2(q_a*0.22+vec2(149.0,97.0)),
                    max(vnoise2(q_b*0.22+vec2(149.0,97.0)),vnoise2(q_c*0.22+vec2(149.0,97.0))));
        if(max_h<0.45-0.25*total_qxz) discard;
    }

    float jitter=ign_jitter(floor(gl_FragCoord.xy));
    float elev=smoothstep(0.14,0.82,abs(rd.y));
    int steps=(cloud_layer==0)?int(mix(16.0,10.0,elev)+0.5):int(mix(6.0,4.0,elev)+0.5);
    float dt=span/float(steps);
    float cos_sun=dot(rd,cloud_sun_dir);

    // Physical dual-lobe Mie scattering (intense forward silver-lining + soft opposition glory):
    float mie_fwd=hg_phase(cos_sun,0.65);
    float mie_back=hg_phase(cos_sun,-0.28);
    float phase=mix(mie_fwd,mie_back,0.30);
    float silver_lining=clamp(mie_fwd*0.22,0.0,1.45);
    float phase_energy=clamp(0.86+phase*0.28,0.78,1.65);

    vec3 accum_rgb=vec3(0.0);
    float trans=1.0;
    float avg_horiz=0.0;
    float weight_sum=0.0;

    float sigma_k=(cloud_layer==0)?0.00145:0.00085;
    // Two-scale solar shadow raymarch (fine cauliflower crease + analytic deep convective tower shadow):
    vec3 sun_step_near=cloud_sun_dir*(slab_h*0.16);
    vec3 sun_step_far =cloud_sun_dir*(slab_h*0.52);
    vec3 sun_q_near=sun_step_near*inv_scale;
    vec3 sun_q_far =sun_step_far*inv_scale;

    for(int i=0;i<16;++i) {
        if(i>=steps || trans<0.015) break;
        float t=t0+(float(i)+jitter)*dt;
        float terrain_atten=1.0;
        if(has_terrain_hit) {
            float clear_d=t_scene-t;
            if(clear_d<=0.0) {
                terrain_atten=terrain_fog_tail;
                if(terrain_atten<=0.01) break;
            } else {
                float contact_soft=smoothstep(0.0,160.0,clear_d);
                terrain_atten=mix(contact_soft,1.0,terrain_fog_tail);
            }
        }

        vec3 rel=rd*t;
        float h_frac=clamp((rel.y-dy_bot)/slab_h,0.0,1.0);
        vec3 p3=cloud_anchor+rel*inv_scale;

        float dens=0.0;
        if(cloud_layer==0) {
            float raw_cov=eval_cumulus_cov_above(p3.xz,0.41);
            if(raw_cov>0.41) {
                dens=eval_realistic_cumulus_3d(p3,h_frac,raw_cov,trans>0.08);
            }
        } else {
            dens=eval_realistic_cirrus_3d(p3,h_frac);
        }
        dens*=terrain_atten;

        if(dens>0.002) {
            vec3 c_step;
            if(cloud_layer==0) {
                float h_sn=(rel.y+sun_step_near.y-dy_bot)/slab_h;
                float d_sn=0.0;
                if(h_sn>0.0 && h_sn<1.0) {
                    vec3 pn=p3+sun_q_near;
                    float rc_n=eval_cumulus_cov_above(pn.xz,0.41);
                    if(rc_n>0.41) {
                        d_sn=(trans>0.12)
                            ?eval_realistic_cumulus_3d(pn,h_sn,rc_n,false)
                            :clamp((rc_n-0.41)*1.75*sin(h_sn*3.14159),0.0,0.92);
                    }
                }
                float h_sf=(rel.y+sun_step_far.y-dy_bot)/slab_h;
                float d_sf=0.0;
                if(h_sf>0.0 && h_sf<1.0) {
                    vec3 pf=p3+sun_q_far;
                    float rc_f=eval_cumulus_cov_above(pf.xz,0.41);
                    if(rc_f>0.41) d_sf=clamp((rc_f-0.41)*1.65*sin(h_sf*3.14159),0.0,0.88);
                }
                float tau_sun=d_sn*1.15+d_sf*1.55;

                // 3-octave physical multiple-scattering energy integral (high water-droplet albedo ~0.9999):
                float ms0=exp(-tau_sun*1.15);
                float ms1=exp(-tau_sun*0.34)*0.72;
                float ms2=exp(-tau_sun*0.10)*0.42;
                float sun_energy=clamp((ms0+ms1+ms2)*0.62,0.0,1.18);

                // Subtle powder-sugar effect on sunlit billowing domes, softened on forward-lit rims:
                float powder=mix(1.0-0.24*exp(-dens*3.4),1.0,clamp(cos_sun*0.5+0.5,0.0,1.0));

                // Sky dome zenith bounce + warm ground earthshine on flat cloud bases:
                float sky_bounce=smoothstep(0.02,0.78,h_frac);
                float earth_bounce=(1.0-smoothstep(0.0,0.36,h_frac))*0.24;
                vec3 deep_amb=mix(cloud_shade_color*0.94,mix(cloud_shade_color,cloud_fog_color,0.25),earth_bounce);
                vec3 amb_col=mix(deep_amb,mix(cloud_shade_color,cloud_lit_color,0.72),sky_bounce);

                float direct_mix=clamp(sun_energy*powder*phase_energy,0.0,1.15);
                c_step=mix(amb_col,cloud_lit_color,clamp(direct_mix*0.85+sky_bounce*0.18,0.0,1.0));
                // Luminous Mie silver lining along thin backlit cloud edges:
                c_step+=cloud_lit_color*(silver_lining*exp(-tau_sun*0.95)*(1.0-0.45*dens)*0.28);
                c_step=clamp(c_step,vec3(0.0),vec3(1.0));
            } else {
                float lit_hi=clamp(0.68+0.30*h_frac+0.22*silver_lining,0.0,1.12);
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
    if(raw_alpha<0.003 || weight_sum<=1e-5) discard;
    vec3 body=accum_rgb/weight_sum;
    float mean_d=clamp((avg_horiz/weight_sum)/max_ext,0.0,1.0);
    float horizon_fade=1.0-smoothstep(0.52,0.98,mean_d);
    float final_alpha=raw_alpha*horizon_fade;
    if(final_alpha<0.003) discard;
    float aerial=smoothstep(0.18,0.94,mean_d)*((cloud_layer==0)?0.72:0.52);
    vec3 out_col=mix(body,cloud_fog_color,aerial);
    gl_FragColor=(cloud_premult!=0)?vec4(out_col*final_alpha,final_alpha):vec4(out_col,final_alpha);
}
)GLSL";

static constexpr const char* gl_cloud_upsample_vert=R"GLSL(
#version 120
varying vec2 v_uv;
void main() {
    gl_Position=vec4(gl_Vertex.xy,0.0,1.0);
    v_uv=gl_Vertex.xy*0.5+0.5;
}
)GLSL";

static constexpr const char* gl_cloud_upsample_frag=R"GLSL(
#version 120
uniform sampler2D cloud_low_tex;
uniform sampler2D cloud_scene_depth_tex;
uniform vec3 low_texel_size;
uniform int has_scene_depth;
varying vec2 v_uv;
void main() {
    if(has_scene_depth==0) {
        vec4 c=texture2D(cloud_low_tex,v_uv);
        if(c.a<0.002) discard;
        gl_FragColor=c;
        return;
    }
    vec2 ts=low_texel_size.xy;
    float z_ref=texture2D(cloud_scene_depth_tex,v_uv).r;
    float ref_sky=(z_ref>=0.999985)?1.0:0.0;
    vec2 g=v_uv/ts-0.5;
    vec2 base=(floor(g)+0.5)*ts;
    vec2 f=fract(g);
    vec2 uv00=clamp(base,ts*0.5,vec2(1.0)-ts*0.5);
    vec2 uv10=clamp(base+vec2(ts.x,0.0),ts*0.5,vec2(1.0)-ts*0.5);
    vec2 uv01=clamp(base+vec2(0.0,ts.y),ts*0.5,vec2(1.0)-ts*0.5);
    vec2 uv11=clamp(base+ts,ts*0.5,vec2(1.0)-ts*0.5);

    float z00=texture2D(cloud_scene_depth_tex,uv00).r;
    float z10=texture2D(cloud_scene_depth_tex,uv10).r;
    float z01=texture2D(cloud_scene_depth_tex,uv01).r;
    float z11=texture2D(cloud_scene_depth_tex,uv11).r;

    float d_max=max(max(abs(z00-z_ref),abs(z10-z_ref)),max(abs(z01-z_ref),abs(z11-z_ref)));
    if(d_max<0.00025) {
        vec4 c=texture2D(cloud_low_tex,v_uv);
        if(c.a<0.002) discard;
        gl_FragColor=c;
        return;
    }

    float s00=(z00>=0.999985)?1.0:0.0;
    float s10=(z10>=0.999985)?1.0:0.0;
    float s01=(z01>=0.999985)?1.0:0.0;
    float s11=(z11>=0.999985)?1.0:0.0;

    float w00=(1.0-f.x)*(1.0-f.y)*mix(0.015,1.0,1.0-abs(s00-ref_sky))*exp(-abs(z00-z_ref)*600.0);
    float w10=f.x*(1.0-f.y)*mix(0.015,1.0,1.0-abs(s10-ref_sky))*exp(-abs(z10-z_ref)*600.0);
    float w01=(1.0-f.x)*f.y*mix(0.015,1.0,1.0-abs(s01-ref_sky))*exp(-abs(z01-z_ref)*600.0);
    float w11=f.x*f.y*mix(0.015,1.0,1.0-abs(s11-ref_sky))*exp(-abs(z11-z_ref)*600.0);
    float wsum=w00+w10+w01+w11;

    vec4 c00=texture2D(cloud_low_tex,uv00);
    vec4 c10=texture2D(cloud_low_tex,uv10);
    vec4 c01=texture2D(cloud_low_tex,uv01);
    vec4 c11=texture2D(cloud_low_tex,uv11);
    vec4 res=(wsum>1.0e-5)?((c00*w00+c10*w10+c01*w01+c11*w11)/wsum):texture2D(cloud_low_tex,v_uv);
    if(res.a<0.002) discard;
    gl_FragColor=res;
}
)GLSL";
