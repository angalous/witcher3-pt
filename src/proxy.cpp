#include "common.h"
#include <cwchar>
#include "export_names.h"
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <atomic>
#include <d3d11_1.h>

Settings gSettings;
std::recursive_mutex gMutex;
std::wstring gDirectory;
static HMODULE selfModule;
static HMODULE realModule;
static std::once_flag initFlag, realFlag;
static std::unordered_map<ID3D11VertexShader*, uint64_t> shaderHashes;
static std::unordered_set<uint64_t> observations;
static std::atomic<uint64_t> createdVS{0}, indexedCalls{0}, drawCalls{0}, indexedInstancedCalls{0}, instancedCalls{0}, deferredCalls{0};
static std::atomic<uint64_t> deferredCreated{0}, commandLists{0}, autoDraws{0}, indexedIndirect{0}, indirectDraws{0};
static std::atomic<unsigned> probeBudget[4]{};
// Extra hooks can have different implementations on immediate and deferred contexts.
static std::unordered_map<void**,std::unordered_map<size_t,void*>> extraOriginals;
static thread_local bool internalDraw = false;
static uint64_t presentCount = 0;

static void LoadReal() {
    wchar_t path[MAX_PATH]{};
    UINT n = GetSystemDirectoryW(path, MAX_PATH);
    if (n && n < MAX_PATH - 12) {
        wcscat_s(path, L"\\d3d11.dll");
        realModule = LoadLibraryW(path);
    }
}
static FARPROC Real(const char* name) {
    std::call_once(realFlag, LoadReal);
    return realModule ? GetProcAddress(realModule, name) : nullptr;
}
static HRESULT WINAPI Missing() { return E_NOTIMPL; }
extern "C" FARPROC ResolveForward(unsigned ordinal) {
    if (ordinal < 1 || ordinal > 51) return reinterpret_cast<FARPROC>(Missing);
    FARPROC p = Real(kExports[ordinal]);
    return p ? p : reinterpret_cast<FARPROC>(Missing);
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) { selfModule = h; DisableThreadLibraryCalls(h); }
    return TRUE;
}
void Log(const char* format, ...) {
    std::lock_guard<std::recursive_mutex> lock(gMutex);
    if (gDirectory.empty()) return;
    char line[2048]{};
    va_list args; va_start(args, format); vsnprintf_s(line, sizeof(line), _TRUNCATE, format, args); va_end(args);
    auto path = std::filesystem::path(gDirectory) / L"pathtracer.log";
    std::error_code ec;
    auto size = std::filesystem::file_size(path, ec);
    std::ofstream f(path, std::ios::binary | (( !ec && size >= 1024 * 1024 - 4096) ? std::ios::trunc : std::ios::app));
    if (f) { SYSTEMTIME t; GetLocalTime(&t); char stamp[48];
        snprintf(stamp, sizeof(stamp), "%04u-%02u-%02u %02u:%02u:%02u ", t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond);
        f << stamp << line << "\r\n"; }
}
void Initialize() {
    std::call_once(initFlag, [] {
        wchar_t path[32768]{};
        DWORD n = GetModuleFileNameW(selfModule, path, 32768);
        if (!n || n >= 32768) return;
        gDirectory = std::filesystem::path(path).parent_path().wstring();
        auto ini = (std::filesystem::path(gDirectory) / L"pathtracer.ini").wstring();
        auto number = [&](const wchar_t* section, const wchar_t* key, unsigned fallback, unsigned limit) {
            return std::min<unsigned>(GetPrivateProfileIntW(section,key,fallback,ini.c_str()),limit);
        };
        auto cap = [&](const wchar_t* k, unsigned d, unsigned max) { return number(L"Capture",k,d,max); };
        auto ren = [&](const wchar_t* k, unsigned d, unsigned max) { return number(L"Rendering",k,d,max); };
        wchar_t hash[64]{};
        GetPrivateProfileStringW(L"Capture",L"ShaderHash",L"0",hash,64,ini.c_str());
        gSettings.shaderHash = _wcstoui64(hash,nullptr,0);
        gSettings.stride = cap(L"VertexStride",0,2048);
        gSettings.positionOffset = cap(L"PositionOffset",0,2047);
        gSettings.worldSlot = cap(L"WorldSlot",0,13); gSettings.worldOffset = cap(L"WorldOffset",0,65520);
        gSettings.vpSlot = cap(L"ViewProjSlot",0,13); gSettings.vpOffset = cap(L"ViewProjOffset",0,65520);
        gSettings.transposeWorld = cap(L"TransposeWorld",0,1) != 0;
        gSettings.transposeVP = cap(L"TransposeViewProj",0,1) != 0;
        gSettings.maxTriangles = cap(L"MaxTriangles",100000,250000);
        gSettings.maxDraws = cap(L"MaxDraws",128,512);
        gSettings.enabled = ren(L"Enabled",1,1) != 0;
        gSettings.blend = ren(L"BlendPercent",35,100);
        gSettings.bounces = std::clamp(ren(L"Bounces",3,4),1u,4u);
        gSettings.denoise = ren(L"Denoise",1,1) != 0;
        gSettings.debug = ren(L"DebugImages",0,1) != 0;
        gSettings.debugInterval = std::max(ren(L"DebugInterval",600,1000000),60u);
        Log("Initialized. Capture shader=0x%016llX stride=%u. F2 toggles.",gSettings.shaderHash,gSettings.stride);
    });
}
uint64_t HashBytes(const void* data, size_t size) {
    auto p = static_cast<const unsigned char*>(data);
    uint64_t h = 14695981039346656037ull;
    for (size_t i=0;i<size;i++) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
uint64_t ShaderHash(ID3D11VertexShader* shader) {
    auto it = shaderHashes.find(shader);
    return it == shaderHashes.end() ? 0 : it->second;
}
// Each hook retains the original function from the first implementation vtable.
static bool Patch(void* object, size_t slot, void* replacement, void** original) {
    if (!object) return false;
    auto table = *reinterpret_cast<void***>(object);
    if (table[slot] == replacement) return true;
    DWORD old;
    if (!VirtualProtect(&table[slot],sizeof(void*),PAGE_EXECUTE_READWRITE,&old)) return false;
    if (!*original) *original = table[slot];
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&table[slot]),replacement);
    DWORD ignored; VirtualProtect(&table[slot],sizeof(void*),old,&ignored);
    return true;
}
using CreateVSFn = HRESULT (STDMETHODCALLTYPE*)(ID3D11Device*,const void*,SIZE_T,ID3D11ClassLinkage*,ID3D11VertexShader**);
using DrawIndexedFn = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,INT);
using DrawFn = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT);
using IndexedInstancedFn = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,UINT,INT,UINT);
using InstancedFn = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT,UINT,UINT);
using PresentFn = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*,UINT,UINT);
using ResizeFn = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*,UINT,UINT,UINT,DXGI_FORMAT,UINT);
using FactorySwapFn = HRESULT (STDMETHODCALLTYPE*)(IDXGIFactory*,IUnknown*,DXGI_SWAP_CHAIN_DESC*,IDXGISwapChain**);
using FactoryHwndFn = HRESULT (STDMETHODCALLTYPE*)(IDXGIFactory2*,IUnknown*,HWND,const DXGI_SWAP_CHAIN_DESC1*,const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*,IDXGIOutput*,IDXGISwapChain1**);
static CreateVSFn origCreateVS;
static DrawIndexedFn origDraw;
static DrawFn origDrawPlain;
static IndexedInstancedFn origIndexedInstanced;
static InstancedFn origInstanced;
static PresentFn origPresent;
static ResizeFn origResize;
static FactorySwapFn origFactorySwap;
static FactoryHwndFn origFactoryHwnd;
static HRESULT STDMETHODCALLTYPE CreateVS(ID3D11Device* d,const void* bytes,SIZE_T len,ID3D11ClassLinkage* link,ID3D11VertexShader** out) {
    HRESULT hr = origCreateVS(d,bytes,len,link,out);
    if (SUCCEEDED(hr) && out && *out && bytes) {
        std::lock_guard<std::recursive_mutex> lock(gMutex);
        shaderHashes[*out] = HashBytes(bytes,len);
        if (!internalDraw) ++createdVS;
    }
    return hr;
}
// Sample early calls and every 128th call thereafter. No GPU readback.
static void Probe(ID3D11DeviceContext* c, unsigned kind) {
    if (internalDraw) return;
    bool deferred=c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE;
    if (deferred) ++deferredCalls;
    else if (kind==0) ++indexedCalls;
    else if (kind==1) ++drawCalls;
    else if (kind==2) ++indexedInstancedCalls;
    else ++instancedCalls;
    unsigned ordinal=probeBudget[kind].fetch_add(1,std::memory_order_relaxed);
    if (ordinal>=2 && (ordinal%128)!=0) return;
    std::lock_guard<std::recursive_mutex> lock(gMutex);
    ComPtr<ID3D11VertexShader> vs; c->VSGetShader(vs.GetAddressOf(),nullptr,nullptr);
    uint64_t hash=ShaderHash(vs.Get());
    ComPtr<ID3D11Buffer> vb; UINT stride=0, offset=0;
    c->IAGetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);
    D3D11_PRIMITIVE_TOPOLOGY topology; c->IAGetPrimitiveTopology(&topology);
    uint64_t key=hash ^ (uint64_t(stride)<<32) ^ (uint64_t(topology)<<48) ^ (uint64_t(kind)<<60) ^ (vs?1ull<<59:0) ^ (deferred?1ull<<58:0);
    if (observations.size()<128 && observations.insert(key).second)
        Log("Draw sample kind=%u context=%s VS=%s hash=0x%016llX stride=%u topology=%u",
            kind,deferred?"deferred":"immediate",vs?(hash?"known":"untracked"):"null",hash,stride,unsigned(topology));
}
static void STDMETHODCALLTYPE DrawIndexed(ID3D11DeviceContext* c,UINT n,UINT s,INT b) {
    Probe(c,0);
    if (!internalDraw && c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE) {
        std::lock_guard<std::recursive_mutex> lock(gMutex);
        if (gSettings.enabled && gSettings.shaderHash) {
            ComPtr<ID3D11VertexShader> vs; c->VSGetShader(vs.GetAddressOf(),nullptr,nullptr);
            if (ShaderHash(vs.Get())==gSettings.shaderHash) {
                try { CaptureDraw(c,n,s,b); }
                catch (...) { gSettings.enabled=false; Log("Capture failed; mod disabled."); }
            }
        }
    }
    origDraw(c,n,s,b);
}
static void STDMETHODCALLTYPE DrawPlain(ID3D11DeviceContext* c,UINT n,UINT s) {
    Probe(c,1); origDrawPlain(c,n,s);
}
static void STDMETHODCALLTYPE DrawIndexedInstanced(ID3D11DeviceContext* c,UINT n,UINT instances,UINT s,INT b,UINT first) {
    Probe(c,2); origIndexedInstanced(c,n,instances,s,b,first);
}
static void STDMETHODCALLTYPE DrawInstanced(ID3D11DeviceContext* c,UINT n,UINT instances,UINT s,UINT first) {
    Probe(c,3); origInstanced(c,n,instances,s,first);
}
// Deferred contexts record commands. Their resources are not read back here.
template<class Fn> static Fn ExtraOriginal(ID3D11DeviceContext* c,size_t slot) {
    std::lock_guard<std::recursive_mutex> lock(gMutex);
    auto table=*reinterpret_cast<void***>(c);
    return reinterpret_cast<Fn>(extraOriginals.at(table).at(slot));
}
static void STDMETHODCALLTYPE DeferredIndexed(ID3D11DeviceContext* c,UINT n,UINT s,INT b) {
    Probe(c,0); ExtraOriginal<DrawIndexedFn>(c,12)(c,n,s,b);
}
static void STDMETHODCALLTYPE DeferredPlain(ID3D11DeviceContext* c,UINT n,UINT s) {
    Probe(c,1); ExtraOriginal<DrawFn>(c,13)(c,n,s);
}
static void STDMETHODCALLTYPE DeferredIndexedInstanced(ID3D11DeviceContext* c,UINT n,UINT instances,UINT s,INT b,UINT first) {
    Probe(c,2); ExtraOriginal<IndexedInstancedFn>(c,20)(c,n,instances,s,b,first);
}
static void STDMETHODCALLTYPE DeferredInstanced(ID3D11DeviceContext* c,UINT n,UINT instances,UINT s,UINT first) {
    Probe(c,3); ExtraOriginal<InstancedFn>(c,21)(c,n,instances,s,first);
}
using AutoFn=void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
using IndirectFn=void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11Buffer*,UINT);
using ExecuteFn=void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11CommandList*,BOOL);
static void STDMETHODCALLTYPE DrawAutoHook(ID3D11DeviceContext* c) {
    ++autoDraws; ExtraOriginal<AutoFn>(c,38)(c);
}
static void STDMETHODCALLTYPE IndexedIndirectHook(ID3D11DeviceContext* c,ID3D11Buffer* b,UINT offset) {
    ++indexedIndirect; ExtraOriginal<IndirectFn>(c,39)(c,b,offset);
}
static void STDMETHODCALLTYPE IndirectHook(ID3D11DeviceContext* c,ID3D11Buffer* b,UINT offset) {
    ++indirectDraws; ExtraOriginal<IndirectFn>(c,40)(c,b,offset);
}
static void STDMETHODCALLTYPE ExecuteHook(ID3D11DeviceContext* c,ID3D11CommandList* list,BOOL restore) {
    ++commandLists; ExtraOriginal<ExecuteFn>(c,58)(c,list,restore);
}
static void PatchExtra(ID3D11DeviceContext* c,size_t slot,void* replacement) {
    auto table=*reinterpret_cast<void***>(c);
    if(table[slot]==replacement) return;
    auto& original=extraOriginals[table][slot];
    Patch(c,slot,replacement,&original);
}
static void HookExtraContext(ID3D11DeviceContext* c,bool deferred) {
    if(!c) return;
    std::lock_guard<std::recursive_mutex> lock(gMutex);
    auto table=*reinterpret_cast<void***>(c);
    if(deferred) {
        // Some runtimes share the immediate context vtable. Its hooks already handle deferred calls.
        if(table[12]!=reinterpret_cast<void*>(DrawIndexed))
            PatchExtra(c,12,reinterpret_cast<void*>(DeferredIndexed));
        if(table[13]!=reinterpret_cast<void*>(DrawPlain))
            PatchExtra(c,13,reinterpret_cast<void*>(DeferredPlain));
        if(table[20]!=reinterpret_cast<void*>(DrawIndexedInstanced))
            PatchExtra(c,20,reinterpret_cast<void*>(DeferredIndexedInstanced));
        if(table[21]!=reinterpret_cast<void*>(DrawInstanced))
            PatchExtra(c,21,reinterpret_cast<void*>(DeferredInstanced));
    }
    PatchExtra(c,38,reinterpret_cast<void*>(DrawAutoHook));
    PatchExtra(c,39,reinterpret_cast<void*>(IndexedIndirectHook));
    PatchExtra(c,40,reinterpret_cast<void*>(IndirectHook));
    PatchExtra(c,58,reinterpret_cast<void*>(ExecuteHook));
}
using DeferredCreateFn=HRESULT (STDMETHODCALLTYPE*)(ID3D11Device*,UINT,ID3D11DeviceContext**);
using DeferredCreate1Fn=HRESULT (STDMETHODCALLTYPE*)(ID3D11Device1*,UINT,ID3D11DeviceContext1**);
static DeferredCreateFn origDeferredCreate;
static DeferredCreate1Fn origDeferredCreate1;
static HRESULT STDMETHODCALLTYPE CreateDeferredHook(ID3D11Device* d,UINT flags,ID3D11DeviceContext** out) {
    HRESULT hr=origDeferredCreate(d,flags,out);
    if(SUCCEEDED(hr) && out && *out) { ++deferredCreated; HookExtraContext(*out,true); }
    return hr;
}
static HRESULT STDMETHODCALLTYPE CreateDeferred1Hook(ID3D11Device1* d,UINT flags,ID3D11DeviceContext1** out) {
    HRESULT hr=origDeferredCreate1(d,flags,out);
    if(SUCCEEDED(hr) && out && *out) { ++deferredCreated; HookExtraContext(*out,true); }
    return hr;
}
static HRESULT STDMETHODCALLTYPE Present(IDXGISwapChain* chain,UINT sync,UINT flags) {
    if (!(flags & DXGI_PRESENT_TEST)) {
        std::lock_guard<std::recursive_mutex> lock(gMutex);
        static bool down=false;
        bool now = (GetAsyncKeyState(VK_F2)&0x8000)!=0;
        if (now && !down) { gSettings.enabled=!gSettings.enabled; Log("F2: %s",gSettings.enabled?"on":"off"); }
        down=now;
        ++presentCount;
        for (auto& budget:probeBudget) budget.store(0,std::memory_order_relaxed);
        if (presentCount==1 || presentCount%300==0) {
            Log("Probe presents=%llu VScreated=%llu DrawIndexed=%llu Draw=%llu DrawIndexedInstanced=%llu DrawInstanced=%llu deferred=%llu",
                presentCount,createdVS.exchange(0),indexedCalls.exchange(0),drawCalls.exchange(0),
                indexedInstancedCalls.exchange(0),instancedCalls.exchange(0),deferredCalls.exchange(0));
            Log("Probe deferredCreated=%llu commandLists=%llu DrawAuto=%llu indexedIndirect=%llu indirect=%llu",
                deferredCreated.exchange(0),commandLists.exchange(0),autoDraws.exchange(0),
                indexedIndirect.exchange(0),indirectDraws.exchange(0));
        }
        if (gSettings.enabled && gSettings.shaderHash && gSettings.stride) {
            internalDraw=true;
            try { RenderFrame(chain); }
            catch (...) { gSettings.enabled=false; Log("Rendering failed; mod disabled."); }
            internalDraw=false;
        }
        EndCaptureFrame();
    }
    return origPresent(chain,sync,flags);
}
static HRESULT STDMETHODCALLTYPE Resize(IDXGISwapChain* c,UINT n,UINT w,UINT h,DXGI_FORMAT f,UINT flags) {
    // The renderer releases all backbuffer views at the end of each frame.
    return origResize(c,n,w,h,f,flags);
}
void HookSwapChain(IDXGISwapChain* c) {
    Patch(c,8,reinterpret_cast<void*>(Present),reinterpret_cast<void**>(&origPresent));
    Patch(c,13,reinterpret_cast<void*>(Resize),reinterpret_cast<void**>(&origResize));
}
static HRESULT STDMETHODCALLTYPE FactorySwap(IDXGIFactory* f,IUnknown* d,DXGI_SWAP_CHAIN_DESC* desc,IDXGISwapChain** out) {
    HRESULT hr=origFactorySwap(f,d,desc,out);
    if (SUCCEEDED(hr) && out && *out) HookSwapChain(*out);
    return hr;
}
static HRESULT STDMETHODCALLTYPE FactoryHwnd(IDXGIFactory2* f,IUnknown* d,HWND w,const DXGI_SWAP_CHAIN_DESC1* desc,const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* full,IDXGIOutput* output,IDXGISwapChain1** out) {
    HRESULT hr=origFactoryHwnd(f,d,w,desc,full,output,out);
    if (SUCCEEDED(hr) && out && *out) HookSwapChain(*out);
    return hr;
}
void HookDevice(ID3D11Device* d) {
    if (!d) return;
    std::lock_guard<std::recursive_mutex> lock(gMutex);
    bool vsHook=Patch(d,12,reinterpret_cast<void*>(CreateVS),reinterpret_cast<void**>(&origCreateVS));
    ComPtr<ID3D11DeviceContext> ctx; d->GetImmediateContext(ctx.GetAddressOf());
    bool indexedHook=Patch(ctx.Get(),12,reinterpret_cast<void*>(DrawIndexed),reinterpret_cast<void**>(&origDraw));
    bool drawHook=Patch(ctx.Get(),13,reinterpret_cast<void*>(DrawPlain),reinterpret_cast<void**>(&origDrawPlain));
    bool indexedInstanceHook=Patch(ctx.Get(),20,reinterpret_cast<void*>(DrawIndexedInstanced),reinterpret_cast<void**>(&origIndexedInstanced));
    bool instanceHook=Patch(ctx.Get(),21,reinterpret_cast<void*>(DrawInstanced),reinterpret_cast<void**>(&origInstanced));
    bool deferredHook=Patch(d,27,reinterpret_cast<void*>(CreateDeferredHook),reinterpret_cast<void**>(&origDeferredCreate));
    ComPtr<ID3D11Device1> d1;
    bool deferred1Hook=false;
    if(SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(d1.GetAddressOf()))))
        deferred1Hook=Patch(d1.Get(),44,reinterpret_cast<void*>(CreateDeferred1Hook),reinterpret_cast<void**>(&origDeferredCreate1));
    HookExtraContext(ctx.Get(),false);
    Log("Hooks VS=%d DrawIndexed=%d Draw=%d DrawIndexedInstanced=%d DrawInstanced=%d deferred=%d deferred1=%d",
        vsHook,indexedHook,drawHook,indexedInstanceHook,instanceHook,deferredHook,deferred1Hook);
    ComPtr<IDXGIDevice> gd; ComPtr<IDXGIAdapter> adapter; ComPtr<IDXGIFactory> factory;
    if (SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(gd.GetAddressOf()))) &&
        SUCCEEDED(gd->GetAdapter(adapter.GetAddressOf())) &&
        SUCCEEDED(adapter->GetParent(IID_PPV_ARGS(factory.GetAddressOf())))) {
        Patch(factory.Get(),10,reinterpret_cast<void*>(FactorySwap),reinterpret_cast<void**>(&origFactorySwap));
        ComPtr<IDXGIFactory2> f2;
        if (SUCCEEDED(factory.As(&f2))) Patch(f2.Get(),15,reinterpret_cast<void*>(FactoryHwnd),reinterpret_cast<void**>(&origFactoryHwnd));
    }
}
extern "C" HRESULT WINAPI ProxyD3D11CreateDevice(IDXGIAdapter* a,D3D_DRIVER_TYPE t,HMODULE sw,UINT flags,const D3D_FEATURE_LEVEL* levels,UINT count,UINT sdk,ID3D11Device** dev,D3D_FEATURE_LEVEL* level,ID3D11DeviceContext** ctx) {
    Initialize();
    using Fn=decltype(&ProxyD3D11CreateDevice);
    auto fn=reinterpret_cast<Fn>(Real("D3D11CreateDevice"));
    if (!fn) return E_FAIL;
    // Obtain the device even if the caller did not request it.
    ComPtr<ID3D11Device> local;
    HRESULT hr=fn(a,t,sw,flags,levels,count,sdk,dev?dev:local.GetAddressOf(),level,ctx);
    if (SUCCEEDED(hr)) HookDevice(dev?*dev:local.Get());
    return hr;
}
extern "C" HRESULT WINAPI ProxyD3D11CreateDeviceAndSwapChain(IDXGIAdapter* a,D3D_DRIVER_TYPE t,HMODULE sw,UINT flags,const D3D_FEATURE_LEVEL* levels,UINT count,UINT sdk,const DXGI_SWAP_CHAIN_DESC* desc,IDXGISwapChain** chain,ID3D11Device** dev,D3D_FEATURE_LEVEL* level,ID3D11DeviceContext** ctx) {
    Initialize();
    using Fn=decltype(&ProxyD3D11CreateDeviceAndSwapChain);
    auto fn=reinterpret_cast<Fn>(Real("D3D11CreateDeviceAndSwapChain"));
    if (!fn) return E_FAIL;
    ComPtr<ID3D11Device> local;
    HRESULT hr=fn(a,t,sw,flags,levels,count,sdk,desc,chain,dev?dev:local.GetAddressOf(),level,ctx);
    if (SUCCEEDED(hr)) { HookDevice(dev?*dev:local.Get()); if (chain && *chain) HookSwapChain(*chain); }
    return hr;
}

