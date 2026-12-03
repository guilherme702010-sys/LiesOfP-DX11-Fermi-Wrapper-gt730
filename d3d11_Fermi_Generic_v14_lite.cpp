#include <windows.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <vector>
#include "MinHook.h"

#pragma comment(lib, "d3dcompiler.lib")

typedef HRESULT(WINAPI* PFN_CreateDev)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
typedef HRESULT(WINAPI* PFN_CreateDevSC)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

PFN_CreateDev oCreateDev = nullptr;
PFN_CreateDevSC oCreateDevSC = nullptr;

typedef HRESULT(STDMETHODCALLTYPE* PFN_CheckFeatureSupport)(ID3D11Device*, D3D11_FEATURE, void*, UINT);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreatePixelShader)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11PixelShader**);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateComputeShader)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11ComputeShader**);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateUnorderedAccessView)(ID3D11Device*, ID3D11Resource*, const D3D11_UNORDERED_ACCESS_VIEW_DESC*, ID3D11UnorderedAccessView**);

typedef void(STDMETHODCALLTYPE* PFN_OMSetRenderTargets)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
typedef void(STDMETHODCALLTYPE* PFN_CSSetUnorderedAccessViews)(ID3D11DeviceContext*, UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*);
typedef void(STDMETHODCALLTYPE* PFN_DrawIndexed)(ID3D11DeviceContext*, UINT, UINT, INT);
typedef void(STDMETHODCALLTYPE* PFN_Draw)(ID3D11DeviceContext*, UINT, UINT);

PFN_CheckFeatureSupport oCheckFeature = nullptr;
PFN_CreatePixelShader oCreatePS = nullptr;
PFN_CreateComputeShader oCreateCS = nullptr;
PFN_CreateUnorderedAccessView oCreateUAV = nullptr;

PFN_OMSetRenderTargets oOMSetRT = nullptr;
PFN_CSSetUnorderedAccessViews oCSSetUAV = nullptr;
PFN_DrawIndexed oDrawIndexed = nullptr;
PFN_Draw oDraw = nullptr;

ID3D11Device* g_MainDevice = nullptr;

ID3D11PixelShader* g_DummyPS = nullptr;
ID3D11ComputeShader* g_DummyCS = nullptr;
ID3D11Texture2D* g_DummyTex2D = nullptr;

ID3D11VertexShader* g_BlitVS = nullptr;
ID3D11PixelShader* g_BlitPS = nullptr;
ID3D11SamplerState* g_PointSampler = nullptr;
ID3D11BlendState* g_OpaqueBlend = nullptr;
ID3D11RasterizerState* g_NoCullRS = nullptr;
ID3D11DepthStencilState* g_NoDepthDSS = nullptr;

ID3D11Resource* g_TargetRes = nullptr;
ID3D11ShaderResourceView* g_TargetSRV = nullptr;
bool g_FrameNeedsBlit = false;
bool g_InBlit = false;
bool g_ResourcesInitialized = false;

// Controle de log limitado para evitar I/O repetido em disco durante gameplay
int g_LogCount = 0;
constexpr int MAX_LOG_ENTRIES = 6;

// Cache de RTV avaliado em hkOMSetRT para evitar GetResource/QueryInterface repetidos
enum class RtvRole : uint8_t {
    Ignore = 0,
    SceneFloatUAV = 1,
    OutputTarget = 2
};

ID3D11RenderTargetView* g_CachedRTV = nullptr;
ID3D11Resource* g_CachedRes = nullptr;
RtvRole g_CachedRole = RtvRole::Ignore;

void LogMsgLimited(const char* fmt, ...) {
    if (g_LogCount >= MAX_LOG_ENTRIES) return;
    g_LogCount++;

    FILE* f = nullptr;
    fopen_s(&f, "fermi_ue4_log.txt", "a");
    if (f) {
        va_list args;
        va_start(args, fmt);
        vfprintf(f, fmt, args);
        fprintf(f, "\n");
        va_end(args);
        fclose(f);
    }
}

