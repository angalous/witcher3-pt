#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <vector>
#include <mutex>
using Microsoft::WRL::ComPtr;
struct Settings {
    uint64_t shaderHash = 0;
    UINT stride = 0, positionOffset = 0, worldSlot = 0, worldOffset = 0;
    UINT vpSlot = 0, vpOffset = 0, maxTriangles = 100000, maxDraws = 128;
    bool transposeWorld = false, transposeVP = false, enabled = true, denoise = true, debug = false;
    UINT blend = 35, bounces = 3, debugInterval = 600;
};
extern Settings gSettings;
extern std::recursive_mutex gMutex;
extern std::wstring gDirectory;
void Log(const char* format, ...);
void Initialize();
uint64_t HashBytes(const void* data, size_t size);
uint64_t ShaderHash(ID3D11VertexShader* shader);
void CaptureDraw(ID3D11DeviceContext* ctx, UINT count, UINT start, INT base);
void RenderFrame(IDXGISwapChain* chain);
void EndCaptureFrame();
void HookDevice(ID3D11Device* device);
void HookSwapChain(IDXGISwapChain* chain);
