#include "common.h"
#include <cwchar>
#include "shader_source.h"
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

namespace {
struct V { float x,y,z; };
struct Tri { float a[4],b[4],c[4]; };
struct Node { V lo; uint32_t left; V hi; uint32_t count; };
static_assert(sizeof(Tri)==48 && sizeof(Node)==32);
struct Mat { float v[16]; };
std::vector<Tri> triangles;
Mat camera{}, invCamera{};
bool haveCamera=false;
UINT draws=0;
uint64_t frameNumber=0;
bool warnedCapture=false;
V minV(V a,V b) { return {std::min(a.x,b.x),std::min(a.y,b.y),std::min(a.z,b.z)}; }
V maxV(V a,V b) { return {std::max(a.x,b.x),std::max(a.y,b.y),std::max(a.z,b.z)}; }
V point(const float* p) { return {p[0],p[1],p[2]}; }
float axis(V v,int a) { return a==0?v.x:a==1?v.y:v.z; }
Mat transpose(Mat m) {
    Mat r{}; for(int i=0;i<4;i++) for(int j=0;j<4;j++) r.v[i*4+j]=m.v[j*4+i]; return r;
}
bool inverse(Mat m,Mat& out) {
    double a[4][8]{};
    for(int i=0;i<4;i++) for(int j=0;j<4;j++) { a[i][j]=m.v[i*4+j]; a[i][j+4]=(i==j); }
    for(int i=0;i<4;i++) {
        int best=i; for(int j=i+1;j<4;j++) if(std::abs(a[j][i])>std::abs(a[best][i])) best=j;
        if(!std::isfinite(a[best][i]) || std::abs(a[best][i])<1e-12) return false;
        for(int k=0;k<8;k++) std::swap(a[i][k],a[best][k]);
        double s=a[i][i]; for(double& x:a[i]) x/=s;
        for(int j=0;j<4;j++) if(j!=i) { double t=a[j][i]; for(int k=0;k<8;k++) a[j][k]-=t*a[i][k]; }
    }
    for(int i=0;i<4;i++) for(int j=0;j<4;j++) {
        out.v[i*4+j]=static_cast<float>(a[i][j+4]);
        if(!std::isfinite(out.v[i*4+j])) return false;
    }
    return true;
}
bool transform(const float* p,const Mat& m,float* dest) {
    float q[4]{};
    for(int j=0;j<4;j++) q[j]=p[0]*m.v[j]+p[1]*m.v[4+j]+p[2]*m.v[8+j]+m.v[12+j];
    if(!std::isfinite(q[3]) || std::abs(q[3])<1e-8f) return false;
    for(int j=0;j<3;j++) {
        dest[j]=q[j]/q[3];
        if(!std::isfinite(dest[j]) || std::abs(dest[j])>1e8f) return false;
    }
    dest[3]=1; return true;
}
// Bounded synchronous readback. Only buffers are accepted.
bool readBuffer(ID3D11DeviceContext* ctx,ID3D11Buffer* src,std::vector<uint8_t>& bytes) {
    if(!src) return false;
    D3D11_BUFFER_DESC desc{}; src->GetDesc(&desc);
    if(!desc.ByteWidth || desc.ByteWidth>32u*1024*1024) return false;
    ComPtr<ID3D11Device> dev; ctx->GetDevice(dev.GetAddressOf());
    D3D11_BUFFER_DESC staging{}; staging.ByteWidth=desc.ByteWidth;
    staging.Usage=D3D11_USAGE_STAGING; staging.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> dst;
    if(FAILED(dev->CreateBuffer(&staging,nullptr,dst.GetAddressOf()))) return false;
    ctx->CopyResource(dst.Get(),src);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if(FAILED(ctx->Map(dst.Get(),0,D3D11_MAP_READ,0,&mapped))) return false;
    bytes.resize(desc.ByteWidth); memcpy(bytes.data(),mapped.pData,desc.ByteWidth);
    ctx->Unmap(dst.Get(),0); return true;
}
bool readMatrix(ID3D11DeviceContext* ctx,UINT slot,UINT offset,bool trans,Mat& m) {
    ComPtr<ID3D11Buffer> cb; ctx->VSGetConstantBuffers(slot,1,cb.GetAddressOf());
    std::vector<uint8_t> data;
    if(!readBuffer(ctx,cb.Get(),data) || uint64_t(offset)+sizeof(Mat)>data.size()) return false;
    memcpy(&m,data.data()+offset,sizeof(m));
    for(float f:m.v) if(!std::isfinite(f)) return false;
    if(trans) m=transpose(m);
    return true;
}
}
void CaptureDraw(ID3D11DeviceContext* ctx,UINT count,UINT start,INT base) {
    if(draws>=gSettings.maxDraws || triangles.size()>=gSettings.maxTriangles) return;
    D3D11_PRIMITIVE_TOPOLOGY topology; ctx->IAGetPrimitiveTopology(&topology);
    if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST || count<3) return;
    ComPtr<ID3D11Buffer> vb,ib; UINT stride=0,vo=0,io=0; DXGI_FORMAT fmt=DXGI_FORMAT_UNKNOWN;
    ctx->IAGetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&vo);
    ctx->IAGetIndexBuffer(ib.GetAddressOf(),&fmt,&io);
    if(!vb || !ib || stride!=gSettings.stride || gSettings.positionOffset+12>stride ||
       (fmt!=DXGI_FORMAT_R16_UINT && fmt!=DXGI_FORMAT_R32_UINT)) return;
    ++draws;
    Mat world{},vp{},ivp{};
    if(!readMatrix(ctx,gSettings.worldSlot,gSettings.worldOffset,gSettings.transposeWorld,world) ||
       !readMatrix(ctx,gSettings.vpSlot,gSettings.vpOffset,gSettings.transposeVP,vp) ||
       !inverse(vp,ivp)) return;
    if(haveCamera && memcmp(&camera,&vp,sizeof(Mat))!=0) return;
    std::vector<uint8_t> vertices,indices;
    if(!readBuffer(ctx,vb.Get(),vertices) || !readBuffer(ctx,ib.Get(),indices)) return;
    UINT indexSize=fmt==DXGI_FORMAT_R16_UINT?2:4;
    uint64_t begin=uint64_t(io)+uint64_t(start)*indexSize;
    uint64_t usable=std::min<uint64_t>(count/3,gSettings.maxTriangles-triangles.size());
    if(begin+usable*3*indexSize>indices.size()) return;
    bool added=false;
    for(uint64_t i=0;i<usable;i++) {
        Tri tri{}; float* out[3]={tri.a,tri.b,tri.c}; bool valid=true;
        for(int j=0;j<3;j++) {
            uint32_t index=0; memcpy(&index,indices.data()+begin+(i*3+j)*indexSize,indexSize);
            int64_t vertex=int64_t(index)+base;
            if(vertex<0) { valid=false; break; }
            uint64_t pos=uint64_t(vo)+uint64_t(vertex)*stride+gSettings.positionOffset;
            if(pos+12>vertices.size()) { valid=false; break; }
            float xyz[3]; memcpy(xyz,vertices.data()+pos,12);
            if(!transform(xyz,world,out[j])) { valid=false; break; }
        }
        if(valid) { triangles.push_back(tri); added=true; }
    }
    if(added && !haveCamera) { camera=vp; invCamera=ivp; haveCamera=true; }
}
void EndCaptureFrame() {
    triangles.clear(); haveCamera=false; draws=0; ++frameNumber;
}
namespace {
V centroid(const Tri& t) {
    return {(t.a[0]+t.b[0]+t.c[0])/3,(t.a[1]+t.b[1]+t.c[1])/3,(t.a[2]+t.b[2]+t.c[2])/3};
}
void buildNode(std::vector<Node>& nodes,std::vector<Tri>& tris,uint32_t slot,uint32_t first,uint32_t end) {
    const float inf=std::numeric_limits<float>::infinity();
    V lo{inf,inf,inf},hi{-inf,-inf,-inf},clo=lo,chi=hi;
    for(uint32_t i=first;i<end;i++) {
        const auto& t=tris[i];
        lo=minV(lo,minV(point(t.a),minV(point(t.b),point(t.c))));
        hi=maxV(hi,maxV(point(t.a),maxV(point(t.b),point(t.c))));
        V c=centroid(t); clo=minV(clo,c); chi=maxV(chi,c);
    }
    Node n{lo,first,hi,end-first};
    if(end-first<=4) { nodes[slot]=n; return; }
    V span{chi.x-clo.x,chi.y-clo.y,chi.z-clo.z};
    int a=span.x>span.y?0:1; if(span.z>axis(span,a)) a=2;
    uint32_t mid=first+(end-first)/2;
    std::nth_element(tris.begin()+first,tris.begin()+mid,tris.begin()+end,
        [a](const Tri& x,const Tri& y){return axis(centroid(x),a)<axis(centroid(y),a);});
    uint32_t child=static_cast<uint32_t>(nodes.size()); nodes.resize(nodes.size()+2);
    n.left=child; n.count=0; nodes[slot]=n;
    buildNode(nodes,tris,child,first,mid); buildNode(nodes,tris,child+1,mid,end);
}
struct Params {
    Mat inverseVP;
    uint32_t width,height,nodes,frame,bounces,samples,reset,padding;
};
static_assert(sizeof(Params)==96);
struct Image {
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
};
struct Renderer {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext1> ctx;
    ComPtr<ID3DDeviceContextState> state;
    ComPtr<ID3D11ComputeShader> trace,filter;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11RasterizerState> raster;
    Image history[2],guide,filtered;
    ComPtr<ID3D11Texture2D> scene;
    ComPtr<ID3D11ShaderResourceView> sceneSRV;
    UINT width=0,height=0; DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    uint64_t signature=0; UINT samples=0,write=0;
};
std::unique_ptr<Renderer> renderer;
bool initFailed=false;
ComPtr<ID3D11Device> failedDevice;
HMODULE compilerModule=nullptr;
using CompileFn=decltype(&D3DCompile);
CompileFn compiler=nullptr;
bool compile(const char* entry,const char* target,ComPtr<ID3DBlob>& blob) {
    if(!compiler) {
        wchar_t path[MAX_PATH]{}; UINT n=GetSystemDirectoryW(path,MAX_PATH);
        if(!n || n>=MAX_PATH-24) return false;
        wcscat_s(path,L"\\d3dcompiler_47.dll");
        compilerModule=LoadLibraryW(path);
        if(compilerModule) compiler=reinterpret_cast<CompileFn>(GetProcAddress(compilerModule,"D3DCompile"));
        if(!compiler) { Log("Cannot load system d3dcompiler_47.dll (%lu)",GetLastError()); return false; }
    }
    ComPtr<ID3DBlob> errors;
    HRESULT hr=compiler(kShaderSource,sizeof(kShaderSource)-1,"embedded-tracer.hlsl",nullptr,nullptr,entry,target,
        D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,blob.GetAddressOf(),errors.GetAddressOf());
    if(FAILED(hr)) {
        Log("Compile %s failed 0x%08lX: %.*s",entry,hr,errors?int(std::min<SIZE_T>(errors->GetBufferSize(),1400)):0,
            errors?static_cast<const char*>(errors->GetBufferPointer()):""); return false;
    }
    return true;
}
bool createImage(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT fmt,Image& out) {
    D3D11_TEXTURE2D_DESC td{}; td.Width=w; td.Height=h; td.MipLevels=1; td.ArraySize=1;
    td.Format=fmt; td.SampleDesc.Count=1; td.Usage=D3D11_USAGE_DEFAULT;
    td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    return SUCCEEDED(d->CreateTexture2D(&td,nullptr,out.tex.GetAddressOf())) &&
        SUCCEEDED(d->CreateShaderResourceView(out.tex.Get(),nullptr,out.srv.GetAddressOf())) &&
        SUCCEEDED(d->CreateUnorderedAccessView(out.tex.Get(),nullptr,out.uav.GetAddressOf()));
}
bool initRenderer(Renderer& r,ID3D11Device* d) {
    r.device=d;
    ComPtr<ID3D11Device1> d1; ComPtr<ID3D11DeviceContext> c;
    d->GetImmediateContext(c.GetAddressOf());
    if(FAILED(d->QueryInterface(IID_PPV_ARGS(d1.GetAddressOf()))) ||
       FAILED(c.As(&r.ctx))) return false;
    D3D_FEATURE_LEVEL level=d->GetFeatureLevel(), chosen{};
    if(level<D3D_FEATURE_LEVEL_11_0 ||
       FAILED(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),&chosen,r.state.GetAddressOf()))) return false;
    ComPtr<ID3DBlob> a;
    if(!compile("CSMain","cs_5_0",a) || FAILED(d->CreateComputeShader(a->GetBufferPointer(),a->GetBufferSize(),nullptr,r.trace.GetAddressOf()))) return false;
    a.Reset();
    if(!compile("FilterCS","cs_5_0",a) || FAILED(d->CreateComputeShader(a->GetBufferPointer(),a->GetBufferSize(),nullptr,r.filter.GetAddressOf()))) return false;
    a.Reset();
    if(!compile("VSMain","vs_5_0",a) || FAILED(d->CreateVertexShader(a->GetBufferPointer(),a->GetBufferSize(),nullptr,r.vs.GetAddressOf()))) return false;
    a.Reset();
    if(!compile("PSMain","ps_5_0",a) || FAILED(d->CreatePixelShader(a->GetBufferPointer(),a->GetBufferSize(),nullptr,r.ps.GetAddressOf()))) return false;
    D3D11_BUFFER_DESC cb{}; cb.ByteWidth=sizeof(Params); cb.Usage=D3D11_USAGE_DEFAULT; cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_RASTERIZER_DESC rs{}; rs.FillMode=D3D11_FILL_SOLID; rs.CullMode=D3D11_CULL_NONE; rs.DepthClipEnable=TRUE;
    return SUCCEEDED(d->CreateBuffer(&cb,nullptr,r.constants.GetAddressOf())) &&
        SUCCEEDED(d->CreateRasterizerState(&rs,r.raster.GetAddressOf()));
}
bool resizeImages(Renderer& r,const D3D11_TEXTURE2D_DESC& back) {
    r.history[0]={}; r.history[1]={}; r.guide={}; r.filtered={}; r.scene.Reset(); r.sceneSRV.Reset();
    r.width=0; r.height=0; r.samples=0; r.signature=0; r.write=0;
    auto d=r.device.Get();
    D3D11_TEXTURE2D_DESC td=back; td.Usage=D3D11_USAGE_DEFAULT; td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    td.CPUAccessFlags=0; td.MiscFlags=0;
    if(FAILED(d->CreateTexture2D(&td,nullptr,r.scene.GetAddressOf())) ||
       FAILED(d->CreateShaderResourceView(r.scene.Get(),nullptr,r.sceneSRV.GetAddressOf())) ||
       !createImage(d,back.Width,back.Height,DXGI_FORMAT_R16G16B16A16_FLOAT,r.history[0]) ||
       !createImage(d,back.Width,back.Height,DXGI_FORMAT_R16G16B16A16_FLOAT,r.history[1]) ||
       !createImage(d,back.Width,back.Height,DXGI_FORMAT_R32G32B32A32_FLOAT,r.guide) ||
       !createImage(d,back.Width,back.Height,DXGI_FORMAT_R16G16B16A16_FLOAT,r.filtered)) return false;
    r.width=back.Width; r.height=back.Height; r.format=back.Format; return true;
}
bool structured(ID3D11Device* d,const void* data,UINT count,UINT stride,
                ComPtr<ID3D11Buffer>& buffer,ComPtr<ID3D11ShaderResourceView>& view) {
    if(!count) return false;
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth=count*stride; bd.Usage=D3D11_USAGE_IMMUTABLE;
    bd.BindFlags=D3D11_BIND_SHADER_RESOURCE; bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride=stride;
    D3D11_SUBRESOURCE_DATA init{}; init.pSysMem=data;
    if(FAILED(d->CreateBuffer(&bd,&init,buffer.GetAddressOf()))) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{}; sv.Format=DXGI_FORMAT_UNKNOWN;
    sv.ViewDimension=D3D11_SRV_DIMENSION_BUFFER; sv.Buffer.NumElements=count;
    return SUCCEEDED(d->CreateShaderResourceView(buffer.Get(),&sv,view.GetAddressOf()));
}
void clearCompute(ID3D11DeviceContext* c) {
    ID3D11ShaderResourceView* sr[6]{}; ID3D11UnorderedAccessView* u[3]{};
    c->CSSetShaderResources(0,6,sr); c->CSSetUnorderedAccessViews(0,3,u,nullptr);
}
// Four fixed filenames, each at most 128x72 24-bit BMP.
void debugImage(ID3D11DeviceContext* c,ID3D11Texture2D* back,const D3D11_TEXTURE2D_DESC& desc) {
    ComPtr<ID3D11Device> d; c->GetDevice(d.GetAddressOf());
    D3D11_TEXTURE2D_DESC td=desc; td.Usage=D3D11_USAGE_STAGING; td.BindFlags=0; td.CPUAccessFlags=D3D11_CPU_ACCESS_READ; td.MiscFlags=0;
    ComPtr<ID3D11Texture2D> staging;
    if(FAILED(d->CreateTexture2D(&td,nullptr,staging.GetAddressOf()))) return;
    c->CopyResource(staging.Get(),back);
    D3D11_MAPPED_SUBRESOURCE map{};
    if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map))) return;
    constexpr int w=128,h=72,row=384,bytes=row*h;
    std::array<uint8_t,54> hdr{}; hdr[0]='B'; hdr[1]='M';
    auto put=[&](int off,uint32_t value,int n){memcpy(hdr.data()+off,&value,n);};
    put(2,54+bytes,4); put(10,54,4); put(14,40,4); put(18,w,4); put(22,h,4); put(26,1,2); put(28,24,2); put(34,bytes,4);
    auto path=std::filesystem::path(gDirectory)/(L"debug-"+std::to_wstring((frameNumber/gSettings.debugInterval)%4)+L".bmp");
    std::ofstream f(path,std::ios::binary|std::ios::trunc);
    if(f) {
        f.write(reinterpret_cast<const char*>(hdr.data()),hdr.size());
        bool bgra=desc.Format==DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        for(int y=h-1;y>=0;y--) {
            uint8_t line[row];
            auto src=static_cast<const uint8_t*>(map.pData)+uint64_t(y)*desc.Height/h*map.RowPitch;
            for(int x=0;x<w;x++) {
                auto p=src+uint64_t(x)*desc.Width/w*4;
                line[x*3]=p[bgra?0:2]; line[x*3+1]=p[1]; line[x*3+2]=p[bgra?2:0];
            }
            f.write(reinterpret_cast<const char*>(line),row);
        }
    }
    c->Unmap(staging.Get(),0);
}
}
void RenderFrame(IDXGISwapChain* chain) {
    if(!haveCamera || triangles.empty()) {
        if(!warnedCapture) { Log("No compatible geometry captured; rendering skipped."); warnedCapture=true; }
        return;
    }
    warnedCapture=false;
    ComPtr<ID3D11Texture2D> back; ComPtr<ID3D11Device> device;
    if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(back.GetAddressOf()))) ||
       FAILED(chain->GetDevice(IID_PPV_ARGS(device.GetAddressOf())))) return;
    D3D11_TEXTURE2D_DESC desc{}; back->GetDesc(&desc);
    bool supported=desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                   desc.Format==DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    if(!supported || desc.SampleDesc.Count!=1 || desc.ArraySize!=1 || desc.MipLevels!=1 ||
       uint64_t(desc.Width)*desc.Height>8500000 || !desc.Width || !desc.Height) {
        if(!initFailed) { Log("Unsupported backbuffer format, size or MSAA."); initFailed=true; } return;
    }
    if(!renderer || renderer->device.Get()!=device.Get()) {
        if(failedDevice.Get()==device.Get()) return;
        renderer.reset(); failedDevice.Reset(); initFailed=false;
        auto r=std::make_unique<Renderer>();
        if(!initRenderer(*r,device.Get())) {
            Log("Renderer initialization failed (requires feature level 11 and context state).");
            failedDevice=device; initFailed=true; return;
        }
        renderer=std::move(r);
    }
    auto& r=*renderer;
    if(r.width!=desc.Width || r.height!=desc.Height || r.format!=desc.Format) {
        if(!resizeImages(r,desc)) { Log("Image allocation failed."); return; }
    }
    // Hash before BVH reorders the copied triangle list.
    uint64_t sig=HashBytes(triangles.data(),triangles.size()*sizeof(Tri)) ^ HashBytes(&invCamera,sizeof(invCamera));
    bool reset=r.samples==0 || sig!=r.signature;
    UINT sample=reset?1:std::min(r.samples+1,256u);
    std::vector<Tri> sorted=triangles;
    std::vector<Node> nodes(1); buildNode(nodes,sorted,0,0,static_cast<uint32_t>(sorted.size()));
    ComPtr<ID3D11Buffer> nb,tb; ComPtr<ID3D11ShaderResourceView> ns,ts;
    if(!structured(device.Get(),nodes.data(),static_cast<UINT>(nodes.size()),sizeof(Node),nb,ns) ||
       !structured(device.Get(),sorted.data(),static_cast<UINT>(sorted.size()),sizeof(Tri),tb,ts)) return;
    ComPtr<ID3D11RenderTargetView> target;
    if(FAILED(device->CreateRenderTargetView(back.Get(),nullptr,target.GetAddressOf()))) return;
    Params p{invCamera,desc.Width,desc.Height,static_cast<UINT>(nodes.size()),static_cast<UINT>(frameNumber),
             gSettings.bounces,sample,reset?1u:0u,gSettings.blend};
    auto c=r.ctx.Get();
    ComPtr<ID3DDeviceContextState> old;
    c->SwapDeviceContextState(r.state.Get(),old.GetAddressOf());
    c->ClearState();
    c->CopyResource(r.scene.Get(),back.Get());
    c->UpdateSubresource(r.constants.Get(),0,nullptr,&p,0,0);
    ID3D11Buffer* cb=r.constants.Get(); c->CSSetConstantBuffers(0,1,&cb);
    ID3D11ShaderResourceView* inputs[3]={ns.Get(),ts.Get(),r.history[1-r.write].srv.Get()};
    ID3D11UnorderedAccessView* outputs[2]={r.history[r.write].uav.Get(),r.guide.uav.Get()};
    c->CSSetShader(r.trace.Get(),nullptr,0); c->CSSetShaderResources(0,3,inputs);
    c->CSSetUnorderedAccessViews(0,2,outputs,nullptr);
    c->Dispatch((desc.Width+7)/8,(desc.Height+7)/8,1); clearCompute(c);
    if(gSettings.denoise) {
        ID3D11ShaderResourceView* hist=r.history[r.write].srv.Get();
        ID3D11ShaderResourceView* guide=r.guide.srv.Get(); ID3D11UnorderedAccessView* out=r.filtered.uav.Get();
        c->CSSetShader(r.filter.Get(),nullptr,0); c->CSSetShaderResources(2,1,&hist);
        c->CSSetShaderResources(3,1,&guide); c->CSSetUnorderedAccessViews(2,1,&out,nullptr);
        c->Dispatch((desc.Width+7)/8,(desc.Height+7)/8,1); clearCompute(c);
    }
    ID3D11ShaderResourceView* psInputs[3]={r.guide.srv.Get(),r.sceneSRV.Get(),
        gSettings.denoise?r.filtered.srv.Get():r.history[r.write].srv.Get()};
    ID3D11RenderTargetView* rt=target.Get();
    D3D11_VIEWPORT vp{}; vp.Width=float(desc.Width); vp.Height=float(desc.Height); vp.MaxDepth=1;
    c->RSSetViewports(1,&vp); c->RSSetState(r.raster.Get()); c->OMSetRenderTargets(1,&rt,nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(r.vs.Get(),nullptr,0); c->PSSetShader(r.ps.Get(),nullptr,0);
    c->PSSetConstantBuffers(0,1,&cb); c->PSSetShaderResources(3,3,psInputs);
    c->Draw(3,0);
    c->ClearState(); c->SwapDeviceContextState(old.Get(),nullptr);
    r.signature=sig; r.samples=sample; r.write=1-r.write;
    if(gSettings.debug && frameNumber%gSettings.debugInterval==0) debugImage(c,back.Get(),desc);
}

