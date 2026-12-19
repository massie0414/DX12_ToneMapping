// =====================================================================================
//  DirectX 12 トーンマッピング デモ 本体
// =====================================================================================

#include "ToneMappingApp.h"

#include "Scene.h"
#include "Screenshot.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <initializer_list>
#include <windowsx.h>

// FxCompile (Visual Studio の HLSL コンパイラ) が生成するシェーダーのバイトコード。
// $(IntDir)CompiledShaders\<ファイル名>.h に g_<ファイル名> という BYTE 配列として出力される。
#include "ExposureCS.h"
#include "FullscreenVS.h"
#include "GraphPS.h"
#include "HistogramCS.h"
#include "HudPS.h"
#include "ResolvePS.h"
#include "ScenePS.h"
#include "SceneVS.h"
#include "ShadowVS.h"
#include "SkyPS.h"
#include "ToneMapPS.h"

using namespace DirectX;

namespace
{
constexpr float kDefaultSunElevation = 35.0f;
constexpr float kDefaultSunAzimuth = 40.0f;
constexpr float kDefaultWhitePointEv = 3.0f; // W = 8
constexpr float kMinWhitePointEv = 0.0f;     // W = 1
constexpr float kMaxWhitePointEv = 10.0f;    // W = 1024

// 自動露出 (測光) のパラメータ
constexpr float kMeteringLowPercent = 0.10f;  // 暗い側の 10% は測光から除外
constexpr float kMeteringHighPercent = 0.85f; // 明るい側の 15% (窓・日だまり) も除外
constexpr float kAdaptSpeedUp = 3.0f;         // 明るい所へ: 速く順応
constexpr float kAdaptSpeedDown = 1.2f;       // 暗い所へ: ゆっくり順応

const wchar_t* const kOperatorNames[TM_Count] = {
    L"なし (Linear: 1.0 でクリップ)",
    L"Reinhard",
    L"Reinhard 拡張 (白色点つき)",
    L"Hable / Uncharted 2 フィルミック",
    L"ACES フィルミック (Hill 近似)",
    L"AMD Lottes",
    L"AgX",
};

const wchar_t* const kOperatorShortNames[TM_Count] = {
    L"なし (Linear)", L"Reinhard", L"Reinhard 拡張", L"Hable", L"ACES", L"Lottes", L"AgX",
};

const wchar_t* const kOperatorNotes[TM_Count] = {
    L"露出後に 1.0 を超えた部分はすべて真っ白に飛ぶ (比較用)",
    L"x/(1+x)。白には届かないので明部は残るが、全体にコントラストが低く眠い",
    L"白色点 W 以上を白に割り当てる。W を上げるほど明部の階調が残る",
    L"トゥとショルダーを持つフィルム調カーブ。W で白になる明るさを決める",
    L"映画業界標準 ACES (RRT+ODT) の近似。ショルダーは固定 (約 16 で白)",
    L"中間グレーの明るさを固定したまま、W でショルダー (明部の圧縮) を調整",
    L"Blender などで採用。対数空間のシグモイドで明部を自然に脱色。W は上限",
};

const bool kOperatorUsesWhite[TM_Count] = { false, false, true, true, false, true, true };

constexpr COLORREF kColorTitle = RGB(255, 255, 255);
constexpr COLORREF kColorText = RGB(230, 230, 230);
constexpr COLORREF kColorDim = RGB(165, 168, 175);
constexpr COLORREF kColorKey = RGB(140, 190, 255);
constexpr COLORREF kColorMain = RGB(255, 214, 90);     // グラフ: メインのカーブ
constexpr COLORREF kColorCompare = RGB(110, 210, 255); // グラフ: 比較のカーブ
constexpr COLORREF kColorMidGray = RGB(120, 230, 140);
constexpr COLORREF kColorWhitePt = RGB(255, 160, 70);
constexpr COLORREF kColorClip = RGB(255, 90, 120);
constexpr COLORREF kColorHist = RGB(140, 165, 205);

template <typename T>
T Clamp(T v, T lo, T hi)
{
    return std::min(std::max(v, lo), hi);
}

std::wstring Fmt(const wchar_t* fmt, ...)
{
    wchar_t buf[1024];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, args);
    va_end(args);
    return buf;
}

int Round(float v) { return static_cast<int>(std::lround(v)); }
} // namespace

// =====================================================================================
//  生成・破棄
// =====================================================================================

ToneMappingApp::ToneMappingApp(const AppOptions& options) : m_options(options)
{
    ResetSettings();
    ResetCamera();
    ApplyOptions();
}

ToneMappingApp::~ToneMappingApp()
{
    if (m_device && m_queue && m_fence && m_fenceEvent)
    {
        try
        {
            WaitForGpu();
        }
        catch (...)
        {
        }
    }
    for (auto& f : m_frames)
    {
        if (f.readback)
        {
            f.readback->Unmap(0, nullptr);
        }
    }
    if (m_fenceEvent)
    {
        CloseHandle(m_fenceEvent);
        m_fenceEvent = nullptr;
    }
#if defined(_DEBUG)
    DrainDebugMessages();
#endif
}

void ToneMappingApp::ResetSettings()
{
    m_operator = TM_ReinhardExtended;
    m_compareOperator = TM_Linear;
    m_whitePointEv = kDefaultWhitePointEv;
    m_autoExposure = true;
    m_exposureCompensationEv = 0.0f;
    m_manualEv = 0.0f;
    m_split = false;
    m_splitFraction = 0.5f;
    m_zebra = false;
    m_lampOn = true;
    m_autoPan = false;
    SetSun(kDefaultSunElevation, kDefaultSunAzimuth);
    m_resetAdaptation = true;
    m_hudDirty = true;
}

void ToneMappingApp::ResetCamera()
{
    m_camera.position = { 2.25f, 1.50f, -2.85f };
    m_camera.yaw = XMConvertToRadians(-42.0f);
    m_camera.pitch = XMConvertToRadians(-5.0f);
}

void ToneMappingApp::ApplyOptions()
{
    const AppOptions& o = m_options;
    if (o.op >= 0 && o.op < static_cast<int>(TM_Count))
    {
        m_operator = static_cast<uint32_t>(o.op);
    }
    if (o.compareOp >= 0 && o.compareOp < static_cast<int>(TM_Count))
    {
        m_compareOperator = static_cast<uint32_t>(o.compareOp);
    }
    if (o.whitePoint > 0.0f)
    {
        m_whitePointEv = Clamp(std::log2(o.whitePoint), kMinWhitePointEv, kMaxWhitePointEv);
    }
    if (o.hasExposureEv)
    {
        m_exposureCompensationEv = o.exposureEv;
    }
    if (o.hasManualEv)
    {
        m_autoExposure = false;
        m_manualEv = o.manualEv;
    }
    m_split = o.split;
    m_zebra = o.zebra;
    m_showHud = !o.hideHud;
    m_showGraph = !o.hideGraph;
    m_lampOn = !o.lampOff;
    if (o.hasSun)
    {
        SetSun(o.sunElevation, o.sunAzimuth);
    }
    if (o.hasCamera)
    {
        m_camera.position = { o.camera[0], o.camera[1], o.camera[2] };
        m_camera.yaw = XMConvertToRadians(o.camera[3]);
        m_camera.pitch = XMConvertToRadians(o.camera[4]);
    }
}

void ToneMappingApp::Initialize(HWND hwnd)
{
    m_hwnd = hwnd;
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    m_width = std::max<UINT>(1, static_cast<UINT>(rc.right - rc.left));
    m_height = std::max<UINT>(1, static_cast<UINT>(rc.bottom - rc.top));
    m_dpiScale = static_cast<float>(GetDpiForWindow(hwnd)) / 96.0f;

    CreateDevice();
    CreateSwapChain();
    CreateDescriptorHeaps();
    CreateFrameResources();
    CreateRootSignature();
    CreatePipelines();
    CreateStaticResources();
    CreateSizeDependentResources();
    UpdateLayout();

    m_lastTime = std::chrono::steady_clock::now();
    m_initialized = true;
}

// =====================================================================================
//  デバイス・スワップチェーン
// =====================================================================================

void ToneMappingApp::CreateDevice()
{
    UINT factoryFlags = 0;
#if defined(_DEBUG)
    {
        // デバッグレイヤー (Windows の「グラフィックス ツール」が必要。無ければ黙って続行)
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
        {
            debug->EnableDebugLayer();
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
        }
    }
#endif
    ThrowIfFailed(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory)));

    if (!m_options.warp)
    {
        // 高性能 GPU を優先して選ぶ (ノート PC の dGPU など)
        for (UINT i = 0;
             m_factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&m_adapter)) !=
             DXGI_ERROR_NOT_FOUND;
             ++i)
        {
            DXGI_ADAPTER_DESC1 desc = {};
            m_adapter->GetDesc1(&desc);
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0 &&
                SUCCEEDED(D3D12CreateDevice(m_adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device))))
            {
                break;
            }
            m_adapter.Reset();
        }
    }
    if (!m_device)
    {
        // ハードウェアが使えない場合は WARP (ソフトウェア実装)
        ThrowIfFailed(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&m_adapter)));
        ThrowIfFailed(D3D12CreateDevice(m_adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)));
    }

    DXGI_ADAPTER_DESC1 desc = {};
    m_adapter->GetDesc1(&desc);
    m_adapterName = desc.Description;

#if defined(_DEBUG)
    const bool hasInfoQueue = SUCCEEDED(m_device.As(&m_infoQueue));
    if (hasInfoQueue && IsDebuggerPresent())
    {
        m_infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);
        m_infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, TRUE);
    }
    if (!m_options.debugLogPath.empty())
    {
        FILE* file = nullptr;
        if (_wfopen_s(&file, m_options.debugLogPath.c_str(), L"w") == 0 && file)
        {
            std::fprintf(file, "D3D12 debug layer: %s\n", hasInfoQueue ? "enabled" : "NOT available");
            std::fclose(file);
        }
    }
#endif

    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    ThrowIfFailed(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_queue)));

    ThrowIfFailed(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)));
    m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!m_fenceEvent)
    {
        ThrowIfFailed(HRESULT_FROM_WIN32(GetLastError()));
    }
}

void ToneMappingApp::CreateSwapChain()
{
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = m_width;
    desc.Height = m_height;
    desc.Format = kBackBufferFormat;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = kFrameCount;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    ComPtr<IDXGISwapChain1> swapChain1;
    ThrowIfFailed(m_factory->CreateSwapChainForHwnd(m_queue.Get(), m_hwnd, &desc, nullptr, nullptr, &swapChain1));
    // Alt+Enter は自前でボーダーレス全画面に切り替える
    ThrowIfFailed(m_factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER));
    ThrowIfFailed(swapChain1.As(&m_swapChain));
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
}

