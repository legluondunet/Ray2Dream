// Geometry shading (WP2.3 steps 3 to 5).
//
// Depth is written here rather than interpolated, because the hardware's depth is 1/w and Vulkan's
// depth range is not: the logarithm spreads 1/w over the available precision the way the PowerVR
// does. Writing gl_FragDepth costs early-Z, which is the trade Flycast makes too.
//
// How the texture and the vertex colour combine is the TSP word's shading instruction. The four
// modes are the hardware's: "decal" means the texture replaces the colour, "modulate" means it
// multiplies it, and the two "alpha" variants also use the vertex colour's alpha.
#version 450

layout(push_constant) uniform Push {
    vec2 scale;
    vec2 offset;
    int mode;         // bit 0-1 shading instruction, 2 textured, 3 ignore texture alpha,
                      // 4 offset colour, 5 alpha test, 6 use alpha
    float alpha_ref;
    uint sequence;
    uint factors;
    uint width;
}
push;

layout(set = 0, binding = 0) uniform sampler2D tex;
layout(std140,set=1,binding=0) uniform Fog {
    vec4 table_colour;
    vec4 vertex_colour;
    vec4 params;
    uvec4 entries[32];
    vec4 shadow_params;
    vec4 shadow_origin;
    vec4 shadow_groups[64];
    vec4 shadow_triangles[768];
} fog;
float fog_coefficient(float inv_w) {
    float z=clamp(fog.params.x*inv_w,1.0,255.9999);
    float e=floor(log2(z));
    float m=z*16.0/exp2(e)-16.0;
    uint idx=uint(clamp(floor(m)+16.0*e,0.0,127.0));
    uint word=fog.entries[idx/4u][idx%4u];
    return mix(float((word>>8)&255u),float(word&255u),fract(m))/255.0;
}

layout(location = 0) in vec4 v_base;
layout(location = 1) in vec4 v_offset;
layout(location = 2) in vec3 v_uv;

layout(input_attachment_index=0,set=2,binding=2) uniform subpassInput depth_input;
layout(std430,set=2,binding=0) buffer Counts { uint counts[]; };
// std430 stride: 12 bytes. Order in bits 31..6, blend factors in bits 5..0.
struct Fragment { float depth; uint order_factors; uint colour; };
layout(std430,set=2,binding=1) buffer Fragments { Fragment fragments[]; };
const uint K=16u;

// Depth-aware intensity shadow volumes, evaluated per receiver fragment.
float shadow_edge(vec3 a,vec3 b,vec2 p) { return (b.x-a.x)*(p.y-a.y)-(b.y-a.y)*(p.x-a.x); }
bool shadow_inside(float e,vec3 a,vec3 b) { return e>0.0 || (e==0.0 && (b.y<a.y || (b.y==a.y && b.x>a.x))); }
bool in_shadow(float inv_w) {
    vec2 p=gl_FragCoord.xy*fog.shadow_params.zw+fog.shadow_origin.xy;
    int list=(push.mode&1024)!=0?3:1;
    bool result=false;
    for(int g=0;g<int(fog.shadow_params.x);++g) {
        vec4 m=fog.shadow_groups[g*2],bounds=fog.shadow_groups[g*2+1];
        if(int(m.z)!=list || any(lessThan(p,bounds.xy)) || any(greaterThan(p,bounds.zw)))continue;
        bool parity=false;
        for(int i=int(m.x);i<int(m.x+m.y);++i) {
            vec3 a=fog.shadow_triangles[3*i].xyz,b=fog.shadow_triangles[3*i+1].xyz,c=fog.shadow_triangles[3*i+2].xyz;
            // Reject triangles whose screen-space bounds cannot cover this fragment.
            // A one-guest-pixel guard keeps borderline floating-point cases on the
            // original edge-test path. No change to parity, depth or winding.
            vec2 lo=min(a.xy,min(b.xy,c.xy))-vec2(1.0);
            vec2 hi=max(a.xy,max(b.xy,c.xy))+vec2(1.0);
            if(any(lessThan(p,lo)) || any(greaterThan(p,hi)))continue;
            float area=shadow_edge(a,b,c.xy); if(area==0.0)continue;
            if(area<0.0){vec3 q=b;b=c;c=q;area=-area;}
            float ea=shadow_edge(b,c,p),eb=shadow_edge(c,a,p),ec=shadow_edge(a,b,p);
            if(shadow_inside(ea,b,c)&&shadow_inside(eb,c,a)&&shadow_inside(ec,a,b)&&
                (ea*a.z+eb*b.z+ec*c.z)/area>inv_w)parity=!parity;
        }
        if(int(m.w)==1)result=result||parity;else result=result&&!parity;
    }
    return result;
}

