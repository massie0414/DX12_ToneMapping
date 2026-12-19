#pragma once
// =====================================================================================
//  トーンマッピング デモ本体
//
//  フレームの流れ:
//   1. シャドウマップ (太陽, 必要なときだけ更新)
//   2. シーンを HDR (R16G16B16A16_FLOAT, 4x MSAA) に描画 + 空
//   3. MSAA リゾルブ (トーンマップ後に滑らかになるよう明るいサンプルの重みを下げる)
//   4. 輝度ヒストグラム (Compute) -> 自動露出 / 目の順応 (Compute)
//   5. トーンマッピング (露出 -> トーンカーブ -> sRGB) をバックバッファへ
//   6. トーンカーブ & ヒストグラムのグラフ, HUD 文字
// =====================================================================================

#include "Camera.h"
#include "D3DUtil.h"
#include "HudCanvas.h"
#include "SharedTypes.h"

#include <array>
#include <chrono>
#include <string>
#include <vector>

struct AppOptions
{
    int op = -1;          // 0 始まりの演算子番号 (-1 = 既定)
    int compareOp = -1;   // 分割比較の左側
    float whitePoint = 0; // <= 0 なら既定値
    bool hasExposureEv = false;
    float exposureEv = 0; // 自動露出時の露出補正 (EV)
    bool hasManualEv = false;
    float manualEv = 0;   // 手動露出 (EV)。指定すると手動モード
    bool split = false;
    bool zebra = false;
    bool hideHud = false;
    bool hideGraph = false;
    bool lampOff = false;
    bool hasSun = false;
    float sunElevation = 0;
    float sunAzimuth = 0;
    bool hasCamera = false;
    float camera[5] = {};     // x, y, z, yaw(度), pitch(度)
    std::wstring capturePath; // 指定すると captureFrames フレーム後に PNG を保存して終了
    int captureFrames = 90;
    int width = 0;
    int height = 0;
    bool warp = false;
    std::wstring debugLogPath; // Debug ビルド: デバッグレイヤーの警告・エラーを書き出すファイル
};

class ToneMappingApp
{
public:
    explicit ToneMappingApp(const AppOptions& options);
    ~ToneMappingApp();

    ToneMappingApp(const ToneMappingApp&) = delete;
    ToneMappingApp& operator=(const ToneMappingApp&) = delete;

    void Initialize(HWND hwnd);
    void Tick();
    bool HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& result);

private:
    static constexpr UINT kFrameCount = 2;
    static constexpr DXGI_FORMAT kBackBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    static constexpr DXGI_FORMAT kHdrFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    static constexpr DXGI_FORMAT kDepthFormat = DXGI_FORMAT_D32_FLOAT;
    static constexpr DXGI_FORMAT kHudFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    static constexpr UINT64 kConstantBufferSize = 64 * 1024;

    // シェーダーから見えるディスクリプタヒープの並び (ルートシグネチャの t0-t5, u0-u2 に対応)
    enum DescriptorIndex : UINT
    {
        SRV_HdrScene = 0,
        SRV_ShadowMap,
        SRV_Exposure,
        SRV_HistogramDisplay,
        SRV_Hud,
        SRV_MsaaScene,
        UAV_Histogram,
        UAV_Exposure,
        UAV_HistogramDisplay,
        DescriptorCount
    };
    enum RtvIndex : UINT
    {
        RTV_BackBuffer0 = 0,
        RTV_MsaaScene = kFrameCount,
        RTV_HdrScene,
        RtvCount
    };
    enum DsvIndex : UINT
    {
        DSV_Scene = 0,
        DSV_Shadow,
        DsvCount
    };

    struct FrameContext
    {
        ComPtr<ID3D12CommandAllocator> allocator;
        UINT64 fenceValue = 0;
        ComPtr<ID3D12Resource> constantBuffer;
        uint8_t* constantData = nullptr;
        UINT64 constantOffset = 0;
        ComPtr<ID3D12Resource> hudUpload;
        uint8_t* hudData = nullptr;
        bool hudPending = false;
        ComPtr<ID3D12Resource> readback;
        const uint8_t* readbackData = nullptr;
        bool readbackValid = false;
    };

    struct Rect
    {
        float x0, y0, x1, y1;
    };
    struct HudSegment
    {
        std::wstring text;
        COLORREF color;
    };
    struct HudLine
    {
        std::vector<HudSegment> segments;
        bool bold = false;
    };

    // 初期化
    void CreateDevice();
    void CreateSwapChain();
    void CreateDescriptorHeaps();
    void CreateFrameResources();
    void CreateRootSignature();
    void CreatePipelines();
    void CreateStaticResources();
    void CreateSizeDependentResources();
    void ReleaseSizeDependentResources();
    void Resize(UINT width, UINT height);
    void UpdateLayout();

    // 毎フレーム
    void UpdateCamera(float dt);
    void UpdateFrameConstants();
    void UpdatePostConstants(float dt);
    void UpdateHud(FrameContext& frame, float dt);
    void RenderHudText();
    void BuildHudLines(std::vector<HudLine>& lines) const;
    void DrawGraphLabels(int smallPx);
    void DrawSplitLabels(int fontPx);
    void DrawToast(int fontPx);
    void AddPanel(float x0, float y0, float x1, float y1);
    void RecordCommands(FrameContext& frame);
    bool SaveCapture(const std::wstring& path);

    // 同期
    void WaitForGpu();
    void MoveToNextFrame();

#if defined(_DEBUG)
    void DrainDebugMessages();
    ComPtr<ID3D12InfoQueue> m_infoQueue;