void ToneMappingApp::CreateDescriptorHeaps()
{
    D3D12_DESCRIPTOR_HEAP_DESC desc = {};
    desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    desc.NumDescriptors = RtvCount;
    ThrowIfFailed(m_device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&m_rtvHeap)));

    desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    desc.NumDescriptors = DsvCount;
    ThrowIfFailed(m_device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&m_dsvHeap)));

    desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    desc.NumDescriptors = DescriptorCount;
    desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    ThrowIfFailed(m_device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&m_srvHeap)));

    m_rtvStride = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    m_dsvStride = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    m_srvStride = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
}

void ToneMappingApp::CreateFrameResources()
{
    for (FrameContext& f : m_frames)
    {
        ThrowIfFailed(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.allocator)));

        f.constantBuffer = CreateBuffer(kConstantBufferSize, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        const D3D12_RANGE noRead = { 0, 0 };
        ThrowIfFailed(f.constantBuffer->Map(0, &noRead, reinterpret_cast<void**>(&f.constantData)));

        f.readback = CreateBuffer(256, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        void* mapped = nullptr;
        ThrowIfFailed(f.readback->Map(0, nullptr, &mapped));
        f.readbackData = static_cast<const uint8_t*>(mapped);
    }

    ThrowIfFailed(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_frames[0].allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&m_cmdList)));
    ThrowIfFailed(m_cmdList->Close());
}

// =====================================================================================
//  ルートシグネチャ・パイプライン
// =====================================================================================

void ToneMappingApp::CreateRootSignature()
{
    // すべてのパスで共通のルートシグネチャ
    //   [0] b0 シーン定数   [1] b1 ポスト定数
    //   [2] t0-t5 (SRV テーブル)   [3] u0-u2 (UAV テーブル)
    D3D12_DESCRIPTOR_RANGE ranges[2] = {};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = SRV_MsaaScene + 1;
    ranges[0].BaseShaderRegister = 0;
    ranges[0].RegisterSpace = 0;
    ranges[0].OffsetInDescriptorsFromTableStart = 0;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = DescriptorCount - UAV_Histogram;
    ranges[1].BaseShaderRegister = 0;
    ranges[1].RegisterSpace = 0;
    ranges[1].OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER params[4] = {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].Descriptor.ShaderRegister = 0;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[1].Descriptor.ShaderRegister = 1;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[2].DescriptorTable.NumDescriptorRanges = 1;
    params[2].DescriptorTable.pDescriptorRanges = &ranges[0];
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[3].DescriptorTable.NumDescriptorRanges = 1;
    params[3].DescriptorTable.pDescriptorRanges = &ranges[1];
    params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_STATIC_SAMPLER_DESC samplers[3] = {};
    for (UINT i = 0; i < 3; ++i)
    {
        samplers[i].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samplers[i].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[i].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[i].MipLODBias = 0.0f;
        samplers[i].MaxAnisotropy = 1;
        samplers[i].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        samplers[i].BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
        samplers[i].MinLOD = 0.0f;
        samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
        samplers[i].ShaderRegister = i;
        samplers[i].RegisterSpace = 0;
        samplers[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }
    samplers[1].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    // s2: シャドウマップ用の比較サンプラー (範囲外は「影なし」)
    samplers[2].Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    samplers[2].AddressU = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    samplers[2].AddressV = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    samplers[2].AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    samplers[2].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;

    D3D12_ROOT_SIGNATURE_DESC desc = {};
    desc.NumParameters = _countof(params);
    desc.pParameters = params;
    desc.NumStaticSamplers = _countof(samplers);
    desc.pStaticSamplers = samplers;
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> blob;
    ComPtr<ID3DBlob> error;
    const HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error);
    if (FAILED(hr))
    {
        if (error)
        {
            OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer()));
        }
        ThrowIfFailed(hr);
    }
    ThrowIfFailed(m_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&m_rootSignature)));
}

void ToneMappingApp::CreatePipelines()
{
    const D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 36, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "MATERIAL", 0, DXGI_FORMAT_R32_UINT, 0, 44, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    auto baseDesc = [this]() {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
        d.pRootSignature = m_rootSignature.Get();
        d.BlendState.AlphaToCoverageEnable = FALSE;
        d.BlendState.IndependentBlendEnable = FALSE;
        for (D3D12_RENDER_TARGET_BLEND_DESC& rt : d.BlendState.RenderTarget)
        {
            rt.BlendEnable = FALSE;
            rt.LogicOpEnable = FALSE;
            rt.SrcBlend = D3D12_BLEND_ONE;
            rt.DestBlend = D3D12_BLEND_ZERO;
            rt.BlendOp = D3D12_BLEND_OP_ADD;
            rt.SrcBlendAlpha = D3D12_BLEND_ONE;
            rt.DestBlendAlpha = D3D12_BLEND_ZERO;
            rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            rt.LogicOp = D3D12_LOGIC_OP_NOOP;
            rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        }
        d.SampleMask = UINT_MAX;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.FrontCounterClockwise = FALSE;
        d.RasterizerState.DepthBias = 0;
        d.RasterizerState.DepthBiasClamp = 0.0f;
        d.RasterizerState.SlopeScaledDepthBias = 0.0f;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.RasterizerState.MultisampleEnable = FALSE;
        d.RasterizerState.AntialiasedLineEnable = FALSE;
        d.RasterizerState.ForcedSampleCount = 0;
        d.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
        d.DepthStencilState.DepthEnable = FALSE;
        d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        d.DepthStencilState.StencilEnable = FALSE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.SampleDesc.Count = 1;
        d.SampleDesc.Quality = 0;
        return d;
    };
    auto create = [this](const D3D12_GRAPHICS_PIPELINE_STATE_DESC& d, ComPtr<ID3D12PipelineState>& out) {
        ThrowIfFailed(m_device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&out)));
    };
    const D3D12_SHADER_BYTECODE fullscreenVS = { g_FullscreenVS, sizeof(g_FullscreenVS) };

    // シャドウマップ (深度のみ)
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = baseDesc();
        d.VS = { g_ShadowVS, sizeof(g_ShadowVS) };
        d.InputLayout = { inputLayout, _countof(inputLayout) };
        d.RasterizerState.SlopeScaledDepthBias = 1.5f;
        d.DepthStencilState.DepthEnable = TRUE;
        d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        d.NumRenderTargets = 0;
        d.DSVFormat = kDepthFormat;
        create(d, m_psoShadow);
    }
    // シーン (HDR, MSAA, Reversed-Z)
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = baseDesc();
        d.VS = { g_SceneVS, sizeof(g_SceneVS) };
        d.PS = { g_ScenePS, sizeof(g_ScenePS) };
        d.InputLayout = { inputLayout, _countof(inputLayout) };
        d.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
        d.RasterizerState.MultisampleEnable = TRUE;
        d.DepthStencilState.DepthEnable = TRUE;
        d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = kHdrFormat;
        d.DSVFormat = kDepthFormat;
        d.SampleDesc.Count = kMsaaSamples;
        create(d, m_psoScene);
    }
    // 空 (深度 = 遠方面の画素だけに描く)
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = baseDesc();
        d.VS = fullscreenVS;
        d.PS = { g_SkyPS, sizeof(g_SkyPS) };
        d.RasterizerState.MultisampleEnable = TRUE;
        d.DepthStencilState.DepthEnable = TRUE;
        d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = kHdrFormat;
        d.DSVFormat = kDepthFormat;
        d.SampleDesc.Count = kMsaaSamples;
        create(d, m_psoSky);
    }
    // MSAA リゾルブ
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = baseDesc();
        d.VS = fullscreenVS;
        d.PS = { g_ResolvePS, sizeof(g_ResolvePS) };
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = kHdrFormat;
        create(d, m_psoResolve);
    }
    // トーンマッピング
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = baseDesc();
        d.VS = fullscreenVS;
        d.PS = { g_ToneMapPS, sizeof(g_ToneMapPS) };
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = kBackBufferFormat;
        create(d, m_psoToneMap);
    }
    // グラフ・HUD (乗算済みアルファで合成)
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = baseDesc();
        d.VS = fullscreenVS;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = kBackBufferFormat;
        D3D12_RENDER_TARGET_BLEND_DESC& rt = d.BlendState.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = D3D12_BLEND_ONE;
        rt.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = D3D12_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D12_BLEND_ONE;
        rt.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;

        d.PS = { g_GraphPS, sizeof(g_GraphPS) };
        create(d, m_psoGraph);
        d.PS = { g_HudPS, sizeof(g_HudPS) };
        create(d, m_psoHud);
    }
    // コンピュート: 輝度ヒストグラム / 自動露出
    {
        D3D12_COMPUTE_PIPELINE_STATE_DESC d = {};
        d.pRootSignature = m_rootSignature.Get();
        d.CS = { g_HistogramCS, sizeof(g_HistogramCS) };
        ThrowIfFailed(m_device->CreateComputePipelineState(&d, IID_PPV_ARGS(&m_psoHistogram)));
        d.CS = { g_ExposureCS, sizeof(g_ExposureCS) };
        ThrowIfFailed(m_device->CreateComputePipelineState(&d, IID_PPV_ARGS(&m_psoExposure)));
    }
}

// =====================================================================================
//  リソース
// =====================================================================================

ComPtr<ID3D12Resource> ToneMappingApp::CreateBuffer(UINT64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state,
                                                    D3D12_RESOURCE_FLAGS flags)
{
    const D3D12_HEAP_PROPERTIES hp = d3d::HeapProperties(heap);
    const D3D12_RESOURCE_DESC desc = d3d::BufferDesc(size, flags);
    ComPtr<ID3D12Resource> resource;
    ThrowIfFailed(m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                                    IID_PPV_ARGS(&resource)));
    return resource;
}