void InitResources(ID3D11Device* dev) {
    if (!dev || g_ResourcesInitialized) return;

    if (!g_DummyPS) {
        const char* psCode = "float4 main() : SV_Target { return float4(0,0,0,0); }";
        ID3DBlob* blob = nullptr;
        if (SUCCEEDED(D3DCompile(psCode, strlen(psCode), nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &blob, nullptr))) {
            oCreatePS(dev, blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &g_DummyPS);
            blob->Release();
        }
    }
    if (!g_DummyCS) {
        const char* csCode = "[numthreads(1,1,1)] void main() {}";
        ID3DBlob* blob = nullptr;
        if (SUCCEEDED(D3DCompile(csCode, strlen(csCode), nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &blob, nullptr))) {
            oCreateCS(dev, blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &g_DummyCS);
            blob->Release();
        }
    }
    if (!g_DummyTex2D) {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = 1; td.Height = 1; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_UINT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        dev->CreateTexture2D(&td, nullptr, &g_DummyTex2D);
    }
    if (!g_BlitVS) {
        const char* vsCode =
            "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };"
            "VSOut main(uint id : SV_VertexID) {"
            "  VSOut o;"
            "  o.uv = float2((id << 1) & 2, id & 2);"
            "  o.pos = float4(o.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);"
            "  return o;"
            "}";
        ID3DBlob* blob = nullptr;
        if (SUCCEEDED(D3DCompile(vsCode, strlen(vsCode), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &blob, nullptr))) {
            dev->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &g_BlitVS);
            blob->Release();
        }
    }
    if (!g_BlitPS) {
        const char* psCode =
            "Texture2D texScene : register(t0);"
            "SamplerState sampPoint : register(s0);"
            "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {"
            "  float4 c = texScene.Sample(sampPoint, uv);"
            "  float3 rgb = max(c.rgb, 0.0f);"
            "  rgb = rgb / (rgb + 0.35f);"
            "  rgb = pow(rgb, 1.0f / 2.2f);"
            "  return float4(rgb, 1.0f);"
            "}";
        ID3DBlob* blob = nullptr;
        if (SUCCEEDED(D3DCompile(psCode, strlen(psCode), nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &blob, nullptr))) {
            oCreatePS(dev, blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &g_BlitPS);
            blob->Release();
        }
    }
    if (!g_PointSampler) {
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        dev->CreateSamplerState(&sd, &g_PointSampler);
    }
    if (!g_OpaqueBlend) {
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = FALSE;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        dev->CreateBlendState(&bd, &g_OpaqueBlend);
    }
    if (!g_NoCullRS) {
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = FALSE;
        dev->CreateRasterizerState(&rd, &g_NoCullRS);
    }
    if (!g_NoDepthDSS) {
        D3D11_DEPTH_STENCIL_DESC dsd = {};
        dsd.DepthEnable = FALSE;
        dsd.StencilEnable = FALSE;
        dev->CreateDepthStencilState(&dsd, &g_NoDepthDSS);
    }

    if (g_DummyPS && g_DummyCS && g_DummyTex2D && g_BlitVS && g_BlitPS &&
        g_PointSampler && g_OpaqueBlend && g_NoCullRS && g_NoDepthDSS) {
        g_ResourcesInitialized = true;
    }
}

void UpdateSRVFromResource(ID3D11Device* dev, ID3D11Resource* res, DXGI_FORMAT fmt, UINT width, UINT height, const char* tag) {
    if (!res || !dev) return;
    if (res == g_TargetRes && g_TargetSRV) return;

    DXGI_FORMAT srvFmt = fmt;
    if (srvFmt == DXGI_FORMAT_R16G16B16A16_TYPELESS) srvFmt = DXGI_FORMAT_R16G16B16A16_FLOAT;
    else if (srvFmt == DXGI_FORMAT_R11G11B10_FLOAT) srvFmt = DXGI_FORMAT_R11G11B10_FLOAT;
    else if (srvFmt == DXGI_FORMAT_R8G8B8A8_TYPELESS) srvFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    else if (srvFmt == DXGI_FORMAT_B8G8R8A8_TYPELESS) srvFmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    else if (srvFmt == DXGI_FORMAT_R10G10B10A2_TYPELESS) srvFmt = DXGI_FORMAT_R10G10B10A2_UNORM;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = srvFmt;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    srvDesc.Texture2D.MostDetailedMip = 0;

    ID3D11ShaderResourceView* newSRV = nullptr;
    if (SUCCEEDED(dev->CreateShaderResourceView(res, &srvDesc, &newSRV))) {
        if (g_TargetSRV) g_TargetSRV->Release();
        if (g_TargetRes) g_TargetRes->Release();
        g_TargetSRV = newSRV;
        g_TargetRes = res;
        g_TargetRes->AddRef();
        LogMsgLimited("V14-Lite Alvo Capturado [%s]: W=%u H=%u Fmt=%d", tag, width, height, (int)fmt);
    }
}