void main() {
    const float inv_w = v_uv.z;
    vec4 base = v_base / inv_w;
    vec4 offset_colour = v_offset / inv_w;
    bool bump = (push.mode & 2048) != 0;
    if((push.mode&512)!=0 && in_shadow(inv_w)) {
        base.rgb*=fog.shadow_params.y;
        if (!bump) offset_colour.rgb*=fog.shadow_params.y;
    }
    // "Use alpha" clear means the surface is opaque however its colours are encoded: the vertex
    // alpha is data for something else and must not reach the blender. Crazy Taxi's title logo is
    // in the translucent list with this clear on every polygon, and honouring the alpha instead
    // blends the whole logo into the background.
    if ((push.mode & 64) == 0)
        base.a = 1.0;
    int fog_mode=(push.mode>>7)&3;
    bool fog_enabled=fog.params.y>0.5;
    if(fog_enabled && fog_mode==3)
        base=vec4(fog.table_colour.rgb,fog_coefficient(inv_w));
    vec4 colour = base;

    if ((push.mode & 4) != 0) {
        vec4 texel = texture(tex, v_uv.xy / inv_w);
        if (bump) {
            // PVR S/R spherical normal angles and offset K1/K2/K3/Q.
            const float pi = 3.141592653589793;
            float s = (pi * 0.5) * dot(texel.ar, vec2(240.0,15.0)) / 255.0;
            float r = (pi * 2.0) * dot(texel.gb, vec2(240.0,15.0)) / 255.0;
            float light = offset_colour.a + offset_colour.r * sin(s)
                + offset_colour.g * cos(s) * cos(r - 2.0*pi*offset_colour.b);
            texel = vec4(1.0,1.0,1.0,clamp(light,0.0,1.0));
        } else if ((push.mode & 8) != 0) {
            texel.a = 1.0;
        }
        const int shading = push.mode & 3;
        if (shading == 0) {  // decal
            colour = vec4(texel.rgb, texel.a);
        } else if (shading == 1) {  // modulate
            colour = vec4(texel.rgb * base.rgb, texel.a);
        } else if (shading == 2) {  // decal, blended by the texture's alpha
            colour = vec4(mix(base.rgb, texel.rgb, texel.a), base.a);
        } else {  // modulate, alphas multiplied
            colour = vec4(texel.rgb * base.rgb, texel.a * base.a);
        }
    }
    if (!bump && (push.mode & 16) != 0)
        colour.rgb += offset_colour.rgb;

    if(fog_enabled && fog_mode==0)
        colour.rgb=mix(colour.rgb,fog.table_colour.rgb,fog_coefficient(inv_w));
    if(fog_enabled && fog_mode==1 && (push.mode&16)!=0 && !bump)
        colour.rgb=mix(colour.rgb,fog.vertex_colour.rgb,clamp(offset_colour.a,0.0,1.0));

    // Punch-through polygons are opaque geometry with holes in it: the hardware keeps or discards
    // a pixel outright rather than blending, so the list can be drawn with depth writes on and in
    // any order. Anything at or below the threshold is not drawn at all.
    if ((push.mode & 32) != 0 && colour.a < push.alpha_ref)
        discard;

    const float w = 100000.0 * inv_w;
    float depth=log2(1.0 + max(w, -0.999999)) / 34.0;
    // Manual compare before side effects: late fixed-function tests cannot undo SSBO stores.
    if (isnan(depth) || isinf(depth) || depth < subpassLoad(depth_input).r) discard;
    uint pixel=uint(gl_FragCoord.y)*push.width+uint(gl_FragCoord.x);
    uint primitive=uint(gl_PrimitiveID);
    if(push.sequence>=0x04000000u || primitive>=0x04000000u-push.sequence) {
        atomicOr(counts[0],1u); return;
    }
    uint slot=atomicAdd(counts[pixel+1u],1u);
    if(slot>=K) { atomicOr(counts[0],1u); return; }
    fragments[pixel*K+slot]=Fragment(depth,((push.sequence+primitive)<<6u)|(push.factors&63u),packUnorm4x8(clamp(colour,0.0,1.0)));
}