#endif

    // ヘルパー
    D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle(UINT index) const;
    D3D12_CPU_DESCRIPTOR_HANDLE DsvHandle(UINT index) const;
    D3D12_CPU_DESCRIPTOR_HANDLE SrvCpuHandle(UINT index) const;
    D3D12_GPU_DESCRIPTOR_HANDLE SrvGpuHandle(UINT index) const;
    D3D12_GPU_VIRTUAL_ADDRESS PushConstants(FrameContext& frame, const void* data, size_t size);
    ComPtr<ID3D12Resource> CreateBuffer(UINT64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state,
                                        D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);

    void OnKeyDown(WPARAM key);
    void ResetSettings();
    void ResetCamera();
    void ApplyOptions();
    void ToggleFullscreen();
    void SetSun(float elevationDeg, float azimuthDeg);
    void ShowToast(const std::wstring& text);
    std::wstring MakeScreenshotPath() const;
    float WhitePoint() const;
    float SplitPixelX() const { return m_splitFraction * static_cast<float>(m_width); }

    AppOptions m_options;
    HWND m_hwnd = nullptr;
    bool m_initialized = false;
    bool m_quit = false;
    bool m_minimized = false;
    UINT m_width = 0;
    UINT m_height = 0;
    float m_dpiScale = 1.0f;
    float m_uiScale = 1.0f;

    // D3D12 の基本オブジェクト
    ComPtr<IDXGIFactory6> m_factory;
    ComPtr<IDXGIAdapter1> m_adapter;
    ComPtr<ID3D12Device> m_device;
    ComPtr<ID3D12CommandQueue> m_queue;
    ComPtr<IDXGISwapChain3> m_swapChain;
    ComPtr<ID3D12GraphicsCommandList> m_cmdList;
    ComPtr<ID3D12Fence> m_fence;
    HANDLE m_fenceEvent = nullptr;
    UINT64 m_fenceCounter = 0;
    std::array<FrameContext, kFrameCount> m_frames;
    UINT m_frameIndex = 0;
    std::wstring m_adapterName;

    ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
    ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
    ComPtr<ID3D12DescriptorHeap> m_srvHeap;
    UINT m_rtvStride = 0;
    UINT m_dsvStride = 0;
    UINT m_srvStride = 0;

    ComPtr<ID3D12RootSignature> m_rootSignature;
    ComPtr<ID3D12PipelineState> m_psoShadow;
    ComPtr<ID3D12PipelineState> m_psoScene;
    ComPtr<ID3D12PipelineState> m_psoSky;
    ComPtr<ID3D12PipelineState> m_psoResolve;
    ComPtr<ID3D12PipelineState> m_psoHistogram;
    ComPtr<ID3D12PipelineState> m_psoExposure;
    ComPtr<ID3D12PipelineState> m_psoToneMap;
    ComPtr<ID3D12PipelineState> m_psoGraph;
    ComPtr<ID3D12PipelineState> m_psoHud;

    // リソース
    std::array<GpuResource, kFrameCount> m_backBuffers;
    GpuResource m_msaaColor;
    GpuResource m_msaaDepth;
    GpuResource m_hdrScene;
    GpuResource m_hudTexture;
    GpuResource m_shadowMap;
    GpuResource m_histogram;
    GpuResource m_exposureBuffer;
    GpuResource m_histogramDisplay;
    GpuResource m_vertexBuffer;
    GpuResource m_indexBuffer;
    D3D12_VERTEX_BUFFER_VIEW m_vbView = {};
    D3D12_INDEX_BUFFER_VIEW m_ibView = {};
    UINT m_indexCount = 0;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT m_hudFootprint = {};
    ComPtr<ID3D12Resource> m_captureReadback;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT m_captureFootprint = {};

    FrameConstants m_frameConstants = {};
    PostConstants m_postConstants = {};

    // シーンの状態
    Camera m_camera;
    float m_sunElevation = 0;
    float m_sunAzimuth = 0;
    bool m_lampOn = true;
    bool m_shadowDirty = true;

    // トーンマッピングの設定
    uint32_t m_operator = TM_ReinhardExtended;
    uint32_t m_compareOperator = TM_Linear;
    float m_whitePointEv = 3.0f; // 白色点 W = 2^m_whitePointEv
    bool m_autoExposure = true;
    float m_exposureCompensationEv = 0.0f;
    float m_manualEv = 0.0f;
    bool m_split = false;
    float m_splitFraction = 0.5f;
    bool m_zebra = false;
    bool m_showGraph = true;
    bool m_showHud = true;
    bool m_autoPan = false;
    float m_autoPanTime = 0.0f;
    float m_autoPanBaseYaw = 0.0f;
    bool m_resetAdaptation = true;

    // GPU から読み戻した露出情報
    ExposureData m_lastExposure = {};
    bool m_hasExposure = false;

    // 入力
    bool m_rotating = false;
    bool m_draggingSplit = false;
    POINT m_lastMouse = {};

    // 時間
    std::chrono::steady_clock::time_point m_lastTime;
    double m_time = 0.0;
    float m_fpsAccumTime = 0.0f;
    int m_fpsAccumFrames = 0;
    float m_fps = 0.0f;
    float m_frameMs = 0.0f;
    uint64_t m_frameNumber = 0;

    // HUD
    HudCanvas m_hud;
    bool m_hudDirty = true;
    float m_hudTimer = 0.0f;
    std::wstring m_toast;
    float m_toastTime = 0.0f;
    std::vector<Rect> m_panels;
    float m_graphX = 0, m_graphY = 0, m_graphW = 0, m_graphH = 0;
    Rect m_plot = {}; // グラフ内の座標

    // フルスクリーン
    bool m_fullscreen = false;
    RECT m_windowedRect = {};
    LONG m_windowedStyle = 0;

    // スクリーンショット
    bool m_captureRequested = false;
    bool m_exitAfterCapture = false;
    std::wstring m_capturePath;
};