void PerformBlitToCurrentRTV(ID3D11DeviceContext* ctx) {
    if (g_InBlit || !g_FrameNeedsBlit || !g_TargetSRV) return;
    g_InBlit = true;
    g_FrameNeedsBlit = false;

    ID3D11Device* dev = g_MainDevice;
    if (!dev) {
        g_InBlit = false;
        return;
    }

    InitResources(dev);

    if (!g_BlitVS || !g_BlitPS) {
        g_InBlit = false;
        return;
    }

    ID3D11RenderTargetView* curRTV = nullptr;
    ID3D11DepthStencilView* curDSV = nullptr;
    ctx->OMGetRenderTargets(1, &curRTV, &curDSV);

    if (curRTV) {
        ID3D11Resource* curRes = nullptr;
        curRTV->GetResource(&curRes);
        if (curRes && curRes == g_TargetRes) {
            curRes->Release();
            curRTV->Release();
            if (curDSV) curDSV->Release();
            g_InBlit = false;
            return;
        }
        if (curRes) curRes->Release();
    }

    ID3D11VertexShader* oldVS = nullptr;
    ID3D11PixelShader* oldPS = nullptr;
    ID3D11InputLayout* oldIL = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo;
    ID3D11ShaderResourceView* oldSRV = nullptr;
    ID3D11SamplerState* oldSamp = nullptr;
    ID3D11BlendState* oldBlend = nullptr;
    FLOAT oldBlendFactor[4];
    UINT oldSampleMask;
    ID3D11RasterizerState* oldRS = nullptr;
    ID3D11DepthStencilState* oldDSS = nullptr;
    UINT oldStencilRef;
    D3D11_VIEWPORT oldVPs[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT numVPs = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;

    ctx->VSGetShader(&oldVS, nullptr, nullptr);
    ctx->PSGetShader(&oldPS, nullptr, nullptr);
    ctx->IAGetInputLayout(&oldIL);
    ctx->IAGetPrimitiveTopology(&oldTopo);
    ctx->PSGetShaderResources(0, 1, &oldSRV);
    ctx->PSGetSamplers(0, 1, &oldSamp);
    ctx->OMGetBlendState(&oldBlend, oldBlendFactor, &oldSampleMask);
    ctx->RSGetState(&oldRS);
    ctx->RSGetViewports(&numVPs, oldVPs);
    ctx->OMGetDepthStencilState(&oldDSS, &oldStencilRef);

    ID3D11ShaderResourceView* nullSRV = nullptr;
    ctx->PSSetShaderResources(0, 1, &nullSRV);

    if (curRTV && curDSV) {
        oOMSetRT(ctx, 1, &curRTV, nullptr);
    }

    D3D11_VIEWPORT vp = { 0.0f, 0.0f, 1280.0f, 720.0f, 0.0f, 1.0f };
    if (curRTV) {
        ID3D11Resource* rtvRes = nullptr;
        curRTV->GetResource(&rtvRes);
        if (rtvRes) {
            ID3D11Texture2D* t2d = nullptr;
            if (SUCCEEDED(rtvRes->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t2d))) {
                D3D11_TEXTURE2D_DESC d = {};
                t2d->GetDesc(&d);
                vp.Width = (float)d.Width;
                vp.Height = (float)d.Height;
                t2d->Release();
            }
            rtvRes->Release();
        }
    }
    ctx->RSSetViewports(1, &vp);

    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g_BlitVS, nullptr, 0);
    ctx->PSSetShader(g_BlitPS, nullptr, 0);
    ctx->PSSetShaderResources(0, 1, &g_TargetSRV);
    ctx->PSSetSamplers(0, 1, &g_PointSampler);

    FLOAT bf[4] = { 0, 0, 0, 0 };
    ctx->OMSetBlendState(g_OpaqueBlend, bf, 0xFFFFFFFF);
    ctx->RSSetState(g_NoCullRS);
    ctx->OMSetDepthStencilState(g_NoDepthDSS, 0);

    oDraw(ctx, 3, 0);

    LogMsgLimited("BLIT V14-Lite EXECUTADO (W=%.0f H=%.0f)", vp.Width, vp.Height);

    ctx->PSSetShaderResources(0, 1, &nullSRV);
    if (curRTV && curDSV) {
        oOMSetRT(ctx, 1, &curRTV, curDSV);
    }

    ctx->VSSetShader(oldVS, nullptr, 0);
    ctx->PSSetShader(oldPS, nullptr, 0);
    ctx->IASetInputLayout(oldIL);
    ctx->IASetPrimitiveTopology(oldTopo);
    ctx->PSSetShaderResources(0, 1, &oldSRV);
    ctx->PSSetSamplers(0, 1, &oldSamp);
    ctx->OMSetBlendState(oldBlend, oldBlendFactor, oldSampleMask);
    ctx->RSSetState(oldRS);
    if (numVPs > 0) ctx->RSSetViewports(numVPs, oldVPs);
    ctx->OMSetDepthStencilState(oldDSS, oldStencilRef);

    if (oldVS) oldVS->Release();
    if (oldPS) oldPS->Release();
    if (oldIL) oldIL->Release();
    if (oldSRV) oldSRV->Release();
    if (oldSamp) oldSamp->Release();
    if (oldBlend) oldBlend->Release();
    if (oldRS) oldRS->Release();
    if (oldDSS) oldDSS->Release();
    if (curRTV) curRTV->Release();
    if (curDSV) curDSV->Release();

    g_InBlit = false;
}