void ToneMappingApp::CreateStaticResources()
{
    const SceneData scene = BuildScene();
    const UINT64 vbSize = scene.vertices.size() * sizeof(Vertex);
    const UINT64 ibSize = scene.indices.size() * sizeof(uint32_t);
    const UINT64 histSize = kHistogramBins * sizeof(uint32_t);
    m_indexCount = static_cast<UINT>(scene.indices.size());

    // バッファは COMMON で作成する (バッファの初期ステートは常に COMMON 扱い)
    m_vertexBuffer.resource = CreateBuffer(vbSize, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON);
    m_indexBuffer.resource = CreateBuffer(ibSize, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON);
    m_histogram.resource = CreateBuffer(histSize, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
                                        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    m_exposureBuffer.resource = CreateBuffer(sizeof(ExposureData), D3D12_HEAP_TYPE_DEFAULT,
                                             D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    m_histogramDisplay.resource = CreateBuffer(histSize, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
                                               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);

    // シャドウマップ (R32_TYPELESS: DSV は D32_FLOAT, SRV は R32_FLOAT で見る)
    {
        const D3D12_HEAP_PROPERTIES hp = d3d::HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
        const D3D12_RESOURCE_DESC desc = d3d::Texture2DDesc(DXGI_FORMAT_R32_TYPELESS, kShadowMapSize, kShadowMapSize, 1,
                                                            D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        D3D12_CLEAR_VALUE clear = {};
        clear.Format = kDepthFormat;
        clear.DepthStencil.Depth = 1.0f;
        ThrowIfFailed(m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc,
                                                        D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                                                        IID_PPV_ARGS(&m_shadowMap.resource)));
        m_shadowMap.state = D3D12_RESOURCE_STATE_DEPTH_WRITE;

        D3D12_DEPTH_STENCIL_VIEW_DESC dsv = {};
        dsv.Format = kDepthFormat;
        dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        m_device->CreateDepthStencilView(m_shadowMap.Get(), &dsv, DsvHandle(DSV_Shadow));

        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = DXGI_FORMAT_R32_FLOAT;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        m_device->CreateShaderResourceView(m_shadowMap.Get(), &srv, SrvCpuHandle(SRV_ShadowMap));
    }

    // バッファのビュー
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = DXGI_FORMAT_UNKNOWN;
        srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Buffer.FirstElement = 0;
        srv.Buffer.NumElements = 1;
        srv.Buffer.StructureByteStride = sizeof(ExposureData);
        m_device->CreateShaderResourceView(m_exposureBuffer.Get(), &srv, SrvCpuHandle(SRV_Exposure));
        srv.Buffer.NumElements = kHistogramBins;
        srv.Buffer.StructureByteStride = sizeof(float);
        m_device->CreateShaderResourceView(m_histogramDisplay.Get(), &srv, SrvCpuHandle(SRV_HistogramDisplay));

        D3D12_UNORDERED_ACCESS_VIEW_DESC uav = {};
        uav.Format = DXGI_FORMAT_UNKNOWN;
        uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        uav.Buffer.FirstElement = 0;
        uav.Buffer.NumElements = kHistogramBins;
        uav.Buffer.StructureByteStride = sizeof(uint32_t);
        m_device->CreateUnorderedAccessView(m_histogram.Get(), nullptr, &uav, SrvCpuHandle(UAV_Histogram));
        m_device->CreateUnorderedAccessView(m_histogramDisplay.Get(), nullptr, &uav, SrvCpuHandle(UAV_HistogramDisplay));
        uav.Buffer.NumElements = 1;
        uav.Buffer.StructureByteStride = sizeof(ExposureData);
        m_device->CreateUnorderedAccessView(m_exposureBuffer.Get(), nullptr, &uav, SrvCpuHandle(UAV_Exposure));
    }

    // 初期データのアップロード
    ExposureData initialExposure = {};
    initialExposure.adaptedLuminance = 0.25f;
    initialExposure.targetLuminance = 0.25f;
    initialExposure.exposure = 0.72f;

    const UINT64 offVb = 0;
    const UINT64 offIb = d3d::AlignUp(offVb + vbSize, 256);
    const UINT64 offZero = d3d::AlignUp(offIb + ibSize, 256);
    const UINT64 offExposure = d3d::AlignUp(offZero + histSize, 256);
    const UINT64 uploadSize = offExposure + 256;
    ComPtr<ID3D12Resource> upload = CreateBuffer(uploadSize, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    {
        uint8_t* p = nullptr;
        const D3D12_RANGE noRead = { 0, 0 };
        ThrowIfFailed(upload->Map(0, &noRead, reinterpret_cast<void**>(&p)));
        std::memcpy(p + offVb, scene.vertices.data(), static_cast<size_t>(vbSize));
        std::memcpy(p + offIb, scene.indices.data(), static_cast<size_t>(ibSize));
        std::memset(p + offZero, 0, static_cast<size_t>(histSize));
        std::memcpy(p + offExposure, &initialExposure, sizeof(initialExposure));
        upload->Unmap(0, nullptr);
    }

    FrameContext& frame = m_frames[m_frameIndex];
    ThrowIfFailed(frame.allocator->Reset());
    ThrowIfFailed(m_cmdList->Reset(frame.allocator.Get(), nullptr));
    {
        ID3D12GraphicsCommandList* cl = m_cmdList.Get();
        d3d::BarrierBatch bb;
        bb.Transition(m_vertexBuffer, D3D12_RESOURCE_STATE_COPY_DEST);
        bb.Transition(m_indexBuffer, D3D12_RESOURCE_STATE_COPY_DEST);
        bb.Transition(m_histogram, D3D12_RESOURCE_STATE_COPY_DEST);
        bb.Transition(m_histogramDisplay, D3D12_RESOURCE_STATE_COPY_DEST);
        bb.Transition(m_exposureBuffer, D3D12_RESOURCE_STATE_COPY_DEST);
        bb.Flush(cl);
        cl->CopyBufferRegion(m_vertexBuffer.Get(), 0, upload.Get(), offVb, vbSize);
        cl->CopyBufferRegion(m_indexBuffer.Get(), 0, upload.Get(), offIb, ibSize);
        cl->CopyBufferRegion(m_histogram.Get(), 0, upload.Get(), offZero, histSize);
        cl->CopyBufferRegion(m_histogramDisplay.Get(), 0, upload.Get(), offZero, histSize);
        cl->CopyBufferRegion(m_exposureBuffer.Get(), 0, upload.Get(), offExposure, sizeof(ExposureData));
        bb.Transition(m_vertexBuffer, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        bb.Transition(m_indexBuffer, D3D12_RESOURCE_STATE_INDEX_BUFFER);
        bb.Flush(cl);
        ThrowIfFailed(cl->Close());
    }
    ID3D12CommandList* lists[] = { m_cmdList.Get() };
    m_queue->ExecuteCommandLists(1, lists);
    WaitForGpu();

    // バッファは ExecuteCommandLists の完了時に COMMON へ戻る (state decay)
    m_vertexBuffer.state = D3D12_RESOURCE_STATE_COMMON;
    m_indexBuffer.state = D3D12_RESOURCE_STATE_COMMON;
    m_histogram.state = D3D12_RESOURCE_STATE_COMMON;
    m_histogramDisplay.state = D3D12_RESOURCE_STATE_COMMON;
    m_exposureBuffer.state = D3D12_RESOURCE_STATE_COMMON;

    m_vbView.BufferLocation = m_vertexBuffer.Get()->GetGPUVirtualAddress();
    m_vbView.SizeInBytes = static_cast<UINT>(vbSize);
    m_vbView.StrideInBytes = sizeof(Vertex);
    m_ibView.BufferLocation = m_indexBuffer.Get()->GetGPUVirtualAddress();
    m_ibView.SizeInBytes = static_cast<UINT>(ibSize);
    m_ibView.Format = DXGI_FORMAT_R32_UINT;
}

void ToneMappingApp::CreateSizeDependentResources()
{
    const D3D12_HEAP_PROPERTIES hpDefault = d3d::HeapProperties(D3D12_HEAP_TYPE_DEFAULT);

    for (UINT i = 0; i < kFrameCount; ++i)
    {
        ThrowIfFailed(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_backBuffers[i].resource)));
        m_backBuffers[i].state = D3D12_RESOURCE_STATE_PRESENT;
        m_device->CreateRenderTargetView(m_backBuffers[i].Get(), nullptr, RtvHandle(RTV_BackBuffer0 + i));
    }

    // HDR シーン (4x MSAA)
    {
        const D3D12_RESOURCE_DESC desc =
            d3d::Texture2DDesc(kHdrFormat, m_width, m_height, kMsaaSamples, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_CLEAR_VALUE clear = {};
        clear.Format = kHdrFormat;
        ThrowIfFailed(m_device->CreateCommittedResource(&hpDefault, D3D12_HEAP_FLAG_NONE, &desc,
                                                        D3D12_RESOURCE_STATE_RENDER_TARGET, &clear,
                                                        IID_PPV_ARGS(&m_msaaColor.resource)));
        m_msaaColor.state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        m_device->CreateRenderTargetView(m_msaaColor.Get(), nullptr, RtvHandle(RTV_MsaaScene));

        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = kHdrFormat;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        m_device->CreateShaderResourceView(m_msaaColor.Get(), &srv, SrvCpuHandle(SRV_MsaaScene));
    }
    // 深度 (4x MSAA, Reversed-Z なので 0 でクリア)
    {
        const D3D12_RESOURCE_DESC desc =
            d3d::Texture2DDesc(kDepthFormat, m_width, m_height, kMsaaSamples,
                               D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
        D3D12_CLEAR_VALUE clear = {};
        clear.Format = kDepthFormat;
        clear.DepthStencil.Depth = 0.0f;
        ThrowIfFailed(m_device->CreateCommittedResource(&hpDefault, D3D12_HEAP_FLAG_NONE, &desc,
                                                        D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                                                        IID_PPV_ARGS(&m_msaaDepth.resource)));
        m_msaaDepth.state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        m_device->CreateDepthStencilView(m_msaaDepth.Get(), nullptr, DsvHandle(DSV_Scene));
    }
    // リゾルブ後の HDR シーン
    {
        const D3D12_RESOURCE_DESC desc =
            d3d::Texture2DDesc(kHdrFormat, m_width, m_height, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_CLEAR_VALUE clear = {};
        clear.Format = kHdrFormat;
        ThrowIfFailed(m_device->CreateCommittedResource(&hpDefault, D3D12_HEAP_FLAG_NONE, &desc,
                                                        D3D12_RESOURCE_STATE_RENDER_TARGET, &clear,
                                                        IID_PPV_ARGS(&m_hdrScene.resource)));
        m_hdrScene.state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        m_device->CreateRenderTargetView(m_hdrScene.Get(), nullptr, RtvHandle(RTV_HdrScene));

        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = kHdrFormat;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        m_device->CreateShaderResourceView(m_hdrScene.Get(), &srv, SrvCpuHandle(SRV_HdrScene));
    }
    // HUD テクスチャ (GDI で描いた文字を毎回アップロードする)
    {
        const D3D12_RESOURCE_DESC desc = d3d::Texture2DDesc(kHudFormat, m_width, m_height);
        ThrowIfFailed(m_device->CreateCommittedResource(&hpDefault, D3D12_HEAP_FLAG_NONE, &desc,
                                                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                        IID_PPV_ARGS(&m_hudTexture.resource)));
        m_hudTexture.state = D3D12_RESOURCE_STATE_COPY_DEST;

        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = kHudFormat;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        m_device->CreateShaderResourceView(m_hudTexture.Get(), &srv, SrvCpuHandle(SRV_Hud));

        UINT64 total = 0;
        m_device->GetCopyableFootprints(&desc, 0, 1, 0, &m_hudFootprint, nullptr, nullptr, &total);
        for (FrameContext& f : m_frames)
        {
            f.hudUpload = CreateBuffer(total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            const D3D12_RANGE noRead = { 0, 0 };
            ThrowIfFailed(f.hudUpload->Map(0, &noRead, reinterpret_cast<void**>(&f.hudData)));
            f.hudPending = false;
        }
    }

    m_hud.Resize(static_cast<int>(m_width), static_cast<int>(m_height));
    m_hudDirty = true;
}

void ToneMappingApp::ReleaseSizeDependentResources()
{
    for (GpuResource& b : m_backBuffers)
    {
        b.Reset();
    }
    m_msaaColor.Reset();
    m_msaaDepth.Reset();
    m_hdrScene.Reset();
    m_hudTexture.Reset();
    for (FrameContext& f : m_frames)
    {
        if (f.hudUpload)
        {
            f.hudUpload->Unmap(0, nullptr);
        }
        f.hudUpload.Reset();
        f.hudData = nullptr;
        f.hudPending = false;
    }
    m_captureReadback.Reset();
}

void ToneMappingApp::Resize(UINT width, UINT height)
{
    width = std::max(width, 1u);
    height = std::max(height, 1u);
    if (width == m_width && height == m_height)
    {
        return;
    }

    WaitForGpu();
    ReleaseSizeDependentResources();

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    ThrowIfFailed(m_swapChain->GetDesc1(&desc));
    ThrowIfFailed(m_swapChain->ResizeBuffers(kFrameCount, width, height, desc.Format, desc.Flags));
    m_width = width;
    m_height = height;
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();

    CreateSizeDependentResources();
    UpdateLayout();
}

void ToneMappingApp::UpdateLayout()
{
    const float w = static_cast<float>(m_width);
    const float h = static_cast<float>(m_height);
    // DPI に合わせつつ、小さいウィンドウでは UI を少し縮める
    const float fit = Clamp(std::min(w / (1280.0f * m_dpiScale), h / (720.0f * m_dpiScale)), 0.7f, 1.0f);
    m_uiScale = m_dpiScale * fit;
    const float s = m_uiScale;

    m_graphW = std::round(500.0f * s);
    m_graphH = std::round(290.0f * s);
    m_graphX = std::round(w - m_graphW - 16.0f * s);
    m_graphY = std::round(h - m_graphH - 16.0f * s);
    m_plot = { std::round(46.0f * s), std::round(36.0f * s), std::round(m_graphW - 14.0f * s),
               std::round(m_graphH - 58.0f * s) };
    m_hudDirty = true;
}

// =====================================================================================
//  ディスクリプタ・定数バッファのヘルパー
// =====================================================================================

D3D12_CPU_DESCRIPTOR_HANDLE ToneMappingApp::RtvHandle(UINT index) const
{
    D3D12_CPU_DESCRIPTOR_HANDLE h = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(index) * m_rtvStride;
    return h;
}

D3D12_CPU_DESCRIPTOR_HANDLE ToneMappingApp::DsvHandle(UINT index) const
{
    D3D12_CPU_DESCRIPTOR_HANDLE h = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(index) * m_dsvStride;
    return h;
}

D3D12_CPU_DESCRIPTOR_HANDLE ToneMappingApp::SrvCpuHandle(UINT index) const
{
    D3D12_CPU_DESCRIPTOR_HANDLE h = m_srvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(index) * m_srvStride;
    return h;
}

D3D12_GPU_DESCRIPTOR_HANDLE ToneMappingApp::SrvGpuHandle(UINT index) const
{
    D3D12_GPU_DESCRIPTOR_HANDLE h = m_srvHeap->GetGPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<UINT64>(index) * m_srvStride;
    return h;
}

D3D12_GPU_VIRTUAL_ADDRESS ToneMappingApp::PushConstants(FrameContext& frame, const void* data, size_t size)
{
    const UINT64 aligned = d3d::AlignUp(size, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    if (frame.constantOffset + aligned > kConstantBufferSize)
    {
        throw std::runtime_error("constant buffer overflow");
    }
    std::memcpy(frame.constantData + frame.constantOffset, data, size);
    const D3D12_GPU_VIRTUAL_ADDRESS va = frame.constantBuffer->GetGPUVirtualAddress() + frame.constantOffset;
    frame.constantOffset += aligned;
    return va;
}

// =====================================================================================
//  同期
// =====================================================================================

void ToneMappingApp::WaitForGpu()
{
    const UINT64 value = ++m_fenceCounter;
    ThrowIfFailed(m_queue->Signal(m_fence.Get(), value));
    if (m_fence->GetCompletedValue() < value)
    {
        ThrowIfFailed(m_fence->SetEventOnCompletion(value, m_fenceEvent));
        WaitForSingleObjectEx(m_fenceEvent, INFINITE, FALSE);
    }
    for (FrameContext& f : m_frames)
    {
        f.fenceValue = value;
    }
}

void ToneMappingApp::MoveToNextFrame()
{
    const UINT64 value = ++m_fenceCounter;
    ThrowIfFailed(m_queue->Signal(m_fence.Get(), value));
    m_frames[m_frameIndex].fenceValue = value;

    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
    const UINT64 wait = m_frames[m_frameIndex].fenceValue;
    if (m_fence->GetCompletedValue() < wait)
    {
        ThrowIfFailed(m_fence->SetEventOnCompletion(wait, m_fenceEvent));
        WaitForSingleObjectEx(m_fenceEvent, INFINITE, FALSE);
    }
}

// =====================================================================================
//  毎フレームの処理
// =====================================================================================

void ToneMappingApp::Tick()
{
    if (!m_initialized || m_quit || m_minimized)
    {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - m_lastTime).count();
    m_lastTime = now;
    dt = Clamp(dt, 0.0f, 0.1f);
    m_time += dt;

    m_fpsAccumTime += dt;
    ++m_fpsAccumFrames;
    if (m_fpsAccumTime >= 0.5f)
    {
        m_fps = static_cast<float>(m_fpsAccumFrames) / m_fpsAccumTime;
        m_frameMs = 1000.0f * m_fpsAccumTime / static_cast<float>(m_fpsAccumFrames);
        m_fpsAccumTime = 0.0f;
        m_fpsAccumFrames = 0;
    }

    UpdateCamera(dt);

    FrameContext& frame = m_frames[m_frameIndex];

    // 2 フレーム前にこのスロットへ書き込まれた露出情報を読む (HUD 表示用)
    if (frame.readbackValid)
    {
        std::memcpy(&m_lastExposure, frame.readbackData, sizeof(ExposureData));
        m_hasExposure = true;
    }

    // コマンドラインで --capture が指定されていれば、指定フレームで保存して終了
    if (!m_options.capturePath.empty() && !m_captureRequested &&
        m_frameNumber + 1 == static_cast<uint64_t>(m_options.captureFrames))
    {
        m_captureRequested = true;
        m_capturePath = m_options.capturePath;
        m_exitAfterCapture = true;
    }

    UpdateHud(frame, dt);
    UpdateFrameConstants();
    UpdatePostConstants(dt);
    RecordCommands(frame);

    ID3D12CommandList* lists[] = { m_cmdList.Get() };
    m_queue->ExecuteCommandLists(1, lists);
    frame.readbackValid = true;
    m_resetAdaptation = false;

    if (m_captureRequested)
    {
        WaitForGpu();
        const bool saved = SaveCapture(m_capturePath);
        m_captureRequested = false;
        if (m_exitAfterCapture)
        {
            if (!saved)
            {
                throw std::runtime_error("スクリーンショット (PNG) の保存に失敗しました");
            }
            PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        }
    }

    const HRESULT hr = m_swapChain->Present(1, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)
    {
        throw HrError(m_device->GetDeviceRemovedReason(), "Present (device removed)", __FILE__, __LINE__);
    }
    ThrowIfFailed(hr);

    MoveToNextFrame();
    ++m_frameNumber;

#if defined(_DEBUG)
    DrainDebugMessages();
#endif
}

void ToneMappingApp::UpdateCamera(float dt)
{
    using namespace SceneLayout;

    if (GetForegroundWindow() == m_hwnd)
    {
        auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        const float speed = (down(VK_SHIFT) ? 3.0f : 1.2f) * dt;
        const float sy = std::sin(m_camera.yaw);
        const float cy = std::cos(m_camera.yaw);
        XMFLOAT3& p = m_camera.position;
        if (down('W'))
        {
            p.x += sy * speed;
            p.z += cy * speed;
        }
        if (down('S'))
        {
            p.x -= sy * speed;
            p.z -= cy * speed;
        }
        if (down('D'))
        {
            p.x += cy * speed;
            p.z -= sy * speed;
        }
        if (down('A'))
        {
            p.x -= cy * speed;
            p.z += sy * speed;
        }
        if (down('E'))
        {
            p.y += speed;
        }
        if (down('Q'))
        {
            p.y -= speed;
        }
    }
    // 部屋の中に留める
    XMFLOAT3& p = m_camera.position;
    p.x = Clamp(p.x, RoomMinX + 0.25f, RoomMaxX - 0.25f);
    p.y = Clamp(p.y, 0.25f, RoomHeight - 0.2f);
    p.z = Clamp(p.z, RoomMinZ + 0.25f, RoomMaxZ - 0.3f);

    if (m_autoPan)
    {
        // 窓と部屋の奥を行き来して「目の順応」を見せる
        m_autoPanTime += dt;
        m_camera.yaw = m_autoPanBaseYaw + 0.75f * std::sin(m_autoPanTime * XM_2PI / 14.0f);
    }
}

void ToneMappingApp::SetSun(float elevationDeg, float azimuthDeg)
{
    m_sunElevation = Clamp(elevationDeg, 3.0f, 88.0f);
    while (azimuthDeg > 180.0f)
    {
        azimuthDeg -= 360.0f;
    }
    while (azimuthDeg <= -180.0f)
    {
        azimuthDeg += 360.0f;
    }
    m_sunAzimuth = azimuthDeg;
    m_shadowDirty = true;
}

float ToneMappingApp::WhitePoint() const
{
    return std::exp2(m_whitePointEv);
}

void ToneMappingApp::UpdateFrameConstants()
{
    using namespace SceneLayout;
    FrameConstants& c = m_frameConstants;

    const float aspect = static_cast<float>(m_width) / static_cast<float>(m_height);
    const XMMATRIX viewProj = XMMatrixMultiply(m_camera.View(), m_camera.Projection(aspect));
    XMStoreFloat4x4(&c.viewProj, viewProj);
    XMStoreFloat4x4(&c.invViewProj, XMMatrixInverse(nullptr, viewProj));
    c.cameraPos = m_camera.position;
    c.time = static_cast<float>(m_time);

    // ---- 太陽 ----
    const float el = XMConvertToRadians(m_sunElevation);
    const float az = XMConvertToRadians(m_sunAzimuth);
    const XMFLOAT3 sunDir = { std::cos(el) * std::sin(az), std::sin(el), std::cos(el) * std::cos(az) };
    c.sunDir = sunDir;
    // 大気を通る距離 (エアマス) に応じて減衰させ、低い太陽ほど赤く暗くする
    const float airMass = 1.0f / std::max(std::sin(el), 0.05f);
    const float ext[3] = { 0.020f, 0.045f, 0.100f };
    c.sunColor = { 1.00f * std::exp(-ext[0] * (airMass - 1.0f)), 0.96f * std::exp(-ext[1] * (airMass - 1.0f)),
                   0.90f * std::exp(-ext[2] * (airMass - 1.0f)) };
    c.sunIlluminance = 110.0f;
    c.sunDiskRadiance = 4000.0f;
    c.sunAngularRadius = XMConvertToRadians(0.6f);

    // ---- 空 ----
    const float skyScale = 0.35f + 0.65f * Clamp(std::sin(el) * 2.5f, 0.0f, 1.0f);
    c.skyZenith = { 0.95f * skyScale, 1.75f * skyScale, 4.20f * skyScale };
    c.skyHorizon = { 4.00f * skyScale, 4.60f * skyScale, 5.40f * skyScale };
    c.cloudCoverage = 0.40f;

    // 地面からの照り返し (放射輝度)
    const float groundAlbedo = 0.22f;
    const float sunOnGround = c.sunIlluminance * std::max(sunDir.y, 0.0f);
    const XMFLOAT3 skyAvg = { 0.5f * (c.skyZenith.x + c.skyHorizon.x), 0.5f * (c.skyZenith.y + c.skyHorizon.y),
                              0.5f * (c.skyZenith.z + c.skyHorizon.z) };
    c.groundColor = { groundAlbedo * 0.95f * (sunOnGround * c.sunColor.x + XM_PI * skyAvg.x) / XM_PI,
                      groundAlbedo * 1.00f * (sunOnGround * c.sunColor.y + XM_PI * skyAvg.y) / XM_PI,
                      groundAlbedo * 0.85f * (sunOnGround * c.sunColor.z + XM_PI * skyAvg.z) / XM_PI };

    // 室内から見た窓の平均放射輝度 (空と、日の当たる屋外の混合)
    c.windowRadiance = { 0.50f * c.skyHorizon.x + 0.15f * c.skyZenith.x + 0.35f * c.groundColor.x,
                         0.50f * c.skyHorizon.y + 0.15f * c.skyZenith.y + 0.35f * c.groundColor.y,
                         0.50f * c.skyHorizon.z + 0.15f * c.skyZenith.z + 0.35f * c.groundColor.z };

    // 窓の四角形 (室内側の面)。外積が +Z (屋外側) を向く順 = 室内側へ放射する面光源
    c.windowQuad[0] = { WindowMinX, WindowMinY, RoomMaxZ, 0.0f };
    c.windowQuad[1] = { WindowMaxX, WindowMinY, RoomMaxZ, 0.0f };
    c.windowQuad[2] = { WindowMaxX, WindowMaxY, RoomMaxZ, 0.0f };
    c.windowQuad[3] = { WindowMinX, WindowMaxY, RoomMaxZ, 0.0f };

    // 日だまり: 窓を太陽の方向に沿って床へ投影した四角形。天井や壁を照らす二次光源として扱う
    if (sunDir.y > 0.03f && sunDir.z > 0.03f)
    {
        const float zMid = RoomMaxZ + WallThickness * 0.5f;
        const XMFLOAT3 corners[4] = { { WindowMinX, WindowMinY, zMid },
                                      { WindowMaxX, WindowMinY, zMid },
                                      { WindowMaxX, WindowMaxY, zMid },
                                      { WindowMinX, WindowMaxY, zMid } };
        XMFLOAT3 proj[4];
        for (int i = 0; i < 4; ++i)
        {
            const float t = corners[i].y / sunDir.y;
            proj[i] = { corners[i].x - sunDir.x * t, 0.0f, corners[i].z - sunDir.z * t };
        }
        // 外積が -Y (下) を向く順に揃える (= 上向きに放射)
        const XMFLOAT3 e1 = { proj[1].x - proj[0].x, 0.0f, proj[1].z - proj[0].z };
        const XMFLOAT3 e2 = { proj[2].x - proj[0].x, 0.0f, proj[2].z - proj[0].z };
        const float crossY = e1.z * e2.x - e1.x * e2.z;
        if (crossY > 0.0f)
        {
            std::swap(proj[1], proj[3]);
        }
        for (int i = 0; i < 4; ++i)
        {
            c.patchQuad[i] = { proj[i].x, 0.002f, proj[i].z, 0.0f };
        }
        const XMFLOAT3 floorAlbedo = { 0.40f, 0.25f, 0.14f };
        const float e = c.sunIlluminance * sunDir.y * 0.8f / XM_PI; // 0.8: 窓枠などで遮られる分
        c.patchRadiance = { floorAlbedo.x * c.sunColor.x * e, floorAlbedo.y * c.sunColor.y * e,
                            floorAlbedo.z * c.sunColor.z * e };
    }
    else
    {
        // 窓から日が差し込まない (形だけの四角形を置き、放射は 0)
        c.patchQuad[0] = { -0.1f, 0.002f, -0.1f, 0.0f };
        c.patchQuad[1] = { -0.1f, 0.002f, 0.1f, 0.0f };
        c.patchQuad[2] = { 0.1f, 0.002f, 0.1f, 0.0f };
        c.patchQuad[3] = { 0.1f, 0.002f, -0.1f, 0.0f };
        c.patchRadiance = { 0.0f, 0.0f, 0.0f };
    }

    // ---- シャドウマップ (部屋と近くの屋外を覆う平行投影) ----
    {
        const float radius = 24.0f;
        const XMVECTOR center = XMVectorSet(0.0f, 1.0f, 9.0f, 1.0f);
        const XMVECTOR dir = XMLoadFloat3(&sunDir);
        const XMVECTOR eye = XMVectorAdd(center, XMVectorScale(dir, 100.0f));
        const XMVECTOR up = std::fabs(sunDir.y) > 0.99f ? XMVectorSet(0, 0, 1, 0) : XMVectorSet(0, 1, 0, 0);
        const XMMATRIX lightView = XMMatrixLookAtLH(eye, center, up);
        const XMMATRIX lightProj = XMMatrixOrthographicLH(radius * 2.0f, radius * 2.0f, 1.0f, 220.0f);
        XMStoreFloat4x4(&c.sunViewProj, XMMatrixMultiply(lightView, lightProj));
        c.shadowTexel = radius * 2.0f / static_cast<float>(kShadowMapSize);
    }

    // ---- 室内のランプ ----
    c.lampPos = { LampX, LampBulbY, LampZ };
    c.lampColor = { 1.0f, 0.70f, 0.40f };
    c.lampIntensity = m_lampOn ? 2.2f : 0.0f;
    c.ambientInterior = 0.06f;

    c.roomMin = { RoomMinX, 0.0f, RoomMinZ, 0.0f };
    c.roomMax = { RoomMaxX, RoomHeight, RoomMaxZ, RoomMaxZ + WallThickness };
}

void ToneMappingApp::UpdatePostConstants(float dt)
{
    PostConstants& p = m_postConstants;
    p.op = m_operator;
    p.compareOp = m_compareOperator;
    p.splitEnabled = m_split ? 1u : 0u;
    p.zebraEnabled = m_zebra ? 1u : 0u;

    p.whitePoint = WhitePoint();
    p.manualExposure = std::exp2(m_manualEv);
    p.autoExposure = m_autoExposure ? 1u : 0u;
    p.exposureCompensation = std::exp2(m_exposureCompensationEv);

    p.screenSize = { static_cast<float>(m_width), static_cast<float>(m_height) };
    p.splitX = SplitPixelX();
    p.deltaTime = dt;

    p.histMinLog2 = kHistogramMinLog2;
    p.histRangeLog2 = kHistogramMaxLog2 - kHistogramMinLog2;
    p.adaptSpeedUp = kAdaptSpeedUp;
    p.adaptSpeedDown = kAdaptSpeedDown;

    p.lowPercent = kMeteringLowPercent;
    p.highPercent = kMeteringHighPercent;
    p.resetAdaptation = m_resetAdaptation ? 1u : 0u;
    p.time = static_cast<float>(m_time);

    p.graphRect = { m_graphX, m_graphY, m_graphW, m_graphH };
    p.plotRect = { m_plot.x0, m_plot.y0, m_plot.x1, m_plot.y1 };
    p.graphLogRange = { kGraphMinLog2, kGraphMaxLog2 };
    p.uiScale = m_uiScale;
    p.panelCount = static_cast<uint32_t>(std::min<size_t>(m_panels.size(), 4));
    for (uint32_t i = 0; i < 4; ++i)
    {
        p.panels[i] = i < p.panelCount ? XMFLOAT4(m_panels[i].x0, m_panels[i].y0, m_panels[i].x1, m_panels[i].y1)
                                       : XMFLOAT4(0, 0, 0, 0);
    }
}

void ToneMappingApp::RecordCommands(FrameContext& frame)
{
    ThrowIfFailed(frame.allocator->Reset());
    ThrowIfFailed(m_cmdList->Reset(frame.allocator.Get(), nullptr));
    ID3D12GraphicsCommandList* cl = m_cmdList.Get();
    d3d::BarrierBatch bb;

    // バッファは前回の ExecuteCommandLists 完了時に COMMON へ戻っている
    m_histogram.state = D3D12_RESOURCE_STATE_COMMON;
    m_exposureBuffer.state = D3D12_RESOURCE_STATE_COMMON;
    m_histogramDisplay.state = D3D12_RESOURCE_STATE_COMMON;

    frame.constantOffset = 0;
    const D3D12_GPU_VIRTUAL_ADDRESS frameCb = PushConstants(frame, &m_frameConstants, sizeof(FrameConstants));
    const D3D12_GPU_VIRTUAL_ADDRESS postCb = PushConstants(frame, &m_postConstants, sizeof(PostConstants));

    ID3D12DescriptorHeap* heaps[] = { m_srvHeap.Get() };
    cl->SetDescriptorHeaps(1, heaps);
    cl->SetGraphicsRootSignature(m_rootSignature.Get());
    cl->SetGraphicsRootConstantBufferView(0, frameCb);
    cl->SetGraphicsRootConstantBufferView(1, postCb);
    cl->SetGraphicsRootDescriptorTable(2, SrvGpuHandle(SRV_HdrScene));
    cl->SetGraphicsRootDescriptorTable(3, SrvGpuHandle(UAV_Histogram));
    cl->SetComputeRootSignature(m_rootSignature.Get());
    cl->SetComputeRootConstantBufferView(0, frameCb);
    cl->SetComputeRootConstantBufferView(1, postCb);
    cl->SetComputeRootDescriptorTable(2, SrvGpuHandle(SRV_HdrScene));
    cl->SetComputeRootDescriptorTable(3, SrvGpuHandle(UAV_Histogram));

    const D3D12_VIEWPORT fullViewport = { 0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height),
                                          0.0f, 1.0f };
    const D3D12_RECT fullScissor = { 0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height) };

    // ---- 0. HUD テクスチャの更新 ----
    if (frame.hudPending)
    {
        bb.Transition(m_hudTexture, D3D12_RESOURCE_STATE_COPY_DEST);
        bb.Flush(cl);
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = m_hudTexture.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = frame.hudUpload.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = m_hudFootprint;
        cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        frame.hudPending = false;
    }
    bb.Transition(m_hudTexture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

    // ---- 1. シャドウマップ (太陽が動いたときだけ) ----
    if (m_shadowDirty)
    {
        bb.Transition(m_shadowMap, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        bb.Flush(cl);
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv = DsvHandle(DSV_Shadow);
        cl->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        cl->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
        const D3D12_VIEWPORT vp = { 0.0f, 0.0f, static_cast<float>(kShadowMapSize),
                                    static_cast<float>(kShadowMapSize), 0.0f, 1.0f };
        const D3D12_RECT sc = { 0, 0, static_cast<LONG>(kShadowMapSize), static_cast<LONG>(kShadowMapSize) };
        cl->RSSetViewports(1, &vp);
        cl->RSSetScissorRects(1, &sc);
        cl->SetPipelineState(m_psoShadow.Get());
        cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cl->IASetVertexBuffers(0, 1, &m_vbView);
        cl->IASetIndexBuffer(&m_ibView);
        cl->DrawIndexedInstanced(m_indexCount, 1, 0, 0, 0);
        m_shadowDirty = false;
    }
    bb.Transition(m_shadowMap, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

    // ---- 2. シーンを HDR で描画 ----
    bb.Transition(m_msaaColor, D3D12_RESOURCE_STATE_RENDER_TARGET);
    bb.Flush(cl);
    {
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = RtvHandle(RTV_MsaaScene);
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv = DsvHandle(DSV_Scene);
        const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        cl->ClearRenderTargetView(rtv, clearColor, 0, nullptr);
        cl->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 0, nullptr);
        cl->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        cl->RSSetViewports(1, &fullViewport);
        cl->RSSetScissorRects(1, &fullScissor);
        cl->SetPipelineState(m_psoScene.Get());
        cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cl->IASetVertexBuffers(0, 1, &m_vbView);
        cl->IASetIndexBuffer(&m_ibView);
        cl->DrawIndexedInstanced(m_indexCount, 1, 0, 0, 0);

        cl->SetPipelineState(m_psoSky.Get());
        cl->DrawInstanced(3, 1, 0, 0);
    }

    // ---- 3. MSAA リゾルブ ----
    bb.Transition(m_msaaColor, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    bb.Transition(m_hdrScene, D3D12_RESOURCE_STATE_RENDER_TARGET);
    bb.Transition(m_exposureBuffer,
                  D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    bb.Flush(cl);
    {
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = RtvHandle(RTV_HdrScene);
        cl->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        cl->SetPipelineState(m_psoResolve.Get());
        cl->DrawInstanced(3, 1, 0, 0);
    }

    // ---- 4. 輝度ヒストグラム -> 自動露出 (目の順応) ----
    bb.Transition(m_hdrScene, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    bb.Transition(m_histogram, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    bb.Transition(m_exposureBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    bb.Transition(m_histogramDisplay, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    bb.Flush(cl);
    cl->SetPipelineState(m_psoHistogram.Get());
    cl->Dispatch((m_width + 15) / 16, (m_height + 15) / 16, 1);
    bb.Uav(m_histogram);
    bb.Flush(cl);
    cl->SetPipelineState(m_psoExposure.Get());
    cl->Dispatch(1, 1, 1);
    bb.Transition(m_exposureBuffer, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                        D3D12_RESOURCE_STATE_COPY_SOURCE);
    bb.Transition(m_histogramDisplay, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    bb.Flush(cl);
    cl->CopyBufferRegion(frame.readback.Get(), 0, m_exposureBuffer.Get(), 0, sizeof(ExposureData));

    // ---- 5. トーンマッピング -> バックバッファ, グラフ, HUD ----
    GpuResource& backBuffer = m_backBuffers[m_frameIndex];
    bb.Transition(backBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET);
    bb.Flush(cl);
    {
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = RtvHandle(RTV_BackBuffer0 + m_frameIndex);
        cl->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        cl->SetPipelineState(m_psoToneMap.Get());
        cl->DrawInstanced(3, 1, 0, 0);

        if (m_showGraph)
        {
            const D3D12_VIEWPORT vp = { m_graphX, m_graphY, m_graphW, m_graphH, 0.0f, 1.0f };
            const D3D12_RECT sc = { static_cast<LONG>(m_graphX), static_cast<LONG>(m_graphY),
                                    static_cast<LONG>(m_graphX + m_graphW), static_cast<LONG>(m_graphY + m_graphH) };
            cl->RSSetViewports(1, &vp);
            cl->RSSetScissorRects(1, &sc);
            cl->SetPipelineState(m_psoGraph.Get());
            cl->DrawInstanced(3, 1, 0, 0);
            cl->RSSetViewports(1, &fullViewport);
            cl->RSSetScissorRects(1, &fullScissor);
        }

        cl->SetPipelineState(m_psoHud.Get());
        cl->DrawInstanced(3, 1, 0, 0);
    }

    // ---- 6. スクリーンショット用にバックバッファを読み戻す ----
    if (m_captureRequested)
    {
        const D3D12_RESOURCE_DESC desc = backBuffer.Get()->GetDesc();
        UINT64 total = 0;
        m_device->GetCopyableFootprints(&desc, 0, 1, 0, &m_captureFootprint, nullptr, nullptr, &total);
        if (!m_captureReadback || m_captureReadback->GetDesc().Width < total)
        {
            m_captureReadback = CreateBuffer(total, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        }
        bb.Transition(backBuffer, D3D12_RESOURCE_STATE_COPY_SOURCE);
        bb.Flush(cl);
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = m_captureReadback.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = m_captureFootprint;
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = backBuffer.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    bb.Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT);
    bb.Flush(cl);
    ThrowIfFailed(cl->Close());
}

bool ToneMappingApp::SaveCapture(const std::wstring& path)
{
    if (!m_captureReadback)
    {
        return false;
    }
    // 保存先のフォルダーが無ければ作る
    std::error_code ec;
    const std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty())
    {
        std::filesystem::create_directories(parent, ec);
    }

    const D3D12_SUBRESOURCE_FOOTPRINT& fp = m_captureFootprint.Footprint;
    const D3D12_RANGE range = { 0, static_cast<SIZE_T>(m_captureFootprint.Offset + static_cast<UINT64>(fp.RowPitch) * fp.Height) };
    uint8_t* data = nullptr;
    ThrowIfFailed(m_captureReadback->Map(0, &range, reinterpret_cast<void**>(&data)));
    const bool ok = SavePngFromRgba8(path, data + m_captureFootprint.Offset, fp.Width, fp.Height, fp.RowPitch);
    const D3D12_RANGE noWrite = { 0, 0 };
    m_captureReadback->Unmap(0, &noWrite);
    ShowToast(ok ? L"スクリーンショットを保存しました: " + path : L"スクリーンショットの保存に失敗しました: " + path);
    return ok;
}

std::wstring ToneMappingApp::MakeScreenshotPath() const
{
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring dir(exePath);
    dir = dir.substr(0, dir.find_last_of(L"\\/") + 1) + L"Screenshots";
    CreateDirectoryW(dir.c_str(), nullptr);
    SYSTEMTIME t = {};
    GetLocalTime(&t);
    return dir + Fmt(L"\\ToneMapping_%04u%02u%02u_%02u%02u%02u.png", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                     t.wSecond);
}

void ToneMappingApp::ShowToast(const std::wstring& text)
{
    m_toast = text;
    m_toastTime = 4.0f;
    m_hudDirty = true;
}

#if defined(_DEBUG)
// デバッグレイヤーのメッセージ (警告以上) をデバッグ出力と --debuglog のファイルへ書き出す
void ToneMappingApp::DrainDebugMessages()
{
    if (!m_infoQueue)
    {
        return;
    }
    const UINT64 count = m_infoQueue->GetNumStoredMessagesAllowedByRetrievalFilter();
    if (count == 0)
    {
        return;
    }
    FILE* file = nullptr;
    if (!m_options.debugLogPath.empty())
    {
        _wfopen_s(&file, m_options.debugLogPath.c_str(), L"a");
    }
    for (UINT64 i = 0; i < count; ++i)
    {
        SIZE_T length = 0;
        if (FAILED(m_infoQueue->GetMessage(i, nullptr, &length)) || length == 0)
        {
            continue;
        }
        std::vector<uint8_t> buffer(length);
        D3D12_MESSAGE* message = reinterpret_cast<D3D12_MESSAGE*>(buffer.data());
        if (SUCCEEDED(m_infoQueue->GetMessage(i, message, &length)) &&
            message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING)
        {
            OutputDebugStringA(message->pDescription);
            OutputDebugStringA("\n");
            if (file)
            {
                std::fprintf(file, "[frame %llu] severity=%d id=%d: %s\n",
                             static_cast<unsigned long long>(m_frameNumber), static_cast<int>(message->Severity),
                             static_cast<int>(message->ID), message->pDescription);
            }
        }
    }
    if (file)
    {
        std::fclose(file);
    }
    m_infoQueue->ClearStoredMessages();
}
#endif

// =====================================================================================
//  HUD (GDI で文字を描いてテクスチャへ)
// =====================================================================================

void ToneMappingApp::UpdateHud(FrameContext& frame, float dt)
{
    m_hudTimer += dt;
    if (m_toastTime > 0.0f)
    {
        m_toastTime -= dt;
        if (m_toastTime <= 0.0f)
        {
            m_hudDirty = true;
        }
    }
    if (m_hudTimer >= 0.25f)
    {
        m_hudTimer = 0.0f;
        m_hudDirty = true; // FPS や測光値を定期的に更新
    }
    if (!m_hudDirty || !frame.hudData)
    {
        return;
    }
    m_hudDirty = false;

    RenderHudText();

    const uint8_t* src = m_hud.Pixels();
    const UINT rowPitch = m_hudFootprint.Footprint.RowPitch;
    const size_t rowBytes = static_cast<size_t>(m_width) * 4;
    for (UINT y = 0; y < m_height; ++y)
    {
        std::memcpy(frame.hudData + m_hudFootprint.Offset + static_cast<size_t>(y) * rowPitch,
                    src + static_cast<size_t>(y) * m_hud.Pitch(), rowBytes);
    }
    frame.hudPending = true;
}

void ToneMappingApp::AddPanel(float x0, float y0, float x1, float y1)
{
    if (m_panels.size() < 4)
    {
        m_panels.push_back({ x0, y0, x1, y1 });
    }
}

void ToneMappingApp::BuildHudLines(std::vector<HudLine>& lines) const
{
    auto add = [&lines](std::initializer_list<HudSegment> segments, bool bold = false) {
        HudLine line;
        line.segments = segments;
        line.bold = bold;
        lines.push_back(std::move(line));
    };
    auto onOff = [](bool v) { return HudSegment{ v ? L"オン" : L"オフ", v ? kColorMain : kColorDim }; };

    add({ { L"DirectX 12 トーンマッピング デモ", kColorTitle } }, true);

    add({ { L"[1-7 / Tab] ", kColorKey },
          { L"演算子: ", kColorText },
          { Fmt(L"%u. %s", m_operator + 1, kOperatorNames[m_operator]), kColorMain } });
    add({ { std::wstring(L"      ") + kOperatorNotes[m_operator], kColorDim } });

    if (kOperatorUsesWhite[m_operator])
    {
        const float w = WhitePoint();
        add({ { L"[↑↓ / ホイール] ", kColorKey },
              { L"白色点 W: ", kColorText },
              { Fmt(L"%.2f", w), kColorWhitePt },
              { Fmt(L"   (中間グレー 0.18 の %+.1f 段上までを白の手前に収める)", std::log2(w / 0.18f)), kColorDim } });
    }
    else
    {
        add({ { L"[↑↓ / ホイール] ", kColorKey },
              { L"白色点 W: ", kColorText },
              { L"この演算子では使わない (カーブ固定)", kColorDim } });
    }

    if (m_autoExposure)
    {
        add({ { L"[X] ", kColorKey },
              { L"露出: ", kColorText },
              { L"自動 (目の順応)", kColorMain },
              { L"     [← →] ", kColorKey },
              { L"露出補正: ", kColorText },
              { Fmt(L"%+.2f EV", m_exposureCompensationEv), kColorMain } });
    }
    else
    {
        add({ { L"[X] ", kColorKey },
              { L"露出: ", kColorText },
              { L"手動", kColorMain },
              { L"     [← →] ", kColorKey },
              { L"露出: ", kColorText },
              { Fmt(L"%+.2f EV", m_manualEv), kColorMain } });
    }
    if (m_hasExposure)
    {
        const ExposureData& e = m_lastExposure;
        add({ { Fmt(L"      露出倍率 ×%.3f (%+.2f EV)   測光輝度 %.3f → 順応 %.3f", e.exposure,
                    std::log2(std::max(e.exposure, 1e-6f)), e.targetLuminance, e.adaptedLuminance),
                kColorDim } });
    }

    add({ { L"[C] ", kColorKey },
          { L"左右比較: ", kColorText },
          onOff(m_split),
          { L"     [Shift+1-7] ", kColorKey },
          { L"左側: ", kColorText },
          { Fmt(L"%u. %s", m_compareOperator + 1, kOperatorShortNames[m_compareOperator]), kColorCompare } });
    add({ { L"[Z] ", kColorKey },
          { L"白飛び表示: ", kColorText },
          onOff(m_zebra),
          { L"     [G] ", kColorKey },
          { L"グラフ: ", kColorText },
          onOff(m_showGraph),
          { L"     [L] ", kColorKey },
          { L"ランプ: ", kColorText },
          onOff(m_lampOn) });
    add({ { L"[PgUp/PgDn] ", kColorKey },
          { Fmt(L"太陽高度 %.0f°", m_sunElevation), kColorText },
          { L"   [Home/End] ", kColorKey },
          { Fmt(L"方位 %.0f°", m_sunAzimuth), kColorText },
          { L"     [P] ", kColorKey },
          { L"自動パン: ", kColorText },
          onOff(m_autoPan) });
    add({ { L"視点: ドラッグで回転 / WASD 移動 / Q・E 下・上 / Shift で速く", kColorDim } });
    add({ { L"[R] ", kColorKey },
          { L"リセット   ", kColorDim },
          { L"[H] ", kColorKey },
          { L"HUD   ", kColorDim },
          { L"[F11] ", kColorKey },
          { L"全画面   ", kColorDim },
          { L"[F2] ", kColorKey },
          { L"画面保存   ", kColorDim },
          { L"[Esc] ", kColorKey },
          { L"終了", kColorDim } });
    add({ { Fmt(L"%.1f fps (%.2f ms)   %s", m_fps, m_frameMs, m_adapterName.c_str()), kColorDim } });
}

void ToneMappingApp::RenderHudText()
{
    m_hud.Clear();
    m_panels.clear();

    const float s = m_uiScale;
    const int fontPx = std::max(11, Round(15.0f * s));
    const int smallPx = std::max(10, Round(13.0f * s));
    const int lineH = Round(static_cast<float>(fontPx) * 1.45f);

    if (m_showHud)
    {
        std::vector<HudLine> lines;
        BuildHudLines(lines);
        const int x0 = Round(16.0f * s);
        const int y0 = Round(14.0f * s);
        const int pad = Round(9.0f * s);

        int maxWidth = 0;
        for (const HudLine& line : lines)
        {
            m_hud.SetFont(fontPx, line.bold);
            int w = 0;
            for (const HudSegment& seg : line.segments)
            {
                w += m_hud.Measure(seg.text).cx;
            }
            maxWidth = std::max(maxWidth, w);
        }
        AddPanel(static_cast<float>(x0 - pad), static_cast<float>(y0 - pad), static_cast<float>(x0 + maxWidth + pad),
                 static_cast<float>(y0 + static_cast<int>(lines.size()) * lineH + pad / 2));

        int y = y0;
        for (const HudLine& line : lines)
        {
            m_hud.SetFont(fontPx, line.bold);
            int x = x0;
            for (const HudSegment& seg : line.segments)
            {
                m_hud.DrawText(x, y, seg.text, seg.color);
                x += m_hud.Measure(seg.text).cx;
            }
            y += lineH;
        }
    }
    else
    {
        m_hud.SetFont(smallPx, false);
        m_hud.DrawText(Round(12.0f * s), Round(10.0f * s), L"[H] で HUD を表示", kColorDim);
    }

    if (m_showGraph)
    {
        DrawGraphLabels(smallPx);
    }
    if (m_split)
    {
        DrawSplitLabels(fontPx);
    }
    if (m_toastTime > 0.0f)
    {
        DrawToast(fontPx);
    }
    m_hud.Flush();
}

void ToneMappingApp::DrawGraphLabels(int smallPx)
{
    const float s = m_uiScale;
    const float pl = m_graphX + m_plot.x0;
    const float pt = m_graphY + m_plot.y0;
    const float pr = m_graphX + m_plot.x1;
    const float pb = m_graphY + m_plot.y1;
    auto xOf = [&](float log2L) {
        return pl + (log2L - kGraphMinLog2) / (kGraphMaxLog2 - kGraphMinLog2) * (pr - pl);
    };

    m_hud.SetFont(smallPx, true);
    m_hud.DrawText(Round(m_graphX + 10.0f * s), Round(m_graphY + 9.0f * s),
                   L"トーンカーブ (縦: 出力 sRGB)  と  シーン輝度ヒストグラム", kColorText);

    m_hud.SetFont(smallPx, false);
    const wchar_t* yLabels[] = { L"1.0", L"0.5", L"0" };
    const float yValues[] = { 1.0f, 0.5f, 0.0f };
    for (int i = 0; i < 3; ++i)
    {
        const float y = pb - yValues[i] * (pb - pt);
        const SIZE sz = m_hud.Measure(yLabels[i]);
        m_hud.DrawText(Round(pl - static_cast<float>(sz.cx) - 6.0f * s), Round(y - static_cast<float>(sz.cy) * 0.5f),
                       yLabels[i], kColorDim);
    }

    // 横軸: シーン輝度 (対数目盛り)
    const wchar_t* xLabels[] = { L"1/256", L"1/16", L"1", L"16", L"256", L"4096" };
    int labelIndex = 0;
    int tickH = 0;
    for (int ev = static_cast<int>(kGraphMinLog2); ev <= static_cast<int>(kGraphMaxLog2) && labelIndex < 6; ev += 4)
    {
        const SIZE sz = m_hud.Measure(xLabels[labelIndex]);
        tickH = sz.cy;
        m_hud.DrawText(Round(xOf(static_cast<float>(ev)) - static_cast<float>(sz.cx) * 0.5f), Round(pb + 3.0f * s),
                       xLabels[labelIndex], kColorDim);
        ++labelIndex;
    }

    // 凡例
    std::vector<HudSegment> legend = { { L"━ 演算子  ", kColorMain } };
    if (m_split)
    {
        legend.push_back({ L"━ 左側  ", kColorCompare });
    }
    legend.push_back({ L"┃ 中間グレー  ", kColorMidGray });
    if (kOperatorUsesWhite[m_operator])
    {
        legend.push_back({ L"┃ 白色点  ", kColorWhitePt });
    }
    legend.push_back({ L"■ 白飛び域  ", kColorClip });
    legend.push_back({ L"■ 輝度分布", kColorHist });
    int lx = Round(m_graphX + 10.0f * s);
    const int ly = Round(pb + 3.0f * s + static_cast<float>(tickH) + 3.0f * s);
    for (const HudSegment& seg : legend)
    {
        m_hud.DrawText(lx, ly, seg.text, seg.color);
        lx += m_hud.Measure(seg.text).cx;
    }

    // マーカーの説明 (GPU から読み戻した露出値で位置を計算)
    if (m_hasExposure && m_lastExposure.exposure > 0.0f)
    {
        const float midX = xOf(std::log2(0.18f / m_lastExposure.exposure));
        if (midX > pl && midX < pr - 40.0f * s)
        {
            m_hud.DrawText(Round(midX + 4.0f * s), Round(pb - static_cast<float>(tickH) - 4.0f * s), L"中間グレー",
                           kColorMidGray);
        }
        if (kOperatorUsesWhite[m_operator])
        {
            const float whiteX = xOf(std::log2(WhitePoint() / m_lastExposure.exposure));
            if (whiteX > pl && whiteX < pr - 30.0f * s)
            {
                m_hud.DrawText(Round(whiteX + 4.0f * s), Round(pt + 3.0f * s), L"白色点", kColorWhitePt);
            }
        }
    }
}

void ToneMappingApp::DrawSplitLabels(int fontPx)
{
    const float s = m_uiScale;
    const float sx = SplitPixelX();
    m_hud.SetFont(fontPx, true);
    const std::wstring left = Fmt(L"◀ 左: %u. %s", m_compareOperator + 1, kOperatorShortNames[m_compareOperator]);
    const std::wstring right = Fmt(L"右: %u. %s ▶", m_operator + 1, kOperatorShortNames[m_operator]);
    const SIZE ls = m_hud.Measure(left);
    const SIZE rs = m_hud.Measure(right);
    const float pad = 7.0f * s;
    const float y = static_cast<float>(m_height) - 18.0f * s - static_cast<float>(ls.cy) - pad;

    const float lx = sx - 12.0f * s - static_cast<float>(ls.cx);
    const float rx = sx + 12.0f * s;
    AddPanel(lx - pad, y - pad, lx + static_cast<float>(ls.cx) + pad, y + static_cast<float>(ls.cy) + pad);
    AddPanel(rx - pad, y - pad, rx + static_cast<float>(rs.cx) + pad, y + static_cast<float>(rs.cy) + pad);
    m_hud.DrawText(Round(lx), Round(y), left, kColorCompare);
    m_hud.DrawText(Round(rx), Round(y), right, kColorMain);
}

void ToneMappingApp::DrawToast(int fontPx)
{
    const float s = m_uiScale;
    m_hud.SetFont(fontPx, false);
    const SIZE sz = m_hud.Measure(m_toast);
    const float pad = 8.0f * s;
    const float x = static_cast<float>(m_width) - 16.0f * s - static_cast<float>(sz.cx) - pad;
    const float y = 14.0f * s;
    AddPanel(x - pad, y - pad, x + static_cast<float>(sz.cx) + pad, y + static_cast<float>(sz.cy) + pad);
    m_hud.DrawText(Round(x), Round(y), m_toast, kColorText);
}

// =====================================================================================
//  入力
// =====================================================================================

void ToneMappingApp::OnKeyDown(WPARAM key)
{
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const float step = shift ? 1.0f : 0.25f;

    if (key >= '1' && key < '1' + TM_Count)
    {
        const uint32_t op = static_cast<uint32_t>(key - '1');
        if (shift)
        {
            m_compareOperator = op;
        }
        else
        {
            m_operator = op;
        }
        m_hudDirty = true;
        return;
    }
    if (key >= VK_NUMPAD1 && key < VK_NUMPAD1 + TM_Count)
    {
        m_operator = static_cast<uint32_t>(key - VK_NUMPAD1);
        m_hudDirty = true;
        return;
    }

    switch (key)
    {
    case VK_TAB:
        m_operator = (m_operator + (shift ? TM_Count - 1 : 1)) % TM_Count;
        break;
    case VK_UP:
        m_whitePointEv = std::min(m_whitePointEv + step, kMaxWhitePointEv);
        break;
    case VK_DOWN:
        m_whitePointEv = std::max(m_whitePointEv - step, kMinWhitePointEv);
        break;
    case VK_LEFT:
    case VK_RIGHT:
    {
        const float d = key == VK_RIGHT ? step : -step;
        if (m_autoExposure)
        {
            m_exposureCompensationEv = Clamp(m_exposureCompensationEv + d, -8.0f, 8.0f);
        }
        else
        {
            m_manualEv = Clamp(m_manualEv + d, -12.0f, 12.0f);
        }
        break;
    }
    case 'X':
        m_autoExposure = !m_autoExposure;
        if (!m_autoExposure && m_hasExposure && m_lastExposure.exposure > 0.0f)
        {
            // 手動へ切り替えた瞬間の明るさを引き継ぐ (0.25 EV 単位に丸める)
            m_manualEv = std::round(std::log2(m_lastExposure.exposure) * 4.0f) / 4.0f;
        }
        break;
    case 'C':
        m_split = !m_split;
        break;
    case 'Z':
        m_zebra = !m_zebra;
        break;
    case 'G':
        m_showGraph = !m_showGraph;
        break;
    case 'H':
        m_showHud = !m_showHud;
        break;
    case 'L':
        m_lampOn = !m_lampOn;
        break;
    case 'P':
        m_autoPan = !m_autoPan;
        if (m_autoPan)
        {
            m_autoPanBaseYaw = m_camera.yaw;
            m_autoPanTime = 0.0f;
        }
        break;
    case 'R':
        ResetSettings();
        ResetCamera();
        break;
    case VK_PRIOR:
        SetSun(m_sunElevation + 2.0f, m_sunAzimuth);
        break;
    case VK_NEXT:
        SetSun(m_sunElevation - 2.0f, m_sunAzimuth);
        break;
    case VK_HOME:
        SetSun(m_sunElevation, m_sunAzimuth - 5.0f);
        break;
    case VK_END:
        SetSun(m_sunElevation, m_sunAzimuth + 5.0f);
        break;
    case VK_F11:
        ToggleFullscreen();
        break;
    case VK_F2:
        m_captureRequested = true;
        m_exitAfterCapture = false;
        m_capturePath = MakeScreenshotPath();
        break;
    case VK_ESCAPE:
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        break;
    default:
        return;
    }
    m_hudDirty = true;
}

void ToneMappingApp::ToggleFullscreen()
{
    if (!m_fullscreen)
    {
        GetWindowRect(m_hwnd, &m_windowedRect);
        m_windowedStyle = GetWindowLongW(m_hwnd, GWL_STYLE);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongW(m_hwnd, GWL_STYLE, (m_windowedStyle & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
        SetWindowPos(m_hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        m_fullscreen = true;
    }
    else
    {
        SetWindowLongW(m_hwnd, GWL_STYLE, m_windowedStyle);
        SetWindowPos(m_hwnd, HWND_NOTOPMOST, m_windowedRect.left, m_windowedRect.top,
                     m_windowedRect.right - m_windowedRect.left, m_windowedRect.bottom - m_windowedRect.top,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        m_fullscreen = false;
    }
}

bool ToneMappingApp::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& result)
{
    switch (msg)
    {
    case WM_SIZE:
        if (!m_initialized)
        {
            return false;
        }
        if (wParam == SIZE_MINIMIZED)
        {
            m_minimized = true;
            return false;
        }
        m_minimized = false;
        Resize(LOWORD(lParam), HIWORD(lParam));
        return false;

    case WM_DPICHANGED:
    {
        m_dpiScale = static_cast<float>(HIWORD(wParam)) / 96.0f;
        const RECT* r = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(m_hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (m_initialized)
        {
            UpdateLayout();
        }
        result = 0;
        return true;
    }

    case WM_GETMINMAXINFO:
    {
        MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        mmi->ptMinTrackSize.x = 640;
        mmi->ptMinTrackSize.y = 400;
        result = 0;
        return true;
    }

    case WM_PAINT:
        if (m_initialized && !m_quit)
        {
            Tick();
            ValidateRect(m_hwnd, nullptr);
            result = 0;
            return true;
        }
        return false;

    case WM_KEYDOWN:
        if (m_initialized)
        {
            OnKeyDown(wParam);
        }
        result = 0;
        return true;

    case WM_SYSKEYDOWN:
        if (wParam == VK_RETURN && (lParam & (1 << 29)) != 0)
        {
            ToggleFullscreen();
            result = 0;
            return true;
        }
        return false;

    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    {
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        if (msg == WM_LBUTTONDOWN && m_split && std::fabs(static_cast<float>(x) - SplitPixelX()) < 10.0f * m_uiScale)
        {
            m_draggingSplit = true; // 分割線をドラッグして動かす
        }
        else
        {
            m_rotating = true;
        }
        m_lastMouse = { x, y };
        SetCapture(m_hwnd);
        result = 0;
        return true;
    }

    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        m_rotating = false;
        m_draggingSplit = false;
        ReleaseCapture();
        result = 0;
        return true;

    case WM_CAPTURECHANGED:
        m_rotating = false;
        m_draggingSplit = false;
        return false;

    case WM_MOUSEMOVE:
    {
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        if (m_draggingSplit && m_width > 0)
        {
            m_splitFraction = Clamp(static_cast<float>(x) / static_cast<float>(m_width), 0.02f, 0.98f);
            m_hudDirty = true;
        }
        else if (m_rotating)
        {
            m_camera.yaw += static_cast<float>(x - m_lastMouse.x) * 0.0035f;
            m_camera.pitch = Clamp(m_camera.pitch - static_cast<float>(y - m_lastMouse.y) * 0.0035f, -1.45f, 1.45f);
            if (m_autoPan)
            {
                m_autoPanBaseYaw += static_cast<float>(x - m_lastMouse.x) * 0.0035f;
            }
        }
        m_lastMouse = { x, y };
        result = 0;
        return true;
    }

    case WM_MOUSEWHEEL:
    {
        const float notches = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / static_cast<float>(WHEEL_DELTA);
        m_whitePointEv = Clamp(m_whitePointEv + notches * 0.25f, kMinWhitePointEv, kMaxWhitePointEv);
        m_hudDirty = true;
        result = 0;
        return true;
    }

    case WM_DESTROY:
        m_quit = true;
        return false;

    default:
        return false;
    }
}
