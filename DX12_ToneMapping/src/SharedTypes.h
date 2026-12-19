#pragma once
// =====================================================================================
//  C++ と HLSL (shaders/Common.hlsli) で共有する定数・構造体
//  ※ レイアウトを変更するときは必ず Common.hlsli も同時に修正すること
// =====================================================================================

#include <DirectXMath.h>
#include <cstdint>

// 輝度ヒストグラム (自動露出とグラフ表示に使う)
constexpr uint32_t kHistogramBins = 256;
constexpr float kHistogramMinLog2 = -10.0f; // log2(シーン輝度) の下限
constexpr float kHistogramMaxLog2 = 14.0f;  // log2(シーン輝度) の上限

// グラフの横軸 (log2 シーン輝度) の範囲
constexpr float kGraphMinLog2 = -8.0f;
constexpr float kGraphMaxLog2 = 12.0f;

constexpr uint32_t kShadowMapSize = 4096;
constexpr uint32_t kMsaaSamples = 4;

// トーンマッピング演算子 (ToneMapOperators.hlsli の TM_* と一致させる)
enum ToneMapOperator : uint32_t
{
    TM_Linear = 0,       // なし (クリップ)
    TM_Reinhard,         // Reinhard (x / (1 + x))
    TM_ReinhardExtended, // Reinhard 拡張 (白色点つき)
    TM_Hable,            // Hable / Uncharted 2 フィルミック
    TM_ACES,             // ACES フィルミック (Stephen Hill の近似)
    TM_Lottes,           // AMD Lottes
    TM_AgX,              // AgX
    TM_Count
};

// b0: シーン描画用の定数
struct alignas(16) FrameConstants
{
    DirectX::XMFLOAT4X4 viewProj;
    DirectX::XMFLOAT4X4 invViewProj;
    DirectX::XMFLOAT4X4 sunViewProj;

    DirectX::XMFLOAT3 cameraPos;
    float time;
    DirectX::XMFLOAT3 sunDir; // 太陽へ向かう単位ベクトル
    float sunIlluminance;
    DirectX::XMFLOAT3 sunColor;
    float shadowTexel; // シャドウマップ 1 テクセルのワールド寸法
    DirectX::XMFLOAT3 lampPos;
    float lampIntensity;
    DirectX::XMFLOAT3 lampColor;
    float cloudCoverage;
    DirectX::XMFLOAT3 skyZenith;
    float sunDiskRadiance;
    DirectX::XMFLOAT3 skyHorizon;
    float ambientInterior;
    DirectX::XMFLOAT3 groundColor; // 地面の照り返し (放射輝度)
    float sunAngularRadius;
    DirectX::XMFLOAT3 windowRadiance; // 室内から見た窓の平均放射輝度
    float pad0;
    DirectX::XMFLOAT3 patchRadiance; // 床に落ちた日だまりの照り返し
    float pad1;
    DirectX::XMFLOAT4 roomMin; // xyz: 室内 AABB の最小
    DirectX::XMFLOAT4 roomMax; // xyz: 室内 AABB の最大, w: 窓のある壁の外側 z
    DirectX::XMFLOAT4 windowQuad[4];
    DirectX::XMFLOAT4 patchQuad[4];
};

// b1: ポストプロセス (露出・トーンマップ・UI) 用の定数
struct alignas(16) PostConstants
{
    uint32_t op;
    uint32_t compareOp;
    uint32_t splitEnabled;
    uint32_t zebraEnabled;

    float whitePoint;
    float manualExposure;
    uint32_t autoExposure;
    float exposureCompensation;

    DirectX::XMFLOAT2 screenSize;
    float splitX;
    float deltaTime;

    float histMinLog2;
    float histRangeLog2;
    float adaptSpeedUp;
    float adaptSpeedDown;

    float lowPercent;
    float highPercent;
    uint32_t resetAdaptation;
    float time;

    DirectX::XMFLOAT4 graphRect; // x, y, w, h (画面ピクセル)
    DirectX::XMFLOAT4 plotRect;  // left, top, right, bottom (グラフ内ピクセル)
    DirectX::XMFLOAT2 graphLogRange;
    float uiScale;
    uint32_t panelCount;
    DirectX::XMFLOAT4 panels[4]; // HUD の半透明パネル (x0, y0, x1, y1)
};

// 自動露出の結果 (GPU が書き込み、CPU は 2 フレーム遅れで読み戻して表示に使う)
struct ExposureData
{
    float adaptedLuminance; // 時間方向に順応させた測光輝度
    float targetLuminance;  // このフレームの測光輝度
    float exposure;         // 最終的にシーンへ掛ける露出倍率
    float histogramMax;
    float lowLuminance;  // 測光に使った範囲 (下側パーセンタイル)
    float highLuminance; // 測光に使った範囲 (上側パーセンタイル)
    float pixelCount;
    float pad;
};

static_assert(sizeof(FrameConstants) % 16 == 0, "FrameConstants must be 16-byte aligned");
static_assert(sizeof(PostConstants) % 16 == 0, "PostConstants must be 16-byte aligned");
static_assert(sizeof(ExposureData) == 32, "ExposureData layout mismatch");