void STDMETHODCALLTYPE hkOMSetRT(ID3D11DeviceContext* ctx, UINT NumViews, ID3D11RenderTargetView* const* ppRTVs, ID3D11DepthStencilView* pDSV) {
    if (!g_InBlit && NumViews == 1 && ppRTVs && ppRTVs[0] && g_MainDevice) {
        ID3D11RenderTargetView* rtv = ppRTVs[0];

        // Caminho rapido: RTV ja inspecionado anteriormente
        if (rtv == g_CachedRTV) {
            if (g_CachedRole == RtvRole::OutputTarget && g_TargetSRV && g_CachedRes != g_TargetRes) {
                g_FrameNeedsBlit = true;
            }
            oOMSetRT(ctx, NumViews, ppRTVs, pDSV);
            return;
        }

        // Inspecao completa apenas quando o ponteiro de RTV muda
        ID3D11Resource* res = nullptr;
        rtv->GetResource(&res);
        if (res) {
            RtvRole role = RtvRole::Ignore;
            ID3D11Texture2D* tex = nullptr;
            if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex))) {
                D3D11_TEXTURE2D_DESC td = {};
                tex->GetDesc(&td);

                if (td.Width >= 640 && td.Height >= 360) {
                    const bool hasUAV = (td.BindFlags & D3D11_BIND_UNORDERED_ACCESS) != 0;
                    if (hasUAV && (td.Format == DXGI_FORMAT_R11G11B10_FLOAT || td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT)) {
                        role = RtvRole::SceneFloatUAV;
                        UpdateSRVFromResource(g_MainDevice, res, td.Format, td.Width, td.Height, "SceneColor_Direct");
                    } else if (!hasUAV && (td.Format == DXGI_FORMAT_R10G10B10A2_UNORM || td.Format == DXGI_FORMAT_R8G8B8A8_UNORM || td.Format == DXGI_FORMAT_B8G8R8A8_UNORM)) {
                        role = RtvRole::OutputTarget;
                        if (g_TargetSRV && res != g_TargetRes) {
                            g_FrameNeedsBlit = true;
                        }
                    }
                }
                tex->Release();
            }

            g_CachedRTV = rtv;
            g_CachedRes = res;
            g_CachedRole = role;
            res->Release();
        }
    }
    oOMSetRT(ctx, NumViews, ppRTVs, pDSV);
}

void STDMETHODCALLTYPE hkDrawIndexed(ID3D11DeviceContext* ctx, UINT IndexCount, UINT StartIndexLocation, INT BaseVertexLocation) {
    if (!g_InBlit && g_FrameNeedsBlit) {
        PerformBlitToCurrentRTV(ctx);
    }
    oDrawIndexed(ctx, IndexCount, StartIndexLocation, BaseVertexLocation);
}

void STDMETHODCALLTYPE hkDraw(ID3D11DeviceContext* ctx, UINT VertexCount, UINT StartVertexLocation) {
    if (!g_InBlit && g_FrameNeedsBlit) {
        PerformBlitToCurrentRTV(ctx);
    }
    oDraw(ctx, VertexCount, StartVertexLocation);
}

void STDMETHODCALLTYPE hkCSSetUAV(ID3D11DeviceContext* ctx, UINT StartSlot, UINT NumUAVs, ID3D11UnorderedAccessView* const* ppUAVs, const UINT* pInitialCounts) {
    if (StartSlot >= 8 && NumUAVs == 1 && ppUAVs) {
        oCSSetUAV(ctx, 0, 1, ppUAVs, pInitialCounts);
        return;
    }
    oCSSetUAV(ctx, StartSlot, NumUAVs, ppUAVs, pInitialCounts);
}

