#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include "shader_source.h"
using Microsoft::WRL::ComPtr;
int wmain(int argc,wchar_t** argv) {
    if(argc!=2) return 2;
    struct Entry { const char* name; const char* target; };
    const Entry entries[]={{"CSMain","cs_5_0"},{"FilterCS","cs_5_0"},{"VSMain","vs_5_0"},{"PSMain","ps_5_0"}};
    for(auto e:entries) {
        ComPtr<ID3DBlob> code,errors;
        HRESULT hr=D3DCompile(kShaderSource,sizeof(kShaderSource)-1,"embedded-tracer.hlsl",nullptr,nullptr,
            e.name,e.target,D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.GetAddressOf(),errors.GetAddressOf());
        if(FAILED(hr)) {
            fprintf(stderr,"%s failed: 0x%08lX %s\n",e.name,hr,errors?static_cast<const char*>(errors->GetBufferPointer()):"");
            return 1;
        }
        printf("Compiled %s\n",e.name);
    }
    HMODULE dll=LoadLibraryExW(argv[1],nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!dll) { fprintf(stderr,"LoadLibrary failed %lu\n",GetLastError()); return 1; }
    using CreateFn=decltype(&D3D11CreateDevice);
    auto create=reinterpret_cast<CreateFn>(GetProcAddress(dll,"D3D11CreateDevice"));
    if(!create || !GetProcAddress(dll,"D3D11CreateDeviceAndSwapChain") ||
       !GetProcAddress(dll,MAKEINTRESOURCEA(22))) return 1;
    ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx; D3D_FEATURE_LEVEL level{};
    HRESULT hr=create(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
        dev.GetAddressOf(),&level,ctx.GetAddressOf());
    if(FAILED(hr)) { fprintf(stderr,"WARP device creation failed 0x%08lX\n",hr); return 1; }
    printf("Proxy created WARP device, feature level 0x%X\n",unsigned(level));
    ctx.Reset(); dev.Reset();
    // Hooks remain installed until process exit; keep the DLL loaded.
    return 0;
}
