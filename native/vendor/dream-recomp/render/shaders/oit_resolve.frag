#version 450
layout(push_constant) uniform Push {vec2 scale;vec2 offset;int mode;float alpha_ref;uint sequence;uint factors;uint width;} push;
layout(input_attachment_index=0,set=2,binding=3) uniform subpassInput opaque_colour;
layout(std430,set=2,binding=0) readonly buffer Counts {uint counts[];};
struct Fragment {float depth;uint order_factors;uint colour;};
layout(std430,set=2,binding=1) readonly buffer Fragments {Fragment fragments[];};
layout(location=0) out vec4 colour;
const uint K=16u;
vec4 factor(uint i,vec4 s,vec4 d,bool src){
    if(i==0u)return vec4(0);if(i==1u)return vec4(1);
    if(i==2u)return src?d:s;if(i==3u)return vec4(1)-(src?d:s);
    if(i==4u)return vec4(s.a);if(i==5u)return vec4(1-s.a);
    if(i==6u)return vec4(d.a);return vec4(1-d.a);
}
bool before(Fragment a,Fragment b){return a.depth<b.depth || (a.depth==b.depth && (a.order_factors>>6u)<(b.order_factors>>6u));}
void main(){
    uint pixel=uint(gl_FragCoord.y)*push.width+uint(gl_FragCoord.x);
    uint n=min(counts[pixel+1u],K);
    Fragment sorted[16];
    for(uint i=0u;i<n;++i){Fragment f=fragments[pixel*K+i];uint j=i;while(j>0u){if(!before(f,sorted[j-1u]))break;sorted[j]=sorted[j-1u];--j;}sorted[j]=f;}
    vec4 d=subpassLoad(opaque_colour);
    for(uint i=0u;i<n;++i){Fragment f=sorted[i];vec4 s=unpackUnorm4x8(f.colour);d=clamp(s*factor(f.order_factors&7u,s,d,true)+d*factor((f.order_factors>>3)&7u,s,d,false),0.0,1.0);d=unpackUnorm4x8(packUnorm4x8(d));}
    colour=d;
}