HRESULT STDMETHODCALLTYPE hkCheckFeature(ID3D11Device* dev, D3D11_FEATURE Feature, void* pData, UINT DataSize) {
    HRESULT hr = oCheckFeature(dev, Feature, pData, DataSize);
    if (SUCCEEDED(hr) && Feature == D3D11_FEATURE_D3D11_OPTIONS && pData) {
        BOOL* flags = (BOOL*)pData;
        UINT count = DataSize / sizeof(BOOL);
        for (UINT i = 0; i < count; i++) flags[i] = TRUE;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hkCreatePS(ID3D11Device* dev, const void* pBytecode, SIZE_T BytecodeLength, ID3D11ClassLinkage* pClassLinkage, ID3D11PixelShader** ppPS) {
    HRESULT hr = E_FAIL;
    __try {
        hr = oCreatePS(dev, pBytecode, BytecodeLength, pClassLinkage, ppPS);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        hr = E_FAIL;
    }
    if (FAILED(hr) && ppPS) {
        InitResources(dev);
        if (g_DummyPS) {
            g_DummyPS->AddRef();
            *ppPS = g_DummyPS;
            return S_OK;
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hkCreateCS(ID3D11Device* dev, const void* pBytecode, SIZE_T BytecodeLength, ID3D11ClassLinkage* pClassLinkage, ID3D11ComputeShader** ppCS) {
    HRESULT hr = E_FAIL;
    __try {
        hr = oCreateCS(dev, pBytecode, BytecodeLength, pClassLinkage, ppCS);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        hr = E_FAIL;
    }
    if (FAILED(hr) && ppCS) {
        InitResources(dev);
        if (g_DummyCS) {
            g_DummyCS->AddRef();
            *ppCS = g_DummyCS;
            return S_OK;
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hkCreateUAV(ID3D11Device* dev, ID3D11Resource* pResource, const D3D11_UNORDERED_ACCESS_VIEW_DESC* pDesc, ID3D11UnorderedAccessView** ppUAView) {
    HRESULT hr = oCreateUAV(dev, pResource, pDesc, ppUAView);
    if (FAILED(hr) && pResource) {
        hr = oCreateUAV(dev, pResource, nullptr, ppUAView);
    }
    if (FAILED(hr) && ppUAView) {
        InitResources(dev);
        if (g_DummyTex2D) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC dummyDesc = {};
            dummyDesc.Format = DXGI_FORMAT_R32_UINT;
            dummyDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
            hr = oCreateUAV(dev, g_DummyTex2D, &dummyDesc, ppUAView);
        }
    }
    return hr;
}

class FakeDevice1 : public ID3D11Device1 {
public:
    ID3D11Device* real;
    ULONG refCount;
    FakeDevice1(ID3D11Device* r) : real(r), refCount(1) { real->AddRef(); }
    virtual ~FakeDevice1() { real->Release(); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (riid == __uuidof(ID3D11Device1)) {
            AddRef();
            *ppvObject = this;
            return S_OK;
        }
        return real->QueryInterface(riid, ppvObject);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refCount); }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = InterlockedDecrement(&refCount);
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE CreateBuffer(const D3D11_BUFFER_DESC* a, const D3D11_SUBRESOURCE_DATA* b, ID3D11Buffer** c) override { return real->CreateBuffer(a, b, c); }
    HRESULT STDMETHODCALLTYPE CreateTexture1D(const D3D11_TEXTURE1D_DESC* a, const D3D11_SUBRESOURCE_DATA* b, ID3D11Texture1D** c) override { return real->CreateTexture1D(a, b, c); }
    HRESULT STDMETHODCALLTYPE CreateTexture2D(const D3D11_TEXTURE2D_DESC* a, const D3D11_SUBRESOURCE_DATA* b, ID3D11Texture2D** c) override { return real->CreateTexture2D(a, b, c); }
    HRESULT STDMETHODCALLTYPE CreateTexture3D(const D3D11_TEXTURE3D_DESC* a, const D3D11_SUBRESOURCE_DATA* b, ID3D11Texture3D** c) override { return real->CreateTexture3D(a, b, c); }
    HRESULT STDMETHODCALLTYPE CreateShaderResourceView(ID3D11Resource* a, const D3D11_SHADER_RESOURCE_VIEW_DESC* b, ID3D11ShaderResourceView** c) override { return real->CreateShaderResourceView(a, b, c); }
    HRESULT STDMETHODCALLTYPE CreateUnorderedAccessView(ID3D11Resource* a, const D3D11_UNORDERED_ACCESS_VIEW_DESC* b, ID3D11UnorderedAccessView** c) override { return hkCreateUAV(real, a, b, c); }
    HRESULT STDMETHODCALLTYPE CreateRenderTargetView(ID3D11Resource* a, const D3D11_RENDER_TARGET_VIEW_DESC* b, ID3D11RenderTargetView** c) override { return real->CreateRenderTargetView(a, b, c); }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilView(ID3D11Resource* a, const D3D11_DEPTH_STENCIL_VIEW_DESC* b, ID3D11DepthStencilView** c) override { return real->CreateDepthStencilView(a, b, c); }
    HRESULT STDMETHODCALLTYPE CreateInputLayout(const D3D11_INPUT_ELEMENT_DESC* a, UINT b, const void* c, SIZE_T d, ID3D11InputLayout** e) override { return real->CreateInputLayout(a, b, c, d, e); }
    HRESULT STDMETHODCALLTYPE CreateVertexShader(const void* a, SIZE_T b, ID3D11ClassLinkage* c, ID3D11VertexShader** d) override { return real->CreateVertexShader(a, b, c, d); }
    HRESULT STDMETHODCALLTYPE CreateGeometryShader(const void* a, SIZE_T b, ID3D11ClassLinkage* c, ID3D11GeometryShader** d) override { return real->CreateGeometryShader(a, b, c, d); }
    HRESULT STDMETHODCALLTYPE CreateGeometryShaderWithStreamOutput(const void* a, SIZE_T b, const D3D11_SO_DECLARATION_ENTRY* c, UINT d, const UINT* e, UINT f, UINT g, ID3D11ClassLinkage* h, ID3D11GeometryShader** i) override { return real->CreateGeometryShaderWithStreamOutput(a, b, c, d, e, f, g, h, i); }
    HRESULT STDMETHODCALLTYPE CreatePixelShader(const void* a, SIZE_T b, ID3D11ClassLinkage* c, ID3D11PixelShader** d) override { return hkCreatePS(real, a, b, c, d); }
    HRESULT STDMETHODCALLTYPE CreateHullShader(const void* a, SIZE_T b, ID3D11ClassLinkage* c, ID3D11HullShader** d) override { return real->CreateHullShader(a, b, c, d); }
    HRESULT STDMETHODCALLTYPE CreateDomainShader(const void* a, SIZE_T b, ID3D11ClassLinkage* c, ID3D11DomainShader** d) override { return real->CreateDomainShader(a, b, c, d); }
    HRESULT STDMETHODCALLTYPE CreateComputeShader(const void* a, SIZE_T b, ID3D11ClassLinkage* c, ID3D11ComputeShader** d) override { return hkCreateCS(real, a, b, c, d); }
    HRESULT STDMETHODCALLTYPE CreateClassLinkage(ID3D11ClassLinkage** a) override { return real->CreateClassLinkage(a); }
    HRESULT STDMETHODCALLTYPE CreateBlendState(const D3D11_BLEND_DESC* a, ID3D11BlendState** b) override { return real->CreateBlendState(a, b); }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilState(const D3D11_DEPTH_STENCIL_DESC* a, ID3D11DepthStencilState** b) override { return real->CreateDepthStencilState(a, b); }
    HRESULT STDMETHODCALLTYPE CreateRasterizerState(const D3D11_RASTERIZER_DESC* a, ID3D11RasterizerState** b) override { return real->CreateRasterizerState(a, b); }
    HRESULT STDMETHODCALLTYPE CreateSamplerState(const D3D11_SAMPLER_DESC* a, ID3D11SamplerState** b) override { return real->CreateSamplerState(a, b); }
    HRESULT STDMETHODCALLTYPE CreateQuery(const D3D11_QUERY_DESC* a, ID3D11Query** b) override { return real->CreateQuery(a, b); }
    HRESULT STDMETHODCALLTYPE CreatePredicate(const D3D11_QUERY_DESC* a, ID3D11Predicate** b) override { return real->CreatePredicate(a, b); }
    HRESULT STDMETHODCALLTYPE CreateCounter(const D3D11_COUNTER_DESC* a, ID3D11Counter** b) override { return real->CreateCounter(a, b); }
    HRESULT STDMETHODCALLTYPE CreateDeferredContext(UINT a, ID3D11DeviceContext** b) override { return real->CreateDeferredContext(a, b); }
    HRESULT STDMETHODCALLTYPE OpenSharedResource(HANDLE a, REFIID b, void** c) override { return real->OpenSharedResource(a, b, c); }
    HRESULT STDMETHODCALLTYPE CheckFormatSupport(DXGI_FORMAT a, UINT* b) override { return real->CheckFormatSupport(a, b); }
    HRESULT STDMETHODCALLTYPE CheckMultisampleQualityLevels(DXGI_FORMAT a, UINT b, UINT* c) override { return real->CheckMultisampleQualityLevels(a, b, c); }
    void STDMETHODCALLTYPE CheckCounterInfo(D3D11_COUNTER_INFO* a) override { real->CheckCounterInfo(a); }
    HRESULT STDMETHODCALLTYPE CheckCounter(const D3D11_COUNTER_DESC* a, D3D11_COUNTER_TYPE* b, UINT* c, LPSTR d, UINT* e, LPSTR f, UINT* g, LPSTR h, UINT* i) override { return real->CheckCounter(a, b, c, d, e, f, g, h, i); }
    HRESULT STDMETHODCALLTYPE CheckFeatureSupport(D3D11_FEATURE a, void* b, UINT c) override { return hkCheckFeature(real, a, b, c); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID a, UINT* b, void* c) override { return real->GetPrivateData(a, b, c); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID a, UINT b, const void* c) override { return real->SetPrivateData(a, b, c); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID a, const IUnknown* b) override { return real->SetPrivateDataInterface(a, b); }
    D3D_FEATURE_LEVEL STDMETHODCALLTYPE GetFeatureLevel() override { return D3D_FEATURE_LEVEL_11_1; }
    UINT STDMETHODCALLTYPE GetCreationFlags() override { return real->GetCreationFlags(); }
    HRESULT STDMETHODCALLTYPE GetDeviceRemovedReason() override { return real->GetDeviceRemovedReason(); }
    void STDMETHODCALLTYPE GetImmediateContext(ID3D11DeviceContext** a) override { real->GetImmediateContext(a); }
    HRESULT STDMETHODCALLTYPE SetExceptionMode(UINT a) override { return real->SetExceptionMode(a); }
    UINT STDMETHODCALLTYPE GetExceptionMode() override { return real->GetExceptionMode(); }

    void STDMETHODCALLTYPE GetImmediateContext1(ID3D11DeviceContext1** ppImmediateContext) override {
        ID3D11DeviceContext* ctx = nullptr;
        real->GetImmediateContext(&ctx);
        if (ctx) {
            ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)ppImmediateContext);
            ctx->Release();
        }
    }
    HRESULT STDMETHODCALLTYPE CreateDeferredContext1(UINT ContextFlags, ID3D11DeviceContext1** ppDeferredContext) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE CreateBlendState1(const D3D11_BLEND_DESC1* pBlendStateDesc, ID3D11BlendState1** ppBlendState) override {
        D3D11_BLEND_DESC desc = {};
        desc.AlphaToCoverageEnable = pBlendStateDesc->AlphaToCoverageEnable;
        desc.IndependentBlendEnable = pBlendStateDesc->IndependentBlendEnable;
        for (int i = 0; i < 8; i++) {
            desc.RenderTarget[i].BlendEnable = pBlendStateDesc->RenderTarget[i].BlendEnable;
            desc.RenderTarget[i].SrcBlend = pBlendStateDesc->RenderTarget[i].SrcBlend;
            desc.RenderTarget[i].DestBlend = pBlendStateDesc->RenderTarget[i].DestBlend;
            desc.RenderTarget[i].BlendOp = pBlendStateDesc->RenderTarget[i].BlendOp;
            desc.RenderTarget[i].SrcBlendAlpha = pBlendStateDesc->RenderTarget[i].SrcBlendAlpha;
            desc.RenderTarget[i].DestBlendAlpha = pBlendStateDesc->RenderTarget[i].DestBlendAlpha;
            desc.RenderTarget[i].BlendOpAlpha = pBlendStateDesc->RenderTarget[i].BlendOpAlpha;
            desc.RenderTarget[i].RenderTargetWriteMask = pBlendStateDesc->RenderTarget[i].RenderTargetWriteMask;
        }
        return real->CreateBlendState(&desc, (ID3D11BlendState**)ppBlendState);
    }
    HRESULT STDMETHODCALLTYPE CreateRasterizerState1(const D3D11_RASTERIZER_DESC1* pRasterizerDesc, ID3D11RasterizerState1** ppRasterizerState) override {
        D3D11_RASTERIZER_DESC desc = {};
        desc.FillMode = pRasterizerDesc->FillMode;
        desc.CullMode = pRasterizerDesc->CullMode;
        desc.FrontCounterClockwise = pRasterizerDesc->FrontCounterClockwise;
        desc.DepthBias = pRasterizerDesc->DepthBias;
        desc.DepthBiasClamp = pRasterizerDesc->DepthBiasClamp;
        desc.SlopeScaledDepthBias = pRasterizerDesc->SlopeScaledDepthBias;
        desc.DepthClipEnable = pRasterizerDesc->DepthClipEnable;
        desc.ScissorEnable = pRasterizerDesc->ScissorEnable;
        desc.MultisampleEnable = pRasterizerDesc->MultisampleEnable;
        desc.AntialiasedLineEnable = pRasterizerDesc->AntialiasedLineEnable;
        return real->CreateRasterizerState(&desc, (ID3D11RasterizerState**)ppRasterizerState);
    }
    HRESULT STDMETHODCALLTYPE CreateDeviceContextState(UINT Flags, const D3D_FEATURE_LEVEL* pFeatureLevels, UINT FeatureLevels, UINT SDKVersion, REFIID EmulatedInterface, D3D_FEATURE_LEVEL* pChosenFeatureLevel, ID3DDeviceContextState** ppContextState) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE OpenSharedResource1(HANDLE hResource, REFIID returnedInterface, void** ppResource) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE OpenSharedResourceByName(LPCWSTR lpName, DWORD dwDesiredAccess, REFIID returnedInterface, void** ppResource) override { return E_NOTIMPL; }
};

typedef HRESULT(STDMETHODCALLTYPE* PFN_QueryInterface)(IUnknown*, REFIID, void**);
PFN_QueryInterface oDevQI = nullptr;

HRESULT STDMETHODCALLTYPE hkDevQI(IUnknown* pThis, REFIID riid, void** ppv) {
    if (riid == __uuidof(ID3D11Device1) && ppv) {
        *ppv = new FakeDevice1((ID3D11Device*)pThis);
        return S_OK;
    }
    return oDevQI(pThis, riid, ppv);
}

void InstallHooks(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    g_MainDevice = dev;
    void** devVTable = *(void***)dev;
    void** ctxVTable = *(void***)ctx;

    if (!oDevQI) {
        MH_CreateHook(devVTable[0], hkDevQI, (void**)&oDevQI);
        MH_CreateHook(devVTable[8], hkCreateUAV, (void**)&oCreateUAV);
        MH_CreateHook(devVTable[15], hkCreatePS, (void**)&oCreatePS);
        MH_CreateHook(devVTable[18], hkCreateCS, (void**)&oCreateCS);
        MH_CreateHook(devVTable[33], hkCheckFeature, (void**)&oCheckFeature);
    }
    if (!oOMSetRT) {
        MH_CreateHook(ctxVTable[12], hkDrawIndexed, (void**)&oDrawIndexed);
        MH_CreateHook(ctxVTable[13], hkDraw, (void**)&oDraw);
        MH_CreateHook(ctxVTable[33], hkOMSetRT, (void**)&oOMSetRT);
        MH_CreateHook(ctxVTable[68], hkCSSetUAV, (void**)&oCSSetUAV);
    }
    MH_EnableHook(MH_ALL_HOOKS);
}

extern "C" HRESULT WINAPI Proxy_Dev(
    IDXGIAdapter* pAdapter, D3D_DRIVER_TYPE DriverType, HMODULE Software, UINT Flags,
    const D3D_FEATURE_LEVEL* pFeatureLevels, UINT FeatureLevels, UINT SDKVersion,
    ID3D11Device** ppDevice, D3D_FEATURE_LEVEL* pFeatureLevel, ID3D11DeviceContext** ppImmediateContext)
{
    D3D_FEATURE_LEVEL fl11_0 = D3D_FEATURE_LEVEL_11_0;
    D3D_FEATURE_LEVEL actualFL;
    HRESULT hr = oCreateDev(pAdapter, DriverType, Software, Flags, &fl11_0, 1, SDKVersion, ppDevice, &actualFL, ppImmediateContext);
    if (SUCCEEDED(hr) && ppDevice && *ppDevice && ppImmediateContext && *ppImmediateContext) {
        if (pFeatureLevel) *pFeatureLevel = D3D_FEATURE_LEVEL_11_1;
        InstallHooks(*ppDevice, *ppImmediateContext);
    }
    return hr;
}

extern "C" HRESULT WINAPI Proxy_DevSC(
    IDXGIAdapter* pAdapter, D3D_DRIVER_TYPE DriverType, HMODULE Software, UINT Flags,
    const D3D_FEATURE_LEVEL* pFeatureLevels, UINT FeatureLevels, UINT SDKVersion,
    const DXGI_SWAP_CHAIN_DESC* pSwapChainDesc, IDXGISwapChain** ppSwapChain,
    ID3D11Device** ppDevice, D3D_FEATURE_LEVEL* pFeatureLevel, ID3D11DeviceContext** ppImmediateContext)
{
    D3D_FEATURE_LEVEL fl11_0 = D3D_FEATURE_LEVEL_11_0;
    D3D_FEATURE_LEVEL actualFL;
    HRESULT hr = oCreateDevSC(pAdapter, DriverType, Software, Flags, &fl11_0, 1, SDKVersion, pSwapChainDesc, ppSwapChain, ppDevice, &actualFL, ppImmediateContext);
    if (SUCCEEDED(hr) && ppDevice && *ppDevice && ppImmediateContext && *ppImmediateContext) {
        if (pFeatureLevel) *pFeatureLevel = D3D_FEATURE_LEVEL_11_1;
        InstallHooks(*ppDevice, *ppImmediateContext);
    }
    return hr;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        char sysPath[MAX_PATH];
        GetSystemDirectoryA(sysPath, MAX_PATH);
        strcat_s(sysPath, "\\d3d11.dll");
        HMODULE hReal = LoadLibraryA(sysPath);
        if (hReal) {
            oCreateDev = (PFN_CreateDev)GetProcAddress(hReal, "D3D11CreateDevice");
            oCreateDevSC = (PFN_CreateDevSC)GetProcAddress(hReal, "D3D11CreateDeviceAndSwapChain");
        }
        MH_Initialize();
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        MH_Uninitialize();
    }
    return TRUE;
}
