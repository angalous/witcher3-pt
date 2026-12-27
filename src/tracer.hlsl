struct Node { float3 lo; uint left; float3 hi; uint count; };
struct Tri { float4 a; float4 b; float4 c; };
StructuredBuffer<Node> Nodes : register(t0);
StructuredBuffer<Tri> Tris : register(t1);
Texture2D<float4> Previous : register(t2);
Texture2D<float4> GuideIn : register(t3);
Texture2D<float4> Scene : register(t4);
Texture2D<float4> Filtered : register(t5);
RWTexture2D<float4> HistoryOut : register(u0);
RWTexture2D<float4> GuideOut : register(u1);
RWTexture2D<float4> FilterOut : register(u2);
cbuffer Parameters : register(b0) {
    row_major float4x4 InvVP;
    uint Width; uint Height; uint NodeCount; uint Frame;
    uint Bounces; uint Samples; uint Reset; uint Padding;
};
uint randomBits(inout uint s) {
    s ^= s >> 16; s *= 0x7feb352d; s ^= s >> 15;
    s *= 0x846ca68b; s ^= s >> 16; return s;
}
float rand01(inout uint s) { return (randomBits(s) >> 8) * (1.0 / 16777216.0); }
bool boxHit(float3 o, float3 d, float3 lo, float3 hi, float limit) {
    float3 safeD = float3(abs(d.x)<1e-8 ? (d.x<0?-1e-8:1e-8):d.x,
                          abs(d.y)<1e-8 ? (d.y<0?-1e-8:1e-8):d.y,
                          abs(d.z)<1e-8 ? (d.z<0?-1e-8:1e-8):d.z);
    float3 a=(lo-o)/safeD, b=(hi-o)/safeD;
    float3 mn=min(a,b), mx=max(a,b);
    return max(max(mn.x,mn.y),max(mn.z,0.0)) <= min(min(mx.x,mx.y),min(mx.z,limit));
}
bool trace(float3 o, float3 d, out float distance, out float3 normal) {
    distance=1e30; normal=0; bool hit=false;
    uint stack[64]; uint sp=0; stack[sp++]=0;
    [loop] while(sp>0) {
        Node n=Nodes[stack[--sp]];
        if (!boxHit(o,d,n.lo,n.hi,distance)) continue;
        if (n.count==0) {
            if (sp+2<=64) { stack[sp++]=n.left; stack[sp++]=n.left+1; }
        } else {
            [loop] for(uint i=0;i<n.count;i++) {
                Tri t=Tris[n.left+i]; float3 e1=t.b.xyz-t.a.xyz, e2=t.c.xyz-t.a.xyz;
                float3 p=cross(d,e2); float det=dot(e1,p);
                if(abs(det)<1e-9) continue;
                float inv=1.0/det; float3 v=o-t.a.xyz;
                float u=dot(v,p)*inv; if(u<0 || u>1) continue;
                float3 q=cross(v,e1); float w=dot(d,q)*inv;
                if(w<0 || u+w>1) continue;
                float z=dot(e2,q)*inv;
                if(z>1e-5 && z<distance) {
                    float3 crossN=cross(e1,e2);
                    if(dot(crossN,crossN)<1e-16) continue;
                    distance=z; normal=normalize(crossN);
                    if(dot(normal,d)>0) normal=-normal;
                    hit=true;
                }
            }
        }
    }
    return hit;
}
float3 hemisphere(float3 n, inout uint rng) {
    float u=rand01(rng), phi=6.2831853*rand01(rng);
    float r=sqrt(u); float3 t=normalize(cross(abs(n.y)<0.9?float3(0,1,0):float3(1,0,0),n));
    return normalize(t*(r*cos(phi))+cross(n,t)*(r*sin(phi))+n*sqrt(1-u));
}
float3 sky(float3 d) {
    // Analytic neutral environment, independent of the game's lighting.
    return lerp(float3(0.12,0.14,0.18),float3(0.85,0.92,1.0),saturate(d.y*0.5+0.5));
}
[numthreads(8,8,1)]
void CSMain(uint3 id:SV_DispatchThreadID) {
    if(id.x>=Width || id.y>=Height) return;
    float2 uv=(float2(id.xy)+0.5)/float2(Width,Height);
    float2 xy=float2(uv.x*2-1,1-uv.y*2);
    float4 nearP=mul(float4(xy,0,1),InvVP), farP=mul(float4(xy,0.999,1),InvVP);
    if(abs(nearP.w)<1e-8 || abs(farP.w)<1e-8) {
        HistoryOut[id.xy]=0; GuideOut[id.xy]=0; return;
    }
    float3 o=nearP.xyz/nearP.w, d=normalize(farP.xyz/farP.w-o);
    uint rng=(id.x+id.y*Width) ^ (Frame*747796405u + 2891336453u);
    float dist; float3 n;
    bool first=trace(o,d,dist,n);
    GuideOut[id.xy]=first?float4(n,dist):float4(0,0,0,0);
    float3 light=0, throughput=1;
    if(first) {
        [loop] for(uint bounce=0;bounce<Bounces;bounce++) {
            if(bounce>0 && !trace(o,d,dist,n)) { light+=throughput*sky(d); break; }
            float3 p=o+d*dist;
            d=hemisphere(n,rng);
            o=p+n*max(1e-4,dist*1e-5);
            // First surface is white; subsequent surfaces use neutral diffuse albedo.
            if(bounce>0) throughput*=0.7;
            if(bounce==Bounces-1) {
                float nextDist; float3 nextNormal;
                if(!trace(o,d,nextDist,nextNormal)) light+=throughput*sky(d);
            }
        }
    }
    float3 old=Reset?0:Previous.Load(int3(id.xy,0)).rgb;
    float weight=Reset?1.0:1.0/max(1.0,(float)Samples);
    HistoryOut[id.xy]=float4(lerp(old,light,weight),1);
}
[numthreads(8,8,1)]
void FilterCS(uint3 id:SV_DispatchThreadID) {
    if(id.x>=Width || id.y>=Height) return;
    float4 g=GuideIn.Load(int3(id.xy,0));
    float3 sum=0; float total=0;
    [unroll] for(int y=-2;y<=2;y++) [unroll] for(int x=-2;x<=2;x++) {
        int2 p=clamp(int2(id.xy)+int2(x,y),int2(0,0),int2(Width-1,Height-1));
        float4 h=GuideIn.Load(int3(p,0));
        float w=exp(-0.35*(x*x+y*y));
        if((g.w>0)!=(h.w>0)) w=0;
        if(g.w>0 && h.w>0) {
            w*=pow(saturate(dot(g.xyz,h.xyz)),32);
            w*=exp(-abs(g.w-h.w)/max(0.01,0.02*g.w));
        }
        sum+=Previous.Load(int3(p,0)).rgb*w; total+=w;
    }
    FilterOut[id.xy]=float4(sum/max(total,1e-6),1);
}
struct VertexOut { float4 pos:SV_Position; };
VertexOut VSMain(uint id:SV_VertexID) {
    VertexOut o; o.pos=float4(id==2?3:-1,id==1?3:-1,0,1); return o;
}
float4 PSMain(VertexOut v):SV_Target {
    int3 p=int3(int2(v.pos.xy),0);
    float4 scene=Scene.Load(p), guide=GuideIn.Load(p);
    float3 lit=Filtered.Load(p).rgb;
    // Padding carries the configured blend percentage.
    float blend=Padding/100.0;
    return float4(guide.w>0?lerp(scene.rgb,scene.rgb*lit,blend):scene.rgb,scene.a);
}
